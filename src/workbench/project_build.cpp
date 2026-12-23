#include "crystal/ide/project.hpp"

#include "crystal/ide/toolchain.hpp"
#include "async_operation.hpp"
#include "path_codec.hpp"
#include "platform_adapter.hpp"
#include "project_state.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>

namespace crystal::ide {

namespace {
using detail::FileContentSignature;
using detail::HeaderSignature;
using detail::TargetBuildState;
using detail::UnitState;
using detail::file_content_signature;
using detail::is_ascii;
using detail::load_target_state;
using detail::save_target_state;
using detail::scan_project_headers;
using detail::source_timestamp;
using detail::path_utf8;

class ProjectBuildLock final {
public:
    bool acquire(const std::filesystem::path& project_root, std::string& error) {
        const std::filesystem::path lock_path = project_root / ".crystal-build.lock";
        std::string busy_error = "project build is already in progress";
        return lock_.acquire(
            lock_path,
            error,
            busy_error);
    }

private:
    platform::FileLock lock_;
};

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

}  // namespace

ProjectBuildResult ProjectBuildService::build(const ProjectBuildRequest& request) {
    ProjectBuildResult result;
    ProjectFile project;
    if (!project.load_from_file(request.project_file, result.error_message)) {
        return result;
    }
    ProjectBuildLock build_lock;
    if (!build_lock.acquire(project.root, result.error_message)) {
        return result;
    }
    if (request.on_event) {
        request.on_event(TaskPhase::preparing, "preparing project build");
    }
    ToolchainRegistry registry;
    if (!registry.load_from_file(request.toolchain_registry, result.error_message)) {
        return result;
    }
    const std::string toolchain_id = request.toolchain_id.empty()
                                         ? registry.default_toolchain_id()
                                         : request.toolchain_id;
    const ToolchainDefinition* toolchain = registry.find(toolchain_id);
    if (toolchain == nullptr || !toolchain->enabled || !toolchain->probe.ready()
        || !toolchain->probe.gxx) {
        result.error_message = "project toolchain is missing, disabled or not ready";
        return result;
    }
    BuildProfile profile;
    if (!profile_for(*toolchain, request.configuration, profile, result.error_message)) {
        return result;
    }

    const std::string configuration_name =
        request.configuration == BuildConfiguration::debug ? "debug" : "release";
    const std::filesystem::path build_root = project.root / ".crystal-build" / configuration_name;
    HeaderSignature headers;
    if (!scan_project_headers(project.root, headers, result.error_message)) {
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
            all_success = false;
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
                target_result.error_message =
                    path_error.empty() ? "source file does not exist: " + source_relative
                                       : path_error;
                break;
            }
            const long long timestamp = source_timestamp(source, target_result.error_message);
            if (!target_result.error_message.empty()) {
                break;
            }
            FileContentSignature source_content;
            if (!file_content_signature(source, source_content, target_result.error_message)) {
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

            BuildRequest compile;
            compile.source = source;
            compile.output = object_path;
            compile.compiler = *toolchain->probe.gxx;
            compile.configuration = request.configuration;
            compile.compiler_arguments = profile.compiler_arguments;
            compile.use_profile_arguments = true;
            compile.compile_only = true;
            compile.cancellation = request.cancellation;
            compile.stop_token = request.stop_token;
            compile.on_standard_output = request.on_standard_output;
            compile.on_standard_error = request.on_standard_error;
            compile.timeout_milliseconds = request.timeout_milliseconds;
            for (const std::string& include : target.include_directories) {
                const std::filesystem::path include_path =
                    project.resolve_project_path(include, path_error);
                const std::filesystem::path relative =
                    include_path.lexically_relative(source.parent_path());
                if (!path_error.empty() || relative.empty() || !is_ascii(relative)) {
                    target_result.error_message =
                        "unsupported include directory encoding: " + include;
                    break;
                }
                compile.compiler_arguments.emplace_back("-I");
                compile.compiler_arguments.push_back(relative.generic_string());
            }
            if (!target_result.error_message.empty()) {
                break;
            }
            for (const std::string& definition : target.definitions) {
                compile.compiler_arguments.push_back("-D" + definition);
            }
            const BuildResult compiled = CompilerService::build(compile);
            target_result.standard_output.append(compiled.process.standard_output);
            target_result.standard_error.append(compiled.process.standard_error);
            target_result.diagnostics.insert(
                target_result.diagnostics.end(),
                compiled.diagnostics.begin(), compiled.diagnostics.end());
            if (!compiled.success) {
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
            ProcessRequest link;
            if (target.type == ProjectTargetType::static_library) {
                const std::filesystem::path ar = toolchain->root / "bin" / "ar.exe";
                if (!std::filesystem::is_regular_file(ar)) {
                    target_result.error_message = "toolchain ar.exe is missing";
                } else {
                    link.executable = ar;
                    link.arguments = {"rcsD", output_name};
                    link.arguments.insert(
                        link.arguments.end(), object_names.begin(), object_names.end());
                }
            } else {
                link.executable = *toolchain->probe.gxx;
                link.arguments.emplace_back("-static");
                link.arguments.emplace_back("-static-libgcc");
                link.arguments.emplace_back("-static-libstdc++");
                if (target.type == ProjectTargetType::gui_executable) {
                    link.arguments.emplace_back("-mwindows");
                } else if (target.type == ProjectTargetType::shared_library) {
                    link.arguments.emplace_back("-shared");
                }
                link.arguments.insert(
                    link.arguments.end(), object_names.begin(), object_names.end());
                link.arguments.emplace_back("-o");
                link.arguments.push_back(output_name);
            }
            if (!target_result.error_message.empty()) {
                all_success = false;
                result.targets.push_back(std::move(target_result));
                continue;
            }
            link.working_directory = target_directory;
            link.cancellation = request.cancellation;
            link.stop_token = request.stop_token;
            link.on_standard_output = request.on_standard_output;
            link.on_standard_error = request.on_standard_error;
            link.timeout_milliseconds = request.timeout_milliseconds;
            const ProcessResult linked = ProcessRunner::run(link);
            target_result.standard_output.append(linked.standard_output);
            target_result.standard_error.append(linked.standard_error);
            const std::string link_output =
                linked.standard_error + "\n" + linked.standard_output;
            const auto link_diagnostics = parse_gcc_diagnostics(link_output);
            target_result.diagnostics.insert(
                target_result.diagnostics.end(),
                link_diagnostics.begin(), link_diagnostics.end());
            if (!linked.started || linked.timed_out
                || linked.termination_reason != ProcessTerminationReason::exited
                || linked.exit_code != 0 || !std::filesystem::is_regular_file(output_path)) {
                target_result.error_message =
                    linked.error_message.empty() ? "target link failed" : linked.error_message;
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
            target_result.error_message = "cannot save build state: " + state_error;
            all_success = false;
        } else if (request.on_event) {
            request.on_event(
                TaskPhase::saving_state,
                "saved state for " + target.name);
        }
        result.targets.push_back(std::move(target_result));
    }

    result.success = all_success && !result.targets.empty();
    if (!result.success && result.error_message.empty()) {
        result.error_message = "one or more project targets failed";
    }
    return result;
}

bool ProjectBuildService::clean(
    const std::filesystem::path& project_file,
    std::string& error) {
    ProjectFile project;
    if (!project.load_from_file(project_file, error)) {
        return false;
    }
    ProjectBuildLock build_lock;
    if (!build_lock.acquire(project.root, error)) {
        return false;
    }
    const std::filesystem::path build_root = project.root / ".crystal-build";
    std::error_code filesystem_error;
    if (!std::filesystem::exists(build_root, filesystem_error)) {
        return !filesystem_error;
    }
    if (!platform::validate_contained_path(project.root, build_root, error)) {
        return false;
    }
    std::filesystem::path offending;
    std::string inspect_error;
    if (platform::tree_contains_reparse_point(build_root, offending, inspect_error)) {
        error = "refusing to clean a build tree containing a junction or symbolic link: "
              + path_utf8(offending);
        return false;
    }
    if (!inspect_error.empty()) {
        error = "cannot inspect project build tree: " + inspect_error;
        return false;
    }
    std::filesystem::remove_all(build_root, filesystem_error);
    if (filesystem_error) {
        error = "cannot clean project build directory: " + filesystem_error.message();
        return false;
    }
    return true;
}

struct ProjectBuildTask::Impl final {
    explicit Impl(ProjectBuildRequest request)
        : operation([request = std::move(request)](std::stop_token token) mutable {
              request.stop_token = token;
              detail::AsyncOutcome<ProjectBuildResult> outcome;
              try {
                  outcome.result = ProjectBuildService::build(request);
                  outcome.succeeded = outcome.result.success;
                  outcome.cancelled = token.stop_requested()
                                   || (request.cancellation
                                       && request.cancellation->load());
              } catch (const std::exception& error) {
                  outcome.result.error_message =
                      std::string("project build task failed: ") + error.what();
                  outcome.succeeded = false;
              }
              return outcome;
          }) {}

    detail::AsyncOperation<ProjectBuildResult> operation;
};

ProjectBuildTask::ProjectBuildTask(ProjectBuildRequest request)
    : impl_(std::make_shared<Impl>(std::move(request))) {}

ProjectBuildTask::~ProjectBuildTask() = default;

bool ProjectBuildTask::start() {
    return impl_->operation.start();
}

bool ProjectBuildTask::execute_inline() {
    return impl_->operation.execute_inline();
}

void ProjectBuildTask::cancel() {
    impl_->operation.cancel();
}

TaskStatus ProjectBuildTask::status() const {
    return impl_->operation.status();
}

bool ProjectBuildTask::finished() const {
    return impl_->operation.finished();
}

std::optional<ProjectBuildResult> ProjectBuildTask::result() const {
    return impl_->operation.result();
}

ProjectBuildResult ProjectBuildTask::wait() {
    return impl_->operation.wait();
}

ProjectBuildResult ProjectBuildTask::wait_scheduled() {
    return impl_->operation.wait_scheduled();
}

}  // namespace crystal::ide
