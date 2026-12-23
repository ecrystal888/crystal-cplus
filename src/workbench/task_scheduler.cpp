#include "crystal/ide/task_scheduler.hpp"

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>

namespace crystal::ide {

namespace {

class TaskEntryBase {
public:
    virtual ~TaskEntryBase() = default;
    [[nodiscard]] virtual TaskStatus status() const = 0;
    virtual void cancel() = 0;
    [[nodiscard]] virtual TaskStatus wait() = 0;
    [[nodiscard]] virtual TaskKind kind() const noexcept = 0;
    [[nodiscard]] virtual const std::string& label() const noexcept = 0;
};

template <typename Task>
class TaskEntry final : public TaskEntryBase {
public:
    TaskEntry(std::shared_ptr<Task> task, TaskKind kind, std::string label)
        : task_(std::move(task)), kind_(kind), label_(std::move(label)) {}

    [[nodiscard]] TaskStatus status() const override { return task_->status(); }
    void cancel() override { task_->cancel(); }
    [[nodiscard]] TaskStatus wait() override {
        static_cast<void>(task_->wait_scheduled());
        return task_->status();
    }
    [[nodiscard]] TaskKind kind() const noexcept override { return kind_; }
    [[nodiscard]] const std::string& label() const noexcept override { return label_; }

private:
    std::shared_ptr<Task> task_;
    TaskKind kind_;
    std::string label_;
};

}  // namespace

struct TaskScheduler::State {
    using Work = std::function<void()>;

    explicit State(std::size_t worker_count) {
        workers.reserve(worker_count);
        for (std::size_t index = 0; index < worker_count; ++index) {
            workers.emplace_back([this](std::stop_token token) { worker_loop(token); });
        }
    }

    ~State() {
        for (const auto& [_, entry] : entries) {
            entry->cancel();
        }
        {
            const std::lock_guard lock(mutex);
            stopping = true;
        }
        for (auto& worker : workers) {
            worker.request_stop();
        }
        condition.notify_all();
    }

    void submit(Work work) {
        {
            const std::lock_guard lock(mutex);
            queue.push_back(std::move(work));
        }
        condition.notify_one();
    }

    void worker_loop(std::stop_token token) {
        while (!token.stop_requested()) {
            Work work;
            {
                std::unique_lock lock(mutex);
                condition.wait(lock, [this, &token]() {
                    return stopping || token.stop_requested() || !queue.empty();
                });
                if (stopping || token.stop_requested()) {
                    return;
                }
                work = std::move(queue.front());
                queue.pop_front();
            }
            work();
        }
    }

