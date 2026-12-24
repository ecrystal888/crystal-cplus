#include "crystal/ide/compiler.hpp"
#include "path_codec.hpp"
#include "platform_adapter.hpp"

#include <filesystem>
#include <system_error>
#include <utility>

namespace crystal::ide {

namespace {

class TemporaryDirectory final {
public:
    explicit TemporaryDirectory(std::filesystem::path path)
        : path_(std::move(path)) {}

    TemporaryDirectory(const TemporaryDirectory&) = delete;
    TemporaryDirectory& operator=(const TemporaryDirectory&) = delete;

    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path_, error);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    std::filesystem::path path_;
};

}  // namespace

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
    std::string link_temporary_error;
    const std::filesystem::path link_temporary_root =
        platform::create_private_temporary_directory(
            "crystal-link-", link_temporary_error);
    if (link_temporary_root.empty()) {
        result.error_code = ErrorCode::io_error;
        result.error_message = link_temporary_error;
        return result;
    }
    TemporaryDirectory link_temporary_directory(link_temporary_root);
    const std::string link_temporary_text =
        detail::path_utf8(link_temporary_directory.path());
    link.environment_overrides = {
        {"TEMP", link_temporary_text},
        {"TMP", link_temporary_text},
        {"TMPDIR", link_temporary_text},
    };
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

}  // namespace crystal::ide
