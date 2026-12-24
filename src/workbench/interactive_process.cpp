#include "crystal/ide/process.hpp"

#include "process_win32.hpp"

#include <algorithm>
#include <chrono>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

namespace crystal::ide {

namespace {

#ifdef _WIN32

using detail::win32::create_pipe;
using detail::win32::system_error_text;
using detail::win32::ThreadAttributeList;
using detail::win32::UniqueHandle;
using detail::win32::utf8_to_wide;

std::wstring build_command_line(const InteractiveProcessRequest& request) {
    std::wstring command_line = quote_windows_argument(request.executable.wstring());
    for (const std::string& argument : request.arguments) {
        const std::wstring wide = utf8_to_wide(argument);
        command_line.push_back(L' ');
        command_line.append(quote_windows_argument(wide));
    }
    return command_line;
}

#endif

}  // namespace

struct InteractiveProcess::Impl {
    struct InputPipe {
        explicit InputPipe(UniqueHandle&& value) : handle(std::move(value)) {}

        UniqueHandle handle;
        std::mutex mutex;
    };

    struct ReadPipe {
        explicit ReadPipe(UniqueHandle&& value) : handle(std::move(value)) {}

        UniqueHandle handle;
        mutable std::mutex mutex;
        bool eof{false};
    };

    mutable std::mutex mutex;
    UniqueHandle process;
    std::shared_ptr<InputPipe> input_write;
    std::shared_ptr<ReadPipe> output_read;
    std::shared_ptr<ReadPipe> error_read;
    UniqueHandle job;
    std::optional<int> exit_code;
    bool started{false};

    void refresh_exit_locked() {
        if (!process) {
            return;
        }
        const DWORD wait = WaitForSingleObject(process.get(), 0);
        if (wait == WAIT_OBJECT_0) {
            DWORD code = 0;
            if (GetExitCodeProcess(process.get(), &code) != 0) {
                exit_code = static_cast<int>(code);
            }
            process.reset();
        }
    }

    [[nodiscard]] bool running_locked() {
        refresh_exit_locked();
        return started && static_cast<bool>(process);
    }

    [[nodiscard]] static bool available(ReadPipe& pipe) {
        const std::lock_guard lock(pipe.mutex);
        if (pipe.handle.get() == nullptr || pipe.handle.get() == INVALID_HANDLE_VALUE
            || pipe.eof) {
            return false;
        }
        DWORD available = 0;
        if (PeekNamedPipe(
                pipe.handle.get(), nullptr, 0, nullptr, &available, nullptr)
            == 0) {
            if (GetLastError() == ERROR_BROKEN_PIPE) {
                pipe.eof = true;
            }
            return false;
        }
        return available > 0;
    }

    [[nodiscard]] static std::string read_available(
        ReadPipe& pipe,
        std::size_t max_bytes) {
        const std::lock_guard lock(pipe.mutex);
        if (pipe.handle.get() == nullptr || pipe.handle.get() == INVALID_HANDLE_VALUE
            || pipe.eof || max_bytes == 0) {
            return {};
        }
        DWORD available = 0;
        if (PeekNamedPipe(
                pipe.handle.get(), nullptr, 0, nullptr, &available, nullptr)
            == 0) {
            if (GetLastError() == ERROR_BROKEN_PIPE) {
                pipe.eof = true;
            }
            return {};
        }
        if (available == 0) {
            return {};
        }
        const DWORD wanted = static_cast<DWORD>(std::min<std::size_t>(
            max_bytes, static_cast<std::size_t>(available)));
        std::string result(static_cast<std::size_t>(wanted), '\0');
        DWORD received = 0;
        if (ReadFile(pipe.handle.get(), result.data(), wanted, &received, nullptr)
            == 0) {
            if (GetLastError() == ERROR_BROKEN_PIPE) {
                pipe.eof = true;
            }
            return {};
        }
        result.resize(static_cast<std::size_t>(received));
        return result;
    }

