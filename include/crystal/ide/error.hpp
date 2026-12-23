#pragma once

#include <expected>
#include <string>

namespace crystal::ide {

enum class ErrorCode {
    invalid_argument,
    not_found,
    conflict,
    path_escape,
    unsupported,
    io_error,
    process_launch_failed,
    process_timeout,
    cancelled,
    build_failed,
    execution_failed,
    project_invalid,
    toolchain_unavailable,
    internal_error,
};

struct Error {
    ErrorCode code{ErrorCode::internal_error};
    std::string message;
};

template <typename Value>
using Result = std::expected<Value, Error>;

using Status = std::expected<void, Error>;

[[nodiscard]] const char* error_code_name(ErrorCode code) noexcept;

}  // namespace crystal::ide
