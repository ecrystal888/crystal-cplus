#pragma once

#include "crystal/ide/application_contracts.hpp"

#include <filesystem>
#include <memory>

namespace crystal::ide {

[[nodiscard]] std::unique_ptr<ApplicationPort> create_workbench_application(
    std::filesystem::path toolchain_registry_path);

}  // namespace crystal::ide
