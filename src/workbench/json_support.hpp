#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace crystal::ide::detail::json_support {

using Json = nlohmann::json;

inline bool depth_within(std::string_view text, std::size_t maximum_depth) {
    std::size_t depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (const char character : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                in_string = false;
            }
            continue;
        }
        if (character == '"') {
            in_string = true;
        } else if (character == '{' || character == '[') {
            ++depth;
            if (depth > maximum_depth) {
                return false;
            }
        } else if (character == '}' || character == ']') {
            if (depth == 0) {
                return false;
            }
            --depth;
        }
    }
    return depth == 0 && !in_string;
}

inline bool read_file(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes,
    std::size_t maximum_depth,
    Json& document,
    std::string& error) {
    std::error_code filesystem_error;
    const std::uintmax_t size = std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot inspect JSON file size: " + filesystem_error.message();
        return false;
    }
    if (size > maximum_bytes) {
        error = "JSON file exceeds size limit";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open JSON file";
        return false;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    if (size != 0) {
        input.read(text.data(), static_cast<std::streamsize>(size));
    }
    if (!input && !input.eof()) {
        error = "cannot read JSON file";
        return false;
    }
    if (!depth_within(text, maximum_depth)) {
        error = "JSON nesting exceeds limit or is malformed";
        return false;
    }
    try {
        document = Json::parse(text);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

}  // namespace crystal::ide::detail::json_support
