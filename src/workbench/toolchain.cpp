#include "crystal/ide/toolchain.hpp"

#include "crystal/ide/process.hpp"
#include "path_codec.hpp"


#include <algorithm>
#include <atomic>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace crystal::ide {

namespace {

using detail::path_from_utf8;
using detail::path_utf8;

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
    if (root.empty()) {
        info.error_code = ErrorCode::invalid_argument;
        info.probe_errors.emplace_back("toolchain root is empty");
        return info;
    }
    std::error_code filesystem_error;
    info.root = std::filesystem::absolute(root, filesystem_error).lexically_normal();
    if (filesystem_error) {
        info.root = root.lexically_normal();
        info.error_code = ErrorCode::io_error;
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
    if (!info.ready() || !info.probe_errors.empty()) {
        info.error_code = ErrorCode::toolchain_unavailable;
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
    output << ",\n  \"errorCode\": ";
    if (info.error_code) {
        append_json_string(output, error_code_name(*info.error_code));
    } else {
        output << "null";
    }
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

}  // namespace crystal::ide
