#include "project_build_plan.hpp"

#include "path_codec.hpp"

#include <algorithm>
#include <sstream>

namespace crystal::ide::detail {

namespace {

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

}  // namespace

std::filesystem::path object_file_name(std::size_t index) {
    std::ostringstream output;
    output << "unit-" << index << ".o";
    return output.str();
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
    const std::string name =
        configuration == BuildConfiguration::debug ? "debug" : "release";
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

std::string target_signature(
    const ProjectTarget& target,
    const ToolchainDefinition& toolchain,
    const BuildProfile& profile) {
    std::ostringstream signature;
    signature << target.name << '|' << project_target_type_name(target.type) << '|'
              << output_file_name(target) << '|';
    if (toolchain.probe.gxx) {
        signature << *toolchain.probe.gxx << '|';
    } else {
        signature << "<no-gxx>|";
    }
    signature << toolchain.probe.gxx_version << '|';
    for (const std::string& value : target.include_directories) {
        signature << "I:" << value << '|';
    }
    for (const std::string& value : target.definitions) {
        signature << "D:" << value << '|';
    }
    for (const std::string& value : profile.compiler_arguments) {
        signature << "A:" << value << '|';
    }
    for (const std::filesystem::path& directory :
         toolchain.trusted_include_directories) {
        signature << "P:" << path_utf8(directory) << '|';
    }
    for (std::size_t index = 0; index < target.source_files.size(); ++index) {
        signature << "S:" << index << ':' << target.source_files[index] << '|';
    }
    return signature.str();
}

Result<std::vector<std::string>> resolve_include_arguments(
    const ProjectFile& project,
    const ProjectTarget& target,
    const std::filesystem::path& source) {
    std::vector<std::string> arguments;
    for (const std::string& include : target.include_directories) {
        std::string error;
        const std::filesystem::path include_path =
            project.resolve_project_path(include, error);
        const std::filesystem::path relative =
            include_path.lexically_relative(source.parent_path());
        if (!error.empty() || include_path.empty() || relative.empty()
            || !is_ascii(relative)) {
            return std::unexpected(Error{
                error.empty() ? ErrorCode::unsupported : ErrorCode::path_escape,
                "unsupported include directory encoding: " + include,
            });
        }
        arguments.push_back(relative.generic_string());
    }
    return arguments;
}

Result<std::vector<std::string>> trusted_include_arguments(
    const ToolchainDefinition& toolchain) {
    std::vector<std::string> arguments;
    for (const std::filesystem::path& directory :
         toolchain.trusted_include_directories) {
        std::error_code filesystem_error;
        if (!std::filesystem::is_directory(directory, filesystem_error)
            || filesystem_error) {
            return std::unexpected(Error{
                ErrorCode::toolchain_unavailable,
                "trusted include directory is missing: " + path_utf8(directory),
            });
        }
        if (!is_ascii(directory)) {
            return std::unexpected(Error{
                ErrorCode::unsupported,
                "trusted include directory encoding is unsupported: "
                    + path_utf8(directory),
            });
        }
        arguments.push_back(path_utf8(directory));
    }
    return arguments;
}

}  // namespace crystal::ide::detail
