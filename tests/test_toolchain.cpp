#include "test.hpp"

#include "redpanda/workbench/toolchain.hpp"

#include <filesystem>
#include <string>

RP_TEST("toolchain") {
    const auto info = redpanda::workbench::probe_toolchain(
        std::filesystem::path(REDPANDA_TEST_MINGW_ROOT));
    RP_REQUIRE(info.ready());
    RP_REQUIRE(info.gcc.has_value());
    RP_REQUIRE(info.gxx.has_value());
    RP_REQUIRE(info.gcc_version.find("16.2.0") != std::string::npos);
    RP_REQUIRE(info.gxx_version.find("16.2.0") != std::string::npos);
    RP_REQUIRE(info.target.find("x86_64") != std::string::npos);
    for (const auto& error : info.probe_errors) {
        RP_REQUIRE(error.find("fatal error") == std::string::npos);
        RP_REQUIRE(error.find("no input files") == std::string::npos);
    }

    const std::string json = redpanda::workbench::toolchain_json(info);
    RP_REQUIRE(json.find("\"ready\": true") != std::string::npos);
    RP_REQUIRE(json.find("16.2.0") != std::string::npos);
    RP_REQUIRE(json.find("x86_64") != std::string::npos);

    const auto missing = redpanda::workbench::probe_toolchain(
        std::filesystem::temp_directory_path() / L"missing-toolchain-7f4692");
    RP_REQUIRE(!missing.ready());
    RP_REQUIRE_EQ(missing.missing_tools.size(), std::size_t{4});
}
