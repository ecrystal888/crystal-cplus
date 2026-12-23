#include "test.hpp"

#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"
#include "crystal/ide/workbench_session.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using crystal::ide::Error;
using crystal::ide::ErrorCode;
using crystal::ide::ProjectBuildTask;
using crystal::ide::Result;
using crystal::ide::TaskEvent;
using crystal::ide::TaskKind;
using crystal::ide::TaskScheduler;
using crystal::ide::TaskStatus;
using crystal::ide::ToolchainRegistration;
using crystal::ide::ToolchainRegistry;
using crystal::ide::ToolchainSource;
using crystal::ide::ToolchainUpdate;
using crystal::ide::WorkbenchSession;

namespace {

bool wait_for_terminal_event(
    TaskScheduler& scheduler,
    std::uint64_t task_id,
    TaskEvent& event,
    std::vector<TaskEvent>& observed_events) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
    std::string observed;
    while (std::chrono::steady_clock::now() < deadline) {
        for (const TaskEvent& candidate : scheduler.drain_events()) {
            observed_events.push_back(candidate);
            observed += std::to_string(candidate.task_id) + ":"
                      + std::to_string(static_cast<int>(candidate.status)) + ",";
            if (candidate.task_id == task_id && candidate.status != TaskStatus::running) {
                event = candidate;
                return true;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("terminal event timeout; observed=" + observed);
}

}  // namespace

RP_TEST("session") {
    Result<int> failure = std::unexpected(Error{
        ErrorCode::project_invalid,
        "invalid project",
    });
    RP_REQUIRE(!failure.has_value());
    RP_REQUIRE(failure.error().code == ErrorCode::project_invalid);
    RP_REQUIRE_EQ(
        std::string(crystal::ide::error_code_name(failure.error().code)),
        std::string("project_invalid"));
    RP_REQUIRE_EQ(
        std::string(crystal::ide::error_code_name(ErrorCode::execution_failed)),
        std::string("execution_failed"));

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path() / (L"crystal-session-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(root);
    const std::filesystem::path registry_path = root / "toolchains.json";
    ToolchainRegistry registry;
    std::string error;
    auto toolchain = crystal::ide::create_toolchain_definition(
        "mingw",
        "MinGW",
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT),
        ToolchainSource::bundled);
    RP_REQUIRE(registry.add_or_update(std::move(toolchain), false, error));
    RP_REQUIRE(registry.save_to_file(registry_path, error));

    WorkbenchSession session(registry_path);
    auto no_project = session.build_current_project();
    RP_REQUIRE(!no_project.has_value());
    RP_REQUIRE(no_project.error().code == ErrorCode::not_found);
    const auto toolchains = session.reload_toolchains();
    RP_REQUIRE(toolchains.has_value());
    RP_REQUIRE_EQ(toolchains->size(), std::size_t{1});

    const auto initial_catalog = session.toolchain_catalog();
    RP_REQUIRE(initial_catalog.has_value());
    RP_REQUIRE_EQ(initial_catalog->default_toolchain_id, std::string("mingw"));

#ifdef _WIN32
    std::filesystem::path lock_path = registry_path;
    lock_path += L".lock";
    HANDLE held_lock = CreateFileW(
        lock_path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    RP_REQUIRE(held_lock != INVALID_HANDLE_VALUE);
    ToolchainRegistration blocked_registration;
    blocked_registration.id = "blocked";
    blocked_registration.name = "Blocked";
    blocked_registration.root = std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT);
    const auto blocked = session.add_toolchain(std::move(blocked_registration));
    CloseHandle(held_lock);
    RP_REQUIRE(!blocked.has_value());
    RP_REQUIRE(blocked.error().code == ErrorCode::conflict);
#endif

    ToolchainRegistration registration;
    registration.id = "local";
    registration.name = "Local";
    registration.root = std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT);
    registration.source = ToolchainSource::user;
    registration.debug_arguments = {"-g1"};
    registration.trusted_include_directories = {root};
    RP_REQUIRE(session.add_toolchain(std::move(registration)).has_value());

    ToolchainUpdate update;
    update.id = "local";
    update.name = std::string("Local Updated");
    update.release_arguments = {"-O1"};
    RP_REQUIRE(session.update_toolchain(std::move(update)).has_value());
    RP_REQUIRE(session.select_default_toolchain("local").has_value());
    RP_REQUIRE(session.set_toolchain_enabled("mingw", false).has_value());
    RP_REQUIRE(session.set_toolchain_enabled("mingw", true).has_value());
    RP_REQUIRE(session.reprobe_toolchain("local").has_value());

    const auto updated_catalog = session.toolchain_catalog();
    RP_REQUIRE(updated_catalog.has_value());
    RP_REQUIRE_EQ(updated_catalog->toolchains.size(), std::size_t{2});
    RP_REQUIRE_EQ(updated_catalog->default_toolchain_id, std::string("local"));
    const auto local = std::find_if(
        updated_catalog->toolchains.begin(), updated_catalog->toolchains.end(),
        [](const auto& definition) { return definition.id == "local"; });
    RP_REQUIRE(local != updated_catalog->toolchains.end());
    RP_REQUIRE_EQ(local->name, std::string("Local Updated"));
    RP_REQUIRE_EQ(local->profiles[0].compiler_arguments.size(), std::size_t{1});
    RP_REQUIRE_EQ(local->profiles[0].compiler_arguments[0], std::string("-g1"));
    RP_REQUIRE_EQ(local->profiles[1].compiler_arguments.size(), std::size_t{1});
    RP_REQUIRE_EQ(local->profiles[1].compiler_arguments[0], std::string("-O1"));
    RP_REQUIRE_EQ(local->trusted_include_directories.size(), std::size_t{1});
    RP_REQUIRE_EQ(local->trusted_include_directories[0], root.lexically_normal());

    const auto protected_bundle = session.remove_toolchain("mingw");
    RP_REQUIRE(!protected_bundle.has_value());
    RP_REQUIRE(protected_bundle.error().code == ErrorCode::conflict);
    const auto empty_discovery = session.discover_toolchains(
        std::vector<std::filesystem::path>{root / "empty-bin"});
    RP_REQUIRE(empty_discovery.has_value());
    RP_REQUIRE_EQ(*empty_discovery, std::size_t{0});
    RP_REQUIRE(session.remove_toolchain("local").has_value());
    const auto restored_catalog = session.toolchain_catalog();
    RP_REQUIRE(restored_catalog.has_value());
    RP_REQUIRE_EQ(restored_catalog->default_toolchain_id, std::string("mingw"));

    const auto created = session.create_project(
        "console-c", "SessionProject", root / "project");
    RP_REQUIRE(created.has_value());
    const auto duplicate_project = session.create_project(
        "console-c", "SessionProject", root / "project");
    RP_REQUIRE(!duplicate_project.has_value());
    RP_REQUIRE(duplicate_project.error().code == ErrorCode::conflict);
    const auto invalid_project = session.create_project(
        "console-c", "invalid name", root / "invalid-project");
    RP_REQUIRE(!invalid_project.has_value());
    RP_REQUIRE(invalid_project.error().code == ErrorCode::invalid_argument);
    const std::filesystem::path project_file =
        created->root / "project.crystal.json";
    const auto inspected = session.inspect_project(project_file);
    RP_REQUIRE(inspected.has_value());
    RP_REQUIRE_EQ(inspected->name, std::string("SessionProject"));
    const auto opened = session.open_project(project_file);
    RP_REQUIRE(opened.has_value());
    RP_REQUIRE_EQ(opened->name, std::string("SessionProject"));
    RP_REQUIRE(session.current_project().has_value());

    const auto scheduled = session.build_current_project(
        "mingw",
        crystal::ide::BuildConfiguration::release,
        "session project build");
    RP_REQUIRE(scheduled.has_value());
    const auto status = session.tasks().wait(scheduled->id);
    RP_REQUIRE(status == TaskStatus::succeeded);
    const auto task_result = scheduled->task->result();
    RP_REQUIRE(task_result.has_value());
    RP_REQUIRE(task_result->success);

    TaskEvent completed;
    std::vector<TaskEvent> observed_events;
    RP_REQUIRE(wait_for_terminal_event(
        session.tasks(), scheduled->id, completed, observed_events));
    RP_REQUIRE(completed.status == TaskStatus::succeeded);
    RP_REQUIRE_EQ(completed.completed_units, std::size_t{1});
    RP_REQUIRE_EQ(completed.total_units, std::size_t{1});
    RP_REQUIRE_EQ(completed.rebuilt_units, std::size_t{1});
    const auto has_phase = [&observed_events](crystal::ide::TaskPhase phase) {
        return std::any_of(
            observed_events.begin(), observed_events.end(),
            [phase](const TaskEvent& event) { return event.phase == phase; });
    };
    RP_REQUIRE(has_phase(crystal::ide::TaskPhase::preparing));
    RP_REQUIRE(has_phase(crystal::ide::TaskPhase::compiling));
    RP_REQUIRE(has_phase(crystal::ide::TaskPhase::linking));
    RP_REQUIRE(has_phase(crystal::ide::TaskPhase::saving_state));
    const auto has_completed_progress = std::any_of(
        observed_events.begin(), observed_events.end(), [](const TaskEvent& event) {
            return event.total_units == 1U && event.completed_units == 1U
                && event.rebuilt_units == 1U;
        });
    RP_REQUIRE(has_completed_progress);

    const auto snapshots = session.tasks().tasks();
    RP_REQUIRE_EQ(snapshots.size(), std::size_t{1});
    RP_REQUIRE(snapshots[0].id == scheduled->id);
    RP_REQUIRE(snapshots[0].kind == TaskKind::project_build);
    RP_REQUIRE(snapshots[0].status == TaskStatus::succeeded);
    RP_REQUIRE_EQ(snapshots[0].label, std::string("session project build"));
    RP_REQUIRE_EQ(snapshots[0].completed_units, std::size_t{1});
    RP_REQUIRE_EQ(snapshots[0].total_units, std::size_t{1});
    RP_REQUIRE_EQ(snapshots[0].rebuilt_units, std::size_t{1});
#ifdef _WIN32
    const std::filesystem::path actual_project_lock = created->root / ".crystal-build.lock";
    HANDLE held_project_lock = CreateFileW(
        actual_project_lock.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    RP_REQUIRE(held_project_lock != INVALID_HANDLE_VALUE);
    const auto blocked_clean = session.clean_project(project_file);
    CloseHandle(held_project_lock);
    RP_REQUIRE(!blocked_clean.has_value());
    RP_REQUIRE(blocked_clean.error().code == ErrorCode::conflict);
#endif
    RP_REQUIRE(session.clean_project(project_file).has_value());
    RP_REQUIRE(!std::filesystem::exists(created->root / ".crystal-build"));

    TaskScheduler bounded(1);
    const std::filesystem::path slow_source = root / "slow.cpp";
    {
        std::ofstream output(slow_source);
        output << "int main() { return 0; }\n";
    }
    crystal::ide::BuildRequest slow_request;
    slow_request.source = slow_source;
    slow_request.output = root / "slow.exe";
    slow_request.compiler = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE);
    slow_request.timeout_milliseconds = 5U * 1000U;
    const auto first_slow = bounded.schedule_build(slow_request, "slow-1");
    const auto second_slow = bounded.schedule_build(slow_request, "slow-2");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto bounded_snapshots = bounded.tasks();
    RP_REQUIRE_EQ(bounded_snapshots.size(), std::size_t{2});
    RP_REQUIRE(bounded_snapshots[0].status == TaskStatus::running);
    RP_REQUIRE(bounded_snapshots[1].status == TaskStatus::pending);
    RP_REQUIRE_EQ(bounded.prune_finished(0), std::size_t{0});
    RP_REQUIRE_EQ(bounded.tasks().size(), std::size_t{2});
    RP_REQUIRE(bounded.cancel(second_slow.id));
    const auto pending_cancel_started = std::chrono::steady_clock::now();
    RP_REQUIRE(bounded.wait(second_slow.id) == TaskStatus::cancelled);
    const auto pending_cancel_elapsed =
        std::chrono::steady_clock::now() - pending_cancel_started;
    RP_REQUIRE(pending_cancel_elapsed < std::chrono::seconds(2));
    RP_REQUIRE(bounded.cancel(first_slow.id));
    RP_REQUIRE(bounded.wait(first_slow.id) == TaskStatus::cancelled);
    const auto bounded_events = bounded.drain_events();
    const auto second_running = std::any_of(
        bounded_events.begin(), bounded_events.end(),
        [&second_slow](const crystal::ide::TaskEvent& event) {
            return event.task_id == second_slow.id
                && event.status == TaskStatus::running;
        });
    const auto second_completed = std::any_of(
        bounded_events.begin(), bounded_events.end(),
        [&second_slow](const crystal::ide::TaskEvent& event) {
            return event.task_id == second_slow.id
                && event.phase == crystal::ide::TaskPhase::completed
                && event.status == TaskStatus::cancelled;
        });
    RP_REQUIRE(!second_running);
    RP_REQUIRE(second_completed);

    crystal::ide::TaskSubmission<crystal::ide::RunTask> abandoned_running;
    crystal::ide::TaskSubmission<crystal::ide::RunTask> abandoned_queued;
    std::chrono::steady_clock::time_point destroy_started;
    {
        TaskScheduler abandoned(1);
        abandoned_running = abandoned.schedule_run(
            crystal::ide::RunRequest{
                .executable = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE),
                .timeout_milliseconds = 5U * 1000U,
            },
            "destroy-running");
        abandoned_queued = abandoned.schedule_run(
            crystal::ide::RunRequest{
                .executable = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE),
                .timeout_milliseconds = 5U * 1000U,
            },
            "destroy-queued");
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        destroy_started = std::chrono::steady_clock::now();
    }
    RP_REQUIRE(
        std::chrono::steady_clock::now() - destroy_started
        < std::chrono::seconds(5));
    RP_REQUIRE(abandoned_running.task->status() == TaskStatus::cancelled);
    RP_REQUIRE(abandoned_queued.task->status() == TaskStatus::cancelled);

    TaskScheduler capped(1, 256, 4096, 1);
    const auto capped_running = capped.schedule_build(slow_request, "cap-running");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto capped_queued = capped.schedule_build(slow_request, "cap-queued");
    RP_REQUIRE_EQ(capped.pending_task_count(), std::size_t{1});
    RP_REQUIRE_EQ(capped.pending_task_limit(), std::size_t{1});
    const auto capped_rejected = capped.schedule_build(slow_request, "cap-rejected");
    RP_REQUIRE(capped.wait(capped_rejected.id) == TaskStatus::cancelled);
    RP_REQUIRE_EQ(capped.pending_task_count(), std::size_t{1});
    const auto capped_events = capped.drain_events();
    const auto rejected_event = std::find_if(
        capped_events.begin(), capped_events.end(),
        [&capped_rejected](const crystal::ide::TaskEvent& event) {
            return event.task_id == capped_rejected.id
                && event.phase == crystal::ide::TaskPhase::completed;
        });
    RP_REQUIRE(rejected_event != capped_events.end());
    RP_REQUIRE(rejected_event->status == TaskStatus::cancelled);
    RP_REQUIRE_EQ(
        rejected_event->message, std::string("pending task queue limit exceeded"));
    RP_REQUIRE(capped.cancel(capped_queued.id));
    RP_REQUIRE(capped.cancel(capped_running.id));
    RP_REQUIRE(capped.wait(capped_queued.id) == TaskStatus::cancelled);
    RP_REQUIRE(capped.wait(capped_running.id) == TaskStatus::cancelled);
    TaskScheduler minimum_queue(1, 2, 3, 0);
    RP_REQUIRE_EQ(minimum_queue.pending_task_limit(), std::size_t{1});

    TaskScheduler retained(1, 2, 3);
    std::vector<crystal::ide::TaskSubmission<crystal::ide::RunTask>> submissions;
    for (int index = 0; index < 5; ++index) {
        const auto submission = retained.schedule_run(
            crystal::ide::RunRequest{
                .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
                .arguments = {"-E", "echo", "task-history"},
                .timeout_milliseconds = 10U * 1000U,
            },
            "history-" + std::to_string(index));
        RP_REQUIRE(retained.wait(submission.id) == TaskStatus::succeeded);
        const auto retained_step_snapshots = retained.tasks();
        const std::size_t expected_history = std::min(
            static_cast<std::size_t>(index) + 1U, std::size_t{2});
        RP_REQUIRE_EQ(retained_step_snapshots.size(), expected_history);
        RP_REQUIRE(retained_step_snapshots.back().id == submission.id);
        RP_REQUIRE(retained_step_snapshots.back().status == TaskStatus::succeeded);
        submissions.push_back(submission);
    }
    const auto retained_snapshots = retained.tasks();
    RP_REQUIRE_EQ(retained_snapshots.size(), std::size_t{2});
    RP_REQUIRE(retained_snapshots[0].id == submissions[3].id);
    RP_REQUIRE(retained_snapshots[1].id == submissions[4].id);
    RP_REQUIRE(submissions[0].task->result().has_value());
    RP_REQUIRE_EQ(retained.dropped_events(), std::uint64_t{7});
    const auto retained_events = retained.drain_events();
    RP_REQUIRE_EQ(retained_events.size(), std::size_t{3});
    RP_REQUIRE(retained_events[0].task_id == submissions[3].id);
    RP_REQUIRE(retained_events[0].phase == crystal::ide::TaskPhase::completed);
    RP_REQUIRE(retained_events[1].task_id == submissions[4].id);
    RP_REQUIRE(retained_events[1].phase == crystal::ide::TaskPhase::running);
    RP_REQUIRE(retained_events[2].task_id == submissions[4].id);
    RP_REQUIRE(retained_events[2].phase == crystal::ide::TaskPhase::completed);
    RP_REQUIRE(retained.drain_events().empty());
    RP_REQUIRE_EQ(retained.dropped_events(), std::uint64_t{7});
    RP_REQUIRE_EQ(retained.prune_finished(1), std::size_t{1});
    const auto pruned_once = retained.tasks();
    RP_REQUIRE_EQ(pruned_once.size(), std::size_t{1});
    RP_REQUIRE(pruned_once[0].id == submissions[4].id);
    RP_REQUIRE_EQ(retained.prune_finished(0), std::size_t{1});
    RP_REQUIRE(retained.tasks().empty());
    RP_REQUIRE(retained.wait(submissions[0].id) == TaskStatus::failed);
    RP_REQUIRE(!retained.cancel(submissions[0].id));

    TaskScheduler minimums(1, 0, 0);
    const auto minimum_first = minimums.schedule_run(
        crystal::ide::RunRequest{
            .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
            .arguments = {"-E", "echo", "task-minimum-first"},
            .timeout_milliseconds = 10U * 1000U,
        },
        "minimum-first");
    RP_REQUIRE(minimums.wait(minimum_first.id) == TaskStatus::succeeded);
    RP_REQUIRE_EQ(minimums.tasks().size(), std::size_t{1});
    RP_REQUIRE_EQ(minimums.dropped_events(), std::uint64_t{1});
    const auto minimum_events = minimums.drain_events();
    RP_REQUIRE_EQ(minimum_events.size(), std::size_t{1});
    RP_REQUIRE(minimum_events[0].task_id == minimum_first.id);
    RP_REQUIRE(minimum_events[0].phase == crystal::ide::TaskPhase::completed);
    const auto minimum_second = minimums.schedule_run(
        crystal::ide::RunRequest{
            .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
            .arguments = {"-E", "echo", "task-minimum-second"},
            .timeout_milliseconds = 10U * 1000U,
        },
        "minimum-second");
    RP_REQUIRE(minimums.wait(minimum_second.id) == TaskStatus::succeeded);
    const auto minimum_snapshots = minimums.tasks();
    RP_REQUIRE_EQ(minimum_snapshots.size(), std::size_t{1});
    RP_REQUIRE(minimum_snapshots[0].id == minimum_second.id);
    RP_REQUIRE_EQ(minimums.dropped_events(), std::uint64_t{2});
    RP_REQUIRE_EQ(minimums.drain_events().size(), std::size_t{1});

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
