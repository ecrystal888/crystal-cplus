#pragma once

#include "crystal/ide/application_contracts.hpp"
#include "crystal/ide/task_scheduler.hpp"
#include "crystal/ide/toolchain.hpp"

#include <filesystem>
#include <variant>

namespace crystal::ide::detail {

using TrackedSubmission = std::variant<
    TaskSubmission<BuildTask>,
    TaskSubmission<CompileAndRunTask>,
    TaskSubmission<RunTask>,
    TaskSubmission<ProjectBuildTask>>;

[[nodiscard]] ApplicationToolchainProbe map_toolchain_probe(
    const ToolchainInfo& info);
[[nodiscard]] ApplicationToolchain map_toolchain(
    const ToolchainDefinition& definition);
[[nodiscard]] ApplicationProject map_project(
    const ProjectFile& project,
    std::filesystem::path project_file);

[[nodiscard]] TaskId tracked_task_id(const TrackedSubmission& submission);
[[nodiscard]] TaskStatus tracked_status(const TrackedSubmission& submission);
[[nodiscard]] bool terminal_status(TaskStatus status) noexcept;
[[nodiscard]] ApplicationTaskOutcome tracked_outcome(
    const TrackedSubmission& submission);

}  // namespace crystal::ide::detail
