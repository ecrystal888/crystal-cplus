#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "../src/workbench/compiler_dependencies.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using crystal::ide::BuildConfiguration;
using crystal::ide::BuildRequest;
using crystal::ide::CompilerService;
using crystal::ide::ErrorCode;
using crystal::ide::LinkOutputKind;
using crystal::ide::LinkRequest;
using crystal::ide::ProgramRunner;
using crystal::ide::RunRequest;

namespace {

#ifdef _WIN32
class ScopedEnvironmentVariable final {
public:
    explicit ScopedEnvironmentVariable(const wchar_t* name) : name_(name) {
        const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
        if (required == 0 && GetLastError() == ERROR_ENVVAR_NOT_FOUND) {
            return;
        }
        existed_ = true;
        value_.resize(required);
        const DWORD length = GetEnvironmentVariableW(
            name, value_.data(), static_cast<DWORD>(value_.size()));
        if (length == 0) {
            existed_ = false;
            value_.clear();
        } else {
            value_.resize(length);
        }
    }

    ScopedEnvironmentVariable(const ScopedEnvironmentVariable&) = delete;
    ScopedEnvironmentVariable& operator=(const ScopedEnvironmentVariable&) = delete;

    ~ScopedEnvironmentVariable() {
        static_cast<void>(SetEnvironmentVariableW(
            name_.c_str(), existed_ ? value_.c_str() : nullptr));
    }

private:
    std::wstring name_;
    std::wstring value_;
    bool existed_{false};
};
#endif

std::filesystem::path make_test_directory() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path()
        / (L"crystal cpp ide 测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(directory);
    return directory;
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary);
    output << content;
    RP_REQUIRE(output.good());
}

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    RP_REQUIRE(input.is_open());
    std::string content(std::istreambuf_iterator<char>(input), {});
    RP_REQUIRE(!content.empty());
    return content;
}

}  // namespace

