#pragma once

#include <cstdint>
#include <string>

namespace crystal::ide {

using TaskId = std::uint64_t;

enum class TaskStatus {
    pending,
    running,
    succeeded,
    failed,
    cancelled,
};

enum class TaskPhase {
    preparing,
    compiling,
    linking,
    saving_state,
    running,
    completed,
};

enum class TaskKind {
    build,
    compile_and_run,
    run,
    project_build,
};

struct TaskEvent {
    TaskId task_id{0};
    TaskPhase phase{TaskPhase::preparing};
    TaskStatus status{TaskStatus::pending};
    std::string message;
};

struct TaskSnapshot {
    TaskId id{0};
    TaskKind kind{TaskKind::build};
    TaskStatus status{TaskStatus::pending};
    std::string label;
};

}  // namespace crystal::ide
