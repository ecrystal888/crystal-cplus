#include "redpanda/workbench/compiler.hpp"
#include "redpanda/workbench/toolchain.hpp"

#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using redpanda::workbench::BuildConfiguration;
using redpanda::workbench::BuildRequest;
using redpanda::workbench::CompilerService;
using redpanda::workbench::ProgramRunner;
using redpanda::workbench::RunRequest;

std::string wide_to_utf8(const std::wstring& text) {
#ifdef _WIN32
    if (text.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return std::string(text.begin(), text.end());
#endif
}

std::optional<std::uint32_t> parse_unsigned(const std::wstring& text) {
    try {
        std::size_t consumed = 0;
        const unsigned long value = std::stoul(text, &consumed, 10);
        if (consumed != text.size()) {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(value);
    } catch (...) {
        return std::nullopt;
    }
}

void write_stdout(std::string_view text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

void write_stderr(std::string_view text) {
    std::fwrite(text.data(), 1, text.size(), stderr);
    std::fflush(stderr);
}

void print_usage() {
    write_stdout(
        "redpanda-workbench 0.1.0\n"
        "\n"
        "Usage:\n"
        "  redpanda-workbench toolchain --root DIR [--json]\n"
        "  redpanda-workbench build SOURCE --output FILE [--compiler EXE]\n"
        "      [--config debug|release] [--workdir DIR] [--timeout MS] [-- COMPILER_ARGS...]\n"
        "  redpanda-workbench run EXE [--workdir DIR] [--timeout MS] [--stdin TEXT] [-- ARGS...]\n"
        "\n"
        "The environment variable REDPANDA_CXX supplies the default C++ compiler.\n");
}

int command_toolchain(const std::vector<std::wstring>& arguments) {
    std::filesystem::path root;
    bool json = false;
    for (std::size_t index = 0; index < arguments.size(); ++index) {
        if (arguments[index] == L"--root" && index + 1 < arguments.size()) {
            root = std::filesystem::path(arguments[++index]);
        } else if (arguments[index] == L"--json") {
            json = true;
        } else {
            write_stderr("unknown toolchain option: " + wide_to_utf8(arguments[index]) + "\n");
            return 2;
        }
    }
    if (root.empty()) {
        write_stderr("toolchain requires --root DIR\n");
        return 2;
    }
    const auto info = redpanda::workbench::probe_toolchain(root);
    if (json) {
        write_stdout(redpanda::workbench::toolchain_json(info));
    } else {
        write_stdout("Root: " + info.root.generic_string() + "\n");
        write_stdout("Ready: " + std::string(info.ready() ? "yes" : "no") + "\n");
        write_stdout("Complete: " + std::string(info.complete() ? "yes" : "no") + "\n");
        write_stdout("GCC: " + info.gcc_version + "\n");
        write_stdout("G++: " + info.gxx_version + "\n");
        write_stdout("GDB: " + info.gdb_version + "\n");
        write_stdout("Make: " + info.make_version + "\n");
        write_stdout("Target: " + info.target + "\n");
        if (!info.missing_tools.empty()) {
            write_stdout("Missing:");
            for (const auto& tool : info.missing_tools) {
                write_stdout(" " + tool);
            }
            write_stdout("\n");
        }
        for (const auto& error : info.probe_errors) {
            write_stdout("Probe error: " + error + "\n");
        }
    }
    return info.ready() ? 0 : 1;
}

int command_build(const std::vector<std::wstring>& arguments) {
    if (arguments.empty()) {
        write_stderr("build requires SOURCE\n");
        return 2;
    }
    BuildRequest request;
    request.source = std::filesystem::path(arguments[0]);
    if (const wchar_t* compiler = _wgetenv(L"REDPANDA_CXX"); compiler != nullptr) {
        request.compiler = std::filesystem::path(compiler);
    }

    std::size_t index = 1;
    while (index < arguments.size()) {
        const std::wstring& option = arguments[index];
        if (option == L"--") {
            ++index;
            for (; index < arguments.size(); ++index) {
                request.compiler_arguments.push_back(wide_to_utf8(arguments[index]));
            }
            break;
        }
        if ((option == L"--output" || option == L"--compiler" || option == L"--config"
             || option == L"--workdir" || option == L"--timeout")
            && index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        }
        if (option == L"--output") {
            request.output = std::filesystem::path(arguments[++index]);
        } else if (option == L"--compiler") {
            request.compiler = std::filesystem::path(arguments[++index]);
        } else if (option == L"--config") {
            const std::wstring value = arguments[++index];
            if (value == L"debug") {
                request.configuration = BuildConfiguration::debug;
            } else if (value == L"release") {
                request.configuration = BuildConfiguration::release;
            } else {
                write_stderr("--config must be debug or release\n");
                return 2;
            }
        } else if (option == L"--workdir") {
            request.working_directory = std::filesystem::path(arguments[++index]);
        } else if (option == L"--timeout") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--timeout must be a non-negative integer\n");
                return 2;
            }
            request.timeout_milliseconds = *value;
        } else {
            write_stderr("unknown build option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
        ++index;
    }
    if (request.output.empty()) {
        write_stderr("build requires --output FILE\n");
        return 2;
    }
    if (request.compiler.empty()) {
        request.compiler = L"g++.exe";
    }

    const auto result = CompilerService::build(request);
    for (const auto& diagnostic : result.diagnostics) {
        write_stdout(redpanda::workbench::format_diagnostic(diagnostic) + "\n");
    }
    if (!result.process.standard_output.empty()) {
        write_stdout(result.process.standard_output);
    }
    if (!result.process.standard_error.empty() && result.diagnostics.empty()) {
        write_stdout(result.process.standard_error);
    }
    if (!result.error_message.empty()) {
        write_stderr("build: " + result.error_message + "\n");
    }
    if (result.process.started && result.process.exit_code != 0) {
        return result.process.exit_code;
    }
    return result.success ? 0 : 1;
}

int command_run(const std::vector<std::wstring>& arguments) {
    if (arguments.empty()) {
        write_stderr("run requires EXE\n");
        return 2;
    }
    RunRequest request;
    request.executable = std::filesystem::path(arguments[0]);
    std::size_t index = 1;
    while (index < arguments.size()) {
        const std::wstring& option = arguments[index];
        if (option == L"--") {
            ++index;
            for (; index < arguments.size(); ++index) {
                request.arguments.push_back(wide_to_utf8(arguments[index]));
            }
            break;
        }
        if ((option == L"--workdir" || option == L"--timeout" || option == L"--stdin")
            && index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        }
        if (option == L"--workdir") {
            request.working_directory = std::filesystem::path(arguments[++index]);
        } else if (option == L"--timeout") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--timeout must be a non-negative integer\n");
                return 2;
            }
            request.timeout_milliseconds = *value;
        } else if (option == L"--stdin") {
            request.standard_input = wide_to_utf8(arguments[++index]);
        } else {
            write_stderr("unknown run option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
        ++index;
    }

    const auto result = ProgramRunner::run(request);
    write_stdout(result.standard_output);
    write_stderr(result.standard_error);
    if (!result.started) {
        write_stderr("run: " + result.error_message + "\n");
        return 1;
    }
    if (result.timed_out) {
        write_stderr("run: program timed out\n");
        return 124;
    }
    return result.exit_code;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    std::vector<std::wstring> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        arguments.emplace_back(argv[index]);
    }
#else
int main(int argc, char* argv[]) {
    std::vector<std::wstring> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        const std::string value(argv[index]);
        arguments.emplace_back(value.begin(), value.end());
    }
#endif
    if (arguments.empty() || arguments[0] == L"--help" || arguments[0] == L"-h") {
        print_usage();
        return arguments.empty() ? 2 : 0;
    }
    if (arguments[0] == L"--version") {
        write_stdout("redpanda-workbench 0.1.0\n");
        return 0;
    }
    const std::wstring command = arguments[0];
    arguments.erase(arguments.begin());
    if (command == L"toolchain") {
        return command_toolchain(arguments);
    }
    if (command == L"build") {
        return command_build(arguments);
    }
    if (command == L"run") {
        return command_run(arguments);
    }
    write_stderr("unknown command: " + wide_to_utf8(command) + "\n");
    print_usage();
    return 2;
}
