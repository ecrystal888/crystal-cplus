#include "commands_internal.hpp"

#include "crystal/ide/project.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crystal::cli {

using crystal::ide::BuildConfiguration;
using crystal::ide::ProjectBuildRequest;
using crystal::ide::WorkbenchSession;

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
        WorkbenchSession session({});
        const auto created = session.create_project(
            wide_to_utf8(template_name), wide_to_utf8(project_name), root);
        if (!created) {
            write_stderr("project new: " + created.error().message + "\n");
            return 1;
        }
        write_stdout(
            (created->root / "project.crystal.json").generic_string() + "\n");
        return 0;
    }
    if (arguments.size() < 2) {
        write_stderr("project operation requires PROJECT_FILE\n");
        return 2;
    }
    const std::filesystem::path project_file(arguments[1]);
    if (operation == L"list") {
        WorkbenchSession session({});
        const auto project = session.inspect_project(project_file);
        if (!project) {
            write_stderr("project list: " + project.error().message + "\n");
            return 1;
        }
        for (const auto& target : project->targets) {
            write_stdout(
                target.name + " | " + crystal::ide::project_target_type_name(target.type)
                + " | " + std::to_string(target.source_files.size()) + " units\n");
        }
        return 0;
    }
    if (operation == L"clean") {
        WorkbenchSession session({});
        const auto cleaned = session.clean_project(project_file);
        if (!cleaned) {
            write_stderr("project clean: " + cleaned.error().message + "\n");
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
             || option == L"--config" || option == L"--timeout" || option == L"--jobs")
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
        } else if (option == L"--jobs") {
            const auto value = parse_unsigned(arguments[++index]);
            if (!value) {
                write_stderr("--jobs must be a non-negative integer\n");
                return 2;
            }
            request.max_parallel_compiles = *value;
        } else {
            write_stderr("unknown project build option: " + wide_to_utf8(option) + "\n");
            return 2;
        }
    }
    if (request.toolchain_registry.empty()) {
        write_stderr("project build requires --toolchain-config FILE\n");
        return 2;
    }
    WorkbenchSession session(request.toolchain_registry);
    const auto opened_project = session.open_project(request.project_file);
    if (!opened_project) {
        write_stderr("project build: " + opened_project.error().message + "\n");
        return 1;
    }
    const auto scheduled = session.build_project(std::move(request), "project build");
    static_cast<void>(session.tasks().wait(scheduled.id));
    const auto built_value = scheduled.task->result();
    if (!built_value) {
        write_stderr("project build: task produced no result\n");
        return 1;
    }
    const auto& built = *built_value;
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


}  // namespace crystal::cli
