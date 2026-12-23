#pragma once

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/error.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crystal::ide {

enum class ProjectTargetType {
    executable,
    gui_executable,
    static_library,
    shared_library,
};

struct ProjectTarget {
    std::string name{};
    ProjectTargetType type{ProjectTargetType::executable};
    std::vector<std::string> source_files{};
    std::vector<std::string> include_directories{};
    std::vector<std::string> definitions{};
    std::string output_name{};
};

struct ProjectFile {
    int schema_version{1};
    std::string name;
    std::filesystem::path root;
    std::vector<ProjectTarget> targets;

    [[nodiscard]] bool load_from_file(
        const std::filesystem::path& path,
        std::string& error);
    [[nodiscard]] bool save_to_file(
        const std::filesystem::path& path,
        std::string& error) const;
    [[nodiscard]] const ProjectTarget* find_target(const std::string& target_name) const;
    [[nodiscard]] std::filesystem::path resolve_project_path(
        const std::string& relative,
        std::string& error) const;
};

[[nodiscard]] const char* project_target_type_name(ProjectTargetType type);

struct ProjectCreationResult {
    std::filesystem::path project_file;
    std::vector<std::filesystem::path> generated_files;
    bool success{false};
    ErrorCode error_code{ErrorCode::project_invalid};
    std::string error_message;
};

[[nodiscard]] ProjectCreationResult create_project_from_template(
    const std::string& template_name,
    const std::string& project_name,
    const std::filesystem::path& root_directory);

struct ProjectBuildProgress {
    TaskPhase phase{TaskPhase::preparing};
    std::string message;
    std::size_t completed_units{0};
    std::size_t total_units{0};
    std::size_t rebuilt_units{0};
    std::size_t skipped_units{0};
    std::uint64_t elapsed_milliseconds{0};
};

struct ProjectBuildRequest {
    std::filesystem::path project_file;
    std::filesystem::path toolchain_registry;
    std::string toolchain_id;
    BuildConfiguration configuration{BuildConfiguration::release};
    std::shared_ptr<std::atomic_bool> cancellation{};
    std::stop_token stop_token{};
    std::function<void(TaskPhase, std::string_view)> on_event{};
    std::function<void(const ProjectBuildProgress&)> on_progress{};
    ProcessOutputCallback on_standard_output{};
    ProcessOutputCallback on_standard_error{};
    std::uint32_t timeout_milliseconds{120U * 1000U};
    std::size_t max_parallel_compiles{0};
};

struct TargetBuildResult {
    std::string target_name;
    bool success{false};
    ErrorCode error_code{ErrorCode::internal_error};
    std::filesystem::path output_file;
    std::vector<std::string> rebuilt_units;
    std::vector<std::string> skipped_units;
    std::vector<Diagnostic> diagnostics;
    std::string standard_output;
    std::string standard_error;
    std::string error_message;
};

struct ProjectBuildResult {
    bool success{false};
    ErrorCode error_code{ErrorCode::internal_error};
    std::vector<TargetBuildResult> targets;
    std::string error_message;
};

class ProjectBuildService final {
public:
    [[nodiscard]] static ProjectBuildResult build(const ProjectBuildRequest& request);
    [[nodiscard]] static Status clean_status(
        const std::filesystem::path& project_file);
    [[nodiscard]] static bool clean(
        const std::filesystem::path& project_file,
        std::string& error);
};

class ProjectBuildTask final {
public:
    explicit ProjectBuildTask(ProjectBuildRequest request);
    ~ProjectBuildTask();
    ProjectBuildTask(const ProjectBuildTask&) = delete;
    ProjectBuildTask& operator=(const ProjectBuildTask&) = delete;

    bool start();
    bool execute_inline();
    void cancel();
    [[nodiscard]] TaskStatus status() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] std::optional<ProjectBuildResult> result() const;
    [[nodiscard]] ProjectBuildResult wait();
    [[nodiscard]] ProjectBuildResult wait_scheduled();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace crystal::ide
