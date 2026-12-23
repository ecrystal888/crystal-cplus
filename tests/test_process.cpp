#include "test.hpp"

#include "redpanda/workbench/process.hpp"

#include <filesystem>
#include <string>

using redpanda::workbench::ProcessRequest;
using redpanda::workbench::ProcessRunner;
using redpanda::workbench::quote_windows_argument;

RP_TEST("process") {
    RP_REQUIRE_EQ(quote_windows_argument(L"plain"), std::wstring(L"plain"));
    RP_REQUIRE_EQ(quote_windows_argument(L"two words"), std::wstring(L"\"two words\""));
    RP_REQUIRE_EQ(
        quote_windows_argument(L"a\"b"), std::wstring(L"\"a\\\"b\""));
    RP_REQUIRE_EQ(
        quote_windows_argument(L"path with space\\"),
        std::wstring(L"\"path with space\\\\\""));

    const ProcessRequest echo_request{
        .executable = std::filesystem::path(REDPANDA_TEST_CMAKE),
        .arguments = {"-E", "echo", "hello from process runner"},
        .timeout_milliseconds = 10U * 1000U,
    };
    const auto echo = ProcessRunner::run(echo_request);
    RP_REQUIRE(echo.started);
    RP_REQUIRE(!echo.timed_out);
    RP_REQUIRE_EQ(echo.exit_code, 0);
    RP_REQUIRE(echo.standard_output.find("hello from process runner") != std::string::npos);

    ProcessRequest input_request{
        .executable = std::filesystem::path(REDPANDA_TEST_CMAKE),
        .arguments = {"-E", "cat"},
        .standard_input = "input through stdin\n",
        .timeout_milliseconds = 10U * 1000U,
    };
    const auto input = ProcessRunner::run(input_request);
    RP_REQUIRE(input.started);
    RP_REQUIRE_EQ(input.exit_code, 0);
    RP_REQUIRE_EQ(input.standard_output, std::string("input through stdin\n"));

    ProcessRequest timeout_request{
        .executable = std::filesystem::path(REDPANDA_TEST_CMAKE),
        .arguments = {"-E", "sleep", "5"},
        .timeout_milliseconds = 150U,
    };
    const auto timeout = ProcessRunner::run(timeout_request);
    RP_REQUIRE(timeout.started);
    RP_REQUIRE(timeout.timed_out);

    ProcessRequest truncation_request{
        .executable = std::filesystem::path(REDPANDA_TEST_CMAKE),
        .arguments = {"-E", "echo", "01234567890123456789"},
        .timeout_milliseconds = 10U * 1000U,
        .max_output_bytes = 8,
    };
    const auto truncation = ProcessRunner::run(truncation_request);
    RP_REQUIRE(truncation.started);
    RP_REQUIRE(truncation.standard_output_truncated);
    RP_REQUIRE(truncation.standard_output.size() <= 8U);

    const auto missing = ProcessRunner::run(ProcessRequest{
        .executable = std::filesystem::path(L"this-executable-does-not-exist-7f4692.exe"),
    });
    RP_REQUIRE(!missing.started);
    RP_REQUIRE(!missing.error_message.empty());
}
