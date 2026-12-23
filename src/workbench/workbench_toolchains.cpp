#include "crystal/ide/workbench_session.hpp"

#include "platform_adapter.hpp"

#include <algorithm>
#include <system_error>
#include <utility>

namespace crystal::ide {

namespace {

Error registry_error(ErrorCode code, std::string message) {
    return Error{code, std::move(message)};
}

Status save_registry(
    const ToolchainRegistry& registry,
    const std::filesystem::path& path) {
    std::string error;
    if (!registry.save_to_file(path, error)) {
        return std::unexpected(registry_error(ErrorCode::io_error, std::move(error)));
    }
    return {};
}

Result<std::vector<std::filesystem::path>> normalize_trusted_includes(
    const std::vector<std::filesystem::path>& directories) {
    std::vector<std::filesystem::path> normalized;
    for (const std::filesystem::path& directory : directories) {
        if (directory.empty()) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "trusted include directory cannot be empty",
            });
        }
        std::error_code filesystem_error;
        const std::filesystem::path absolute =
            std::filesystem::absolute(directory, filesystem_error);
        if (filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::invalid_argument,
                "cannot resolve trusted include directory: "
                    + filesystem_error.message(),
            });
        }
        const std::filesystem::path candidate = absolute.lexically_normal();
        const auto duplicate = std::find_if(
            normalized.begin(), normalized.end(), [&candidate](const auto& existing) {
                return platform::paths_equal_case_insensitive(existing, candidate);
            });
        if (duplicate == normalized.end()) {
            normalized.push_back(candidate);
        }
    }
    return normalized;
}

Status lock_registry(
    const std::filesystem::path& path,
    platform::FileLock& lock) {
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        return std::unexpected(registry_error(
            ErrorCode::io_error,
            "cannot create registry lock directory: " + filesystem_error.message()));
    }
    std::filesystem::path lock_path = path;
    lock_path += ".lock";
    std::string error;
    std::string busy_error = "another toolchain registry update is in progress";
    if (!lock.acquire(lock_path, error, busy_error)) {
        const ErrorCode code =
            error == busy_error ? ErrorCode::conflict : ErrorCode::io_error;
        return std::unexpected(registry_error(code, std::move(error)));
    }
    return {};
}

}  // namespace

Result<ToolchainCatalogSnapshot> WorkbenchSession::toolchain_catalog() {
    const std::lock_guard lock(registry_mutex_);
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    return ToolchainCatalogSnapshot{
        .toolchains = registry.toolchains(),
        .default_toolchain_id = registry.default_toolchain_id(),
    };
}

Result<std::vector<ToolchainDefinition>> WorkbenchSession::reload_toolchains() {
    auto catalog = toolchain_catalog();
    if (!catalog) {
        return std::unexpected(std::move(catalog.error()));
    }
    return std::move(catalog->toolchains);
}

Result<ToolchainInfo> WorkbenchSession::inspect_toolchain(
    const std::filesystem::path& root) {
    if (root.empty()) {
        return std::unexpected(
            registry_error(ErrorCode::invalid_argument, "toolchain root is required"));
    }
    return probe_toolchain(root);
}

Result<BuildRequest> WorkbenchSession::configure_file_build(
    BuildRequest request,
    std::string toolchain_id) {
    const std::lock_guard lock(registry_mutex_);
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            std::move(error),
        });
    }
    const std::string selected_id = toolchain_id.empty()
                                        ? registry.default_toolchain_id()
                                        : toolchain_id;
    const auto* toolchain = registry.find(selected_id);
    if (toolchain == nullptr) {
        return std::unexpected(Error{
            ErrorCode::not_found,
            "toolchain not found: " + selected_id,
        });
    }
    if (!toolchain->enabled || !toolchain->probe.ready() || !toolchain->probe.gxx) {
        return std::unexpected(Error{
            ErrorCode::toolchain_unavailable,
            "toolchain is disabled or not ready: " + selected_id,
        });
    }
    const std::string profile_name =
        request.configuration == BuildConfiguration::debug ? "debug" : "release";
    const auto profile = std::find_if(
        toolchain->profiles.begin(), toolchain->profiles.end(),
        [&profile_name](const auto& candidate) {
            return candidate.name == profile_name;
        });
    if (profile == toolchain->profiles.end()) {
        return std::unexpected(Error{
            ErrorCode::invalid_argument,
            "toolchain has no profile: " + profile_name,
        });
    }
    request.compiler = *toolchain->probe.gxx;
    request.compiler_arguments.insert(
        request.compiler_arguments.end(),
        profile->compiler_arguments.begin(),
        profile->compiler_arguments.end());
    request.use_profile_arguments = true;
    return request;
}

