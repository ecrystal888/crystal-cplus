#include "crystal/ide/task_scheduler.hpp"

#include <algorithm>
#include <deque>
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

private:
    std::shared_ptr<Task> task_;
    TaskKind kind_;
    std::string label_;
};

}  // namespace

struct TaskScheduler::State {
    using Work = std::function<void()>;

    explicit State(std::size_t configured_limit)
        : max_concurrent(configured_limit) {}

    std::vector<Work> enqueue(Work work) {
        const std::lock_guard lock(mutex);
        queue.push_back(std::move(work));
        return take_available_locked();
    }

    std::vector<Work> complete_one() {
        const std::lock_guard lock(mutex);
        if (active > 0) {
            --active;
        }
        return take_available_locked();
    }

    std::vector<Work> take_available_locked() {
        std::vector<Work> work;
        while (active < max_concurrent && !queue.empty()) {
            work.push_back(std::move(queue.front()));
            queue.pop_front();
            ++active;
        }
        return work;
    }

    mutable std::mutex mutex;
    std::map<TaskId, std::shared_ptr<TaskEntryBase>> entries;
    std::vector<TaskEvent> events;
    std::deque<Work> queue;
    std::size_t max_concurrent{1};
    std::size_t active{0};
    TaskId next_id{1};
};

namespace {

void publish(const std::shared_ptr<TaskScheduler::State>& state, TaskEvent event) {
    const std::lock_guard lock(state->mutex);
    state->events.push_back(std::move(event));
}

void run_launchers(std::vector<TaskScheduler::State::Work> launchers) {
    for (auto& launcher : launchers) {
        launcher();
    }
}

template <typename Task>
void launch_task(
    const std::shared_ptr<TaskScheduler::State>& state,
    const std::shared_ptr<Task>& task,
    TaskId id,
    const std::string& label,
    TaskPhase running_phase) {
    publish(state, TaskEvent{
        .task_id = id,
        .phase = running_phase,
        .status = TaskStatus::running,
        .message = label,
    });
    task->start();
    std::jthread monitor([state = std::weak_ptr<TaskScheduler::State>(state), task, id, label]() {
        static_cast<void>(task->wait());
        if (const auto locked = state.lock()) {
            publish(locked, TaskEvent{
                .task_id = id,
                .phase = TaskPhase::completed,
                .status = task->status(),
                .message = label,
            });
            run_launchers(locked->complete_one());
        }
    });
    monitor.detach();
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
    const auto lazy = std::weak_ptr<State>(state_);
    auto launches = state_->enqueue([lazy, task, id, label]() {
        if (const auto state = lazy.lock()) {
            launch_task(state, task, id, label, TaskPhase::compiling);
        }
    });
    run_launchers(std::move(launches));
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
    const auto lazy = std::weak_ptr<State>(state_);
    auto launches = state_->enqueue([lazy, task, id, label]() {
        if (const auto state = lazy.lock()) {
            launch_task(state, task, id, label, TaskPhase::compiling);
        }
    });
    run_launchers(std::move(launches));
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
    }
    const auto lazy = std::weak_ptr<State>(state_);
    auto launches = state_->enqueue([lazy, task, id, label]() {
        if (const auto state = lazy.lock()) {
            launch_task(state, task, id, label, TaskPhase::preparing);
        }
    });
    run_launchers(std::move(launches));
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
