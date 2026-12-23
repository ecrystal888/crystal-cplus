#include "crystal/ide/toolchain.hpp"

#include "crystal/ide/process.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

#ifdef _WIN32
#include <windows.h>
#endif

namespace crystal::ide {

namespace {

using Json = nlohmann::json;

std::optional<std::filesystem::path> find_tool(
    const std::filesystem::path& root,
    std::string_view name) {
#ifdef _WIN32
    const std::vector<std::string> names{std::string(name) + ".exe"};
#else
    const std::vector<std::string> names{std::string(name)};
#endif
    for (const std::string& candidate : names) {
        const std::filesystem::path path = root / "bin" / candidate;
        std::error_code filesystem_error;
        if (std::filesystem::is_regular_file(path, filesystem_error)) {
            return path.lexically_normal();
        }
    }
    return std::nullopt;
}

std::string trim(std::string value) {
    const auto not_space = [](unsigned char character) {
        return std::isspace(character) == 0;
    };
    const auto first = std::find_if(value.begin(), value.end(), not_space);
    const auto last = std::find_if(value.rbegin(), value.rend(), not_space).base();
    if (first >= last) {
        return {};
    }
    return std::string(first, last);
}

std::string first_nonempty_line(std::string_view text) {
    std::istringstream stream{std::string(text)};
    std::string line;
    while (std::getline(stream, line)) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        line = trim(std::move(line));
        if (!line.empty()) {
            return line;
        }
    }
    return {};
}

void probe_version(
    const std::filesystem::path& executable,
    std::string& version,
    std::vector<std::string>& errors,
    std::string_view label) {
    const ProcessResult result = ProcessRunner::run(ProcessRequest{
        .executable = executable,
        .arguments = {"--version"},
        .timeout_milliseconds = 10U * 1000U,
    });
    if (!result.started || result.timed_out || result.exit_code != 0) {
        std::ostringstream message;
        message << label << " probe failed";
        if (!result.error_message.empty()) {
            message << ": " << result.error_message;
        } else {
            message << ": exit code " << result.exit_code;
        }
        errors.push_back(message.str());
        return;
    }
    version = first_nonempty_line(result.standard_output);
    if (version.empty()) {
        errors.push_back(std::string(label) + " probe returned no version text");
    }
}

std::string json_escape(std::string_view value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (std::size_t index = 0; index < value.size(); ++index) {
        const unsigned char character = static_cast<unsigned char>(value[index]);
        if (character >= 0x80U) {
            std::size_t length = 0;
            if ((character & 0xE0U) == 0xC0U) {
                length = 2;
            } else if ((character & 0xF0U) == 0xE0U) {
                length = 3;
            } else if ((character & 0xF8U) == 0xF0U) {
                length = 4;
            }
            bool valid = length != 0 && index + length <= value.size();
            for (std::size_t offset = 1; valid && offset < length; ++offset) {
                valid = (static_cast<unsigned char>(value[index + offset]) & 0xC0U)
                      == 0x80U;
            }
            if (valid && length == 2) {
                const unsigned int code_point =
                    ((character & 0x1FU) << 6U)
                    | (static_cast<unsigned char>(value[index + 1]) & 0x3FU);
                valid = code_point >= 0x80U;
            } else if (valid && length == 3) {
                const unsigned int code_point =
                    ((character & 0x0FU) << 12U)
                    | ((static_cast<unsigned char>(value[index + 1]) & 0x3FU) << 6U)
                    | (static_cast<unsigned char>(value[index + 2]) & 0x3FU);
                valid = code_point >= 0x800U
                     && !(code_point >= 0xD800U && code_point <= 0xDFFFU);
            } else if (valid && length == 4) {
                const unsigned int code_point =
                    ((character & 0x07U) << 18U)
                    | ((static_cast<unsigned char>(value[index + 1]) & 0x3FU) << 12U)
                    | ((static_cast<unsigned char>(value[index + 2]) & 0x3FU) << 6U)
                    | (static_cast<unsigned char>(value[index + 3]) & 0x3FU);
                valid = code_point >= 0x10000U && code_point <= 0x10FFFFU;
            }
            if (valid) {
                escaped.append(value.substr(index, length));
                index += length - 1U;
            } else {
                escaped += "\\ufffd";
            }
            continue;
        }
        switch (character) {
        case '\\':
            escaped += "\\\\";
            break;
        case '"':
            escaped += "\\\"";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            if (character < 0x20U) {
                constexpr char digits[] = "0123456789abcdef";
                escaped += "\\u00";
                escaped.push_back(digits[(character >> 4U) & 0x0FU]);
                escaped.push_back(digits[character & 0x0FU]);
            } else {
                escaped.push_back(static_cast<char>(character));
            }
            break;
        }
    }
    return escaped;
}

std::string path_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return path.string();
#endif
}

std::filesystem::path path_from_utf8(std::string_view value) {
#ifdef _WIN32
    if (value.empty()) {
        return {};
    }
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            wide.data(), required) == 0) {
        return {};
    }
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(std::string(value));
#endif
}