    [[nodiscard]] Status terminate_locked() {
        if (!started && !job && !process) {
            return {};
        }
        if (job) {
            static_cast<void>(TerminateJobObject(job.get(), 124));
        } else if (process) {
            static_cast<void>(TerminateProcess(process.get(), 124));
        }
        if (process) {
            static_cast<void>(WaitForSingleObject(process.get(), 5000));
            DWORD code = 0;
            if (GetExitCodeProcess(process.get(), &code) != 0) {
                exit_code = static_cast<int>(code);
            }
        }
        input_write.reset();
        output_read.reset();
        error_read.reset();
        process.reset();
        job.reset();
        started = false;
        return {};
    }
};

InteractiveProcess::InteractiveProcess() : impl_(std::make_unique<Impl>()) {}

InteractiveProcess::~InteractiveProcess() {
    const std::lock_guard lock(impl_->mutex);
    static_cast<void>(impl_->terminate_locked());
}

Status InteractiveProcess::start(const InteractiveProcessRequest& request) {
#ifdef _WIN32
    const std::lock_guard lock(impl_->mutex);
    if (impl_->started) {
        return std::unexpected(Error{
            ErrorCode::conflict,
            "interactive process is already started",
        });
    }
    if (request.executable.empty()) {
        return std::unexpected(Error{
            ErrorCode::invalid_argument,
            "executable path is empty",
        });
    }
    if (!request.executable.is_absolute()) {
        return std::unexpected(Error{
            ErrorCode::invalid_argument,
            "executable must be an absolute path",
        });
    }
    std::error_code filesystem_error;
    if (!std::filesystem::is_regular_file(request.executable, filesystem_error)) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "executable does not exist: " + request.executable.string(),
        });
    }
    if (!request.working_directory.empty()
        && !std::filesystem::is_directory(request.working_directory, filesystem_error)) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "working directory does not exist: "
                + request.working_directory.string(),
        });
    }

    const std::wstring command_line = build_command_line(request);
    UniqueHandle input_read;
    UniqueHandle input_write;
    UniqueHandle output_read;
    UniqueHandle output_write;
    UniqueHandle error_read;
    UniqueHandle error_write;
    if (!create_pipe(input_read, input_write, true)
        || !create_pipe(output_read, output_write, false)
        || !create_pipe(error_read, error_write, false)) {
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "CreatePipe failed: " + system_error_text(GetLastError()),
        });
    }

    ThreadAttributeList attributes;
    if (!attributes.initialize()) {
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "InitializeProcThreadAttributeList failed: "
                + system_error_text(GetLastError()),
        });
    }
    HANDLE inherited_handles[] = {
        input_read.get(),
        output_write.get(),
        error_write.get(),
    };
    if (!attributes.set_handles(inherited_handles, 3U)) {
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "UpdateProcThreadAttribute failed: "
                + system_error_text(GetLastError()),
        });
    }

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startup.StartupInfo.hStdInput = input_read.get();
    startup.StartupInfo.hStdOutput = output_write.get();
    startup.StartupInfo.hStdError = error_write.get();
    startup.lpAttributeList = attributes.list();

    std::wstring mutable_command_line = command_line;
    PROCESS_INFORMATION process_info{};
    const std::wstring working_directory = request.working_directory.wstring();
    const DWORD creation_flags = CREATE_NO_WINDOW | CREATE_SUSPENDED
                               | CREATE_UNICODE_ENVIRONMENT
                               | EXTENDED_STARTUPINFO_PRESENT;
    if (CreateProcessW(
            request.executable.c_str(),
            mutable_command_line.data(),
            nullptr,
            nullptr,
            TRUE,
            creation_flags,
            nullptr,
            working_directory.empty() ? nullptr : working_directory.c_str(),
            &startup.StartupInfo,
            &process_info)
        == 0) {
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "CreateProcessW failed: " + system_error_text(GetLastError()),
        });
    }
    UniqueHandle process(process_info.hProcess);
    UniqueHandle thread(process_info.hThread);
    input_read.reset();
    output_write.reset();
    error_write.reset();

    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    if (!job) {
        static_cast<void>(TerminateProcess(process.get(), 1));
        static_cast<void>(WaitForSingleObject(process.get(), 5000));
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "CreateJobObjectW failed: " + system_error_text(GetLastError()),
        });
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION job_info{};
    job_info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (SetInformationJobObject(
            job.get(),
            JobObjectExtendedLimitInformation,
            &job_info,
            sizeof(job_info)) == 0
        || AssignProcessToJobObject(job.get(), process.get()) == 0) {
        static_cast<void>(TerminateProcess(process.get(), 1));
        static_cast<void>(WaitForSingleObject(process.get(), 5000));
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "cannot attach process to cleanup job: "
                + system_error_text(GetLastError()),
        });
    }
    if (ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        static_cast<void>(TerminateJobObject(job.get(), 1));
        static_cast<void>(WaitForSingleObject(process.get(), 5000));
        return std::unexpected(Error{
            ErrorCode::process_launch_failed,
            "ResumeThread failed: " + system_error_text(GetLastError()),
        });
    }

    impl_->input_write =
        std::make_shared<Impl::InputPipe>(std::move(input_write));
    impl_->output_read =
        std::make_shared<Impl::ReadPipe>(std::move(output_read));
    impl_->error_read =
        std::make_shared<Impl::ReadPipe>(std::move(error_read));
    impl_->process = std::move(process);
    impl_->job = std::move(job);
    impl_->exit_code.reset();
    impl_->started = true;
    return {};
