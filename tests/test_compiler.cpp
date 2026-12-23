#include "test.hpp"

#include "redpanda/workbench/compiler.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using redpanda::workbench::BuildConfiguration;
using redpanda::workbench::BuildRequest;
using redpanda::workbench::CompilerService;
using redpanda::workbench::ProgramRunner;
using redpanda::workbench::RunRequest;

namespace {

std::filesystem::path make_test_directory() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path()
        / (L"redpanda workbench 测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(directory);
    return directory;
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary);
    output << content;
    RP_REQUIRE(output.good());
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
    build_request.compiler = std::filesystem::path(REDPANDA_TEST_CXX_COMPILER);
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
    RP_REQUIRE(!broken.diagnostics.empty());
    RP_REQUIRE(broken.diagnostics.front().line.has_value());
    RP_REQUIRE_EQ(*broken.diagnostics.front().line, std::uint32_t{3});
    RP_REQUIRE(!std::filesystem::exists(broken_output));

    const std::filesystem::path c_source = directory / L"hello 测试.c";
    const std::filesystem::path c_output = directory / L"hello 测试 c.exe";
    write_file(
        c_source,
        "#include <stdio.h>\n"
        "int main(void) { puts(\"hello from C\"); return 0; }\n");
    build_request.source = c_source;
    build_request.output = c_output;
    build_request.compiler = std::filesystem::path(REDPANDA_TEST_C_COMPILER);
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

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
