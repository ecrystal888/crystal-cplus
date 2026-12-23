#include "crystal/ide/debug_contracts.hpp"

int main() {
    crystal::ide::DebugEvent event;
    crystal::ide::DebugLaunchCommand command;
    command.executable = "probe";
    event.session_id = 1;
    return command.stop_at_entry && event.session_id == 1 ? 0 : 1;
}
