#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <string>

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

struct UnitState {
    long long timestamp{0};
    std::uint64_t size{0};
    std::uint64_t content_hash{0};
};

struct TargetBuildState {
    HeaderSignature headers;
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
[[nodiscard]] bool scan_project_headers(
    const std::filesystem::path& root,
    HeaderSignature& signature,
    std::string& error);
[[nodiscard]] TargetBuildState load_target_state(const std::filesystem::path& path);
[[nodiscard]] bool save_target_state(
    const std::filesystem::path& path,
    const TargetBuildState& state,
    std::string& error);

}  // namespace crystal::ide::detail
