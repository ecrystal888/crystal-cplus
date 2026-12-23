#include "project_dependencies.hpp"

#include "path_codec.hpp"
#include "platform_adapter.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace crystal::ide::detail {

namespace {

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

bool reserved_directory_name(const std::filesystem::path& path) {
    const std::string name = path.filename().string();
    return name == ".crystal-build" || name == ".git";
}

}  // namespace

Result<DependencyPathSnapshot> snapshot_dependency_paths(const ProjectFile& project) {
    DependencyPathSnapshot snapshot;
    std::error_code filesystem_error;
    std::filesystem::recursive_directory_iterator iterator(
        project.root,
        std::filesystem::directory_options::skip_permission_denied,
        filesystem_error);
    const std::filesystem::recursive_directory_iterator end;
    while (!filesystem_error && iterator != end) {
        std::error_code entry_error;
        const bool symlink = iterator->is_symlink(entry_error);
        const bool directory = !symlink && iterator->is_directory(entry_error);
        const bool regular = !symlink && iterator->is_regular_file(entry_error);
        if (entry_error) {
            filesystem_error = entry_error;
            break;
        }
        const char kind = symlink ? 'l' : (directory ? 'd' : (regular ? 'f' : 'o'));
        if (directory && reserved_directory_name(iterator->path())) {
            iterator.disable_recursion_pending();
            iterator.increment(filesystem_error);
            continue;
        }
        std::string key = path_utf8(iterator->path().lexically_relative(project.root));
        key.push_back(kind);
        hash_text(snapshot.hash, key);
        ++snapshot.count;
        iterator.increment(filesystem_error);
    }
    if (filesystem_error) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot enumerate project dependency paths: " + filesystem_error.message(),
        });
    }
    return snapshot;
}

std::optional<DependencyObservation> observe_dependency_file(
    const ProjectFile& project,
    const std::string& relative,
    std::span<const std::filesystem::path> trusted_include_directories,
    std::string& error) {
    const std::filesystem::path key = path_from_utf8(relative);
    if (key.empty()) {
        error = "dependency path is not valid UTF-8";
        return std::nullopt;
    }
    std::filesystem::path path;
    if (key.is_absolute()) {
        bool trusted = false;
        for (const std::filesystem::path& root : trusted_include_directories) {
            std::string trust_error;
            if (platform::validate_contained_path(root, key, trust_error)) {
                trusted = true;
                break;
            }
        }
        if (!trusted) {
            error = "dependency is outside project and trusted include roots: "
                  + relative;
            return std::nullopt;
        }
        path = key.lexically_normal();
    } else {
        path = project.resolve_project_path(relative, error);
        if (path.empty()) {
            return std::nullopt;
        }
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(path, filesystem_error)) {
        error = "dependency is not a regular file: " + relative;
        return std::nullopt;
    }
    const auto before = std::filesystem::last_write_time(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot inspect dependency timestamp: " + filesystem_error.message();
        return std::nullopt;
    }
    const long long timestamp = static_cast<long long>(before.time_since_epoch().count());
    FileContentSignature content;
    if (!file_content_signature(path, content, error)) {
        return std::nullopt;
    }
    const auto after = std::filesystem::last_write_time(path, filesystem_error);
    if (filesystem_error || before != after) {
        error = "dependency changed while it was inspected: " + relative;
        return std::nullopt;
    }
    return DependencyObservation{
        .state = DependencyState{
            .timestamp = timestamp,
            .size = static_cast<std::uint64_t>(content.size),
            .content_hash = content.hash,
        },
        .modified = after,
    };
}

bool dependencies_are_current(
    const ProjectFile& project,
    const std::vector<std::string>& dependencies,
    const std::map<std::string, DependencyState>& previous_files,
    std::span<const std::filesystem::path> trusted_include_directories,
    DependencySignatureCache& cache) {
    for (const std::string& dependency : dependencies) {
        const auto previous = previous_files.find(dependency);
        if (previous == previous_files.end()) {
            return false;
        }
        auto cached = cache.find(dependency);
        if (cached == cache.end()) {
            std::string error;
            const auto observation = observe_dependency_file(
                project, dependency, trusted_include_directories, error);
            cached = cache.emplace(dependency, observation).first;
        }
        if (!cached->second
            || cached->second->state.timestamp != previous->second.timestamp
            || cached->second->state.size != previous->second.size
            || cached->second->state.content_hash != previous->second.content_hash) {
            return false;
        }
    }
    return true;
}

