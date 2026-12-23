#include "commands_internal.hpp"

#include "crystal/ide/toolchain.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crystal::cli {

using crystal::ide::ToolchainRegistration;
using crystal::ide::ToolchainUpdate;
using crystal::ide::WorkbenchSession;

namespace {

int command_toolchain_registry(const std::vector<std::wstring>& arguments) {
    const std::wstring operation = arguments[0];
    std::filesystem::path config;
    std::string id;
    std::string name;
    std::filesystem::path root;
    std::string source_name = "user";
    std::vector<std::string> debug_arguments;
    std::vector<std::string> release_arguments;
    std::vector<std::filesystem::path> trusted_includes;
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
        } else if (option == L"--trusted-include") {
            trusted_includes.emplace_back(arguments[++index]);
        } else {
            write_stderr("unknown registry option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
    }
    if (config.empty()) {
        write_stderr("toolchain registry requires --config FILE\n");
        return 2;
    }

    WorkbenchSession session(config);
    if (operation == L"list") {
        const auto catalog = session.toolchain_catalog();
        if (!catalog) {
            write_stderr("toolchain registry: " + catalog.error().message + "\n");
            return 1;
        }
        for (const auto& definition : catalog->toolchains) {
            write_stdout(
                definition.id + " | " + definition.name + " | "
                + crystal::ide::toolchain_source_name(definition.source) + " | "
                + std::string(definition.enabled ? "enabled" : "disabled") + " | "
                + std::string(definition.probe.ready() ? "ready" : "not-ready") + " | "
                + (definition.probe.target.empty() ? "unknown-target" : definition.probe.target)
                + " | "
                + definition.root.generic_string()
                + (catalog->default_toolchain_id == definition.id ? " | default" : "")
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
            ToolchainRegistration registration;
            registration.id = std::move(id);
            registration.name = std::move(name);
            registration.root = std::move(root);
            registration.source = source;
            registration.replace_existing = replace;
            registration.debug_arguments = std::move(debug_arguments);
            registration.release_arguments = std::move(release_arguments);
            registration.trusted_include_directories = std::move(trusted_includes);
            const auto added = session.add_toolchain(std::move(registration));
            if (!added) {
                write_stderr("toolchain registry: " + added.error().message + "\n");
                return 1;
            }
        } else {
            ToolchainUpdate update;
            update.id = std::move(id);
            if (!name.empty()) {
                update.name = std::move(name);
            }
            if (!root.empty()) {
                update.root = std::move(root);
            }
            update.debug_arguments = std::move(debug_arguments);
            update.release_arguments = std::move(release_arguments);
            update.trusted_include_directories = std::move(trusted_includes);
            const auto updated = session.update_toolchain(std::move(update));
            if (!updated) {
                write_stderr("toolchain registry: " + updated.error().message + "\n");
                return 1;
            }
        }
    } else if (operation == L"discover") {
        const auto path_value = get_environment(L"PATH");
        if (!path_value) {
            write_stderr("PATH is not available for toolchain discovery\n");
            return 1;
        }
        std::vector<std::filesystem::path> search_paths;
        std::size_t position = 0;
        while (position <= path_value->size()) {
            const std::size_t separator = path_value->find(L';', position);
            const std::wstring entry = path_value->substr(
                position, separator == std::wstring::npos
                              ? std::wstring::npos
                              : separator - position);
            if (!entry.empty()) {
                search_paths.emplace_back(entry);
            }
            if (separator == std::wstring::npos) {
                break;
            }
            position = separator + 1;
        }
        const auto discovered = session.discover_toolchains(search_paths);
        if (!discovered) {
            const bool registry_failure =
                discovered.error().code == crystal::ide::ErrorCode::toolchain_unavailable
                || discovered.error().code == crystal::ide::ErrorCode::io_error;
            write_stderr(
                std::string(registry_failure ? "toolchain registry: "
                                             : "toolchain discovery: ")
                + discovered.error().message + "\n");
            return 1;
        }
    } else {
        if (id.empty()) {
            write_stderr("toolchain operation requires --id\n");
            return 2;
        }
        if (operation == L"remove") {
            const auto result = session.remove_toolchain(id);
            if (!result) {
                write_stderr("toolchain registry: " + result.error().message + "\n");
                return 1;
            }
        } else if (operation == L"enable") {
            const auto result = session.set_toolchain_enabled(id, true);
            if (!result) {
                write_stderr("toolchain registry: " + result.error().message + "\n");
                return 1;
            }
        } else if (operation == L"disable") {
            const auto result = session.set_toolchain_enabled(id, false);
            if (!result) {
                write_stderr("toolchain registry: " + result.error().message + "\n");
                return 1;
            }
        } else if (operation == L"reprobe") {
            const auto result = session.reprobe_toolchain(id);
            if (!result) {
                write_stderr("toolchain registry: " + result.error().message + "\n");
                return 1;
            }
        } else if (operation == L"select") {
            const auto result = session.select_default_toolchain(id);
            if (!result) {
                write_stderr("toolchain registry: " + result.error().message + "\n");
                return 1;
            }
        } else {
            write_stderr("unknown toolchain operation: " + wide_to_utf8(operation) + "\n");
            return 2;
        }
    }
    return 0;
}

}  // namespace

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
    WorkbenchSession session({});
    const auto inspected = session.inspect_toolchain(root);
    if (!inspected) {
        write_stderr("toolchain: " + inspected.error().message + "\n");
        return 1;
    }
    const auto& info = *inspected;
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


}  // namespace crystal::cli
