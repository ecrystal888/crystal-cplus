#include "crystal/ide/compiler.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#endif

namespace crystal::ide {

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

std::string random_hex() {
#ifdef _WIN32
    std::array<unsigned char, 16> bytes{};
    if (BCryptGenRandom(
            nullptr,
            bytes.data(),
            static_cast<ULONG>(bytes.size()),
            BCRYPT_USE_SYSTEM_PREFERRED_RNG)
        != 0) {
        return {};
    }
    constexpr char digits[] = "0123456789abcdef";
    std::string value;
    value.reserve(bytes.size() * 2U);
    for (unsigned char byte : bytes) {
        value.push_back(digits[(byte >> 4U) & 0x0FU]);
        value.push_back(digits[byte & 0x0FU]);
    }
    return value;
#else
    return {};
#endif
}

std::filesystem::path create_staging_directory(std::string& error) {
    std::error_code filesystem_error;
    const std::filesystem::path temporary_root =
        std::filesystem::temp_directory_path(filesystem_error);
    if (filesystem_error) {
        error = "cannot locate temporary directory: " + filesystem_error.message();
        return {};
    }
    for (int attempt = 0; attempt < 32; ++attempt) {
        const std::string nonce = random_hex();
        if (nonce.empty()) {
            error = "cannot generate a secure temporary directory name";
            return {};
        }
        const std::filesystem::path directory = temporary_root / ("crystal-cpp-ide-" + nonce);
#ifdef _WIN32
        if (CreateDirectoryW(directory.c_str(), nullptr) == 0) {
            const DWORD create_error = GetLastError();
            if (create_error == ERROR_ALREADY_EXISTS) {
                continue;
            }
            error = "cannot create private compiler staging directory: "
                  + std::error_code(static_cast<int>(create_error), std::system_category())
                        .message();
            return {};
        }
        const DWORD attributes = GetFileAttributesW(directory.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES
            || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            std::filesystem::remove(directory, filesystem_error);
            error = "compiler staging path is not a private directory";
            return {};
        }
#else
        if (!std::filesystem::create_directory(directory, filesystem_error)) {
            if (!filesystem_error) {
                continue;
            }
            error = "cannot create compiler staging directory: " + filesystem_error.message();
            return {};
        }
#endif
        return directory;
    }
    error = "cannot allocate a unique compiler staging directory";
    return {};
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

bool same_path_ignore_case(
    const std::filesystem::path& left,
    const std::filesystem::path& right) {
#ifdef _WIN32
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
#else
    return left == right;
#endif
}

#ifdef _WIN32
struct FileIdentity {
    DWORD volume_serial{0};
    DWORD file_index_high{0};
    DWORD file_index_low{0};
};

bool get_file_identity(const std::filesystem::path& path, FileIdentity& identity) {
    HANDLE handle = CreateFileW(
        path.c_str(),
        FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION information{};
    const BOOL success = GetFileInformationByHandle(handle, &information);
    CloseHandle(handle);
    if (success == 0) {
        return false;
    }
    identity.volume_serial = information.dwVolumeSerialNumber;
    identity.file_index_high = information.nFileIndexHigh;
    identity.file_index_low = information.nFileIndexLow;
    return true;
}
#endif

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
#ifdef _WIN32
        FileIdentity source_identity;
        FileIdentity output_identity;
        if (!get_file_identity(source, source_identity)
            || !get_file_identity(output, output_identity)) {
            error = "cannot obtain source and output file identities";
            return false;
        }
        if (source_identity.volume_serial == output_identity.volume_serial
            && source_identity.file_index_high == output_identity.file_index_high
            && source_identity.file_index_low == output_identity.file_index_low) {
            same = true;
            return true;
        }
#else
        const bool equivalent = std::filesystem::equivalent(source, output, filesystem_error);
        if (filesystem_error) {
            error = "cannot compare source and output paths: " + filesystem_error.message();
            return false;
        }
        if (equivalent) {
            same = true;
            return true;
        }
#endif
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
    same = same_path_ignore_case(canonical_source, canonical_output);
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
        result.error_message = "source file does not exist: " + request.source.string();
        return result;
    }
    if (request.output.empty()) {
        result.error_message = "output path is empty";
        return result;
    }
    const std::filesystem::path source = std::filesystem::absolute(request.source, filesystem_error);
    if (filesystem_error) {
        result.error_message = "cannot resolve source path: " + filesystem_error.message();
        return result;
    }
    const std::filesystem::path output = std::filesystem::absolute(request.output, filesystem_error);
    if (filesystem_error) {
        result.error_message = "cannot resolve output path: " + filesystem_error.message();
        return result;
    }
    bool same_file = false;
    std::string identity_error;
    if (!paths_are_same(source, output, same_file, identity_error)) {
        result.error_message = identity_error;
        return result;
    }
    if (same_file) {
        result.error_message = "output path must not refer to the source file";
        return result;
    }
    if (std::filesystem::is_directory(output, filesystem_error)) {
        result.error_message = "output path refers to a directory";
        return result;
    }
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
    const bool direct_ascii_source =
        is_ascii(source.filename()) && is_ascii(staging_output);
    const std::u8string logical_filename_u8 = source.filename().u8string();
    const std::string logical_filename(
        logical_filename_u8.begin(), logical_filename_u8.end());
    std::string staging_message;
    if (direct_ascii_source) {
        if (!validate_source_size(source, staging_message)) {
            result.error_message = staging_message;
            return result;
        }
    } else if (!copy_source_bounded(
                   source,
                   staging_source,
                   logical_filename,
                   staging_message)) {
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
    process_request.on_standard_output = request.on_standard_output;
    process_request.on_standard_error = request.on_standard_error;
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
        result.error_message = "compiler cancelled";
    } else if (result.process.timed_out) {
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
        .input_stream = request.input_stream,
        .cancellation = request.cancellation,
        .on_standard_output = request.on_standard_output,
        .on_standard_error = request.on_standard_error,
        .timeout_milliseconds = request.timeout_milliseconds,
    });
}

