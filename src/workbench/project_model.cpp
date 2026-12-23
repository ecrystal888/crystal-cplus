#include "crystal/ide/project.hpp"

#include "path_codec.hpp"
#include "platform_adapter.hpp"
#include "project_json.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace crystal::ide {

namespace {
using detail::Json;
using detail::json_depth_limit;
using detail::path_from_utf8;
using detail::project_file_limit;
using detail::read_json_file;
using detail::write_json_atomic;

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

bool valid_identifier(const std::string& value) {
    return !value.empty()
        && std::all_of(value.begin(), value.end(), [](unsigned char character) {
               return std::isalnum(character) != 0 || character == '_'
                   || character == '-' || character == '.';
           });
}

bool validate_relative_path(const std::string& value, std::string& error) {
    const std::filesystem::path path = path_from_utf8(value);
    if (path.empty() || path.is_absolute() || path.has_root_name()
        || path.has_root_directory()) {
        error = "project path must be relative: " + value;
        return false;
    }
    for (const auto& component : path) {
        if (component == "..") {
            error = "project path cannot escape the project root: " + value;
            return false;
        }
    }
    return true;
}

Json target_to_json(const ProjectTarget& target) {
    return {
        {"name", target.name},
        {"type", project_target_type_name(target.type)},
        {"sourceFiles", target.source_files},
        {"includeDirectories", target.include_directories},
        {"definitions", target.definitions},
        {"outputName", target.output_name},
    };
}

std::optional<ProjectTargetType> parse_target_type(std::string value) {
    value = lowercase(std::move(value));
    if (value == "executable") {
        return ProjectTargetType::executable;
    }
    if (value == "gui_executable") {
        return ProjectTargetType::gui_executable;
    }
    if (value == "static_library") {
        return ProjectTargetType::static_library;
    }
    if (value == "shared_library") {
        return ProjectTargetType::shared_library;
    }
    return std::nullopt;
}

std::vector<ProjectTarget> parse_targets(
    const Json& targets,
    std::string& error) {
    std::vector<ProjectTarget> parsed;
    if (!targets.is_array()) {
        error = "project targets must be an array";
        return {};
    }
    for (const Json& item : targets) {
        ProjectTarget target;
        target.name = item.value("name", "");
        if (!valid_identifier(target.name)) {
            error = "invalid project target name: " + target.name;
            return {};
        }
        const auto type = parse_target_type(item.value("type", ""));
        if (!type) {
            error = "unknown project target type";
            return {};
        }
        target.type = *type;
        target.source_files = item.value("sourceFiles", std::vector<std::string>{});
        target.include_directories =
            item.value("includeDirectories", std::vector<std::string>{});
        target.definitions = item.value("definitions", std::vector<std::string>{});
        target.output_name = item.value("outputName", "");
        if (target.source_files.empty()) {
            error = "project target has no source files: " + target.name;
            return {};
        }
        if (!target.output_name.empty() && !valid_identifier(target.output_name)) {
            error = "invalid output name for target " + target.name;
            return {};
        }
        for (const std::string& source : target.source_files) {
            if (!validate_relative_path(source, error)) {
                return {};
            }
        }
        for (const std::string& include : target.include_directories) {
            if (!validate_relative_path(include, error)) {
                return {};
            }
        }
        parsed.push_back(std::move(target));
    }
    return parsed;
}

}  // namespace

const char* project_target_type_name(ProjectTargetType type) {
    switch (type) {
    case ProjectTargetType::executable:
        return "executable";
    case ProjectTargetType::gui_executable:
        return "gui_executable";
    case ProjectTargetType::static_library:
        return "static_library";
    case ProjectTargetType::shared_library:
        return "shared_library";
    }
    return "executable";
}

bool ProjectFile::load_from_file(
    const std::filesystem::path& path,
    std::string& error) {
    try {
        Json document;
        if (!read_json_file(
                path, project_file_limit, json_depth_limit, document, error)) {
            return false;
        }
        schema_version = document.value("schemaVersion", 0);
        if (schema_version != 1) {
            error = "unsupported project schema version";
            return false;
        }
        name = document.at("name").get<std::string>();
        if (name.empty()) {
            error = "project name is empty";
            return false;
        }
        targets = parse_targets(document.at("targets"), error);
        if (!error.empty()) {
            return false;
        }
        std::vector<std::string> names;
        for (const auto& target : targets) {
            if (std::find(names.begin(), names.end(), target.name) != names.end()) {
                error = "duplicate project target name: " + target.name;
                return false;
            }
            names.push_back(target.name);
        }
        std::error_code filesystem_error;
        root = std::filesystem::weakly_canonical(
            std::filesystem::absolute(path, filesystem_error).parent_path(),
            filesystem_error);
        if (filesystem_error || root.empty()) {
            error = "cannot resolve project root: " + filesystem_error.message();
            return false;
        }
        return true;
    } catch (const std::exception& exception) {
        error = std::string("invalid project file: ") + exception.what();
        return false;
    }
}

bool ProjectFile::save_to_file(
    const std::filesystem::path& path,
    std::string& error) const {
    Json targets_json = Json::array();
    for (const ProjectTarget& target : targets) {
        targets_json.push_back(target_to_json(target));
    }
    return write_json_atomic(
        path,
        Json{
            {"schemaVersion", schema_version},
            {"name", name},
            {"targets", targets_json},
        },
        error,
        project_file_limit);
}

const ProjectTarget* ProjectFile::find_target(const std::string& target_name) const {
    const auto iterator = std::find_if(
        targets.begin(), targets.end(), [&target_name](const auto& target) {
            return target.name == target_name;
        });
    return iterator == targets.end() ? nullptr : &*iterator;
}

std::filesystem::path ProjectFile::resolve_project_path(
    const std::string& relative,
    std::string& error) const {
    if (!validate_relative_path(relative, error)) {
        return {};
    }
    const std::filesystem::path candidate =
        (root / path_from_utf8(relative)).lexically_normal();
    if (!platform::validate_contained_path(root, candidate, error)) {
        return {};
    }
    return candidate;
}

}  // namespace crystal::ide
