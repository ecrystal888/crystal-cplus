#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace crystal::ide {

enum class DiagnosticSeverity {
    fatal_error,
    error,
    warning,
    note,
};

struct Diagnostic {
    std::string file;
    std::optional<std::uint32_t> line;
    std::optional<std::uint32_t> column;
    DiagnosticSeverity severity{DiagnosticSeverity::error};
    std::string message;
};

}  // namespace crystal::ide
