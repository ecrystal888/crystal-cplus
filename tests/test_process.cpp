#include "test.hpp"

#include "crystal/ide/process.hpp"
#include "../src/workbench/platform_adapter.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#include <aclapi.h>
#endif

using crystal::ide::ProcessRequest;
using crystal::ide::InteractiveProcess;
using crystal::ide::InteractiveProcessRequest;
using crystal::ide::ProcessRunner;
using crystal::ide::ProcessInputBuffer;
using crystal::ide::ProcessResult;
using crystal::ide::ProcessTerminationReason;
using crystal::ide::ErrorCode;
using crystal::ide::quote_windows_argument;

namespace {

std::string path_utf8(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::string(value.begin(), value.end());
}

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

bool private_directory_acl_is_protected(
    const std::filesystem::path& path,
    std::string& error) {
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    PACL dacl = nullptr;
    PSID owner = nullptr;
    PSID group = nullptr;
    const DWORD lookup = GetNamedSecurityInfoW(
        path.c_str(),
        SE_FILE_OBJECT,
        DACL_SECURITY_INFORMATION,
        &owner,
        &group,
        &dacl,
        nullptr,
        &descriptor);
    if (lookup != ERROR_SUCCESS) {
        error = "GetNamedSecurityInfoW failed";
        return false;
    }
    struct SecurityDescriptorGuard {
        PSECURITY_DESCRIPTOR value;
        ~SecurityDescriptorGuard() {
            if (value != nullptr) {
                static_cast<void>(LocalFree(value));
            }
        }
    } guard{descriptor};

    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    if (GetSecurityDescriptorControl(descriptor, &control, &revision) == 0
        || (control & SE_DACL_PROTECTED) == 0) {
        error = "temporary directory DACL is not protected";
        return false;
    }
    BOOL present = FALSE;
    BOOL defaulted = FALSE;
    if (GetSecurityDescriptorDacl(
            descriptor, &present, &dacl, &defaulted)
            == 0
        || !present || dacl == nullptr) {
        error = "temporary directory has no explicit DACL";
        return false;
    }
    if (dacl->AceCount != 3U) {
        error = "temporary directory DACL has unexpected ACE count";
        return false;
    }

    std::array<unsigned char, SECURITY_MAX_SID_SIZE> everyone_buffer{};
    std::array<unsigned char, SECURITY_MAX_SID_SIZE> users_buffer{};
    DWORD everyone_size = static_cast<DWORD>(everyone_buffer.size());
    DWORD users_size = static_cast<DWORD>(users_buffer.size());
    if (CreateWellKnownSid(
            WinWorldSid, nullptr, everyone_buffer.data(), &everyone_size)
            == 0
        || CreateWellKnownSid(
               WinBuiltinUsersSid,
               nullptr,
               users_buffer.data(),
               &users_size)
            == 0) {
        error = "cannot construct well-known SIDs";
        return false;
    }
    const auto everyone =
        reinterpret_cast<PSID>(everyone_buffer.data());
    const auto users = reinterpret_cast<PSID>(users_buffer.data());
    for (DWORD index = 0; index < dacl->AceCount; ++index) {
        void* raw_ace = nullptr;
        if (GetAce(dacl, index, &raw_ace) == 0 || raw_ace == nullptr) {
            error = "cannot inspect temporary directory DACL";
            return false;
        }
        const auto* header = static_cast<const ACE_HEADER*>(raw_ace);
        if (header->AceType != ACCESS_ALLOWED_ACE_TYPE) {
            continue;
        }
        const auto* ace =
            static_cast<const ACCESS_ALLOWED_ACE*>(raw_ace);
        const auto sid = reinterpret_cast<PSID>(
            const_cast<DWORD*>(&ace->SidStart));
        if (EqualSid(sid, everyone) != 0 || EqualSid(sid, users) != 0) {
            error = "temporary directory grants access to Everyone or Users";
            return false;
        }
    }
    return true;
}
#endif

}  // namespace

