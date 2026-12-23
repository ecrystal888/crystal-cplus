#include "crystal/ide/compiler.hpp"
#include "path_codec.hpp"
#include "platform_adapter.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <system_error>

namespace crystal::ide {

namespace {

using detail::is_ascii;
using detail::path_utf8;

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
    return platform::create_private_temporary_directory("crystal-cpp-ide-", error);
}

std::string normalized_for_comparison(std::string value) {
    std::replace(value.begin(), value.end(), '\\', '/');
    return lowercase(std::move(value));
}

bool move_output(const std::filesystem::path& source, const std::filesystem::path& destination) {
    std::string error;
    return platform::replace_file(source, destination, error);
}

bool paths_are_same(
    const std::filesystem::path& source,
    const std::filesystem::path& output,
    bool& same,
    std::string& error) {
    std::error_code filesystem_error;
    if (std::filesystem::exists(output, filesystem_error)) {
        if (filesystem_error) {
            error = "cannot inspect output path: " + filesystem_error.message();
            return false;
        }
        if (!platform::same_file_identity(source, output, same, error)) {
            return false;
        }
        if (same) {
            return true;
        }
    }
    const std::filesystem::path canonical_source =
        std::filesystem::weakly_canonical(source, filesystem_error);
    if (filesystem_error) {
        error = "cannot resolve source path: " + filesystem_error.message();
        return false;
    }
    const std::filesystem::path canonical_output =
        std::filesystem::weakly_canonical(output, filesystem_error);
    if (filesystem_error) {
        error = "cannot resolve output path: " + filesystem_error.message();
        return false;
    }
    same = platform::paths_equal_case_insensitive(canonical_source, canonical_output);
    return true;
}

constexpr std::uintmax_t maximum_source_bytes = 64U * 1024U * 1024U;

bool copy_source_bounded(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::string_view logical_filename,
    std::string& error) {
    std::error_code size_error;
    const std::uintmax_t size = std::filesystem::file_size(source, size_error);
    if (size_error) {
        error = "cannot inspect source file size: " + size_error.message();
        return false;
    }
    if (size > maximum_source_bytes) {
        error = "source file exceeds the 64 MiB staging limit";
        return false;
    }
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(destination, std::ios::binary | std::ios::trunc);
    if (!input || !output) {
        error = "cannot open source file for bounded staging";
        return false;
    }
    if (!logical_filename.empty()) {
        output << "#line 1 \"";
        for (const char character : logical_filename) {
            if (character == '\\' || character == '"') {
                output.put('\\');
            }
            output << character;
        }
        output << "\"\n";
    }
    std::array<char, 64U * 1024U> buffer{};
    std::uintmax_t copied = 0;
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) {
            break;
        }
        copied += static_cast<std::uintmax_t>(count);
        if (copied > maximum_source_bytes) {
            error = "source file grew beyond the 64 MiB staging limit";
            return false;
        }
        output.write(buffer.data(), count);
        if (!output) {
            error = "cannot write staged source file";
            return false;
        }
    }
    if (!input.eof()) {
        error = "cannot read source file during staging";
        return false;
    }
    return true;
}

bool validate_source_size(const std::filesystem::path& source, std::string& error) {
    std::error_code size_error;
    const std::uintmax_t size = std::filesystem::file_size(source, size_error);
    if (size_error) {
        error = "cannot inspect source file size: " + size_error.message();
        return false;
    }
    if (size > maximum_source_bytes) {
        error = "source file exceeds the 64 MiB compile limit";
        return false;
    }
    return true;
}

void map_relative_diagnostics(
    std::vector<Diagnostic>& diagnostics,
    const std::filesystem::path& working_directory) {
    const std::string base = path_utf8(working_directory);
    for (Diagnostic& diagnostic : diagnostics) {
        std::filesystem::path candidate = std::filesystem::path(diagnostic.file);
        if (!candidate.is_absolute()) {
            std::string relative = diagnostic.file;
            if (relative.starts_with("./") || relative.starts_with(".\\")) {
                relative.erase(0, 2);
            }
            diagnostic.file = base + "/" + relative;
        }
    }
}

}  // namespace

