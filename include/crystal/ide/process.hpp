#pragma once

#include "crystal/ide/error.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace crystal::ide {

class ProcessInputBuffer final {
public:
    static constexpr std::size_t max_pending_bytes = 1U * 1024U * 1024U;

    bool write(std::string chunk);
    void close();

private:
    friend class ProcessRunner;
    std::optional<std::string> take();
    void fail();

    std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<std::string> chunks_;
    std::size_t pending_bytes_{0};
    bool closed_{false};
    bool broken_{false};
};

using ProcessOutputCallback = std::function<void(std::string_view)>;

struct ProcessRequest {
    std::filesystem::path executable{};
    std::vector<std::string> arguments{};
    std::filesystem::path working_directory{};
    std::string standard_input{};
    std::shared_ptr<ProcessInputBuffer> input_stream{};
    std::shared_ptr<std::atomic_bool> cancellation{};
    std::stop_token stop_token{};
    ProcessOutputCallback on_standard_output{};
    ProcessOutputCallback on_standard_error{};
    std::vector<std::pair<std::string, std::string>> environment_overrides{};
    std::uint32_t timeout_milliseconds{0};
    std::size_t max_output_bytes{16U * 1024U * 1024U};
};

enum class ProcessTerminationReason {
    launch_failed,
    exited,
    timed_out,
    cancelled,
    wait_failed,
    io_failed,
};

struct ProcessResult {
    bool started{false};
    bool timed_out{false};
    bool standard_output_truncated{false};
    bool standard_error_truncated{false};
    int exit_code{-1};
    ProcessTerminationReason termination_reason{ProcessTerminationReason::launch_failed};
    std::string standard_output{};
    std::string standard_error{};
    ErrorCode error_code{ErrorCode::internal_error};
    std::string error_message{};
};

class ProcessRunner final {
public:
    [[nodiscard]] static ProcessResult run(const ProcessRequest& request);
};

struct InteractiveProcessRequest {
    std::filesystem::path executable{};
    std::vector<std::string> arguments{};
    std::filesystem::path working_directory{};
};

// Long-lived process with explicit stdin/stdout/stderr pipes and process-tree
// cleanup. Methods are safe to call from different threads; output reads only
// return currently available bytes. Callers must terminate() or destroy the
// object to release the cleanup job.
class InteractiveProcess final {
public:
    InteractiveProcess();
    ~InteractiveProcess();
    InteractiveProcess(const InteractiveProcess&) = delete;
    InteractiveProcess& operator=(const InteractiveProcess&) = delete;

    [[nodiscard]] Status start(const InteractiveProcessRequest& request);
    [[nodiscard]] bool started() const;
    [[nodiscard]] bool running() const;
    [[nodiscard]] Status write_stdin(std::string_view data);
    [[nodiscard]] Status close_stdin();
    [[nodiscard]] std::string read_stdout(std::size_t max_bytes = 64U * 1024U);
    [[nodiscard]] std::string read_stderr(std::size_t max_bytes = 64U * 1024U);
    [[nodiscard]] bool wait_for_io(std::chrono::milliseconds timeout);
    [[nodiscard]] std::optional<int> exit_code() const;
    [[nodiscard]] Status terminate();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

[[nodiscard]] std::wstring quote_windows_argument(std::wstring_view argument);

}  // namespace crystal::ide
