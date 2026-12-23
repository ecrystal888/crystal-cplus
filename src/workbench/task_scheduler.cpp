#include "crystal/ide/task_scheduler.hpp"

#include <condition_variable>
#include <functional>
#include <map>
#include <mutex>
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
        static_cast<void>(task_->wait());
        return task_->status();
    }
    [[nodiscard]] TaskKind kind() const noexcept override { return kind_; }
    [[nodiscard]] const std::string& label() const noexcept override { return label_; }
    [[nodiscard]] std::shared_ptr<Task> task() const noexcept { return task_; }

private:
    std::shared_ptr<Task> task_;
    TaskKind kind_;
    std::string label_;
};

}  // namespace

struct TaskScheduler::State {
    mutable std::mutex mutex;
    std::map<TaskId, std::shared_ptr<TaskEntryBase>> entries;
    std::vector<TaskEvent> events;
    TaskId next_id{1};
};

TaskScheduler::TaskScheduler() : state_(std::make_shared<State>()) {}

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
        state_->events.push_back(TaskEvent{
            .task_id = id,
            .phase = TaskPhase::compiling,
            .status = TaskStatus::running,
            .message = label,
        });
    }
    task->start();
    std::jthread monitor([state = std::weak_ptr<State>(state_), task, id, label]() {
        static_cast<void>(task->wait());
        if (const auto locked = state.lock()) {
            const std::lock_guard event_lock(locked->mutex);
            locked->events.push_back(TaskEvent{
                .task_id = id,
                .phase = TaskPhase::completed,
                .status = task->status(),
                .message = label,
            });
        }
    });
    monitor.detach();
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
        state_->events.push_back(TaskEvent{
            .task_id = id,
            .phase = TaskPhase::compiling,
            .status = TaskStatus::running,
            .message = label,
        });
    }
    task->start();
    std::jthread monitor([state = std::weak_ptr<State>(state_), task, id, label]() {
        static_cast<void>(task->wait());
        if (const auto locked = state.lock()) {
            const std::lock_guard event_lock(locked->mutex);
            locked->events.push_back(TaskEvent{
                .task_id = id,
                .phase = TaskPhase::completed,
                .status = task->status(),
                .message = label,
            });
        }
    });
    monitor.detach();
    return {id, std::move(task)};
}

TaskSubmission<ProjectBuildTask> TaskScheduler::schedule_project_build(
    ProjectBuildRequest request,
    std::string label) {
    auto task = std::make_shared<ProjectBuildTask>(std::move(request));
    TaskId id = 0;
    {
        const std::lock_guard lock(state_->mutex);
        id = state_->next_id++;
        state_->entries[id] = std::make_shared<TaskEntry<ProjectBuildTask>>(
            task, TaskKind::project_build, label);
        state_->events.push_back(TaskEvent{
            .task_id = id,
            .phase = TaskPhase::preparing,
            .status = TaskStatus::running,
            .message = label,
        });
    }
    task->start();
    std::jthread monitor([state = std::weak_ptr<State>(state_), task, id, label]() {
        static_cast<void>(task->wait());
        if (const auto locked = state.lock()) {
            const std::lock_guard event_lock(locked->mutex);
            locked->events.push_back(TaskEvent{
                .task_id = id,
                .phase = TaskPhase::completed,
                .status = task->status(),
                .message = label,
            });
        }
    });
    monitor.detach();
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
        snapshots.push_back(TaskSnapshot{
            .id = id,
            .kind = entry->kind(),
            .status = entry->status(),
            .label = entry->label(),
        });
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
