#include "application_contract_mapping.hpp"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crystal::ide::detail {

namespace {

ApplicationToolchainOrigin from_domain(ToolchainSource source) noexcept {
    switch (source) {
    case ToolchainSource::bundled: return ApplicationToolchainOrigin::bundled;
    case ToolchainSource::user: return ApplicationToolchainOrigin::user;
    case ToolchainSource::discovered: return ApplicationToolchainOrigin::discovered;
    }
    return ApplicationToolchainOrigin::user;
}

ApplicationProjectTargetType from_domain(ProjectTargetType type) noexcept {
    switch (type) {
    case ProjectTargetType::executable:
        return ApplicationProjectTargetType::executable;
    case ProjectTargetType::gui_executable:
        return ApplicationProjectTargetType::gui_executable;
    case ProjectTargetType::static_library:
        return ApplicationProjectTargetType::static_library;
    case ProjectTargetType::shared_library:
        return ApplicationProjectTargetType::shared_library;
    }
    return ApplicationProjectTargetType::executable;
}

std::vector<std::string> profile_arguments(
    const std::vector<BuildProfile>& profiles,
    std::string_view name) {
    const auto profile = std::find_if(
        profiles.begin(), profiles.end(),
        [name](const BuildProfile& candidate) { return candidate.name == name; });
    return profile == profiles.end() ? std::vector<std::string>{}
                                     : profile->compiler_arguments;
}

ApplicationProcessOutcome map_process(const ProcessResult& process) {
    ApplicationProcessOutcome outcome{
        .started = process.started,
        .timed_out = process.timed_out,
        .standard_output_truncated = process.standard_output_truncated,
        .standard_error_truncated = process.standard_error_truncated,
        .exit_code = process.exit_code,
        .error_code = std::nullopt,
        .standard_output = process.standard_output,
        .standard_error = process.standard_error,
        .error_message = process.error_message,
    };
    const bool succeeded = process.started && !process.timed_out
        && process.termination_reason == ProcessTerminationReason::exited
        && process.exit_code == 0;
    if (!succeeded
        && (process.error_code != ErrorCode::internal_error
            || !process.error_message.empty())) {
        outcome.error_code = process.error_code;
    }
    return outcome;
}

std::optional<ErrorCode> failure_code(
    bool success,
    TaskStatus status,
    ErrorCode domain_code) noexcept {
    if (success) {
        return std::nullopt;
    }
    if (status == TaskStatus::cancelled && domain_code == ErrorCode::internal_error) {
        return ErrorCode::cancelled;
    }
    return domain_code;
}

ApplicationTaskOutcome map_build_outcome(
    TaskId id,
    TaskStatus status,
    const BuildTask& task) {
    ApplicationTaskOutcome outcome;
    outcome.task_id = id;
    outcome.kind = TaskKind::build;
    outcome.status = status;
    const auto result = task.result();
    if (!result) {
        outcome.error_code = failure_code(false, status, ErrorCode::internal_error);
        outcome.error_message = "build task result is unavailable";
        return outcome;
    }
    outcome.success = result->success && status == TaskStatus::succeeded;
    outcome.error_code = failure_code(outcome.success, status, result->error_code);
    outcome.error_message = result->error_message;
    outcome.diagnostics = result->diagnostics;
    outcome.build_process = map_process(result->process);
    return outcome;
}

ApplicationTaskOutcome map_run_outcome(
    TaskId id,
    TaskStatus status,
    const RunTask& task) {
    ApplicationTaskOutcome outcome;
    outcome.task_id = id;
    outcome.kind = TaskKind::run;
    outcome.status = status;
    const auto result = task.result();
    if (!result) {
        outcome.error_code = failure_code(false, status, ErrorCode::internal_error);
        outcome.error_message = "run task result is unavailable";
        return outcome;
    }
    outcome.success = status == TaskStatus::succeeded;
    outcome.error_code = failure_code(outcome.success, status, result->error_code);
    outcome.error_message = result->error_message;
    outcome.run_process = map_process(*result);
    return outcome;
}

ApplicationTaskOutcome map_compile_and_run_outcome(
    TaskId id,
    TaskStatus status,
    const CompileAndRunTask& task) {
    ApplicationTaskOutcome outcome;
    outcome.task_id = id;
    outcome.kind = TaskKind::compile_and_run;
    outcome.status = status;
    const auto result = task.result();
    if (!result) {
        outcome.error_code = failure_code(false, status, ErrorCode::internal_error);
        outcome.error_message = "compile-and-run task result is unavailable";
        return outcome;
    }
    outcome.success = result->success && status == TaskStatus::succeeded;
    outcome.error_code = failure_code(outcome.success, status, result->error_code);
    outcome.error_message = result->error_message;
    outcome.diagnostics = result->build.diagnostics;
    outcome.build_process = map_process(result->build.process);
    if (result->run) {
        outcome.run_process = map_process(*result->run);
    }
    return outcome;
}

ApplicationTaskOutcome map_project_outcome(
    TaskId id,
    TaskStatus status,
    const ProjectBuildTask& task) {
    ApplicationTaskOutcome outcome;
    outcome.task_id = id;
    outcome.kind = TaskKind::project_build;
    outcome.status = status;
    const auto result = task.result();
    if (!result) {
        outcome.error_code = failure_code(false, status, ErrorCode::internal_error);
        outcome.error_message = "project build task result is unavailable";
        return outcome;
    }
    outcome.success = result->success && status == TaskStatus::succeeded;
    outcome.error_code = failure_code(outcome.success, status, result->error_code);
    outcome.error_message = result->error_message;
    outcome.targets.reserve(result->targets.size());
    for (const TargetBuildResult& target : result->targets) {
        outcome.diagnostics.insert(
            outcome.diagnostics.end(),
            target.diagnostics.begin(),
            target.diagnostics.end());
        outcome.targets.push_back(ApplicationTargetOutcome{
            .target_name = target.target_name,
            .success = target.success,
            .error_code = target.success
                              ? std::nullopt
                              : std::optional<ErrorCode>{target.error_code},
            .output_file = target.output_file,
            .rebuilt_units = target.rebuilt_units,
            .skipped_units = target.skipped_units,
            .diagnostics = target.diagnostics,
            .standard_output = target.standard_output,
            .standard_error = target.standard_error,
            .error_message = target.error_message,
        });
    }
    return outcome;
}

}  // namespace

