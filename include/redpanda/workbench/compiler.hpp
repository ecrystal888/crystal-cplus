#pragma once

#include "redpanda/workbench/diagnostics.hpp"
#include "redpanda/workbench/process.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace redpanda::workbench {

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
    std::uint32_t timeout_milliseconds{120U * 1000U};
};

struct BuildResult {
    bool success{false};
    ProcessResult process{};
    std::vector<Diagnostic> diagnostics{};
    std::string error_message{};
};

class CompilerService final {
public:
    [[nodiscard]] static BuildResult build(const BuildRequest& request);
};

struct RunRequest {
    std::filesystem::path executable{};
    std::vector<std::string> arguments{};
    std::filesystem::path working_directory{};
    std::string standard_input{};
    std::uint32_t timeout_milliseconds{60U * 1000U};
};

class ProgramRunner final {
public:
    [[nodiscard]] static ProcessResult run(const RunRequest& request);
};

}  // namespace redpanda::workbench
