#include "platform_adapter.hpp"

#include <atomic>
#include <system_error>
#include <thread>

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
        if (io_event == nullptr || stop_event == nullptr) {
            error = "cannot create directory watcher events";
            close_handles();
            return false;
        }
        overlapped = {};
        overlapped.hEvent = io_event;
        changed.store(false);
        failed.store(false);
        active.store(true);
        worker = std::jthread([this]() { run(); });
        return true;
    }

    void stop() noexcept {
        if (!active.exchange(false)) {
            close_handles();
            return;
        }
        if (stop_event != nullptr) {
            SetEvent(stop_event);
        }
        if (worker.joinable()) {
            worker.join();
        }
        close_handles();
    }

    void run() noexcept {
        std::array<unsigned char, 32U * 1024U> buffer{};
        while (active.load()) {
            if (WaitForSingleObject(stop_event, 0) == WAIT_OBJECT_0) {
                return;
            }
            ResetEvent(io_event);
            overlapped.Internal = 0;
            overlapped.InternalHigh = 0;
            overlapped.Offset = 0;
            overlapped.OffsetHigh = 0;
            DWORD bytes = 0;
            const BOOL started = ReadDirectoryChangesW(
                directory,
                buffer.data(),
                static_cast<DWORD>(buffer.size()),
                TRUE,
                FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME,
                &bytes,
                &overlapped,
                nullptr);
            const DWORD read_error = GetLastError();
            if (started == 0 && read_error != ERROR_IO_PENDING) {
                failed.store(true);
                return;
            }
            const HANDLE waits[] = {stop_event, io_event};
            const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
            if (wait == WAIT_OBJECT_0) {
                CancelIoEx(directory, &overlapped);
                WaitForSingleObject(io_event, INFINITE);
                return;
            }
            if (wait != WAIT_OBJECT_0 + 1) {
                failed.store(true);
                return;
            }
            DWORD transferred = 0;
            if (GetOverlappedResult(directory, &overlapped, &transferred, FALSE) == 0) {
                if (GetLastError() != ERROR_OPERATION_ABORTED) {
                    failed.store(true);
                }
                return;
            }
            inspect_notifications(buffer.data(), transferred);
        }
    }

    void inspect_notifications(const unsigned char* buffer, DWORD bytes) noexcept {
        if (bytes == 0 || changed.load() || failed.load()) {
            return;
        }
        const unsigned char* current = buffer;
        const unsigned char* end = buffer + bytes;
        while (current < end) {
            if (end - current < static_cast<std::ptrdiff_t>(sizeof(FILE_NOTIFY_INFORMATION))) {
                failed.store(true);
                return;
            }
            const auto* information =
                reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(current);
            const auto* filename =
                reinterpret_cast<const unsigned char*>(information->FileName);
            if (information->FileNameLength % sizeof(wchar_t) != 0
                || filename < current || filename > end
                || information->FileNameLength > end - filename) {
                failed.store(true);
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
                changed.store(true);
                return;
            }
            if (information->NextEntryOffset == 0) {
                return;
            }
            if (information->NextEntryOffset > end - current) {
                failed.store(true);
                return;
            }
            current += information->NextEntryOffset;
        }
    }

    void close_handles() noexcept {
        if (directory != INVALID_HANDLE_VALUE) {
            CloseHandle(directory);
            directory = INVALID_HANDLE_VALUE;
        }
        if (io_event != nullptr) {
            CloseHandle(io_event);
            io_event = nullptr;
        }
        if (stop_event != nullptr) {
            CloseHandle(stop_event);
            stop_event = nullptr;
        }
    }

    HANDLE directory{INVALID_HANDLE_VALUE};
    HANDLE io_event{nullptr};
    HANDLE stop_event{nullptr};
    OVERLAPPED overlapped{};
    std::atomic<bool> active{false};
    std::atomic<bool> changed{false};
    std::atomic<bool> failed{false};
    std::jthread worker;
#else
    bool start(const std::filesystem::path&, std::string& error) {
        error = "directory watching is not implemented on this platform";
        return false;
    }
    void stop() noexcept {}
    std::atomic<bool> active{false};
    std::atomic<bool> changed{false};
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

bool DirectoryChangeWatcher::changed() const noexcept {
    return impl_->changed.load() || impl_->failed.load();
}

bool DirectoryChangeWatcher::failed() const noexcept {
    return impl_->failed.load();
}

}  // namespace crystal::ide::platform
