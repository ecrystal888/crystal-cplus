#include "crystal/ide/application_runtime.hpp"

#include "application_contract_mapping.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

namespace crystal::ide {

namespace {

constexpr std::size_t task_output_event_limit = 4096;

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

class TaskOutputQueue final {
public:
    void push(
        TaskId task_id,
        ApplicationOutputStream stream,
        std::string_view text) {
        if (text.empty()) {
            return;
        }
        const std::lock_guard lock(mutex_);
        events_.push_back(ApplicationOutputEvent{
            .task_id = task_id,
            .stream = stream,
            .text = std::string(text),
        });
        while (events_.size() > task_output_event_limit) {
            events_.pop_front();
            ++dropped_;
        }
    }

    [[nodiscard]] std::vector<ApplicationOutputEvent> drain() {
        const std::lock_guard lock(mutex_);
        std::vector<ApplicationOutputEvent> events;
        events.reserve(events_.size());
        for (auto& event : events_) {
            events.push_back(std::move(event));
        }
        events_.clear();
        return events;
    }

    [[nodiscard]] std::uint64_t dropped() const {
        const std::lock_guard lock(mutex_);
        return dropped_;
    }

private:
    mutable std::mutex mutex_;
    std::deque<ApplicationOutputEvent> events_;
    std::uint64_t dropped_{0};
};

class TaskIdGate final {
public:
    void set(TaskId id) {
        {
            const std::lock_guard lock(mutex_);
            id_ = id;
        }
        condition_.notify_all();
    }

    [[nodiscard]] TaskId wait() const {
        std::unique_lock lock(mutex_);
        condition_.wait(lock, [this]() { return id_ != 0; });
        return id_;
    }

private:
    mutable std::mutex mutex_;
    mutable std::condition_variable condition_;
    TaskId id_{0};
};

struct OutputCapture {
    std::shared_ptr<TaskOutputQueue> queue;
    std::shared_ptr<TaskIdGate> gate;
    ProcessOutputCallback standard_output;
    ProcessOutputCallback standard_error;
};

OutputCapture make_output_capture(const std::shared_ptr<TaskOutputQueue>& queue) {
    auto gate = std::make_shared<TaskIdGate>();
    const auto make_callback =
        [queue, gate](ApplicationOutputStream stream) -> ProcessOutputCallback {
        return [queue, gate, stream](std::string_view chunk) {
            queue->push(gate->wait(), stream, chunk);
        };
    };
    return OutputCapture{
        .queue = queue,
        .gate = gate,
        .standard_output = make_callback(ApplicationOutputStream::standard_output),
        .standard_error = make_callback(ApplicationOutputStream::standard_error),
    };
}

class SessionApplicationPort final : public ApplicationPort {
public:
    explicit SessionApplicationPort(std::filesystem::path toolchain_registry_path)
        : output_queue_(std::make_shared<TaskOutputQueue>()),
          session_(std::move(toolchain_registry_path)) {}

    [[nodiscard]] Result<ApplicationToolchainCatalog> toolchain_catalog() override {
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
        ToolchainUpdate mapped;
        mapped.id = std::move(update.id);
        mapped.name = std::move(update.name);
        mapped.root = std::move(update.root);
        if (update.debug_arguments) {
            mapped.replace_debug_arguments = true;
            mapped.debug_arguments = std::move(*update.debug_arguments);
        }
        if (update.release_arguments) {
            mapped.replace_release_arguments = true;
            mapped.release_arguments = std::move(*update.release_arguments);
        }
        if (update.trusted_include_directories) {
            mapped.replace_trusted_include_directories = true;
            mapped.trusted_include_directories =
                std::move(*update.trusted_include_directories);
        }
        return session_.update_toolchain(std::move(mapped));
    }

    [[nodiscard]] Status remove_toolchain(const std::string& id) override {
        return session_.remove_toolchain(id);
    }

    [[nodiscard]] Status set_toolchain_enabled(
        const std::string& id,
        bool enabled) override {
        return session_.set_toolchain_enabled(id, enabled);
    }

    [[nodiscard]] Status select_default_toolchain(const std::string& id) override {
        return session_.select_default_toolchain(id);
    }

    [[nodiscard]] Status reprobe_toolchain(const std::string& id) override {
        return session_.reprobe_toolchain(id);
    }

    [[nodiscard]] Result<std::size_t> discover_toolchains(
        std::vector<std::filesystem::path> search_paths) override {
        return session_.discover_toolchains(search_paths);
    }

