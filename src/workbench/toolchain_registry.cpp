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

ErrorCode load_error_code(const std::string& error) {
    if (error.starts_with("cannot inspect")
        || error.starts_with("cannot open")
        || error.starts_with("cannot read")
        || error.starts_with("JSON file")
        || error.starts_with("JSON nesting")) {
        return ErrorCode::io_error;
    }
    return ErrorCode::toolchain_unavailable;
}

ErrorCode add_error_code(const std::string& error) {
    if (error.find("already exists") != std::string::npos
        || error.find("cannot replace a bundled") != std::string::npos) {
        return ErrorCode::conflict;
    }
    return ErrorCode::invalid_argument;
}

ErrorCode remove_error_code(const std::string& error) {
    if (error == "toolchain not found") {
        return ErrorCode::not_found;
    }
    return ErrorCode::conflict;
}

ErrorCode enabled_error_code(const std::string& error) {
    if (error == "toolchain not found") {
        return ErrorCode::not_found;
    }
    return ErrorCode::conflict;
}

ErrorCode select_error_code(const std::string& error) {
    if (error == "toolchain not found") {
        return ErrorCode::not_found;
    }
    return ErrorCode::toolchain_unavailable;
}

ErrorCode reprobe_error_code(const std::string& error) {
    if (error == "toolchain not found") {
        return ErrorCode::not_found;
    }
    return ErrorCode::invalid_argument;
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

bool ToolchainRegistry::load_from_file(
    const std::filesystem::path& path,
    std::string& error) {
    toolchains_.clear();
    default_toolchain_id_.clear();
    std::error_code filesystem_error;
    if (!std::filesystem::exists(path, filesystem_error)) {
        if (filesystem_error) {
            error = "cannot inspect registry file: " + filesystem_error.message();
            return false;
        }
        return true;
    }
    Json document;
    if (!detail::json_support::read_file(
            path,
            registry_file_limit,
            registry_depth_limit,
            document,
            error)) {
        return false;
    }
    try {
        if (document.value("schemaVersion", 0) != 1) {
            error = "unsupported toolchain registry schema";
            return false;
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
                error = "default toolchain is missing or disabled";
                return false;
            }
        }
        return true;
    } catch (const std::exception& exception) {
        error = std::string("invalid toolchain registry: ") + exception.what();
        return false;
    }
}

bool ToolchainRegistry::save_to_file(
    const std::filesystem::path& path,
    std::string& error) const {
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot create registry directory: " + filesystem_error.message();
        return false;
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
        error = "cannot generate temporary registry filename";
        return false;
    }
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(".tmp." + temporary_suffix);
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            error = "cannot create temporary registry file";
            return false;
        }
        output << document.dump(2) << '\n';
        output.flush();
        if (!output) {
            error = "cannot write registry file";
            return false;
        }
    }
    if (!platform::replace_file(temporary, path, error)) {
        std::filesystem::remove(temporary, filesystem_error);
        return false;
    }
    return true;
}

bool ToolchainRegistry::add_or_update(
    ToolchainDefinition definition,
    bool replace_existing,
    std::string& error) {
    if (definition.id.empty() || definition.name.empty() || definition.root.empty()) {
        error = "toolchain id, name and root are required";
        return false;
    }
    for (const std::filesystem::path& directory :
         definition.trusted_include_directories) {
        if (directory.empty() || !directory.is_absolute()) {
            error = "trusted include directory must be absolute";
            return false;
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
            error = "discovered or user toolchains cannot replace a bundled toolchain";
            return false;
        }
        if (!replace_existing) {
            error = "toolchain id already exists";
            return false;
        }
        *iterator = std::move(definition);
    } else {
        toolchains_.push_back(std::move(definition));
    }
    if (default_toolchain_id_.empty()
        && toolchains_.back().source != ToolchainSource::discovered) {
        default_toolchain_id_ = toolchains_.back().id;
    }
    return true;
}

bool ToolchainRegistry::remove(const std::string& id, std::string& error) {
    const auto iterator = std::find_if(
        toolchains_.begin(), toolchains_.end(), [&id](const auto& item) {
            return item.id == id;
        });
    if (iterator == toolchains_.end()) {
        error = "toolchain not found";
        return false;
    }
    if (iterator->source == ToolchainSource::bundled) {
        error = "bundled toolchains can be disabled but not removed";
        return false;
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
    return true;
}

bool ToolchainRegistry::set_enabled(
    const std::string& id,
    bool enabled,
    std::string& error) {
    ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        error = "toolchain not found";
        return false;
    }
    if (!enabled && default_toolchain_id_ == id) {
        error = "select another default toolchain before disabling this one";
        return false;
    }
    definition->enabled = enabled;
    return true;
}

bool ToolchainRegistry::select_default(const std::string& id, std::string& error) {
    const ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        error = "toolchain not found";
        return false;
    }
    if (!definition->enabled) {
        error = "cannot select a disabled toolchain";
        return false;
    }
    if (!definition->probe.ready()) {
        error = "cannot select a toolchain that is not ready";
        return false;
    }
    default_toolchain_id_ = id;
    return true;
}

bool ToolchainRegistry::reprobe(const std::string& id, std::string& error) {
    ToolchainDefinition* definition = find(id);
    if (definition == nullptr) {
        error = "toolchain not found";
        return false;
    }
    definition->probe = probe_toolchain(definition->root);
    return true;
}

Status ToolchainRegistry::load_from_file(const std::filesystem::path& path) {
    std::string error;
    if (load_from_file(path, error)) {
        return {};
    }
    const ErrorCode code = load_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
}

Status ToolchainRegistry::save_to_file(const std::filesystem::path& path) const {
    std::string error;
    if (save_to_file(path, error)) {
        return {};
    }
    return std::unexpected(Error{ErrorCode::io_error, std::move(error)});
}

Status ToolchainRegistry::add_or_update(
    ToolchainDefinition definition,
    bool replace_existing) {
    std::string error;
    if (add_or_update(std::move(definition), replace_existing, error)) {
        return {};
    }
    const ErrorCode code = add_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
}

Status ToolchainRegistry::remove(const std::string& id) {
    std::string error;
    if (remove(id, error)) {
        return {};
    }
    const ErrorCode code = remove_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
}

Status ToolchainRegistry::set_enabled(const std::string& id, bool enabled) {
    std::string error;
    if (set_enabled(id, enabled, error)) {
        return {};
    }
    const ErrorCode code = enabled_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
}

Status ToolchainRegistry::select_default(const std::string& id) {
    std::string error;
    if (select_default(id, error)) {
        return {};
    }
    const ErrorCode code = select_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
}

Status ToolchainRegistry::reprobe(const std::string& id) {
    std::string error;
    if (reprobe(id, error)) {
        return {};
    }
    const ErrorCode code = reprobe_error_code(error);
    return std::unexpected(Error{code, std::move(error)});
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
