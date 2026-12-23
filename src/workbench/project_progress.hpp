#pragma once

#include "crystal/ide/project.hpp"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

namespace crystal::ide::detail {

[[nodiscard]] std::size_t project_unit_count(const ProjectFile& project);

class ProjectProgressReporter final {
public:
    ProjectProgressReporter(
        const ProjectBuildRequest& request,
        std::size_t total_units);

    void emit(TaskPhase phase, std::string message);
    void cached_unit(std::string message);
    void finished_unit(std::string message, bool succeeded);

private:
    [[nodiscard]] std::uint64_t elapsed_milliseconds() const;

    const ProjectBuildRequest& request_;
    std::chrono::steady_clock::time_point started_;
    std::size_t total_units_{0};
    std::atomic<std::size_t> completed_units_{0};
    std::atomic<std::size_t> rebuilt_units_{0};
    std::atomic<std::size_t> skipped_units_{0};
    mutable std::mutex mutex_;
};

}  // namespace crystal::ide::detail
