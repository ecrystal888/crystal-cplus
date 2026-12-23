#include "redpanda/workbench/compiler.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace redpanda::workbench {

namespace {

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

bool is_c_source(const std::filesystem::path& source) {
    const std::string extension = lowercase(source.extension().string());
    return extension == ".c" || extension == ".i";
}

std::string path_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return path.string();
#endif
}

bool is_ascii(const std::filesystem::path& path) {
    const auto& native = path.native();
    return std::all_of(native.begin(), native.end(), [](auto character) {
        return static_cast<std::make_unsigned_t<decltype(character)>>(character) <= 0x7FU;
    });
}

class TemporaryDirectory final {
public:
    explicit TemporaryDirectory(std::filesystem::path path) : path_(std::move(path)) {}
    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;
    ~TemporaryDirectory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

private:
    std::filesystem::path path_;
};

std::filesystem::path create_staging_directory(std::string& error) {
    static std::atomic<std::uint64_t> sequence{0};
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
#ifdef _WIN32
    const auto process = static_cast<unsigned long>(GetCurrentProcessId());
#else
    const auto process = 0UL;
#endif
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path()
        / ("redpanda-workbench-" + std::to_string(process) + "-"
           + std::to_string(stamp) + "-" + std::to_string(sequence.fetch_add(1)));
    std::error_code filesystem_error;
    std::filesystem::create_directories(directory, filesystem_error);
    if (filesystem_error) {
        error = "cannot create compiler staging directory: "
              + filesystem_error.message();
        return {};
    }
    return directory;
}

std::string normalized_for_comparison(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    return lowercase(std::move(value));
}

bool move_output(const std::filesystem::path& source, const std::filesystem::path& destination) {
#ifdef _WIN32
    return MoveFileExW(
               source.c_str(),
               destination.c_str(),
               MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)
        != 0;
#else
    std::error_code error;
    std::filesystem::rename(source, destination, error);
    return !error;
#endif
}

}  // namespace

BuildResult CompilerService::build(const BuildRequest& request) {
    BuildResult result;
    if (!std::filesystem::is_regular_file(request.source)) {
        result.error_message = "source file does not exist: " + request.source.string();
        return result;
    }
    if (request.output.empty()) {
        result.error_message = "output path is empty";
        return result;
    }
    std::error_code filesystem_error;
    const std::filesystem::path source = std::filesystem::absolute(request.source);
    const std::filesystem::path output = std::filesystem::absolute(request.output);
    if (!output.parent_path().empty()) {
        std::filesystem::create_directories(output.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        result.error_message = "cannot create output directory: "
                             + filesystem_error.message();
        return result;
    }

    std::string staging_error;
    const std::filesystem::path staging_root = create_staging_directory(staging_error);
    if (staging_root.empty()) {
        result.error_message = staging_error;
        return result;
    }
    TemporaryDirectory staging(staging_root);
    const std::filesystem::path extension = is_c_source(source) ? ".c" : ".cpp";
    const std::filesystem::path staging_source =
        staging.path() / std::filesystem::path(std::string("source") + extension.string());
    const std::filesystem::path staging_output = staging.path() / "program.exe";
    std::filesystem::copy_file(
        source, staging_source, std::filesystem::copy_options::overwrite_existing,
        filesystem_error);
    if (filesystem_error) {
        result.error_message = "cannot stage source file: " + filesystem_error.message();
        return result;
    }

    const bool staging_arguments_are_ascii =
        is_ascii(staging_source) && is_ascii(staging_output);
    std::filesystem::path compiler_working_directory;
    std::string source_argument;
    std::string output_argument;
    if (staging_arguments_are_ascii) {
        compiler_working_directory = request.working_directory.empty()
                                         ? source.parent_path()
                                         : request.working_directory;
        source_argument = path_utf8(staging_source);
        output_argument = path_utf8(staging_output);
    } else {
        compiler_working_directory = staging.path();
        source_argument = "source" + extension.string();
        output_argument = "program.exe";
    }

    const bool c_source = is_c_source(request.source);
    std::vector<std::string> arguments{
        "-x",
        c_source ? "c" : "c++",
        c_source ? "-std=c23" : "-std=c++23",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-fdiagnostics-color=never",
        "-I",
        ".",
    };
    if (request.configuration == BuildConfiguration::debug) {
        arguments.emplace_back("-g3");
        arguments.emplace_back("-O0");
    } else {
        arguments.emplace_back("-O2");
        arguments.emplace_back("-DNDEBUG");
    }
    arguments.insert(
        arguments.end(),
        request.compiler_arguments.begin(),
        request.compiler_arguments.end());
    arguments.push_back(source_argument);
    arguments.emplace_back("-o");
    arguments.push_back(output_argument);

    ProcessRequest process_request;
    process_request.executable = request.compiler;
    process_request.arguments = std::move(arguments);
    process_request.working_directory = compiler_working_directory;
    process_request.timeout_milliseconds = request.timeout_milliseconds;
    result.process = ProcessRunner::run(process_request);
    if (!result.process.started) {
        result.error_message = result.process.error_message.empty()
                                 ? "compiler process did not start"
                                 : result.process.error_message;
        return result;
    }

    const std::string diagnostics =
        result.process.standard_error + "\n" + result.process.standard_output;
    result.diagnostics = parse_gcc_diagnostics(diagnostics);
    const std::string staged_source_name = normalized_for_comparison(path_utf8(staging_source));
    const std::string original_source_name = path_utf8(source);
    for (Diagnostic& diagnostic : result.diagnostics) {
        if (normalized_for_comparison(diagnostic.file) == staged_source_name) {
            diagnostic.file = original_source_name;
        }
    }
    if (result.process.timed_out) {
        result.error_message = "compiler timed out";
    } else if (result.process.exit_code != 0) {
        result.error_message = "compiler exited with code "
                             + std::to_string(result.process.exit_code);
        return result;
    }
    if (!std::filesystem::is_regular_file(staging_output)) {
        result.error_message = "compiler succeeded without producing an output file";
        return result;
    }
    if (!move_output(staging_output, output)) {
        result.error_message = "cannot publish compiler output to the requested path";
        return result;
    }
    result.success = true;
    return result;
}

ProcessResult ProgramRunner::run(const RunRequest& request) {
    return ProcessRunner::run(ProcessRequest{
        .executable = request.executable,
        .arguments = request.arguments,
        .working_directory = request.working_directory,
        .standard_input = request.standard_input,
        .timeout_milliseconds = request.timeout_milliseconds,
    });
}

}  // namespace redpanda::workbench
