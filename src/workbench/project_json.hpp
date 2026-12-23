#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>

namespace crystal::ide::detail {

using Json = nlohmann::json;

inline constexpr std::uintmax_t project_file_limit = 1024U * 1024U;
inline constexpr std::uintmax_t state_file_limit = 16U * 1024U * 1024U;
inline constexpr std::size_t json_depth_limit = 64;

bool write_json_atomic(
    const std::filesystem::path& path,
    const Json& document,
    std::string& error,
    std::uintmax_t maximum_bytes = 0);
bool read_json_file(const std::filesystem::path& path, std::uintmax_t maximum_bytes, std::size_t maximum_depth, Json& document, std::string& error);
bool json_depth_within(std::string_view text, std::size_t maximum_depth);

}  // namespace crystal::ide::detail
