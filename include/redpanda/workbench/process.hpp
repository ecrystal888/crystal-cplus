#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace redpanda::workbench {

struct ProcessRequest {
    std::filesystem::path executable{};
    std::vector<std::string> arguments{};
    std::filesystem::path working_directory{};
    std::string standard_input{};
    std::uint32_t timeout_milliseconds{0};
    std::size_t max_output_bytes{16U * 1024U * 1024U};
};

struct ProcessResult {
    bool started{false};
    bool timed_out{false};
    bool standard_output_truncated{false};
    bool standard_error_truncated{false};
    int exit_code{-1};
    std::string standard_output{};
    std::string standard_error{};
    std::string error_message{};
};

class ProcessRunner final {
public:
    [[nodiscard]] static ProcessResult run(const ProcessRequest& request);
};

[[nodiscard]] std::wstring quote_windows_argument(std::wstring_view argument);

}  // namespace redpanda::workbench
