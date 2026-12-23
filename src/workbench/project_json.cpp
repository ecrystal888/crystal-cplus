#include "project_json.hpp"

#include "platform_adapter.hpp"

#include <atomic>
#include <fstream>
#include <system_error>

namespace crystal::ide::detail {

bool write_json_atomic(
    const std::filesystem::path& path,
    const Json& document,
    std::string& error) {
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot create JSON directory: " + filesystem_error.message();
        return false;
    }
    static std::atomic<unsigned long long> sequence{0};
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(
        ".tmp." + std::to_string(sequence.fetch_add(1)));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            error = "cannot create temporary JSON file";
            return false;
        }
        output << document.dump(2) << '\n';
        output.flush();
        if (!output) {
            error = "cannot write JSON file";
            return false;
        }
    }
    if (!platform::replace_file(temporary, path, error)) {
        std::filesystem::remove(temporary, filesystem_error);
        return false;
    }
    return true;
}

bool json_depth_within(std::string_view text, std::size_t maximum_depth) {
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

bool read_json_file(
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
    if (!json_depth_within(text, maximum_depth)) {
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

}  // namespace crystal::ide::detail