RP_TEST("compiler") {
    const std::filesystem::path directory = make_test_directory();
    const std::filesystem::path source = directory / L"main 测试.cpp";
    const std::filesystem::path executable = directory / L"程序 output.exe";
    write_file(
        source,
        "#include <iostream>\n"
        "int main(int argc, char** argv) {\n"
        "    std::cout << \"hello from compiled program\" << std::endl;\n"
        "    return argc > 100 ? 1 : 0;\n"
        "}\n");

    BuildRequest build_request;
    build_request.source = source;
    build_request.output = executable;
    build_request.compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);
    build_request.configuration = BuildConfiguration::release;
    const auto build = CompilerService::build(build_request);
    RP_REQUIRE(build.error_message.find("error") == std::string::npos);
    RP_REQUIRE(build.success);
    RP_REQUIRE(std::filesystem::is_regular_file(executable));

    const auto run = ProgramRunner::run(RunRequest{
        .executable = executable,
        .working_directory = directory,
    });
    RP_REQUIRE(run.started);
    RP_REQUIRE_EQ(run.exit_code, 0);
    RP_REQUIRE(
        run.standard_output.find("hello from compiled program") != std::string::npos);

    const auto planned_arguments = CompilerService::target_compile_arguments(
        {"-g0"}, {"include", "generated/include"}, {"FEATURE=1", "MODE=test"});
    const std::vector<std::string> expected_arguments{
        "-g0",
        "-I",
        "include",
        "-I",
        "generated/include",
        "-DFEATURE=1",
        "-DMODE=test",
    };
    RP_REQUIRE(planned_arguments == expected_arguments);

    const std::filesystem::path adapter_directory = directory / "adapter";
    std::filesystem::create_directories(adapter_directory);
    write_file(
        adapter_directory / L"适配器 值.hpp",
        "#pragma once\ninline int adapter_value() { return 7; }\n");
    const std::filesystem::path adapter_source = adapter_directory / "adapter-main.cpp";
    write_file(
        adapter_source,
        "#include \"适配器 值.hpp\"\n"
        "int main() { return adapter_value() == 7 ? ADAPTER_EXIT : 1; }\n");
    const std::filesystem::path adapter_object = adapter_directory / "adapter-main.o";
    BuildRequest adapter_compile;
    adapter_compile.source = adapter_source;
    adapter_compile.output = adapter_object;
    adapter_compile.compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);
    adapter_compile.compiler_arguments = CompilerService::target_compile_arguments(
        {"-g0", "-MF", "ignored.d", "-MD"}, {"."}, {"ADAPTER_EXIT=0"});
    adapter_compile.use_profile_arguments = true;
    adapter_compile.compile_only = true;
    adapter_compile.capture_dependencies = true;
    const auto compiled_object = CompilerService::build(adapter_compile);
    RP_REQUIRE(compiled_object.success);
    RP_REQUIRE_EQ(compiled_object.dependencies.size(), std::size_t{1});
    RP_REQUIRE_EQ(
        compiled_object.dependencies[0].filename(),
        std::filesystem::path(L"适配器 值.hpp"));
    RP_REQUIRE(!std::filesystem::exists(adapter_directory / "ignored.d"));

    const std::filesystem::path dependency_directory = directory / "dependencies";
    std::filesystem::create_directories(dependency_directory);
    const std::filesystem::path valid_dependency_file =
        dependency_directory / "valid.d";
    write_file(
        valid_dependency_file,
        "out.o: source.cpp header\\ file.hpp hash\\#name.hpp dollar$$name.hpp \\\r\n"
        " ../nested/last.hpp\n");
    std::vector<std::filesystem::path> parsed_dependencies;
    std::string dependency_error;
    RP_REQUIRE(crystal::ide::detail::parse_gcc_dependency_file(
        valid_dependency_file,
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    RP_REQUIRE_EQ(parsed_dependencies.size(), std::size_t{4});
    RP_REQUIRE_EQ(
        parsed_dependencies[0].filename(),
        std::filesystem::path("header file.hpp"));
    RP_REQUIRE_EQ(
        parsed_dependencies[1].filename(),
        std::filesystem::path("hash#name.hpp"));
    RP_REQUIRE_EQ(
        parsed_dependencies[2].filename(),
        std::filesystem::path("dollar$name.hpp"));
    RP_REQUIRE_EQ(
        parsed_dependencies[3].filename(),
        std::filesystem::path("last.hpp"));

    const std::filesystem::path malformed_dependency = dependency_directory / "malformed.d";
    write_file(malformed_dependency, "invalid\n");
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        malformed_dependency,
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    write_file(
        dependency_directory / "no-source.d",
        "out.o:   \n");
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        dependency_directory / "no-source.d",
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    {
        std::ofstream output(
            dependency_directory / "nul.d",
            std::ios::binary | std::ios::trunc);
        const std::string content("out.o: source.cpp bad\0name.hpp\n", 30);
        output.write(content.data(), static_cast<std::streamsize>(content.size()));
    }
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        dependency_directory / "nul.d",
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    {
        std::ofstream output(
            dependency_directory / "invalid-utf8.d",
            std::ios::binary | std::ios::trunc);
        output << "out.o: source.cpp bad";
        output.put(static_cast<char>(0xFF));
        output << ".hpp\n";
    }
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        dependency_directory / "invalid-utf8.d",
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    {
        std::ofstream output(
            dependency_directory / "oversized.d",
            std::ios::binary | std::ios::trunc);
        output << "out.o: source.cpp ";
        output << std::string(
            static_cast<std::size_t>(
                crystal::ide::detail::compiler_dependency_file_limit),
            'a');
    }
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        dependency_directory / "oversized.d",
        dependency_directory,
        parsed_dependencies,
        dependency_error));
    {
        std::ofstream output(
            dependency_directory / "too-many-tokens.d",
            std::ios::binary | std::ios::trunc);
        output << "out.o: source.cpp";
        for (std::size_t index = 0; index < 131072U; ++index) {
            output << " a";
        }
    }
    RP_REQUIRE(!crystal::ide::detail::parse_gcc_dependency_file(
        dependency_directory / "too-many-tokens.d",
        dependency_directory,
        parsed_dependencies,
        dependency_error));

    LinkRequest executable_link;
    executable_link.toolchain_root = std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT);
    executable_link.compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);
    executable_link.output_kind = LinkOutputKind::executable;
    executable_link.working_directory = adapter_directory;
    executable_link.object_files = {"adapter-main.o"};
    executable_link.output_name = "adapter-linked.exe";
    const auto executable_result = CompilerService::link(executable_link);
    RP_REQUIRE(executable_result.success);
    const auto adapter_run = ProgramRunner::run(RunRequest{
        .executable = adapter_directory / "adapter-linked.exe",
        .working_directory = adapter_directory,
    });
    RP_REQUIRE(adapter_run.started);
    RP_REQUIRE_EQ(adapter_run.exit_code, 0);

    LinkRequest archive_link = executable_link;
    archive_link.output_kind = LinkOutputKind::static_library;
    archive_link.output_name = "libadapter.a";
    const auto archive_result = CompilerService::link(archive_link);
    RP_REQUIRE(archive_result.success);
    RP_REQUIRE(std::filesystem::is_regular_file(adapter_directory / "libadapter.a"));

    const std::filesystem::path gui_source = adapter_directory / "gui.cpp";
    write_file(
        gui_source,
        "#include <windows.h>\n"
        "int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) { return 0; }\n");
    adapter_compile.source = gui_source;
    adapter_compile.output = adapter_directory / "gui.o";
    adapter_compile.compiler_arguments = CompilerService::target_compile_arguments(
        {"-g0"}, {}, {});
    const auto gui_compiled = CompilerService::build(adapter_compile);
    RP_REQUIRE(gui_compiled.success);
    LinkRequest gui_link = executable_link;
    gui_link.output_kind = LinkOutputKind::gui_executable;
    gui_link.object_files = {"gui.o"};
    gui_link.output_name = "adapter-gui.exe";
    const auto gui_result = CompilerService::link(gui_link);
    RP_REQUIRE(gui_result.success);
    RP_REQUIRE(std::filesystem::is_regular_file(adapter_directory / "adapter-gui.exe"));

    const std::filesystem::path shared_source = adapter_directory / "shared.cpp";
    write_file(
        shared_source,
        "extern \"C\" int crystal_shared_value() { return 42; }\n");
    const std::filesystem::path shared_object = adapter_directory / "shared.o";
    adapter_compile.source = shared_source;
    adapter_compile.output = shared_object;
    adapter_compile.compiler_arguments = CompilerService::target_compile_arguments(
        {"-g0"}, {}, {});
    const auto shared_compiled = CompilerService::build(adapter_compile);
    RP_REQUIRE(shared_compiled.success);
    LinkRequest shared_link = executable_link;
    shared_link.output_kind = LinkOutputKind::shared_library;
    shared_link.object_files = {"shared.o"};
    shared_link.output_name = "crystal-adapter.dll";
    const auto shared_result = CompilerService::link(shared_link);
    RP_REQUIRE(shared_result.success);
    RP_REQUIRE(std::filesystem::is_regular_file(adapter_directory / "crystal-adapter.dll"));
    LinkRequest failing_link = executable_link;
    failing_link.object_files = {"missing.o"};
    failing_link.output_name = "missing.exe";
    const auto failing_link_result = CompilerService::link(failing_link);
    RP_REQUIRE(!failing_link_result.success);
    RP_REQUIRE(failing_link_result.error_code == ErrorCode::build_failed);
    LinkRequest missing_archiver = archive_link;
    missing_archiver.toolchain_root = adapter_directory;
    const auto missing_archiver_result = CompilerService::link(missing_archiver);
    RP_REQUIRE(!missing_archiver_result.success);
    RP_REQUIRE(missing_archiver_result.error_code == ErrorCode::toolchain_unavailable);

    const std::filesystem::path broken_source = directory / "broken.cpp";
    const std::filesystem::path broken_output = directory / "broken.exe";
    write_file(
        broken_source,
        "int main() {\n"
        "    int value = 1\n"
        "    return value;\n"
        "}\n");
    build_request.source = broken_source;
    build_request.output = broken_output;
    const auto broken = CompilerService::build(build_request);
    RP_REQUIRE(!broken.success);
    RP_REQUIRE(broken.error_code == ErrorCode::build_failed);
    RP_REQUIRE(!broken.diagnostics.empty());
    RP_REQUIRE(broken.diagnostics.front().line.has_value());
    RP_REQUIRE_EQ(*broken.diagnostics.front().line, std::uint32_t{3});
    RP_REQUIRE(!std::filesystem::exists(broken_output));

    BuildRequest launch_request = build_request;
    launch_request.output = directory / "missing-compiler.exe";
    launch_request.compiler = directory / "missing-compiler.exe";
    const auto launch_failure = CompilerService::build(launch_request);
    RP_REQUIRE(!launch_failure.success);
    RP_REQUIRE(launch_failure.error_code == ErrorCode::process_launch_failed);

    BuildRequest timeout_request = build_request;
    timeout_request.output = directory / "compiler-timeout.exe";
    timeout_request.compiler = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE);
    timeout_request.timeout_milliseconds = 150U;
    const auto timeout_failure = CompilerService::build(timeout_request);
    RP_REQUIRE(!timeout_failure.success);
    RP_REQUIRE(timeout_failure.error_code == ErrorCode::process_timeout);

    const std::filesystem::path c_source = directory / L"hello 测试.c";
    const std::filesystem::path c_output = directory / L"hello 测试 c.exe";
    write_file(
        c_source,
        "#include <stdio.h>\n"
        "int main(void) { puts(\"hello from C\"); return 0; }\n");
    build_request.source = c_source;
    build_request.output = c_output;
    build_request.compiler = std::filesystem::path(CRYSTAL_TEST_C_COMPILER);
    const auto c_build = CompilerService::build(build_request);
    RP_REQUIRE(c_build.success);
    RP_REQUIRE(std::filesystem::is_regular_file(c_output));
    const auto c_run = ProgramRunner::run(RunRequest{
        .executable = c_output,
        .working_directory = directory,
    });
    RP_REQUIRE(c_run.started);
    RP_REQUIRE_EQ(c_run.exit_code, 0);
    RP_REQUIRE(c_run.standard_output.find("hello from C") != std::string::npos);

    const std::filesystem::path protected_source = directory / "protected.cpp";
    write_file(protected_source, "int main() { return 0; }\n");
    const std::string protected_contents = read_file(protected_source);
    build_request.source = protected_source;
    build_request.output = protected_source;
    build_request.compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);
    const auto same_file = CompilerService::build(build_request);
    RP_REQUIRE(!same_file.success);
    RP_REQUIRE(same_file.error_code == ErrorCode::invalid_argument);
    RP_REQUIRE(same_file.error_message.find("must not refer") != std::string::npos);
    RP_REQUIRE_EQ(read_file(protected_source), protected_contents);

    const std::filesystem::path hard_link = directory / "protected-alias.exe";
    std::error_code hard_link_error;
    std::filesystem::create_hard_link(protected_source, hard_link, hard_link_error);
    RP_REQUIRE(!hard_link_error);
    build_request.output = hard_link;
    const auto hard_link_result = CompilerService::build(build_request);
    RP_REQUIRE(!hard_link_result.success);
    RP_REQUIRE(hard_link_result.error_code == ErrorCode::invalid_argument);
    RP_REQUIRE_EQ(read_file(protected_source), protected_contents);

    const std::filesystem::path header_directory = directory / "项目 src";
    std::filesystem::create_directories(header_directory);
    write_file(header_directory / "local.h", "#define LOCAL_ANSWER 42\n");
    const std::filesystem::path header_source = header_directory / "header-main.cpp";
    write_file(
        header_source,
        "#include \"local.h\"\n"
        "int main() { return LOCAL_ANSWER == 42 ? 0 : 1; }\n");
    const std::filesystem::path header_output = directory / "header-with-workdir.exe";
    build_request.source = header_source;
    build_request.output = header_output;
    build_request.working_directory = directory;
    const auto header_build = CompilerService::build(build_request);
    RP_REQUIRE(header_build.success);
    const auto header_run = ProgramRunner::run(RunRequest{
        .executable = header_output,
        .working_directory = directory,
    });
    RP_REQUIRE(header_run.started);
    RP_REQUIRE_EQ(header_run.exit_code, 0);

    const std::filesystem::path debug_path_source = header_directory / "debug-path.cpp";
    const std::filesystem::path debug_path_output = directory / "debug-path.exe";
    write_file(
        debug_path_source,
        "#include <iostream>\n"
        "int main() { std::cout << __FILE__; return 0; }\n");
    build_request.source = debug_path_source;
    build_request.output = debug_path_output;
    build_request.configuration = BuildConfiguration::debug;
    const auto debug_path_build = CompilerService::build(build_request);
    RP_REQUIRE(debug_path_build.success);
    const auto debug_path_run = ProgramRunner::run(RunRequest{
        .executable = debug_path_output,
        .working_directory = directory,
    });
    RP_REQUIRE(debug_path_run.started);
    RP_REQUIRE_EQ(debug_path_run.exit_code, 0);
    RP_REQUIRE(
        debug_path_run.standard_output.find("crystal-cpp-ide-")
        == std::string::npos);
    RP_REQUIRE(
        debug_path_run.standard_output.find("debug-path.cpp") != std::string::npos);

    const std::filesystem::path unicode_debug_source =
        header_directory / L"中文 调试.cpp";
    const std::filesystem::path unicode_debug_output = directory / "unicode-debug.exe";
    write_file(
        unicode_debug_source,
        "#include <iostream>\n"
        "int main() { std::cout << __FILE__; return 0; }\n");
    build_request.source = unicode_debug_source;
    build_request.output = unicode_debug_output;
    const auto unicode_debug_build = CompilerService::build(build_request);
    RP_REQUIRE(unicode_debug_build.success);
    const auto unicode_debug_run = ProgramRunner::run(RunRequest{
        .executable = unicode_debug_output,
        .working_directory = directory,
    });
    RP_REQUIRE(unicode_debug_run.started);
    RP_REQUIRE_EQ(unicode_debug_run.exit_code, 0);
    RP_REQUIRE(
        unicode_debug_run.standard_output.find("中文 调试.cpp") != std::string::npos);
    RP_REQUIRE(
        unicode_debug_run.standard_output.find("crystal-cpp-ide-")
        == std::string::npos);
    const std::string unicode_debug_bytes = read_file(unicode_debug_output);
    RP_REQUIRE(unicode_debug_bytes.find("crystal-cpp-ide-") == std::string::npos);

