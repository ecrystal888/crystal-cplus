#include "crystal/ide/project.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace crystal::ide {

namespace {

bool valid_identifier(const std::string& value) {
    return !value.empty()
        && std::all_of(value.begin(), value.end(), [](unsigned char character) {
               return std::isalnum(character) != 0 || character == '_'
                   || character == '-' || character == '.';
           });
}

bool write_generated_file(
    const std::filesystem::path& path,
    std::string_view contents,
    ErrorCode& error_code,
    std::string& error) {
    std::error_code filesystem_error;
    std::filesystem::create_directories(path.parent_path(), filesystem_error);
    if (filesystem_error) {
        error_code = ErrorCode::io_error;
        error = "cannot create template directory: " + filesystem_error.message();
        return false;
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
    if (!output) {
        error_code = ErrorCode::io_error;
        error = "cannot write generated file";
        return false;
    }
    return true;
}

}  // namespace

ProjectCreationResult create_project_from_template(
    const std::string& template_name,
    const std::string& project_name,
    const std::filesystem::path& root_directory) {
    ProjectCreationResult result;
    if (!valid_identifier(project_name)) {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "project name must contain letters, digits, '.', '-' or '_'";
        return result;
    }
    std::error_code filesystem_error;
    result.project_file = std::filesystem::absolute(root_directory, filesystem_error)
                        / "project.crystal.json";
    if (filesystem_error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot resolve project directory: " + filesystem_error.message();
        return result;
    }
    if (std::filesystem::exists(result.project_file)) {
        result.error_code = ErrorCode::conflict;
        result.error_message = "project file already exists";
        return result;
    }
    std::filesystem::create_directories(result.project_file.parent_path(), filesystem_error);
    if (filesystem_error) {
        result.error_code = ErrorCode::io_error;
        result.error_message = "cannot create project directory: " + filesystem_error.message();
        return result;
    }

    ProjectFile project;
    project.schema_version = 1;
    project.name = project_name;
    project.root = result.project_file.parent_path().lexically_normal();
    const auto generate = [&result](const std::filesystem::path& path, std::string_view contents) {
        return write_generated_file(
            path, contents, result.error_code, result.error_message);
    };

    const std::filesystem::path root = project.root;
    if (template_name == "console-cpp") {
        if (!generate(root / "include/greeting.hpp", "#pragma once\nconst char* greeting();\n")
            || !generate(
                root / "src/greeting.cpp",
                "#include \"greeting.hpp\"\nconst char* greeting() { return \"Hello, Crystal!\"; }\n")
            || !generate(
                root / "src/main.cpp",
                "#include <iostream>\n#include \"greeting.hpp\"\n"
                "int main() { std::cout << greeting() << '\\n'; return 0; }\n")) {
            return result;
        }
        project.targets.push_back(ProjectTarget{
            .name = "app",
            .type = ProjectTargetType::executable,
            .source_files = {"src/greeting.cpp", "src/main.cpp"},
            .include_directories = {"include"},
        });
        result.generated_files = {
            root / "include/greeting.hpp", root / "src/greeting.cpp", root / "src/main.cpp"};
    } else if (template_name == "console-c") {
        if (!generate(
                root / "src/main.c",
                "#include <stdio.h>\nint main(void) { puts(\"Hello, Crystal C!\"); return 0; }\n")) {
            return result;
        }
        project.targets.push_back(ProjectTarget{
            .name = "app",
            .type = ProjectTargetType::executable,
            .source_files = {"src/main.c"},
        });
        result.generated_files = {root / "src/main.c"};
    } else if (template_name == "gui-cpp") {
        if (!generate(
                root / "src/main.cpp",
                "#include <windows.h>\n"
                "int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {\n"
                "    MessageBoxA(nullptr, \"Hello, Crystal!\", \"Crystal C++ IDE\", MB_OK);\n"
                "    return 0;\n}\n")) {
            return result;
        }
        project.targets.push_back(ProjectTarget{
            .name = "app",
            .type = ProjectTargetType::gui_executable,
            .source_files = {"src/main.cpp"},
        });
        result.generated_files = {root / "src/main.cpp"};
    } else if (template_name == "static-library") {
        if (!generate(root / "include/mathlib.hpp", "#pragma once\nint add_values(int left, int right);\n")
            || !generate(
                root / "src/mathlib.cpp",
                "#include \"mathlib.hpp\"\nint add_values(int left, int right) { return left + right; }\n")) {
            return result;
        }
        project.targets.push_back(ProjectTarget{
            .name = "mathlib",
            .type = ProjectTargetType::static_library,
            .source_files = {"src/mathlib.cpp"},
            .include_directories = {"include"},
        });
        result.generated_files = {root / "include/mathlib.hpp", root / "src/mathlib.cpp"};
    } else if (template_name == "shared-library") {
        if (!generate(
                root / "src/plugin.cpp",
                "#define CRYSTAL_EXPORT __declspec(dllexport)\n"
                "extern \"C\" CRYSTAL_EXPORT int crystal_add(int left, int right) { return left + right; }\n")) {
            return result;
        }
        project.targets.push_back(ProjectTarget{
            .name = "plugin",
            .type = ProjectTargetType::shared_library,
            .source_files = {"src/plugin.cpp"},
        });
        result.generated_files = {root / "src/plugin.cpp"};
    } else {
        result.error_code = ErrorCode::invalid_argument;
        result.error_message = "unknown project template: " + template_name;
        return result;
    }

    if (!project.save_to_file(result.project_file, result.error_message)) {
        result.error_code = ErrorCode::io_error;
        return result;
    }
    result.generated_files.push_back(result.project_file);
    result.success = true;
    return result;
}

}  // namespace crystal::ide
