#pragma once

#include "crystal/ide/diagnostic.hpp"
#include "crystal/ide/error.hpp"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace crystal::ide {

using DebugSessionId = std::uint64_t;
using DebugBreakpointId = std::uint64_t;

enum class DebugSessionState {
    stopped,
    running,
    exited,
};

enum class DebugStopReason {
    breakpoint,
    step,
    pause_request,
    signal,
    exception,
    exited,
    launch_failed,
};

enum class DebugStepKind {
    over,
    into,
    out,
};

enum class DebugOutputStream {
    standard_output,
    standard_error,
};

struct DebugLaunchCommand {
    std::filesystem::path executable;
    // An adapter may reject line-break characters instead of transforming
    // them when its command transport cannot represent them safely.
    std::vector<std::string> arguments;
    std::filesystem::path working_directory;
    std::vector<std::filesystem::path> source_search_paths;
    // Regular files are copied beside the staged executable. Names must be
    // unique and directories are not accepted.
    std::vector<std::filesystem::path> runtime_files;
    std::string standard_input;
    bool stop_at_entry{true};
    std::uint32_t timeout_milliseconds{30U * 1000U};
};

struct DebugFrame {
    std::uint64_t level{0};
    std::string function_name;
    std::filesystem::path source_file;
    std::optional<std::uint32_t> source_line;
    std::optional<std::uint64_t> address;
};

struct DebugVariable {
    std::string name;
    std::string type;
    std::string value;
};

struct DebugBreakpoint {
    DebugBreakpointId id{0};
    std::filesystem::path source_file;
    std::uint32_t source_line{0};
    bool enabled{true};
};

struct DebugStopEvent {
    DebugStopReason reason{DebugStopReason::exited};
    std::string description;
    std::optional<DebugBreakpointId> breakpoint_id;
    std::optional<DebugFrame> frame;
};

struct DebugOutputEvent {
    DebugOutputStream stream{DebugOutputStream::standard_output};
    std::string text;
};

struct DebugSessionSnapshot {
    DebugSessionId session_id{0};
    DebugSessionState state{DebugSessionState::stopped};
    std::optional<int> exit_code;
    std::optional<DebugStopEvent> stop;
};

struct DebugEvent {
    enum class Kind {
        started,
        stopped,
        output,
        exited,
        failed,
    };

    DebugSessionId session_id{0};
    Kind kind{Kind::started};
    std::optional<DebugStopEvent> stop;
    std::optional<DebugOutputEvent> output;
    std::optional<Error> error;
};

// GDB/MI adapter boundary injected by the composition root. Event polling is
// non-blocking and UI-thread friendly. Launch and debugger control commands may
// block on the adapter/process and must run on a GUI worker thread. Adapter
// implementations must not hold an event-polling lock while waiting on GDB.
class DebugPort {
public:
    virtual ~DebugPort() = default;

    [[nodiscard]] virtual Result<DebugSessionId> launch(
        DebugLaunchCommand command) = 0;

    [[nodiscard]] virtual Result<DebugBreakpoint> set_breakpoint(
        DebugSessionId session_id,
        std::filesystem::path source_file,
        std::uint32_t source_line,
        bool enabled = true) = 0;
    [[nodiscard]] virtual Status remove_breakpoint(
        DebugSessionId session_id,
        DebugBreakpointId breakpoint_id) = 0;
    [[nodiscard]] virtual Result<std::vector<DebugBreakpoint>> breakpoints(
        DebugSessionId session_id) = 0;

    [[nodiscard]] virtual Status resume(DebugSessionId session_id) = 0;
    [[nodiscard]] virtual Status step(
        DebugSessionId session_id,
        DebugStepKind kind) = 0;
    [[nodiscard]] virtual Status pause(DebugSessionId session_id) = 0;
    [[nodiscard]] virtual Status stop(DebugSessionId session_id) = 0;

    [[nodiscard]] virtual Result<std::vector<DebugFrame>> frames(
        DebugSessionId session_id) = 0;
    [[nodiscard]] virtual Result<std::vector<DebugVariable>> variables(
        DebugSessionId session_id,
        std::uint64_t frame_level) = 0;
    [[nodiscard]] virtual Result<std::string> evaluate(
        DebugSessionId session_id,
        std::uint64_t frame_level,
        std::string expression) = 0;

    [[nodiscard]] virtual std::optional<DebugSessionSnapshot> snapshot(
        DebugSessionId session_id) = 0;
    [[nodiscard]] virtual std::vector<DebugEvent> drain_events() = 0;
    [[nodiscard]] virtual std::uint64_t dropped_events() const = 0;
};

}  // namespace crystal::ide
