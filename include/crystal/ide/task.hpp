#pragma once

#include <cstdint>
#include <string>

namespace crystal::ide {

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
    running,
    completed,
};

struct TaskEvent {
    std::uint64_t task_id{0};
    TaskPhase phase{TaskPhase::preparing};
    TaskStatus status{TaskStatus::pending};
    std::string message;
};

}  // namespace crystal::ide
