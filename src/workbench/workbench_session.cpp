#include "crystal/ide/workbench_session.hpp"

#include <algorithm>
#include <utility>

namespace crystal::ide {

WorkbenchSession::WorkbenchSession(std::filesystem::path toolchain_registry_path)
    : toolchain_registry_path_(std::move(toolchain_registry_path)) {}

Result<std::vector<ToolchainDefinition>> WorkbenchSession::reload_toolchains() {
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            std::move(error),
        });
    }
    return registry.toolchains();
}

Result<ProjectFile> WorkbenchSession::open_project(std::filesystem::path project_file) {
    ProjectFile project;
    std::string error;
    if (!project.load_from_file(project_file, error)) {
        return std::unexpected(Error{
            ErrorCode::project_invalid,
            std::move(error),
        });
    }
    {
        const std::lock_guard lock(mutex_);
        current_project_ = std::filesystem::absolute(project_file);
    }
    return project;
}

const std::optional<std::filesystem::path>& WorkbenchSession::current_project() const noexcept {
    return current_project_;
}

Result<BuildRequest> WorkbenchSession::configure_file_build(
    BuildRequest request,
    std::string toolchain_id) {
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            std::move(error),
        });
    }
    const std::string selected_id = toolchain_id.empty()
                                        ? registry.default_toolchain_id()
                                        : toolchain_id;
    const auto* toolchain = registry.find(selected_id);
    if (toolchain == nullptr) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found: " + selected_id,
        });
    }
    if (!toolchain->enabled || !toolchain->probe.ready() || !toolchain->probe.gxx) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            "toolchain is disabled or not ready: " + selected_id,
        });
    }
    const std::string profile_name =
        request.configuration == BuildConfiguration::debug ? "debug" : "release";
    const auto profile = std::find_if(
        toolchain->profiles.begin(), toolchain->profiles.end(),
        [&profile_name](const auto& candidate) {
            return candidate.name == profile_name;
        });
    if (profile == toolchain->profiles.end()) {
        return std::unexpected(Error{
            ErrorCode::invalid_argument,
            "toolchain has no profile: " + profile_name,
        });
    }
    request.compiler = *toolchain->probe.gxx;
    request.compiler_arguments.insert(
        request.compiler_arguments.end(),
        profile->compiler_arguments.begin(),
        profile->compiler_arguments.end());
    request.use_profile_arguments = true;
    return request;
}

TaskSubmission<BuildTask> WorkbenchSession::build_file(
    BuildRequest request,
    std::string label) {
    return scheduler_.schedule_build(std::move(request), std::move(label));
}

TaskSubmission<CompileAndRunTask> WorkbenchSession::compile_and_run(
    CompileAndRunRequest request,
    std::string label) {
    return scheduler_.schedule_compile_and_run(std::move(request), std::move(label));
}

Result<TaskSubmission<ProjectBuildTask>> WorkbenchSession::build_current_project(
    std::string toolchain_id,
    BuildConfiguration configuration,
    std::string label) {
    std::optional<std::filesystem::path> project_file;
    {
        const std::lock_guard lock(mutex_);
        project_file = current_project_;
    }
    if (!project_file) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "no project is open",
        });
    }
    ProjectBuildRequest request;
    request.project_file = *project_file;
    request.toolchain_registry = toolchain_registry_path_;
    request.toolchain_id = std::move(toolchain_id);
    request.configuration = configuration;
    return scheduler_.schedule_project_build(std::move(request), std::move(label));
}

TaskScheduler& WorkbenchSession::tasks() noexcept {
    return scheduler_;
}

const TaskScheduler& WorkbenchSession::tasks() const noexcept {
    return scheduler_;
}

const char* error_code_name(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::invalid_argument: return "invalid_argument";
    case ErrorCode::not_found: return "not_found";
    case ErrorCode::conflict: return "conflict";
    case ErrorCode::path_escape: return "path_escape";
    case ErrorCode::unsupported: return "unsupported";
    case ErrorCode::io_error: return "io_error";
    case ErrorCode::process_launch_failed: return "process_launch_failed";
    case ErrorCode::process_timeout: return "process_timeout";
    case ErrorCode::cancelled: return "cancelled";
    case ErrorCode::build_failed: return "build_failed";
    case ErrorCode::project_invalid: return "project_invalid";
    case ErrorCode::toolchain_unavailable: return "toolchain_unavailable";
    case ErrorCode::internal_error: return "internal_error";
    }
    return "internal_error";
}

}  // namespace crystal::ide
