#include "project_workspace.hpp"

#include "path_codec.hpp"

#include <filesystem>
#include <system_error>

namespace crystal::ide::detail {

bool clean_project_build_tree(
    const std::filesystem::path& project_root,
    std::string& error) {
    const std::filesystem::path build_root = project_root / ".crystal-build";
    std::error_code filesystem_error;
    if (!std::filesystem::exists(build_root, filesystem_error)) {
        return !filesystem_error;
    }
    if (!platform::validate_contained_path(project_root, build_root, error)) {
        return false;
    }
    std::filesystem::path offending;
    std::string inspect_error;
    if (platform::tree_contains_reparse_point(build_root, offending, inspect_error)) {
        error = "refusing to clean a build tree containing a junction or symbolic link: "
              + path_utf8(offending);
        return false;
    }
    if (!inspect_error.empty()) {
        error = "cannot inspect project build tree: " + inspect_error;
        return false;
    }
    std::filesystem::remove_all(build_root, filesystem_error);
    if (filesystem_error) {
        error = "cannot clean project build directory: " + filesystem_error.message();
        return false;
    }
    return true;
}

}  // namespace crystal::ide::detail
