#include "crystal/ide/toolchain.hpp"

#include "json_support.hpp"
#include "path_codec.hpp"
#include "platform_adapter.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace crystal::ide {

using Json = nlohmann::json;
using detail::path_from_utf8;
using detail::path_utf8;

const char* toolchain_source_name(ToolchainSource source) {
    switch (source) {
    case ToolchainSource::bundled:
        return "bundled";
    case ToolchainSource::user:
        return "user";
    case ToolchainSource::discovered:
        return "discovered";
    }
    return "user";
}

ToolchainDefinition create_toolchain_definition(
    std::string id,
    std::string name,
    const std::filesystem::path& root,
    ToolchainSource source) {
    ToolchainDefinition definition;
    definition.id = std::move(id);
    definition.name = std::move(name);
    definition.root = root;
    definition.source = source;
    definition.probe = probe_toolchain(root);
    definition.profiles = {
        BuildProfile{.name = "debug", .compiler_arguments = {"-g3", "-O0"}},
        BuildProfile{.name = "release", .compiler_arguments = {"-O2", "-DNDEBUG"}},
    };
    return definition;
}

namespace {

constexpr std::uintmax_t registry_file_limit = 256U * 1024U;
constexpr std::size_t registry_depth_limit = 32;

std::optional<ToolchainSource> parse_source(const std::string& value) {
    if (value == "bundled") {
        return ToolchainSource::bundled;
    }
    if (value == "user") {
        return ToolchainSource::user;
    }
    if (value == "discovered") {
        return ToolchainSource::discovered;
    }
    return std::nullopt;
}

Json definition_to_json(const ToolchainDefinition& definition) {
    Json profiles = Json::array();
    for (const BuildProfile& profile : definition.profiles) {
        profiles.push_back({
            {"name", profile.name},
            {"compilerArguments", profile.compiler_arguments},
        });
    }
    Json trusted_includes = Json::array();
    for (const std::filesystem::path& directory : definition.trusted_include_directories) {
        trusted_includes.push_back(path_utf8(directory));
    }
    return {
        {"id", definition.id},
        {"name", definition.name},
        {"root", path_utf8(definition.root)},
        {"source", toolchain_source_name(definition.source)},
        {"enabled", definition.enabled},
        {"trustedIncludeDirectories", trusted_includes},
        {"profiles", profiles},
    };
}

}  // namespace

Status ToolchainRegistry::load_from_file(const std::filesystem::path& path) {
    toolchains_.clear();
    default_toolchain_id_.clear();
    std::error_code filesystem_error;
    if (!std::filesystem::exists(path, filesystem_error)) {
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot inspect registry file: " + filesystem_error.message(),
            });
        }
        return {};
    }
    Json document;
    std::string error;
    if (!detail::json_support::read_file(
            path,
            registry_file_limit,
            registry_depth_limit,
            document,
            error)) {
        return std::unexpected(Error{ErrorCode::io_error, std::move(error)});
    }
    try {
        if (document.value("schemaVersion", 0) != 1) {
            return std::unexpected(Error{
                ErrorCode::toolchain_unavailable,
                "unsupported toolchain registry schema",
            });
        }
        default_toolchain_id_ = document.value("defaultToolchain", "");
        for (const Json& item : document.at("toolchains")) {
            ToolchainDefinition definition;
            definition.id = item.at("id").get<std::string>();
            definition.name = item.at("name").get<std::string>();
            const std::string root = item.at("root").get<std::string>();
            definition.root = path_from_utf8(root);
            if (definition.root.empty()) {
                throw std::runtime_error("invalid UTF-8 toolchain root");
            }
            const auto source = parse_source(item.at("source").get<std::string>());
            if (!source) {
                throw std::runtime_error("unknown toolchain source");
            }
            definition.source = *source;
            definition.enabled = item.value("enabled", true);
            if (item.contains("trustedIncludeDirectories")) {
                for (const Json& directory : item.at("trustedIncludeDirectories")) {
                    definition.trusted_include_directories.push_back(
                        path_from_utf8(directory.get<std::string>()));
                    if (definition.trusted_include_directories.back().empty()) {
                        throw std::runtime_error("invalid UTF-8 trusted include directory");
                    }
                    if (!definition.trusted_include_directories.back().is_absolute()) {
                        throw std::runtime_error(
                            "trusted include directory must be absolute");
                    }
                }
            }
            definition.profiles.clear();
            for (const Json& profile : item.at("profiles")) {
                definition.profiles.push_back(BuildProfile{
                    .name = profile.at("name").get<std::string>(),
                    .compiler_arguments =
                        profile.value("compilerArguments", std::vector<std::string>{}),
                });
            }
            if (definition.id.empty() || definition.name.empty() || find(definition.id)) {
                throw std::runtime_error("invalid or duplicate toolchain id");
            }
            definition.probe = probe_toolchain(definition.root);
            toolchains_.push_back(std::move(definition));
        }
        if (!default_toolchain_id_.empty()) {
            const ToolchainDefinition* selected = find(default_toolchain_id_);
            if (selected == nullptr || !selected->enabled) {
                return std::unexpected(Error{
                    ErrorCode::toolchain_unavailable,
                    "default toolchain is missing or disabled",
                });
            }
        }
        return {};
    } catch (const std::exception& exception) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            std::string("invalid toolchain registry: ") + exception.what(),
        });
    }
}

