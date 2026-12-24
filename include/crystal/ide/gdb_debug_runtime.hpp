#pragma once

#include "crystal/ide/debug_contracts.hpp"

#include <cstddef>
#include <filesystem>
#include <memory>

namespace crystal::ide {

struct GdbDebugOptions {
    std::filesystem::path gdb_executable;
    std::size_t event_queue_limit{4096};
    std::size_t event_queue_byte_limit{64U * 1024U * 1024U};
    std::size_t session_history_limit{64};
};

[[nodiscard]] std::unique_ptr<DebugPort> create_gdb_debug_port(
    GdbDebugOptions options);

}  // namespace crystal::ide