RP_TEST("process") {
    RP_REQUIRE_EQ(quote_windows_argument(L"plain"), std::wstring(L"plain"));
    RP_REQUIRE_EQ(quote_windows_argument(L"two words"), std::wstring(L"\"two words\""));
    RP_REQUIRE_EQ(
        quote_windows_argument(L"a\"b"), std::wstring(L"\"a\\\"b\""));
    RP_REQUIRE_EQ(
        quote_windows_argument(L"path with space\\"),
        std::wstring(L"\"path with space\\\\\""));

    const ProcessRequest echo_request{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "echo", "hello from process runner"},
        .timeout_milliseconds = 10U * 1000U,
    };
    const auto echo = ProcessRunner::run(echo_request);
    RP_REQUIRE(echo.started);
    RP_REQUIRE(!echo.timed_out);
    RP_REQUIRE_EQ(echo.exit_code, 0);
    RP_REQUIRE(
        echo.termination_reason == ProcessTerminationReason::exited);
    RP_REQUIRE(echo.standard_output.find("hello from process runner") != std::string::npos);

    std::mutex stream_mutex;
    std::string streamed_output;
    const auto streamed = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "echo", "streamed callback"},
        .on_standard_output = [&stream_mutex, &streamed_output](std::string_view chunk) {
            const std::lock_guard lock(stream_mutex);
            streamed_output.append(chunk);
        },
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(streamed.started);
    {
        const std::lock_guard lock(stream_mutex);
        RP_REQUIRE(streamed_output.find("streamed callback") != std::string::npos);
    }

    ProcessRequest input_request{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "cat"},
        .standard_input = "input through stdin\n",
        .timeout_milliseconds = 10U * 1000U,
    };
    const auto input = ProcessRunner::run(input_request);
    RP_REQUIRE(input.started);
    RP_REQUIRE_EQ(input.exit_code, 0);
    RP_REQUIRE_EQ(input.standard_output, std::string("input through stdin\n"));

    auto bounded_input = std::make_shared<ProcessInputBuffer>();
    RP_REQUIRE(bounded_input->write(
        std::string(ProcessInputBuffer::max_pending_bytes, 'x')));
    RP_REQUIRE(!bounded_input->write("overflow"));

    auto input_stream = std::make_shared<ProcessInputBuffer>();
    ProcessResult streamed_input;
    std::jthread input_worker([&streamed_input, input_stream]() {
        streamed_input = ProcessRunner::run(ProcessRequest{
            .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
            .arguments = {"-E", "cat"},
            .input_stream = input_stream,
            .timeout_milliseconds = 10U * 1000U,
        });
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    RP_REQUIRE(input_stream->write("incremental "));
    RP_REQUIRE(input_stream->write("input\n"));
    input_stream->close();
    input_worker.join();
    RP_REQUIRE(streamed_input.started);
    RP_REQUIRE_EQ(streamed_input.exit_code, 0);
    RP_REQUIRE_EQ(streamed_input.standard_output, std::string("incremental input\n"));

    InteractiveProcess interactive;
    RP_REQUIRE(interactive.start(InteractiveProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "cat"},
    }).has_value());
    RP_REQUIRE(interactive.running());
    RP_REQUIRE(interactive.write_stdin("interactive process\n").has_value());
    RP_REQUIRE(interactive.close_stdin().has_value());
    std::string interactive_output;
    const auto interactive_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!interactive.exit_code().has_value()
           && std::chrono::steady_clock::now() < interactive_deadline) {
        static_cast<void>(interactive.wait_for_io(std::chrono::milliseconds(50)));
        interactive_output += interactive.read_stdout();
        static_cast<void>(interactive.read_stderr());
    }
    interactive_output += interactive.read_stdout();
    const auto interactive_exit_code = interactive.exit_code();
    RP_REQUIRE(interactive_exit_code.has_value());
    RP_REQUIRE_EQ(*interactive_exit_code, 0);
    RP_REQUIRE_EQ(interactive_output, std::string("interactive process\n"));
    RP_REQUIRE(interactive.terminate().has_value());
