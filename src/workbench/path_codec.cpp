#include "path_codec.hpp"

#include <algorithm>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace crystal::ide::detail {

std::string path_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return path.string();
#endif
}

std::filesystem::path path_from_utf8(std::string_view value) {
#ifdef _WIN32
    if (value.empty()) {
        return {};
    }
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            wide.data(), required) == 0) {
        return {};
    }
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(std::string(value));
#endif
}

bool is_ascii(const std::filesystem::path& path) {
    return std::all_of(path.native().begin(), path.native().end(), [](auto character) {
        return static_cast<std::make_unsigned_t<decltype(character)>>(character) <= 0x7FU;
    });
}

}  // namespace crystal::ide::detail
