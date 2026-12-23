#include "crystal/ide/application_runtime.hpp"

#include "application_contract_mapping.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <map>
#include <mutex>
#include <set>
#include <utility>

namespace crystal::ide {

namespace {

BuildConfiguration to_domain(ApplicationBuildConfiguration configuration) noexcept {
    return configuration == ApplicationBuildConfiguration::debug
               ? BuildConfiguration::debug
               : BuildConfiguration::release;
}

ToolchainSource to_domain(ApplicationToolchainOrigin source) noexcept {
    switch (source) {
    case ApplicationToolchainOrigin::bundled: return ToolchainSource::bundled;
    case ApplicationToolchainOrigin::user: return ToolchainSource::user;
    case ApplicationToolchainOrigin::discovered: return ToolchainSource::discovered;
    }
    return ToolchainSource::user;
}

Result<BuildRequest> configure_file_build(
    WorkbenchSession& session,
    const ApplicationFileBuildCommand& command) {
    BuildRequest request;
    request.source = command.source;
    request.output = command.output;
    request.configuration = to_domain(command.configuration);
    request.compiler_arguments = command.compiler_arguments;
    request.working_directory = command.working_directory;
    request.timeout_milliseconds = command.timeout_milliseconds;
    return session.configure_file_build(std::move(request), command.toolchain_id);
}

class SessionApplicationPort final : public ApplicationPort {
public:
    explicit SessionApplicationPort(std::filesystem::path toolchain_registry_path)
        : session_(std::move(toolchain_registry_path)) {}

    [[nodiscard]] Result<ApplicationToolchainCatalog> toolchain_catalog() override {
        const std::lock_guard lock(mutex_);
        const auto catalog = session_.toolchain_catalog();
        if (!catalog) {
            return std::unexpected(catalog.error());
        }
        ApplicationToolchainCatalog mapped{
            .toolchains = {},
            .default_toolchain_id = catalog->default_toolchain_id,
        };
        mapped.toolchains.reserve(catalog->toolchains.size());
        for (const ToolchainDefinition& definition : catalog->toolchains) {
            mapped.toolchains.push_back(detail::map_toolchain(definition));
        }
        return mapped;
    }

    [[nodiscard]] Status add_toolchain(
        ApplicationToolchainRegistration registration) override {
        const std::lock_guard lock(mutex_);
        ToolchainRegistration mapped{
            .id = std::move(registration.id),
            .name = std::move(registration.name),
            .root = std::move(registration.root),
            .source = to_domain(registration.origin),
            .replace_existing = registration.replace_existing,
            .debug_arguments = std::move(registration.debug_arguments),
            .release_arguments = std::move(registration.release_arguments),
            .trusted_include_directories =
                std::move(registration.trusted_include_directories),
        };
        return session_.add_toolchain(std::move(mapped));
    }

    [[nodiscard]] Status update_toolchain(
        ApplicationToolchainUpdate update) override {
        const std::lock_guard lock(mutex_);
        ToolchainUpdate mapped{
            .id = std::move(update.id),
            .name = std::move(update.name),
            .root = std::move(update.root),
            .debug_arguments = std::move(update.debug_arguments),
            .release_arguments = std::move(update.release_arguments),
            .trusted_include_directories =
                std::move(update.trusted_include_directories),
        };
        return session_.update_toolchain(std::move(mapped));
    }

    [[nodiscard]] Status remove_toolchain(const std::string& id) override {
        const std::lock_guard lock(mutex_);
        return session_.remove_toolchain(id);
    }

    [[nodiscard]] Status set_toolchain_enabled(
        const std::string& id,
        bool enabled) override {
        const std::lock_guard lock(mutex_);
        return session_.set_toolchain_enabled(id, enabled);
    }

    [[nodiscard]] Status select_default_toolchain(const std::string& id) override {
        const std::lock_guard lock(mutex_);
        return session_.select_default_toolchain(id);
    }

    [[nodiscard]] Status reprobe_toolchain(const std::string& id) override {
        const std::lock_guard lock(mutex_);
        return session_.reprobe_toolchain(id);
    }

    [[nodiscard]] Result<std::size_t> discover_toolchains(
        std::vector<std::filesystem::path> search_paths) override {
        const std::lock_guard lock(mutex_);
        return session_.discover_toolchains(search_paths);
    }

    [[nodiscard]] Result<ApplicationToolchainProbe> inspect_toolchain(
        const std::filesystem::path& root) override {
        const std::lock_guard lock(mutex_);
        const auto inspected = session_.inspect_toolchain(root);
        if (!inspected) {
            return std::unexpected(inspected.error());
        }
        return detail::map_toolchain_probe(*inspected);
    }

    [[nodiscard]] Result<ApplicationProject> create_project(
        std::string template_name,
        std::string project_name,
        std::filesystem::path root) override {
        const std::lock_guard lock(mutex_);
        const auto created = session_.create_project(
            std::move(template_name), std::move(project_name), std::move(root));
        if (!created) {
            return std::unexpected(created.error());
        }
        return detail::map_project(
            *created, created->root / "project.crystal.json");
    }

    [[nodiscard]] Result<ApplicationProject> open_project(
        std::filesystem::path project_file) override {
        const std::lock_guard lock(mutex_);
        const auto opened = session_.open_project(std::move(project_file));
        if (!opened) {
            return std::unexpected(opened.error());
        }
        return detail::map_project(
            *opened, opened->root / "project.crystal.json");
    }

