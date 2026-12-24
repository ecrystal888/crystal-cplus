#include "platform_adapter.hpp"

#include <algorithm>
#include <array>
#include <system_error>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#include <knownfolders.h>
#include <shlobj.h>
#include <sddl.h>
#endif

namespace crystal::ide::platform {

namespace {

bool is_ascii_path(const std::filesystem::path& path) {
    const std::u8string value = path.u8string();
    return std::all_of(value.begin(), value.end(), [](char8_t character) {
        return static_cast<unsigned char>(character) < 0x80U;
    });
}

void add_temporary_root(
    std::vector<std::filesystem::path>& roots,
    const std::filesystem::path& candidate) {
    if (candidate.empty() || !candidate.is_absolute() || !is_ascii_path(candidate)) {
        return;
    }
    std::error_code error;
    if (!std::filesystem::is_directory(candidate, error) || error) {
        return;
    }
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(candidate.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES
        || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        return;
    }
#endif
    const auto duplicate = std::any_of(
        roots.begin(), roots.end(), [&candidate](const auto& existing) {
            return paths_equal_case_insensitive(existing, candidate);
        });
    if (!duplicate) {
        roots.push_back(candidate);
    }
}

#ifdef _WIN32
void add_short_temporary_root(
    std::vector<std::filesystem::path>& roots,
    const std::filesystem::path& preferred) {
    const DWORD required = GetShortPathNameW(preferred.c_str(), nullptr, 0);
    if (required == 0) {
        return;
    }
    std::wstring shortened(required, L'\0');
    const DWORD length = GetShortPathNameW(
        preferred.c_str(), shortened.data(), required);
    if (length == 0 || length >= required) {
        return;
    }
    shortened.resize(length);
    add_temporary_root(
        roots, std::filesystem::path(std::move(shortened)));
}

std::filesystem::path known_program_data_root() {
    PWSTR value = nullptr;
    const HRESULT result = SHGetKnownFolderPath(
        FOLDERID_ProgramData, KF_FLAG_DEFAULT, nullptr, &value);
    if (FAILED(result) || value == nullptr) {
        return {};
    }
    std::filesystem::path path(value);
    CoTaskMemFree(value);
    return path;
}

bool create_private_directory_security_attributes(
    SECURITY_ATTRIBUTES& attributes,
    PSECURITY_DESCRIPTOR& descriptor,
    std::string& error) {
    static constexpr wchar_t private_dacl[] =
        L"D:P(A;OICI;FA;;;OW)(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)";
    descriptor = nullptr;
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(
            private_dacl, SDDL_REVISION_1, &descriptor, nullptr)
        == 0) {
        error = "cannot construct private temporary directory security descriptor: "
              + std::error_code(
                    static_cast<int>(GetLastError()), std::system_category())
                    .message();
        return false;
    }
    attributes = SECURITY_ATTRIBUTES{
        .nLength = sizeof(SECURITY_ATTRIBUTES),
        .lpSecurityDescriptor = descriptor,
        .bInheritHandle = FALSE,
    };
    return true;
}
#endif

}  // namespace

