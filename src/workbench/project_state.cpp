#include "project_state.hpp"

#include "path_codec.hpp"
#include "project_json.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <fstream>
#include <system_error>
#include <vector>

namespace crystal::ide::detail {

namespace {

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

void hash_byte(std::uint64_t& hash, unsigned char byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
}

bool append_file_hash(
    const std::filesystem::path& path,
    std::uint64_t& hash,
    std::uintmax_t& size,
    std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open dependency file: " + path_utf8(path);
        return false;
    }
    std::array<char, 16U * 1024U> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) {
            break;
        }
        size += static_cast<std::uintmax_t>(count);
        for (std::streamsize index = 0; index < count; ++index) {
            hash_byte(
                hash,
                static_cast<unsigned char>(buffer[static_cast<std::size_t>(index)]));
        }
    }
    if (!input.eof()) {
        error = "cannot read dependency file: " + path_utf8(path);
        return false;
    }
    return true;
}

}  // namespace

long long source_timestamp(const std::filesystem::path& path, std::string& error) {
    std::error_code filesystem_error;
    const auto timestamp = std::filesystem::last_write_time(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot read source timestamp: " + filesystem_error.message();
        return 0;
    }
    return static_cast<long long>(timestamp.time_since_epoch().count());
}

bool file_content_signature(
    const std::filesystem::path& path,
    FileContentSignature& signature,
    std::string& error) {
    signature = {};
    return append_file_hash(path, signature.hash, signature.size, error);
}

bool scan_project_headers(
    const std::filesystem::path& root,
    HeaderSignature& signature,
    std::string& error) {
    std::vector<std::filesystem::path> headers;
    std::error_code filesystem_error;
    std::filesystem::recursive_directory_iterator iterator(
        root,
        std::filesystem::directory_options::skip_permission_denied,
        filesystem_error);
    const std::filesystem::recursive_directory_iterator end;
    while (!filesystem_error && iterator != end) {
        if (iterator->is_directory(filesystem_error)) {
            const std::string directory_name = iterator->path().filename().string();
            if (directory_name == ".crystal-build" || directory_name == ".git"
                || directory_name == "build" || directory_name == "out") {
                iterator.disable_recursion_pending();
            }
        } else if (iterator->is_regular_file(filesystem_error)) {
            const std::string extension = lowercase(iterator->path().extension().string());
            if (extension == ".h" || extension == ".hpp" || extension == ".hh"
                || extension == ".hxx") {
                headers.push_back(iterator->path());
            }
        }
        iterator.increment(filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot scan project headers: " + filesystem_error.message();
        return false;
    }
    std::sort(headers.begin(), headers.end(), [&root](const auto& left, const auto& right) {
        return path_utf8(left.lexically_relative(root))
             < path_utf8(right.lexically_relative(root));
    });
    for (const auto& header : headers) {
        std::string timestamp_error;
        const long long timestamp = source_timestamp(header, timestamp_error);
        if (!timestamp_error.empty()) {
            error = timestamp_error;
            return false;
        }
        signature.newest = std::max(signature.newest, timestamp);
        ++signature.count;
        for (const char character : path_utf8(header.lexically_relative(root))) {
            hash_byte(signature.content_hash, static_cast<unsigned char>(character));
        }
        hash_byte(signature.content_hash, 0);
        std::uintmax_t header_size = 0;
        if (!append_file_hash(header, signature.content_hash, header_size, error)) {
            return false;
        }
    }
    return true;
}

TargetBuildState load_target_state(const std::filesystem::path& path) {
    TargetBuildState result;
    if (!std::filesystem::exists(path)) {
        return result;
    }
    Json state;
    std::string error;
    if (!read_json_file(
            path, state_file_limit, json_depth_limit, state, error)) {
        return result;
    }
    try {
        result.headers.newest = state.value("headersSignature", -1LL);
        result.headers.count = state.value("headerCount", std::size_t{0});
        result.headers.content_hash =
            state.value("headersContentHash", std::uint64_t{0});
        result.target_signature = state.value("targetSignature", "");
        result.linked = state.value("linked", false);
        for (const auto& [unit, value] : state.at("units").items()) {
            result.units[unit] = UnitState{
                .timestamp = value.at("timestamp").get<long long>(),
                .size = value.at("size").get<std::uint64_t>(),
                .content_hash = value.at("contentHash").get<std::uint64_t>(),
            };
        }
    } catch (...) {
        return {};
    }
    return result;
}

bool save_target_state(
    const std::filesystem::path& path,
    const TargetBuildState& state,
    std::string& error) {
    Json units = Json::object();
    for (const auto& [source, unit] : state.units) {
        units[source] = {
            {"timestamp", unit.timestamp},
            {"size", unit.size},
            {"contentHash", unit.content_hash},
        };
    }
    return write_json_atomic(
        path,
        Json{
            {"headersSignature", state.headers.newest},
            {"headerCount", state.headers.count},
            {"headersContentHash", state.headers.content_hash},
            {"targetSignature", state.target_signature},
            {"linked", state.linked},
            {"units", units},
        },
        error);
}

}  // namespace crystal::ide::detail