BuildResult CompilerService::build(const BuildRequest& request) {
    BuildResult result;
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(request.source, filesystem_error)) {
        result.error_code = ErrorCode::not_found;
        result.error_message = "source file does not exist: " + request.source.string();
        return result;
    }
    if (request.output.empty()) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "output path is empty";
        return result;
    }
    const std::filesystem::path source = std::filesystem::absolute(request.source, filesystem_error);
    if (filesystem_error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot resolve source path: " + filesystem_error.message();
        return result;
    }
    const std::filesystem::path output = std::filesystem::absolute(request.output, filesystem_error);
    if (filesystem_error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot resolve output path: " + filesystem_error.message();
        return result;
    }
    bool same_file = false;
    std::string identity_error;
    if (!paths_are_same(source, output, same_file, identity_error)) {
        result.error_code = ErrorCode::io_error;
        result.error_message = identity_error;
        return result;
    }
    if (same_file) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "output path must not refer to the source file";
        return result;
    }
    if (std::filesystem::is_directory(output, filesystem_error)) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "output path refers to a directory";
        return result;
    }
    if (!output.parent_path().empty()) {
        std::filesystem::create_directories(output.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot create output directory: "
                             + filesystem_error.message();
        return result;
    }

    std::string staging_error;
    const std::filesystem::path staging_root = create_staging_directory(staging_error);
    if (staging_root.empty()) {
        result.error_code = ErrorCode::io_error;
        result.error_message = staging_error;
        return result;
    }
    TemporaryDirectory staging(staging_root);
    const std::filesystem::path extension = is_c_source(source) ? ".c" : ".cpp";
    const std::filesystem::path staging_source =
        staging.path() / std::filesystem::path(std::string("source") + extension.string());
    const std::filesystem::path staging_output = staging.path() / "program.exe";
    const bool direct_ascii_source =
        is_ascii(source.filename()) && is_ascii(staging_output);
    const std::u8string logical_filename_u8 = source.filename().u8string();
    const std::string logical_filename(
        logical_filename_u8.begin(), logical_filename_u8.end());
    std::string staging_message;
    if (direct_ascii_source) {
        if (!validate_source_size(source, staging_message)) {
            result.error_code = staging_message.find("64 MiB") != std::string::npos
                                    ? ErrorCode::invalid_argument
                                    : ErrorCode::io_error;
            result.error_message = staging_message;
            return result;
        }
    } else if (!copy_source_bounded(
                   source,
                   staging_source,
                   logical_filename,
                   staging_message)) {
        result.error_code = staging_message.find("64 MiB") != std::string::npos
                                ? ErrorCode::invalid_argument
                                : ErrorCode::io_error;
        result.error_message = staging_message;
        return result;
    }

    std::filesystem::path compiler_working_directory;
    std::string source_argument;
    std::string output_argument;
    std::string debug_directory_prefix;
    if (direct_ascii_source) {
        compiler_working_directory = source.parent_path();
        source_argument = path_utf8(source.filename());
        output_argument = path_utf8(staging_output);
    } else if (is_ascii(staging_source) && is_ascii(staging_output)) {
        compiler_working_directory = source.parent_path();
        const std::filesystem::path relative_staging =
            staging_source.lexically_relative(compiler_working_directory);
        if (!relative_staging.empty() && is_ascii(relative_staging)) {
            source_argument = relative_staging.generic_string();
            debug_directory_prefix = relative_staging.parent_path().generic_string();
        } else {
            source_argument = path_utf8(staging_source);
        }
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
        "-finput-charset=UTF-8",
        "-Wall",
        "-Wextra",
        "-Wpedantic",
        "-fdiagnostics-color=never",
        "-iquote",
        ".",
    };
    if (!direct_ascii_source && !source_argument.empty()) {
        arguments.push_back("-fdebug-prefix-map=" + source_argument + "=.");
        if (!debug_directory_prefix.empty()) {
            arguments.push_back(
                "-fdebug-prefix-map=" + debug_directory_prefix + "=.");
        }
    }
    if (request.compile_only) {
        arguments.emplace_back("-c");
    }
    if (!request.working_directory.empty() && is_ascii(request.working_directory)) {
        std::error_code working_directory_error;
        const std::filesystem::path include_directory =
            std::filesystem::absolute(
                request.working_directory, working_directory_error);
        if (!working_directory_error) {
            arguments.emplace_back("-I");
            arguments.push_back(path_utf8(include_directory));
        }
    }
    if (!request.use_profile_arguments) {
        if (request.configuration == BuildConfiguration::debug) {
            arguments.emplace_back("-g3");
            arguments.emplace_back("-O0");
        } else {
            arguments.emplace_back("-O2");
            arguments.emplace_back("-DNDEBUG");
        }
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
    process_request.cancellation = request.cancellation;
    process_request.stop_token = request.stop_token;
    process_request.on_standard_output = request.on_standard_output;
    process_request.on_standard_error = request.on_standard_error;
    process_request.timeout_milliseconds = request.timeout_milliseconds;
    result.process = ProcessRunner::run(process_request);
    if (!result.process.started) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = result.process.error_message.empty()
                                 ? "compiler process did not start"
                                 : result.process.error_message;
        return result;
    }

    const std::string diagnostics =
        result.process.standard_error + "\n" + result.process.standard_output;
    result.diagnostics = parse_gcc_diagnostics(diagnostics);
    if (!direct_ascii_source) {
        const std::string staged_source_name =
            normalized_for_comparison(path_utf8(staging_source));
        const std::string original_source_name = path_utf8(source);
        for (Diagnostic& diagnostic : result.diagnostics) {
            if (normalized_for_comparison(diagnostic.file) == staged_source_name) {
                diagnostic.file = original_source_name;
            }
        }
    }
    map_relative_diagnostics(result.diagnostics, compiler_working_directory);
    if (result.process.termination_reason == ProcessTerminationReason::cancelled) {
        result.error_code = ErrorCode::cancelled;
        result.error_message = "compiler cancelled";
        return result;
    } else if (result.process.timed_out) {
        result.error_code = ErrorCode::process_timeout;
        result.error_message = "compiler timed out";
        return result;
    } else if (result.process.exit_code != 0) {
        result.error_code = ErrorCode::build_failed;
        result.error_message = "compiler exited with code "
                             + std::to_string(result.process.exit_code);
        return result;
    }
    if (!std::filesystem::is_regular_file(staging_output)) {
        result.error_code = ErrorCode::build_failed;
        result.error_message = "compiler succeeded without producing an output file";
        return result;
    }
    if (!move_output(staging_output, output)) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot publish compiler output to the requested path";
        return result;
    }
    result.success = true;
    return result;
}