std::string utf8_from_wide(std::wstring_view text) {
#ifdef _WIN32
    if (text.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return std::string(text.begin(), text.end());
#endif
}

std::string secure_random_hex(std::size_t bytes) {
#ifdef _WIN32
    if (bytes == 0) {
        return {};
    }
    std::string result;
    result.reserve(bytes * 2U);
    constexpr char digits[] = "0123456789abcdef";
    std::array<unsigned char, 32> buffer{};
    while (result.size() < bytes * 2U) {
        const std::size_t chunk = std::min(buffer.size(), bytes - result.size() / 2U);
        if (BCryptGenRandom(
                nullptr,
                buffer.data(),
                static_cast<ULONG>(chunk),
                BCRYPT_USE_SYSTEM_PREFERRED_RNG)
            != 0) {
            return {};
        }
        for (std::size_t index = 0; index < chunk; ++index) {
            result.push_back(digits[(buffer[index] >> 4U) & 0x0FU]);
            result.push_back(digits[buffer[index] & 0x0FU]);
        }
    }
    return result;
#else
    return {};
#endif
}

std::filesystem::path create_private_temporary_directory(
    std::string_view prefix,
    std::string& error) {
    std::error_code filesystem_error;
    std::vector<std::filesystem::path> roots;
    const std::filesystem::path preferred =
        std::filesystem::temp_directory_path(filesystem_error);
    if (!filesystem_error) {
        add_temporary_root(roots, preferred);
#ifdef _WIN32
        if (!is_ascii_path(preferred)) {
            add_short_temporary_root(roots, preferred);
        }
#endif
    }
#ifdef _WIN32
    if (roots.empty()) {
        add_temporary_root(roots, known_program_data_root());
    }
#endif
    if (roots.empty()) {
        error = "cannot locate a writable ASCII temporary directory";
        return {};
    }

#ifdef _WIN32
    SECURITY_ATTRIBUTES private_attributes{};
    PSECURITY_DESCRIPTOR security_descriptor = nullptr;
    if (!create_private_directory_security_attributes(
            private_attributes, security_descriptor, error)) {
        return {};
    }
    struct SecurityDescriptorGuard {
        PSECURITY_DESCRIPTOR value;
        ~SecurityDescriptorGuard() {
            if (value != nullptr) {
                static_cast<void>(LocalFree(value));
            }
        }
    } descriptor_guard{security_descriptor};
#endif

    for (const std::filesystem::path& root : roots) {
        for (int attempt = 0; attempt < 32; ++attempt) {
            const std::string nonce = secure_random_hex(16);
            if (nonce.empty()) {
                error = "cannot generate secure temporary directory name";
                return {};
            }
            const std::filesystem::path candidate =
                root / (std::string(prefix) + nonce);
#ifdef _WIN32
            if (CreateDirectoryW(
                    candidate.c_str(), &private_attributes)
                == 0) {
                const DWORD create_error = GetLastError();
                if (create_error == ERROR_ALREADY_EXISTS) {
                    continue;
                }
                if (create_error == ERROR_ACCESS_DENIED) {
                    break;
                }
                error = "cannot create private temporary directory: "
                      + std::error_code(
                            static_cast<int>(create_error), std::system_category())
                            .message();
                return {};
            }
            const DWORD attributes = GetFileAttributesW(candidate.c_str());
            if (attributes == INVALID_FILE_ATTRIBUTES
                || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                std::filesystem::remove(candidate, filesystem_error);
                error = "temporary path is not a private directory";
                return {};
            }
#else
            if (!std::filesystem::create_directory(candidate, filesystem_error)) {
                if (!filesystem_error) {
                    continue;
                }
                error = filesystem_error.message();
                return {};
            }
#endif
            return candidate;
        }
    }
    error = "cannot allocate unique ASCII temporary directory";
    return {};
}

bool replace_file(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::string& error) {
#ifdef _WIN32
    if (MoveFileExW(
            source.c_str(),
            destination.c_str(),
            MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED | MOVEFILE_WRITE_THROUGH)
        == 0) {
        error = std::error_code(
                    static_cast<int>(GetLastError()), std::system_category())
                    .message();
        return false;
    }
    return true;
#else
    std::error_code filesystem_error;
    std::filesystem::rename(source, destination, filesystem_error);
    if (filesystem_error) {
        error = filesystem_error.message();
        return false;
    }
    return true;
#endif
}

bool same_file_identity(
    const std::filesystem::path& left,
    const std::filesystem::path& right,
    bool& same,
    std::string& error) {
#ifdef _WIN32
    struct Identity {
        DWORD volume;
        DWORD high;
        DWORD low;
    };
    const auto identity = [](const std::filesystem::path& path, Identity& value) {
        HANDLE handle = CreateFileW(
            path.c_str(),
            FILE_READ_ATTRIBUTES,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        BY_HANDLE_FILE_INFORMATION information{};
        const BOOL success = GetFileInformationByHandle(handle, &information);
        CloseHandle(handle);
        if (success == 0) {
            return false;
        }
        value = {
            information.dwVolumeSerialNumber,
            information.nFileIndexHigh,
            information.nFileIndexLow,
        };
        return true;
    };
    Identity left_identity{};
    Identity right_identity{};
    if (!identity(left, left_identity) || !identity(right, right_identity)) {
        error = "cannot obtain source and output file identities";
        return false;
    }
    same = left_identity.volume == right_identity.volume
        && left_identity.high == right_identity.high
        && left_identity.low == right_identity.low;
    return true;
#else
    std::error_code filesystem_error;
    same = std::filesystem::equivalent(left, right, filesystem_error);
    if (filesystem_error) {
        error = filesystem_error.message();
        return false;
    }
    return true;
#endif
}

bool paths_equal_case_insensitive(
    const std::filesystem::path& left,
    const std::filesystem::path& right) {
#ifdef _WIN32
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
#else
    return left == right;
#endif
}

bool validate_contained_path(
    const std::filesystem::path& root,
    const std::filesystem::path& candidate,
    std::string& error) {
    const std::filesystem::path relative = candidate.lexically_relative(root);
    if (relative.empty() && candidate.lexically_normal() != root.lexically_normal()) {
        error = "path is outside project root";
        return false;
    }
    std::filesystem::path current = root;
    for (const auto& component : relative) {
        if (component == "..") {
            error = "path escapes project root";
            return false;
        }
        if (component == ".") {
            continue;
        }
        current /= component;
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const DWORD code = GetLastError();
            if (code == ERROR_FILE_NOT_FOUND || code == ERROR_PATH_NOT_FOUND) {
                continue;
            }
            error = std::error_code(static_cast<int>(code), std::system_category()).message();
            return false;
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "project path contains a junction or symbolic link";
            return false;
        }
#else
        std::error_code status_error;
        if (std::filesystem::is_symlink(
                std::filesystem::symlink_status(current, status_error))) {
            error = "project path contains a symbolic link";
            return false;
        }
#endif
    }
    return true;
}

bool ensure_safe_directory(
    const std::filesystem::path& root,
    const std::filesystem::path& directory,
    std::string& error) {
    if (!validate_contained_path(root, directory, error)) {
        return false;
    }
    std::filesystem::path current = root;
    for (const auto& component : directory.lexically_relative(root)) {
        if (component == ".") {
            continue;
        }
        current /= component;
#ifdef _WIN32
        if (CreateDirectoryW(current.c_str(), nullptr) == 0) {
            const DWORD code = GetLastError();
            if (code != ERROR_ALREADY_EXISTS) {
                error = std::error_code(
                            static_cast<int>(code), std::system_category())
                            .message();
                return false;
            }
        }
        const DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES
            || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0
            || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "project build directory is not a safe directory";
            return false;
        }
#else
        std::error_code create_error;
        std::filesystem::create_directory(current, create_error);
        if (create_error) {
            error = create_error.message();
            return false;
        }
#endif
    }
    return true;
}

