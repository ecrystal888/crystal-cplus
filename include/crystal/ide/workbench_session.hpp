#pragma once

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/task_scheduler.hpp"
#include "crystal/ide/toolchain.hpp"

#include <filesystem>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace crystal::ide {

struct ToolchainCatalogSnapshot {
    std::vector<ToolchainDefinition> toolchains;
    std::string default_toolchain_id;
};

struct ToolchainRegistration {
    std::string id;
    std::string name;
    std::filesystem::path root;
    ToolchainSource source{ToolchainSource::user};
    bool replace_existing{false};
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
    std::vector<std::filesystem::path> trusted_include_directories;
};

struct ToolchainUpdate {
    std::string id;
    std::optional<std::string> name;
    std::optional<std::filesystem::path> root;
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
    std::vector<std::filesystem::path> trusted_include_directories;
    bool replace_debug_arguments{false};
    bool replace_release_arguments{false};
    bool replace_trusted_include_directories{false};
};

class WorkbenchSession final {
public:
    explicit WorkbenchSession(std::filesystem::path toolchain_registry_path);

    [[nodiscard]] Result<std::vector<ToolchainDefinition>> reload_toolchains();
    [[nodiscard]] Result<ToolchainCatalogSnapshot> toolchain_catalog();
    [[nodiscard]] Status add_toolchain(ToolchainRegistration registration);
    [[nodiscard]] Status update_toolchain(ToolchainUpdate update);
    [[nodiscard]] Status remove_toolchain(const std::string& id);
    [[nodiscard]] Status set_toolchain_enabled(const std::string& id, bool enabled);
    [[nodiscard]] Status select_default_toolchain(const std::string& id);
    [[nodiscard]] Status reprobe_toolchain(const std::string& id);
    [[nodiscard]] Result<std::size_t> discover_toolchains(
        std::span<const std::filesystem::path> search_paths);
    [[nodiscard]] Result<ToolchainInfo> inspect_toolchain(
        const std::filesystem::path& root);
    [[nodiscard]] Result<ProjectFile> create_project(
        std::string template_name,
        std::string project_name,
        std::filesystem::path root);
    [[nodiscard]] Result<ProjectFile> inspect_project(
        std::filesystem::path project_file);
    [[nodiscard]] Result<ProjectFile> open_project(std::filesystem::path project_file);
    [[nodiscard]] Status clean_project(std::filesystem::path project_file);
    [[nodiscard]] std::optional<std::filesystem::path> current_project() const;
    [[nodiscard]] Result<BuildRequest> configure_file_build(
        BuildRequest request,
        std::string toolchain_id = {});

    [[nodiscard]] TaskSubmission<BuildTask> build_file(
        BuildRequest request,
        std::string label = "build");
    [[nodiscard]] TaskSubmission<CompileAndRunTask> compile_and_run(
        CompileAndRunRequest request,
        std::string label = "compile and run");
    [[nodiscard]] TaskSubmission<RunTask> run_program(
        RunRequest request,
        std::string label = "run");
    [[nodiscard]] TaskSubmission<ProjectBuildTask> build_project(
        ProjectBuildRequest request,
        std::string label = "project build");
    [[nodiscard]] Result<TaskSubmission<ProjectBuildTask>> build_current_project(
        std::string toolchain_id = {},
        BuildConfiguration configuration = BuildConfiguration::release,
        std::string label = "project build",
        std::size_t max_parallel_compiles = 0,
        ProcessOutputCallback on_standard_output = {},
        ProcessOutputCallback on_standard_error = {});

    [[nodiscard]] TaskScheduler& tasks() noexcept;
    [[nodiscard]] const TaskScheduler& tasks() const noexcept;

private:
    std::filesystem::path toolchain_registry_path_;
    std::optional<std::filesystem::path> current_project_;
    mutable std::mutex mutex_;
    mutable std::mutex registry_mutex_;
    TaskScheduler scheduler_;
};

}  // namespace crystal::ide
