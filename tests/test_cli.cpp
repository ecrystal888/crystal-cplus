#include "test.hpp"

#include "redpanda/workbench/process.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using redpanda::workbench::ProcessRequest;
using redpanda::workbench::ProcessRunner;

namespace {

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string(value.begin(), value.end());
}

}  // namespace

RP_TEST("cli") {
    const std::filesystem::path cli(REDPANDA_TEST_CLI);
    const auto version = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"--version"},
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(version.started);
    RP_REQUIRE_EQ(version.exit_code, 0);
    RP_REQUIRE(version.standard_output.find("redpanda-workbench 0.1.0") != std::string::npos);

    const auto toolchain = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"toolchain", "--root", REDPANDA_TEST_MINGW_ROOT, "--json"},
        .timeout_milliseconds = 20U * 1000U,
    });
    RP_REQUIRE(toolchain.started);
    RP_REQUIRE_EQ(toolchain.exit_code, 0);
    RP_REQUIRE(toolchain.standard_output.find("\"ready\": true") != std::string::npos);
    RP_REQUIRE(toolchain.standard_output.find("16.2.0") != std::string::npos);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / (L"redpanda-cli-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(directory);
    const std::filesystem::path source = directory / L"hello 测试.cpp";
    const std::filesystem::path executable = directory / L"hello 测试.exe";
    {
        std::ofstream output(source, std::ios::binary);
        output << "#include <iostream>\n"
                  "int main() { std::cout << \"cli round trip\"; return 0; }\n";
    }

    const auto build = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "build",
            path_to_utf8(source),
            "--output",
            path_to_utf8(executable),
            "--compiler",
            REDPANDA_TEST_CXX_COMPILER,
            "--config",
            "release",
        },
        .timeout_milliseconds = 120U * 1000U,
    });
    RP_REQUIRE(build.started);
    RP_REQUIRE_EQ(build.exit_code, 0);
    RP_REQUIRE(std::filesystem::is_regular_file(executable));

    const auto run = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"run", path_to_utf8(executable)},
        .timeout_milliseconds = 20U * 1000U,
    });
    RP_REQUIRE(run.started);
    RP_REQUIRE_EQ(run.exit_code, 0);
    RP_REQUIRE_EQ(run.standard_output, std::string("cli round trip"));

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
