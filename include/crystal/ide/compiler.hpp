#pragma once

#include "crystal/ide/diagnostics.hpp"
#include "crystal/ide/error.hpp"
#include "crystal/ide/process.hpp"
#include "crystal/ide/task.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace crystal::ide {

enum class BuildConfiguration {
    debug,
    release,
};

struct BuildRequest {
    std::filesystem::path source{};
    std::filesystem::path output{};
    std::filesystem::path compiler{};
    BuildConfiguration configuration{BuildConfiguration::release};
    std::vector<std::string> compiler_arguments{};
    std::filesystem::path working_directory{};
    std::shared_ptr<std::atomic_bool> cancellation{};
    std::stop_token stop_token{};
    ProcessOutputCallback on_standard_output{};
    ProcessOutputCallback on_standard_error{};
    bool use_profile_arguments{false};
    bool compile_only{false};
    bool capture_dependencies{false};
    std::uint32_t timeout_milliseconds{120U * 1000U};
};

struct BuildResult {
    bool success{false};
    ProcessResult process{};
    std::vector<Diagnostic> diagnostics{};
    std::vector<std::filesystem::path> dependencies{};
    ErrorCode error_code{ErrorCode::internal_error};
    std::string error_message{};
};

enum class LinkOutputKind {
    executable,
    gui_executable,
    shared_library,
    static_library,
};

struct LinkRequest {
    std::filesystem::path toolchain_root{};
    std::filesystem::path compiler{};
    LinkOutputKind output_kind{LinkOutputKind::executable};
    std::filesystem::path working_directory{};
    std::vector<std::string> object_files{};
    std::string output_name{};
    std::shared_ptr<std::atomic_bool> cancellation{};
    std::stop_token stop_token{};
    ProcessOutputCallback on_standard_output{};
    ProcessOutputCallback on_standard_error{};
    std::uint32_t timeout_milliseconds{120U * 1000U};
};

struct LinkResult {
    bool success{false};
    ProcessResult process{};
    std::vector<Diagnostic> diagnostics{};
    ErrorCode error_code{ErrorCode::internal_error};
    std::string error_message{};
};

class CompilerService final {
public:
    [[nodiscard]] static BuildResult build(const BuildRequest& request);
    [[nodiscard]] static std::vector<std::string> target_compile_arguments(
        const std::vector<std::string>& profile_arguments,
        const std::vector<std::string>& include_directories,
        const std::vector<std::string>& definitions);
    [[nodiscard]] static LinkResult link(const LinkRequest& request);
};

struct RunRequest {
    std::filesystem::path executable{};
    std::vector<std::string> arguments{};
    std::filesystem::path working_directory{};
    std::string standard_input{};
    std::shared_ptr<ProcessInputBuffer> input_stream{};
    std::shared_ptr<std::atomic_bool> cancellation{};
    std::stop_token stop_token{};
    ProcessOutputCallback on_standard_output{};
    ProcessOutputCallback on_standard_error{};
    std::uint32_t timeout_milliseconds{60U * 1000U};
};

class ProgramRunner final {
public:
    [[nodiscard]] static ProcessResult run(const RunRequest& request);
};

struct CompileAndRunRequest {
    BuildRequest build{};
    RunRequest run{};
};

struct CompileAndRunResult {
    BuildResult build{};
    std::optional<ProcessResult> run{};
    bool success{false};
    ErrorCode error_code{ErrorCode::internal_error};
    std::string error_message{};
};

class CompileAndRunService final {
public:
    [[nodiscard]] static CompileAndRunResult run(const CompileAndRunRequest& request);
};

using BuildTaskStatus = TaskStatus;

class BuildTask final {
public:
    explicit BuildTask(BuildRequest request);
    ~BuildTask();
    BuildTask(const BuildTask&) = delete;
    BuildTask& operator=(const BuildTask&) = delete;

    bool start();
    bool execute_inline();
    void cancel();
    [[nodiscard]] BuildTaskStatus status() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] std::optional<BuildResult> result() const;
    [[nodiscard]] BuildResult wait();
    [[nodiscard]] BuildResult wait_scheduled();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

class CompileAndRunTask final {
public:
    explicit CompileAndRunTask(CompileAndRunRequest request);
    ~CompileAndRunTask();
    CompileAndRunTask(const CompileAndRunTask&) = delete;
    CompileAndRunTask& operator=(const CompileAndRunTask&) = delete;

    bool start();
    bool execute_inline();
    void cancel();
    [[nodiscard]] BuildTaskStatus status() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] std::optional<CompileAndRunResult> result() const;
    [[nodiscard]] CompileAndRunResult wait();
    [[nodiscard]] CompileAndRunResult wait_scheduled();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

class RunTask final {
public:
    explicit RunTask(RunRequest request);
    ~RunTask();
    RunTask(const RunTask&) = delete;
    RunTask& operator=(const RunTask&) = delete;

    bool start();
    bool execute_inline();
    void cancel();
    [[nodiscard]] TaskStatus status() const;
    [[nodiscard]] bool finished() const;
    [[nodiscard]] std::optional<ProcessResult> result() const;
    [[nodiscard]] ProcessResult wait();
    [[nodiscard]] ProcessResult wait_scheduled();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace crystal::ide