#ifdef _WIN32
    {
        const std::filesystem::path unicode_temporary_root =
            directory / L"用户 临时目录";
        std::filesystem::create_directories(unicode_temporary_root);
        const ScopedEnvironmentVariable original_temp(L"TEMP");
        const ScopedEnvironmentVariable original_tmp(L"TMP");
        RP_REQUIRE(
            SetEnvironmentVariableW(L"TEMP", unicode_temporary_root.c_str()) != 0);
        RP_REQUIRE(
            SetEnvironmentVariableW(L"TMP", unicode_temporary_root.c_str()) != 0);
        const std::filesystem::path fallback_source =
            directory / "unicode-temp.cpp";
        const std::filesystem::path fallback_output =
            directory / "unicode-temp.exe";
        write_file(
            fallback_source,
            "int main() { return 0; }\n");
        build_request.source = fallback_source;
        build_request.output = fallback_output;
        build_request.configuration = BuildConfiguration::release;
        build_request.working_directory.clear();
        const auto fallback_build = CompilerService::build(build_request);
        if (!fallback_build.success) {
            throw std::runtime_error(
                "compiler failed with a non-ASCII temporary root: "
                + fallback_build.error_message + ": "
                + fallback_build.process.standard_error);
        }
        RP_REQUIRE(std::filesystem::is_regular_file(fallback_output));
        LinkRequest fallback_link = executable_link;
        fallback_link.working_directory = adapter_directory;
        fallback_link.output_name = "unicode-temp-link.exe";
        const auto fallback_link_result = CompilerService::link(fallback_link);
        RP_REQUIRE(fallback_link_result.success);
        RP_REQUIRE(std::filesystem::is_regular_file(
            adapter_directory / "unicode-temp-link.exe"));
    }
