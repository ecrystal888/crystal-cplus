#include "crystal/ide/process.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <limits>
#include <memory>
#include <system_error>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

namespace crystal::ide {

namespace {

#ifdef _WIN32

class UniqueHandle final {
public:
    explicit UniqueHandle(HANDLE handle = nullptr) noexcept : handle_(handle) {}
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.release()) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            reset(other.release());
        }
        return *this;
    }
    ~UniqueHandle() { reset(); }

    [[nodiscard]] HANDLE get() const noexcept { return handle_; }
    [[nodiscard]] explicit operator bool() const noexcept {
        return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE;
    }
    [[nodiscard]] HANDLE release() noexcept {
        HANDLE value = handle_;
        handle_ = nullptr;
        return value;
    }
    void reset(HANDLE value = nullptr) noexcept {
        if (handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
        }
        handle_ = value;
    }

private:
    HANDLE handle_;
};

std::string system_error_text(DWORD error) {
    return std::error_code(static_cast<int>(error), std::system_category()).message();
}

bool create_pipe(
    UniqueHandle& read_end,
    UniqueHandle& write_end,
    bool child_reads) {
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    attributes.bInheritHandle = TRUE;
    HANDLE raw_read = nullptr;
    HANDLE raw_write = nullptr;
    if (CreatePipe(&raw_read, &raw_write, &attributes, 0) == 0) {
        return false;
    }
    read_end.reset(raw_read);
    write_end.reset(raw_write);
    HANDLE parent_handle = child_reads ? write_end.get() : read_end.get();
    if (SetHandleInformation(parent_handle, HANDLE_FLAG_INHERIT, 0) == 0) {
        read_end.reset();
        write_end.reset();
        return false;
    }
    return true;
}

std::wstring utf8_to_wide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(
        CP_UTF8,
        MB_ERR_INVALID_CHARS,
        text.data(),
        static_cast<int>(text.size()),
        nullptr,
        0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8,
            MB_ERR_INVALID_CHARS,
            text.data(),
            static_cast<int>(text.size()),
            result.data(),
            length) == 0) {
        return {};
    }
    return result;
}

class ThreadAttributeList final {
public:
    ThreadAttributeList() = default;
    ThreadAttributeList(const ThreadAttributeList&) = delete;
    ThreadAttributeList& operator=(const ThreadAttributeList&) = delete;

    ~ThreadAttributeList() {
        if (initialized_) {
            DeleteProcThreadAttributeList(list());
        }
    }

    bool initialize() {
        SIZE_T required = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &required);
        if (required == 0) {
            return false;
        }
        storage_ = std::make_unique<unsigned char[]>(required);
        if (InitializeProcThreadAttributeList(
                list(), 1, 0, &required) == 0) {
            storage_.reset();
            return false;
        }
        initialized_ = true;
        return true;
    }

    bool set_handles(HANDLE* handles, DWORD count) {
        return initialized_
            && UpdateProcThreadAttribute(
                   list(),
                   0,
                   PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                   handles,
                   static_cast<SIZE_T>(count) * sizeof(HANDLE),
                   nullptr,
                   nullptr)
                != 0;
    }

    [[nodiscard]] LPPROC_THREAD_ATTRIBUTE_LIST list() noexcept {
        return reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage_.get());
    }

private:
    std::unique_ptr<unsigned char[]> storage_;
    bool initialized_{false};
};

