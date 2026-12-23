#include "crystal/ide/project.hpp"

#include "crystal/ide/toolchain.hpp"
#include "platform_adapter.hpp"
#include "project_dependencies.hpp"
#include "project_build_plan.hpp"
#include "project_compile.hpp"
#include "project_progress.hpp"
#include "project_state.hpp"
#include "project_workspace.hpp"

#include <filesystem>
#include <map>
#include <utility>

namespace crystal::ide {

namespace {
using detail::FileContentSignature;
using detail::DependencyState;
using detail::DependencySignatureCache;
using detail::ProjectBuildLock;
using detail::ProjectProgressReporter;
using detail::TargetBuildState;
using detail::UnitCompilePlan;
using detail::UnitState;
using detail::compile_project_units;
using detail::clean_project_build_tree;
using detail::capture_project_dependencies;
using detail::dependencies_are_current;
using detail::file_content_signature;
using detail::load_target_state;
using detail::object_file_name;
using detail::output_file_name;
using detail::profile_for;
using detail::project_unit_count;
using detail::resolve_include_arguments;
using detail::save_target_state;
using detail::snapshot_dependency_paths;
using detail::source_timestamp;
using detail::target_signature;
using detail::trusted_include_arguments;

ErrorCode path_failure_code(const std::string& error) {
    if (error.find("project") != std::string::npos
        || error.find("escape") != std::string::npos
        || error.find("outside") != std::string::npos
        || error.find("junction") != std::string::npos
        || error.find("symbolic link") != std::string::npos) {
        return ErrorCode::path_escape;
    }
    return ErrorCode::io_error;
}

void remember_target_failure(
    ProjectBuildResult& result,
    const TargetBuildResult& target) {
    if (!target.success && result.error_code == ErrorCode::internal_error) {
        result.error_code = target.error_code == ErrorCode::internal_error
                                ? ErrorCode::build_failed
                                : target.error_code;
    }
}

}  // namespace

ProjectBuildResult ProjectBuildService::build(const ProjectBuildRequest& request) {
    ProjectBuildResult result;
    ProjectFile project;
    if (!project.load_from_file(request.project_file, result.error_message)) {
        result.error_code = ErrorCode::project_invalid;
        return result;
    }
    ProjectBuildLock build_lock;
    const Status lock_status = build_lock.acquire(project.root);
    if (!lock_status) {
        result.error_code = lock_status.error().code;
        result.error_message = lock_status.error().message;
        return result;
    }
    ProjectProgressReporter progress(request, project_unit_count(project));
    progress.emit(TaskPhase::preparing, "preparing project build");
    ToolchainRegistry registry;
    const Status registry_loaded =
        registry.load_from_file(request.toolchain_registry);
    if (!registry_loaded) {
        result.error_code = registry_loaded.error().code;
        result.error_message = registry_loaded.error().message;
        return result;
    }
    const std::string toolchain_id = request.toolchain_id.empty()
                                         ? registry.default_toolchain_id()
                                         : request.toolchain_id;
    const ToolchainDefinition* toolchain = registry.find(toolchain_id);
    if (toolchain == nullptr || !toolchain->enabled || !toolchain->probe.ready()
        || !toolchain->probe.gxx) {
        result.error_code = ErrorCode::toolchain_unavailable;
        result.error_message = "project toolchain is missing, disabled or not ready";
        return result;
    }
    BuildProfile profile;
    if (!profile_for(*toolchain, request.configuration, profile, result.error_message)) {
        result.error_code = ErrorCode::invalid_argument;
        return result;
    }

    const std::string configuration_name =
        request.configuration == BuildConfiguration::debug ? "debug" : "release";
    const std::filesystem::path build_root = project.root / ".crystal-build" / configuration_name;
    platform::DirectoryChangeWatcher path_watcher;
    std::string watcher_error;
    const bool path_watcher_active = path_watcher.start(project.root, watcher_error);
    const auto path_snapshot = snapshot_dependency_paths(project);
    if (!path_snapshot) {
        result.error_code = path_snapshot.error().code;
        result.error_message = path_snapshot.error().message;
        return result;
    }
    if (path_watcher_active && path_watcher.changed()) {
        result.error_code = ErrorCode::conflict;
        result.error_message =
            "project paths changed while the build snapshot was being taken";
        return result;
    }
    bool all_success = true;

    for (const ProjectTarget& target : project.targets) {
        TargetBuildResult target_result;
        target_result.target_name = target.name;
        progress.emit(
            TaskPhase::preparing,
            "preparing target " + target.name);
        const std::filesystem::path target_directory = build_root / target.name;
        const std::filesystem::path object_directory = target_directory / "obj";
        if (!platform::ensure_safe_directory(project.root, object_directory, target_result.error_message)) {
            target_result.error_code = path_failure_code(target_result.error_message);
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }
        const std::filesystem::path state_path = target_directory / "state.json";
        const TargetBuildState previous_state = load_target_state(state_path);
        const bool dependency_paths_changed =
            !previous_state.dependency_paths_tracked
            || previous_state.dependency_path_hash != path_snapshot->hash
            || previous_state.dependency_path_count != path_snapshot->count;

        const std::string target_signature =
            detail::target_signature(target, *toolchain, profile);

        std::vector<std::string> object_names;
        std::map<std::string, UnitState> current_units;
        std::map<std::string, DependencyState> current_dependency_files;
        DependencySignatureCache dependency_cache;
        std::vector<UnitCompilePlan> compile_plans;
        bool any_rebuilt = false;
        for (std::size_t index = 0; index < target.source_files.size(); ++index) {
            const std::string& source_relative = target.source_files[index];
            std::string path_error;
            const std::filesystem::path source =
                project.resolve_project_path(source_relative, path_error);
            std::error_code source_error;
            if (source.empty()
                || !std::filesystem::is_regular_file(source, source_error)) {
                target_result.error_code = path_error.empty()
                                               ? ErrorCode::not_found
                                               : ErrorCode::path_escape;
                target_result.error_message =
                    path_error.empty() ? "source file does not exist: " + source_relative
                                       : path_error;
                break;
            }
            const long long timestamp = source_timestamp(source, target_result.error_message);
            if (!target_result.error_message.empty()) {
                target_result.error_code = ErrorCode::io_error;
                break;
            }
            FileContentSignature source_content;
            if (!file_content_signature(source, source_content, target_result.error_message)) {
                target_result.error_code = ErrorCode::io_error;
                break;
            }
            const std::filesystem::path object_name = object_file_name(index);
            object_names.push_back((std::filesystem::path("obj") / object_name).generic_string());
            const std::filesystem::path object_path = object_directory / object_name;
            const auto previous = previous_state.units.find(source_relative);
            bool dependencies_current = false;
            if (previous != previous_state.units.end()
                && previous->second.dependencies_tracked) {
                dependencies_current = dependencies_are_current(
                    project,
                    previous->second.dependencies,
                    previous_state.dependency_files,
                    toolchain->trusted_include_directories,
                    dependency_cache);
            }
            const bool needs_compile =
                !std::filesystem::is_regular_file(object_path)
                || previous == previous_state.units.end()
                || previous->second.timestamp != timestamp
                || previous->second.size != static_cast<std::uint64_t>(source_content.size)
                || previous->second.content_hash != source_content.hash
                || !previous->second.dependencies_tracked
                || dependency_paths_changed
                || !dependencies_current
                || previous_state.target_signature != target_signature;
            if (!needs_compile) {
                UnitState cached_unit{
                    .timestamp = timestamp,
                    .size = static_cast<std::uint64_t>(source_content.size),
                    .content_hash = source_content.hash,
                    .dependencies = {},
                };
                cached_unit.dependencies_tracked = true;
                cached_unit.dependencies = previous->second.dependencies;
                for (const std::string& dependency : cached_unit.dependencies) {
                    const auto cached = dependency_cache.find(dependency);
                    if (cached != dependency_cache.end() && cached->second) {
                        current_dependency_files[dependency] = cached->second->state;
                    }
                }
                current_units[source_relative] = std::move(cached_unit);
                target_result.skipped_units.push_back(source_relative);
                progress.cached_unit(
                    "cached " + target.name + ":" + source_relative);
                continue;
            }

            const auto include_arguments =
                resolve_include_arguments(project, target, source);
            if (!include_arguments) {
                target_result.error_code = include_arguments.error().code;
                target_result.error_message = include_arguments.error().message;
                break;
            }
            const auto trusted_arguments = trusted_include_arguments(*toolchain);
            if (!trusted_arguments) {
                target_result.error_code = trusted_arguments.error().code;
                target_result.error_message = trusted_arguments.error().message;
                break;
            }
            std::vector<std::string> compiler_include_arguments = *include_arguments;
            compiler_include_arguments.insert(
                compiler_include_arguments.end(),
                trusted_arguments->begin(),
                trusted_arguments->end());

            BuildRequest compile;
            compile.source = source;
            compile.output = object_path;
            compile.compiler = *toolchain->probe.gxx;
            compile.configuration = request.configuration;
            compile.compiler_arguments = CompilerService::target_compile_arguments(
                profile.compiler_arguments,
                compiler_include_arguments,
                target.definitions);
            compile.use_profile_arguments = true;
            compile.compile_only = true;
            compile.capture_dependencies = true;
            progress.emit(
                TaskPhase::compiling,
                "compiling " + target.name + ":" + source_relative);
            compile_plans.push_back(UnitCompilePlan{
                .needs_compile = true,
                .source_relative = source_relative,
                .source = source,
                .object_path = object_path,
                .timestamp = timestamp,
                .source_size = static_cast<std::uint64_t>(source_content.size),
                .source_hash = source_content.hash,
                .request = std::move(compile),
            });
        }

        if (target_result.error_message.empty() && !compile_plans.empty()) {
            const auto outcomes = compile_project_units(
                compile_plans,
                request,
                request.max_parallel_compiles,
                [&progress, &target](
                    const UnitCompilePlan& plan,
                    const BuildResult& unit_result,
                    std::uint64_t elapsed_milliseconds) {
                    std::string action = "failed";
                    if (unit_result.success) {
                        action = "compiled";
                    } else if (unit_result.error_code == ErrorCode::cancelled) {
                        action = "cancelled";
                    } else if (unit_result.error_code == ErrorCode::process_timeout) {
                        action = "timed out";
                    }
                    progress.finished_unit(
                        action + " " + target.name + ":" + plan.source_relative
                            + " (" + std::to_string(elapsed_milliseconds) + " ms)",
                        unit_result.success);
                });
            ErrorCode first_error_code = ErrorCode::internal_error;
            std::string first_error_message;
            for (std::size_t index = 0; index < compile_plans.size(); ++index) {
                if (!outcomes[index]) {
                    if (first_error_message.empty()) {
                        first_error_code = ErrorCode::internal_error;
                        first_error_message =
                            "unit compilation produced no outcome: "
                            + compile_plans[index].source_relative;
                    }
                    continue;
                }
                const BuildResult& compiled = outcomes[index]->result;
                target_result.standard_output.append(compiled.process.standard_output);
                target_result.standard_error.append(compiled.process.standard_error);
                target_result.diagnostics.insert(
                    target_result.diagnostics.end(),
                    compiled.diagnostics.begin(),
                    compiled.diagnostics.end());
                if (!compiled.success && first_error_message.empty()) {
                    first_error_code = compiled.error_code == ErrorCode::internal_error
                                           ? ErrorCode::build_failed
                                           : compiled.error_code;
                    first_error_message = compiled.error_message.empty()
                                              ? "unit compilation failed"
                                              : compiled.error_message;
                }
            }
            if (!first_error_message.empty()) {
                target_result.error_code = first_error_code;
                target_result.error_message = std::move(first_error_message);
            } else {
                for (std::size_t index = 0; index < compile_plans.size(); ++index) {
                    const UnitCompilePlan& plan = compile_plans[index];
                    const auto& outcome = *outcomes[index];
                    const auto captured_dependencies = capture_project_dependencies(
                        project,
                        plan.source,
                        outcome.result.dependencies,
                        toolchain->trusted_include_directories,
                        current_dependency_files,
                        dependency_cache,
                        outcome.compile_started);
                    if (!captured_dependencies) {
                        target_result.error_code = captured_dependencies.error().code;
                        target_result.error_message =
                            captured_dependencies.error().message;
                        break;
                    }
                    UnitState captured_unit{
                        .timestamp = plan.timestamp,
                        .size = plan.source_size,
                        .content_hash = plan.source_hash,
                        .dependencies_tracked = true,
                        .dependencies = *captured_dependencies,
                    };
                    current_units[plan.source_relative] = std::move(captured_unit);
                    target_result.rebuilt_units.push_back(plan.source_relative);
                    any_rebuilt = true;
                }
            }
        }

        if (!target_result.error_message.empty()) {
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }

        if (path_watcher_active && path_watcher.changed()) {
            target_result.error_code = ErrorCode::conflict;
            target_result.error_message = path_watcher.failed()
                                              ? "project directory watcher failed"
                                              : "project paths changed during target build";
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }
        const Status stable_inputs = detail::verify_target_inputs_stable(
            project,
            *path_snapshot,
            current_units,
            current_dependency_files,
            toolchain->trusted_include_directories,
            !path_watcher_active);
        if (path_watcher_active && path_watcher.changed()) {
            target_result.error_code = ErrorCode::conflict;
            target_result.error_message = path_watcher.failed()
                                              ? "project directory watcher failed"
                                              : "project paths changed during target build";
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }
        if (!stable_inputs) {
            target_result.error_code = stable_inputs.error().code;
            target_result.error_message = stable_inputs.error().message;
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }

        const std::string output_name = output_file_name(target);
        const std::filesystem::path output_path = target_directory / output_name;
        const bool need_link = any_rebuilt || !previous_state.linked
                            || !std::filesystem::is_regular_file(output_path)
                            || dependency_paths_changed
                            || previous_state.target_signature != target_signature;
        if (need_link) {
            progress.emit(
                TaskPhase::linking,
                "linking target " + target.name);
            LinkRequest link;
            link.toolchain_root = toolchain->root;
            link.compiler = *toolchain->probe.gxx;
            switch (target.type) {
            case ProjectTargetType::executable:
                link.output_kind = LinkOutputKind::executable;
                break;
            case ProjectTargetType::gui_executable:
                link.output_kind = LinkOutputKind::gui_executable;
                break;
            case ProjectTargetType::static_library:
                link.output_kind = LinkOutputKind::static_library;
                break;
            case ProjectTargetType::shared_library:
                link.output_kind = LinkOutputKind::shared_library;
                break;
            }
            link.working_directory = target_directory;
            link.object_files = object_names;
            link.output_name = output_name;
            link.cancellation = request.cancellation;
            link.stop_token = request.stop_token;
            link.on_standard_output = request.on_standard_output;
            link.on_standard_error = request.on_standard_error;
            link.timeout_milliseconds = request.timeout_milliseconds;
            const LinkResult linked = CompilerService::link(link);
            target_result.standard_output.append(linked.process.standard_output);
            target_result.standard_error.append(linked.process.standard_error);
            target_result.diagnostics.insert(
                target_result.diagnostics.end(),
                linked.diagnostics.begin(), linked.diagnostics.end());
            if (!linked.success) {
                target_result.error_code = linked.error_code == ErrorCode::internal_error
                                               ? ErrorCode::build_failed
                                               : linked.error_code;
                target_result.error_message = linked.error_message.empty()
                                                ? "target link failed"
                                                : linked.error_message;
                all_success = false;
            } else {
                progress.emit(
                    TaskPhase::linking,
                    "linked target " + target.name);
            }
        }

        if (target_result.error_message.empty()) {
            target_result.success = true;
            target_result.output_file = output_path;
            progress.emit(
                TaskPhase::running,
                "target completed " + target.name);
        }
        const TargetBuildState next_state{
            .headers = {},
            .dependency_path_hash = path_snapshot->hash,
            .dependency_path_count = path_snapshot->count,
            .dependency_paths_tracked = true,
            .dependency_files = std::move(current_dependency_files),
            .target_signature = target_signature,
            .linked = target_result.success,
            .units = current_units,
        };
        std::string state_error;
        if (!save_target_state(state_path, next_state, state_error)
            && target_result.success) {
            target_result.success = false;
            target_result.error_code = ErrorCode::io_error;
            target_result.error_message = "cannot save build state: " + state_error;
            all_success = false;
        } else {
            progress.emit(
                TaskPhase::saving_state,
                "saved state for " + target.name);
        }
        remember_target_failure(result, target_result);
        result.targets.push_back(std::move(target_result));
    }

    result.success = all_success && !result.targets.empty();
    if (!result.success && result.error_code == ErrorCode::internal_error) {
        result.error_code = ErrorCode::build_failed;
    }
    if (!result.success && result.error_message.empty()) {
        result.error_message = "one or more project targets failed";
    }
    return result;
}

Status ProjectBuildService::clean_status(
    const std::filesystem::path& project_file) {
    ProjectFile project;
    std::string error;
    if (!project.load_from_file(project_file, error)) {
        return std::unexpected(Error{ErrorCode::project_invalid, std::move(error)});
    }
    ProjectBuildLock build_lock;
    const Status lock_status = build_lock.acquire(project.root);
    if (!lock_status) {
        return std::unexpected(lock_status.error());
    }
    return clean_project_build_tree(project.root);
}

bool ProjectBuildService::clean(
    const std::filesystem::path& project_file,
    std::string& error) {
    const Status cleaned = clean_status(project_file);
    if (cleaned) {
        return true;
    }
    error = cleaned.error().message;
    return false;
}

}  // namespace crystal::ide
