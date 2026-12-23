#include "crystal/ide/application_contracts.hpp"

int main() {
    crystal::ide::ApplicationToolchainProbe probe;
    crystal::ide::ApplicationTaskOutcome outcome;
    outcome.task_id = 1;
    return outcome.task_id == 1 && !probe.ready() ? 0 : 1;
}
