#include "redpanda/workbench/diagnostics.hpp"

#include <charconv>
#include <regex>
#include <sstream>

namespace redpanda::workbench {

namespace {

std::optional<std::uint32_t> parse_number(std::string_view text) {
    std::uint32_t value = 0;
    const auto [end, error] = std::from_chars(
        text.data(), text.data() + text.size(), value);
    if (error != std::errc{} || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

std::string trim_carriage_return(std::string line) {
    if (!line.empty() && line.back() == '\r') {
        line.pop_back();
    }
    return line;
}

}  // namespace

std::vector<Diagnostic> parse_gcc_diagnostics(std::string_view output) {
    static const std::regex pattern(
        R"(^(.+):([0-9]+):([0-9]+): (fatal error|error|warning|note): (.*)$)");
    std::vector<Diagnostic> diagnostics;
    std::istringstream stream{std::string(output)};
    std::string line;
    while (std::getline(stream, line)) {
        line = trim_carriage_return(std::move(line));
        std::smatch match;
        if (!std::regex_match(line, match, pattern)) {
            continue;
        }
        Diagnostic diagnostic;
        diagnostic.file = match[1].str();
        diagnostic.line = parse_number(match[2].str());
        diagnostic.column = parse_number(match[3].str());
        const std::string kind = match[4].str();
        if (kind == "fatal error") {
            diagnostic.severity = DiagnosticSeverity::fatal_error;
        } else if (kind == "warning") {
            diagnostic.severity = DiagnosticSeverity::warning;
        } else if (kind == "note") {
            diagnostic.severity = DiagnosticSeverity::note;
        } else {
            diagnostic.severity = DiagnosticSeverity::error;
        }
        diagnostic.message = match[5].str();
        diagnostics.push_back(std::move(diagnostic));
    }
    return diagnostics;
}

std::string severity_name(DiagnosticSeverity severity) {
    switch (severity) {
    case DiagnosticSeverity::fatal_error:
        return "fatal error";
    case DiagnosticSeverity::error:
        return "error";
    case DiagnosticSeverity::warning:
        return "warning";
    case DiagnosticSeverity::note:
        return "note";
    }
    return "error";
}

std::string format_diagnostic(const Diagnostic& diagnostic) {
    std::ostringstream output;
    output << diagnostic.file;
    if (diagnostic.line) {
        output << ':' << *diagnostic.line;
        if (diagnostic.column) {
            output << ':' << *diagnostic.column;
        }
    }
    output << ": " << severity_name(diagnostic.severity) << ": " << diagnostic.message;
    return output.str();
}

}  // namespace redpanda::workbench