    [[nodiscard]] Result<ApplicationToolchainProbe> inspect_toolchain(
        const std::filesystem::path& root) override {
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
        const auto opened = session_.open_project(project_file);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        const auto active_path = session_.current_project();
        return detail::map_project(
            *opened, active_path.value_or(std::move(project_file)));
    }

    [[nodiscard]] Status clean_project(
        std::filesystem::path project_file) override {
        return session_.clean_project(std::move(project_file));
    }

    [[nodiscard]] std::optional<std::filesystem::path> current_project() const override {
        return session_.current_project();
    }

    [[nodiscard]] Result<TaskId> build_file(
        ApplicationFileBuildCommand command) override {
        if (const auto error = queue_error()) {
            return std::unexpected(*error);
        }
        auto configured = configure_file_build(session_, command);
        if (!configured) {
            return std::unexpected(configured.error());
        }
        OutputCapture capture = make_output_capture(output_queue_);
        BuildRequest request = std::move(*configured);
        request.on_standard_output = capture.standard_output;
        request.on_standard_error = capture.standard_error;
        auto submission = session_.build_file(std::move(request), command.label);
        const TaskId id = submission.id;
        capture.gate->set(id);
        track_task(id, detail::TrackedSubmission{std::move(submission)}, {});
        return id;
    }

    [[nodiscard]] Result<TaskId> compile_and_run(
        ApplicationCompileAndRunCommand command) override {
        if (const auto error = queue_error()) {
            return std::unexpected(*error);
        }
        auto configured = configure_file_build(session_, command.build);
        if (!configured) {
            return std::unexpected(configured.error());
        }
        OutputCapture capture = make_output_capture(output_queue_);
        CompileAndRunRequest request;
        request.build = std::move(*configured);
        request.build.on_standard_output = capture.standard_output;
        request.build.on_standard_error = capture.standard_error;
        request.run.arguments = std::move(command.run_arguments);
        request.run.working_directory = std::move(command.run_working_directory);
        request.run.timeout_milliseconds = command.run_timeout_milliseconds;
        request.run.on_standard_output = capture.standard_output;
        request.run.on_standard_error = capture.standard_error;
        std::shared_ptr<ProcessInputBuffer> input_stream;
        if (command.run_standard_input.empty()) {
            input_stream = std::make_shared<ProcessInputBuffer>();
            request.run.input_stream = input_stream;
        } else {
            request.run.standard_input = std::move(command.run_standard_input);
        }
        auto submission = session_.compile_and_run(
            std::move(request), std::move(command.label));
        const TaskId id = submission.id;
        capture.gate->set(id);
        track_task(
            id,
            detail::TrackedSubmission{std::move(submission)},
            std::move(input_stream));
        return id;
    }

    [[nodiscard]] Result<TaskId> run_program(
        ApplicationRunCommand command) override {
        if (const auto error = queue_error()) {
            return std::unexpected(*error);
        }
        OutputCapture capture = make_output_capture(output_queue_);
        RunRequest request;
        request.executable = std::move(command.executable);
        request.arguments = std::move(command.arguments);
        request.working_directory = std::move(command.working_directory);
        request.timeout_milliseconds = command.timeout_milliseconds;
        request.on_standard_output = capture.standard_output;
        request.on_standard_error = capture.standard_error;
        std::shared_ptr<ProcessInputBuffer> input_stream;
        if (command.standard_input.empty()) {
            input_stream = std::make_shared<ProcessInputBuffer>();
            request.input_stream = input_stream;
        } else {
            request.standard_input = std::move(command.standard_input);
        }
        auto submission = session_.run_program(
            std::move(request), std::move(command.label));
        const TaskId id = submission.id;
        capture.gate->set(id);
        track_task(
            id,
            detail::TrackedSubmission{std::move(submission)},
            std::move(input_stream));
        return id;
    }

    [[nodiscard]] Result<TaskId> build_current_project(
        ApplicationProjectBuildCommand command) override {
        if (const auto error = queue_error()) {
            return std::unexpected(*error);
        }
        OutputCapture capture = make_output_capture(output_queue_);
        auto submission = session_.build_current_project(
            std::move(command.toolchain_id),
            to_domain(command.configuration),
            std::move(command.label),
            command.max_parallel_compiles,
            capture.standard_output,
            capture.standard_error);
        if (!submission) {
            return std::unexpected(submission.error());
        }
        const TaskId id = submission->id;
        capture.gate->set(id);
        track_task(id, detail::TrackedSubmission{std::move(*submission)}, {});
        return id;
    }

    [[nodiscard]] bool cancel_task(TaskId id) override {
        return session_.tasks().cancel(id);
    }

