#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

using crystal::ide::BuildConfiguration;
using crystal::ide::ProgramRunner;
using crystal::ide::ProjectBuildRequest;
using crystal::ide::ProjectBuildService;
using crystal::ide::ProjectFile;
using crystal::ide::RunRequest;
using crystal::ide::ToolchainRegistry;
using crystal::ide::ToolchainSource;

namespace {

std::filesystem::path project_test_root() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / (L"crystal-project-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(root);
    return root;
}

void append_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary | std::ios::app);
    output << content;
    RP_REQUIRE(output.good());
}

}  // namespace

RP_TEST("project") {
    const std::filesystem::path root = project_test_root();
    const std::filesystem::path projects = root / "projects";
    const std::filesystem::path registry_path = root / "工具链.json";
    ToolchainRegistry registry;
    std::string error;
    auto definition = crystal::ide::create_toolchain_definition(
        "mingw",
        "MinGW",
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT),
        ToolchainSource::bundled);
    RP_REQUIRE(registry.add_or_update(std::move(definition), false, error));
    RP_REQUIRE(registry.save_to_file(registry_path, error));

    const auto console = crystal::ide::create_project_from_template(
        "console-cpp", "ConsoleApp", projects / "console");
    RP_REQUIRE(console.success);
    ProjectFile console_project;
    RP_REQUIRE(console_project.load_from_file(console.project_file, error));
    RP_REQUIRE_EQ(console_project.targets.size(), std::size_t{1});
    RP_REQUIRE_EQ(console_project.targets[0].source_files.size(), std::size_t{2});

    ProjectBuildRequest request;
    request.project_file = console.project_file;
    request.toolchain_registry = registry_path;
    request.toolchain_id = "mingw";
    request.configuration = BuildConfiguration::release;
    const auto first = ProjectBuildService::build(request);
    RP_REQUIRE(first.success);
    RP_REQUIRE_EQ(first.targets.size(), std::size_t{1});
    RP_REQUIRE_EQ(first.targets[0].rebuilt_units.size(), std::size_t{2});
    RP_REQUIRE(std::filesystem::is_regular_file(first.targets[0].output_file));
    const auto run = ProgramRunner::run(RunRequest{
        .executable = first.targets[0].output_file,
        .working_directory = projects / "console",
    });
    RP_REQUIRE(run.started);
    RP_REQUIRE_EQ(run.exit_code, 0);
    RP_REQUIRE(run.standard_output.find("Hello, Crystal!") != std::string::npos);

    const auto second = ProjectBuildService::build(request);
    RP_REQUIRE(second.success);
    RP_REQUIRE_EQ(second.targets[0].rebuilt_units.size(), std::size_t{0});
    RP_REQUIRE_EQ(second.targets[0].skipped_units.size(), std::size_t{2});

    append_file(projects / "console/include/greeting.hpp", "// header change\n");
    const auto after_header = ProjectBuildService::build(request);
    RP_REQUIRE(after_header.success);
    RP_REQUIRE_EQ(after_header.targets[0].rebuilt_units.size(), std::size_t{2});

    RP_REQUIRE(ProjectBuildService::clean(console.project_file, error));
    RP_REQUIRE(!std::filesystem::exists(projects / "console/.crystal-build"));

    const std::pair<std::string, std::string> templates[] = {
        {"console-c", "ConsoleC"},
        {"gui-cpp", "GuiApp"},
        {"static-library", "StaticLib"},
        {"shared-library", "SharedLib"},
    };
    for (const auto& [template_name, project_name] : templates) {
        const auto created = crystal::ide::create_project_from_template(
            template_name, project_name, projects / project_name);
        RP_REQUIRE(created.success);
        request.project_file = created.project_file;
        const auto built = ProjectBuildService::build(request);
        RP_REQUIRE(built.success);
        RP_REQUIRE_EQ(built.targets.size(), std::size_t{1});
        RP_REQUIRE(std::filesystem::is_regular_file(built.targets[0].output_file));
    }

    const std::filesystem::path invalid_directory = projects / "invalid";
    std::filesystem::create_directories(invalid_directory);
    const std::filesystem::path invalid_project = invalid_directory / "project.crystal.json";
    {
        std::ofstream output(invalid_project, std::ios::binary | std::ios::trunc);
        output << R"({"schemaVersion":1,"name":"Invalid","targets":[{"name":"bad","type":"executable","sourceFiles":["../escape.cpp"]}]})";
    }
    ProjectFile invalid;
    RP_REQUIRE(!invalid.load_from_file(invalid_project, error));
    RP_REQUIRE(error.find("escape") != std::string::npos);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