    mutable std::mutex mutex;
    std::condition_variable condition;
    std::map<TaskId, std::shared_ptr<TaskEntryBase>> entries;
    std::vector<TaskEvent> events;
    std::map<TaskId, TaskEvent> progress_events;
    std::deque<Work> queue;
    std::vector<std::jthread> workers;
    TaskId next_id{1};
    bool stopping{false};
};

namespace {

void publish(const std::shared_ptr<TaskScheduler::State>& state, TaskEvent event) {
    const std::lock_guard lock(state->mutex);
    state->events.push_back(std::move(event));
}

void publish_progress(
    const std::shared_ptr<TaskScheduler::State>& state,
    TaskEvent event) {
    const std::lock_guard lock(state->mutex);
    state->progress_events[event.task_id] = event;
    state->events.push_back(std::move(event));
}

template <typename Task>
void enqueue_task(
    const std::shared_ptr<TaskScheduler::State>& state,
    const std::shared_ptr<Task>& task,
    TaskId id,
    std::string label,
    TaskPhase running_phase) {
    state->submit([state, task, id, label = std::move(label), running_phase]() mutable {
        publish(state, TaskEvent{
            .task_id = id,
            .phase = running_phase,
            .status = TaskStatus::running,
            .message = label,
        });
        task->execute_inline();
        TaskEvent completed{
            .task_id = id,
            .phase = TaskPhase::completed,
            .status = task->status(),
            .message = label,
        };
        {
            const std::lock_guard lock(state->mutex);
            const auto progress = state->progress_events.find(id);
            if (progress != state->progress_events.end()) {
                completed.completed_units = progress->second.completed_units;
                completed.total_units = progress->second.total_units;
                completed.rebuilt_units = progress->second.rebuilt_units;
                completed.skipped_units = progress->second.skipped_units;
                completed.elapsed_milliseconds =
                    progress->second.elapsed_milliseconds;
            }
        }
        publish(state, std::move(completed));
    });
}

}  // namespace

TaskScheduler::TaskScheduler(std::size_t max_concurrent)
    : state_(std::make_shared<State>(
          std::max<std::size_t>(
              max_concurrent == 0
                  ? std::min<std::size_t>(
                        4,
                        static_cast<std::size_t>(std::max(
                            1U, std::thread::hardware_concurrency())))
                  : max_concurrent,
              1))) {}

TaskSubmission<BuildTask> TaskScheduler::schedule_build(
    BuildRequest request,
    std::string label) {
    auto task = std::make_shared<BuildTask>(std::move(request));
    TaskId id = 0;
    {
        const std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
        state_->entries[id] = std::make_shared<TaskEntry<BuildTask>>(
            task, TaskKind::build, label);
    }
    enqueue_task(state_, task, id, std::move(label), TaskPhase::compiling);
    return {id, std::move(task)};
}

TaskSubmission<CompileAndRunTask> TaskScheduler::schedule_compile_and_run(
    CompileAndRunRequest request,
    std::string label) {
    auto task = std::make_shared<CompileAndRunTask>(std::move(request));
    TaskId id = 0;
    {
        const std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
        state_->entries[id] = std::make_shared<TaskEntry<CompileAndRunTask>>(
            task, TaskKind::compile_and_run, label);
    }
    enqueue_task(state_, task, id, std::move(label), TaskPhase::compiling);
    return {id, std::move(task)};
}

TaskSubmission<ProjectBuildTask> TaskScheduler::schedule_project_build(
    ProjectBuildRequest request,
    std::string label) {
    TaskId id = 0;
    {
        const std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
    }
    auto original_event = std::move(request.on_event);
    auto original_progress = std::move(request.on_progress);
    request.on_event = {};
    request.on_progress =
        [state = state_,
         id,
         original_event = std::move(original_event),
         original_progress = std::move(original_progress)](
            const ProjectBuildProgress& progress) {
            publish_progress(state, TaskEvent{
                .task_id = id,
                .phase = progress.phase,
                .status = TaskStatus::running,
                .message = progress.message,
                .completed_units = progress.completed_units,
                .total_units = progress.total_units,
                .rebuilt_units = progress.rebuilt_units,
                .skipped_units = progress.skipped_units,
                .elapsed_milliseconds = progress.elapsed_milliseconds,
            });
            if (original_event) {
                original_event(progress.phase, progress.message);
            }
            if (original_progress) {
                original_progress(progress);
            }
        };
    auto task = std::make_shared<ProjectBuildTask>(std::move(request));
    {
        const std::lock_guard lock(state_->mutex);
        state_->entries[id] = std::make_shared<TaskEntry<ProjectBuildTask>>(
            task, TaskKind::project_build, label);
    }
    enqueue_task(state_, task, id, std::move(label), TaskPhase::preparing);
    return {id, std::move(task)};
}

TaskSubmission<RunTask> TaskScheduler::schedule_run(
    RunRequest request,
    std::string label) {
    auto task = std::make_shared<RunTask>(std::move(request));
    TaskId id = 0;
    {
        const std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
        state_->entries[id] = std::make_shared<TaskEntry<RunTask>>(
            task, TaskKind::run, label);
    }
    enqueue_task(state_, task, id, std::move(label), TaskPhase::running);
    return {id, std::move(task)};
}

bool TaskScheduler::cancel(TaskId id) {
    std::shared_ptr<TaskEntryBase> entry;
    {
        const std::lock_guard lock(state_->mutex);
        const auto iterator = state_->entries.find(id);
        if (iterator == state_->entries.end()) {
            return false;
        }
        entry = iterator->second;
    }
    entry->cancel();
    return true;
}

TaskStatus TaskScheduler::wait(TaskId id) {
    std::shared_ptr<TaskEntryBase> entry;
    {
        const std::lock_guard lock(state_->mutex);
        const auto iterator = state_->entries.find(id);
        if (iterator == state_->entries.end()) {
            return TaskStatus::failed;
        }
        entry = iterator->second;
    }
    return entry->wait();
}

std::vector<TaskSnapshot> TaskScheduler::tasks() const {
    std::vector<TaskSnapshot> snapshots;
    const std::lock_guard lock(state_->mutex);
    for (const auto& [id, entry] : state_->entries) {
        TaskSnapshot snapshot{
            .id = id,
            .kind = entry->kind(),
            .status = entry->status(),
            .label = entry->label(),
        };
        const auto progress = state_->progress_events.find(id);
        if (progress != state_->progress_events.end()) {
            snapshot.completed_units = progress->second.completed_units;
            snapshot.total_units = progress->second.total_units;
            snapshot.rebuilt_units = progress->second.rebuilt_units;
            snapshot.skipped_units = progress->second.skipped_units;
            snapshot.elapsed_milliseconds =
                progress->second.elapsed_milliseconds;
        }
        snapshots.push_back(std::move(snapshot));
    }
    return snapshots;
}

std::vector<TaskEvent> TaskScheduler::drain_events() {
    const std::lock_guard lock(state_->mutex);
    std::vector<TaskEvent> events = std::move(state_->events);
    state_->events.clear();
    return events;
}

}  // namespace crystal::ide
