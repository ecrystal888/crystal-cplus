#include "platform_adapter.hpp"

#include <atomic>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <array>
#include <windows.h>
#endif

namespace crystal::ide::platform {

struct DirectoryChangeWatcher::Impl {
#ifdef _WIN32
    ~Impl() {
        stop();
    }

    bool start(const std::filesystem::path& root, std::string& error) {
        stop();
        directory = CreateFileW(
            root.c_str(),
            FILE_LIST_DIRECTORY,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED,
            nullptr);
        if (directory == INVALID_HANDLE_VALUE) {
            error = "cannot open project directory for watching: "
                  + std::error_code(static_cast<int>(GetLastError()), std::system_category())
                        .message();
            return false;
        }
        io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        ready_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        check_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        checked_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (io_event == nullptr || stop_event == nullptr || ready_event == nullptr
            || check_event == nullptr || checked_event == nullptr) {
            error = "cannot create directory watcher events";
            close_handles();
            return false;
        }
        overlapped = {};
        overlapped.hEvent = io_event;
        changed_flag.store(false);
        failed.store(false);
        ready_ok.store(false);
        {
            const std::lock_guard lock(startup_mutex);
            startup_error.clear();
        }
        active.store(true);
        worker = std::jthread([this]() { run(); });

        const DWORD ready = WaitForSingleObject(ready_event, 5000);
        if (ready != WAIT_OBJECT_0 || !ready_ok.load()) {
            {
                const std::lock_guard lock(startup_mutex);
                error = startup_error.empty()
                            ? "directory watcher did not become ready"
                            : startup_error;
            }
            stop();
            return false;
        }
        return true;
    }

    void stop() noexcept {
        active.store(false);
        if (stop_event != nullptr) {
            SetEvent(stop_event);
        }
        if (check_event != nullptr) {
            SetEvent(check_event);
        }
        if (worker.joinable()) {
            worker.join();
        }
        close_handles();
    }

    [[nodiscard]] bool changed() noexcept {
        if (changed_flag.load() || failed.load()) {
            return true;
        }
        if (!active.load()) {
            return false;
        }
        const std::lock_guard check_lock(check_mutex);
        if (changed_flag.load() || failed.load()) {
            return true;
        }
        if (check_event == nullptr || checked_event == nullptr) {
            return true;
        }
        ResetEvent(checked_event);
        SetEvent(check_event);
        if (WaitForSingleObject(checked_event, 5000) != WAIT_OBJECT_0) {
            failed.store(true);
            return true;
        }
        return changed_flag.load() || failed.load();
    }

    void run() noexcept {
        if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
            signal_ready(false, "directory watcher stopped before arming");
            return;
        }
        std::string error;
        if (!begin_read(error)) {
            failed.store(true);
            signal_ready(false, error);
            return;
        }
        pending = true;
        signal_ready(true, {});

        while (active.load()) {
            const HANDLE waits[] = {stop_event, io_event, check_event};
            const DWORD wait = WaitForMultipleObjects(3, waits, FALSE, INFINITE);
            if (wait == WAIT_OBJECT_0) {
                if (pending) {
                    CancelIoEx(directory, &overlapped);
                    WaitForSingleObject(io_event, INFINITE);
                    pending = false;
                }
                SetEvent(checked_event);
                return;
            }
            if (wait == WAIT_OBJECT_0 + 1) {
                if (!complete_read()) {
                    SetEvent(checked_event);
                    return;
                }
                if (!active.load()) {
                    SetEvent(checked_event);
                    return;
                }
                if (!begin_read(error)) {
                    mark_runtime_failure(std::move(error));
                    SetEvent(checked_event);
                    return;
                }
                pending = true;
                continue;
            }
            if (wait == WAIT_OBJECT_0 + 2) {
                if (WaitForSingleObject(io_event, 0) == WAIT_OBJECT_0) {
                    if (!complete_read()) {
                        SetEvent(checked_event);
                        return;
                    }
                    if (!active.load()) {
                        SetEvent(checked_event);
                        return;
                    }
                    if (!begin_read(error)) {
                        mark_runtime_failure(std::move(error));
                        SetEvent(checked_event);
                        return;
                    }
                    pending = true;
                }
                ResetEvent(check_event);
                SetEvent(checked_event);
                continue;
            }
            mark_runtime_failure("directory watcher wait failed");
            SetEvent(checked_event);
            return;
        }
    }

    bool begin_read(std::string& error) noexcept {
        ResetEvent(io_event);
        overlapped.Internal = 0;
        overlapped.InternalHigh = 0;
        overlapped.Offset = 0;
        overlapped.OffsetHigh = 0;
        const BOOL started = ReadDirectoryChangesW(
            directory,
            notification_buffer.data(),
            static_cast<DWORD>(notification_buffer.size()),
            TRUE,
            FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
            nullptr,
            &overlapped,
            nullptr);
        if (started == 0) {
            const DWORD read_error = GetLastError();
            if (read_error != ERROR_IO_PENDING) {
                error = "ReadDirectoryChangesW failed: "
                      + std::error_code(
                            static_cast<int>(read_error), std::system_category())
                            .message();
                return false;
            }
        }
        return true;
    }

