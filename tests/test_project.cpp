#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

using crystal::ide::BuildConfiguration;
using crystal::ide::ErrorCode;
using crystal::ide::ProgramRunner;
using crystal::ide::ProjectBuildRequest;
using crystal::ide::ProjectBuildService;
using crystal::ide::ProjectBuildTask;
using crystal::ide::ProjectFile;
using crystal::ide::RunRequest;
using crystal::ide::ToolchainRegistry;
using crystal::ide::ToolchainSource;
using crystal::ide::TaskStatus;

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

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string(value.begin(), value.end());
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

    ProjectBuildTask background_task(request);
    RP_REQUIRE(background_task.status() == TaskStatus::pending);
    RP_REQUIRE(background_task.start());
    const auto background_result = background_task.wait();
    RP_REQUIRE(background_task.status() == TaskStatus::succeeded);
    RP_REQUIRE(background_result.success);
    ProjectBuildTask cancelled_task(request);
    cancelled_task.cancel();
    RP_REQUIRE(cancelled_task.status() == TaskStatus::cancelled);
    RP_REQUIRE(!cancelled_task.wait().success);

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

    const auto same_time_created = crystal::ide::create_project_from_template(
        "console-c", "SameTime", projects / "same-time");
    RP_REQUIRE(same_time_created.success);
    request.project_file = same_time_created.project_file;
    RP_REQUIRE(ProjectBuildService::build(request).success);
    const std::filesystem::path same_time_source = projects / "same-time/src/main.c";
    const auto original_time = std::filesystem::last_write_time(same_time_source);
    {
        std::ofstream output(same_time_source, std::ios::binary | std::ios::trunc);
        output << "#include <stdio.h>\n"
                  "int main(void) { puts(\"fresh source content\"); return 0; }\n";
    }
    std::error_code timestamp_error;
    std::filesystem::last_write_time(same_time_source, original_time, timestamp_error);
    RP_REQUIRE(!timestamp_error);
    const auto same_time_build = ProjectBuildService::build(request);
    RP_REQUIRE(same_time_build.success);
    RP_REQUIRE_EQ(same_time_build.targets[0].rebuilt_units.size(), std::size_t{1});
    const auto same_time_run = ProgramRunner::run(RunRequest{
        .executable = same_time_build.targets[0].output_file,
    });
    RP_REQUIRE(same_time_run.standard_output.find("fresh source content") != std::string::npos);
    const std::filesystem::path oversized_state =
        projects / "same-time/.crystal-build/release/app/state.json";
    {
        std::ofstream state_output(oversized_state, std::ios::binary | std::ios::trunc);
        state_output << std::string(16U * 1024U * 1024U + 1U, ' ');
    }
    const auto state_recovery = ProjectBuildService::build(request);
    RP_REQUIRE(state_recovery.success);
    RP_REQUIRE_EQ(state_recovery.targets[0].rebuilt_units.size(), std::size_t{1});

    const auto removed_created = crystal::ide::create_project_from_template(
        "console-cpp", "RemovedSource", projects / "removed-source");
    RP_REQUIRE(removed_created.success);
    request.project_file = removed_created.project_file;
    RP_REQUIRE(ProjectBuildService::build(request).success);
    ProjectFile removed_project;
    RP_REQUIRE(removed_project.load_from_file(removed_created.project_file, error));
    removed_project.targets[0].source_files = {"src/main.cpp"};
    RP_REQUIRE(removed_project.save_to_file(removed_created.project_file, error));
    const auto removed_build = ProjectBuildService::build(request);
    RP_REQUIRE(!removed_build.success);
    RP_REQUIRE(removed_build.error_code == ErrorCode::build_failed);
    RP_REQUIRE(removed_build.targets[0].error_code == ErrorCode::build_failed);
    RP_REQUIRE(removed_build.targets[0].diagnostics.empty());
    RP_REQUIRE(removed_build.targets[0].standard_error.find("undefined reference")
               != std::string::npos);

