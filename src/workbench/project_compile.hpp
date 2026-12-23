#pragma once

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace crystal::ide::detail {

struct UnitCompilePlan {
    bool needs_compile{false};
    std::string source_relative;
    std::filesystem::path source;
    std::filesystem::path object_path;
    long long timestamp{0};
    std::uint64_t source_size{0};
    std::uint64_t source_hash{0};
    BuildRequest request;
};

struct UnitCompileOutcome {
    BuildResult result;
    std::filesystem::file_time_type compile_started{};
};

[[nodiscard]] std::vector<std::optional<UnitCompileOutcome>> compile_project_units(
    const std::vector<UnitCompilePlan>& plans,
    const ProjectBuildRequest& project_request,
    std::size_t requested_parallelism);

}  // namespace crystal::ide::detail
