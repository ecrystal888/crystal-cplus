#pragma once

#include "crystal/ide/diagnostic.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace crystal::ide {

[[nodiscard]] std::vector<Diagnostic> parse_gcc_diagnostics(std::string_view output);
[[nodiscard]] std::string severity_name(DiagnosticSeverity severity);
[[nodiscard]] std::string format_diagnostic(const Diagnostic& diagnostic);

}  // namespace crystal::ide
