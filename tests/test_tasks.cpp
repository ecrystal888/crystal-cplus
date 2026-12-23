#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/task_scheduler.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

using crystal::ide::BuildConfiguration;
using crystal::ide::BuildRequest;
using crystal::ide::BuildTask;
using crystal::ide::BuildTaskStatus;
using crystal::ide::CompileAndRunRequest;
using crystal::ide::CompileAndRunService;
using crystal::ide::CompileAndRunTask;
using crystal::ide::ErrorCode;
using crystal::ide::ProcessTerminationReason;
using crystal::ide::RunRequest;
using crystal::ide::RunTask;
using crystal::ide::TaskKind;
using crystal::ide::TaskScheduler;
using crystal::ide::TaskStatus;

namespace {

std::filesystem::path make_directory() {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path directory =
        std::filesystem::temp_directory_path() / (L"crystal-task-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(directory);
    return directory;
}

void write_file(const std::filesystem::path& path, const std::string& content) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << content;
    RP_REQUIRE(output.good());
}

}  // namespace

RP_TEST("task") {
    const std::filesystem::path directory = make_directory();
    const std::filesystem::path compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);

    const std::filesystem::path source = directory / "hello.cpp";
    const std::filesystem::path executable = directory / "hello.exe";
    write_file(
        source,
        "#include <iostream>\n"
        "int main() { std::cout << \"async build output\"; return 0; }\n");
    BuildRequest build_request;
    build_request.source = source;
    build_request.output = executable;
    build_request.compiler = compiler;
    build_request.configuration = BuildConfiguration::release;

    BuildTask build_task(build_request);
    RP_REQUIRE(build_task.status() == BuildTaskStatus::pending);
    RP_REQUIRE(build_task.start());
    const auto build_result = build_task.wait();
    RP_REQUIRE(build_task.status() == BuildTaskStatus::succeeded);
    RP_REQUIRE(build_result.success);

    RunTask run_task(RunRequest{.executable = executable});
    RP_REQUIRE(run_task.status() == TaskStatus::pending);
    RP_REQUIRE(run_task.start());
    const auto run_result = run_task.wait();
    RP_REQUIRE(run_task.status() == TaskStatus::succeeded);
    RP_REQUIRE(run_result.started);
    RP_REQUIRE_EQ(run_result.exit_code, 0);
    RP_REQUIRE_EQ(run_result.standard_output, std::string("async build output"));

    TaskScheduler run_scheduler(1);
    const auto scheduled_run =
        run_scheduler.schedule_run(RunRequest{.executable = executable}, "scheduled run");
    RP_REQUIRE(run_scheduler.wait(scheduled_run.id) == TaskStatus::succeeded);
    const auto scheduled_run_result = scheduled_run.task->result();
    RP_REQUIRE(scheduled_run_result.has_value());
    RP_REQUIRE_EQ(
        scheduled_run_result->standard_output,
        std::string("async build output"));
    const auto run_snapshots = run_scheduler.tasks();
    RP_REQUIRE_EQ(run_snapshots.size(), std::size_t{1});
    RP_REQUIRE(run_snapshots[0].kind == TaskKind::run);
    RP_REQUIRE_EQ(run_snapshots[0].status, TaskStatus::succeeded);

    const std::filesystem::path atomic_output = directory / "atomic.exe";
    const std::filesystem::path side_effect = directory / "side-effect.txt";
    write_file(
        source,
        "#include <fstream>\n"
        "int main() { std::ofstream out(\"side-effect.txt\"); out << \"executed\"; }\n");
    CompileAndRunRequest atomic_request;
    atomic_request.build = build_request;
    atomic_request.build.output = atomic_output;
    atomic_request.run.working_directory = directory;
    CompileAndRunTask compile_run_task(atomic_request);
    RP_REQUIRE(compile_run_task.start());
    const auto first_operation = compile_run_task.wait();
    RP_REQUIRE(first_operation.success);
    RP_REQUIRE(first_operation.run.has_value());
    RP_REQUIRE(std::filesystem::is_regular_file(side_effect));
    std::filesystem::remove(side_effect);

    write_file(source, "int main() { int value = 1 return value; }\n");
    const auto failed_operation = CompileAndRunService::run(atomic_request);
    RP_REQUIRE(!failed_operation.success);
    RP_REQUIRE(failed_operation.error_code == ErrorCode::build_failed);
    RP_REQUIRE(!failed_operation.run.has_value());
    RP_REQUIRE(!std::filesystem::exists(side_effect));

    write_file(source, "int main() { return 9; }\n");
    CompileAndRunRequest nonzero_request = atomic_request;
    nonzero_request.build.source = source;
    nonzero_request.build.output = directory / "nonzero.exe";
    const auto nonzero_operation = CompileAndRunService::run(nonzero_request);
    RP_REQUIRE(!nonzero_operation.success);
    RP_REQUIRE(nonzero_operation.error_code == ErrorCode::execution_failed);
    RP_REQUIRE(nonzero_operation.run.has_value());
    RP_REQUIRE_EQ(nonzero_operation.run->exit_code, 9);

    BuildRequest slow_request = build_request;
    slow_request.output = directory / "slow.exe";
    slow_request.compiler = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE);
    slow_request.timeout_milliseconds = 60U * 1000U;
    BuildTask slow_task(slow_request);
    RP_REQUIRE(slow_task.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto build_cancel_started = std::chrono::steady_clock::now();
    slow_task.cancel();
    const auto slow_result = slow_task.wait();
    const auto build_cancel_elapsed = std::chrono::steady_clock::now() - build_cancel_started;
    RP_REQUIRE(slow_task.status() == BuildTaskStatus::cancelled);
    RP_REQUIRE(slow_result.error_code == ErrorCode::cancelled);
    RP_REQUIRE(
        slow_result.process.termination_reason == ProcessTerminationReason::cancelled);
    RP_REQUIRE(build_cancel_elapsed < std::chrono::seconds(2));

    RunTask cancelled_program(RunRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_SLOW_PROBE),
        .timeout_milliseconds = 60U * 1000U,
    });
    RP_REQUIRE(cancelled_program.start());
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const auto run_task_cancel_started = std::chrono::steady_clock::now();
    cancelled_program.cancel();
    const auto cancelled_program_result = cancelled_program.wait();
    const auto run_task_cancel_elapsed =
        std::chrono::steady_clock::now() - run_task_cancel_started;
    RP_REQUIRE(cancelled_program.status() == TaskStatus::cancelled);
    RP_REQUIRE(
        cancelled_program_result.termination_reason == ProcessTerminationReason::cancelled);
    RP_REQUIRE(run_task_cancel_elapsed < std::chrono::seconds(2));

    const std::filesystem::path sleeping_source = directory / "sleeping.cpp";
    const std::filesystem::path sleeping_output = directory / "sleeping.exe";
    write_file(
        sleeping_source,
        "#include <iostream>\n"
        "#include <windows.h>\n"
        "int main() { std::cout << \"RUNNING\\n\" << std::flush; Sleep(30000); return 0; }\n");
    std::mutex callback_mutex;
    std::condition_variable callback_condition;
    bool program_running = false;
    CompileAndRunRequest cancelled_run_request;
    cancelled_run_request.build = build_request;
    cancelled_run_request.build.source = sleeping_source;
    cancelled_run_request.build.output = sleeping_output;
    cancelled_run_request.run.on_standard_output =
        [&callback_mutex, &callback_condition, &program_running](std::string_view output) {
            if (output.find("RUNNING") == std::string_view::npos) {
                return;
            }
            {
                const std::lock_guard lock(callback_mutex);
                program_running = true;
            }
            callback_condition.notify_all();
        };
    CompileAndRunTask cancelled_run(cancelled_run_request);
    RP_REQUIRE(cancelled_run.start());
    {
        std::unique_lock lock(callback_mutex);
        RP_REQUIRE(callback_condition.wait_for(
            lock, std::chrono::seconds(15), [&program_running]() {
                return program_running;
            }));
    }
    const auto run_cancel_started = std::chrono::steady_clock::now();
    cancelled_run.cancel();
    const auto cancelled_operation = cancelled_run.wait();
    const auto run_cancel_elapsed = std::chrono::steady_clock::now() - run_cancel_started;
    RP_REQUIRE(cancelled_run.status() == BuildTaskStatus::cancelled);
    RP_REQUIRE(cancelled_operation.run.has_value());
    RP_REQUIRE(
        cancelled_operation.run->termination_reason == ProcessTerminationReason::cancelled);
    RP_REQUIRE(run_cancel_elapsed < std::chrono::seconds(2));

    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
}