std::vector<std::string> CompilerService::target_compile_arguments(
    const std::vector<std::string>& profile_arguments,
    const std::vector<std::string>& include_directories,
    const std::vector<std::string>& definitions) {
    std::vector<std::string> arguments = profile_arguments;
    for (const std::string& include_directory : include_directories) {
        arguments.emplace_back("-I");
        arguments.push_back(include_directory);
    }
    for (const std::string& definition : definitions) {
        arguments.push_back("-D" + definition);
    }
    return arguments;
}

LinkResult CompilerService::link(const LinkRequest& request) {
    LinkResult result;
    if (request.output_name.empty()) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "link output name is empty";
        return result;
    }

    ProcessRequest link;
    if (request.output_kind == LinkOutputKind::static_library) {
        const std::filesystem::path archiver = request.toolchain_root / "bin" / "ar.exe";
        if (!std::filesystem::is_regular_file(archiver)) {
            result.error_code = ErrorCode::toolchain_unavailable;
            result.error_message = "toolchain ar.exe is missing";
            return result;
        }
        link.executable = archiver;
        link.arguments = {"rcsD", request.output_name};
        link.arguments.insert(
            link.arguments.end(), request.object_files.begin(), request.object_files.end());
    } else {
        link.executable = request.compiler;
        link.arguments.emplace_back("-static");
        link.arguments.emplace_back("-static-libgcc");
        link.arguments.emplace_back("-static-libstdc++");
        if (request.output_kind == LinkOutputKind::gui_executable) {
            link.arguments.emplace_back("-mwindows");
        } else if (request.output_kind == LinkOutputKind::shared_library) {
            link.arguments.emplace_back("-shared");
        }
        link.arguments.insert(
            link.arguments.end(), request.object_files.begin(), request.object_files.end());
        link.arguments.emplace_back("-o");
        link.arguments.push_back(request.output_name);
    }
    link.working_directory = request.working_directory;
    link.cancellation = request.cancellation;
    link.stop_token = request.stop_token;
    link.on_standard_output = request.on_standard_output;
    link.on_standard_error = request.on_standard_error;
    link.timeout_milliseconds = request.timeout_milliseconds;

    result.process = ProcessRunner::run(link);
    const std::string link_output =
        result.process.standard_error + "\n" + result.process.standard_output;
    result.diagnostics = parse_gcc_diagnostics(link_output);
    const std::filesystem::path output_path = request.working_directory / request.output_name;
    if (!result.process.started || result.process.timed_out
        || result.process.termination_reason != ProcessTerminationReason::exited
        || result.process.exit_code != 0
        || !std::filesystem::is_regular_file(output_path)) {
        if (!result.process.started) {
            result.error_code = ErrorCode::process_launch_failed;
        } else if (result.process.termination_reason == ProcessTerminationReason::cancelled) {
            result.error_code = ErrorCode::cancelled;
        } else if (result.process.timed_out) {
            result.error_code = ErrorCode::process_timeout;
        } else {
            result.error_code = ErrorCode::build_failed;
        }
        result.error_message = result.process.error_message.empty()
                                   ? "target link failed"
                                   : result.process.error_message;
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
        .input_stream = request.input_stream,
        .cancellation = request.cancellation,
        .stop_token = request.stop_token,
        .on_standard_output = request.on_standard_output,
        .on_standard_error = request.on_standard_error,
        .timeout_milliseconds = request.timeout_milliseconds,
    });
}

}  // namespace crystal::ide