Result<std::vector<std::string>> capture_project_dependencies(
    const ProjectFile& project,
    const std::filesystem::path& source,
    const std::vector<std::filesystem::path>& compiler_dependencies,
    std::span<const std::filesystem::path> trusted_include_directories,
    std::map<std::string, DependencyState>& current_files,
    DependencySignatureCache& cache,
    std::filesystem::file_time_type compile_started) {
    std::vector<std::string> captured;
    for (const std::filesystem::path& dependency : compiler_dependencies) {
        if (platform::paths_equal_case_insensitive(source, dependency)) {
            continue;
        }
        std::string key;
        std::string containment_error;
        if (platform::validate_contained_path(
                project.root, dependency, containment_error)) {
            const std::filesystem::path relative_path =
                dependency.lexically_relative(project.root).lexically_normal();
            key = path_utf8(relative_path);
            if (relative_path.empty() || key.empty()) {
                return std::unexpected(Error{
                    ErrorCode::unsupported,
                    "compiler dependency path encoding is unsupported",
                });
            }
        } else {
            bool trusted = false;
            for (const std::filesystem::path& root : trusted_include_directories) {
                std::string trust_error;
                if (platform::validate_contained_path(root, dependency, trust_error)) {
                    trusted = true;
                    break;
                }
            }
            if (!trusted) {
                return std::unexpected(Error{
                    ErrorCode::path_escape,
                    "compiler dependency escapes project and trusted roots: "
                        + path_utf8(dependency) + " (" + containment_error + ")",
                });
            }
            key = path_utf8(dependency.lexically_normal());
        }
        if (key.empty()) {
            return std::unexpected(Error{
                ErrorCode::unsupported,
                "compiler dependency path encoding is unsupported",
            });
        }
        auto cached = cache.find(key);
        if (cached == cache.end()) {
            std::string error;
            const auto observation = observe_dependency_file(
                project, key, trusted_include_directories, error);
            cached = cache.emplace(key, observation).first;
            if (!observation) {
                return std::unexpected(Error{ErrorCode::io_error, std::move(error)});
            }
        } else if (!cached->second) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot inspect dependency: " + key,
            });
        }
        if (cached->second->modified > compile_started) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "dependency changed during compilation: " + key,
            });
        }
        current_files[key] = cached->second->state;
        captured.push_back(key);
    }
    std::sort(captured.begin(), captured.end());
    captured.erase(std::unique(captured.begin(), captured.end()), captured.end());
    return captured;
}

Status verify_target_inputs_stable(
    const ProjectFile& project,
    const DependencyPathSnapshot& expected_path_snapshot,
    const std::map<std::string, UnitState>& units,
    const std::map<std::string, DependencyState>& dependency_files,
    std::span<const std::filesystem::path> trusted_include_directories,
    bool verify_dependency_paths) {
    if (verify_dependency_paths) {
        const auto path_snapshot = snapshot_dependency_paths(project);
        if (!path_snapshot) {
            return std::unexpected(path_snapshot.error());
        }
        if (path_snapshot->hash != expected_path_snapshot.hash
            || path_snapshot->count != expected_path_snapshot.count) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "dependency search tree changed during target build",
            });
        }
    }
    std::vector<std::string> dependencies;
    dependencies.reserve(dependency_files.size());
    for (const auto& [dependency, _] : dependency_files) {
        dependencies.push_back(dependency);
    }
    DependencySignatureCache cache;
    if (!dependencies_are_current(
            project,
            dependencies,
            dependency_files,
            trusted_include_directories,
            cache)) {
        return std::unexpected(Error{
            ErrorCode::conflict,
            "dependency changed during target build",
        });
    }
    for (const auto& [source_relative, unit] : units) {
        std::string error;
        const std::filesystem::path source =
            project.resolve_project_path(source_relative, error);
        const long long timestamp =
            source.empty() ? 0 : source_timestamp(source, error);
        FileContentSignature content;
        if (source.empty() || !error.empty()
            || !file_content_signature(source, content, error)
            || timestamp != unit.timestamp
            || content.size != unit.size
            || content.hash != unit.content_hash) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "source changed during target build: " + source_relative,
            });
        }
    }
    return {};
}

}  // namespace crystal::ide::detail
