#include "project_json.hpp"

#include "json_support.hpp"
#include "platform_adapter.hpp"

#include <fstream>
#include <system_error>

namespace crystal::ide::detail {

bool write_json_atomic(
    const std::filesystem::path& path,
    const Json& document,
    std::string& error,
    std::uintmax_t maximum_bytes) {
    const std::string serialized = document.dump(2);
    if (maximum_bytes != 0 && serialized.size() >= maximum_bytes) {
        error = "JSON file exceeds size limit";
        return false;
    }
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot create JSON directory: " + filesystem_error.message();
        return false;
    }
    const std::string temporary_suffix = platform::secure_random_hex(8);
    if (temporary_suffix.empty()) {
        error = "cannot generate temporary JSON filename";
        return false;
    }
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(".tmp." + temporary_suffix);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            error = "cannot create temporary JSON file";
            return false;
        }
        output << serialized << '\n';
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
    return json_support::depth_within(text, maximum_depth);
}

bool read_json_file(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes,
    std::size_t maximum_depth,
    Json& document,
    std::string& error) {
    return json_support::read_file(
        path, maximum_bytes, maximum_depth, document, error);
}

}  // namespace crystal::ide::detail
