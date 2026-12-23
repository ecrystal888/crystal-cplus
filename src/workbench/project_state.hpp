#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace crystal::ide::detail {

struct HeaderSignature {
    long long newest{0};
    std::size_t count{0};
    std::uint64_t content_hash{1469598103934665603ULL};
};

struct FileContentSignature {
    std::uintmax_t size{0};
    std::uint64_t hash{1469598103934665603ULL};
};

struct DependencyState {
    long long timestamp{0};
    std::uint64_t size{0};
    std::uint64_t content_hash{0};
};

struct UnitState {
    long long timestamp{0};
    std::uint64_t size{0};
    std::uint64_t content_hash{0};
    bool dependencies_tracked{false};
    std::vector<std::string> dependencies;
};

struct TargetBuildState {
    HeaderSignature headers;
    std::uint64_t dependency_path_hash{0};
    std::size_t dependency_path_count{0};
    bool dependency_paths_tracked{false};
    std::map<std::string, DependencyState> dependency_files;
    std::string target_signature;
    bool linked{false};
    std::map<std::string, UnitState> units;
};

[[nodiscard]] long long source_timestamp(
    const std::filesystem::path& path,
    std::string& error);
[[nodiscard]] bool file_content_signature(
    const std::filesystem::path& path,
    FileContentSignature& signature,
    std::string& error);
[[nodiscard]] TargetBuildState load_target_state(const std::filesystem::path& path);
[[nodiscard]] bool save_target_state(
    const std::filesystem::path& path,
    const TargetBuildState& state,
    std::string& error);

}  // namespace crystal::ide::detail