    bool complete_read() noexcept {
        DWORD transferred = 0;
        if (GetOverlappedResult(directory, &overlapped, &transferred, FALSE) == 0) {
            const DWORD result_error = GetLastError();
            if (result_error != ERROR_OPERATION_ABORTED) {
                mark_runtime_failure(
                    "ReadDirectoryChangesW completion failed: "
                    + std::error_code(
                          static_cast<int>(result_error), std::system_category())
                          .message());
            }
            pending = false;
            return false;
        }
        pending = false;
        if (transferred == 0) {
            changed_flag.store(true);
            mark_runtime_failure(
                "directory watcher notification buffer overflowed");
            return false;
        }
        inspect_notifications(transferred);
        return !failed.load();
    }

    void inspect_notifications(DWORD bytes) noexcept {
        if (changed_flag.load()) {
            return;
        }
        const unsigned char* buffer = notification_buffer.data();
        const unsigned char* current = buffer;
        const unsigned char* end = buffer + bytes;
        while (current < end) {
            if (end - current
                < static_cast<std::ptrdiff_t>(sizeof(FILE_NOTIFY_INFORMATION))) {
                mark_runtime_failure("directory watcher returned a truncated record");
                return;
            }
            const auto* information =
                reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(current);
            const auto* filename =
                reinterpret_cast<const unsigned char*>(information->FileName);
            if (information->FileNameLength % sizeof(wchar_t) != 0
                || filename < current || filename > end
                || information->FileNameLength > end - filename) {
                mark_runtime_failure("directory watcher returned an invalid record");
                return;
            }
            const std::size_t characters =
                static_cast<std::size_t>(information->FileNameLength) / sizeof(wchar_t);
            const std::filesystem::path relative(
                std::wstring(information->FileName, characters));
            const auto first = relative.begin();
            const bool ignored = first != relative.end()
                              && (*first == L".crystal-build" || *first == L".git");
            if (!ignored) {
                changed_flag.store(true);
                return;
            }
            if (information->NextEntryOffset == 0) {
                return;
            }
            const std::size_t remaining = static_cast<std::size_t>(end - current);
            if (information->NextEntryOffset > remaining) {
                mark_runtime_failure("directory watcher returned an invalid record offset");
                return;
            }
            current += information->NextEntryOffset;
        }
    }

    void signal_ready(bool success, std::string error) noexcept {
        {
            const std::lock_guard lock(startup_mutex);
            if (!success) {
                startup_error = std::move(error);
            }
            ready_ok.store(success);
        }
        SetEvent(ready_event);
    }

    void mark_runtime_failure(std::string error) noexcept {
        {
            const std::lock_guard lock(startup_mutex);
            if (startup_error.empty()) {
                startup_error = std::move(error);
            }
        }
        failed.store(true);
    }

    void close_handles() noexcept {
        if (directory != INVALID_HANDLE_VALUE) {
            CloseHandle(directory);
            directory = INVALID_HANDLE_VALUE;
        }
        for (HANDLE* event : {&io_event, &stop_event, &ready_event,
                              &check_event, &checked_event}) {
            if (*event != nullptr) {
                CloseHandle(*event);
                *event = nullptr;
            }
        }
        pending = false;
    }

    HANDLE directory{INVALID_HANDLE_VALUE};
    HANDLE io_event{nullptr};
    HANDLE stop_event{nullptr};
    HANDLE ready_event{nullptr};
    HANDLE check_event{nullptr};
    HANDLE checked_event{nullptr};
    OVERLAPPED overlapped{};
    std::array<unsigned char, 32U * 1024U> notification_buffer{};
    bool pending{false};
    std::atomic<bool> active{false};
    std::atomic<bool> changed_flag{false};
    std::atomic<bool> failed{false};
    std::atomic<bool> ready_ok{false};
    mutable std::mutex check_mutex;
    std::mutex startup_mutex;
    std::string startup_error;
    std::jthread worker;
#else
    bool start(const std::filesystem::path&, std::string& error) {
        error = "directory watching is not implemented on this platform";
        return false;
    }
    void stop() noexcept {}
    bool changed() noexcept { return false; }
    std::atomic<bool> active{false};
    std::atomic<bool> changed_flag{false};
    std::atomic<bool> failed{false};
#endif
};

DirectoryChangeWatcher::DirectoryChangeWatcher()
    : impl_(std::make_unique<Impl>()) {}

DirectoryChangeWatcher::~DirectoryChangeWatcher() = default;

bool DirectoryChangeWatcher::start(
    const std::filesystem::path& root,
    std::string& error) {
    return impl_->start(root, error);
}

void DirectoryChangeWatcher::stop() noexcept {
    impl_->stop();
}

bool DirectoryChangeWatcher::active() const noexcept {
    return impl_->active.load();
}

bool DirectoryChangeWatcher::changed() noexcept {
    return impl_->changed();
}

bool DirectoryChangeWatcher::failed() const noexcept {
    return impl_->failed.load();
}

}  // namespace crystal::ide::platform
