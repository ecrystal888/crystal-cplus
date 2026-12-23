#include "commands.hpp"

#include <string>
#include <vector>

#ifdef _WIN32
int wmain(int argc, wchar_t* argv[]) {
    std::vector<std::wstring> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) arguments.emplace_back(argv[index]);
    return crystal_cli_run(std::move(arguments));
}
#else
int main(int argc, char* argv[]) {
    std::vector<std::wstring> arguments;
    arguments.reserve(static_cast<std::size_t>(argc > 0 ? argc - 1 : 0));
    for (int index = 1; index < argc; ++index) {
        const std::string value(argv[index]);
        arguments.emplace_back(value.begin(), value.end());
    }
    return crystal_cli_run(std::move(arguments));
}
#endif
