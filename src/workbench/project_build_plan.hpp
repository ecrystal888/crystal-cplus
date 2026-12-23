#pragma once

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

namespace crystal::ide::detail {

[[nodiscard]] std::filesystem::path object_file_name(std::size_t index);
[[nodiscard]] std::string output_file_name(const ProjectTarget& target);
[[nodiscard]] bool profile_for(
    const ToolchainDefinition& toolchain,
    BuildConfiguration configuration,
    BuildProfile& profile,
    std::string& error);
[[nodiscard]] std::string target_signature(
    const ProjectTarget& target,
    const ToolchainDefinition& toolchain,
    const BuildProfile& profile);
[[nodiscard]] Result<std::vector<std::string>> resolve_include_arguments(
    const ProjectFile& project,
    const ProjectTarget& target,
    const std::filesystem::path& source);
[[nodiscard]] Result<std::vector<std::string>> trusted_include_arguments(
    const ToolchainDefinition& toolchain);

}  // namespace crystal::ide::detail
