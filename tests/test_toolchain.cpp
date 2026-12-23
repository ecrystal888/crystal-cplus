#include "test.hpp"

#include "crystal/ide/toolchain.hpp"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>

RP_TEST("toolchain") {
    const auto info = crystal::ide::probe_toolchain(
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT));
    RP_REQUIRE(info.ready());
    RP_REQUIRE(!info.error_code.has_value());
    RP_REQUIRE(info.gcc.has_value());
    RP_REQUIRE(info.gxx.has_value());
    RP_REQUIRE(info.gcc_version.find("16.2.0") != std::string::npos);
    RP_REQUIRE(info.gxx_version.find("16.2.0") != std::string::npos);
    RP_REQUIRE(info.target.find("x86_64") != std::string::npos);
    RP_REQUIRE(info.gdbserver.has_value());
    RP_REQUIRE(info.windres.has_value());
    RP_REQUIRE(info.complete());
    for (const auto& error : info.probe_errors) {
        RP_REQUIRE(error.find("fatal error") == std::string::npos);
        RP_REQUIRE(error.find("no input files") == std::string::npos);
    }

    const std::string json = crystal::ide::toolchain_json(info);
    RP_REQUIRE(json.find("\"ready\": true") != std::string::npos);
    RP_REQUIRE(json.find("\"errorCode\": null") != std::string::npos);
    RP_REQUIRE(json.find("16.2.0") != std::string::npos);
    RP_REQUIRE(json.find("x86_64") != std::string::npos);

    const auto missing = crystal::ide::probe_toolchain(
        std::filesystem::temp_directory_path() / L"missing-toolchain-7f4692");
    RP_REQUIRE(!missing.ready());
    RP_REQUIRE_EQ(missing.missing_tools.size(), std::size_t{6});
    RP_REQUIRE(missing.error_code == crystal::ide::ErrorCode::toolchain_unavailable);
    const auto empty = crystal::ide::probe_toolchain({});
    RP_REQUIRE(!empty.ready());
    RP_REQUIRE(empty.error_code == crystal::ide::ErrorCode::invalid_argument);

    crystal::ide::ToolchainInfo special;
    special.root = std::filesystem::path(L"工具链 根目录");
    special.gcc_version = std::string("16.2.0\x01中文") + static_cast<char>(0xFF);
    const std::string special_json = crystal::ide::toolchain_json(special);
    RP_REQUIRE(special_json.find("\"errorCode\": null") != std::string::npos);
    RP_REQUIRE(special_json.find("\\u0001") != std::string::npos);
    RP_REQUIRE(special_json.find("中文") != std::string::npos);
    RP_REQUIRE(special_json.find("\\ufffd") != std::string::npos);
    RP_REQUIRE(special_json.find('\x01') == std::string::npos);

    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const std::filesystem::path registry_directory =
        std::filesystem::temp_directory_path() / (L"crystal-registry-测试-" + std::to_wstring(stamp));
    std::filesystem::create_directories(registry_directory);
    const std::filesystem::path registry_path = registry_directory / L"工具链.json";

    const std::filesystem::path oversized_registry = registry_directory / "oversized.json";
    {
        std::ofstream output(oversized_registry, std::ios::binary | std::ios::trunc);
        output << std::string(300U * 1024U, ' ');
    }
    crystal::ide::ToolchainRegistry rejected;
    std::string rejected_error;
    RP_REQUIRE(!rejected.load_from_file(oversized_registry, rejected_error));
    RP_REQUIRE(rejected_error.find("size limit") != std::string::npos);

    const std::filesystem::path deep_registry = registry_directory / "deep.json";
    {
        std::ofstream output(deep_registry, std::ios::binary | std::ios::trunc);
        output << std::string(40U, '[') << std::string(40U, ']');
    }
    RP_REQUIRE(!rejected.load_from_file(deep_registry, rejected_error));
    RP_REQUIRE(rejected_error.find("nesting") != std::string::npos);

    crystal::ide::ToolchainRegistry registry;
    std::string error;
    RP_REQUIRE(registry.load_from_file(registry_path, error));
    auto bundled = crystal::ide::create_toolchain_definition(
        "bundled-mingw",
        "Bundled MinGW",
        std::filesystem::path(CRYSTAL_TEST_MINGW_ROOT),
        crystal::ide::ToolchainSource::bundled);
    bundled.trusted_include_directories = {registry_directory};
    RP_REQUIRE(registry.add_or_update(std::move(bundled), false, error));
    RP_REQUIRE_EQ(registry.default_toolchain_id(), std::string("bundled-mingw"));
    RP_REQUIRE(registry.save_to_file(registry_path, error));

    crystal::ide::ToolchainRegistry loaded;
    RP_REQUIRE(loaded.load_from_file(registry_path, error));
    const auto* loaded_bundled = loaded.find("bundled-mingw");
    RP_REQUIRE(loaded_bundled != nullptr);
    RP_REQUIRE(loaded_bundled->probe.complete());
    RP_REQUIRE_EQ(loaded_bundled->profiles.size(), std::size_t{2});
    RP_REQUIRE_EQ(loaded_bundled->trusted_include_directories.size(), std::size_t{1});
    RP_REQUIRE_EQ(loaded_bundled->trusted_include_directories[0], registry_directory);
    const std::filesystem::path bundled_root = loaded_bundled->root;

    auto user = crystal::ide::create_toolchain_definition(
        "user-mingw",
        "User MinGW",
        bundled_root,
        crystal::ide::ToolchainSource::user);
    RP_REQUIRE(loaded.add_or_update(std::move(user), false, error));
    RP_REQUIRE(loaded.select_default("user-mingw", error));
    RP_REQUIRE(loaded.set_enabled("bundled-mingw", false, error));
    RP_REQUIRE(loaded.save_to_file(registry_path, error));

    crystal::ide::ToolchainRegistry persisted;
    RP_REQUIRE(persisted.load_from_file(registry_path, error));
    RP_REQUIRE_EQ(persisted.default_toolchain_id(), std::string("user-mingw"));
    RP_REQUIRE(!persisted.find("bundled-mingw")->enabled);
    RP_REQUIRE(persisted.load_from_file(registry_path).has_value());
    const auto missing_remove = persisted.remove("missing");
    RP_REQUIRE(!missing_remove.has_value());
    RP_REQUIRE(missing_remove.error().code == crystal::ide::ErrorCode::not_found);
    const auto bundled_remove = persisted.remove("bundled-mingw");
    RP_REQUIRE(!bundled_remove.has_value());
    RP_REQUIRE(bundled_remove.error().code == crystal::ide::ErrorCode::conflict);
    auto relative_trusted = crystal::ide::create_toolchain_definition(
        "relative-trusted",
        "Relative Trusted",
        bundled_root,
        crystal::ide::ToolchainSource::user);
    relative_trusted.trusted_include_directories = {"relative/include"};
    const auto relative_result =
        persisted.add_or_update(std::move(relative_trusted), false);
    RP_REQUIRE(!relative_result.has_value());
    RP_REQUIRE(relative_result.error().code
               == crystal::ide::ErrorCode::invalid_argument);
    RP_REQUIRE(persisted.find("relative-trusted") == nullptr);

    const std::filesystem::path relative_registry =
        registry_directory / "relative-trusted.json";
    {
        std::ofstream output(
            relative_registry, std::ios::binary | std::ios::trunc);
        output << "{\"schemaVersion\":1,\"defaultToolchain\":\"\",\"toolchains\":["
                  "{\"id\":\"bad\",\"name\":\"Bad\",\"root\":\""
               << CRYSTAL_TEST_MINGW_ROOT
               << "\",\"source\":\"user\",\"enabled\":true,"
                  "\"trustedIncludeDirectories\":[\"relative/include\"],"
                  "\"profiles\":[]}]}";
    }
    crystal::ide::ToolchainRegistry relative_invalid;
    RP_REQUIRE(!relative_invalid.load_from_file(relative_registry, rejected_error));
    RP_REQUIRE(rejected_error.find("absolute") != std::string::npos);

    auto illegal_replacement = crystal::ide::create_toolchain_definition(
        "bundled-mingw",
        "Hijack",
        bundled_root,
        crystal::ide::ToolchainSource::user);
    RP_REQUIRE(!persisted.add_or_update(
        std::move(illegal_replacement), true, error));
    RP_REQUIRE(persisted.remove("bundled-mingw", error) == false);
    RP_REQUIRE(persisted.remove("user-mingw", error));
    RP_REQUIRE(persisted.default_toolchain_id().empty());

    {
        std::ofstream broken(registry_path, std::ios::binary | std::ios::trunc);
        broken << "{broken json";
    }
    crystal::ide::ToolchainRegistry invalid;
    RP_REQUIRE(!invalid.load_from_file(registry_path, error));
    RP_REQUIRE(!error.empty());

    std::error_code ignored;
    std::filesystem::remove_all(registry_directory, ignored);
}