    [[nodiscard]] Status clean_project(
        std::filesystem::path project_file) override {
        const std::lock_guard lock(mutex_);
        return session_.clean_project(std::move(project_file));
    }

    [[nodiscard]] std::optional<std::filesystem::path> current_project() const override {
        const std::lock_guard lock(mutex_);
        return session_.current_project();
    }

    [[nodiscard]] Result<TaskId> build_file(
        ApplicationFileBuildCommand command) override {
        const std::lock_guard lock(mutex_);
        const auto configured = configure_file_build(session_, command);
        if (!configured) {
            return std::unexpected(configured.error());
        }
        auto submission = session_.build_file(*configured, command.label);
        const TaskId id = submission.id;
        tracked_.emplace(id, detail::TrackedSubmission{std::move(submission)});
        synchronize_tracked_locked();
        return id;
    }

    [[nodiscard]] Result<TaskId> compile_and_run(
        ApplicationCompileAndRunCommand command) override {
        const std::lock_guard lock(mutex_);
        const auto configured = configure_file_build(session_, command.build);
        if (!configured) {
            return std::unexpected(configured.error());
        }
        CompileAndRunRequest request;
        request.build = std::move(*configured);
        request.run.arguments = std::move(command.run_arguments);
        request.run.working_directory = std::move(command.run_working_directory);
        request.run.standard_input = std::move(command.run_standard_input);
        request.run.timeout_milliseconds = command.run_timeout_milliseconds;
        auto submission = session_.compile_and_run(
            std::move(request), std::move(command.label));
        const TaskId id = submission.id;
        tracked_.emplace(id, detail::TrackedSubmission{std::move(submission)});
        synchronize_tracked_locked();
        return id;
    }

    [[nodiscard]] Result<TaskId> run_program(
        ApplicationRunCommand command) override {
        const std::lock_guard lock(mutex_);
        RunRequest request;
        request.executable = std::move(command.executable);
        request.arguments = std::move(command.arguments);
        request.working_directory = std::move(command.working_directory);
        request.standard_input = std::move(command.standard_input);
        request.timeout_milliseconds = command.timeout_milliseconds;
        auto submission = session_.run_program(
            std::move(request), std::move(command.label));
        const TaskId id = submission.id;
        tracked_.emplace(id, detail::TrackedSubmission{std::move(submission)});
        synchronize_tracked_locked();
        return id;
    }

    [[nodiscard]] Result<TaskId> build_current_project(
        ApplicationProjectBuildCommand command) override {
        const std::lock_guard lock(mutex_);
        auto submission = session_.build_current_project(
            std::move(command.toolchain_id),
            to_domain(command.configuration),
            std::move(command.label),
            command.max_parallel_compiles);
        if (!submission) {
            return std::unexpected(submission.error());
        }
        const TaskId id = submission->id;
        tracked_.emplace(id, detail::TrackedSubmission{std::move(*submission)});
        synchronize_tracked_locked();
        return id;
    }

    [[nodiscard]] bool cancel_task(TaskId id) override {
        const std::lock_guard lock(mutex_);
        return session_.tasks().cancel(id);
    }

    [[nodiscard]] std::vector<TaskSnapshot> task_snapshots() override {
        const std::lock_guard lock(mutex_);
        auto snapshots = session_.tasks().tasks();
        synchronize_tracked_locked(snapshots);
        return snapshots;
    }

    [[nodiscard]] std::vector<TaskEvent> drain_task_events() override {
        const std::lock_guard lock(mutex_);
        auto events = session_.tasks().drain_events();
        synchronize_tracked_locked();
        return events;
    }

    [[nodiscard]] std::uint64_t dropped_task_events() const override {
        const std::lock_guard lock(mutex_);
        return session_.tasks().dropped_events();
    }

    [[nodiscard]] std::optional<ApplicationTaskOutcome> task_outcome(
        TaskId id) override {
        const std::lock_guard lock(mutex_);
        synchronize_tracked_locked();
        const auto iterator = tracked_.find(id);
        if (iterator == tracked_.end()) {
            return std::nullopt;
        }
        if (!detail::terminal_status(detail::tracked_status(iterator->second))) {
            return std::nullopt;
        }
        return detail::tracked_outcome(iterator->second);
    }

    [[nodiscard]] std::size_t prune_tasks(std::size_t keep_recent) override {
        const std::lock_guard lock(mutex_);
        const std::size_t removed = session_.tasks().prune_finished(keep_recent);
        synchronize_tracked_locked();
        return removed;
    }

private:
    void synchronize_tracked_locked() {
        synchronize_tracked_locked(session_.tasks().tasks());
    }

    void synchronize_tracked_locked(const std::vector<TaskSnapshot>& snapshots) {
        std::set<TaskId> retained;
        for (const TaskSnapshot& snapshot : snapshots) {
            retained.insert(snapshot.id);
        }
        for (auto iterator = tracked_.begin(); iterator != tracked_.end();) {
            if (!retained.contains(iterator->first)) {
                iterator = tracked_.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }

    mutable std::mutex mutex_;
    WorkbenchSession session_;
    std::map<TaskId, detail::TrackedSubmission> tracked_;
};

}  // namespace

std::unique_ptr<ApplicationPort> create_workbench_application(
    std::filesystem::path toolchain_registry_path) {
    return std::make_unique<SessionApplicationPort>(
        std::move(toolchain_registry_path));
}

}  // namespace crystal::ide
