#include "crystal/ide/gdb_debug_runtime.hpp"

#include "gdb_mi_parser.hpp"
#include "crystal/ide/process.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace crystal::ide {

namespace {

using detail::MiRecord;
using detail::MiValue;

std::string path_to_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    std::string result;
    result.reserve(value.size());
    for (const char8_t character : value) {
        result.push_back(static_cast<char>(character));
    }
    return result;
}

std::filesystem::path path_from_utf8(std::string_view value) {
    std::u8string bytes;
    bytes.reserve(value.size());
    for (const char character : value) {
        bytes.push_back(static_cast<char8_t>(character));
    }
    return std::filesystem::path(bytes);
}

std::string path_for_gdb(const std::filesystem::path& path) {
    std::string value = path_to_utf8(path);
    std::replace(value.begin(), value.end(), '\\', '/');
    return value;
}

bool is_ascii(std::string_view value) noexcept {
    return std::all_of(value.begin(), value.end(), [](char character) {
        return static_cast<unsigned char>(character) < 0x80U;
    });
}

std::optional<std::uint64_t> parse_unsigned(std::string_view text, int base = 10) {
    if (base == 16 && text.starts_with("0x")) {
        text.remove_prefix(2);
    }
    std::uint64_t value = 0;
    const auto [end, error] = std::from_chars(
        text.data(), text.data() + text.size(), value, base);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::optional<int> parse_signed(std::string_view text) {
    int value = 0;
    const auto [end, error] = std::from_chars(
        text.data(), text.data() + text.size(), value, 10);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::string field_text(const MiValue& value, std::string_view name) {
    const MiValue* field = value.field(name);
    return field == nullptr ? std::string{} : field->string_value();
}

DebugFrame parse_frame(const MiValue& value) {
    DebugFrame frame;
    if (const auto level = parse_unsigned(field_text(value, "level"))) {
        frame.level = *level;
    }
    frame.function_name = field_text(value, "func");
    std::string source = field_text(value, "fullname");
    if (source.empty()) {
        source = field_text(value, "file");
    }
    if (!source.empty()) {
        frame.source_file = path_from_utf8(source);
    }
    if (const auto line = parse_unsigned(field_text(value, "line"))) {
        if (*line <= static_cast<std::uint64_t>(UINT32_MAX)) {
            frame.source_line = static_cast<std::uint32_t>(*line);
        }
    }
    if (const auto address = parse_unsigned(field_text(value, "addr"), 16)) {
        frame.address = *address;
    }
    return frame;
}

std::string quote_argument(std::string_view value) {
    return detail::mi_quote(value);
}

std::string gdb_cli_quote(std::string_view value) {
    std::string quoted;
    quoted.reserve(value.size() + 2);
    quoted.push_back('"');
    for (const char character : value) {
        if (character == '\\' || character == '"') {
            quoted.push_back('\\');
        }
        quoted.push_back(character);
    }
    quoted.push_back('"');
    return quoted;
}

enum class BoundedCopyResult {
    success,
    io_error,
    too_large,
};

BoundedCopyResult copy_file_bounded(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::uintmax_t limit,
    std::string& error,
    std::uintmax_t* copied_bytes = nullptr) {
    std::ifstream input(source, std::ios::binary);
    std::ofstream output(
        destination,
        std::ios::binary | std::ios::trunc);
    if (!input || !output) {
        error = "cannot open staged file";
        return BoundedCopyResult::io_error;
    }

    std::array<char, 64U * 1024U> buffer{};
    std::uintmax_t total = 0;
    while (input) {
        input.read(
            buffer.data(),
            static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) {
            break;
        }
        const auto bytes = static_cast<std::uintmax_t>(count);
        if (total > limit || bytes > limit - total) {
            error = "staged file exceeds its configured size limit";
            return BoundedCopyResult::too_large;
        }
        output.write(buffer.data(), count);
        if (!output) {
            error = "cannot write staged file";
            return BoundedCopyResult::io_error;
        }
        total += bytes;
    }
    if (!input.eof()) {
        error = "cannot read source file while staging";
        return BoundedCopyResult::io_error;
    }
    output.close();
    if (!output) {
        error = "cannot close staged file";
        return BoundedCopyResult::io_error;
    }
    if (copied_bytes != nullptr) {
        *copied_bytes = total;
    }
    return BoundedCopyResult::success;
}

std::chrono::milliseconds bounded_timeout(std::uint32_t milliseconds) {
    if (milliseconds == 0) {
        return std::chrono::seconds(30);
    }
    return std::chrono::milliseconds(milliseconds);
}

DebugEvent make_event(DebugSessionId session_id, DebugEvent::Kind kind) {
    DebugEvent event;
    event.session_id = session_id;
    event.kind = kind;
    return event;
}

DebugEvent make_output_event(
    DebugSessionId session_id,
    DebugOutputStream stream,
    std::string text) {
    DebugEvent event = make_event(session_id, DebugEvent::Kind::output);
    event.output = DebugOutputEvent{
        .stream = stream,
        .text = std::move(text),
    };
    return event;
}

class GdbSession final {
public:
    static constexpr std::size_t max_mi_record_bytes = 1024U * 1024U;
    static constexpr std::size_t max_staged_executable_bytes =
        512U * 1024U * 1024U;
    static constexpr std::size_t max_runtime_files_bytes = 256U * 1024U * 1024U;
    static constexpr std::size_t max_standard_input_bytes = 16U * 1024U * 1024U;
    static constexpr std::size_t max_argument_bytes = 24U * 1024U;

    GdbSession(DebugSessionId id, const GdbDebugOptions& options)
        : id_(id),
          gdb_executable_(options.gdb_executable),
          event_queue_limit_(std::max<std::size_t>(1, options.event_queue_limit)),
          event_queue_byte_limit_(std::max<std::size_t>(
              1,
              options.event_queue_byte_limit)) {
        snapshot_.session_id = id_;
    }

    ~GdbSession() {
        static_cast<void>(process_.terminate());
        cleanup_staging();
    }

    [[nodiscard]] Result<DebugSessionId> launch(const DebugLaunchCommand& command) {
        if (launched_) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "GDB session is already launched",
            });
        }
        if (gdb_executable_.empty() || !gdb_executable_.is_absolute()) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "GDB executable must be an absolute path",
            });
        }
        std::error_code filesystem_error;
        if (!std::filesystem::is_regular_file(gdb_executable_, filesystem_error)) {
            return std::unexpected(Error{
                ErrorCode::not_found,
                "GDB executable does not exist: " + gdb_executable_.string(),
            });
        }
        if (!std::filesystem::is_regular_file(command.executable, filesystem_error)) {
            return std::unexpected(Error{
                ErrorCode::not_found,
                "debug executable does not exist: " + command.executable.string(),
            });
        }
        timeout_ = bounded_timeout(command.timeout_milliseconds);

        if (command.standard_input.size() > max_standard_input_bytes) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "debug standard input exceeds the 16 MiB limit",
            });
        }
        std::size_t argument_bytes = 0;
        for (const std::string& argument : command.arguments) {
            if (argument.find_first_of("\r\n") != std::string::npos) {
                return std::unexpected(Error{
                    ErrorCode::invalid_argument,
                    "debug arguments cannot contain line breaks",
                });
            }
            const std::size_t quoted_size = gdb_cli_quote(argument).size() + 1;
            if (quoted_size > max_argument_bytes - argument_bytes) {
                return std::unexpected(Error{
                    ErrorCode::invalid_argument,
                    "debug arguments exceed the 24 KiB command-line limit",
                });
            }
            argument_bytes += quoted_size;
        }
        for (const std::filesystem::path& source_path : command.source_search_paths) {
            if (source_path.empty() || !source_path.is_absolute()
                || !std::filesystem::is_directory(source_path, filesystem_error)) {
                return std::unexpected(Error{
                    ErrorCode::invalid_argument,
                    "debug source search paths must be existing absolute directories",
                });
            }
        }
        const Status staged = stage_executable(command);
        if (!staged) {
            return std::unexpected(staged.error());
        }
        const Status started = process_.start(InteractiveProcessRequest{
            .executable = gdb_executable_,
            .arguments = {"--interpreter=mi2", "--nx", "--quiet"},
            .working_directory = {},
        });
        if (!started) {
            cleanup_staging();
            return std::unexpected(started.error());
        }
        launched_ = true;

        const auto launch_deadline = std::chrono::steady_clock::now() + timeout_;

        const auto fail_setup = [this](Error error) -> Result<DebugSessionId> {
            static_cast<void>(stop_process());
            cleanup_staging();
            launched_ = false;
            return std::unexpected(std::move(error));
        };

        const auto setup = [this, launch_deadline](std::string command_text) -> Status {
            const auto now = std::chrono::steady_clock::now();
            if (now >= launch_deadline) {
                return std::unexpected(Error{
                    ErrorCode::process_timeout,
                    "timed out preparing the GDB debug session",
                });
            }
            auto result = execute(
                std::move(command_text),
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    launch_deadline - now));
            if (!result) {
                return std::unexpected(result.error());
            }
            return {};
        };
        Status command_status = setup("-gdb-set host-charset UTF-8");
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        command_status = setup("-gdb-set charset UTF-8");
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        command_status = setup("-gdb-set pagination off");
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        command_status = setup("-gdb-set confirm off");
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        if (!command.working_directory.empty()) {
            command_status = setup(
                "-environment-cd "
                + quote_argument(path_for_gdb(command.working_directory)));
            if (!command_status) {
                return fail_setup(command_status.error());
            }
        }
        for (const std::filesystem::path& source_path : command.source_search_paths) {
            std::string directory_command =
                "directory " + gdb_cli_quote(path_for_gdb(source_path));
            command_status = setup(
                "-interpreter-exec console "
                + quote_argument(directory_command));
            if (!command_status) {
                return fail_setup(command_status.error());
            }
        }
        command_status = setup(
            "-file-exec-and-symbols " + quote_argument(path_for_gdb(staged_executable_)));
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        std::string arguments_command = "set args";
        for (const std::string& argument : command.arguments) {
            arguments_command.push_back(' ');
            arguments_command += gdb_cli_quote(argument);
        }
        arguments_command += " < " + gdb_cli_quote(path_for_gdb(staged_standard_input_));
        command_status = setup(
            "-interpreter-exec console " + quote_argument(arguments_command));
        if (!command_status) {
            return fail_setup(command_status.error());
        }
        if (command.stop_at_entry) {
            command_status = setup("-break-insert -t main");
            if (!command_status) {
                return fail_setup(command_status.error());
            }
        }

        queue_event(make_event(id_, DebugEvent::Kind::started));
        std::uint64_t generation = 0;
        {
            const std::lock_guard lock(mutex_);
            generation = stop_generation_;
        }
        auto remaining_timeout = [&]() -> std::optional<std::chrono::milliseconds> {
            const auto now = std::chrono::steady_clock::now();
            if (now >= launch_deadline) {
                return std::nullopt;
            }
            return std::chrono::duration_cast<std::chrono::milliseconds>(
                launch_deadline - now);
        };
        auto remaining = remaining_timeout();
        if (!remaining) {
            return fail_setup(Error{
                ErrorCode::process_timeout,
                "timed out before starting the debug target",
            });
        }
        auto run_result = execute("-exec-run", *remaining);
        if (!run_result) {
            return fail_setup(run_result.error());
        }
        if (command.stop_at_entry) {
            remaining = remaining_timeout();
            if (!remaining) {
                return fail_setup(Error{
                    ErrorCode::process_timeout,
                    "timed out waiting for the debug target",
                });
            }
            const Status stopped = wait_for_stop(generation, *remaining);
            if (!stopped) {
                return fail_setup(stopped.error());
            }
        }
        return id_;
    }

    [[nodiscard]] Result<DebugBreakpoint> set_breakpoint(
        std::filesystem::path source_file,
        std::uint32_t source_line,
        bool enabled) {
        if (source_line == 0 || source_file.empty()) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "breakpoint requires a source path and non-zero line",
            });
        }
        auto result = execute(
            "-break-insert -f --source "
                + quote_argument(path_for_gdb(source_file))
                + " --line " + std::to_string(source_line),
            timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        const MiValue* breakpoint_value = result->field("bkpt");
        if (breakpoint_value == nullptr) {
            return std::unexpected(Error{
                ErrorCode::internal_error,
                "GDB did not return breakpoint metadata",
            });
        }
        const auto number = parse_unsigned(field_text(*breakpoint_value, "number"));
        if (!number || *number == 0) {
            return std::unexpected(Error{
                ErrorCode::internal_error,
                "GDB returned an invalid breakpoint number",
            });
        }
        if (!enabled) {
            auto disabled = execute(
                "-break-disable " + std::to_string(*number), timeout_);
            if (!disabled) {
                static_cast<void>(execute(
                    "-break-delete " + std::to_string(*number), timeout_));
                return std::unexpected(disabled.error());
            }
        }
        DebugBreakpoint breakpoint{
            .id = *number,
            .source_file = std::move(source_file),
            .source_line = source_line,
            .enabled = enabled,
        };
        {
            const std::lock_guard lock(mutex_);
            breakpoints_[breakpoint.id] = breakpoint;
        }
        return breakpoint;
    }

    [[nodiscard]] Status remove_breakpoint(DebugBreakpointId breakpoint_id) {
        auto result = execute(
            "-break-delete " + std::to_string(breakpoint_id), timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        const std::lock_guard lock(mutex_);
        breakpoints_.erase(breakpoint_id);
        return {};
    }

    [[nodiscard]] Result<std::vector<DebugBreakpoint>> breakpoints() {
        pump_output();
        std::vector<DebugBreakpoint> result;
        const std::lock_guard lock(mutex_);
        result.reserve(breakpoints_.size());
        for (const auto& [_, breakpoint] : breakpoints_) {
            result.push_back(breakpoint);
        }
        return result;
    }

    [[nodiscard]] Status resume() {
        return run_command("-exec-continue", DebugSessionState::running);
    }

    [[nodiscard]] Status step(DebugStepKind kind) {
        std::string command = "-exec-next";
        if (kind == DebugStepKind::into) {
            command = "-exec-step";
        } else if (kind == DebugStepKind::out) {
            command = "-exec-finish";
        }
        return run_command(command, DebugSessionState::running);
    }

    [[nodiscard]] Status pause() {
        {
            const std::lock_guard lock(mutex_);
            pause_requested_ = true;
        }
        auto result = execute("-exec-interrupt", timeout_);
        if (!result) {
            const std::lock_guard lock(mutex_);
            pause_requested_ = false;
            return std::unexpected(result.error());
        }
        return {};
    }

    [[nodiscard]] Status stop() {
        const std::lock_guard lifecycle_lock(lifecycle_mutex_);
        if (process_.running()) {
            static_cast<void>(process_.write_stdin("-gdb-exit\n"));
            const auto deadline =
                std::chrono::steady_clock::now() + std::chrono::milliseconds(300);
            while (process_.running() && std::chrono::steady_clock::now() < deadline) {
                static_cast<void>(process_.wait_for_io(std::chrono::milliseconds(20)));
                pump_output();
            }
            static_cast<void>(process_.terminate());
        }
        cleanup_staging();
        {
            const std::lock_guard lock(mutex_);
            snapshot_.state = DebugSessionState::exited;
            snapshot_.stop.reset();
            launched_ = false;
        }
        return {};
    }

    [[nodiscard]] bool terminal() const {
        const std::lock_guard lock(mutex_);
        return snapshot_.state == DebugSessionState::exited;
    }

    [[nodiscard]] Result<std::vector<DebugFrame>> frames() {
        auto result = execute("-stack-list-frames", timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        const MiValue* stack = result->field("stack");
        std::vector<DebugFrame> frames;
        if (stack == nullptr || stack->kind != MiValue::Kind::list) {
            return frames;
        }
        frames.reserve(stack->items.size());
        for (const MiValue& item : stack->items) {
            frames.push_back(parse_frame(item));
        }
        return frames;
    }

    [[nodiscard]] Result<std::vector<DebugVariable>> variables(
        std::uint64_t frame_level) {
        auto selected = execute(
            "-stack-select-frame " + std::to_string(frame_level), timeout_);
        if (!selected) {
            return std::unexpected(selected.error());
        }
        auto result = execute("-stack-list-variables --simple-values", timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        const MiValue* variables = result->field("variables");
        std::vector<DebugVariable> output;
        if (variables == nullptr || variables->kind != MiValue::Kind::list) {
            return output;
        }
        output.reserve(variables->items.size());
        for (const MiValue& item : variables->items) {
            output.push_back(DebugVariable{
                .name = field_text(item, "name"),
                .type = field_text(item, "type"),
                .value = field_text(item, "value"),
            });
        }
        return output;
    }

    [[nodiscard]] Result<std::string> evaluate(
        std::uint64_t frame_level,
        std::string expression) {
        auto selected = execute(
            "-stack-select-frame " + std::to_string(frame_level), timeout_);
        if (!selected) {
            return std::unexpected(selected.error());
        }
        auto result = execute(
            "-data-evaluate-expression " + quote_argument(expression), timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        return field_text(*result, "value");
    }

    [[nodiscard]] std::optional<DebugSessionSnapshot> snapshot() {
        pump_output();
        const std::lock_guard lock(mutex_);
        return snapshot_;
    }

    [[nodiscard]] std::vector<DebugEvent> drain_events() {
        pump_output();
        if (terminal()) {
            retire_terminal_backend();
        }
        const std::lock_guard lock(mutex_);
        std::vector<DebugEvent> events;
        events.reserve(events_.size());
        for (auto& event : events_) {
            events.push_back(std::move(event));
        }
        events_.clear();
        return events;
    }

    [[nodiscard]] std::uint64_t dropped_events() const {
        const std::lock_guard lock(mutex_);
        return dropped_events_;
    }

private:
    struct CommandResult {
        bool success{false};
        std::string error;
        MiValue value;
    };

    [[nodiscard]] Status stage_executable(
        const DebugLaunchCommand& command) {
        std::error_code error;
        std::vector<std::filesystem::path> staging_roots;
        const auto add_staging_root = [&](std::filesystem::path candidate) {
            if (candidate.empty() || !candidate.is_absolute()
                || !is_ascii(path_to_utf8(candidate))) {
                return;
            }
            std::error_code root_error;
            if (std::filesystem::is_directory(candidate, root_error)
                && !root_error
                && !std::filesystem::is_symlink(candidate, root_error)
                && !root_error) {
                staging_roots.push_back(std::move(candidate));
            }
        };
        add_staging_root(std::filesystem::temp_directory_path(error));
        if (const char* public_path = std::getenv("PUBLIC"); public_path != nullptr) {
            add_staging_root(std::filesystem::path(public_path));
        }
        if (const char* program_data = std::getenv("ProgramData");
            program_data != nullptr) {
            add_staging_root(std::filesystem::path(program_data));
        }
        if (staging_roots.empty()) {
            return std::unexpected(Error{
                ErrorCode::unsupported,
                "GDB staging requires a writable ASCII root",
            });
        }
        static std::atomic<std::uint64_t> staging_counter{0};
        for (const std::filesystem::path& staging_root : staging_roots) {
            for (int attempt = 0; attempt < 32; ++attempt) {
                const auto stamp = static_cast<std::uint64_t>(
                    std::chrono::steady_clock::now().time_since_epoch().count());
                const std::uint64_t nonce = staging_counter.fetch_add(1);
                const std::filesystem::path candidate = staging_root
                    / ("crystal-gdb-stage-" + std::to_string(stamp) + "-"
                       + std::to_string(nonce));
                error.clear();
                if (!std::filesystem::create_directory(candidate, error)) {
                    if (error && error != std::errc::file_exists) {
                        continue;
                    }
                    continue;
                }
                const std::filesystem::path staged = candidate / "program.exe";
                std::string copy_error;
                const BoundedCopyResult executable_copy = copy_file_bounded(
                    command.executable,
                    staged,
                    max_staged_executable_bytes,
                    copy_error);
                if (executable_copy != BoundedCopyResult::success) {
                    std::error_code ignored;
                    std::filesystem::remove_all(candidate, ignored);
                    return std::unexpected(Error{
                        executable_copy == BoundedCopyResult::too_large
                            ? ErrorCode::invalid_argument
                            : ErrorCode::io_error,
                        executable_copy == BoundedCopyResult::too_large
                            ? "debug executable exceeds the 512 MiB limit"
                            : "cannot stage debug executable: " + copy_error,
                    });
                }
                std::uintmax_t runtime_bytes = 0;
                std::map<std::filesystem::path, std::filesystem::path> staged_files;
                for (const std::filesystem::path& runtime_file : command.runtime_files) {
                    const std::filesystem::path name = runtime_file.filename();
                    if (name.empty() || name == "program.exe"
                        || name == "standard-input.txt" || staged_files.contains(name)) {
                        std::error_code ignored;
                        std::filesystem::remove_all(candidate, ignored);
                        return std::unexpected(Error{
                            ErrorCode::invalid_argument,
                            "debug runtime files must have unique, non-reserved names",
                        });
                    }
                    if (!runtime_file.is_absolute()
                        || !std::filesystem::is_regular_file(runtime_file, error)
                        || std::filesystem::is_symlink(runtime_file, error)) {
                        std::error_code ignored;
                        std::filesystem::remove_all(candidate, ignored);
                        return std::unexpected(Error{
                            ErrorCode::invalid_argument,
                            "debug runtime file must be an existing absolute regular file",
                        });
                    }
                    const std::uintmax_t size =
                        std::filesystem::file_size(runtime_file, error);
                    if (error || size > max_runtime_files_bytes - runtime_bytes) {
                        std::error_code ignored;
                        std::filesystem::remove_all(candidate, ignored);
                        return std::unexpected(Error{
                            ErrorCode::invalid_argument,
                            "debug runtime files exceed the 256 MiB limit",
                        });
                    }
                    const std::filesystem::path destination = candidate / name;
                    copy_error.clear();
                    const std::uintmax_t runtime_limit =
                        max_runtime_files_bytes - runtime_bytes;
                    std::uintmax_t copied_runtime_bytes = 0;
                    const BoundedCopyResult runtime_copy = copy_file_bounded(
                        runtime_file,
                        destination,
                        runtime_limit,
                        copy_error,
                        &copied_runtime_bytes);
                    if (runtime_copy != BoundedCopyResult::success) {
                        std::error_code ignored;
                        std::filesystem::remove_all(candidate, ignored);
                        return std::unexpected(Error{
                            runtime_copy == BoundedCopyResult::too_large
                                ? ErrorCode::invalid_argument
                                : ErrorCode::io_error,
                            runtime_copy == BoundedCopyResult::too_large
                                ? "debug runtime files exceed the 256 MiB limit"
                                : "cannot stage debug runtime file: " + copy_error,
                        });
                    }
                    runtime_bytes += copied_runtime_bytes;
                    staged_files.emplace(name, std::move(destination));
                }
                const std::filesystem::path staged_input =
                    candidate / "standard-input.txt";
                std::ofstream input(staged_input, std::ios::binary | std::ios::trunc);
                input.write(
                    command.standard_input.data(),
                    static_cast<std::streamsize>(command.standard_input.size()));
                input.close();
                if (!input) {
                    std::error_code ignored;
                    std::filesystem::remove_all(candidate, ignored);
                    return std::unexpected(Error{
                        ErrorCode::io_error,
                        "cannot stage debug standard input",
                    });
                }
                staging_root_ = candidate;
                staged_executable_ = staged;
                staged_standard_input_ = staged_input;
                return {};
            }
        }
        return std::unexpected(Error{
            ErrorCode::conflict,
            "cannot create a unique GDB staging directory",
        });
    }

    void cleanup_staging() noexcept {
        if (staging_root_.empty()) {
            return;
        }
        const std::string name = staging_root_.filename().string();
        if (name.rfind("crystal-gdb-stage-", 0) == 0) {
            std::error_code ignored;
            std::filesystem::remove_all(staging_root_, ignored);
        }
        staging_root_.clear();
        staged_executable_.clear();
        staged_standard_input_.clear();
    }

    [[nodiscard]] Status stop_process() {
        static_cast<void>(process_.terminate());
        cleanup_staging();
        return {};
    }

    void retire_terminal_backend() {
        const std::lock_guard lifecycle_lock(lifecycle_mutex_);
        if (!process_.running()) {
            cleanup_staging();
            const std::lock_guard lock(mutex_);
            launched_ = false;
            return;
        }
        static_cast<void>(process_.terminate());
        cleanup_staging();
        const std::lock_guard lock(mutex_);
        launched_ = false;
    }

    void abort_protocol_session(std::string message) {
        {
            const std::lock_guard lock(mutex_);
            fail_protocol_locked(std::move(message));
        }
        const std::lock_guard lifecycle_lock(lifecycle_mutex_);
        if (process_.running()) {
            static_cast<void>(process_.terminate());
        }
        cleanup_staging();
        const std::lock_guard lock(mutex_);
        launched_ = false;
    }

    [[nodiscard]] Status run_command(
        std::string command,
        DebugSessionState next_state) {
        std::uint64_t generation = 0;
        {
            const std::lock_guard lock(mutex_);
            generation = stop_generation_;
        }
        auto result = execute(std::move(command), timeout_);
        if (!result) {
            return std::unexpected(result.error());
        }
        const std::lock_guard lock(mutex_);
        if (stop_generation_ == generation) {
            snapshot_.state = next_state;
            snapshot_.stop.reset();
        }
        return {};
    }

    [[nodiscard]] Result<MiValue> execute(
        std::string command,
        std::chrono::milliseconds timeout) {
        const std::lock_guard command_lock(command_mutex_);
        if (!process_.running()) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "GDB process is not running",
            });
        }
        const std::uint64_t token = next_token_++;
        const std::string wire = std::to_string(token) + command + "\n";
        const Status written = process_.write_stdin(wire);
        if (!written) {
            return std::unexpected(written.error());
        }
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true) {
            pump_output();
            std::string protocol_error;
            {
                const std::lock_guard lock(mutex_);
                if (!protocol_error_.empty()) {
                    protocol_error = protocol_error_;
                } else {
                    const auto iterator = results_.find(token);
                    if (iterator != results_.end()) {
                        CommandResult result = std::move(iterator->second);
                        results_.erase(iterator);
                        if (!result.success) {
                            return std::unexpected(Error{
                                ErrorCode::internal_error,
                                result.error.empty()
                                    ? "GDB/MI command failed"
                                    : result.error,
                            });
                        }
                        return result.value;
                    }
                }
            }
            if (!protocol_error.empty()) {
                retire_terminal_backend();
                return std::unexpected(Error{
                    ErrorCode::internal_error,
                    protocol_error,
                });
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                abort_protocol_session(
                    "GDB/MI command timed out; the debug session was terminated");
                return std::unexpected(Error{
                    ErrorCode::process_timeout,
                    "timed out waiting for GDB/MI command response",
                });
            }
            if (!process_.running()) {
                pump_output();
                return std::unexpected(Error{
                    ErrorCode::process_launch_failed,
                    "GDB exited before replying to command",
                });
            }
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
            static_cast<void>(process_.wait_for_io(
                std::min(remaining, std::chrono::milliseconds(20))));
        }
    }

    [[nodiscard]] Status wait_for_stop(
        std::uint64_t generation,
        std::chrono::milliseconds timeout) {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (true) {
            pump_output();
            {
                const std::lock_guard lock(mutex_);
                if (stop_generation_ != generation
                    || snapshot_.state == DebugSessionState::exited) {
                    return {};
                }
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                abort_protocol_session(
                    "timed out waiting for the debug target; the debug session was terminated");
                return std::unexpected(Error{
                    ErrorCode::process_timeout,
                    "timed out waiting for debugger stop event",
                });
            }
            if (!process_.running()) {
                return std::unexpected(Error{
                    ErrorCode::process_launch_failed,
                    "GDB exited before the target stopped",
                });
            }
            const auto remaining =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
            static_cast<void>(process_.wait_for_io(
                std::min(remaining, std::chrono::milliseconds(20))));
        }
    }

    void pump_output() {
        const std::lock_guard lock(mutex_);
        if (!protocol_error_.empty()) {
            return;
        }
        const std::string standard_error =
            process_.read_stderr(max_mi_record_bytes);
        if (!standard_error.empty()) {
            queue_event_locked(make_output_event(
                id_, DebugOutputStream::standard_error, standard_error));
        }
        stdout_buffer_.append(process_.read_stdout(max_mi_record_bytes));
        if (stdout_buffer_.size() > max_mi_record_bytes
            && stdout_buffer_.find('\n') == std::string::npos) {
            stdout_buffer_.clear();
            fail_protocol_locked("GDB/MI record exceeds the configured size limit");
            return;
        }
        std::size_t newline = 0;
        while ((newline = stdout_buffer_.find('\n')) != std::string::npos) {
            if (newline > max_mi_record_bytes) {
                stdout_buffer_.clear();
                fail_protocol_locked(
                    "GDB/MI record exceeds the configured size limit");
                return;
            }
            std::string line = stdout_buffer_.substr(0, newline);
            stdout_buffer_.erase(0, newline + 1);
            handle_line_locked(line);
            if (!protocol_error_.empty()) {
                return;
            }
        }
        if (!process_.running()) {
            if (!stdout_buffer_.empty()) {
                if (stdout_buffer_.size() > max_mi_record_bytes) {
                    stdout_buffer_.clear();
                    fail_protocol_locked(
                        "GDB/MI record exceeds the configured size limit");
                    return;
                }
                handle_line_locked(stdout_buffer_);
                stdout_buffer_.clear();
            }
            if (!exit_event_emitted_) {
                exit_event_emitted_ = true;
                snapshot_.state = DebugSessionState::exited;
                snapshot_.exit_code = process_.exit_code();
                queue_event_locked(make_event(id_, DebugEvent::Kind::exited));
            }
        }
    }

    void queue_event_locked(DebugEvent event) {
        const auto output_bytes = [](const DebugEvent& item) -> std::size_t {
            return item.output.has_value() ? item.output->text.size() : 0U;
        };
        queued_output_bytes_ += output_bytes(event);
        events_.push_back(std::move(event));
        while (queued_output_bytes_ > event_queue_byte_limit_) {
            const auto output = std::find_if(
                events_.begin(),
                events_.end(),
                [](const DebugEvent& item) { return item.output.has_value(); });
            if (output == events_.end()) {
                break;
            }
            queued_output_bytes_ -= output_bytes(*output);
            events_.erase(output);
            ++dropped_events_;
        }
        while (events_.size() > event_queue_limit_) {
            queued_output_bytes_ -= output_bytes(events_.front());
            events_.pop_front();
            ++dropped_events_;
        }
    }

    void queue_event(DebugEvent event) {
        const std::lock_guard lock(mutex_);
        queue_event_locked(std::move(event));
    }

    void fail_protocol_locked(std::string message) {
        if (!protocol_error_.empty()) {
            return;
        }
        protocol_error_ = std::move(message);
        results_.clear();
        snapshot_.state = DebugSessionState::exited;
        snapshot_.stop.reset();
        snapshot_.exit_code.reset();
        DebugEvent event = make_event(id_, DebugEvent::Kind::failed);
        event.error = Error{
            ErrorCode::internal_error,
            protocol_error_,
        };
        queue_event_locked(std::move(event));
    }

    void handle_line_locked(const std::string& line) {
        const MiRecord record = detail::parse_mi_record(line);
        if (!record.valid) {
            fail_protocol_locked("GDB emitted an invalid or truncated MI record");
            return;
        }
        if (record.is_prompt || record.type == 0) {
            return;
        }
        if (record.type == '~' || record.type == '&' || record.type == '@') {
            const std::string text = record.value.string_value();
            if (!text.empty()) {
                queue_event_locked(make_output_event(
                    id_,
                    record.type == '&' ? DebugOutputStream::standard_error
                                       : DebugOutputStream::standard_output,
                    text));
            }
            return;
        }
        if (record.type == '^') {
            const auto token = parse_unsigned(record.token);
            if (!token) {
                return;
            }
            CommandResult result;
            result.success = record.name != "error";
            if (!result.success) {
                result.error = field_text(record.value, "msg");
            } else {
                result.value = record.value;
            }
            results_[*token] = std::move(result);
            if (record.name == "running") {
                snapshot_.state = DebugSessionState::running;
                snapshot_.stop.reset();
            }
            return;
        }
        if (record.type == '*' && record.name == "running") {
            snapshot_.state = DebugSessionState::running;
            snapshot_.stop.reset();
            return;
        }
        if (record.type == '*' && record.name == "stopped") {
            handle_stopped_locked(record.value);
        }
    }

    void handle_stopped_locked(const MiValue& value) {
        ++stop_generation_;
        const std::string reason = field_text(value, "reason");
        DebugStopEvent stop;
        stop.description = reason;
        if (const MiValue* frame_value = value.field("frame")) {
            stop.frame = parse_frame(*frame_value);
            if (!stop.frame->function_name.empty() && !stop.description.empty()) {
                stop.description = reason + ": " + stop.frame->function_name;
            }
        }
        const std::string breakpoint_text = field_text(value, "bkptno");
        if (const auto breakpoint = parse_unsigned(breakpoint_text)) {
            stop.breakpoint_id = *breakpoint;
        }
        if (reason == "breakpoint-hit") {
            stop.reason = DebugStopReason::breakpoint;
        } else if (reason == "end-stepping-range" || reason == "function-finished"
                   || reason == "location-reached") {
            stop.reason = DebugStopReason::step;
        } else if (reason == "exited-normally" || reason == "exited"
                   || reason == "exited-signalled") {
            stop.reason = DebugStopReason::exited;
        } else if (reason == "signal-received" && pause_requested_) {
            stop.reason = DebugStopReason::pause_request;
        } else if (reason == "signal-received") {
            stop.reason = DebugStopReason::signal;
        } else if (pause_requested_) {
            stop.reason = DebugStopReason::pause_request;
        } else {
            stop.reason = DebugStopReason::exception;
        }
        pause_requested_ = false;
        snapshot_.stop = stop;
        if (stop.reason == DebugStopReason::exited) {
            snapshot_.state = DebugSessionState::exited;
            snapshot_.exit_code.reset();
            const std::string exit_code = field_text(value, "exit-code");
            if (const auto parsed = parse_signed(exit_code)) {
                snapshot_.exit_code = *parsed;
            } else if (reason == "exited-normally") {
                snapshot_.exit_code = 0;
            }
            exit_event_emitted_ = true;
            DebugEvent event = make_event(id_, DebugEvent::Kind::exited);
            event.stop = stop;
            queue_event_locked(std::move(event));
        } else {
            snapshot_.state = DebugSessionState::stopped;
            DebugEvent event = make_event(id_, DebugEvent::Kind::stopped);
            event.stop = stop;
            queue_event_locked(std::move(event));
        }
    }

    DebugSessionId id_{0};
    std::filesystem::path gdb_executable_;
    std::filesystem::path staging_root_;
    std::filesystem::path staged_executable_;
    std::filesystem::path staged_standard_input_;
    InteractiveProcess process_;
    mutable std::mutex mutex_;
    std::mutex command_mutex_;
    std::string stdout_buffer_;
    std::map<std::uint64_t, CommandResult> results_;
    std::deque<DebugEvent> events_;
    std::map<DebugBreakpointId, DebugBreakpoint> breakpoints_;
    DebugSessionSnapshot snapshot_;
    std::uint64_t dropped_events_{0};
    std::uint64_t next_token_{1};
    std::uint64_t stop_generation_{0};
    std::size_t event_queue_limit_{4096};
    std::size_t event_queue_byte_limit_{64U * 1024U * 1024U};
    std::size_t queued_output_bytes_{0};
    std::chrono::milliseconds timeout_{30000};
    bool launched_{false};
    bool exit_event_emitted_{false};
    bool pause_requested_{false};
    std::string protocol_error_;
    std::mutex lifecycle_mutex_;
};

