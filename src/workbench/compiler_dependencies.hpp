#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace crystal::ide::detail {

inline constexpr std::uintmax_t compiler_dependency_file_limit = 2U * 1024U * 1024U;

[[nodiscard]] bool parse_gcc_dependency_file(
    const std::filesystem::path& path,
    const std::filesystem::path& base_directory,
    std::vector<std::filesystem::path>& dependencies,
    std::string& error);

}  // namespace crystal::ide::detail
