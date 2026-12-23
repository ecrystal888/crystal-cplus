#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace crystal::ide::platform {

[[nodiscard]] std::string utf8_from_wide(std::wstring_view text);
[[nodiscard]] std::string secure_random_hex(std::size_t bytes);
[[nodiscard]] std::filesystem::path create_private_temporary_directory(
    std::string_view prefix,
    std::string& error);
[[nodiscard]] bool replace_file(
    const std::filesystem::path& source,
    const std::filesystem::path& destination,
    std::string& error);
[[nodiscard]] bool same_file_identity(
    const std::filesystem::path& left,
    const std::filesystem::path& right,
    bool& same,
    std::string& error);
[[nodiscard]] bool paths_equal_case_insensitive(
    const std::filesystem::path& left,
    const std::filesystem::path& right);
[[nodiscard]] bool validate_contained_path(
    const std::filesystem::path& root,
    const std::filesystem::path& candidate,
    std::string& error);
[[nodiscard]] bool ensure_safe_directory(
    const std::filesystem::path& root,
    const std::filesystem::path& directory,
    std::string& error);
[[nodiscard]] bool tree_contains_reparse_point(
    const std::filesystem::path& root,
    std::filesystem::path& offending_path,
    std::string& error);

class FileLock final {
public:
    FileLock() = default;
    FileLock(const FileLock&) = delete;
    FileLock& operator=(const FileLock&) = delete;
    ~FileLock();

    [[nodiscard]] bool acquire(
        const std::filesystem::path& path,
        std::string& error,
        std::string& busy_error);
    void release() noexcept;

private:
    std::uintptr_t handle_{0};
};

class DirectoryChangeWatcher final {
public:
    DirectoryChangeWatcher();
    DirectoryChangeWatcher(const DirectoryChangeWatcher&) = delete;
    DirectoryChangeWatcher& operator=(const DirectoryChangeWatcher&) = delete;
    ~DirectoryChangeWatcher();

    [[nodiscard]] bool start(
        const std::filesystem::path& root,
        std::string& error);
    void stop() noexcept;
    [[nodiscard]] bool active() const noexcept;
    [[nodiscard]] bool changed() const noexcept;
    [[nodiscard]] bool failed() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace crystal::ide::platform