class GdbDebugPort final : public DebugPort {
public:
    explicit GdbDebugPort(GdbDebugOptions options)
        : options_(std::move(options)),
          session_history_limit_(std::max<std::size_t>(
              1,
              options_.session_history_limit)) {}

    ~GdbDebugPort() override {
        std::vector<std::shared_ptr<GdbSession>> sessions;
        {
            const std::lock_guard lock(mutex_);
            for (const auto& [_, session] : sessions_) {
                sessions.push_back(session);
            }
        }
        for (const auto& session : sessions) {
            static_cast<void>(session->stop());
        }
    }

    [[nodiscard]] Result<DebugSessionId> launch(
        DebugLaunchCommand command) override {
        DebugSessionId id = 0;
        {
            const std::lock_guard lock(mutex_);
            while (sessions_.size() >= session_history_limit_) {
                const auto completed = std::find_if(
                    sessions_.begin(),
                    sessions_.end(),
                    [](const auto& entry) { return entry.second->terminal(); });
                if (completed == sessions_.end()) {
                    return std::unexpected(Error{
                        ErrorCode::conflict,
                        "GDB debug session limit reached",
                    });
                }
                sessions_.erase(completed);
            }
            id = next_session_id_++;
        }
        auto session = std::make_shared<GdbSession>(id, options_);
        auto launch_result = session->launch(command);
        if (!launch_result) {
            return std::unexpected(launch_result.error());
        }
        {
            const std::lock_guard lock(mutex_);
            sessions_[id] = std::move(session);
        }
        return id;
    }