#ifdef _WIN32
    const auto locked_created = crystal::ide::create_project_from_template(
        "console-c", "LockedBuild", projects / "locked-build");
    RP_REQUIRE(locked_created.success);
    request.project_file = locked_created.project_file;
    const std::filesystem::path lock_path = projects / "locked-build/.crystal-build.lock";
    HANDLE lock_handle = CreateFileW(
        lock_path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    RP_REQUIRE(lock_handle != INVALID_HANDLE_VALUE);
    const auto locked_build = ProjectBuildService::build(request);
    CloseHandle(lock_handle);
    RP_REQUIRE(!locked_build.success);
    RP_REQUIRE(locked_build.error_code == ErrorCode::conflict);
    RP_REQUIRE(locked_build.error_message.find("already in progress") != std::string::npos);

    const std::filesystem::path outside = root / "outside";
    std::filesystem::create_directories(outside);
    {
        std::ofstream output(outside / "escape.c");
        output << "int main(void) { return 0; }\n";
    }
    const auto junction_created = crystal::ide::create_project_from_template(
        "console-c", "JunctionSource", projects / "junction-source");
    RP_REQUIRE(junction_created.success);
    const std::filesystem::path junction_script = root / "create-junction.ps1";
    {
        std::ofstream output(junction_script, std::ios::binary | std::ios::trunc);
        output << "param([string]$LinkPath, [string]$TargetPath)\n"
                  "New-Item -ItemType Junction -Path $LinkPath -Target $TargetPath | Out-Null\n";
    }
    const auto create_junction = [&junction_script](
                                     const std::filesystem::path& link,
                                     const std::filesystem::path& target) {
        return ProgramRunner::run(RunRequest{
            .executable = std::filesystem::path(
                L"C:\\Windows\\System32\\WindowsPowerShell\\v1.0\\powershell.exe"),
            .arguments = {
                "-NoProfile", "-ExecutionPolicy", "Bypass", "-File",
                path_to_utf8(junction_script), "-LinkPath", path_to_utf8(link),
                "-TargetPath", path_to_utf8(target),
            },
            .timeout_milliseconds = 10U * 1000U,
        });
    };
    const auto mklink = create_junction(
        projects / "junction-source/src/link", outside);
    if (mklink.exit_code != 0) {
        throw std::runtime_error(
            "junction creation failed: " + mklink.error_message + " "
            + mklink.standard_output + " " + mklink.standard_error);
    }
    ProjectFile junction_project;
    RP_REQUIRE(junction_project.load_from_file(junction_created.project_file, error));
    junction_project.targets[0].source_files = {"src/link/escape.c"};
    RP_REQUIRE(junction_project.save_to_file(junction_created.project_file, error));
    request.project_file = junction_created.project_file;
    const auto junction_build = ProjectBuildService::build(request);
    RP_REQUIRE(!junction_build.success);
    RP_REQUIRE(junction_build.error_code == ErrorCode::path_escape);
    RP_REQUIRE(junction_build.targets[0].error_code == ErrorCode::path_escape);
    RP_REQUIRE(junction_build.targets[0].error_message.find("junction") != std::string::npos);

    const auto build_junction_created = crystal::ide::create_project_from_template(
        "console-c", "JunctionBuild", projects / "junction-build");
    RP_REQUIRE(build_junction_created.success);
    const std::filesystem::path outside_objects = root / "outside-objects";
    const std::filesystem::path target_directory =
        projects / "junction-build/.crystal-build/release/app";
    std::filesystem::create_directories(target_directory);
    std::filesystem::create_directories(outside_objects);
    const auto object_link = create_junction(
        target_directory / "obj", outside_objects);
    RP_REQUIRE_EQ(object_link.exit_code, 0);
    request.project_file = build_junction_created.project_file;
    const auto object_junction_build = ProjectBuildService::build(request);
    RP_REQUIRE(!object_junction_build.success);
    RP_REQUIRE(object_junction_build.error_code == ErrorCode::path_escape);
    RP_REQUIRE(object_junction_build.targets[0].error_code == ErrorCode::path_escape);
    RP_REQUIRE(
        object_junction_build.targets[0].error_message.find("junction") != std::string::npos);
    RP_REQUIRE(!std::filesystem::exists(outside_objects / "unit-0.o"));
    std::string clean_error;
    RP_REQUIRE(!ProjectBuildService::clean(
        build_junction_created.project_file, clean_error));
    RP_REQUIRE(clean_error.find("junction") != std::string::npos
               || clean_error.find("symbolic link") != std::string::npos);
    const auto clean_status =
        ProjectBuildService::clean_status(build_junction_created.project_file);
    RP_REQUIRE(!clean_status.has_value());
    RP_REQUIRE(clean_status.error().code == ErrorCode::path_escape);
#endif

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

    const std::filesystem::path oversized_project = invalid_directory / "oversized.json";
    {
        std::ofstream output(oversized_project, std::ios::binary | std::ios::trunc);
        output << std::string(1024U * 1024U + 1U, ' ');
    }
    RP_REQUIRE(!invalid.load_from_file(oversized_project, error));
    RP_REQUIRE(error.find("size limit") != std::string::npos);

    std::string deep_json = "{";
    for (int index = 0; index < 70; ++index) {
        deep_json += "\"a\":[";
    }
    deep_json += "1";
    for (int index = 0; index < 70; ++index) {
        deep_json += "]}";
    }
    const std::filesystem::path deep_project = invalid_directory / "deep.json";
    {
        std::ofstream output(deep_project, std::ios::binary | std::ios::trunc);
        output << deep_json;
    }
    RP_REQUIRE(!invalid.load_from_file(deep_project, error));
    RP_REQUIRE(error.find("nesting") != std::string::npos);

    std::error_code ignored;
#ifdef _WIN32
    std::filesystem::remove(projects / "junction-source/src/link", ignored);
    std::filesystem::remove(
        projects / "junction-build/.crystal-build/release/app/obj", ignored);
#endif
    std::filesystem::remove_all(root, ignored);
}