std::string read_pipe(
    HANDLE pipe,
    std::size_t limit,
    bool& truncated,
    const ProcessOutputCallback& callback) {
    std::string result;
    result.reserve(std::min<std::size_t>(limit, 64U * 1024U));
    std::array<char, 16U * 1024U> buffer{};
    DWORD received = 0;
    while (ReadFile(
               pipe,
               buffer.data(),
               static_cast<DWORD>(buffer.size()),
               &received,
               nullptr) != 0) {
        const std::size_t count = static_cast<std::size_t>(received);
        if (callback) {
            try {
                callback(std::string_view(buffer.data(), count));
            } catch (...) {
                // Output observers must not stop the pipe drain.
            }
        }
        if (result.size() < limit) {
            const std::size_t available = limit - result.size();
            const std::size_t keep = std::min(available, count);
            result.append(buffer.data(), keep);
            if (keep < count) {
                truncated = true;
            }
        } else if (count > 0) {
            truncated = true;
        }
    }
    if (truncated) {
        constexpr std::string_view marker = "\n[output truncated]\n";
        if (limit >= marker.size()) {
            if (result.size() > limit - marker.size()) {
                result.resize(limit - marker.size());
            }
            result.append(marker);
        } else if (result.size() > limit) {
            result.resize(limit);
        }
    }
    return result;
}

#endif

}  // namespace

bool ProcessInputBuffer::write(std::string chunk) {
    {
        const std::lock_guard lock(mutex_);
        if (closed_ || broken_) {
            return false;
        }
        if (chunk.size() > max_pending_bytes - pending_bytes_) {
            return false;
        }
        pending_bytes_ += chunk.size();
        chunks_.push_back(std::move(chunk));
    }
    condition_.notify_one();
    return true;
}

void ProcessInputBuffer::close() {
    {
        const std::lock_guard lock(mutex_);
        closed_ = true;
    }
    condition_.notify_all();
}

std::optional<std::string> ProcessInputBuffer::take() {
    std::unique_lock lock(mutex_);
    condition_.wait(lock, [this]() {
        return closed_ || broken_ || !chunks_.empty();
    });
    if (chunks_.empty()) {
        return std::nullopt;
    }
    std::string chunk = std::move(chunks_.front());
    pending_bytes_ -= chunk.size();
    chunks_.pop_front();
    return chunk;
}

void ProcessInputBuffer::fail() {
    {
        const std::lock_guard lock(mutex_);
        closed_ = true;
        broken_ = true;
    }
    condition_.notify_all();
}

std::wstring quote_windows_argument(std::wstring_view argument) {
    if (argument.empty()) {
        return L"\"\"";
    }
    const bool needs_quotes = std::any_of(
        argument.begin(), argument.end(), [](wchar_t value) {
            return value == L' ' || value == L'\t' || value == L'"';
        });
    if (!needs_quotes) {
        return std::wstring(argument);
    }

    std::wstring quoted;
    quoted.push_back(L'"');
    std::size_t backslashes = 0;
    for (wchar_t value : argument) {
        if (value == L'\\') {
            ++backslashes;
            continue;
        }
        if (value == L'"') {
            quoted.append(backslashes * 2U + 1U, L'\\');
            quoted.push_back(L'"');
            backslashes = 0;
            continue;
        }
        quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted.push_back(value);
    }
    quoted.append(backslashes * 2U, L'\\');
    quoted.push_back(L'"');
    return quoted;
}

