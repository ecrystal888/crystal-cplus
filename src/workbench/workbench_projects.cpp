#include "crystal/ide/workbench_session.hpp"

#include <system_error>
#include <utility>

namespace crystal::ide {

Result<ProjectFile> WorkbenchSession::create_project(
    std::string template_name,
    std::string project_name,
    std::filesystem::path root) {
    const ProjectCreationResult created = create_project_from_template(
        template_name,
        project_name,
        root);
    if (!created.success) {
        return std::unexpected(Error{
            created.error_code,
            created.error_message,
        });
    }
    return inspect_project(created.project_file);
}

Result<ProjectFile> WorkbenchSession::inspect_project(
    std::filesystem::path project_file) {
    ProjectFile project;
    std::string error;
    if (!project.load_from_file(project_file, error)) {
        return std::unexpected(Error{
            ErrorCode::project_invalid,
            std::move(error),
        });
    }
    return project;
}

Result<ProjectFile> WorkbenchSession::open_project(std::filesystem::path project_file) {
    std::error_code filesystem_error;
    const std::filesystem::path absolute_project =
        std::filesystem::absolute(project_file, filesystem_error);
    if (filesystem_error) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot resolve project path: " + filesystem_error.message(),
        });
    }
    auto project = inspect_project(project_file);
    if (!project) {
        return std::unexpected(std::move(project.error()));
    }
    {
        const std::lock_guard lock(mutex_);
        current_project_ = absolute_project;
    }
    return std::move(*project);
}

Status WorkbenchSession::clean_project(std::filesystem::path project_file) {
    return ProjectBuildService::clean_status(project_file);
}

TaskSubmission<ProjectBuildTask> WorkbenchSession::build_project(
    ProjectBuildRequest request,
    std::string label) {
    if (request.toolchain_registry.empty()) {
        request.toolchain_registry = toolchain_registry_path_;
    }
    return scheduler_.schedule_project_build(std::move(request), std::move(label));
}

std::optional<std::filesystem::path> WorkbenchSession::current_project() const {
    const std::lock_guard lock(mutex_);
    return current_project_;
}

Result<TaskSubmission<ProjectBuildTask>> WorkbenchSession::build_current_project(
    std::string toolchain_id,
    BuildConfiguration configuration,
    std::string label,
    std::size_t max_parallel_compiles,
    ProcessOutputCallback on_standard_output,
    ProcessOutputCallback on_standard_error) {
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
    request.max_parallel_compiles = max_parallel_compiles;
    request.on_standard_output = std::move(on_standard_output);
    request.on_standard_error = std::move(on_standard_error);
    return build_project(std::move(request), std::move(label));
}

}  // namespace crystal::ide
