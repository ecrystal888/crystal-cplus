#pragma once

#include "crystal/ide/diagnostic.hpp"
#include "crystal/ide/error.hpp"
#include "crystal/ide/task.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace crystal::ide {

enum class ApplicationBuildConfiguration {
    debug,
    release,
};

enum class ApplicationToolchainOrigin {
    bundled,
    user,
    discovered,
};

enum class ApplicationProjectTargetType {
    executable,
    gui_executable,
    static_library,
    shared_library,
};

struct ApplicationToolchainProbe {
    std::filesystem::path root;
    std::optional<std::filesystem::path> gcc;
    std::optional<std::filesystem::path> gxx;
    std::optional<std::filesystem::path> gdb;
    std::optional<std::filesystem::path> gdbserver;
    std::optional<std::filesystem::path> make;
    std::optional<std::filesystem::path> windres;
    std::string gcc_version;
    std::string gxx_version;
    std::string gdb_version;
    std::string gdbserver_version;
    std::string make_version;
    std::string windres_version;
    std::string target;
    std::vector<std::string> missing_tools;
    std::vector<std::string> probe_errors;
    std::optional<ErrorCode> error_code;

    [[nodiscard]] bool ready() const noexcept {
        return gcc.has_value() && gxx.has_value()
            && !gcc_version.empty() && !gxx_version.empty();
    }

    [[nodiscard]] bool complete() const noexcept {
        return ready() && gdb.has_value() && gdbserver.has_value()
            && make.has_value() && windres.has_value()
            && missing_tools.empty() && probe_errors.empty();
    }
};

struct ApplicationToolchain {
    std::string id;
    std::string name;
    std::filesystem::path root;
    ApplicationToolchainOrigin origin{ApplicationToolchainOrigin::user};
    bool enabled{true};
    ApplicationToolchainProbe probe;
    std::vector<std::filesystem::path> trusted_include_directories;
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
};

struct ApplicationToolchainCatalog {
    std::vector<ApplicationToolchain> toolchains;
    std::string default_toolchain_id;
};

struct ApplicationToolchainRegistration {
    std::string id;
    std::string name;
    std::filesystem::path root;
    ApplicationToolchainOrigin origin{ApplicationToolchainOrigin::user};
    bool replace_existing{false};
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
    std::vector<std::filesystem::path> trusted_include_directories;
};

struct ApplicationToolchainUpdate {
    std::string id;
    std::optional<std::string> name;
    std::optional<std::filesystem::path> root;
    std::optional<std::vector<std::string>> debug_arguments;
    std::optional<std::vector<std::string>> release_arguments;
    std::optional<std::vector<std::filesystem::path>> trusted_include_directories;
};

struct ApplicationProjectTarget {
    std::string name;
    ApplicationProjectTargetType type{ApplicationProjectTargetType::executable};
    std::vector<std::string> source_files;
    std::vector<std::string> include_directories;
    std::vector<std::string> definitions;
    std::string output_name;
};

struct ApplicationProject {
    int schema_version{1};
    std::string name;
    std::filesystem::path root;
    std::filesystem::path project_file;
    std::vector<ApplicationProjectTarget> targets;
};

struct ApplicationFileBuildCommand {
    std::filesystem::path source;
    std::filesystem::path output;
    std::string toolchain_id;
    ApplicationBuildConfiguration configuration{ApplicationBuildConfiguration::release};
    std::vector<std::string> compiler_arguments;
    std::filesystem::path working_directory;
    std::uint32_t timeout_milliseconds{120U * 1000U};
    std::string label{"build"};
};

struct ApplicationRunCommand {
    std::filesystem::path executable;
    std::vector<std::string> arguments;
    std::filesystem::path working_directory;
    std::string standard_input;
    std::uint32_t timeout_milliseconds{60U * 1000U};
    std::string label{"run"};
};

struct ApplicationCompileAndRunCommand {
    ApplicationFileBuildCommand build;
    std::vector<std::string> run_arguments;
    std::filesystem::path run_working_directory;
    std::string run_standard_input;
    std::uint32_t run_timeout_milliseconds{60U * 1000U};
    std::string label{"compile and run"};
};

struct ApplicationProjectBuildCommand {
    std::string toolchain_id;
    ApplicationBuildConfiguration configuration{ApplicationBuildConfiguration::release};
    std::size_t max_parallel_compiles{0};
    std::string label{"project build"};
};

struct ApplicationProcessOutcome {
    bool started{false};
    bool timed_out{false};
    bool standard_output_truncated{false};
    bool standard_error_truncated{false};
    int exit_code{-1};
    std::optional<ErrorCode> error_code;
    std::string standard_output;
    std::string standard_error;
    std::string error_message;
};

