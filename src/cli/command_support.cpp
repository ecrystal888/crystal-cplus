#include "commands_internal.hpp"

#include "../workbench/platform_adapter.hpp"

#include <cstdio>
#include <cstdlib>
#include <limits>

namespace crystal::cli {

std::string wide_to_utf8(const std::wstring& text) {
    return crystal::ide::platform::utf8_from_wide(text);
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
        "      [--source bundled|user|discovered] [--trusted-include DIR]... [--replace]\n"
        "  crystal-cpp-ide toolchain update --config FILE --id ID [--name NAME] [--root DIR]\n"
        "      [--trusted-include DIR]...\n"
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
        "      [--config debug|release] [--timeout MS] [--jobs N]\n"
        "  crystal-cpp-ide project clean FILE\n"
        "\n"
        "The environment variable CRYSTAL_CXX supplies the default C++ compiler.\n");
}

}  // namespace crystal::cli