void append_json_string(std::ostringstream& output, std::string_view value) {
    output << '"' << json_escape(value) << '"';
}

}  // namespace

bool ToolchainInfo::ready() const noexcept {
    return gcc.has_value() && gxx.has_value()
        && !gcc_version.empty() && !gxx_version.empty();
}

bool ToolchainInfo::complete() const noexcept {
    return ready() && gdb.has_value() && gdbserver.has_value()
        && make.has_value() && windres.has_value()
        && missing_tools.empty() && probe_errors.empty();
}

ToolchainInfo probe_toolchain(const std::filesystem::path& root) {
    ToolchainInfo info;
    std::error_code filesystem_error;
    info.root = std::filesystem::absolute(root, filesystem_error).lexically_normal();
    if (filesystem_error) {
        info.root = root.lexically_normal();
        info.probe_errors.push_back(
            "cannot resolve toolchain root: " + filesystem_error.message());
        return info;
    }
    info.gcc = find_tool(info.root, "gcc");
    info.gxx = find_tool(info.root, "g++");
    info.gdb = find_tool(info.root, "gdb");
    info.gdbserver = find_tool(info.root, "gdbserver");
    info.make = find_tool(info.root, "mingw32-make");
    info.windres = find_tool(info.root, "windres");

    if (!info.gcc) {
        info.missing_tools.emplace_back("gcc");
    } else {
        probe_version(*info.gcc, info.gcc_version, info.probe_errors, "gcc");
        const ProcessResult target = ProcessRunner::run(ProcessRequest{
            .executable = *info.gcc,
            .arguments = {"-dumpmachine"},
            .timeout_milliseconds = 10U * 1000U,
        });
        if (target.started && !target.timed_out && target.exit_code == 0) {
            info.target = first_nonempty_line(target.standard_output);
        } else {
            info.probe_errors.emplace_back("cannot determine compiler target");
        }
    }
    if (!info.gxx) {
        info.missing_tools.emplace_back("g++");
    } else {
        probe_version(*info.gxx, info.gxx_version, info.probe_errors, "g++");
    }
    if (!info.gdb) {
        info.missing_tools.emplace_back("gdb");
    } else {
        probe_version(*info.gdb, info.gdb_version, info.probe_errors, "gdb");
    }
    if (!info.gdbserver) {
        info.missing_tools.emplace_back("gdbserver");
    } else {
        probe_version(
            *info.gdbserver, info.gdbserver_version, info.probe_errors, "gdbserver");
    }
    if (!info.make) {
        info.missing_tools.emplace_back("mingw32-make");
    } else {
        probe_version(*info.make, info.make_version, info.probe_errors, "mingw32-make");
    }
    if (!info.windres) {
        info.missing_tools.emplace_back("windres");
    } else {
        probe_version(*info.windres, info.windres_version, info.probe_errors, "windres");
    }
    return info;
}

std::string toolchain_json(const ToolchainInfo& info) {
    std::ostringstream output;
    output << "{\n";
    output << "  \"root\": ";
    append_json_string(output, path_utf8(info.root));
    output << ",\n  \"ready\": " << (info.ready() ? "true" : "false");
    output << ",\n  \"complete\": " << (info.complete() ? "true" : "false");
    output << ",\n  \"tools\": {\n";
    const auto append_path = [&output](std::string_view name,
                                      const std::optional<std::filesystem::path>& path,
                                      bool comma) {
        output << "    \"" << name << "\": ";
        if (!path) {
            output << "null";
        } else {
            append_json_string(output, path_utf8(*path));
        }
        output << (comma ? ",\n" : "\n");
    };
    append_path("gcc", info.gcc, true);
    append_path("g++", info.gxx, true);
    append_path("gdb", info.gdb, true);
    append_path("gdbserver", info.gdbserver, true);
    append_path("make", info.make, true);
    append_path("windres", info.windres, false);
    output << "  },\n";
    output << "  \"versions\": {\n";
    output << "    \"gcc\": ";
    append_json_string(output, info.gcc_version);
    output << ",\n    \"g++\": ";
    append_json_string(output, info.gxx_version);
    output << ",\n    \"gdb\": ";
    append_json_string(output, info.gdb_version);
    output << ",\n    \"gdbserver\": ";
    append_json_string(output, info.gdbserver_version);
    output << ",\n    \"make\": ";
    append_json_string(output, info.make_version);
    output << ",\n    \"windres\": ";
    append_json_string(output, info.windres_version);
    output << ",\n    \"target\": ";
    append_json_string(output, info.target);
    output << "\n  },\n  \"missingTools\": [";
    for (std::size_t index = 0; index < info.missing_tools.size(); ++index) {
        if (index != 0) {
            output << ", ";
        }
        append_json_string(output, info.missing_tools[index]);
    }
    output << "],\n  \"probeErrors\": [";
    for (std::size_t index = 0; index < info.probe_errors.size(); ++index) {
        if (index != 0) {
            output << ", ";
        }
        append_json_string(output, info.probe_errors[index]);
    }
    output << "]\n}\n";
    return output.str();
}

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
