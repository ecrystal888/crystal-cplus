#pragma once

#include <filesystem>
#include <string>

#include "platform_adapter.hpp"

namespace crystal::ide::detail {

class ProjectBuildLock final {
public:
    bool acquire(const std::filesystem::path& project_root, std::string& error) {
        const std::filesystem::path lock_path = project_root / ".crystal-build.lock";
        std::string busy_error = "project build is already in progress";
        return lock_.acquire(lock_path, error, busy_error);
    }

private:
    platform::FileLock lock_;
};

[[nodiscard]] bool clean_project_build_tree(
    const std::filesystem::path& project_root,
    std::string& error);

}  // namespace crystal::ide::detail