bool tree_contains_reparse_point(
    const std::filesystem::path& root,
    std::filesystem::path& offending_path,
    std::string& error) {
    std::error_code filesystem_error;
    std::filesystem::recursive_directory_iterator iterator(
        root,
        std::filesystem::directory_options::skip_permission_denied,
        filesystem_error);
    const std::filesystem::recursive_directory_iterator end;
    while (!filesystem_error && iterator != end) {
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(iterator->path().c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES
            && (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            offending_path = iterator->path();
            return true;
        }
#else
        if (iterator->is_symlink(filesystem_error)) {
            offending_path = iterator->path();
            return true;
        }
#endif
        iterator.increment(filesystem_error);
    }
    if (filesystem_error) {
        error = filesystem_error.message();
    }
    return false;
}

FileLock::~FileLock() {
    release();
}

bool FileLock::acquire(
    const std::filesystem::path& path,
    std::string& error,
    std::string& busy_error) {
    release();
#ifdef _WIN32
    const DWORD existing = GetFileAttributesW(path.c_str());
    if (existing != INVALID_FILE_ATTRIBUTES
        && (existing & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "lock path is a reparse point";
        return false;
    }
    HANDLE handle = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        0,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        const DWORD code = GetLastError();
        if (code == ERROR_SHARING_VIOLATION || code == ERROR_LOCK_VIOLATION) {
            error = busy_error;
        } else {
            error = std::error_code(static_cast<int>(code), std::system_category())
                        .message();
        }
        return false;
    }
    handle_ = reinterpret_cast<std::uintptr_t>(handle);
    return true;
#else
    std::error_code filesystem_error;
    if (!std::filesystem::create_directory(path, filesystem_error)) {
        error = busy_error;
        return false;
    }
    handle_ = 1;
    return true;
#endif
}

void FileLock::release() noexcept {
#ifdef _WIN32
    if (handle_ != 0) {
        CloseHandle(reinterpret_cast<HANDLE>(handle_));
        handle_ = 0;
    }
#else
    handle_ = 0;
#endif
}

}  // namespace crystal::ide::platform
