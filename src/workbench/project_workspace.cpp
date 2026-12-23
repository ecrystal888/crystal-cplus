#include "project_workspace.hpp"

#include "path_codec.hpp"

#include <filesystem>
#include <system_error>

namespace crystal::ide::detail {

Status clean_project_build_tree(const std::filesystem::path& project_root) {
    const std::filesystem::path build_root = project_root / ".crystal-build";
    std::error_code filesystem_error;
    if (!std::filesystem::exists(build_root, filesystem_error)) {
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot inspect project build directory: " + filesystem_error.message(),
            });
        }
        return {};
    }
    std::string error;
    if (!platform::validate_contained_path(project_root, build_root, error)) {
        return std::unexpected(Error{ErrorCode::path_escape, std::move(error)});
    }
    std::filesystem::path offending;
    std::string inspect_error;
    if (platform::tree_contains_reparse_point(build_root, offending, inspect_error)) {
        return std::unexpected(Error{
            ErrorCode::path_escape,
            "refusing to clean a build tree containing a junction or symbolic link: "
                + path_utf8(offending),
        });
    }
    if (!inspect_error.empty()) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot inspect project build tree: " + inspect_error,
        });
    }
    std::filesystem::remove_all(build_root, filesystem_error);
    if (filesystem_error) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot clean project build directory: " + filesystem_error.message(),
        });
    }
    return {};
}

}  // namespace crystal::ide::detail
