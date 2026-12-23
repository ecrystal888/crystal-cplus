#include "test.hpp"

#include "crystal/ide/application_runtime.hpp"
#include "crystal/ide/toolchain.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using crystal::ide::ApplicationCompileAndRunCommand;
using crystal::ide::ApplicationFileBuildCommand;
using crystal::ide::ApplicationOutputEvent;
using crystal::ide::ApplicationOutputStream;
using crystal::ide::ApplicationPort;
using crystal::ide::ApplicationProjectBuildCommand;
using crystal::ide::ApplicationProjectTargetType;
using crystal::ide::ApplicationRunCommand;
using crystal::ide::ApplicationTaskOutcome;
using crystal::ide::ApplicationToolchainOrigin;
using crystal::ide::ApplicationToolchainRegistration;
using crystal::ide::ApplicationToolchainUpdate;
using crystal::ide::ErrorCode;
using crystal::ide::TaskEvent;
using crystal::ide::TaskPhase;
using crystal::ide::TaskStatus;

namespace {

ApplicationTaskOutcome wait_for_outcome(
    ApplicationPort& application,
    crystal::ide::TaskId task_id,
    std::vector<TaskEvent>& observed,
    std::vector<ApplicationOutputEvent>& observed_output) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(45);
    while (std::chrono::steady_clock::now() < deadline) {
        for (TaskEvent& event : application.drain_task_events()) {
            observed.push_back(std::move(event));
        }
        for (ApplicationOutputEvent& event : application.drain_task_output()) {
            observed_output.push_back(std::move(event));
        }
        if (auto outcome = application.task_outcome(task_id)) {
            for (TaskEvent& event : application.drain_task_events()) {
                observed.push_back(std::move(event));
            }
            for (ApplicationOutputEvent& event : application.drain_task_output()) {
                observed_output.push_back(std::move(event));
            }
            return std::move(*outcome);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("application task outcome timeout");
}

bool has_terminal_event(
    const std::vector<TaskEvent>& events,
    crystal::ide::TaskId task_id,
    TaskStatus status) {
    return std::any_of(
        events.begin(), events.end(),
        [task_id, status](const TaskEvent& event) {
            return event.task_id == task_id && event.phase == TaskPhase::completed
                && event.status == status;
        });
}

}  // namespace

RP_TEST("application") {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path()
        / (L"crystal-application-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(root);

    const std::filesystem::path registry_path = root / "toolchains.json";
    crystal::ide::ToolchainRegistry registry;
    std::string registry_error;
    auto bundled = crystal::ide::create_toolchain_definition(
        "mingw",
        "MinGW",
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT),
        crystal::ide::ToolchainSource::bundled);
    RP_REQUIRE(registry.add_or_update(std::move(bundled), false, registry_error));
    RP_REQUIRE(registry.save_to_file(registry_path, registry_error));

    auto application = crystal::ide::create_workbench_application(registry_path);
    RP_REQUIRE(application != nullptr);

    const auto initial_catalog = application->toolchain_catalog();
    RP_REQUIRE(initial_catalog.has_value());
    RP_REQUIRE_EQ(initial_catalog->default_toolchain_id, std::string("mingw"));
    RP_REQUIRE_EQ(initial_catalog->toolchains.size(), std::size_t{1});
    RP_REQUIRE(initial_catalog->toolchains[0].origin == ApplicationToolchainOrigin::bundled);
    RP_REQUIRE(initial_catalog->toolchains[0].enabled);
    RP_REQUIRE(initial_catalog->toolchains[0].probe.ready());
    RP_REQUIRE(initial_catalog->toolchains[0].probe.gxx.has_value());
    RP_REQUIRE_EQ(initial_catalog->toolchains[0].debug_arguments.size(), std::size_t{2});

    const auto inspected = application->inspect_toolchain(
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT));
    RP_REQUIRE(inspected.has_value());
    RP_REQUIRE(inspected->gcc.has_value());
    RP_REQUIRE(!inspected->target.empty());

