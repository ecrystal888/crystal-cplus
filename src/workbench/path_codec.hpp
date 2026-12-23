#pragma once

#include <filesystem>
#include <string>
#include <string_view>

namespace crystal::ide::detail {

[[nodiscard]] std::string path_utf8(const std::filesystem::path& path);
[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view value);
[[nodiscard]] bool is_ascii(const std::filesystem::path& path);

}  // namespace crystal::ide::detail