#ifdef _WIN32
    const auto acl_stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path acl_root =
        std::filesystem::temp_directory_path()
        / (L"crystal ACL 中文 " + std::to_wstring(acl_stamp));
    std::filesystem::create_directories(acl_root);
    std::filesystem::path private_acl_directory;
    {
        const ScopedEnvironmentVariable original_temp(L"TEMP");
        const ScopedEnvironmentVariable original_tmp(L"TMP");
        RP_REQUIRE(SetEnvironmentVariableW(L"TEMP", acl_root.c_str()) != 0);
        RP_REQUIRE(SetEnvironmentVariableW(L"TMP", acl_root.c_str()) != 0);
        std::string acl_error;
        private_acl_directory =
            crystal::ide::platform::create_private_temporary_directory(
                "crystal-acl-test-", acl_error);
        RP_REQUIRE(!private_acl_directory.empty());
        std::string acl_verification_error;
        RP_REQUIRE(private_directory_acl_is_protected(
            private_acl_directory, acl_verification_error));
    }
    std::error_code acl_cleanup_error;
    std::filesystem::remove_all(private_acl_directory, acl_cleanup_error);
    std::filesystem::remove_all(acl_root, acl_cleanup_error);

    const auto environment_process = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(L"C:\\Windows\\System32\\cmd.exe"),
        .arguments = {"/d", "/s", "/c", "set"},
        .environment_overrides = {
            {"TEMP", "C:\\crystal-env-test"},
            {"TMP", "C:\\crystal-env-test"},
        },
    });
    RP_REQUIRE(environment_process.started);
    RP_REQUIRE_EQ(environment_process.exit_code, 0);
    RP_REQUIRE(
        environment_process.standard_output.find("C:\\crystal-env-test")
        != std::string::npos);
    const auto invalid_environment = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(L"C:\\Windows\\System32\\cmd.exe"),
        .arguments = {"/d", "/c", "exit", "0"},
        .environment_overrides = {{"BAD=NAME", "value"}},
    });
    RP_REQUIRE(!invalid_environment.started);
    RP_REQUIRE(invalid_environment.error_code == ErrorCode::invalid_argument);

    struct BackpressureState {
        std::atomic_bool writer_started{false};
        std::atomic_bool writer_finished{false};
        std::atomic_bool reader_finished{false};
        std::atomic_bool terminate_finished{false};
        std::atomic_bool terminate_success{false};
        std::string output;
    };

    const auto backpressure =
        std::make_shared<InteractiveProcess>();
    const auto backpressure_state =
        std::make_shared<BackpressureState>();
    RP_REQUIRE(backpressure->start(InteractiveProcessRequest{
        .executable = std::filesystem::path(L"C:\\Windows\\System32\\cmd.exe"),
        .arguments = {
            "/d",
            "/s",
            "/c",
            "for /L %i in (1,1,200000) do "
            "@echo xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx",
        },
    }).has_value());
    std::jthread backpressure_writer(
        [backpressure, backpressure_state]() {
            backpressure_state->writer_started.store(true);
            static_cast<void>(
                backpressure->write_stdin(std::string(2U * 1024U * 1024U, 'x')));
            backpressure_state->writer_finished.store(true);
        });
    const auto writer_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!backpressure_state->writer_started.load()
           && std::chrono::steady_clock::now() < writer_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(300));
    const bool writer_blocked =
        backpressure_state->writer_started.load()
        && !backpressure_state->writer_finished.load();

    std::jthread backpressure_reader(
        [backpressure, backpressure_state]() {
            std::string output;
            const auto read_deadline =
                std::chrono::steady_clock::now() + std::chrono::seconds(5);
            while (output.empty()
                   && std::chrono::steady_clock::now() < read_deadline) {
                if (backpressure->wait_for_io(std::chrono::milliseconds(50))) {
                    output += backpressure->read_stdout(4096);
                    if (!output.empty() || !backpressure->running()) {
                        break;
                    }
                }
            }
            backpressure_state->output = std::move(output);
            backpressure_state->reader_finished.store(true);
        });
    const auto reader_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(6);
    while (!backpressure_state->reader_finished.load()
           && std::chrono::steady_clock::now() < reader_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool reader_completed = backpressure_state->reader_finished.load();

    std::jthread backpressure_terminator(
        [backpressure, backpressure_state]() {
            backpressure_state->terminate_success.store(
                backpressure->terminate().has_value());
            backpressure_state->terminate_finished.store(true);
        });
    const auto terminate_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!backpressure_state->terminate_finished.load()
           && std::chrono::steady_clock::now() < terminate_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool terminate_completed =
        backpressure_state->terminate_finished.load();
    const auto writer_exit_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (!backpressure_state->writer_finished.load()
           && std::chrono::steady_clock::now() < writer_exit_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool writer_completed = backpressure_state->writer_finished.load();

    if (reader_completed) {
        backpressure_reader.join();
    } else {
        backpressure_reader.detach();
    }
    if (terminate_completed) {
        backpressure_terminator.join();
    } else {
        backpressure_terminator.detach();
    }
    if (writer_completed) {
        backpressure_writer.join();
    } else {
        backpressure_writer.detach();
    }

    if (!writer_blocked) {
        throw std::runtime_error(
            "backpressure scenario did not block the stdin writer");
    }
    if (!reader_completed) {
        throw std::runtime_error(
            "stdin backpressure prevented stdout progress");
    }
    if (!terminate_completed) {
        throw std::runtime_error(
            "stdin backpressure prevented process termination");
    }
    if (!writer_completed) {
        throw std::runtime_error(
            "termination did not release a blocked stdin writer");
    }
    RP_REQUIRE(backpressure_state->terminate_success.load());
    RP_REQUIRE(!backpressure_state->output.empty());

    const auto interactive_tree_stamp =
        std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path interactive_tree_directory =
        std::filesystem::temp_directory_path()
        / (L"crystal-interactive-tree-" + std::to_wstring(interactive_tree_stamp));
    std::filesystem::create_directories(interactive_tree_directory);
    const std::filesystem::path interactive_pid_file =
        interactive_tree_directory / "tree-child.pid";
    InteractiveProcess tree_interactive;
    RP_REQUIRE(tree_interactive.start(InteractiveProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_TREE_PROBE),
        .arguments = {"tree-parent", path_utf8(interactive_pid_file)},
    }).has_value());
    const auto tree_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (tree_interactive.running()
           && std::chrono::steady_clock::now() < tree_deadline) {
        static_cast<void>(tree_interactive.wait_for_io(std::chrono::milliseconds(20)));
        static_cast<void>(tree_interactive.read_stdout());
        static_cast<void>(tree_interactive.read_stderr());
    }
    RP_REQUIRE(tree_interactive.terminate().has_value());
    std::ifstream interactive_pid_input(interactive_pid_file);
    unsigned long interactive_child_pid = 0;
    interactive_pid_input >> interactive_child_pid;
    RP_REQUIRE(interactive_child_pid != 0);
    HANDLE interactive_child = OpenProcess(
        SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
        FALSE,
        static_cast<DWORD>(interactive_child_pid));
    if (interactive_child != nullptr) {
        RP_REQUIRE_EQ(WaitForSingleObject(interactive_child, 1000U), WAIT_OBJECT_0);
        CloseHandle(interactive_child);
    } else {
        RP_REQUIRE_EQ(GetLastError(), static_cast<DWORD>(ERROR_INVALID_PARAMETER));
    }
    std::error_code ignored_interactive_tree;
    std::filesystem::remove_all(
        interactive_tree_directory,
        ignored_interactive_tree);