Status WorkbenchSession::add_toolchain(ToolchainRegistration registration) {
    if (registration.id.empty() || registration.name.empty() || registration.root.empty()) {
        return std::unexpected(registry_error(
            ErrorCode::invalid_argument,
            "toolchain id, name and root are required"));
    }
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    const bool exists = registry.find(registration.id) != nullptr;
    auto definition = create_toolchain_definition(
        std::move(registration.id),
        std::move(registration.name),
        registration.root,
        registration.source);
    const auto trusted_includes =
        normalize_trusted_includes(registration.trusted_include_directories);
    if (!trusted_includes) {
        return std::unexpected(trusted_includes.error());
    }
    definition.trusted_include_directories = *trusted_includes;
    if (!registration.debug_arguments.empty() && !definition.profiles.empty()) {
        definition.profiles[0].compiler_arguments = std::move(registration.debug_arguments);
    }
    if (!registration.release_arguments.empty() && definition.profiles.size() > 1) {
        definition.profiles[1].compiler_arguments = std::move(registration.release_arguments);
    }
    if (!registry.add_or_update(
            std::move(definition), registration.replace_existing, error)) {
        return std::unexpected(registry_error(
            exists ? ErrorCode::conflict : ErrorCode::invalid_argument,
            std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Status WorkbenchSession::update_toolchain(ToolchainUpdate update) {
    if (update.id.empty()) {
        return std::unexpected(
            registry_error(ErrorCode::invalid_argument, "toolchain id is required"));
    }
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    const auto* existing = registry.find(update.id);
    if (existing == nullptr) {
        return std::unexpected(
            registry_error(ErrorCode::not_found, "toolchain not found"));
    }
    auto definition = *existing;
    if (update.name) {
        definition.name = std::move(*update.name);
    }
    if (update.root) {
        definition.root = std::move(*update.root);
    }
    if (!update.trusted_include_directories.empty()) {
        const auto trusted_includes =
            normalize_trusted_includes(update.trusted_include_directories);
        if (!trusted_includes) {
            return std::unexpected(trusted_includes.error());
        }
        definition.trusted_include_directories = *trusted_includes;
    }
    if (!update.debug_arguments.empty() && !definition.profiles.empty()) {
        definition.profiles[0].compiler_arguments = std::move(update.debug_arguments);
    }
    if (!update.release_arguments.empty() && definition.profiles.size() > 1) {
        definition.profiles[1].compiler_arguments = std::move(update.release_arguments);
    }
    if (!registry.add_or_update(std::move(definition), true, error)) {
        return std::unexpected(
            registry_error(ErrorCode::invalid_argument, std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Status WorkbenchSession::remove_toolchain(const std::string& id) {
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    if (registry.find(id) == nullptr) {
        return std::unexpected(
            registry_error(ErrorCode::not_found, "toolchain not found"));
    }
    if (!registry.remove(id, error)) {
        return std::unexpected(
            registry_error(ErrorCode::conflict, std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Status WorkbenchSession::set_toolchain_enabled(const std::string& id, bool enabled) {
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    if (registry.find(id) == nullptr) {
        return std::unexpected(
            registry_error(ErrorCode::not_found, "toolchain not found"));
    }
    if (!registry.set_enabled(id, enabled, error)) {
        return std::unexpected(
            registry_error(ErrorCode::conflict, std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Status WorkbenchSession::select_default_toolchain(const std::string& id) {
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    if (registry.find(id) == nullptr) {
        return std::unexpected(
            registry_error(ErrorCode::not_found, "toolchain not found"));
    }
    if (!registry.select_default(id, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Status WorkbenchSession::reprobe_toolchain(const std::string& id) {
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    if (registry.find(id) == nullptr) {
        return std::unexpected(
            registry_error(ErrorCode::not_found, "toolchain not found"));
    }
    if (!registry.reprobe(id, error)) {
        return std::unexpected(
            registry_error(ErrorCode::invalid_argument, std::move(error)));
    }
    return save_registry(registry, toolchain_registry_path_);
}

Result<std::size_t> WorkbenchSession::discover_toolchains(
    std::span<const std::filesystem::path> search_paths) {
    const std::lock_guard lock(registry_mutex_);
    platform::FileLock registry_lock;
    const Status locked = lock_registry(toolchain_registry_path_, registry_lock);
    if (!locked) {
        return std::unexpected(locked.error());
    }
    ToolchainRegistry registry;
    std::string error;
    if (!registry.load_from_file(toolchain_registry_path_, error)) {
        return std::unexpected(
            registry_error(ErrorCode::toolchain_unavailable, std::move(error)));
    }
    std::size_t added = 0;
    for (const std::filesystem::path& entry : search_paths) {
        if (entry.empty()) {
            continue;
        }
        const std::filesystem::path candidate_root = entry.parent_path();
        if (entry.filename() != L"bin" || candidate_root.empty()
            || !std::filesystem::is_regular_file(entry / "gcc.exe")
            || !std::filesystem::is_regular_file(entry / "g++.exe")) {
            continue;
        }
        std::error_code canonical_error;
        const std::filesystem::path canonical =
            std::filesystem::weakly_canonical(candidate_root, canonical_error);
        const auto duplicate = std::find_if(
            registry.toolchains().begin(), registry.toolchains().end(),
            [&canonical, &candidate_root](const auto& item) {
                std::error_code existing_error;
                const auto existing =
                    std::filesystem::weakly_canonical(item.root, existing_error);
                return (!canonical.empty() && !existing.empty() && existing == canonical)
                    || item.root.lexically_normal() == candidate_root.lexically_normal();
            });
        if (duplicate != registry.toolchains().end()) {
            continue;
        }
        std::string discovered_id =
            "discovered-" + std::to_string(registry.toolchains().size() + 1);
        while (registry.find(discovered_id) != nullptr) {
            discovered_id.push_back('x');
        }
        auto definition = create_toolchain_definition(
            discovered_id,
            "Discovered " + candidate_root.filename().generic_string(),
            candidate_root,
            ToolchainSource::discovered);
        if (!registry.add_or_update(std::move(definition), false, error)) {
            return std::unexpected(
                registry_error(ErrorCode::invalid_argument, std::move(error)));
        }
        ++added;
    }
    if (added > 0) {
        const Status saved = save_registry(registry, toolchain_registry_path_);
        if (!saved) {
            return std::unexpected(saved.error());
        }
    }
    return added;
}

}  // namespace crystal::ide
