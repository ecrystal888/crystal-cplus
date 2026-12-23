#include "project_path_index.hpp"

#include "path_codec.hpp"
#include "platform_adapter.hpp"
#include "project_json.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace crystal::ide::detail {

namespace {

constexpr std::uintmax_t path_index_file_limit = 8U * 1024U * 1024U;
constexpr int path_index_schema_version = 1;

struct IndexedEntry {
    std::string name;
    char kind{'o'};
};

struct IndexedDirectory {
    long long timestamp{0};
    std::vector<IndexedEntry> entries;
};

using DirectoryMap = std::map<std::string, IndexedDirectory>;

void hash_byte(std::uint64_t& hash, unsigned char byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
}

void hash_text(std::uint64_t& hash, const std::string& text) {
    for (const char character : text) {
        hash_byte(hash, static_cast<unsigned char>(character));
    }
    hash_byte(hash, 0);
}

bool reserved_directory_name(const std::string& name) {
    return name == ".crystal-build" || name == ".git";
}

bool valid_directory_key(const std::string& key) {
    if (key.empty()) {
        return true;
    }
    const std::filesystem::path path = path_from_utf8(key);
    if (path.empty() || path.is_absolute() || path.has_root_name()
        || path.has_root_directory()) {
        return false;
    }
    for (const auto& component : path) {
        const std::string name = component.string();
        if (component == ".." || component == "." || name.empty()
            || reserved_directory_name(name)) {
            return false;
        }
    }
    return true;
}

bool valid_entry_name(const std::string& name, char kind) {
    if (name.empty() || name == "." || name == ".."
        || name.find('/') != std::string::npos
        || name.find('\\') != std::string::npos) {
        return false;
    }
    if (kind == 'd' && reserved_directory_name(name)) {
        return false;
    }
    return kind == 'f' || kind == 'd' || kind == 'l' || kind == 'o';
}

std::string child_key(const std::string& parent, const std::string& name) {
    return parent.empty() ? name : parent + "/" + name;
}

std::filesystem::path directory_path(
    const std::filesystem::path& root,
    const std::string& key) {
    if (key.empty()) {
        return root;
    }
    std::filesystem::path relative = path_from_utf8(key);
    return (root / relative).lexically_normal();
}

std::filesystem::path index_file_path(const ProjectFile& project) {
    return project.root / ".crystal-build" / "path-index.json";
}

ErrorCode path_error_code(const std::string& error) {
    if (error.find("project") != std::string::npos
        || error.find("escape") != std::string::npos
        || error.find("outside") != std::string::npos
        || error.find("junction") != std::string::npos
        || error.find("symbolic link") != std::string::npos) {
        return ErrorCode::path_escape;
    }
    return ErrorCode::io_error;
}

bool load_index(
    const std::filesystem::path& path,
    DirectoryMap& directories) {
    directories.clear();
    std::error_code filesystem_error;
    if (!std::filesystem::exists(path, filesystem_error)) {
        return false;
    }
    Json document;
    std::string error;
    if (!read_json_file(
            path, path_index_file_limit, json_depth_limit, document, error)) {
        return false;
    }
    try {
        if (document.value("schemaVersion", 0) != path_index_schema_version
            || !document.contains("directories")
            || !document.at("directories").is_array()) {
            return false;
        }
        for (const Json& item : document.at("directories")) {
            const std::string key = item.at("path").get<std::string>();
            if (!valid_directory_key(key) || directories.contains(key)) {
                return false;
            }
            IndexedDirectory directory;
            directory.timestamp = item.at("timestamp").get<long long>();
            std::set<std::string> names;
            for (const Json& entry : item.at("entries")) {
                IndexedEntry parsed{
                    .name = entry.at("name").get<std::string>(),
                    .kind = entry.at("type").get<std::string>().at(0),
                };
                if (!valid_entry_name(parsed.name, parsed.kind)
                    || !names.insert(parsed.name).second) {
                    return false;
                }
                directory.entries.push_back(std::move(parsed));
            }
            directories.emplace(key, std::move(directory));
        }
        return directories.contains("");
    } catch (...) {
        directories.clear();
        return false;
    }
}

Result<IndexedDirectory> scan_directory(
    const std::filesystem::path& path) {
    for (int attempt = 0; attempt < 2; ++attempt) {
        std::error_code filesystem_error;
        const auto before = std::filesystem::last_write_time(path, filesystem_error);
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot inspect directory timestamp: " + filesystem_error.message(),
            });
        }
        std::vector<IndexedEntry> entries;
        std::filesystem::directory_iterator iterator(
            path,
            std::filesystem::directory_options::skip_permission_denied,
            filesystem_error);
        const std::filesystem::directory_iterator end;
        while (!filesystem_error && iterator != end) {
            std::error_code entry_error;
            const bool symlink = iterator->is_symlink(entry_error);
            const bool directory = !symlink && iterator->is_directory(entry_error);
            const bool regular = !symlink && iterator->is_regular_file(entry_error);
            if (entry_error) {
                filesystem_error = entry_error;
                break;
            }
            const std::string name = path_utf8(iterator->path().filename());
            if (name.empty()) {
                return std::unexpected(Error{
                    ErrorCode::unsupported,
                    "directory entry name encoding is unsupported",
                });
            }
            if (directory && reserved_directory_name(name)) {
                iterator.increment(filesystem_error);
                continue;
            }
            entries.push_back(IndexedEntry{
                .name = name,
                .kind = symlink ? 'l' : (directory ? 'd' : (regular ? 'f' : 'o')),
            });
            iterator.increment(filesystem_error);
        }
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot enumerate project directory: " + filesystem_error.message(),
            });
        }
        const auto after = std::filesystem::last_write_time(path, filesystem_error);
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot recheck directory timestamp: " + filesystem_error.message(),
            });
        }
        if (before == after) {
            std::sort(entries.begin(), entries.end(), [](const auto& left, const auto& right) {
                return left.name < right.name;
            });
            return IndexedDirectory{
                .timestamp = static_cast<long long>(after.time_since_epoch().count()),
                .entries = std::move(entries),
            };
        }
    }
    return std::unexpected(Error{
        ErrorCode::conflict,
        "directory changed while its index was being refreshed",
    });
}

