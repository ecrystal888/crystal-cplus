#include "test.hpp"

#include "crystal/ide/compiler.hpp"
#include "crystal/ide/gdb_debug_runtime.hpp"
#include "gdb_mi_parser.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

using crystal::ide::BuildConfiguration;
using crystal::ide::BuildRequest;
using crystal::ide::CompilerService;
using crystal::ide::DebugBreakpoint;
using crystal::ide::DebugEvent;
using crystal::ide::DebugFrame;
using crystal::ide::DebugLaunchCommand;
using crystal::ide::DebugOutputEvent;
using crystal::ide::DebugPort;
using crystal::ide::DebugSessionState;
using crystal::ide::DebugStepKind;
using crystal::ide::DebugStopEvent;
using crystal::ide::DebugStopReason;
using crystal::ide::DebugVariable;
using crystal::ide::ErrorCode;
using crystal::ide::GdbDebugOptions;
using crystal::ide::Result;
using crystal::ide::Status;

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

void write_text(const std::filesystem::path& path, const std::string& text) {
    std::ofstream output(path, std::ios::binary);
    output << text;
    RP_REQUIRE(output.good());
}

DebugEvent wait_for_event(
    DebugPort& debug,
    crystal::ide::DebugSessionId session_id,
    DebugEvent::Kind kind) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(20);
    while (std::chrono::steady_clock::now() < deadline) {
        for (DebugEvent& event : debug.drain_events()) {
            if (event.session_id == session_id && event.kind == kind) {
                return std::move(event);
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    throw std::runtime_error("debug event timeout");
}

}  // namespace

RP_TEST("debug") {
    std::cerr << "debug: start\n";
    const auto malformed_item = crystal::ide::detail::parse_mi_record(
        R"(7^done,stack=[frame={level="0"},])");
    RP_REQUIRE(!malformed_item.valid);
    const auto truncated_item = crystal::ide::detail::parse_mi_record(
        R"(8^done,stack=[frame={level="0"})");
    RP_REQUIRE(!truncated_item.valid);

    const auto parsed_stack = crystal::ide::detail::parse_mi_record(
        "10^done,stack=[frame={level=\"0\",func=\"main\",file=\"main.cpp\","
        "line=\"6\"},frame={level=\"1\",func=\"caller\",file=\"other.cpp\","
        "line=\"12\"}]");
    const auto* stack = parsed_stack.value.field("stack");
    RP_REQUIRE(stack != nullptr);
    RP_REQUIRE(stack->kind == crystal::ide::detail::MiValue::Kind::list);
    RP_REQUIRE_EQ(stack->items.size(), std::size_t{2});
    const auto* first_function = stack->items.front().field("func");
    const auto* second_file = stack->items.back().field("file");
    RP_REQUIRE(first_function != nullptr);
    RP_REQUIRE(second_file != nullptr);
    RP_REQUIRE_EQ(first_function->string_value(), std::string("main"));
    RP_REQUIRE_EQ(second_file->string_value(), std::string("other.cpp"));

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path root =
        std::filesystem::temp_directory_path()
        / ("crystal-debug-test-" + std::to_string(stamp));
    const std::filesystem::path source_directory = root / L"中文 调试";
    std::filesystem::create_directories(source_directory);

#ifdef _WIN32
    const ScopedEnvironmentVariable original_temp(L"TEMP");
    const ScopedEnvironmentVariable original_tmp(L"TMP");
    RP_REQUIRE(SetEnvironmentVariableW(L"TEMP", source_directory.c_str()) != 0);
    RP_REQUIRE(SetEnvironmentVariableW(L"TMP", source_directory.c_str()) != 0);
#endif

    const std::filesystem::path source = source_directory / L"调试 目标.cpp";
    const std::filesystem::path runtime_file = source_directory / "runtime.txt";
    const std::filesystem::path executable = source_directory / "debug-target.exe";
    write_text(runtime_file, "17\n");
    write_text(
        source,
        "#include <cstdlib>\n"
        "#include <filesystem>\n"
        "#include <fstream>\n"
        "#include <iostream>\n"
        "#include <string>\n"
        "int CrystalFrame(int value) {\n"
        "    int doubled = value * 2;\n"
        "    return doubled;\n"
        "}\n"
        "int main(int argc, char** argv) {\n"
        "    if (argc != 2 || std::string(argv[1]) != \"probe argument\") return 7;\n"
        "    const char* environment_path = std::getenv(\"PATH\");\n"
        "    if (environment_path == nullptr || "
        "std::string(environment_path).find(\"System32\") == "
        "std::string::npos) return 10;\n"
        "    int value = 0;\n"
        "    int sidecar = 0;\n"
        "    if (!(std::cin >> value)) return 8;\n"
        "    const auto resource_path = "
        "std::filesystem::path(argv[0]).parent_path() "
        "        / \"runtime.txt\";\n"
        "    if (!(std::ifstream(resource_path) >> sidecar)) return 9;\n"
        "    return CrystalFrame(value) == 42 && sidecar == 17 ? 0 : 1;\n"
        "}\n");

    BuildRequest build;
    build.source = source;
    build.output = executable;
    build.compiler = std::filesystem::path(CRYSTAL_TEST_CXX_COMPILER);
    build.configuration = BuildConfiguration::debug;
    build.timeout_milliseconds = 30U * 1000U;
    const auto compiled = CompilerService::build(build);
    std::cerr << "debug: compiled " << compiled.success << "\n";
    RP_REQUIRE(compiled.success);
    RP_REQUIRE(std::filesystem::is_regular_file(executable));

    GdbDebugOptions options;
    options.gdb_executable = std::filesystem::path(CRYSTAL_TEST_GDB);
    options.event_queue_limit = 128;
    options.event_queue_byte_limit = 1;
    options.session_history_limit = 1;
    auto debug = crystal::ide::create_gdb_debug_port(options);
    std::cerr << "debug: port\n";
    RP_REQUIRE(debug != nullptr);

    DebugLaunchCommand launch;
    launch.executable = executable;
    launch.arguments.push_back("probe argument");
    launch.working_directory = root;
    launch.source_search_paths.push_back(source_directory);
    launch.runtime_files.push_back(runtime_file);
    launch.standard_input = "21\n";
    launch.stop_at_entry = true;
    launch.timeout_milliseconds = 30U * 1000U;
    const auto session = debug->launch(launch);
    std::cerr << "debug: launched " << session.has_value() << "\n";
    if (!session) {
        std::cerr << "debug: launch error "
                  << static_cast<int>(session.error().code) << ": "
                  << session.error().message << '\n';
    }
    RP_REQUIRE(session.has_value());

    const auto initial_snapshot = debug->snapshot(*session);
    std::cerr << "debug: snapshot " << initial_snapshot.has_value() << "\n";
    RP_REQUIRE(initial_snapshot.has_value());
    RP_REQUIRE_EQ(initial_snapshot->session_id, *session);
    RP_REQUIRE(initial_snapshot->state == DebugSessionState::stopped);
    const DebugEvent entry_stop =
        wait_for_event(*debug, *session, DebugEvent::Kind::stopped);
    RP_REQUIRE(entry_stop.stop.has_value());
    RP_REQUIRE(entry_stop.stop->reason == DebugStopReason::breakpoint);
    const auto initial_frames = debug->frames(*session);
    std::cerr << "debug: initial frames " << initial_frames.has_value() << "\n";
    RP_REQUIRE(initial_frames.has_value());
    RP_REQUIRE(!initial_frames->empty());
    RP_REQUIRE(initial_frames->front().function_name == "main");

    const auto breakpoint = debug->set_breakpoint(*session, source, 7, true);
    std::cerr << "debug: breakpoint " << breakpoint.has_value() << "\n";
    RP_REQUIRE(breakpoint.has_value());
    RP_REQUIRE(breakpoint->id != 0);
    const auto listed = debug->breakpoints(*session);
    RP_REQUIRE(listed.has_value());
    RP_REQUIRE_EQ(listed->size(), std::size_t{1});
    RP_REQUIRE_EQ(listed->front().source_file.filename().string(), std::string("调试 目标.cpp"));

    RP_REQUIRE(debug->resume(*session).has_value());
    std::cerr << "debug: resumed\n";
    const DebugEvent break_stop = wait_for_event(*debug, *session, DebugEvent::Kind::stopped);
    std::cerr << "debug: break stop\n";
    RP_REQUIRE(break_stop.stop.has_value());
    RP_REQUIRE(break_stop.stop->reason == DebugStopReason::breakpoint);
    RP_REQUIRE(break_stop.stop->breakpoint_id.has_value());
    RP_REQUIRE_EQ(*break_stop.stop->breakpoint_id, breakpoint->id);

    const auto frames = debug->frames(*session);
    RP_REQUIRE(frames.has_value());
    RP_REQUIRE(!frames->empty());
    RP_REQUIRE(!frames->front().function_name.empty());
    RP_REQUIRE(frames->front().function_name == "CrystalFrame");
    RP_REQUIRE_EQ(
        frames->front().source_file.filename().string(), std::string("调试 目标.cpp"));
    RP_REQUIRE(frames->front().source_line.has_value());
    RP_REQUIRE(*frames->front().source_line >= 7);

    const auto variables = debug->variables(*session, 0);
    RP_REQUIRE(variables.has_value());
    bool found_value = false;
    for (const DebugVariable& variable : *variables) {
        if (variable.name == "value") {
            found_value = true;
            RP_REQUIRE_EQ(variable.value, std::string("21"));
        }
    }
    RP_REQUIRE(found_value);

    const auto evaluated = debug->evaluate(*session, 0, "value * 2");
    RP_REQUIRE(evaluated.has_value());
    RP_REQUIRE_EQ(*evaluated, std::string("42"));

    RP_REQUIRE(debug->remove_breakpoint(*session, breakpoint->id).has_value());
    const auto listed_after = debug->breakpoints(*session);
    RP_REQUIRE(listed_after.has_value());
    RP_REQUIRE(listed_after->empty());

    RP_REQUIRE(debug->step(*session, DebugStepKind::over).has_value());
    const DebugEvent step_stop = wait_for_event(*debug, *session, DebugEvent::Kind::stopped);
    RP_REQUIRE(step_stop.stop.has_value());
    RP_REQUIRE(step_stop.stop->reason == DebugStopReason::step);

    RP_REQUIRE(debug->resume(*session).has_value());
    const DebugEvent exit_event = wait_for_event(*debug, *session, DebugEvent::Kind::exited);
    RP_REQUIRE(exit_event.stop.has_value());
    RP_REQUIRE(exit_event.stop->reason == DebugStopReason::exited);
    const auto exit_snapshot = debug->snapshot(*session);
    RP_REQUIRE(exit_snapshot.has_value());
    RP_REQUIRE(exit_snapshot->state == DebugSessionState::exited);
    RP_REQUIRE(exit_snapshot->exit_code.has_value());
    RP_REQUIRE_EQ(*exit_snapshot->exit_code, 0);
    Status first_stop{};
    Status second_stop{};
    std::thread first_stopper([&] { first_stop = debug->stop(*session); });
    std::thread second_stopper([&] { second_stop = debug->stop(*session); });
    first_stopper.join();
    second_stopper.join();
    RP_REQUIRE(first_stop.has_value());
    RP_REQUIRE(second_stop.has_value());
    RP_REQUIRE(debug->dropped_events() > 0U);

    auto invalid_launch = launch;
    invalid_launch.arguments.push_back("line one\nline two");
    const auto invalid_launch_result = debug->launch(std::move(invalid_launch));
    RP_REQUIRE(!invalid_launch_result.has_value());
    RP_REQUIRE(invalid_launch_result.error().code == ErrorCode::invalid_argument);
    RP_REQUIRE(!debug->snapshot(*session).has_value());

    auto timed_launch = launch;
    timed_launch.timeout_milliseconds = 1U;
    const auto timed_launch_result = debug->launch(std::move(timed_launch));
    RP_REQUIRE(!timed_launch_result.has_value());
    RP_REQUIRE(timed_launch_result.error().code == ErrorCode::process_timeout);

    const auto unknown_frames = debug->frames(999999U);
    RP_REQUIRE(!unknown_frames.has_value());
    RP_REQUIRE(unknown_frames.error().code == ErrorCode::not_found);

    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
}
