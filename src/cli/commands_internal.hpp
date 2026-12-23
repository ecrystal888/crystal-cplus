#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace crystal::cli {

[[nodiscard]] std::string wide_to_utf8(const std::wstring& text);
[[nodiscard]] std::optional<std::uint32_t> parse_unsigned(const std::wstring& text);
[[nodiscard]] std::optional<std::wstring> get_environment(const wchar_t* name);
void write_stdout(std::string_view text);
void write_stderr(std::string_view text);
void print_usage();

int command_toolchain(const std::vector<std::wstring>& arguments);
int command_build(const std::vector<std::wstring>& arguments);
int command_run(const std::vector<std::wstring>& arguments);
int command_compile_run(const std::vector<std::wstring>& arguments);
int command_project(const std::vector<std::wstring>& arguments);

}  // namespace crystal::cli
