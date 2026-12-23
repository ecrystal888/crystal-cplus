#include "crystal/ide/project.hpp"

#include "crystal/ide/toolchain.hpp"
#include "path_codec.hpp"
#include "platform_adapter.hpp"
#include "project_state.hpp"
#include "project_workspace.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <sstream>
#include <utility>

namespace crystal::ide {

namespace {
using detail::FileContentSignature;
using detail::HeaderSignature;
using detail::ProjectBuildLock;
using detail::TargetBuildState;
using detail::UnitState;
using detail::clean_project_build_tree;
using detail::file_content_signature;
using detail::is_ascii;
using detail::load_target_state;
using detail::save_target_state;
using detail::scan_project_headers;
using detail::source_timestamp;

std::filesystem::path object_file_name(std::size_t index) {
    std::ostringstream output;
    output << "unit-" << index << ".o";
    return output.str();
}

std::string output_extension(ProjectTargetType type) {
    switch (type) {
    case ProjectTargetType::static_library:
        return ".a";
    case ProjectTargetType::shared_library:
        return ".dll";
    case ProjectTargetType::executable:
    case ProjectTargetType::gui_executable:
        return ".exe";
    }
    return ".exe";
}

std::string output_file_name(const ProjectTarget& target) {
    const std::string base = target.output_name.empty() ? target.name : target.output_name;
    if (target.type == ProjectTargetType::static_library) {
        return "lib" + base + output_extension(target.type);
    }
    return base + output_extension(target.type);
}

bool profile_for(
    const ToolchainDefinition& toolchain,
    BuildConfiguration configuration,
    BuildProfile& profile,
    std::string& error) {
    const std::string name = configuration == BuildConfiguration::debug ? "debug" : "release";
    const auto iterator = std::find_if(
        toolchain.profiles.begin(), toolchain.profiles.end(), [&name](const auto& item) {
            return item.name == name;
        });
    if (iterator == toolchain.profiles.end()) {
        error = "selected toolchain has no profile: " + name;
        return false;
    }
    profile = *iterator;
    return true;
}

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
    if (request.on_event) {
        request.on_event(TaskPhase::preparing, "preparing project build");
    }
    ToolchainRegistry registry;
    if (!registry.load_from_file(request.toolchain_registry, result.error_message)) {
        result.error_code = ErrorCode::toolchain_unavailable;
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
    HeaderSignature headers;
    if (!scan_project_headers(project.root, headers, result.error_message)) {
        result.error_code = ErrorCode::io_error;
        return result;
    }
    bool all_success = true;

    for (const ProjectTarget& target : project.targets) {
        TargetBuildResult target_result;
        target_result.target_name = target.name;
        if (request.on_event) {
            request.on_event(
                TaskPhase::preparing,
                "preparing target " + target.name);
        }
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

        std::ostringstream signature_stream;
        signature_stream << target.name << '|' << project_target_type_name(target.type) << '|'
                         << output_file_name(target) << '|' << *toolchain->probe.gxx << '|'
                         << toolchain->probe.gxx_version << '|';
        for (const std::string& value : target.include_directories) {
            signature_stream << "I:" << value << '|';
        }
        for (const std::string& value : target.definitions) {
            signature_stream << "D:" << value << '|';
        }
        for (const std::string& value : profile.compiler_arguments) {
            signature_stream << "A:" << value << '|';
        }
        for (std::size_t index = 0; index < target.source_files.size(); ++index) {
            signature_stream << "S:" << index << ':' << target.source_files[index] << '|';
        }
        const std::string target_signature = signature_stream.str();

        std::vector<std::string> object_names;
        std::map<std::string, UnitState> current_units;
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
            const UnitState unit_state{
                .timestamp = timestamp,
                .size = static_cast<std::uint64_t>(source_content.size),
                .content_hash = source_content.hash,
            };
            current_units[source_relative] = unit_state;
            const std::filesystem::path object_path = object_directory / object_name;
            const auto previous = previous_state.units.find(source_relative);
            const bool needs_compile =
                !std::filesystem::is_regular_file(object_path)
                || previous == previous_state.units.end()
                || previous->second.timestamp != unit_state.timestamp
                || previous->second.size != unit_state.size
                || previous->second.content_hash != unit_state.content_hash
                || previous_state.headers.newest != headers.newest
                || previous_state.headers.count != headers.count
                || previous_state.headers.content_hash != headers.content_hash
                || previous_state.target_signature != target_signature;
            if (!needs_compile) {
                target_result.skipped_units.push_back(source_relative);
                if (request.on_event) {
                    request.on_event(
                        TaskPhase::compiling,
                        "cached " + target.name + ":" + source_relative);
                }
                continue;
            }

            if (request.on_event) {
                request.on_event(
                    TaskPhase::compiling,
                    "compiling " + target.name + ":" + source_relative);
            }

            std::vector<std::string> include_arguments;
            for (const std::string& include : target.include_directories) {
                const std::filesystem::path include_path =
                    project.resolve_project_path(include, path_error);
                const std::filesystem::path relative =
                    include_path.lexically_relative(source.parent_path());
                if (!path_error.empty() || relative.empty() || !is_ascii(relative)) {
                    target_result.error_code = path_error.empty()
                                                   ? ErrorCode::unsupported
                                                   : ErrorCode::path_escape;
                    target_result.error_message =
                        "unsupported include directory encoding: " + include;
                    break;
                }
                include_arguments.push_back(relative.generic_string());
            }
            if (!target_result.error_message.empty()) {
                break;
            }

            BuildRequest compile;
            compile.source = source;
            compile.output = object_path;
            compile.compiler = *toolchain->probe.gxx;
            compile.configuration = request.configuration;
            compile.compiler_arguments = CompilerService::target_compile_arguments(
                profile.compiler_arguments,
                include_arguments,
                target.definitions);
            compile.use_profile_arguments = true;
            compile.compile_only = true;
            compile.cancellation = request.cancellation;
            compile.stop_token = request.stop_token;
            compile.on_standard_output = request.on_standard_output;
            compile.on_standard_error = request.on_standard_error;
            compile.timeout_milliseconds = request.timeout_milliseconds;
            const BuildResult compiled = CompilerService::build(compile);
            target_result.standard_output.append(compiled.process.standard_output);
            target_result.standard_error.append(compiled.process.standard_error);
            target_result.diagnostics.insert(
                target_result.diagnostics.end(),
                compiled.diagnostics.begin(), compiled.diagnostics.end());
            if (!compiled.success) {
                target_result.error_code = compiled.error_code == ErrorCode::internal_error
                                               ? ErrorCode::build_failed
                                               : compiled.error_code;
                target_result.error_message = compiled.error_message.empty()
                                                ? "unit compilation failed"
                                                : compiled.error_message;
                break;
            }
            target_result.rebuilt_units.push_back(source_relative);
            any_rebuilt = true;
            if (request.on_event) {
                request.on_event(
                    TaskPhase::compiling,
                    "compiled " + target.name + ":" + source_relative);
            }
        }

        if (!target_result.error_message.empty()) {
            all_success = false;
            remember_target_failure(result, target_result);
            result.targets.push_back(std::move(target_result));
            continue;
        }

        const std::string output_name = output_file_name(target);
        const std::filesystem::path output_path = target_directory / output_name;
        const bool need_link = any_rebuilt || !previous_state.linked
                            || !std::filesystem::is_regular_file(output_path)
                            || previous_state.headers.newest != headers.newest
                            || previous_state.headers.count != headers.count
                            || previous_state.headers.content_hash != headers.content_hash
                            || previous_state.target_signature != target_signature;
        if (need_link) {
            if (request.on_event) {
                request.on_event(
                    TaskPhase::linking,
                    "linking target " + target.name);
            }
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
                if (request.on_event) {
                    request.on_event(
                        TaskPhase::linking,
                        "linked target " + target.name);
                }
            }
        }

        if (target_result.error_message.empty()) {
            target_result.success = true;
            target_result.output_file = output_path;
            if (request.on_event) {
                request.on_event(
                    TaskPhase::running,
                    "target completed " + target.name);
            }
        }
        const TargetBuildState next_state{
            .headers = headers,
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
        } else if (request.on_event) {
            request.on_event(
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
