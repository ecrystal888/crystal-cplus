#pragma once

#include "crystal/ide/error.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace crystal::ide {

struct ToolchainInfo {
    std::filesystem::path root;
    std::optional<std::filesystem::path> gcc;
    std::optional<std::filesystem::path> gxx;
    std::optional<std::filesystem::path> gdb;
    std::optional<std::filesystem::path> gdbserver;
    std::optional<std::filesystem::path> make;
    std::optional<std::filesystem::path> windres;
    std::string gcc_version;
    std::string gxx_version;
    std::string gdb_version;
    std::string gdbserver_version;
    std::string make_version;
    std::string windres_version;
    std::string target;
    std::vector<std::string> missing_tools;
    std::vector<std::string> probe_errors;
    std::optional<ErrorCode> error_code{};

    [[nodiscard]] bool ready() const noexcept;
    [[nodiscard]] bool complete() const noexcept;
};

[[nodiscard]] ToolchainInfo probe_toolchain(const std::filesystem::path& root);
[[nodiscard]] std::string toolchain_json(const ToolchainInfo& info);

enum class ToolchainSource {
    bundled,
    user,
    discovered,
};

struct BuildProfile {
    std::string name;
    std::vector<std::string> compiler_arguments;
};

struct ToolchainDefinition {
    std::string id;
    std::string name;
    std::filesystem::path root;
    ToolchainSource source{ToolchainSource::user};
    bool enabled{true};
    ToolchainInfo probe;
    std::vector<std::filesystem::path> trusted_include_directories;
    std::vector<BuildProfile> profiles;
};

[[nodiscard]] const char* toolchain_source_name(ToolchainSource source);
[[nodiscard]] ToolchainDefinition create_toolchain_definition(
    std::string id,
    std::string name,
    const std::filesystem::path& root,
    ToolchainSource source);

class ToolchainRegistry final {
public:
    [[nodiscard]] Status load_from_file(const std::filesystem::path& path);
    [[nodiscard]] bool load_from_file(
        const std::filesystem::path& path,
        std::string& error);
    [[nodiscard]] Status save_to_file(const std::filesystem::path& path) const;
    [[nodiscard]] bool save_to_file(
        const std::filesystem::path& path,
        std::string& error) const;

    [[nodiscard]] Status add_or_update(
        ToolchainDefinition definition,
        bool replace_existing);
    [[nodiscard]] bool add_or_update(
        ToolchainDefinition definition,
        bool replace_existing,
        std::string& error);
    [[nodiscard]] Status remove(const std::string& id);
    [[nodiscard]] bool remove(const std::string& id, std::string& error);
    [[nodiscard]] Status set_enabled(const std::string& id, bool enabled);
    [[nodiscard]] bool set_enabled(
        const std::string& id,
        bool enabled,
        std::string& error);
    [[nodiscard]] Status select_default(const std::string& id);
    [[nodiscard]] bool select_default(const std::string& id, std::string& error);
    [[nodiscard]] Status reprobe(const std::string& id);
    [[nodiscard]] bool reprobe(const std::string& id, std::string& error);

    [[nodiscard]] ToolchainDefinition* find(const std::string& id);
    [[nodiscard]] const ToolchainDefinition* find(const std::string& id) const;
    [[nodiscard]] const std::vector<ToolchainDefinition>& toolchains() const noexcept;
    [[nodiscard]] const std::string& default_toolchain_id() const noexcept;

private:
    std::vector<ToolchainDefinition> toolchains_;
    std::string default_toolchain_id_;
};

}  // namespace crystal::ide
