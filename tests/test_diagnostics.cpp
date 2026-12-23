#include "test.hpp"

#include "redpanda/workbench/diagnostics.hpp"

using redpanda::workbench::DiagnosticSeverity;
using redpanda::workbench::format_diagnostic;
using redpanda::workbench::parse_gcc_diagnostics;

RP_TEST("diagnostics") {
    const std::string output =
        "not a diagnostic\r\n"
        "C:\\work space\\main.cpp:12:7: error: expected ';' before 'return'\r\n"
        "C:/work/main.cpp:20:3: warning: unused variable 'x' [-Wunused-variable]\n"
        "C:/work/main.cpp:21:1: note: declared here\n";
    const auto diagnostics = parse_gcc_diagnostics(output);
    RP_REQUIRE_EQ(diagnostics.size(), std::size_t{3});
    RP_REQUIRE_EQ(diagnostics[0].file, std::string("C:\\work space\\main.cpp"));
    RP_REQUIRE(diagnostics[0].line.has_value());
    RP_REQUIRE_EQ(*diagnostics[0].line, std::uint32_t{12});
    RP_REQUIRE(diagnostics[0].column.has_value());
    RP_REQUIRE_EQ(*diagnostics[0].column, std::uint32_t{7});
    RP_REQUIRE(diagnostics[0].severity == DiagnosticSeverity::error);
    RP_REQUIRE_EQ(
        format_diagnostic(diagnostics[0]),
        std::string("C:\\work space\\main.cpp:12:7: error: expected ';' before 'return'"));
    RP_REQUIRE(diagnostics[1].severity == DiagnosticSeverity::warning);
    RP_REQUIRE(diagnostics[2].severity == DiagnosticSeverity::note);
}
