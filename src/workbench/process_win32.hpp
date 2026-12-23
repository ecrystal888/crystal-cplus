#pragma once

#ifdef _WIN32

#include <windows.h>

#include <algorithm>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

namespace crystal::ide::detail::win32 {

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

inline std::string system_error_text(DWORD error) {
    return std::error_code(static_cast<int>(error), std::system_category()).message();
}

inline bool create_pipe(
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

inline std::wstring utf8_to_wide(std::string_view text) {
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
        if (InitializeProcThreadAttributeList(list(), 1, 0, &required) == 0) {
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

}  // namespace crystal::ide::detail::win32

#endif
