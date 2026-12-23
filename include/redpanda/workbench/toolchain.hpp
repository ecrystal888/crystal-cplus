#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace redpanda::workbench {

struct ToolchainInfo {
    std::filesystem::path root;
    std::optional<std::filesystem::path> gcc;
    std::optional<std::filesystem::path> gxx;
    std::optional<std::filesystem::path> gdb;
    std::optional<std::filesystem::path> make;
    std::string gcc_version;
    std::string gxx_version;
    std::string gdb_version;
    std::string make_version;
    std::string target;
    std::vector<std::string> missing_tools;
    std::vector<std::string> probe_errors;

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] bool complete() const noexcept;
};

[[nodiscard]] ToolchainInfo probe_toolchain(const std::filesystem::path& root);
[[nodiscard]] std::string toolchain_json(const ToolchainInfo& info);

}  // namespace redpanda::workbench
