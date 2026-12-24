#include "test.hpp"

#include "crystal/ide/process.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using crystal::ide::ProcessRequest;
using crystal::ide::ProcessRunner;

namespace {

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string(value.begin(), value.end());
}

}  // namespace

RP_TEST("cli") {
    const std::filesystem::path cli(CRYSTAL_TEST_CLI);
    const auto version = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"--version"},
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(version.started);
    RP_REQUIRE_EQ(version.exit_code, 0);
    RP_REQUIRE(
        version.standard_output.find("crystal-cpp-ide " CRYSTAL_TEST_VERSION)
        != std::string::npos);

    const auto invalid_timeout = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"build", "unused.cpp", "--output", "unused.exe", "--timeout", "4294967296"},
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(invalid_timeout.started);
    RP_REQUIRE_EQ(invalid_timeout.exit_code, 2);
    RP_REQUIRE(
        invalid_timeout.standard_error.find("non-negative integer") != std::string::npos);

    const auto invalid_jobs = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "project",
            "build",
            "unused.json",
            "--toolchain-config",
            "unused.json",
            "--jobs",
            "4294967296",
        },
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(invalid_jobs.started);
    RP_REQUIRE_EQ(invalid_jobs.exit_code, 2);
    RP_REQUIRE(invalid_jobs.standard_error.find("non-negative integer") != std::string::npos);

    const auto toolchain = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"toolchain", "--root", CRYSTAL_TEST_MINGW_ROOT, "--json"},
        .timeout_milliseconds = 20U * 1000U,
    });
    RP_REQUIRE(toolchain.started);
    RP_REQUIRE_EQ(toolchain.exit_code, 0);
    RP_REQUIRE(toolchain.standard_output.find("\"ready\": true") != std::string::npos);
    RP_REQUIRE(toolchain.standard_output.find("16.2.0") != std::string::npos);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / (L"crystal-cli-测试-" + std::to_wstring(stamp));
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
            CRYSTAL_TEST_CXX_COMPILER,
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

    const std::filesystem::path atomic_executable = directory / L"atomic 测试.exe";
    const auto compile_run = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "compile-run",
            path_to_utf8(source),
            "--output",
            path_to_utf8(atomic_executable),
            "--compiler",
            CRYSTAL_TEST_CXX_COMPILER,
            "--config",
            "release",
        },
        .timeout_milliseconds = 120U * 1000U,
    });
    RP_REQUIRE(compile_run.started);
    RP_REQUIRE_EQ(compile_run.exit_code, 0);
    RP_REQUIRE_EQ(compile_run.standard_output, std::string("cli round trip"));

    const std::filesystem::path registry_path = directory / "工具链配置.json";
    const auto registry_add = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "toolchain", "add",
            "--config", path_to_utf8(registry_path),
            "--id", "cli-toolchain",
            "--name", "CLI Toolchain",
            "--root", CRYSTAL_TEST_MINGW_ROOT,
            "--source", "bundled",
            "--trusted-include", CRYSTAL_TEST_MINGW_ROOT,
        },
        .timeout_milliseconds = 30U * 1000U,
    });
    RP_REQUIRE(registry_add.started);
    RP_REQUIRE_EQ(registry_add.exit_code, 0);

    const std::filesystem::path registry_executable = directory / L"registry 测试.exe";
    const auto registry_build = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "build",
            path_to_utf8(source),
            "--output",
            path_to_utf8(registry_executable),
            "--toolchain-config",
            path_to_utf8(registry_path),
            "--toolchain",
            "cli-toolchain",
            "--config",
            "debug",
        },
        .timeout_milliseconds = 120U * 1000U,
    });
    RP_REQUIRE(registry_build.started);
    RP_REQUIRE_EQ(registry_build.exit_code, 0);
    RP_REQUIRE(std::filesystem::is_regular_file(registry_executable));

    const auto registry_list = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"toolchain", "list", "--config", path_to_utf8(registry_path)},
        .timeout_milliseconds = 30U * 1000U,
    });
    RP_REQUIRE(registry_list.started);
    RP_REQUIRE_EQ(registry_list.exit_code, 0);
    RP_REQUIRE(registry_list.standard_output.find("cli-toolchain") != std::string::npos);
    RP_REQUIRE(registry_list.standard_output.find("default") != std::string::npos);

    const std::filesystem::path project_root = directory / "cli-project";
    const auto project_new = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "project", "new",
            "--template", "console-cpp",
            "--name", "CliProject",
            "--root", path_to_utf8(project_root),
        },
        .timeout_milliseconds = 30U * 1000U,
    });
    RP_REQUIRE(project_new.started);
    RP_REQUIRE_EQ(project_new.exit_code, 0);
    const std::filesystem::path project_file = project_root / "project.crystal.json";
    RP_REQUIRE(std::filesystem::is_regular_file(project_file));

    const auto project_build = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "project", "build",
            path_to_utf8(project_file),
            "--toolchain-config", path_to_utf8(registry_path),
            "--toolchain", "cli-toolchain",
            "--config", "release",
            "--timeout", "120000",
            "--jobs", "2",
        },
        .timeout_milliseconds = 120U * 1000U,
    });
    RP_REQUIRE(project_build.started);
    RP_REQUIRE_EQ(project_build.exit_code, 0);
    RP_REQUIRE(project_build.standard_output.find("rebuilt 2") != std::string::npos);

    const auto project_incremental = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {
            "project", "build",
            path_to_utf8(project_file),
            "--toolchain-config", path_to_utf8(registry_path),
            "--toolchain", "cli-toolchain",
            "--config", "release",
        },
        .timeout_milliseconds = 120U * 1000U,
    });
    RP_REQUIRE(project_incremental.started);
    RP_REQUIRE_EQ(project_incremental.exit_code, 0);
    RP_REQUIRE(project_incremental.standard_output.find("rebuilt 0") != std::string::npos);
    RP_REQUIRE(project_incremental.standard_output.find("skipped 2") != std::string::npos);

    const auto project_clean = ProcessRunner::run(ProcessRequest{
        .executable = cli,
        .arguments = {"project", "clean", path_to_utf8(project_file)},
        .timeout_milliseconds = 30U * 1000U,
    });
    RP_REQUIRE(project_clean.started);
    RP_REQUIRE_EQ(project_clean.exit_code, 0);
    RP_REQUIRE(!std::filesystem::exists(project_root / ".crystal-build"));

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
