#pragma once

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/task.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace crystal::ide {

template <typename Task>
struct TaskSubmission {
    TaskId id{0};
    std::shared_ptr<Task> task;
};

class TaskScheduler final {
public:
    struct State;

    explicit TaskScheduler(
        std::size_t max_concurrent = 0,
        // Terminal task snapshots retained; values below 1 are clamped to 1.
        std::size_t history_limit = 256,
        // Undrained events retained; oldest events are dropped when full.
        std::size_t event_queue_limit = 4096,
        // Queued tasks accepted ahead of workers; values below 1 are clamped to 1.
        std::size_t pending_queue_limit = 1024);
    ~TaskScheduler();

    TaskScheduler(const TaskScheduler&) = delete;
    TaskScheduler& operator=(const TaskScheduler&) = delete;

    [[nodiscard]] TaskSubmission<BuildTask> schedule_build(
        BuildRequest request,
        std::string label = "build");
    [[nodiscard]] TaskSubmission<CompileAndRunTask> schedule_compile_and_run(
        CompileAndRunRequest request,
        std::string label = "compile and run");
    [[nodiscard]] TaskSubmission<RunTask> schedule_run(
        RunRequest request,
        std::string label = "run");
    [[nodiscard]] TaskSubmission<ProjectBuildTask> schedule_project_build(
        ProjectBuildRequest request,
        std::string label = "project build");

    [[nodiscard]] bool cancel(TaskId id);
    // Waits for terminal state plus completion event publication and pruning.
    // Unknown or already-pruned IDs return TaskStatus::failed.
    [[nodiscard]] TaskStatus wait(TaskId id);
    [[nodiscard]] std::vector<TaskSnapshot> tasks() const;
    [[nodiscard]] std::vector<TaskEvent> drain_events();
    [[nodiscard]] std::size_t pending_task_count() const;
    [[nodiscard]] std::size_t pending_task_limit() const;
    // Removes the oldest terminal tasks by TaskId and their progress records.
    [[nodiscard]] std::size_t prune_finished(std::size_t keep_recent);
    // Cumulative number of oldest events discarded at the queue limit.
    [[nodiscard]] std::uint64_t dropped_events() const;

private:
    std::shared_ptr<State> state_;
};

}  // namespace crystal::ide
