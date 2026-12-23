#include "commands.hpp"

#include "commands_internal.hpp"

#include <string>
#include <vector>

int crystal_cli_run(std::vector<std::wstring> arguments) {
    if (arguments.empty() || arguments[0] == L"--help" || arguments[0] == L"-h") {
        crystal::cli::print_usage();
        return arguments.empty() ? 2 : 0;
    }
    if (arguments[0] == L"--version") {
        crystal::cli::write_stdout("crystal-cpp-ide " CRYSTAL_VERSION "\n");
        return 0;
    }
    const std::wstring command = arguments[0];
    arguments.erase(arguments.begin());
    if (command == L"toolchain") return crystal::cli::command_toolchain(arguments);
    if (command == L"build") return crystal::cli::command_build(arguments);
    if (command == L"run") return crystal::cli::command_run(arguments);
    if (command == L"compile-run") return crystal::cli::command_compile_run(arguments);
    if (command == L"project") return crystal::cli::command_project(arguments);
    crystal::cli::write_stderr(
        "unknown command: " + crystal::cli::wide_to_utf8(command) + "\n");
    crystal::cli::print_usage();
    return 2;
}