    [[nodiscard]] Result<DebugBreakpoint> set_breakpoint(
        DebugSessionId session_id,
        std::filesystem::path source_file,
        std::uint32_t source_line,
        bool enabled) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found<DebugBreakpoint>();
        }
        return session->set_breakpoint(
            std::move(source_file), source_line, enabled);
    }

    [[nodiscard]] Status remove_breakpoint(
        DebugSessionId session_id,
        DebugBreakpointId breakpoint_id) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found_status();
        }
        return session->remove_breakpoint(breakpoint_id);
    }

    [[nodiscard]] Result<std::vector<DebugBreakpoint>> breakpoints(
        DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found<std::vector<DebugBreakpoint>>();
        }
        return session->breakpoints();
    }

    [[nodiscard]] Status resume(DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        return session ? session->resume() : session_not_found_status();
    }

    [[nodiscard]] Status step(
        DebugSessionId session_id,
        DebugStepKind kind) override {
        const auto session = find_session(session_id);
        return session ? session->step(kind) : session_not_found_status();
    }

    [[nodiscard]] Status pause(DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        return session ? session->pause() : session_not_found_status();
    }

    [[nodiscard]] Status stop(DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        return session ? session->stop() : session_not_found_status();
    }

    [[nodiscard]] Result<std::vector<DebugFrame>> frames(
        DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found<std::vector<DebugFrame>>();
        }
        return session->frames();
    }

    [[nodiscard]] Result<std::vector<DebugVariable>> variables(
        DebugSessionId session_id,
        std::uint64_t frame_level) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found<std::vector<DebugVariable>>();
        }
        return session->variables(frame_level);
    }

    [[nodiscard]] Result<std::string> evaluate(
        DebugSessionId session_id,
        std::uint64_t frame_level,
        std::string expression) override {
        const auto session = find_session(session_id);
        if (!session) {
            return session_not_found<std::string>();
        }
        return session->evaluate(frame_level, std::move(expression));
    }

    [[nodiscard]] std::optional<DebugSessionSnapshot> snapshot(
        DebugSessionId session_id) override {
        const auto session = find_session(session_id);
        return session ? session->snapshot() : std::nullopt;
    }

    [[nodiscard]] std::vector<DebugEvent> drain_events() override {
        std::vector<std::shared_ptr<GdbSession>> sessions;
        {
            const std::lock_guard lock(mutex_);
            sessions.reserve(sessions_.size());
            for (const auto& [_, session] : sessions_) {
                sessions.push_back(session);
            }
        }
        std::vector<DebugEvent> events;
        for (const auto& session : sessions) {
            auto session_events = session->drain_events();
            events.insert(
                events.end(),
                std::make_move_iterator(session_events.begin()),
                std::make_move_iterator(session_events.end()));
        }
        return events;
    }

    [[nodiscard]] std::uint64_t dropped_events() const override {
        std::vector<std::shared_ptr<GdbSession>> sessions;
        {
            const std::lock_guard lock(mutex_);
            for (const auto& [_, session] : sessions_) {
                sessions.push_back(session);
            }
        }
        std::uint64_t dropped = 0;
        for (const auto& session : sessions) {
            dropped += session->dropped_events();
        }
        return dropped;
    }

private:
    [[nodiscard]] std::shared_ptr<GdbSession> find_session(DebugSessionId id) const {
        const std::lock_guard lock(mutex_);
        const auto iterator = sessions_.find(id);
        return iterator == sessions_.end() ? nullptr : iterator->second;
    }

    template <typename T>
    [[nodiscard]] Result<T> session_not_found() const {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "debug session not found",
        });
    }

    [[nodiscard]] Status session_not_found_status() const {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "debug session not found",
        });
    }

    GdbDebugOptions options_;
    std::size_t session_history_limit_{64};
    mutable std::mutex mutex_;
    std::map<DebugSessionId, std::shared_ptr<GdbSession>> sessions_;
    DebugSessionId next_session_id_{1};
};

}  // namespace

std::unique_ptr<DebugPort> create_gdb_debug_port(GdbDebugOptions options) {
    return std::make_unique<GdbDebugPort>(std::move(options));
}

}  // namespace crystal::ide
