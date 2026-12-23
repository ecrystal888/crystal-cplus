#pragma once

#include <cstddef>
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
    std::size_t completed_units{0};
    std::size_t total_units{0};
    std::size_t rebuilt_units{0};
    std::size_t skipped_units{0};
    std::uint64_t elapsed_milliseconds{0};
};

struct TaskSnapshot {
    TaskId id{0};
    TaskKind kind{TaskKind::build};
    TaskStatus status{TaskStatus::pending};
    std::string label;
    std::size_t completed_units{0};
    std::size_t total_units{0};
    std::size_t rebuilt_units{0};
    std::size_t skipped_units{0};
    std::uint64_t elapsed_milliseconds{0};
};

}  // namespace crystal::ide
