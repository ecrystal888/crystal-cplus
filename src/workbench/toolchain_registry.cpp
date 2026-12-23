#include "crystal/ide/toolchain.hpp"

#include "path_codec.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#endif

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
    return {
        {"id", definition.id},
        {"name", definition.name},
        {"root", path_utf8(definition.root)},
        {"source", toolchain_source_name(definition.source)},
        {"enabled", definition.enabled},
        {"profiles", profiles},
    };
}

bool replace_file(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::string& error) {
#ifdef _WIN32
    if (MoveFileExW(
            source.c_str(),
            destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)
        == 0) {
        error = "cannot replace registry file: "
              + std::error_code(static_cast<int>(GetLastError()), std::system_category())
                    .message();
        return false;
    }
    return true;
#else
    std::error_code filesystem_error;
    std::filesystem::rename(source, destination, filesystem_error);
    if (filesystem_error) {
        error = "cannot replace registry file: " + filesystem_error.message();
        return false;
    }
    return true;
#endif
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
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open registry file";
        return false;
    }
    try {
        Json document;
        input >> document;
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
    static std::atomic<unsigned long long> sequence{0};
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(
        ".tmp." + std::to_string(sequence.fetch_add(1)));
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
    if (!replace_file(temporary, path, error)) {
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