#else
    static_cast<void>(request);
    return std::unexpected(Error{
        ErrorCode::unsupported,
        "interactive process execution is not implemented on this platform",
    });
#endif
}

bool InteractiveProcess::started() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->started;
}

bool InteractiveProcess::running() const {
    const std::lock_guard lock(impl_->mutex);
    return impl_->running_locked();
}

Status InteractiveProcess::write_stdin(std::string_view data) {
    std::shared_ptr<Impl::InputPipe> input;
    {
        const std::lock_guard lock(impl_->mutex);
        if (!impl_->running_locked() || !impl_->input_write) {
            return std::unexpected(Error{
                ErrorCode::conflict,
                "interactive process is not running",
            });
        }
        input = impl_->input_write;
    }
    const std::lock_guard lock(input->mutex);
    std::size_t offset = 0;
    while (offset < data.size()) {
        const std::size_t remaining = data.size() - offset;
        const DWORD wanted = static_cast<DWORD>(std::min<std::size_t>(
            remaining,
            static_cast<std::size_t>(std::numeric_limits<DWORD>::max())));
        DWORD written = 0;
        if (WriteFile(
                input->handle.get(),
                data.data() + offset,
                wanted,
                &written,
                nullptr) == 0
            || written == 0) {
            return std::unexpected(Error{
                ErrorCode::io_error,
                "cannot write interactive process stdin: "
                    + system_error_text(GetLastError()),
            });
        }
        offset += static_cast<std::size_t>(written);
    }
    return {};
}

Status InteractiveProcess::close_stdin() {
    const std::lock_guard lock(impl_->mutex);
    impl_->input_write.reset();
    return {};
}

std::string InteractiveProcess::read_stdout(std::size_t max_bytes) {
    std::shared_ptr<Impl::ReadPipe> output;
    {
        const std::lock_guard lock(impl_->mutex);
        output = impl_->output_read;
    }
    return output ? Impl::read_available(*output, max_bytes) : std::string{};
}

std::string InteractiveProcess::read_stderr(std::size_t max_bytes) {
    std::shared_ptr<Impl::ReadPipe> error;
    {
        const std::lock_guard lock(impl_->mutex);
        error = impl_->error_read;
    }
    return error ? Impl::read_available(*error, max_bytes) : std::string{};
}

bool InteractiveProcess::wait_for_io(std::chrono::milliseconds timeout) {
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (true) {
        {
            std::shared_ptr<Impl::ReadPipe> output;
            std::shared_ptr<Impl::ReadPipe> error;
            const std::lock_guard lock(impl_->mutex);
            if (!impl_->running_locked()) {
                return true;
            }
            output = impl_->output_read;
            error = impl_->error_read;
            if ((output && Impl::available(*output))
                || (error && Impl::available(*error))) {
                return true;
            }
        }
        const auto now = std::chrono::steady_clock::now();
        if (now >= deadline) {
            return false;
        }
        const auto remaining =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now);
        std::this_thread::sleep_for(std::min(remaining, std::chrono::milliseconds(10)));
    }
}

std::optional<int> InteractiveProcess::exit_code() const {
    const std::lock_guard lock(impl_->mutex);
    impl_->refresh_exit_locked();
    return impl_->exit_code;
}

Status InteractiveProcess::terminate() {
    const std::lock_guard lock(impl_->mutex);
    return impl_->terminate_locked();
}

}  // namespace crystal::ide
