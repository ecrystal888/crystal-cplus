#pragma once

#include <filesystem>
#include <string>
#include <utility>

#include "crystal/ide/error.hpp"
#include "platform_adapter.hpp"

namespace crystal::ide::detail {

class ProjectBuildLock final {
public:
    [[nodiscard]] Status acquire(const std::filesystem::path& project_root) {
        const std::filesystem::path lock_path = project_root / ".crystal-build.lock";
        std::string busy_error = "project build is already in progress";
        std::string error;
        if (lock_.acquire(lock_path, error, busy_error)) {
            return {};
        }
        const ErrorCode code = error == busy_error
                                   ? ErrorCode::conflict
                                   : (error == "lock path is a reparse point"
                                          ? ErrorCode::path_escape
                                          : ErrorCode::io_error);
        return std::unexpected(Error{code, std::move(error)});
    }

private:
    platform::FileLock lock_;
};

[[nodiscard]] Status clean_project_build_tree(
    const std::filesystem::path& project_root);

}  // namespace crystal::ide::detail