ApplicationToolchainProbe map_toolchain_probe(const ToolchainInfo& info) {
    return ApplicationToolchainProbe{
        .root = info.root,
        .gcc = info.gcc,
        .gxx = info.gxx,
        .gdb = info.gdb,
        .gdbserver = info.gdbserver,
        .make = info.make,
        .windres = info.windres,
        .gcc_version = info.gcc_version,
        .gxx_version = info.gxx_version,
        .gdb_version = info.gdb_version,
        .gdbserver_version = info.gdbserver_version,
        .make_version = info.make_version,
        .windres_version = info.windres_version,
        .target = info.target,
        .missing_tools = info.missing_tools,
        .probe_errors = info.probe_errors,
        .error_code = info.error_code,
    };
}

ApplicationToolchain map_toolchain(const ToolchainDefinition& definition) {
    return ApplicationToolchain{
        .id = definition.id,
        .name = definition.name,
        .root = definition.root,
        .origin = from_domain(definition.source),
        .enabled = definition.enabled,
        .probe = map_toolchain_probe(definition.probe),
        .trusted_include_directories = definition.trusted_include_directories,
        .debug_arguments = profile_arguments(definition.profiles, "debug"),
        .release_arguments = profile_arguments(definition.profiles, "release"),
    };
}

ApplicationProject map_project(
    const ProjectFile& project,
    std::filesystem::path project_file) {
    ApplicationProject mapped;
    mapped.schema_version = project.schema_version;
    mapped.name = project.name;
    mapped.root = project.root;
    mapped.project_file = std::move(project_file);
    mapped.targets.reserve(project.targets.size());
    for (const ProjectTarget& target : project.targets) {
        mapped.targets.push_back(ApplicationProjectTarget{
            .name = target.name,
            .type = from_domain(target.type),
            .source_files = target.source_files,
            .include_directories = target.include_directories,
            .definitions = target.definitions,
            .output_name = target.output_name,
        });
    }
    return mapped;
}

TaskId tracked_task_id(const TrackedSubmission& submission) {
    return std::visit(
        [](const auto& value) { return value.id; }, submission);
}

TaskStatus tracked_status(const TrackedSubmission& submission) {
    if (const auto* value = std::get_if<TaskSubmission<BuildTask>>(&submission)) {
        return value->task->status();
    }
    if (const auto* value = std::get_if<TaskSubmission<CompileAndRunTask>>(&submission)) {
        return value->task->status();
    }
    if (const auto* value = std::get_if<TaskSubmission<RunTask>>(&submission)) {
        return value->task->status();
    }
    return std::get<TaskSubmission<ProjectBuildTask>>(submission).task->status();
}

bool terminal_status(TaskStatus status) noexcept {
    return status == TaskStatus::succeeded || status == TaskStatus::failed
        || status == TaskStatus::cancelled;
}

ApplicationTaskOutcome tracked_outcome(const TrackedSubmission& submission) {
    const TaskId id = tracked_task_id(submission);
    const TaskStatus status = tracked_status(submission);
    if (const auto* value = std::get_if<TaskSubmission<BuildTask>>(&submission)) {
        return map_build_outcome(id, status, *value->task);
    }
    if (const auto* value =
            std::get_if<TaskSubmission<CompileAndRunTask>>(&submission)) {
        return map_compile_and_run_outcome(id, status, *value->task);
    }
    if (const auto* value = std::get_if<TaskSubmission<RunTask>>(&submission)) {
        return map_run_outcome(id, status, *value->task);
    }
    return map_project_outcome(
        id, status, *std::get<TaskSubmission<ProjectBuildTask>>(submission).task);
}

}  // namespace crystal::ide::detail
