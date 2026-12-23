#pragma once

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/task.hpp"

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

    explicit TaskScheduler(std::size_t max_concurrent = 0);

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
    [[nodiscard]] TaskStatus wait(TaskId id);
    [[nodiscard]] std::vector<TaskSnapshot> tasks() const;
    [[nodiscard]] std::vector<TaskEvent> drain_events();

private:
    std::shared_ptr<State> state_;
};

}  // namespace crystal::ide