CompileAndRunResult CompileAndRunService::run(const CompileAndRunRequest& request) {
    CompileAndRunResult result;
    BuildRequest build_request = request.build;
    RunRequest run_request = request.run;
    auto cancellation = build_request.cancellation
                            ? build_request.cancellation
                            : run_request.cancellation;
    if (!cancellation) {
        cancellation = std::make_shared<std::atomic_bool>(false);
    }
    build_request.cancellation = cancellation;
    run_request.cancellation = cancellation;

    result.build = CompilerService::build(build_request);
    if (!result.build.success) {
        result.error_message = result.build.error_message.empty()
                                 ? "build failed"
                                 : result.build.error_message;
        return result;
    }
    if (cancellation->load()) {
        result.error_message = "task cancelled before program execution";
        return result;
    }

    run_request.executable = build_request.output;
    result.run = ProgramRunner::run(run_request);
    if (!result.run->started) {
        result.error_message = result.run->error_message.empty()
                                 ? "program did not start"
                                 : result.run->error_message;
    } else if (result.run->termination_reason == ProcessTerminationReason::cancelled) {
        result.error_message = "program cancelled";
    } else if (result.run->timed_out) {
        result.error_message = "program timed out";
    } else if (result.run->termination_reason != ProcessTerminationReason::exited) {
        result.error_message = "program execution failed";
    } else if (result.run->exit_code != 0) {
        result.error_message = "program exited with code "
                             + std::to_string(result.run->exit_code);
    } else {
        result.success = true;
    }
    return result;
}

struct BuildTask::State {
    mutable std::mutex mutex;
    std::condition_variable condition;
    BuildRequest request;
    std::shared_ptr<std::atomic_bool> cancellation =
        std::make_shared<std::atomic_bool>(false);
    BuildTaskStatus status{BuildTaskStatus::pending};
    std::optional<BuildResult> result;
};

namespace {

bool task_finished(BuildTaskStatus status) {
    return status == BuildTaskStatus::succeeded
        || status == BuildTaskStatus::failed
        || status == BuildTaskStatus::cancelled;
}

}  // namespace

BuildTask::BuildTask(BuildRequest request)
    : state_(std::make_shared<State>()) {
    state_->request = std::move(request);
}

BuildTask::~BuildTask() {
    cancel();
}

bool BuildTask::start() {
    {
        const std::lock_guard lock(state_->mutex);
        if (state_->status != BuildTaskStatus::pending) {
            return false;
        }
        state_->status = BuildTaskStatus::running;
        state_->request.cancellation = state_->cancellation;
    }
    try {
        worker_ = std::jthread([state = state_]() {
            BuildResult build = CompilerService::build(state->request);
            const bool cancelled = state->cancellation->load()
                                || build.process.termination_reason
                                       == ProcessTerminationReason::cancelled;
            const BuildTaskStatus status = cancelled
                                             ? BuildTaskStatus::cancelled
                                             : (build.success
                                                    ? BuildTaskStatus::succeeded
                                                    : BuildTaskStatus::failed);
            {
                const std::lock_guard lock(state->mutex);
                state->result = std::move(build);
                state->status = status;
            }
            state->condition.notify_all();
        });
    } catch (const std::exception& error) {
        BuildResult result;
        result.error_message = "cannot start build worker: " + std::string(error.what());
        {
            const std::lock_guard lock(state_->mutex);
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::failed;
        }
        state_->condition.notify_all();
        return false;
    }
    return true;
}

