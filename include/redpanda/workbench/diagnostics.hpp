#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace redpanda::workbench {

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

[[nodiscard]] std::vector<Diagnostic> parse_gcc_diagnostics(std::string_view output);
[[nodiscard]] std::string severity_name(DiagnosticSeverity severity);
[[nodiscard]] std::string format_diagnostic(const Diagnostic& diagnostic);

}  // namespace redpanda::workbench