Status ToolchainRegistry::save_to_file(const std::filesystem::path& path) const {
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot create registry directory: " + filesystem_error.message(),
        });
    }
    Json document{
        {"schemaVersion", 1},
        {"defaultToolchain", default_toolchain_id_},
        {"toolchains", Json::array()},
    };
    for (const ToolchainDefinition& definition : toolchains_) {
        document["toolchains"].push_back(definition_to_json(definition));
    }
    const std::string temporary_suffix = platform::secure_random_hex(8);
    if (temporary_suffix.empty()) {
        return std::unexpected(Error{
            ErrorCode::io_error,
            "cannot generate temporary registry filename",
        });
    }
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(".tmp." + temporary_suffix);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot create temporary registry file",
            });
        }
        output << document.dump(2) << '\n';
        output.flush();
        if (!output) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot write registry file",
            });
        }
    }
    std::string error;
    if (!platform::replace_file(temporary, path, error)) {
        std::filesystem::remove(temporary, filesystem_error);
        return std::unexpected(Error{ErrorCode::io_error, std::move(error)});
    }
    return {};
}

Status ToolchainRegistry::add_or_update(
    ToolchainDefinition definition,
    bool replace_existing) {
    if (definition.id.empty() || definition.name.empty() || definition.root.empty()) {
        return std::unexpected(Error{
            ErrorCode::invalid_argument,
            "toolchain id, name and root are required",
        });
    }
    for (const std::filesystem::path& directory :
         definition.trusted_include_directories) {
        if (directory.empty() || !directory.is_absolute()) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "trusted include directory must be absolute",
            });
        }
    }
    if (definition.profiles.empty()) {
        definition.profiles = {
            BuildProfile{.name = "debug", .compiler_arguments = {"-g3", "-O0"}},
            BuildProfile{.name = "release", .compiler_arguments = {"-O2", "-DNDEBUG"}},
        };
    }
    definition.probe = probe_toolchain(definition.root);
    auto iterator = std::find_if(
        toolchains_.begin(), toolchains_.end(), [&definition](const auto& item) {
            return item.id == definition.id;
        });
    if (iterator != toolchains_.end()) {
        if (iterator->source == ToolchainSource::bundled
            && definition.source != ToolchainSource::bundled) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "discovered or user toolchains cannot replace a bundled toolchain",
            });
        }
        if (!replace_existing) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "toolchain id already exists",
            });
        }
        *iterator = std::move(definition);
    } else {
        toolchains_.push_back(std::move(definition));
    }
    if (default_toolchain_id_.empty()
        && toolchains_.back().source != ToolchainSource::discovered) {
        default_toolchain_id_ = toolchains_.back().id;
    }
    return {};
}

