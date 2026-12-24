#include "crystal/ide/error.hpp"
#include "crystal/ide/project.hpp"
#include "crystal/ide/toolchain.hpp"

#include "gdb_mi_parser.hpp"
#include "project_json.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace {

constexpr std::uintmax_t maximum_input_bytes = 1024U * 1024U;

bool read_input(const std::filesystem::path& path, std::string& input) {
    std::error_code error;
    const std::uintmax_t size = std::filesystem::file_size(path, error);
    if (error || size > maximum_input_bytes) {
        return false;
    }
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return false;
    }
    input.assign(
        std::istreambuf_iterator<char>(stream),
        std::istreambuf_iterator<char>());
    return input.size() <= maximum_input_bytes;
}

}  // namespace

int main(int argc, char* argv[]) {
    static_cast<void>(
        crystal::ide::error_code_name(crystal::ide::ErrorCode::internal_error));
    if (argc != 3) {
        return 2;
    }
    const std::string_view kind = argv[1];
    const std::filesystem::path path = std::filesystem::path(std::string(argv[2]));

    try {
        if (kind == "project") {
            crystal::ide::ProjectFile project;
            std::string error;
            static_cast<void>(project.load_from_file(path, error));
            return 0;
        }
        if (kind == "toolchain") {
            crystal::ide::ToolchainRegistry registry;
            std::string error;
            static_cast<void>(registry.load_from_file(path, error));
            return 0;
        }
        if (kind == "json") {
            crystal::ide::detail::Json document;
            std::string error;
            static_cast<void>(crystal::ide::detail::read_json_file(
                path,
                maximum_input_bytes,
                crystal::ide::detail::json_depth_limit,
                document,
                error));
            return 0;
        }
        if (kind == "mi") {
            std::string input;
            if (!read_input(path, input)) {
                return 3;
            }
            std::size_t offset = 0;
            while (offset <= input.size()) {
                const std::size_t newline = input.find('\n', offset);
                const std::size_t length = newline == std::string::npos
                                               ? input.size() - offset
                                               : newline - offset;
                static_cast<void>(crystal::ide::detail::parse_mi_record(
                    std::string_view(input).substr(offset, length)));
                if (newline == std::string::npos) {
                    break;
                }
                offset = newline + 1;
            }
            return 0;
        }
    }
    catch (...) {
        return 4;
    }
    return 2;
}
