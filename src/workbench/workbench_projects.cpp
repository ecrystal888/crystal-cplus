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
            ErrorCode::project_invalid,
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
    std::string error;
    if (!ProjectBuildService::clean(project_file, error)) {
        return std::unexpected(Error{
            ErrorCode::project_invalid,
            std::move(error),
        });
    }
    return {};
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
    return build_project(std::move(request), std::move(label));
}

}  // namespace crystal::ide