Json index_to_json(const DirectoryMap& directories) {
    Json items = Json::array();
    for (const auto& [key, directory] : directories) {
        Json entries = Json::array();
        for (const IndexedEntry& entry : directory.entries) {
            entries.push_back(Json{
                {"name", entry.name},
                {"type", std::string(1, entry.kind)},
            });
        }
        items.push_back(Json{
            {"path", key},
            {"timestamp", directory.timestamp},
            {"entries", entries},
        });
    }
    return Json{
        {"schemaVersion", path_index_schema_version},
        {"directories", items},
    };
}

bool directories_equal(const DirectoryMap& left, const DirectoryMap& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (auto left_it = left.begin(), right_it = right.begin();
         left_it != left.end(); ++left_it, ++right_it) {
        if (left_it->first != right_it->first
            || left_it->second.timestamp != right_it->second.timestamp
            || left_it->second.entries.size() != right_it->second.entries.size()) {
            return false;
        }
        for (std::size_t index = 0;
             index < left_it->second.entries.size(); ++index) {
            if (left_it->second.entries[index].name
                    != right_it->second.entries[index].name
                || left_it->second.entries[index].kind
                    != right_it->second.entries[index].kind) {
                return false;
            }
        }
    }
    return true;
}

}  // namespace

Result<DependencyPathSnapshot> snapshot_dependency_paths(
    const ProjectFile& project) {
    const std::filesystem::path build_root = project.root / ".crystal-build";
    std::string directory_error;
    if (!platform::ensure_safe_directory(project.root, build_root, directory_error)) {
        return std::unexpected(Error{
            path_error_code(directory_error), std::move(directory_error),
        });
    }
    const std::filesystem::path index_path = index_file_path(project);
    DirectoryMap previous;
    const bool index_loaded = load_index(index_path, previous);
    DirectoryMap current;
    std::vector<std::string> pending{""};
    std::set<std::string> visited;

    while (!pending.empty()) {
        const std::string key = std::move(pending.back());
        pending.pop_back();
        if (!visited.insert(key).second) {
            continue;
        }
        const std::filesystem::path path = directory_path(project.root, key);
        std::error_code filesystem_error;
        const auto timestamp = std::filesystem::last_write_time(path, filesystem_error);
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot inspect project directory: " + filesystem_error.message(),
            });
        }
        const long long timestamp_value =
            static_cast<long long>(timestamp.time_since_epoch().count());
        auto previous_it = previous.find(key);
        IndexedDirectory record;
        if (index_loaded && previous_it != previous.end()
            && previous_it->second.timestamp == timestamp_value) {
            record = previous_it->second;
        } else {
            auto scanned = scan_directory(path);
            if (!scanned) {
                return std::unexpected(scanned.error());
            }
            record = std::move(*scanned);
        }
        for (const IndexedEntry& entry : record.entries) {
            if (entry.kind == 'd') {
                pending.push_back(child_key(key, entry.name));
            }
        }
        current.emplace(key, std::move(record));
    }

    if (!index_loaded || !directories_equal(previous, current)) {
        std::string save_error;
        if (!write_json_atomic(
                index_path, index_to_json(current), save_error,
                path_index_file_limit)) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot save project path index: " + save_error,
            });
        }
    }

    std::vector<std::string> path_entries;
    for (const auto& [directory, record] : current) {
        for (const IndexedEntry& entry : record.entries) {
            std::string value = child_key(directory, entry.name);
            value.push_back(entry.kind);
            path_entries.push_back(std::move(value));
        }
    }
    std::sort(path_entries.begin(), path_entries.end());
    DependencyPathSnapshot snapshot;
    snapshot.count = path_entries.size();
    for (const std::string& entry : path_entries) {
        hash_text(snapshot.hash, entry);
    }
    return snapshot;
}

}  // namespace crystal::ide::detail