#endif

    ProcessRequest timeout_request{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "sleep", "5"},
        .timeout_milliseconds = 150U,
    };
    const auto timeout = ProcessRunner::run(timeout_request);
    RP_REQUIRE(timeout.started);
    RP_REQUIRE(timeout.timed_out);
    RP_REQUIRE(
        timeout.termination_reason == ProcessTerminationReason::timed_out);
    RP_REQUIRE(timeout.error_code == ErrorCode::process_timeout);

    const auto cancellation = std::make_shared<std::atomic_bool>(false);
    ProcessResult cancelled;
    std::jthread cancel_worker([&cancelled, cancellation]() {
        cancelled = ProcessRunner::run(ProcessRequest{
            .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
            .arguments = {"-E", "sleep", "30"},
            .cancellation = cancellation,
            .timeout_milliseconds = 60U * 1000U,
        });
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const auto cancel_started = std::chrono::steady_clock::now();
    cancellation->store(true);
    cancel_worker.join();
    const auto cancel_elapsed = std::chrono::steady_clock::now() - cancel_started;
    RP_REQUIRE(cancelled.started);
    RP_REQUIRE(
        cancelled.termination_reason == ProcessTerminationReason::cancelled);
    RP_REQUIRE(cancelled.error_code == ErrorCode::cancelled);
    RP_REQUIRE(cancel_elapsed < std::chrono::seconds(2));

    ProcessRequest truncation_request{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .arguments = {"-E", "echo", "01234567890123456789"},
        .timeout_milliseconds = 10U * 1000U,
        .max_output_bytes = 8,
    };
    const auto truncation = ProcessRunner::run(truncation_request);
    RP_REQUIRE(truncation.started);
    RP_REQUIRE(truncation.standard_output_truncated);
    RP_REQUIRE(truncation.standard_output.size() <= 8U);

#ifdef _WIN32
    const auto watch_stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path ready_watch_directory =
        std::filesystem::temp_directory_path()
        / ("crystal-watch-ready-" + std::to_string(watch_stamp));
    std::filesystem::create_directories(ready_watch_directory);
    crystal::ide::platform::DirectoryChangeWatcher ready_watcher;
    std::string ready_watch_error;
    RP_REQUIRE(ready_watcher.start(ready_watch_directory, ready_watch_error));
    {
        std::ofstream armed(ready_watch_directory / "armed.txt");
        armed << "armed";
    }
    const auto ready_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!ready_watcher.changed()
           && std::chrono::steady_clock::now() < ready_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    RP_REQUIRE(ready_watcher.changed());
    ready_watcher.stop();
    std::error_code ready_ignored;
    std::filesystem::remove_all(ready_watch_directory, ready_ignored);

    const std::filesystem::path watch_directory =
        std::filesystem::temp_directory_path()
        / ("crystal-watch-probe-" + std::to_string(watch_stamp));
    std::filesystem::create_directories(watch_directory);
    crystal::ide::platform::DirectoryChangeWatcher watcher;
    std::string watch_error;
    RP_REQUIRE(watcher.start(watch_directory, watch_error));
    RP_REQUIRE(watcher.active());
    std::filesystem::create_directories(watch_directory / ".crystal-build");
    {
        std::ofstream ignored(watch_directory / ".crystal-build/ignored.txt");
        ignored << "ignored";
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    RP_REQUIRE(!watcher.changed());
    {
        std::ofstream visible(watch_directory / "visible.txt");
        visible << "visible";
    }
    const auto watch_deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(3);
    while (!watcher.changed() && std::chrono::steady_clock::now() < watch_deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    RP_REQUIRE(watcher.changed());
    watcher.stop();
    RP_REQUIRE(!watcher.active());
    std::error_code watch_ignored;
    std::filesystem::remove_all(watch_directory, watch_ignored);
#endif

    const auto missing = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(L"this-executable-does-not-exist-7f4692.exe"),
    });
    RP_REQUIRE(!missing.started);
    RP_REQUIRE(missing.error_code == ErrorCode::invalid_argument);
    RP_REQUIRE(!missing.error_message.empty());

    const auto absolute_missing = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::temp_directory_path()
            / L"crystal-no-such-executable-7f4692.exe",
    });
    RP_REQUIRE(!absolute_missing.started);
    RP_REQUIRE(absolute_missing.error_code == ErrorCode::not_found);

    const auto relative = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(L"cmake.exe"),
    });
    RP_REQUIRE(!relative.started);
    RP_REQUIRE(relative.error_code == ErrorCode::invalid_argument);
    const auto missing_working_directory = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_CMAKE),
        .working_directory = std::filesystem::temp_directory_path()
            / L"crystal-no-such-directory-7f4692",
    });
    RP_REQUIRE(!missing_working_directory.started);
    RP_REQUIRE(missing_working_directory.error_code == ErrorCode::not_found);
    RP_REQUIRE(
        relative.error_message.find("absolute path") != std::string::npos);

