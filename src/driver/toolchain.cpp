#include "redpanda/workbench/toolchain.hpp"

#include "redpanda/workbench/process.hpp"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace redpanda::workbench {

namespace {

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
        if (std::filesystem::is_regular_file(path)) {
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
    for (char character : value) {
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
            escaped.push_back(character);
            break;
        }
    }
    return escaped;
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
    return ready() && gdb.has_value() && make.has_value()
        && missing_tools.empty() && probe_errors.empty();
}

ToolchainInfo probe_toolchain(const std::filesystem::path& root) {
    ToolchainInfo info;
    info.root = std::filesystem::absolute(root).lexically_normal();
    info.gcc = find_tool(info.root, "gcc");
    info.gxx = find_tool(info.root, "g++");
    info.gdb = find_tool(info.root, "gdb");
    info.make = find_tool(info.root, "mingw32-make");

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
    if (!info.make) {
        info.missing_tools.emplace_back("mingw32-make");
    } else {
        probe_version(*info.make, info.make_version, info.probe_errors, "mingw32-make");
    }
    return info;
}

std::string toolchain_json(const ToolchainInfo& info) {
    std::ostringstream output;
    output << "{\n";
    output << "  \"root\": ";
    append_json_string(output, info.root.generic_string());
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
            append_json_string(output, path->generic_string());
        }
        output << (comma ? ",\n" : "\n");
    };
    append_path("gcc", info.gcc, true);
    append_path("g++", info.gxx, true);
    append_path("gdb", info.gdb, true);
    append_path("make", info.make, false);
    output << "  },\n";
    output << "  \"versions\": {\n";
    output << "    \"gcc\": ";
    append_json_string(output, info.gcc_version);
    output << ",\n    \"g++\": ";
    append_json_string(output, info.gxx_version);
    output << ",\n    \"gdb\": ";
    append_json_string(output, info.gdb_version);
    output << ",\n    \"make\": ";
    append_json_string(output, info.make_version);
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

}  // namespace redpanda::workbench
