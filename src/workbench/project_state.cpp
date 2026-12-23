#include "project_state.hpp"

#include "path_codec.hpp"
#include "project_json.hpp"

#include <array>
#include <fstream>
#include <system_error>
#include <utility>

namespace crystal::ide::detail {

namespace {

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
        const int schema_version = state.value("schemaVersion", 1);
        if (schema_version < 1 || schema_version > 2) {
            return {};
        }
        result.headers.newest = state.value("headersSignature", -1LL);
        result.headers.count = state.value("headerCount", std::size_t{0});
        result.headers.content_hash =
            state.value("headersContentHash", std::uint64_t{0});
        result.dependency_path_hash =
            state.value("dependencyPathHash", std::uint64_t{0});
        result.dependency_path_count =
            state.value("dependencyPathCount", std::size_t{0});
        result.dependency_paths_tracked =
            state.value("dependencyPathsTracked", false);
        if (state.contains("dependencyFiles")) {
            for (const auto& [dependency, signature] :
                 state.at("dependencyFiles").items()) {
                result.dependency_files[dependency] = DependencyState{
                    .timestamp = signature.at("timestamp").get<long long>(),
                    .size = signature.at("size").get<std::uint64_t>(),
                    .content_hash =
                        signature.at("contentHash").get<std::uint64_t>(),
                };
            }
        }
        result.target_signature = state.value("targetSignature", "");
        result.linked = state.value("linked", false);
        for (const auto& [unit, value] : state.at("units").items()) {
            UnitState unit_state{
                .timestamp = value.at("timestamp").get<long long>(),
                .size = value.at("size").get<std::uint64_t>(),
                .content_hash = value.at("contentHash").get<std::uint64_t>(),
                .dependencies_tracked = value.value("dependenciesTracked", false),
                .dependencies = {},
            };
            if (value.contains("dependencies")) {
                const Json& dependencies = value.at("dependencies");
                if (dependencies.is_array()) {
                    for (const Json& dependency : dependencies) {
                        unit_state.dependencies.push_back(
                            dependency.get<std::string>());
                    }
                } else if (dependencies.is_object()) {
                    for (const auto& [dependency, signature] : dependencies.items()) {
                        result.dependency_files[dependency] = DependencyState{
                            .timestamp = signature.at("timestamp").get<long long>(),
                            .size = signature.at("size").get<std::uint64_t>(),
                            .content_hash =
                                signature.at("contentHash").get<std::uint64_t>(),
                        };
                        unit_state.dependencies.push_back(dependency);
                    }
                }
            }
            result.units[unit] = std::move(unit_state);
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
    Json dependency_files = Json::object();
    for (const auto& [dependency, signature] : state.dependency_files) {
        dependency_files[dependency] = {
            {"timestamp", signature.timestamp},
            {"size", signature.size},
            {"contentHash", signature.content_hash},
        };
    }
    Json units = Json::object();
    for (const auto& [source, unit] : state.units) {
        Json dependencies = Json::array();
        for (const std::string& dependency : unit.dependencies) {
            dependencies.push_back(dependency);
        }
        units[source] = {
            {"timestamp", unit.timestamp},
            {"size", unit.size},
            {"contentHash", unit.content_hash},
            {"dependenciesTracked", unit.dependencies_tracked},
            {"dependencies", dependencies},
        };
    }
    return write_json_atomic(
        path,
        Json{
            {"schemaVersion", 2},
            {"headersSignature", state.headers.newest},
            {"headerCount", state.headers.count},
            {"headersContentHash", state.headers.content_hash},
            {"dependencyPathHash", state.dependency_path_hash},
            {"dependencyPathCount", state.dependency_path_count},
            {"dependencyPathsTracked", state.dependency_paths_tracked},
            {"dependencyFiles", dependency_files},
            {"targetSignature", state.target_signature},
            {"linked", state.linked},
            {"units", units},
        },
        error,
        state_file_limit);
}

}  // namespace crystal::ide::detail