#ifdef _WIN32
    HANDLE inherited_candidate = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    RP_REQUIRE(inherited_candidate != nullptr);
    RP_REQUIRE(
        SetHandleInformation(inherited_candidate, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT) != 0);
    const auto handle_probe = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_HANDLE_PROBE),
        .arguments = {
            std::to_string(reinterpret_cast<std::uintptr_t>(inherited_candidate)),
        },
        .timeout_milliseconds = 10U * 1000U,
    });
    CloseHandle(inherited_candidate);
    RP_REQUIRE(handle_probe.started);
    RP_REQUIRE_EQ(handle_probe.exit_code, 0);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path tree_directory =
        std::filesystem::temp_directory_path() / (L"crystal-tree-probe-" + std::to_wstring(stamp));
    std::filesystem::create_directories(tree_directory);
    const std::filesystem::path pid_file = tree_directory / "grandchild.pid";
    const auto tree = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(CRYSTAL_TEST_TREE_PROBE),
        .arguments = {"tree-parent", path_utf8(pid_file)},
        .timeout_milliseconds = 10U * 1000U,
    });
    RP_REQUIRE(tree.started);
    RP_REQUIRE_EQ(tree.exit_code, 0);
    std::ifstream pid_input(pid_file);
    unsigned long grandchild_pid = 0;
    pid_input >> grandchild_pid;
    RP_REQUIRE(grandchild_pid != 0);
    HANDLE grandchild = OpenProcess(
        SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION,
        FALSE,
        static_cast<DWORD>(grandchild_pid));
    if (grandchild != nullptr) {
        RP_REQUIRE_EQ(WaitForSingleObject(grandchild, 1000U), WAIT_OBJECT_0);
        CloseHandle(grandchild);
    } else {
        RP_REQUIRE_EQ(GetLastError(), static_cast<DWORD>(ERROR_INVALID_PARAMETER));
    }
    std::error_code ignored;
    std::filesystem::remove_all(tree_directory, ignored);
#endif
}