ProcessResult ProcessRunner::run(const ProcessRequest& request) {
    ProcessResult result;
#ifdef _WIN32
    if (request.executable.empty()) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "executable path is empty";
        return result;
    }

    const std::filesystem::path executable = request.executable;
    if (!executable.is_absolute()) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message =
            "executable must be an absolute path: " + executable.string();
        return result;
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(executable, filesystem_error)) {
        result.error_code =
            (!filesystem_error
             || filesystem_error == std::errc::no_such_file_or_directory)
                ? ErrorCode::not_found
                : ErrorCode::io_error;
        result.error_message = "executable does not exist: " + executable.string();
        return result;
    }
    if (!request.working_directory.empty()
        && !std::filesystem::is_directory(request.working_directory, filesystem_error)) {
        result.error_code =
            (!filesystem_error
             || filesystem_error == std::errc::no_such_file_or_directory)
                ? ErrorCode::not_found
                : ErrorCode::io_error;
        result.error_message =
            "working directory does not exist: " + request.working_directory.string();
        return result;
    }
    if (request.input_stream && !request.standard_input.empty()) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message =
            "standard_input and input_stream cannot be used together";
        return result;
    }

    std::wstring command_line = quote_windows_argument(executable.wstring());
    for (const std::string& argument : request.arguments) {
        const std::wstring wide = utf8_to_wide(argument);
        if (!argument.empty() && wide.empty()) {
            result.error_code = ErrorCode::invalid_argument;
            result.error_message = "an argument is not valid UTF-8";
            return result;
        }
        command_line.push_back(L' ');
        command_line.append(quote_windows_argument(wide));
    }

    UniqueHandle input_read;
    UniqueHandle input_write;
    UniqueHandle output_read;
    UniqueHandle output_write;
    UniqueHandle error_read;
    UniqueHandle error_write;
    if (!create_pipe(input_read, input_write, true)
        || !create_pipe(output_read, output_write, false)
        || !create_pipe(error_read, error_write, false)) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = "CreatePipe failed: " + system_error_text(GetLastError());
        return result;
    }

    ThreadAttributeList attribute_list;
    if (request.executable.empty() || !attribute_list.initialize()) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message =
            "InitializeProcThreadAttributeList failed: " + system_error_text(GetLastError());
        return result;
    }
    HANDLE inherited_handles[] = {
        input_read.get(),
        output_write.get(),
        error_write.get(),
    };
    if (!attribute_list.set_handles(
            inherited_handles,
            static_cast<DWORD>(std::size(inherited_handles)))) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message =
            "UpdateProcThreadAttribute failed: " + system_error_text(GetLastError());
        return result;
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input_read.get();
    startup.StartupInfo.hStdOutput = output_write.get();
    startup.StartupInfo.hStdError = error_write.get();
    startup.lpAttributeList = attribute_list.list();

    PROCESS_INFORMATION process_info{};
    const std::wstring working_directory = request.working_directory.wstring();
    const DWORD creation_flags = CREATE_NO_WINDOW | CREATE_SUSPENDED
                               | CREATE_UNICODE_ENVIRONMENT
                               | EXTENDED_STARTUPINFO_PRESENT;
    const BOOL created = CreateProcessW(
        executable.c_str(),
        command_line.data(),
        nullptr,
        nullptr,
        TRUE,
        creation_flags,
        nullptr,
        working_directory.empty() ? nullptr : working_directory.c_str(),
        &startup.StartupInfo,
        &process_info);
    if (created == 0) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = "CreateProcessW failed: " + system_error_text(GetLastError());
        return result;
    }

    UniqueHandle process(process_info.hProcess);
    UniqueHandle thread(process_info.hThread);
    input_read.reset();
    output_write.reset();
    error_write.reset();

    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = "CreateJobObjectW failed: " + system_error_text(GetLastError());
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
        return result;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_info{};
    job_info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (SetInformationJobObject(
            job.get(),
            JobObjectExtendedLimitInformation,
            &job_info,
            sizeof(job_info)) == 0
        || AssignProcessToJobObject(job.get(), process.get()) == 0) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = "cannot attach process to cleanup job: "
                             + system_error_text(GetLastError());
        TerminateProcess(process.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
        return result;
    }
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        result.error_code = ErrorCode::process_launch_failed;
        result.error_message = "ResumeThread failed: " + system_error_text(GetLastError());
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
        return result;
    }
    result.started = true;

    std::string input = request.standard_input;
    std::shared_ptr<ProcessInputBuffer> input_stream = request.input_stream;
    std::jthread input_thread;
    std::jthread output_thread;
    std::jthread error_thread;
    try {
        input_thread = std::jthread(
            [handle = std::move(input_write),
             input = std::move(input),
             input_stream = std::move(input_stream)]() mutable {
                const auto write_all = [&handle](std::string_view data) {
                    std::size_t offset = 0;
                    while (offset < data.size()) {
                        const std::size_t remaining = data.size() - offset;
                        const DWORD wanted = static_cast<DWORD>(
                            std::min<std::size_t>(remaining, std::numeric_limits<DWORD>::max()));
                        DWORD written = 0;
                        if (WriteFile(
                                handle.get(),
                                data.data() + offset,
                                wanted,
                                &written,
                                nullptr)
                                == 0
                            || written == 0) {
                            return false;
                        }
                        offset += static_cast<std::size_t>(written);
                    }
                    return true;
                };
                if (input_stream) {
                    while (const std::optional<std::string> chunk = input_stream->take()) {
                        if (!write_all(*chunk)) {
                            input_stream->fail();
                            break;
                        }
                    }
                } else {
                    static_cast<void>(write_all(input));
                }
            });

        output_thread = std::jthread(
            [handle = std::move(output_read),
             limit = request.max_output_bytes,
             callback = request.on_standard_output,
             &result]() mutable {
                result.standard_output = read_pipe(
                    handle.get(), limit, result.standard_output_truncated, callback);
            });
        error_thread = std::jthread(
            [handle = std::move(error_read),
             limit = request.max_output_bytes,
             callback = request.on_standard_error,
             &result]() mutable {
                result.standard_error = read_pipe(
                    handle.get(), limit, result.standard_error_truncated, callback);
            });
    } catch (const std::exception& error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot create process pipe thread: " + std::string(error.what());
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
        return result;
    }

    const auto started_at = std::chrono::steady_clock::now();
    DWORD wait_result = WAIT_TIMEOUT;
    ProcessTerminationReason termination = ProcessTerminationReason::exited;
    while (true) {
        DWORD wait_slice = 50U;
        if (request.timeout_milliseconds != 0) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - started_at);
            if (elapsed.count() >= request.timeout_milliseconds) {
                termination = ProcessTerminationReason::timed_out;
                break;
            }
            const auto remaining = static_cast<DWORD>(
                request.timeout_milliseconds
                - static_cast<std::uint32_t>(elapsed.count()));
            wait_slice = std::min(wait_slice, remaining);
        }
        wait_result = WaitForSingleObject(process.get(), wait_slice);
        if (wait_result == WAIT_OBJECT_0) {
            termination = ProcessTerminationReason::exited;
            break;
        }
        if (wait_result == WAIT_FAILED) {
            termination = ProcessTerminationReason::wait_failed;
            break;
        }
        if ((request.cancellation && request.cancellation->load())
            || request.stop_token.stop_requested()) {
            termination = ProcessTerminationReason::cancelled;
            break;
        }
    }
    result.termination_reason = termination;
    result.timed_out = termination == ProcessTerminationReason::timed_out;
    if (termination == ProcessTerminationReason::timed_out) {
        result.error_code = ErrorCode::process_timeout;
    } else if (termination == ProcessTerminationReason::cancelled) {
        result.error_code = ErrorCode::cancelled;
    }
    if (termination == ProcessTerminationReason::wait_failed) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "WaitForSingleObject failed: " + system_error_text(GetLastError());
        TerminateJobObject(job.get(), 1);
        WaitForSingleObject(process.get(), INFINITE);
        return result;
    }
    if (termination == ProcessTerminationReason::timed_out
        || termination == ProcessTerminationReason::cancelled) {
        TerminateJobObject(job.get(), 124);
        WaitForSingleObject(process.get(), INFINITE);
    } else {
        TerminateJobObject(job.get(), 0);
    }
    if (request.input_stream) {
        request.input_stream->fail();
    }

    DWORD exit_code = 0;
    if (GetExitCodeProcess(process.get(), &exit_code) != 0) {
        result.exit_code = static_cast<int>(exit_code);
        if (termination == ProcessTerminationReason::exited && result.exit_code != 0) {
            result.error_code = ErrorCode::execution_failed;
        }
    }
    return result;
#else
    static_cast<void>(request);
    result.error_code = ErrorCode::unsupported;
    result.error_message = "native process execution is not implemented on this platform";
    return result;
#endif
}

}  // namespace crystal::ide
