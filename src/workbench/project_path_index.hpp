#pragma once

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace crystal::ide::detail {

struct DependencyPathSnapshot {
    std::uint64_t hash{1469598103934665603ULL};
    std::size_t count{0};
};

[[nodiscard]] Result<DependencyPathSnapshot> snapshot_dependency_paths(
    const ProjectFile& project);

}  // namespace crystal::ide::detail
