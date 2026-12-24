#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"
#include "../src/workbench/project_json.hpp"

#include <chrono>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <thread>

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

std::string read_file(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), {});
}

void replace_all(std::string& text, std::string_view from, std::string_view to) {
    std::size_t position = 0;
    while ((position = text.find(from, position)) != std::string::npos) {
        text.replace(position, from.size(), to);
        position += to.size();
    }
}

}  // namespace

RP_TEST("project") {
    const std::filesystem::path root = project_test_root();
    const std::filesystem::path projects = root / "projects";
    const std::filesystem::path registry_path = root / "工具链.json";
    const std::filesystem::path trusted_sdk_root =
        std::filesystem::temp_directory_path()
        / ("crystal-trusted-sdk-"
           + std::to_string(
               std::chrono::steady_clock::now().time_since_epoch().count()));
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
    {
        std::ofstream output(projects / "console/src/helper.cpp", std::ios::binary);
        output << "int helper_value() { return 1; }\n";
    }
    console_project.targets[0].source_files.push_back("src/helper.cpp");
    RP_REQUIRE(console_project.save_to_file(console.project_file, error));

    ProjectBuildRequest request;
    request.project_file = console.project_file;
    request.toolchain_registry = registry_path;
    request.toolchain_id = "mingw";
    request.configuration = BuildConfiguration::release;
    request.max_parallel_compiles = 2;
    const auto first = ProjectBuildService::build(request);
    RP_REQUIRE(first.success);
    RP_REQUIRE_EQ(first.targets.size(), std::size_t{1});
    RP_REQUIRE_EQ(first.targets[0].rebuilt_units.size(), std::size_t{3});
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
    RP_REQUIRE_EQ(second.targets[0].skipped_units.size(), std::size_t{3});
    const std::filesystem::path console_path_index =
        projects / "console/.crystal-build/path-index.json";
    RP_REQUIRE(std::filesystem::is_regular_file(console_path_index));
    {
        std::ofstream output(
            console_path_index, std::ios::binary | std::ios::trunc);
        output << "{broken";
    }
    const auto after_corrupt_index = ProjectBuildService::build(request);
    RP_REQUIRE(after_corrupt_index.success);
    RP_REQUIRE_EQ(after_corrupt_index.targets[0].rebuilt_units.size(), std::size_t{0});
    RP_REQUIRE(read_file(console_path_index).find("schemaVersion")
               != std::string::npos);
    const std::filesystem::path unrelated_header =
        projects / "console/include/unrelated.hpp";
    {
        std::ofstream output(unrelated_header, std::ios::binary);
        output << "#pragma once\n";
    }
    const auto after_unrelated_add = ProjectBuildService::build(request);
    RP_REQUIRE(after_unrelated_add.success);
    RP_REQUIRE_EQ(after_unrelated_add.targets[0].rebuilt_units.size(), std::size_t{3});
    RP_REQUIRE_EQ(after_unrelated_add.targets[0].skipped_units.size(), std::size_t{0});
    append_file(unrelated_header, "// unrelated change\n");
    const auto after_unrelated_change = ProjectBuildService::build(request);
    RP_REQUIRE(after_unrelated_change.success);
    RP_REQUIRE_EQ(after_unrelated_change.targets[0].rebuilt_units.size(), std::size_t{0});
    RP_REQUIRE_EQ(after_unrelated_change.targets[0].skipped_units.size(), std::size_t{3});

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

    const std::filesystem::path greeting_header =
        projects / "console/include/greeting.hpp";
    append_file(greeting_header, "// header change\n");
    const auto after_header_append = ProjectBuildService::build(request);
    RP_REQUIRE(after_header_append.success);
    RP_REQUIRE_EQ(after_header_append.targets[0].rebuilt_units.size(), std::size_t{2});
    RP_REQUIRE_EQ(after_header_append.targets[0].skipped_units.size(), std::size_t{1});
    const auto greeting_time = std::filesystem::last_write_time(greeting_header);
    std::string greeting_contents = read_file(greeting_header);
    RP_REQUIRE(!greeting_contents.empty());
    greeting_contents[greeting_contents.size() - 2U] = 'E';
    {
        std::ofstream output(greeting_header, std::ios::binary | std::ios::trunc);
        output << greeting_contents;
    }
    std::error_code greeting_timestamp_error;
    std::filesystem::last_write_time(
        greeting_header, greeting_time, greeting_timestamp_error);
    RP_REQUIRE(!greeting_timestamp_error);
    const auto after_header = ProjectBuildService::build(request);
    RP_REQUIRE(after_header.success);
    RP_REQUIRE_EQ(after_header.targets[0].rebuilt_units.size(), std::size_t{2});
    RP_REQUIRE_EQ(after_header.targets[0].skipped_units.size(), std::size_t{1});

    const std::filesystem::path nested_header =
        projects / "console/include/detail/nested.hpp";
    std::filesystem::create_directories(nested_header.parent_path());
    {
        std::ofstream output(nested_header, std::ios::binary);
        output << "#pragma once\n#define NESTED_VALUE 1\n";
    }
    append_file(greeting_header, "#include \"detail/nested.hpp\"\n");
    const auto after_nested_add = ProjectBuildService::build(request);
    RP_REQUIRE(after_nested_add.success);
    RP_REQUIRE_EQ(after_nested_add.targets[0].rebuilt_units.size(), std::size_t{3});
    append_file(nested_header, "// nested change\n");
    const auto after_nested_change = ProjectBuildService::build(request);
    RP_REQUIRE(after_nested_change.success);
    RP_REQUIRE_EQ(after_nested_change.targets[0].rebuilt_units.size(), std::size_t{2});
    RP_REQUIRE_EQ(after_nested_change.targets[0].skipped_units.size(), std::size_t{1});

    const std::filesystem::path console_state =
        projects / "console/.crystal-build/release/app/state.json";
    std::string legacy_state = read_file(console_state);
    RP_REQUIRE(legacy_state.find("dependencyFiles") != std::string::npos);
    RP_REQUIRE(legacy_state.find("\"dependencies\": [") != std::string::npos);
    replace_all(legacy_state, "\"dependencyPathsTracked\": true",
                "\"dependencyPathsTracked\": false");
    replace_all(legacy_state, "\"dependenciesTracked\": true",
                "\"dependenciesTracked\": false");
    {
        std::ofstream output(console_state, std::ios::binary | std::ios::trunc);
        output << legacy_state;
    }
    const auto migrated_state = ProjectBuildService::build(request);
    RP_REQUIRE(migrated_state.success);
    RP_REQUIRE_EQ(migrated_state.targets[0].rebuilt_units.size(), std::size_t{3});
    const auto migrated_state_cache = ProjectBuildService::build(request);
    RP_REQUIRE(migrated_state_cache.success);
    RP_REQUIRE_EQ(migrated_state_cache.targets[0].rebuilt_units.size(), std::size_t{0});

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

    const auto parallel_created = crystal::ide::create_project_from_template(
        "console-c", "ParallelWarnings", projects / "parallel-warnings");
    RP_REQUIRE(parallel_created.success);
    {
        std::ofstream output(
            projects / "parallel-warnings/src/second.c",
            std::ios::binary | std::ios::trunc);
        output << "#warning second parallel warning\n"
                  "int second_value(void) { return 2; }\n";
    }
    {
        std::ofstream output(
            projects / "parallel-warnings/src/main.c",
            std::ios::binary | std::ios::trunc);
        output << "#warning first parallel warning\n"
                  "int second_value(void);\n"
                  "int main(void) { return second_value() == 2 ? 0 : 1; }\n";
    }
    ProjectFile parallel_project;
    RP_REQUIRE(parallel_project.load_from_file(
        parallel_created.project_file, error));
    parallel_project.targets[0].source_files = {"src/main.c", "src/second.c"};
    RP_REQUIRE(parallel_project.save_to_file(parallel_created.project_file, error));
    std::atomic<int> active_callbacks{0};
    std::atomic<bool> overlapping_callbacks{false};
    std::atomic<bool> completed_progress_seen{false};
    const auto observe_callback = [&active_callbacks, &overlapping_callbacks](
                                      std::string_view) {
        if (active_callbacks.fetch_add(1) != 0) {
            overlapping_callbacks.store(true);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        active_callbacks.fetch_sub(1);
    };
    request.on_standard_error = observe_callback;
    request.on_progress =
        [&observe_callback, &completed_progress_seen](
            const crystal::ide::ProjectBuildProgress& progress) {
            observe_callback(std::string_view{});
            if (progress.total_units == 2U && progress.completed_units == 2U
                && progress.rebuilt_units == 2U) {
                completed_progress_seen.store(true);
            }
        };
    request.project_file = parallel_created.project_file;
    const auto parallel_built = ProjectBuildService::build(request);
    request.on_standard_error = {};
    request.on_progress = {};
    RP_REQUIRE(parallel_built.success);
    RP_REQUIRE(!overlapping_callbacks.load());
    RP_REQUIRE(completed_progress_seen.load());
    RP_REQUIRE(parallel_built.targets[0].diagnostics.size() >= std::size_t{2});
    RP_REQUIRE_EQ(parallel_built.targets[0].rebuilt_units.size(), std::size_t{2});

    const auto conditional_created = crystal::ide::create_project_from_template(
        "console-cpp", "Conditional", projects / "conditional");
    RP_REQUIRE(conditional_created.success);
    {
        std::ofstream output(
            projects / "conditional/src/main.cpp",
            std::ios::binary | std::ios::trunc);
        output << "#include <cstdio>\n"
                  "#if __has_include(\"optional_feature.hpp\")\n"
                  "#include \"optional_feature.hpp\"\n"
                  "#else\n"
                  "#define OPTIONAL_VALUE 0\n"
                  "#endif\n"
                  "int main() { std::printf(\"%d\", OPTIONAL_VALUE); return 0; }\n";
    }
    request.project_file = conditional_created.project_file;
    const auto conditional_first = ProjectBuildService::build(request);
    RP_REQUIRE(conditional_first.success);
    const auto conditional_run_before = ProgramRunner::run(RunRequest{
        .executable = conditional_first.targets[0].output_file,
    });
    RP_REQUIRE(conditional_run_before.started);
    RP_REQUIRE_EQ(conditional_run_before.standard_output, std::string("0"));
    const std::filesystem::path conditional_source_directory =
        projects / "conditional/src";
    {
        std::ofstream output(
            projects / "conditional/src/optional_feature.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define OPTIONAL_VALUE 7\n";
    }
    const std::filesystem::path path_index =
        projects / "conditional/.crystal-build/path-index.json";
    crystal::ide::detail::Json index_document;
    std::string index_error;
    RP_REQUIRE(crystal::ide::detail::read_json_file(
        path_index,
        std::uintmax_t{8U} * 1024U * 1024U,
        crystal::ide::detail::json_depth_limit,
        index_document,
        index_error));
    bool updated_index_timestamp = false;
    for (auto& directory : index_document.at("directories")) {
        if (directory.at("path").get<std::string>() == "src") {
            std::error_code timestamp_error;
            const auto timestamp =
                std::filesystem::last_write_time(conditional_source_directory, timestamp_error);
            RP_REQUIRE(!timestamp_error);
            directory["timestamp"] =
                static_cast<long long>(timestamp.time_since_epoch().count());
            updated_index_timestamp = true;
            break;
        }
    }
    RP_REQUIRE(updated_index_timestamp);
    RP_REQUIRE(crystal::ide::detail::write_json_atomic(
        path_index,
        index_document,
        index_error,
        std::uintmax_t{8U} * 1024U * 1024U));
    const auto conditional_second = ProjectBuildService::build(request);
    RP_REQUIRE(conditional_second.success);
    RP_REQUIRE_EQ(conditional_second.targets[0].rebuilt_units.size(), std::size_t{2});
    const auto conditional_run_after = ProgramRunner::run(RunRequest{
        .executable = conditional_second.targets[0].output_file,
    });
    RP_REQUIRE(conditional_run_after.started);
    RP_REQUIRE_EQ(conditional_run_after.standard_output, std::string("7"));

    const auto shadow_created = crystal::ide::create_project_from_template(
        "console-cpp", "Shadowed", projects / "shadowed");
    RP_REQUIRE(shadow_created.success);
    {
        std::ofstream output(
            projects / "shadowed/include/feature.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define FEATURE_VALUE 1\n";
    }
    {
        std::ofstream output(
            projects / "shadowed/src/main.cpp",
            std::ios::binary | std::ios::trunc);
        output << "#include <cstdio>\n"
                  "#include \"feature.hpp\"\n"
                  "int main() { std::printf(\"%d\", FEATURE_VALUE); return 0; }\n";
    }
    request.project_file = shadow_created.project_file;
    const auto shadow_first = ProjectBuildService::build(request);
    RP_REQUIRE(shadow_first.success);
    const auto shadow_run_before = ProgramRunner::run(RunRequest{
        .executable = shadow_first.targets[0].output_file,
    });
    RP_REQUIRE(shadow_run_before.started);
    RP_REQUIRE_EQ(shadow_run_before.standard_output, std::string("1"));
    {
        std::ofstream output(
            projects / "shadowed/src/feature.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define FEATURE_VALUE 2\n";
    }
    const auto shadow_second = ProjectBuildService::build(request);
    RP_REQUIRE(shadow_second.success);
    const auto shadow_run_after = ProgramRunner::run(RunRequest{
        .executable = shadow_second.targets[0].output_file,
    });
    RP_REQUIRE(shadow_run_after.started);
    RP_REQUIRE_EQ(shadow_run_after.standard_output, std::string("2"));

    {
        std::ofstream output(
            projects / "outside-dependency.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define OUTSIDE_VALUE 9\n";
    }
    const auto external_dependency_created =
        crystal::ide::create_project_from_template(
            "console-c", "ExternalDependency", projects / "external-dependency");
    RP_REQUIRE(external_dependency_created.success);
    {
        std::ofstream output(
            projects / "external-dependency/src/main.c",
            std::ios::binary | std::ios::trunc);
        output << "#include \"../../outside-dependency.hpp\"\n"
                  "int main(void) { return OUTSIDE_VALUE == 9 ? 0 : 1; }\n";
    }
    request.project_file = external_dependency_created.project_file;
    const auto external_dependency_build = ProjectBuildService::build(request);
    RP_REQUIRE(!external_dependency_build.success);
    RP_REQUIRE(external_dependency_build.error_code == ErrorCode::path_escape);

    const std::filesystem::path trusted_sdk_include =
        trusted_sdk_root / "include";
    std::filesystem::create_directories(trusted_sdk_include);
    {
        std::ofstream output(
            trusted_sdk_include / "trusted.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define TRUSTED_VALUE 5\n";
    }
    auto trusted_toolchain = crystal::ide::create_toolchain_definition(
        "trusted",
        "Trusted SDK",
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT),
        ToolchainSource::bundled);
    trusted_toolchain.trusted_include_directories = {trusted_sdk_include};
    RP_REQUIRE(registry.add_or_update(
        std::move(trusted_toolchain), false, error));
    RP_REQUIRE(registry.save_to_file(registry_path, error));
    const auto trusted_project = crystal::ide::create_project_from_template(
        "console-c", "TrustedSdk", projects / "trusted-sdk-project");
    RP_REQUIRE(trusted_project.success);
    {
        std::ofstream output(
            projects / "trusted-sdk-project/src/main.c",
            std::ios::binary | std::ios::trunc);
        output << "#include <stdio.h>\n"
                  "#include \"trusted.hpp\"\n"
                  "int main(void) { printf(\"%d\", TRUSTED_VALUE); return 0; }\n";
    }
    request.project_file = trusted_project.project_file;
    request.toolchain_id = "trusted";
    const auto trusted_first = ProjectBuildService::build(request);
    RP_REQUIRE_EQ(trusted_first.targets[0].error_message, std::string());
    RP_REQUIRE(trusted_first.success);
    const auto trusted_run_before = ProgramRunner::run(RunRequest{
        .executable = trusted_first.targets[0].output_file,
    });
    RP_REQUIRE(trusted_run_before.started);
    RP_REQUIRE_EQ(trusted_run_before.standard_output, std::string("5"));
    {
        std::ofstream output(
            trusted_sdk_include / "trusted.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\n#define TRUSTED_VALUE 6\n";
    }
    const auto trusted_second = ProjectBuildService::build(request);
    RP_REQUIRE(trusted_second.success);
    RP_REQUIRE_EQ(trusted_second.targets[0].rebuilt_units.size(), std::size_t{1});
    const auto trusted_run_after = ProgramRunner::run(RunRequest{
        .executable = trusted_second.targets[0].output_file,
    });
    RP_REQUIRE(trusted_run_after.started);
    RP_REQUIRE_EQ(trusted_run_after.standard_output, std::string("6"));
    request.toolchain_id = "mingw";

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

    {
        std::ofstream output(same_time_source, std::ios::binary | std::ios::trunc);
        output << "#include \"generated_later.hpp\"\n"
                  "int main(void) { return generated_later(); }\n";
    }
    const auto missing_dependency = ProjectBuildService::build(request);
    RP_REQUIRE(!missing_dependency.success);
    RP_REQUIRE(missing_dependency.error_code == ErrorCode::build_failed);
    {
        std::ofstream output(
            projects / "same-time/src/generated_later.hpp",
            std::ios::binary | std::ios::trunc);
        output << "#pragma once\ninline int generated_later() { return 0; }\n";
    }
    const auto recovered_dependency = ProjectBuildService::build(request);
    RP_REQUIRE(recovered_dependency.success);
    RP_REQUIRE_EQ(recovered_dependency.targets[0].rebuilt_units.size(), std::size_t{1});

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
    std::filesystem::remove_all(trusted_sdk_root, ignored);
}