#endif

    write_file(
        header_directory / "bad_header.h",
        "inline int broken_header() {\n"
        "    int value = 1\n"
        "    return value;\n"
        "}\n");
    const std::filesystem::path bad_header_source = header_directory / "bad-main.cpp";
    write_file(
        bad_header_source,
        "#include \"bad_header.h\"\n"
        "int main() { return broken_header(); }\n");
    build_request.source = bad_header_source;
    build_request.output = directory / "bad-header.exe";
    const auto bad_header = CompilerService::build(build_request);
    RP_REQUIRE(!bad_header.success);
    RP_REQUIRE(bad_header.error_code == ErrorCode::build_failed);
    bool header_diagnostic_found = false;
    for (const auto& diagnostic : bad_header.diagnostics) {
        if (diagnostic.file.ends_with("bad_header.h") && diagnostic.line == 3U) {
            header_diagnostic_found = true;
        }
    }
    RP_REQUIRE(header_diagnostic_found);

    const std::filesystem::path huge_source = directory / "huge.cpp";
    write_file(huge_source, "int main() { return 0; }\n");
    std::error_code resize_error;
    std::filesystem::resize_file(huge_source, 64U * 1024U * 1024U + 1U, resize_error);
    RP_REQUIRE(!resize_error);
    build_request.source = huge_source;
    build_request.output = directory / "huge.exe";
    build_request.working_directory.clear();
    const auto huge = CompilerService::build(build_request);
    RP_REQUIRE(!huge.success);
    RP_REQUIRE(huge.error_code == ErrorCode::invalid_argument);
    RP_REQUIRE(huge.error_message.find("64 MiB") != std::string::npos);

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