void BuildTask::cancel() {
    bool notify = false;
    {
        const std::lock_guard lock(state_->mutex);
        state_->cancellation->store(true);
        if (state_->status == BuildTaskStatus::pending) {
            BuildResult result;
            result.error_message = "build cancelled before start";
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::cancelled;
            notify = true;
        }
    }
    if (notify) {
        state_->condition.notify_all();
    }
}

BuildTaskStatus BuildTask::status() const {
    const std::lock_guard lock(state_->mutex);
    return state_->status;
}

bool BuildTask::finished() const {
    return task_finished(status());
}

std::optional<BuildResult> BuildTask::result() const {
    const std::lock_guard lock(state_->mutex);
    return state_->result;
}

BuildResult BuildTask::wait() {
    {
        std::unique_lock lock(state_->mutex);
        if (state_->status == BuildTaskStatus::pending) {
            lock.unlock();
            start();
            lock.lock();
        }
        state_->condition.wait(lock, [this]() {
            return task_finished(state_->status);
        });
        return state_->result.value_or(BuildResult{});
    }
}

struct CompileAndRunTask::State {
    mutable std::mutex mutex;
    std::condition_variable condition;
    CompileAndRunRequest request;
    std::shared_ptr<std::atomic_bool> cancellation =
        std::make_shared<std::atomic_bool>(false);
    BuildTaskStatus status{BuildTaskStatus::pending};
    std::optional<CompileAndRunResult> result;
};

CompileAndRunTask::CompileAndRunTask(CompileAndRunRequest request)
    : state_(std::make_shared<State>()) {
    state_->request = std::move(request);
}

CompileAndRunTask::~CompileAndRunTask() {
    cancel();
}

bool CompileAndRunTask::start() {
    {
        const std::lock_guard lock(state_->mutex);
        if (state_->status != BuildTaskStatus::pending) {
            return false;
        }
        state_->status = BuildTaskStatus::running;
        state_->request.build.cancellation = state_->cancellation;
        state_->request.run.cancellation = state_->cancellation;
    }
    try {
        worker_ = std::jthread([state = state_]() {
            CompileAndRunResult operation =
                CompileAndRunService::run(state->request);
            const bool cancelled = state->cancellation->load();
            const BuildTaskStatus status = cancelled
                                             ? BuildTaskStatus::cancelled
                                             : (operation.success
                                                    ? BuildTaskStatus::succeeded
                                                    : BuildTaskStatus::failed);
            {
                const std::lock_guard lock(state->mutex);
                state->result = std::move(operation);
                state->status = status;
            }
            state->condition.notify_all();
        });
    } catch (const std::exception& error) {
        CompileAndRunResult result;
        result.error_message =
            "cannot start compile-and-run worker: " + std::string(error.what());
        {
            const std::lock_guard lock(state_->mutex);
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::failed;
        }
        state_->condition.notify_all();
        return false;
    }
    return true;
}

void CompileAndRunTask::cancel() {
    bool notify = false;
    {
        const std::lock_guard lock(state_->mutex);
        state_->cancellation->store(true);
        if (state_->status == BuildTaskStatus::pending) {
            CompileAndRunResult result;
            result.error_message = "compile-and-run cancelled before start";
            state_->result = std::move(result);
            state_->status = BuildTaskStatus::cancelled;
            notify = true;
        }
    }
    if (notify) {
        state_->condition.notify_all();
    }
}

BuildTaskStatus CompileAndRunTask::status() const {
    const std::lock_guard lock(state_->mutex);
    return state_->status;
}

bool CompileAndRunTask::finished() const {
    return task_finished(status());
}

std::optional<CompileAndRunResult> CompileAndRunTask::result() const {
    const std::lock_guard lock(state_->mutex);
    return state_->result;
}

CompileAndRunResult CompileAndRunTask::wait() {
    {
        std::unique_lock lock(state_->mutex);
        if (state_->status == BuildTaskStatus::pending) {
            lock.unlock();
            start();
            lock.lock();
        }
        state_->condition.wait(lock, [this]() {
            return task_finished(state_->status);
        });
        return state_->result.value_or(CompileAndRunResult{});
    }
}

}  // namespace crystal::ide
