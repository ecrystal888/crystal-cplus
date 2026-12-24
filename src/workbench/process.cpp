#include "crystal/ide/process.hpp"
#include "process_win32.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <iterator>
#include <limits>
#include <memory>
#include <set>
#include <system_error>
#include <thread>
#include <utility>

namespace crystal::ide {

namespace {

#ifdef _WIN32

using detail::win32::create_pipe;
using detail::win32::system_error_text;
using detail::win32::ThreadAttributeList;
using detail::win32::UniqueHandle;
using detail::win32::utf8_to_wide;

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

struct EnvironmentBlock {
    std::wstring key;
    std::wstring value;
    bool complete{false};
};

bool names_equal_case_insensitive(
    std::wstring_view left,
    std::wstring_view right) {
    return CompareStringOrdinal(
               left.data(),
               static_cast<int>(left.size()),
               right.data(),
               static_cast<int>(right.size()),
               TRUE)
        == CSTR_EQUAL;
}

bool build_environment_block(
    const std::vector<std::pair<std::string, std::string>>& overrides,
    std::wstring& output,
    std::string& error) {
    if (overrides.empty()) {
        return true;
    }

    LPWCH environment = GetEnvironmentStringsW();
    if (environment == nullptr) {
        error = "GetEnvironmentStringsW failed: "
              + system_error_text(GetLastError());
        return false;
    }
    struct EnvironmentGuard {
        LPWCH value;
        ~EnvironmentGuard() {
            static_cast<void>(FreeEnvironmentStringsW(value));
        }
    } guard{environment};

    std::vector<EnvironmentBlock> entries;
    for (const wchar_t* cursor = environment; *cursor != L'\0';) {
        const std::wstring raw(cursor);
        cursor += raw.size() + 1U;
        const std::size_t separator = raw.find(L'=', raw.empty() ? 0U : 1U);
        if (separator == std::wstring::npos) {
            error = "current Windows environment contains a malformed entry";
            return false;
        }
        if (separator == 0) {
            entries.push_back(EnvironmentBlock{
                .key = raw,
                .value = {},
                .complete = true,
            });
        } else {
            entries.push_back(EnvironmentBlock{
                .key = raw.substr(0, separator),
                .value = raw.substr(separator + 1U),
                .complete = false,
            });
        }
    }

    std::set<std::wstring> override_names;
    for (const auto& [name, value] : overrides) {
        if (name.empty() || name.find('\0') != std::string::npos
            || name.find('=') != std::string::npos
            || value.find('\0') != std::string::npos) {
            error = "environment override has an invalid name or value";
            return false;
        }
        const std::wstring wide_name = utf8_to_wide(name);
        const std::wstring wide_value = utf8_to_wide(value);
        if (wide_name.empty() || (!value.empty() && wide_value.empty())) {
            error = "environment override is not valid UTF-8";
            return false;
        }
        const bool duplicate = std::any_of(
            override_names.begin(),
            override_names.end(),
            [&wide_name](const std::wstring& existing) {
                return names_equal_case_insensitive(existing, wide_name);
            });
        if (duplicate) {
            error = "duplicate environment override name";
            return false;
        }
        override_names.insert(wide_name);

        auto existing = std::find_if(
            entries.begin(),
            entries.end(),
            [&wide_name](const EnvironmentBlock& entry) {
                return !entry.complete
                    && names_equal_case_insensitive(entry.key, wide_name);
            });
        if (existing == entries.end()) {
            entries.push_back(EnvironmentBlock{
                .key = wide_name,
                .value = wide_value,
                .complete = false,
            });
        } else {
            existing->value = wide_value;
        }
    }

    std::vector<std::wstring> serialized;
    serialized.reserve(entries.size());
    for (const EnvironmentBlock& entry : entries) {
        serialized.push_back(
            entry.complete ? entry.key : entry.key + L"=" + entry.value);
    }
    std::sort(
        serialized.begin(),
        serialized.end(),
        [](const std::wstring& left, const std::wstring& right) {
            return CompareStringOrdinal(
                       left.data(),
                       static_cast<int>(left.size()),
                       right.data(),
                       static_cast<int>(right.size()),
                       TRUE)
                == CSTR_LESS_THAN;
        });

    constexpr std::size_t max_environment_characters = 1024U * 1024U;
    output.clear();
    for (const std::wstring& entry : serialized) {
        if (entry.size() + 2U > max_environment_characters
            || output.size() > max_environment_characters - entry.size() - 2U) {
            error = "environment block exceeds the configured size limit";
            return false;
        }
        output.append(entry);
        output.push_back(L'\0');
    }
    output.push_back(L'\0');
    return true;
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

    std::wstring environment_block;
    if (!build_environment_block(
            request.environment_overrides, environment_block, result.error_message)) {
        result.error_code = ErrorCode::invalid_argument;
        return result;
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
        environment_block.empty() ? nullptr : environment_block.data(),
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
