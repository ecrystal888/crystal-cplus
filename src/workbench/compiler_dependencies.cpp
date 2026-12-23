#include "compiler_dependencies.hpp"

#include "path_codec.hpp"

#include <cctype>
#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

namespace crystal::ide::detail {

namespace {

constexpr std::size_t dependency_token_limit = 131072;

std::string join_continuations(std::string_view text) {
    std::string result;
    result.reserve(text.size());
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '\\' && index + 1 < text.size()
            && text[index + 1] == '\n') {
            ++index;
            continue;
        }
        if (text[index] == '\\' && index + 2 < text.size()
            && text[index + 1] == '\r' && text[index + 2] == '\n') {
            index += 2;
            continue;
        }
        result.push_back(text[index]);
    }
    return result;
}

bool split_tokens(
    std::string_view text,
    std::vector<std::string>& tokens,
    std::string& error) {
    std::string current;
    bool started = false;
    for (std::size_t index = 0; index < text.size(); ++index) {
        const char character = text[index];
        if (std::isspace(static_cast<unsigned char>(character)) != 0) {
            if (started) {
                if (tokens.size() >= dependency_token_limit) {
                    error = "compiler dependency file contains too many tokens";
                    return false;
                }
                tokens.push_back(std::move(current));
                current.clear();
                started = false;
            }
            continue;
        }
        if (character == '\\' && index + 1 < text.size()
            && (text[index + 1] == ' ' || text[index + 1] == '\t'
                || text[index + 1] == '#' || text[index + 1] == ':'
                || text[index + 1] == '$')) {
            current.push_back(text[++index]);
            started = true;
            continue;
        }
        if (character == '$' && index + 1 < text.size() && text[index + 1] == '$') {
            current.push_back('$');
            ++index;
            started = true;
            continue;
        }
        if (static_cast<unsigned char>(character) < 0x20U) {
            error = "compiler dependency file contains control characters";
            return false;
        }
        current.push_back(character);
        started = true;
    }
    if (started) {
        if (tokens.size() >= dependency_token_limit) {
            error = "compiler dependency file contains too many tokens";
            return false;
        }
        tokens.push_back(std::move(current));
    }
    return true;
}

}  // namespace

bool parse_gcc_dependency_file(
    const std::filesystem::path& path,
    const std::filesystem::path& base_directory,
    std::vector<std::filesystem::path>& dependencies,
    std::string& error) {
    std::error_code filesystem_error;
    const std::uintmax_t size = std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot inspect compiler dependency file: " + filesystem_error.message();
        return false;
    }
    if (size > compiler_dependency_file_limit) {
        error = "compiler dependency file exceeds 2 MiB limit";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open compiler dependency file";
        return false;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    if (size != 0) {
        input.read(text.data(), static_cast<std::streamsize>(size));
    }
    if (!input && !input.eof()) {
        error = "cannot read compiler dependency file";
        return false;
    }
    if (text.find('\0') != std::string::npos) {
        error = "compiler dependency file contains NUL";
        return false;
    }

    const std::string logical = join_continuations(text);
    std::size_t delimiter = std::string::npos;
    for (std::size_t index = 0; index < logical.size(); ++index) {
        if (logical[index] == ':'
            && (index + 1 == logical.size()
                || std::isspace(static_cast<unsigned char>(logical[index + 1])) != 0)) {
            delimiter = index;
            break;
        }
    }
    if (delimiter == std::string::npos) {
        error = "compiler dependency file has no rule delimiter";
        return false;
    }
    const std::size_t line_end = logical.find_first_of("\r\n", delimiter + 1);
    const std::string_view dependencies_text(
        logical.data() + delimiter + 1,
        (line_end == std::string::npos ? logical.size() : line_end) - delimiter - 1);
    std::vector<std::string> tokens;
    if (!split_tokens(dependencies_text, tokens, error)) {
        return false;
    }
    if (tokens.empty()) {
        error = "compiler dependency file has no source dependency";
        return false;
    }

    dependencies.clear();
    for (std::size_t index = 1; index < tokens.size(); ++index) {
        std::filesystem::path dependency = path_from_utf8(tokens[index]);
        if (dependency.empty()) {
            error = "compiler dependency path is not valid UTF-8";
            return false;
        }
        if (!dependency.is_absolute()) {
            dependency = base_directory / dependency;
        }
        dependencies.push_back(dependency.lexically_normal());
    }
    return true;
}

}  // namespace crystal::ide::detail