    ApplicationToolchainRegistration local;
    local.id = "contract-local";
    local.name = "Contract Local";
    local.root = std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT);
    local.debug_arguments = {"-g1"};
    local.trusted_include_directories = {root};
    RP_REQUIRE(application->add_toolchain(std::move(local)).has_value());

    ApplicationToolchainUpdate update;
    update.id = "contract-local";
    update.name = std::string("Contract Local Updated");
    update.release_arguments = std::vector<std::string>{"-O1"};
    RP_REQUIRE(application->update_toolchain(std::move(update)).has_value());
    RP_REQUIRE(application->set_toolchain_enabled("contract-local", false).has_value());
    RP_REQUIRE(application->set_toolchain_enabled("contract-local", true).has_value());
    RP_REQUIRE(application->select_default_toolchain("contract-local").has_value());
    RP_REQUIRE(application->reprobe_toolchain("contract-local").has_value());
    const auto empty_discovery = application->discover_toolchains({root / "empty-bin"});
    RP_REQUIRE(empty_discovery.has_value());
    RP_REQUIRE_EQ(*empty_discovery, std::size_t{0});

    const auto updated_catalog = application->toolchain_catalog();
    RP_REQUIRE(updated_catalog.has_value());
    RP_REQUIRE_EQ(updated_catalog->default_toolchain_id, std::string("contract-local"));
    const auto updated_local = std::find_if(
        updated_catalog->toolchains.begin(), updated_catalog->toolchains.end(),
        [](const auto& toolchain) { return toolchain.id == "contract-local"; });
    RP_REQUIRE(updated_local != updated_catalog->toolchains.end());
    RP_REQUIRE_EQ(updated_local->name, std::string("Contract Local Updated"));
    RP_REQUIRE_EQ(updated_local->debug_arguments[0], std::string("-g1"));
    RP_REQUIRE_EQ(updated_local->release_arguments[0], std::string("-O1"));
    RP_REQUIRE_EQ(
        updated_local->trusted_include_directories[0], root.lexically_normal());
    ApplicationToolchainUpdate clear_update;
    clear_update.id = "contract-local";
    clear_update.debug_arguments = std::vector<std::string>{};
    clear_update.release_arguments = std::vector<std::string>{};
    clear_update.trusted_include_directories =
        std::vector<std::filesystem::path>{};
    RP_REQUIRE(application->update_toolchain(std::move(clear_update)).has_value());
    const auto cleared_catalog = application->toolchain_catalog();
    RP_REQUIRE(cleared_catalog.has_value());
    const auto cleared_local = std::find_if(
        cleared_catalog->toolchains.begin(), cleared_catalog->toolchains.end(),
        [](const auto& toolchain) { return toolchain.id == "contract-local"; });
    RP_REQUIRE(cleared_local != cleared_catalog->toolchains.end());
    RP_REQUIRE(cleared_local->debug_arguments.empty());
    RP_REQUIRE(cleared_local->release_arguments.empty());
    RP_REQUIRE(cleared_local->trusted_include_directories.empty());
    const auto protected_bundle = application->remove_toolchain("mingw");
    RP_REQUIRE(!protected_bundle.has_value());
    RP_REQUIRE(protected_bundle.error().code == ErrorCode::conflict);
    RP_REQUIRE(application->remove_toolchain("contract-local").has_value());

    const auto created = application->create_project(
        "console-c", "ContractProject", root / "project");
    RP_REQUIRE(created.has_value());
    RP_REQUIRE_EQ(
        created->project_file.filename().string(), std::string("project.crystal.json"));
    RP_REQUIRE_EQ(created->targets.size(), std::size_t{1});
    RP_REQUIRE(created->targets[0].type == ApplicationProjectTargetType::executable);
    const auto duplicate = application->create_project(
        "console-c", "ContractProject", root / "project");
    RP_REQUIRE(!duplicate.has_value());
    RP_REQUIRE(duplicate.error().code == ErrorCode::conflict);

    RP_REQUIRE(!application->current_project().has_value());
    ApplicationProjectBuildCommand no_project;
    no_project.toolchain_id = "mingw";
    const auto missing_project = application->build_current_project(no_project);
    RP_REQUIRE(!missing_project.has_value());
    RP_REQUIRE(missing_project.error().code == ErrorCode::not_found);

    const std::filesystem::path project_file = created->project_file;
    const auto opened = application->open_project(project_file);
    RP_REQUIRE(opened.has_value());
    RP_REQUIRE_EQ(opened->name, std::string("ContractProject"));
    RP_REQUIRE_EQ(opened->project_file, project_file.lexically_normal());
    RP_REQUIRE(application->current_project().has_value());
    const std::filesystem::path custom_project_file =
        created->root / "custom solution.crystal.json";
    std::filesystem::copy_file(project_file, custom_project_file);
    const auto custom_opened = application->open_project(custom_project_file);
    RP_REQUIRE(custom_opened.has_value());
    RP_REQUIRE_EQ(
        custom_opened->project_file, custom_project_file.lexically_normal());
    RP_REQUIRE(application->open_project(project_file).has_value());

    std::vector<TaskEvent> observed_events;
    std::vector<ApplicationOutputEvent> observed_output;
    ApplicationProjectBuildCommand project_build;
    project_build.toolchain_id = "mingw";
    project_build.label = "contract project build";
    const auto project_task = application->build_current_project(project_build);
    RP_REQUIRE(project_task.has_value());
    const ApplicationTaskOutcome project_outcome =
        wait_for_outcome(
            *application, *project_task, observed_events, observed_output);
    RP_REQUIRE(project_outcome.success);
    RP_REQUIRE(!project_outcome.error_code.has_value());
    RP_REQUIRE_EQ(project_outcome.targets.size(), std::size_t{1});
    RP_REQUIRE(project_outcome.targets[0].success);
    RP_REQUIRE(std::filesystem::exists(project_outcome.targets[0].output_file));
    RP_REQUIRE(has_terminal_event(
        observed_events, *project_task, TaskStatus::succeeded));

    const std::filesystem::path source = root / "contract_main.cpp";
    {
        std::ofstream output(source);
        output << "#include <chrono>\n"
                  "#include <iostream>\n"
                  "#include <thread>\n"
                  "int main() {\n"
                  "    std::cout << \"contract-early\\n\" << std::flush;\n"
                  "    std::cerr << \"contract-error\\n\" << std::flush;\n"
                  "    std::this_thread::sleep_for(std::chrono::milliseconds(250));\n"
                  "    std::cout << \"contract-late\\n\";\n"
                  "    return 0;\n"
                  "}\n";
    }

    ApplicationCompileAndRunCommand compile_and_run;
    compile_and_run.build.source = source;
    compile_and_run.build.output = root / "contract-run.exe";
    compile_and_run.build.toolchain_id = "mingw";
    compile_and_run.build.configuration =
        crystal::ide::ApplicationBuildConfiguration::debug;
    compile_and_run.build.timeout_milliseconds = 30U * 1000U;
    compile_and_run.run_timeout_milliseconds = 30U * 1000U;
    compile_and_run.label = "contract compile and run";
    const auto compile_run_task = application->compile_and_run(compile_and_run);
    RP_REQUIRE(compile_run_task.has_value());
    const ApplicationTaskOutcome compile_run_outcome =
        wait_for_outcome(
            *application, *compile_run_task, observed_events, observed_output);
    RP_REQUIRE(compile_run_outcome.success);
    RP_REQUIRE(compile_run_outcome.build_process.has_value());
    RP_REQUIRE(compile_run_outcome.build_process->started);
    RP_REQUIRE_EQ(compile_run_outcome.build_process->exit_code, 0);
    RP_REQUIRE(compile_run_outcome.run_process.has_value());
    RP_REQUIRE(compile_run_outcome.run_process->started);
    RP_REQUIRE_EQ(compile_run_outcome.run_process->exit_code, 0);
    RP_REQUIRE(
        compile_run_outcome.run_process->standard_output.find("contract-early")
        != std::string::npos);
    RP_REQUIRE(
        compile_run_outcome.run_process->standard_output.find("contract-late")
        != std::string::npos);
    RP_REQUIRE(
        compile_run_outcome.run_process->standard_error.find("contract-error")
        != std::string::npos);

    ApplicationFileBuildCommand missing_source;
    missing_source.source = root / "missing.cpp";
    missing_source.output = root / "missing.exe";
    missing_source.toolchain_id = "mingw";
    missing_source.timeout_milliseconds = 30U * 1000U;
    const auto missing_source_task = application->build_file(missing_source);
    RP_REQUIRE(missing_source_task.has_value());
    const ApplicationTaskOutcome missing_source_outcome =
        wait_for_outcome(
            *application, *missing_source_task, observed_events, observed_output);
    RP_REQUIRE(!missing_source_outcome.success);
    RP_REQUIRE(missing_source_outcome.error_code.has_value());
    RP_REQUIRE(*missing_source_outcome.error_code == ErrorCode::not_found);
    RP_REQUIRE(missing_source_outcome.build_process.has_value());
    RP_REQUIRE(!missing_source_outcome.build_process->started);

    ApplicationFileBuildCommand missing_toolchain = missing_source;
    missing_toolchain.source = source;
    missing_toolchain.output = root / "missing-toolchain.exe";
    missing_toolchain.toolchain_id = "not-registered";
    const auto missing_toolchain_task = application->build_file(missing_toolchain);
    RP_REQUIRE(!missing_toolchain_task.has_value());
    RP_REQUIRE(missing_toolchain_task.error().code == ErrorCode::not_found);

    ApplicationFileBuildCommand build_file;
    build_file.source = source;
    build_file.output = root / "contract-build.exe";
    build_file.toolchain_id = "mingw";
    build_file.timeout_milliseconds = 30U * 1000U;
    build_file.label = "contract file build";
    const auto build_file_task = application->build_file(build_file);
    RP_REQUIRE(build_file_task.has_value());
    const ApplicationTaskOutcome build_file_outcome =
        wait_for_outcome(
            *application, *build_file_task, observed_events, observed_output);
    RP_REQUIRE(build_file_outcome.success);
    RP_REQUIRE(build_file_outcome.build_process.has_value());
    RP_REQUIRE_EQ(build_file_outcome.build_process->exit_code, 0);

    ApplicationRunCommand run;
    run.executable = build_file.output;
    run.timeout_milliseconds = 30U * 1000U;
    run.label = "contract run";
    const auto run_task = application->run_program(run);
    RP_REQUIRE(run_task.has_value());
    std::vector<ApplicationOutputEvent> run_output_events;
    std::optional<ApplicationTaskOutcome> run_outcome;
    bool early_output_was_live = false;
    const auto run_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(45);
    while (std::chrono::steady_clock::now() < run_deadline) {
        for (TaskEvent& event : application->drain_task_events()) {
            observed_events.push_back(std::move(event));
        }
        for (ApplicationOutputEvent& event : application->drain_task_output()) {
            observed_output.push_back(event);
            if (event.task_id == *run_task) {
                run_output_events.push_back(std::move(event));
            }
        }
        const bool early_seen = std::any_of(
            run_output_events.begin(), run_output_events.end(),
            [](const ApplicationOutputEvent& event) {
                return event.stream == ApplicationOutputStream::standard_output
                    && event.text.find("contract-early") != std::string::npos;
            });
        run_outcome = application->task_outcome(*run_task);
        if (early_seen && !run_outcome) {
            early_output_was_live = true;
        }
        if (run_outcome) {
            for (TaskEvent& event : application->drain_task_events()) {
                observed_events.push_back(std::move(event));
            }
            for (ApplicationOutputEvent& event : application->drain_task_output()) {
                observed_output.push_back(event);
                if (event.task_id == *run_task) {
                    run_output_events.push_back(std::move(event));
                }
            }
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    RP_REQUIRE(run_outcome.has_value());
    RP_REQUIRE(early_output_was_live);
    RP_REQUIRE(run_outcome->success);
    RP_REQUIRE(run_outcome->run_process.has_value());
    RP_REQUIRE(run_outcome->run_process->started);
    RP_REQUIRE_EQ(run_outcome->run_process->exit_code, 0);
    const auto late_output = std::any_of(
        run_output_events.begin(), run_output_events.end(),
        [](const ApplicationOutputEvent& event) {
            return event.stream == ApplicationOutputStream::standard_output
                && event.text.find("contract-late") != std::string::npos;
        });
    const auto error_output = std::any_of(
        run_output_events.begin(), run_output_events.end(),
        [](const ApplicationOutputEvent& event) {
            return event.stream == ApplicationOutputStream::standard_error
                && event.text.find("contract-error") != std::string::npos;
        });
    RP_REQUIRE(late_output);
    RP_REQUIRE(error_output);
    RP_REQUIRE_EQ(application->dropped_task_output_events(), std::uint64_t{0});

    ApplicationRunCommand slow;
    slow.executable = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE);
    slow.timeout_milliseconds = 60U * 1000U;
    slow.label = "contract slow run";
    const auto slow_task = application->run_program(slow);
    RP_REQUIRE(slow_task.has_value());
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    RP_REQUIRE(!application->send_task_input(
        *slow_task,
        std::string(2U * 1024U * 1024U, 'x')));
    RP_REQUIRE(application->send_task_input(*slow_task, "ignored\n"));
    RP_REQUIRE(application->close_task_input(*slow_task));
    RP_REQUIRE(application->cancel_task(*slow_task));
    const ApplicationTaskOutcome slow_outcome =
        wait_for_outcome(
            *application, *slow_task, observed_events, observed_output);
    RP_REQUIRE(!slow_outcome.success);
    RP_REQUIRE(slow_outcome.status == TaskStatus::cancelled);
    RP_REQUIRE(slow_outcome.error_code.has_value());
    RP_REQUIRE(*slow_outcome.error_code == ErrorCode::cancelled);

    RP_REQUIRE(!application->cancel_task(999999U));
    RP_REQUIRE(!application->task_outcome(999999U).has_value());
    RP_REQUIRE(!application->send_task_input(*project_task, "unsupported"));
    RP_REQUIRE(!application->close_task_input(*project_task));
    RP_REQUIRE(application->prune_tasks(0) >= std::size_t{1});
    RP_REQUIRE(application->task_snapshots().empty());
    RP_REQUIRE(!application->task_outcome(*project_task).has_value());
    RP_REQUIRE(application->clean_project(project_file).has_value());
    RP_REQUIRE(!std::filesystem::exists(created->root / ".crystal-build"));

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
