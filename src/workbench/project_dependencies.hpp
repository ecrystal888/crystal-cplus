#pragma once

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "project_state.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace crystal::ide::detail {

struct DependencyPathSnapshot {
    std::uint64_t hash{1469598103934665603ULL};
    std::size_t count{0};
};

struct DependencyObservation {
    DependencyState state;
    std::filesystem::file_time_type modified{};
};

using DependencySignatureCache =
    std::map<std::string, std::optional<DependencyObservation>>;

[[nodiscard]] Result<DependencyPathSnapshot> snapshot_dependency_paths(
    const ProjectFile& project);
[[nodiscard]] std::optional<DependencyObservation> observe_dependency_file(
    const ProjectFile& project,
    const std::string& relative,
    std::span<const std::filesystem::path> trusted_include_directories,
    std::string& error);
[[nodiscard]] bool dependencies_are_current(
    const ProjectFile& project,
    const std::vector<std::string>& dependencies,
    const std::map<std::string, DependencyState>& previous_files,
    std::span<const std::filesystem::path> trusted_include_directories,
    DependencySignatureCache& cache);
[[nodiscard]] Result<std::vector<std::string>> capture_project_dependencies(
    const ProjectFile& project,
    const std::filesystem::path& source,
    const std::vector<std::filesystem::path>& compiler_dependencies,
    std::span<const std::filesystem::path> trusted_include_directories,
    std::map<std::string, DependencyState>& current_files,
    DependencySignatureCache& cache,
    std::filesystem::file_time_type compile_started);
[[nodiscard]] Status verify_target_inputs_stable(
    const ProjectFile& project,
    const DependencyPathSnapshot& expected_path_snapshot,
    const std::map<std::string, UnitState>& units,
    const std::map<std::string, DependencyState>& dependency_files,
    std::span<const std::filesystem::path> trusted_include_directories,
    bool verify_dependency_paths = true);

}  // namespace crystal::ide::detail