struct ApplicationTargetOutcome {
    std::string target_name;
    bool success{false};
    std::optional<ErrorCode> error_code;
    std::filesystem::path output_file;
    std::vector<std::string> rebuilt_units;
    std::vector<std::string> skipped_units;
    std::vector<Diagnostic> diagnostics;
    std::string standard_output;
    std::string standard_error;
    std::string error_message;
};

struct ApplicationTaskOutcome {
    TaskId task_id{0};
    TaskKind kind{TaskKind::build};
    TaskStatus status{TaskStatus::pending};
    bool success{false};
    std::optional<ErrorCode> error_code;
    std::string error_message;
    std::vector<Diagnostic> diagnostics;
    std::optional<ApplicationProcessOutcome> build_process;
    std::optional<ApplicationProcessOutcome> run_process;
    std::vector<ApplicationTargetOutcome> targets;
};

enum class ApplicationOutputStream {
    standard_output,
    standard_error,
};

struct ApplicationOutputEvent {
    TaskId task_id{0};
    ApplicationOutputStream stream{ApplicationOutputStream::standard_output};
    std::string text;
};

// GUI-facing application boundary injected by the composition root. Task
// monitoring/polling methods are non-blocking and UI-thread friendly.
// Toolchain inspection/discovery/reprobe and project cleaning may perform
// process or disk work and must run on a GUI worker thread; implementations
// must not hold a lock that blocks task polling during such work.
class ApplicationPort {
public:
    virtual ~ApplicationPort() = default;

    [[nodiscard]] virtual Result<ApplicationToolchainCatalog> toolchain_catalog() = 0;
    [[nodiscard]] virtual Status add_toolchain(
        ApplicationToolchainRegistration registration) = 0;
    [[nodiscard]] virtual Status update_toolchain(
        ApplicationToolchainUpdate update) = 0;
    [[nodiscard]] virtual Status remove_toolchain(const std::string& id) = 0;
    [[nodiscard]] virtual Status set_toolchain_enabled(
        const std::string& id,
        bool enabled) = 0;
    [[nodiscard]] virtual Status select_default_toolchain(const std::string& id) = 0;
    [[nodiscard]] virtual Status reprobe_toolchain(const std::string& id) = 0;
    [[nodiscard]] virtual Result<std::size_t> discover_toolchains(
        std::vector<std::filesystem::path> search_paths) = 0;
    [[nodiscard]] virtual Result<ApplicationToolchainProbe> inspect_toolchain(
        const std::filesystem::path& root) = 0;

    [[nodiscard]] virtual Result<ApplicationProject> create_project(
        std::string template_name,
        std::string project_name,
        std::filesystem::path root) = 0;
    [[nodiscard]] virtual Result<ApplicationProject> open_project(
        std::filesystem::path project_file) = 0;
    [[nodiscard]] virtual Status clean_project(
        std::filesystem::path project_file) = 0;
    [[nodiscard]] virtual std::optional<std::filesystem::path> current_project() const = 0;

    [[nodiscard]] virtual Result<TaskId> build_file(
        ApplicationFileBuildCommand command) = 0;
    [[nodiscard]] virtual Result<TaskId> compile_and_run(
        ApplicationCompileAndRunCommand command) = 0;
    [[nodiscard]] virtual Result<TaskId> run_program(
        ApplicationRunCommand command) = 0;
    [[nodiscard]] virtual Result<TaskId> build_current_project(
        ApplicationProjectBuildCommand command) = 0;
    [[nodiscard]] virtual bool cancel_task(TaskId id) = 0;
    [[nodiscard]] virtual std::vector<TaskSnapshot> task_snapshots() = 0;
    [[nodiscard]] virtual std::vector<TaskEvent> drain_task_events() = 0;
    [[nodiscard]] virtual std::uint64_t dropped_task_events() const = 0;
    [[nodiscard]] virtual std::optional<ApplicationTaskOutcome> task_outcome(
        TaskId id) = 0;
    // Worker-thread output is copied into a bounded queue and drained on the UI thread.
    [[nodiscard]] virtual std::vector<ApplicationOutputEvent> drain_task_output() = 0;
    [[nodiscard]] virtual std::uint64_t dropped_task_output_events() const = 0;
    // Incremental input is available only when the command standard_input was empty.
    [[nodiscard]] virtual bool send_task_input(TaskId id, std::string bytes) = 0;
    [[nodiscard]] virtual bool close_task_input(TaskId id) = 0;
    [[nodiscard]] virtual std::size_t prune_tasks(std::size_t keep_recent) = 0;
};

}  // namespace crystal::ide