    [[nodiscard]] std::vector<TaskSnapshot> task_snapshots() override {
        auto snapshots = session_.tasks().tasks();
        const std::lock_guard lock(tracked_mutex_);
        synchronize_tracked_locked(snapshots);
        return snapshots;
    }

    [[nodiscard]] std::vector<TaskEvent> drain_task_events() override {
        auto events = session_.tasks().drain_events();
        const auto snapshots = session_.tasks().tasks();
        const std::lock_guard lock(tracked_mutex_);
        synchronize_tracked_locked(snapshots);
        return events;
    }

    [[nodiscard]] std::uint64_t dropped_task_events() const override {
        return session_.tasks().dropped_events();
    }

    [[nodiscard]] std::optional<ApplicationTaskOutcome> task_outcome(
        TaskId id) override {
        const auto snapshots = session_.tasks().tasks();
        const std::lock_guard lock(tracked_mutex_);
        synchronize_tracked_locked(snapshots);
        const auto iterator = tracked_.find(id);
        if (iterator == tracked_.end()) {
            return std::nullopt;
        }
        if (!detail::terminal_status(detail::tracked_status(iterator->second))) {
            return std::nullopt;
        }
        return detail::tracked_outcome(iterator->second);
    }

    [[nodiscard]] std::vector<ApplicationOutputEvent> drain_task_output() override {
        return output_queue_->drain();
    }

    [[nodiscard]] std::uint64_t dropped_task_output_events() const override {
        return output_queue_->dropped();
    }

    [[nodiscard]] bool send_task_input(TaskId id, std::string bytes) override {
        std::shared_ptr<ProcessInputBuffer> input_stream;
        {
            const std::lock_guard lock(tracked_mutex_);
            const auto iterator = input_streams_.find(id);
            if (iterator == input_streams_.end()) {
                return false;
            }
            input_stream = iterator->second;
        }
        return input_stream != nullptr && input_stream->write(std::move(bytes));
    }

    [[nodiscard]] bool close_task_input(TaskId id) override {
        std::shared_ptr<ProcessInputBuffer> input_stream;
        {
            const std::lock_guard lock(tracked_mutex_);
            const auto iterator = input_streams_.find(id);
            if (iterator == input_streams_.end()) {
                return false;
            }
            input_stream = iterator->second;
        }
        if (input_stream == nullptr) {
            return false;
        }
        input_stream->close();
        return true;
    }

    [[nodiscard]] std::size_t prune_tasks(std::size_t keep_recent) override {
        const std::size_t removed = session_.tasks().prune_finished(keep_recent);
        const auto snapshots = session_.tasks().tasks();
        const std::lock_guard lock(tracked_mutex_);
        synchronize_tracked_locked(snapshots);
        return removed;
    }

private:
    [[nodiscard]] std::optional<Error> queue_error() const {
        const auto& scheduler = session_.tasks();
        if (scheduler.pending_task_count() < scheduler.pending_task_limit()) {
            return std::nullopt;
        }
        return Error{
            ErrorCode::conflict,
            "task pending queue limit reached",
        };
    }

    void track_task(
        TaskId id,
        detail::TrackedSubmission submission,
        std::shared_ptr<ProcessInputBuffer> input_stream) {
        const auto snapshots = session_.tasks().tasks();
        const std::lock_guard lock(tracked_mutex_);
        tracked_.emplace(id, std::move(submission));
        if (input_stream) {
            input_streams_.emplace(id, std::move(input_stream));
        }
        synchronize_tracked_locked(snapshots);
    }

    void synchronize_tracked_locked(const std::vector<TaskSnapshot>& snapshots) {
        std::set<TaskId> retained;
        for (const TaskSnapshot& snapshot : snapshots) {
            retained.insert(snapshot.id);
        }
        for (auto iterator = tracked_.begin(); iterator != tracked_.end();) {
            if (!retained.contains(iterator->first)) {
                input_streams_.erase(iterator->first);
                iterator = tracked_.erase(iterator);
            } else {
                ++iterator;
            }
        }
    }

    mutable std::mutex tracked_mutex_;
    std::map<TaskId, detail::TrackedSubmission> tracked_;
    std::map<TaskId, std::shared_ptr<ProcessInputBuffer>> input_streams_;
    std::shared_ptr<TaskOutputQueue> output_queue_;
    WorkbenchSession session_;
};

}  // namespace

std::unique_ptr<ApplicationPort> create_workbench_application(
    std::filesystem::path toolchain_registry_path) {
    return std::make_unique<SessionApplicationPort>(
        std::move(toolchain_registry_path));
}

}  // namespace crystal::ide
