#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

using crystal::ide::BuildConfiguration;
using crystal::ide::BuildRequest;
using crystal::ide::CompileAndRunRequest;
using crystal::ide::CompileAndRunService;
using crystal::ide::CompilerService;
using crystal::ide::ProgramRunner;
using crystal::ide::ProjectBuildRequest;
using crystal::ide::ProjectBuildService;
using crystal::ide::ProjectFile;
using crystal::ide::RunRequest;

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
    if (text.empty() || text.front() == L'-') {
        return std::nullopt;
    }
    try {
        std::size_t consumed = 0;
        const unsigned long long value = std::stoull(text, &consumed, 10);
        if (consumed != text.size()
            || value > std::numeric_limits<std::uint32_t>::max()) {
            return std::nullopt;
        }
        return static_cast<std::uint32_t>(value);
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<std::wstring> get_environment(const wchar_t* name) {
#ifdef _WIN32
    const wchar_t* value = _wgetenv(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::wstring(value);
#else
    std::string narrow;
    for (const wchar_t character : std::wstring_view(name)) {
        narrow.push_back(static_cast<char>(character));
    }
    const char* value = std::getenv(narrow.c_str());
    if (value == nullptr) {
        return std::nullopt;
    }
    return std::wstring(value, value + std::char_traits<char>::length(value));
#endif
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
        "crystal-cpp-ide " CRYSTAL_VERSION "\n"
        "\n"
        "Usage:\n"
        "  crystal-cpp-ide toolchain --root DIR [--json]\n"
        "  crystal-cpp-ide toolchain list --config FILE\n"
        "  crystal-cpp-ide toolchain add --config FILE --id ID --name NAME --root DIR\n"
        "      [--source bundled|user|discovered] [--replace]\n"
        "  crystal-cpp-ide toolchain update --config FILE --id ID [--name NAME] [--root DIR]\n"
        "  crystal-cpp-ide toolchain discover --config FILE\n"
        "  crystal-cpp-ide toolchain remove|enable|disable|reprobe|select --config FILE --id ID\n"
        "  crystal-cpp-ide build SOURCE --output FILE [--compiler EXE]\n"
        "      [--toolchain-config FILE] [--toolchain ID] [--config debug|release]\n"
        "      [--workdir DIR] [--timeout MS] [-- COMPILER_ARGS...]\n"
        "  crystal-cpp-ide compile-run SOURCE --output FILE [--compiler EXE]\n"
        "      [--config debug|release] [--workdir DIR] [--timeout MS]\n"
        "      [--run-timeout MS] [--stdin TEXT] [--compiler-arg ARG]... [--run-arg ARG]...\n"
        "  crystal-cpp-ide run EXE [--workdir DIR] [--timeout MS] [--stdin TEXT] [-- ARGS...]\n"
        "  crystal-cpp-ide project new --template NAME --name NAME --root DIR\n"
        "  crystal-cpp-ide project list FILE\n"
        "  crystal-cpp-ide project build FILE --toolchain-config FILE [--toolchain ID]\n"
        "      [--config debug|release] [--timeout MS]\n"
        "  crystal-cpp-ide project clean FILE\n"
        "\n"
        "The environment variable CRYSTAL_CXX supplies the default C++ compiler.\n");
}

int command_toolchain_registry(const std::vector<std::wstring>& arguments) {
    const std::wstring operation = arguments[0];
    std::filesystem::path config;
    std::string id;
    std::string name;
    std::filesystem::path root;
    std::string source_name = "user";
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
    bool replace = false;
    for (std::size_t index = 1; index < arguments.size(); ++index) {
        const std::wstring& option = arguments[index];
        if (option == L"--replace") {
            replace = true;
            continue;
        }
        if (index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        }
        if (option == L"--config") {
            config = std::filesystem::path(arguments[++index]);
        } else if (option == L"--id") {
            id = wide_to_utf8(arguments[++index]);
        } else if (option == L"--name") {
            name = wide_to_utf8(arguments[++index]);
        } else if (option == L"--root") {
            root = std::filesystem::path(arguments[++index]);
        } else if (option == L"--source") {
            source_name = wide_to_utf8(arguments[++index]);
        } else if (option == L"--debug-arg") {
            debug_arguments.push_back(wide_to_utf8(arguments[++index]));
        } else if (option == L"--release-arg") {
            release_arguments.push_back(wide_to_utf8(arguments[++index]));
        } else {
            write_stderr("unknown registry option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
    }
    if (config.empty()) {
        write_stderr("toolchain registry requires --config FILE\n");
        return 2;
    }

    crystal::ide::ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(config, error)) {
        write_stderr("toolchain registry: " + error + "\n");
        return 1;
    }

    bool changed = false;
    if (operation == L"list") {
        for (const auto& definition : registry.toolchains()) {
            write_stdout(
                definition.id + " | " + definition.name + " | "
                + crystal::ide::toolchain_source_name(definition.source) + " | "
                + std::string(definition.enabled ? "enabled" : "disabled") + " | "
                + std::string(definition.probe.ready() ? "ready" : "not-ready") + " | "
                + (definition.probe.target.empty() ? "unknown-target" : definition.probe.target)
                + " | "
                + definition.root.generic_string()
                + (registry.default_toolchain_id() == definition.id ? " | default" : "")
                + "\n");
        }
    } else if (operation == L"add" || operation == L"update") {
        if (id.empty()) {
            write_stderr("toolchain operation requires --id\n");
            return 2;
        }
        if (operation == L"add") {
            if (name.empty() || root.empty()) {
                write_stderr("toolchain add requires --name and --root\n");
                return 2;
            }
            crystal::ide::ToolchainSource source = crystal::ide::ToolchainSource::user;
            if (source_name == "bundled") {
                source = crystal::ide::ToolchainSource::bundled;
            } else if (source_name == "discovered") {
                source = crystal::ide::ToolchainSource::discovered;
            } else if (source_name != "user") {
                write_stderr("--source must be bundled, user or discovered\n");
                return 2;
            }
            auto definition = crystal::ide::create_toolchain_definition(
                id, name, root, source);
            if (!debug_arguments.empty()) {
                definition.profiles[0].compiler_arguments = debug_arguments;
            }
            if (!release_arguments.empty()) {
                definition.profiles[1].compiler_arguments = release_arguments;
            }
            if (!registry.add_or_update(std::move(definition), replace, error)) {
                write_stderr("toolchain registry: " + error + "\n");
                return 1;
            }
        } else {
            const auto* existing = registry.find(id);
            if (existing == nullptr) {
                write_stderr("toolchain registry: toolchain not found\n");
                return 1;
            }
            auto definition = *existing;
            if (!name.empty()) {
                definition.name = name;
            }
            if (!root.empty()) {
                definition.root = root;
            }
            if (!debug_arguments.empty() && !definition.profiles.empty()) {
                definition.profiles[0].compiler_arguments = debug_arguments;
            }
            if (!release_arguments.empty() && definition.profiles.size() > 1) {
                definition.profiles[1].compiler_arguments = release_arguments;
            }
            if (!registry.add_or_update(std::move(definition), true, error)) {
                write_stderr("toolchain registry: " + error + "\n");
                return 1;
            }
        }
        changed = true;
    } else if (operation == L"discover") {
        const auto path_value = get_environment(L"PATH");
        if (!path_value) {
            write_stderr("PATH is not available for toolchain discovery\n");
            return 1;
        }
        std::size_t position = 0;
        while (position <= path_value->size()) {
            const std::size_t separator = path_value->find(L';', position);
            const std::wstring entry = path_value->substr(
                position, separator == std::wstring::npos
                              ? std::wstring::npos
                              : separator - position);
            if (!entry.empty()) {
                const std::filesystem::path bin = std::filesystem::path(entry);
                const std::filesystem::path candidate_root = bin.parent_path();
                if (bin.filename() == L"bin" && !candidate_root.empty()
                    && std::filesystem::is_regular_file(bin / "gcc.exe")
                    && std::filesystem::is_regular_file(bin / "g++.exe")) {
                    std::error_code canonical_error;
                    const std::filesystem::path canonical =
                        std::filesystem::weakly_canonical(candidate_root, canonical_error);
                    const auto duplicate = std::find_if(
                        registry.toolchains().begin(), registry.toolchains().end(),
                        [&canonical, &candidate_root](const auto& item) {
                            std::error_code existing_error;
                            const auto existing =
                                std::filesystem::weakly_canonical(item.root, existing_error);
                            return existing == canonical
                                || item.root.lexically_normal() == candidate_root.lexically_normal();
                        });
                    if (duplicate == registry.toolchains().end()) {
                        std::string discovered_id =
                            "discovered-" + std::to_string(registry.toolchains().size() + 1);
                        while (registry.find(discovered_id) != nullptr) {
                            discovered_id.push_back('x');
                        }
                        auto definition = crystal::ide::create_toolchain_definition(
                            discovered_id,
                            "Discovered " + candidate_root.filename().generic_string(),
                            candidate_root,
                            crystal::ide::ToolchainSource::discovered);
                        if (!registry.add_or_update(std::move(definition), false, error)) {
                            write_stderr("toolchain discovery: " + error + "\n");
                            return 1;
                        }
                        changed = true;
                    }
                }
            }
            if (separator == std::wstring::npos) {
                break;
            }
            position = separator + 1;
        }
    } else {
        if (id.empty()) {
            write_stderr("toolchain operation requires --id\n");
            return 2;
        }
        if (operation == L"remove") {
            changed = registry.remove(id, error);
        } else if (operation == L"enable") {
            changed = registry.set_enabled(id, true, error);
        } else if (operation == L"disable") {
            changed = registry.set_enabled(id, false, error);
        } else if (operation == L"reprobe") {
            changed = registry.reprobe(id, error);
        } else if (operation == L"select") {
            changed = registry.select_default(id, error);
        } else {
            write_stderr("unknown toolchain operation: " + wide_to_utf8(operation) + "\n");
            return 2;
        }
        if (!changed) {
            write_stderr("toolchain registry: " + error + "\n");
            return 1;
        }
        changed = true;
    }
    if (changed && !registry.save_to_file(config, error)) {
        write_stderr("toolchain registry: " + error + "\n");
        return 1;
    }
    return 0;
}

int command_toolchain(const std::vector<std::wstring>& arguments) {
    if (!arguments.empty()) {
        const std::wstring& operation = arguments[0];
        if (operation == L"list" || operation == L"add" || operation == L"update"
            || operation == L"discover"
            || operation == L"remove" || operation == L"enable"
            || operation == L"disable" || operation == L"reprobe"
            || operation == L"select") {
            return command_toolchain_registry(arguments);
        }
    }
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
    const auto info = crystal::ide::probe_toolchain(root);
    if (json) {
        write_stdout(crystal::ide::toolchain_json(info));
    } else {
        write_stdout("Root: " + info.root.generic_string() + "\n");
        write_stdout("Ready: " + std::string(info.ready() ? "yes" : "no") + "\n");
        write_stdout("Complete: " + std::string(info.complete() ? "yes" : "no") + "\n");
        write_stdout("GCC: " + info.gcc_version + "\n");
        write_stdout("G++: " + info.gxx_version + "\n");
        write_stdout("GDB: " + info.gdb_version + "\n");
        write_stdout("GDB Server: " + info.gdbserver_version + "\n");
        write_stdout("Make: " + info.make_version + "\n");
        write_stdout("WinRes: " + info.windres_version + "\n");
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

bool apply_registered_toolchain(
    BuildRequest& request,
    const std::filesystem::path& config,
    const std::string& requested_id,
    std::string& error) {
    crystal::ide::ToolchainRegistry registry;
    if (!registry.load_from_file(config, error)) {
        return false;
    }
    const std::string selected_id = requested_id.empty()
                                        ? registry.default_toolchain_id()
                                        : requested_id;
    const auto* definition = registry.find(selected_id);
    if (definition == nullptr) {
        error = "toolchain not found: " + selected_id;
        return false;
    }
    if (!definition->enabled || !definition->probe.ready()
        || !definition->probe.gxx) {
        error = "toolchain is disabled or not ready: " + selected_id;
        return false;
    }
    const std::string profile_name =
        request.configuration == BuildConfiguration::debug ? "debug" : "release";
    const auto profile = std::find_if(
        definition->profiles.begin(), definition->profiles.end(),
        [&profile_name](const auto& candidate) {
            return candidate.name == profile_name;
        });
    if (profile == definition->profiles.end()) {
        error = "toolchain has no profile: " + profile_name;
        return false;
    }
    request.compiler = *definition->probe.gxx;
    request.compiler_arguments.insert(
        request.compiler_arguments.end(),
        profile->compiler_arguments.begin(),
        profile->compiler_arguments.end());
    request.use_profile_arguments = true;
    return true;
}

int command_build(const std::vector<std::wstring>& arguments) {
    if (arguments.empty()) {
        write_stderr("build requires SOURCE\n");
        return 2;
    }
    BuildRequest request;
    request.source = std::filesystem::path(arguments[0]);
    if (const auto compiler = get_environment(L"CRYSTAL_CXX")) {
        request.compiler = std::filesystem::path(*compiler);
    }
    std::filesystem::path registry_config;
    std::string toolchain_id;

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
             || option == L"--toolchain-config" || option == L"--toolchain"
             || option == L"--workdir" || option == L"--timeout")
            && index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        }
        if (option == L"--output") {
            request.output = std::filesystem::path(arguments[++index]);
        } else if (option == L"--compiler") {
            request.compiler = std::filesystem::path(arguments[++index]);
        } else if (option == L"--toolchain-config") {
            registry_config = std::filesystem::path(arguments[++index]);
        } else if (option == L"--toolchain") {
            toolchain_id = wide_to_utf8(arguments[++index]);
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
    if (!registry_config.empty()) {
        std::string registry_error;
        if (!apply_registered_toolchain(
                request, registry_config, toolchain_id, registry_error)) {
            write_stderr("build: " + registry_error + "\n");
            return 1;
        }
    }
    if (request.compiler.empty()) {
        write_stderr("build requires --compiler or CRYSTAL_CXX with an absolute path\n");
        return 2;
    }

    const auto result = CompilerService::build(request);
    for (const auto& diagnostic : result.diagnostics) {
        write_stdout(crystal::ide::format_diagnostic(diagnostic) + "\n");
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

int command_compile_run(const std::vector<std::wstring>& arguments) {
    if (arguments.empty()) {
        write_stderr("compile-run requires SOURCE\n");
        return 2;
    }
    CompileAndRunRequest request;
    request.build.source = std::filesystem::path(arguments[0]);
    if (const auto compiler = get_environment(L"CRYSTAL_CXX")) {
        request.build.compiler = std::filesystem::path(*compiler);
    }
    std::filesystem::path registry_config;
    std::string toolchain_id;
    std::size_t index = 1;
    while (index < arguments.size()) {
        const std::wstring& option = arguments[index];
        if (option == L"--compiler-arg" && index + 1 < arguments.size()) {
            request.build.compiler_arguments.push_back(wide_to_utf8(arguments[++index]));
        } else if (option == L"--run-arg" && index + 1 < arguments.size()) {
            request.run.arguments.push_back(wide_to_utf8(arguments[++index]));
        } else if ((option == L"--output" || option == L"--compiler" || option == L"--config"
                    || option == L"--toolchain-config" || option == L"--toolchain"
                    || option == L"--workdir" || option == L"--timeout"
                    || option == L"--run-timeout" || option == L"--stdin")
                   && index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        } else if (option == L"--output") {
            request.build.output = std::filesystem::path(arguments[++index]);
        } else if (option == L"--compiler") {
            request.build.compiler = std::filesystem::path(arguments[++index]);
        } else if (option == L"--toolchain-config") {
            registry_config = std::filesystem::path(arguments[++index]);
        } else if (option == L"--toolchain") {
            toolchain_id = wide_to_utf8(arguments[++index]);
        } else if (option == L"--config") {
            const std::wstring value = arguments[++index];
            if (value == L"debug") {
                request.build.configuration = BuildConfiguration::debug;
            } else if (value == L"release") {
                request.build.configuration = BuildConfiguration::release;
            } else {
                write_stderr("--config must be debug or release\n");
                return 2;
            }
        } else if (option == L"--workdir") {
            request.build.working_directory = std::filesystem::path(arguments[++index]);
            request.run.working_directory = request.build.working_directory;
        } else if (option == L"--timeout") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--timeout must be a non-negative integer\n");
                return 2;
            }
            request.build.timeout_milliseconds = *value;
        } else if (option == L"--run-timeout") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--run-timeout must be a non-negative integer\n");
                return 2;
            }
            request.run.timeout_milliseconds = *value;
        } else if (option == L"--stdin") {
            request.run.standard_input = wide_to_utf8(arguments[++index]);
        } else {
            write_stderr("unknown compile-run option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
        ++index;
    }
    if (request.build.output.empty()) {
        write_stderr("compile-run requires --output FILE\n");
        return 2;
    }
    if (!registry_config.empty()) {
        std::string registry_error;
        if (!apply_registered_toolchain(
                request.build, registry_config, toolchain_id, registry_error)) {
            write_stderr("compile-run: " + registry_error + "\n");
            return 1;
        }
    }
    if (request.build.compiler.empty()) {
        write_stderr(
            "compile-run requires --compiler or CRYSTAL_CXX with an absolute path\n");
        return 2;
    }

    const auto result = CompileAndRunService::run(request);
    for (const auto& diagnostic : result.build.diagnostics) {
        write_stdout(crystal::ide::format_diagnostic(diagnostic) + "\n");
    }
    if (!result.build.process.standard_output.empty()) {
        write_stdout(result.build.process.standard_output);
    }
    if (!result.build.process.standard_error.empty() && result.build.diagnostics.empty()) {
        write_stdout(result.build.process.standard_error);
    }
    if (result.run) {
        write_stdout(result.run->standard_output);
        write_stderr(result.run->standard_error);
        if (result.run->termination_reason == crystal::ide::ProcessTerminationReason::cancelled) {
            write_stderr("compile-run: program cancelled\n");
            return 130;
        }
        if (result.run->timed_out) {
            write_stderr("compile-run: program timed out\n");
            return 124;
        }
        if (result.run->started
            && result.run->termination_reason
                   == crystal::ide::ProcessTerminationReason::exited) {
            return result.run->exit_code;
        }
    }
    if (!result.error_message.empty()) {
        write_stderr("compile-run: " + result.error_message + "\n");
    }
    return result.success ? 0 : 1;
}

int command_project(const std::vector<std::wstring>& arguments) {
    if (arguments.empty()) {
        write_stderr("project requires new, list, build or clean\n");
        return 2;
    }
    const std::wstring operation = arguments[0];
    if (operation == L"new") {
        std::wstring template_name;
        std::wstring project_name;
        std::filesystem::path root;
        for (std::size_t index = 1; index < arguments.size(); ++index) {
            if (index + 1 >= arguments.size()) {
                write_stderr("missing project new option value\n");
                return 2;
            }
            if (arguments[index] == L"--template") {
                template_name = arguments[++index];
            } else if (arguments[index] == L"--name") {
                project_name = arguments[++index];
            } else if (arguments[index] == L"--root") {
                root = std::filesystem::path(arguments[++index]);
            } else {
                write_stderr("unknown project new option: " + wide_to_utf8(arguments[index]) + "\n");
                return 2;
            }
        }
        if (template_name.empty() || project_name.empty() || root.empty()) {
            write_stderr("project new requires --template, --name and --root\n");
            return 2;
        }
        const auto created = crystal::ide::create_project_from_template(
            wide_to_utf8(template_name), wide_to_utf8(project_name), root);
        if (!created.success) {
            write_stderr("project new: " + created.error_message + "\n");
            return 1;
        }
        write_stdout(created.project_file.generic_string() + "\n");
        return 0;
    }
    if (arguments.size() < 2) {
        write_stderr("project operation requires PROJECT_FILE\n");
        return 2;
    }
    const std::filesystem::path project_file(arguments[1]);
    if (operation == L"list") {
        ProjectFile project;
        std::string error;
        if (!project.load_from_file(project_file, error)) {
            write_stderr("project list: " + error + "\n");
            return 1;
        }
        for (const auto& target : project.targets) {
            write_stdout(
                target.name + " | " + crystal::ide::project_target_type_name(target.type)
                + " | " + std::to_string(target.source_files.size()) + " units\n");
        }
        return 0;
    }
    if (operation == L"clean") {
        std::string error;
        if (!ProjectBuildService::clean(project_file, error)) {
            write_stderr("project clean: " + error + "\n");
            return 1;
        }
        return 0;
    }
    if (operation != L"build") {
        write_stderr("unknown project operation: " + wide_to_utf8(operation) + "\n");
        return 2;
    }

    ProjectBuildRequest request;
    request.project_file = project_file;
    for (std::size_t index = 2; index < arguments.size(); ++index) {
        const std::wstring& option = arguments[index];
        if ((option == L"--toolchain-config" || option == L"--toolchain"
             || option == L"--config" || option == L"--timeout")
            && index + 1 >= arguments.size()) {
            write_stderr("missing value for " + wide_to_utf8(option) + "\n");
            return 2;
        }
        if (option == L"--toolchain-config") {
            request.toolchain_registry = std::filesystem::path(arguments[++index]);
        } else if (option == L"--toolchain") {
            request.toolchain_id = wide_to_utf8(arguments[++index]);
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
        } else if (option == L"--timeout") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--timeout must be a non-negative integer\n");
                return 2;
            }
            request.timeout_milliseconds = *value;
        } else {
            write_stderr("unknown project build option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
    }
    if (request.toolchain_registry.empty()) {
        write_stderr("project build requires --toolchain-config FILE\n");
        return 2;
    }
    const auto built = ProjectBuildService::build(request);
    for (const auto& target : built.targets) {
        for (const auto& diagnostic : target.diagnostics) {
            write_stdout(crystal::ide::format_diagnostic(diagnostic) + "\n");
        }
        if (target.diagnostics.empty()) {
            if (!target.standard_output.empty()) {
                write_stdout(target.standard_output);
            }
            if (!target.standard_error.empty()) {
                write_stderr(target.standard_error);
            }
        }
        if (target.success) {
            write_stdout(
                target.target_name + " | rebuilt "
                + std::to_string(target.rebuilt_units.size()) + " | skipped "
                + std::to_string(target.skipped_units.size()) + " | "
                + target.output_file.generic_string() + "\n");
        } else {
            write_stderr(
                target.target_name + ": " + target.error_message + "\n");
        }
    }
    if (!built.success && !built.error_message.empty()) {
        write_stderr("project build: " + built.error_message + "\n");
    }
    return built.success ? 0 : 1;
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
        write_stdout("crystal-cpp-ide " CRYSTAL_VERSION "\n");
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
    if (command == L"compile-run") {
        return command_compile_run(arguments);
    }
    if (command == L"project") {
        return command_project(arguments);
    }
    write_stderr("unknown command: " + wide_to_utf8(command) + "\n");
    print_usage();
    return 2;
}
