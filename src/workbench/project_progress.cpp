#include "project_progress.hpp"

#include <utility>

namespace crystal::ide::detail {

std::size_t project_unit_count(const ProjectFile& project) {
    std::size_t total = 0;
    for (const ProjectTarget& target : project.targets) {
        total += target.source_files.size();
    }
    return total;
}

ProjectProgressReporter::ProjectProgressReporter(
    const ProjectBuildRequest& request,
    std::size_t total_units)
    : request_(request),
      started_(std::chrono::steady_clock::now()),
      total_units_(total_units) {}

void ProjectProgressReporter::emit(
    TaskPhase phase,
    std::string message) {
    ProjectBuildProgress progress{
        .phase = phase,
        .message = std::move(message),
        .completed_units = completed_units_.load(),
        .total_units = total_units_,
        .rebuilt_units = rebuilt_units_.load(),
        .skipped_units = skipped_units_.load(),
        .elapsed_milliseconds = elapsed_milliseconds(),
    };
    const std::lock_guard lock(mutex_);
    if (request_.on_progress) {
        request_.on_progress(progress);
    }
    if (request_.on_event) {
        request_.on_event(progress.phase, progress.message);
    }
}

void ProjectProgressReporter::cached_unit(std::string message) {
    completed_units_.fetch_add(1);
    skipped_units_.fetch_add(1);
    emit(TaskPhase::compiling, std::move(message));
}

void ProjectProgressReporter::finished_unit(
    std::string message,
    bool succeeded) {
    completed_units_.fetch_add(1);
    if (succeeded) {
        rebuilt_units_.fetch_add(1);
    }
    emit(TaskPhase::compiling, std::move(message));
}

std::uint64_t ProjectProgressReporter::elapsed_milliseconds() const {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - started_)
            .count());
}

}  // namespace crystal::ide::detail
