#include "crystal/ide/workbench_session.hpp"

#include <utility>

namespace crystal::ide {

WorkbenchSession::WorkbenchSession(std::filesystem::path toolchain_registry_path)
    : toolchain_registry_path_(std::move(toolchain_registry_path)) {}

TaskSubmission<BuildTask> WorkbenchSession::build_file(
    BuildRequest request,
    std::string label) {
    return scheduler_.schedule_build(std::move(request), std::move(label));
}

TaskSubmission<CompileAndRunTask> WorkbenchSession::compile_and_run(
    CompileAndRunRequest request,
    std::string label) {
    return scheduler_.schedule_compile_and_run(std::move(request), std::move(label));
}

TaskSubmission<RunTask> WorkbenchSession::run_program(
    RunRequest request,
    std::string label) {
    return scheduler_.schedule_run(std::move(request), std::move(label));
}

TaskScheduler& WorkbenchSession::tasks() noexcept {
    return scheduler_;
}

const TaskScheduler& WorkbenchSession::tasks() const noexcept {
    return scheduler_;
}

const char* error_code_name(ErrorCode code) noexcept {
    switch (code) {
    case ErrorCode::invalid_argument: return "invalid_argument";
    case ErrorCode::not_found: return "not_found";
    case ErrorCode::conflict: return "conflict";
    case ErrorCode::path_escape: return "path_escape";
    case ErrorCode::unsupported: return "unsupported";
    case ErrorCode::io_error: return "io_error";
    case ErrorCode::process_launch_failed: return "process_launch_failed";
    case ErrorCode::process_timeout: return "process_timeout";
    case ErrorCode::cancelled: return "cancelled";
    case ErrorCode::build_failed: return "build_failed";
    case ErrorCode::execution_failed: return "execution_failed";
    case ErrorCode::project_invalid: return "project_invalid";
    case ErrorCode::toolchain_unavailable: return "toolchain_unavailable";
    case ErrorCode::internal_error: return "internal_error";
    }
    return "internal_error";
}

}  // namespace crystal::ide
