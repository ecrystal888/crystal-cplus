#pragma once

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/task_scheduler.hpp"
#include "crystal/ide/toolchain.hpp"

#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace crystal::ide {

class WorkbenchSession final {
public:
    explicit WorkbenchSession(std::filesystem::path toolchain_registry_path);

    [[nodiscard]] Result<std::vector<ToolchainDefinition>> reload_toolchains();
    [[nodiscard]] Result<ProjectFile> open_project(std::filesystem::path project_file);
    [[nodiscard]] const std::optional<std::filesystem::path>& current_project() const noexcept;
    [[nodiscard]] Result<BuildRequest> configure_file_build(
        BuildRequest request,
        std::string toolchain_id = {});

    [[nodiscard]] TaskSubmission<BuildTask> build_file(
        BuildRequest request,
        std::string label = "build");
    [[nodiscard]] TaskSubmission<CompileAndRunTask> compile_and_run(
        CompileAndRunRequest request,
        std::string label = "compile and run");
    [[nodiscard]] Result<TaskSubmission<ProjectBuildTask>> build_current_project(
        std::string toolchain_id = {},
        BuildConfiguration configuration = BuildConfiguration::release,
        std::string label = "project build");

    [[nodiscard]] TaskScheduler& tasks() noexcept;
    [[nodiscard]] const TaskScheduler& tasks() const noexcept;

private:
    std::filesystem::path toolchain_registry_path_;
    std::optional<std::filesystem::path> current_project_;
    mutable std::mutex mutex_;
    TaskScheduler scheduler_;
};

}  // namespace crystal::ide
