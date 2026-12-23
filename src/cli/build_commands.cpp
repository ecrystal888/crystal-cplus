#include "commands_internal.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crystal::cli {

using crystal::ide::BuildConfiguration;
using crystal::ide::BuildRequest;
using crystal::ide::CompileAndRunRequest;
using crystal::ide::RunRequest;
using crystal::ide::WorkbenchSession;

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
    WorkbenchSession session(registry_config);
    if (!registry_config.empty()) {
        auto configured = session.configure_file_build(std::move(request), toolchain_id);
        if (!configured) {
            write_stderr("build: " + configured.error().message + "\n");
            return 1;
        }
        request = std::move(*configured);
    }
    if (request.compiler.empty()) {
        write_stderr("build requires --compiler or CRYSTAL_CXX with an absolute path\n");
        return 2;
    }

    const auto scheduled = session.build_file(std::move(request));
    static_cast<void>(session.tasks().wait(scheduled.id));
    const auto result_value = scheduled.task->result();
    if (!result_value) {
        write_stderr("build: task produced no result\n");
        return 1;
    }
    const auto& result = *result_value;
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

    WorkbenchSession session({});
    const auto scheduled = session.run_program(std::move(request));
    static_cast<void>(session.tasks().wait(scheduled.id));
    const auto result_value = scheduled.task->result();
    if (!result_value) {
        write_stderr("run: task produced no result\n");
        return 1;
    }
    const auto& result = *result_value;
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
    WorkbenchSession session(registry_config);
    if (!registry_config.empty()) {
        auto configured = session.configure_file_build(
            std::move(request.build), toolchain_id);
        if (!configured) {
            write_stderr("compile-run: " + configured.error().message + "\n");
            return 1;
        }
        request.build = std::move(*configured);
    }
    if (request.build.compiler.empty()) {
        write_stderr(
            "compile-run requires --compiler or CRYSTAL_CXX with an absolute path\n");
        return 2;
    }

    const auto scheduled = session.compile_and_run(std::move(request));
    static_cast<void>(session.tasks().wait(scheduled.id));
    const auto result_value = scheduled.task->result();
    if (!result_value) {
        write_stderr("compile-run: task produced no result\n");
        return 1;
    }
    const auto& result = *result_value;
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


}  // namespace crystal::cli