Status ToolchainRegistry::remove(const std::string& id) {
    const auto iterator = std::find_if(
        toolchains_.begin(), toolchains_.end(), [&id](const auto& item) {
            return item.id == id;
        });
    if (iterator == toolchains_.end()) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found",
        });
    }
    if (iterator->source == ToolchainSource::bundled) {
        return std::unexpected(Error{
            ErrorCode::conflict,
            "bundled toolchains can be disabled but not removed",
        });
    }
    toolchains_.erase(iterator);
    if (default_toolchain_id_ == id) {
        default_toolchain_id_.clear();
        const auto replacement = std::find_if(
            toolchains_.begin(), toolchains_.end(), [](const auto& item) {
                return item.enabled && item.probe.ready();
            });
        if (replacement != toolchains_.end()) {
            default_toolchain_id_ = replacement->id;
        }
    }
    return {};
}

Status ToolchainRegistry::set_enabled(const std::string& id, bool enabled) {
    ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found",
        });
    }
    if (!enabled && default_toolchain_id_ == id) {
        return std::unexpected(Error{
            ErrorCode::conflict,
            "select another default toolchain before disabling this one",
        });
    }
    definition->enabled = enabled;
    return {};
}

Status ToolchainRegistry::select_default(const std::string& id) {
    const ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found",
        });
    }
    if (!definition->enabled) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            "cannot select a disabled toolchain",
        });
    }
    if (!definition->probe.ready()) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            "cannot select a toolchain that is not ready",
        });
    }
    default_toolchain_id_ = id;
    return {};
}

Status ToolchainRegistry::reprobe(const std::string& id) {
    ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found",
        });
    }
    definition->probe = probe_toolchain(definition->root);
    return {};
}

bool ToolchainRegistry::load_from_file(
    const std::filesystem::path& path,
    std::string& error) {
    const Status loaded = load_from_file(path);
    if (loaded) {
        return true;
    }
    error = loaded.error().message;
    return false;
}

bool ToolchainRegistry::save_to_file(
    const std::filesystem::path& path,
    std::string& error) const {
    const Status saved = save_to_file(path);
    if (saved) {
        return true;
    }
    error = saved.error().message;
    return false;
}

bool ToolchainRegistry::add_or_update(
    ToolchainDefinition definition,
    bool replace_existing,
    std::string& error) {
    const Status added =
        add_or_update(std::move(definition), replace_existing);
    if (added) {
        return true;
    }
    error = added.error().message;
    return false;
}

bool ToolchainRegistry::remove(const std::string& id, std::string& error) {
    const Status removed = remove(id);
    if (removed) {
        return true;
    }
    error = removed.error().message;
    return false;
}

bool ToolchainRegistry::set_enabled(
    const std::string& id,
    bool enabled,
    std::string& error) {
    const Status changed = set_enabled(id, enabled);
    if (changed) {
        return true;
    }
    error = changed.error().message;
    return false;
}

bool ToolchainRegistry::select_default(
    const std::string& id,
    std::string& error) {
    const Status selected = select_default(id);
    if (selected) {
        return true;
    }
    error = selected.error().message;
    return false;
}

bool ToolchainRegistry::reprobe(const std::string& id, std::string& error) {
    const Status reprobed = reprobe(id);
    if (reprobed) {
        return true;
    }
    error = reprobed.error().message;
    return false;
}

ToolchainDefinition* ToolchainRegistry::find(const std::string& id) {
    const auto iterator = std::find_if(
        toolchains_.begin(), toolchains_.end(), [&id](const auto& item) {
            return item.id == id;
        });
    return iterator == toolchains_.end() ? nullptr : &*iterator;
}

const ToolchainDefinition* ToolchainRegistry::find(const std::string& id) const {
    const auto iterator = std::find_if(
        toolchains_.begin(), toolchains_.end(), [&id](const auto& item) {
            return item.id == id;
        });
    return iterator == toolchains_.end() ? nullptr : &*iterator;
}

const std::vector<ToolchainDefinition>& ToolchainRegistry::toolchains() const noexcept {
    return toolchains_;
}

const std::string& ToolchainRegistry::default_toolchain_id() const noexcept {
    return default_toolchain_id_;
}

}  // namespace crystal::ide
