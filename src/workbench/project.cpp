#include "crystal/ide/project.hpp"

#include "crystal/ide/toolchain.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <fstream>
#include <map>
#include <sstream>
#include <type_traits>

#ifdef _WIN32
#include <windows.h>
#endif

namespace crystal::ide {

namespace {

using Json = nlohmann::json;

std::string lowercase(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char character) {
        return static_cast<char>(std::tolower(character));
    });
    return value;
}

std::string path_utf8(const std::filesystem::path& path) {
#ifdef _WIN32
    const std::wstring wide = path.wstring();
    if (wide.empty()) {
        return {};
    }
    const int required = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
        nullptr, 0, nullptr, nullptr);
    if (required <= 0) {
        return {};
    }
    std::string result(static_cast<std::size_t>(required), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, wide.data(), static_cast<int>(wide.size()),
            result.data(), required, nullptr, nullptr) == 0) {
        return {};
    }
    return result;
#else
    return path.string();
#endif
}

std::filesystem::path path_from_utf8(std::string_view value) {
#ifdef _WIN32
    const int required = MultiByteToWideChar(
        CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
        nullptr, 0);
    if (required <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(required), L'\0');
    if (MultiByteToWideChar(
            CP_UTF8, MB_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            wide.data(), required) == 0) {
        return {};
    }
    return std::filesystem::path(wide);
#else
    return std::filesystem::path(std::string(value));
#endif
}

bool is_ascii(const std::filesystem::path& path) {
    return std::all_of(path.native().begin(), path.native().end(), [](auto character) {
        return static_cast<std::make_unsigned_t<decltype(character)>>(character) <= 0x7FU;
    });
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

bool validate_contained_path(
    const std::filesystem::path& root,
    const std::filesystem::path& candidate,
    std::string& error) {
    const std::filesystem::path relative = candidate.lexically_relative(root);
    if (relative.empty() && candidate.lexically_normal() != root.lexically_normal()) {
        error = "path is outside the project root: " + path_utf8(candidate);
        return false;
    }
    std::filesystem::path current = root;
    for (const auto& component : relative) {
        if (component == "..") {
            error = "path escapes the project root: " + path_utf8(candidate);
            return false;
        }
        if (component == ".") {
            continue;
        }
        current /= component;
#ifdef _WIN32
        const DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const DWORD attribute_error = GetLastError();
            if (attribute_error == ERROR_FILE_NOT_FOUND
                || attribute_error == ERROR_PATH_NOT_FOUND) {
                continue;
            }
            error = "cannot inspect project path component: "
                  + std::error_code(
                        static_cast<int>(attribute_error), std::system_category())
                        .message();
            return false;
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "project path contains a junction or symbolic link: "
                  + path_utf8(current);
            return false;
        }
#else
        std::error_code status_error;
        const auto status = std::filesystem::symlink_status(current, status_error);
        if (!status_error && std::filesystem::is_symlink(status)) {
            error = "project path contains a symbolic link: " + path_utf8(current);
            return false;
        }
#endif
    }
    return true;
}

bool ensure_safe_directory(
    const std::filesystem::path& root,
    const std::filesystem::path& directory,
    std::string& error) {
    if (!validate_contained_path(root, directory, error)) {
        return false;
    }
    std::filesystem::path current = root;
    for (const auto& component : directory.lexically_relative(root)) {
        if (component == ".") {
            continue;
        }
        current /= component;
#ifdef _WIN32
        if (CreateDirectoryW(current.c_str(), nullptr) == 0) {
            const DWORD create_error = GetLastError();
            if (create_error != ERROR_ALREADY_EXISTS) {
                error = "cannot create safe project directory: "
                      + std::error_code(
                            static_cast<int>(create_error), std::system_category())
                            .message();
                return false;
            }
        }
        const DWORD attributes = GetFileAttributesW(current.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES
            || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0
            || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "project build directory is not a safe directory: "
                  + path_utf8(current);
            return false;
        }
#else
        std::error_code create_error;
        std::filesystem::create_directory(current, create_error);
        if (create_error) {
            error = "cannot create safe project directory: " + create_error.message();
            return false;
        }
#endif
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

bool write_json_atomic(
    const std::filesystem::path& path,
    const Json& document,
    std::string& error) {
    std::error_code filesystem_error;
    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path(), filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot create JSON directory: " + filesystem_error.message();
        return false;
    }
    static std::atomic<unsigned long long> sequence{0};
    std::filesystem::path temporary = path;
    temporary += std::filesystem::path(
        ".tmp." + std::to_string(sequence.fetch_add(1)));
    {
        std::ofstream output(temporary, std::ios::binary | std::ios::trunc);
        if (!output) {
            error = "cannot create temporary JSON file";
            return false;
        }
        output << document.dump(2) << '\n';
        output.flush();
        if (!output) {
            error = "cannot write JSON file";
            return false;
        }
    }
#ifdef _WIN32
    const bool replaced = MoveFileExW(
        temporary.c_str(),
        path.c_str(),
        MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
    if (!replaced) {
        error = std::error_code(static_cast<int>(GetLastError()), std::system_category())
                    .message();
        std::filesystem::remove(temporary, filesystem_error);
        return false;
    }
#else
    std::filesystem::rename(temporary, path, filesystem_error);
    if (filesystem_error) {
        error = filesystem_error.message();
        std::filesystem::remove(temporary, filesystem_error);
        return false;
    }
#endif
    return true;
}

bool json_depth_within(std::string_view text, std::size_t maximum_depth) {
    std::size_t depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (const char character : text) {
        if (in_string) {
            if (escaped) {
                escaped = false;
            } else if (character == '\\') {
                escaped = true;
            } else if (character == '"') {
                in_string = false;
            }
            continue;
        }
        if (character == '"') {
            in_string = true;
        } else if (character == '{' || character == '[') {
            ++depth;
            if (depth > maximum_depth) {
                return false;
            }
        } else if (character == '}' || character == ']') {
            if (depth == 0) {
                return false;
            }
            --depth;
        }
    }
    return depth == 0 && !in_string;
}

bool read_json_file(
    const std::filesystem::path& path,
    std::uintmax_t maximum_bytes,
    std::size_t maximum_depth,
    Json& document,
    std::string& error) {
    std::error_code filesystem_error;
    const std::uintmax_t size = std::filesystem::file_size(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot inspect JSON file size: " + filesystem_error.message();
        return false;
    }
    if (size > maximum_bytes) {
        error = "JSON file exceeds size limit";
        return false;
    }
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open JSON file";
        return false;
    }
    std::string text(static_cast<std::size_t>(size), '\0');
    if (size != 0) {
        input.read(text.data(), static_cast<std::streamsize>(size));
    }
    if (!input && !input.eof()) {
        error = "cannot read JSON file";
        return false;
    }
    if (!json_depth_within(text, maximum_depth)) {
        error = "JSON nesting exceeds limit or is malformed";
        return false;
    }
    try {
        document = Json::parse(text);
        return true;
    } catch (const std::exception& exception) {
        error = exception.what();
        return false;
    }
}

constexpr std::uintmax_t project_file_limit = 1024U * 1024U;
constexpr std::uintmax_t state_file_limit = 16U * 1024U * 1024U;
constexpr std::size_t json_depth_limit = 64;

class ProjectBuildLock final {
public:
    ProjectBuildLock() = default;
    ProjectBuildLock(const ProjectBuildLock&) = delete;
    ProjectBuildLock& operator=(const ProjectBuildLock&) = delete;
    ~ProjectBuildLock() { release(); }

    bool acquire(const std::filesystem::path& project_root, std::string& error) {
        const std::filesystem::path lock_path = project_root / ".crystal-build.lock";
#ifdef _WIN32
        const DWORD existing = GetFileAttributesW(lock_path.c_str());
        if (existing != INVALID_FILE_ATTRIBUTES
            && (existing & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "project build lock is a reparse point";
            return false;
        }
        handle_ = CreateFileW(
            lock_path.c_str(),
            GENERIC_READ | GENERIC_WRITE,
            0,
            nullptr,
            OPEN_ALWAYS,
            FILE_ATTRIBUTE_NORMAL,
            nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) {
            const DWORD open_error = GetLastError();
            if (open_error == ERROR_SHARING_VIOLATION
                || open_error == ERROR_LOCK_VIOLATION) {
                error = "project build is already in progress";
            } else {
                error = "cannot acquire project build lock: "
                      + std::error_code(
                            static_cast<int>(open_error), std::system_category())
                            .message();
            }
            return false;
        }
#else
        lock_path_ = lock_path;
        std::error_code filesystem_error;
        if (!std::filesystem::create_directory(lock_path, filesystem_error)) {
            error = "project build is already in progress";
            return false;
        }
        non_windows_directory_lock_ = true;
#endif
        return true;
    }

    void release() noexcept {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) {
            CloseHandle(handle_);
            handle_ = INVALID_HANDLE_VALUE;
        }
#else
        if (non_windows_directory_lock_) {
            std::error_code ignored;
            std::filesystem::remove(lock_path_, ignored);
            non_windows_directory_lock_ = false;
        }
#endif
    }

private:
#ifdef _WIN32
    HANDLE handle_{INVALID_HANDLE_VALUE};
#else
    std::filesystem::path lock_path_;
    bool non_windows_directory_lock_{false};
#endif
};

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

bool write_generated_file(
    const std::filesystem::path& path,
    std::string_view contents,
    std::string& error) {
    std::error_code filesystem_error;
    std::filesystem::create_directories(path.parent_path(), filesystem_error);
    if (filesystem_error) {
        error = "cannot create template directory: " + filesystem_error.message();
        return false;
    }
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    output << contents;
    if (!output) {
        error = "cannot write generated file: " + path_utf8(path);
        return false;
    }
    return true;
}

long long source_timestamp(const std::filesystem::path& path, std::string& error) {
    std::error_code filesystem_error;
    const auto timestamp = std::filesystem::last_write_time(path, filesystem_error);
    if (filesystem_error) {
        error = "cannot read source timestamp: " + filesystem_error.message();
        return 0;
    }
    return static_cast<long long>(timestamp.time_since_epoch().count());
}

struct HeaderSignature {
    long long newest{0};
    std::size_t count{0};
    std::uint64_t content_hash{1469598103934665603ULL};
};

struct FileContentSignature {
    std::uintmax_t size{0};
    std::uint64_t hash{1469598103934665603ULL};
};

void hash_byte(std::uint64_t& hash, unsigned char byte) {
    hash ^= byte;
    hash *= 1099511628211ULL;
}

bool append_file_hash(
    const std::filesystem::path& path,
    std::uint64_t& hash,
    std::uintmax_t& size,
    std::string& error) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        error = "cannot open dependency file: " + path_utf8(path);
        return false;
    }
    std::array<char, 16U * 1024U> buffer{};
    while (input) {
        input.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        const std::streamsize count = input.gcount();
        if (count <= 0) {
            break;
        }
        size += static_cast<std::uintmax_t>(count);
        for (std::streamsize index = 0; index < count; ++index) {
            hash_byte(
                hash,
                static_cast<unsigned char>(buffer[static_cast<std::size_t>(index)]));
        }
    }
    if (!input.eof()) {
        error = "cannot read dependency file: " + path_utf8(path);
        return false;
    }
    return true;
}

bool file_content_signature(
    const std::filesystem::path& path,
    FileContentSignature& signature,
    std::string& error) {
    signature = {};
    return append_file_hash(path, signature.hash, signature.size, error);
}

bool scan_headers(
    const std::filesystem::path& root,
    HeaderSignature& signature,
    std::string& error) {
    std::vector<std::filesystem::path> headers;
    std::error_code filesystem_error;
    std::filesystem::recursive_directory_iterator iterator(
        root,
        std::filesystem::directory_options::skip_permission_denied,
        filesystem_error);
    const std::filesystem::recursive_directory_iterator end;
    while (!filesystem_error && iterator != end) {
        if (iterator->is_directory(filesystem_error)) {
            const std::string directory_name = iterator->path().filename().string();
            if (directory_name == ".crystal-build" || directory_name == ".git"
                || directory_name == "build" || directory_name == "out") {
                iterator.disable_recursion_pending();
            }
        } else if (iterator->is_regular_file(filesystem_error)) {
            const std::string extension = lowercase(iterator->path().extension().string());
            if (extension == ".h" || extension == ".hpp" || extension == ".hh"
                || extension == ".hxx") {
                headers.push_back(iterator->path());
            }
        }
        iterator.increment(filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot scan project headers: " + filesystem_error.message();
        return false;
    }
    std::sort(headers.begin(), headers.end(), [&root](const auto& left, const auto& right) {
        return path_utf8(left.lexically_relative(root))
             < path_utf8(right.lexically_relative(root));
    });
    for (const auto& header : headers) {
        std::string timestamp_error;
        const long long timestamp = source_timestamp(header, timestamp_error);
        if (!timestamp_error.empty()) {
            error = timestamp_error;
            return false;
        }
        signature.newest = std::max(signature.newest, timestamp);
        ++signature.count;
        for (const char character : path_utf8(header.lexically_relative(root))) {
            hash_byte(signature.content_hash, static_cast<unsigned char>(character));
        }
        hash_byte(signature.content_hash, 0);
        std::uintmax_t header_size = 0;
        if (!append_file_hash(header, signature.content_hash, header_size, error)) {
            return false;
        }
    }
    return true;
}

struct UnitState {
    long long timestamp{0};
    std::uint64_t size{0};
    std::uint64_t content_hash{0};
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
        error);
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
    if (!validate_contained_path(root, candidate, error)) {
        return {};
    }
    return candidate;
}

ProjectCreationResult create_project_from_template(
    const std::string& template_name,
    const std::string& project_name,
    const std::filesystem::path& root_directory) {
    ProjectCreationResult result;
    if (!valid_identifier(project_name)) {
        result.error_message = "project name must contain letters, digits, '.', '-' or '_'";
        return result;
    }
    std::error_code filesystem_error;
    result.project_file = std::filesystem::absolute(root_directory, filesystem_error)
                        / "project.crystal.json";
    if (filesystem_error) {
        result.error_message = "cannot resolve project directory: " + filesystem_error.message();
        return result;
    }
    if (std::filesystem::exists(result.project_file)) {
        result.error_message = "project file already exists";
        return result;
    }
    std::filesystem::create_directories(result.project_file.parent_path(), filesystem_error);
    if (filesystem_error) {
        result.error_message = "cannot create project directory: " + filesystem_error.message();
        return result;
    }

    ProjectFile project;
    project.schema_version = 1;
    project.name = project_name;
    project.root = result.project_file.parent_path().lexically_normal();
    const auto generate = [&result](const std::filesystem::path& path, std::string_view contents) {
        return write_generated_file(path, contents, result.error_message);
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
        result.error_message = "unknown project template: " + template_name;
        return result;
    }

    if (!project.save_to_file(result.project_file, result.error_message)) {
        return result;
    }
    result.generated_files.push_back(result.project_file);
    result.success = true;
    return result;
}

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
    if (!scan_headers(project.root, headers, result.error_message)) {
        return result;
    }
    bool all_success = true;

    for (const ProjectTarget& target : project.targets) {
        TargetBuildResult target_result;
        target_result.target_name = target.name;
        const std::filesystem::path target_directory = build_root / target.name;
        const std::filesystem::path object_directory = target_directory / "obj";
        if (!ensure_safe_directory(project.root, object_directory, target_result.error_message)) {
            all_success = false;
            result.targets.push_back(std::move(target_result));
            continue;
        }
        const std::filesystem::path state_path = target_directory / "state.json";
        std::map<std::string, UnitState> previous_units;
        long long previous_headers = -1;
        std::size_t previous_header_count = 0;
        std::uint64_t previous_headers_hash = 0;
        std::string previous_target_signature;
        bool previous_linked = false;
        if (std::filesystem::exists(state_path)) {
            Json state;
            std::string state_error;
            if (read_json_file(
                    state_path,
                    state_file_limit,
                    json_depth_limit,
                    state,
                    state_error)) {
                try {
                previous_headers = state.value("headersSignature", -1LL);
                previous_header_count = state.value("headerCount", std::size_t{0});
                previous_headers_hash = state.value("headersContentHash", std::uint64_t{0});
                previous_target_signature = state.value("targetSignature", "");
                previous_linked = state.value("linked", false);
                for (const auto& [unit, timestamp] : state.at("units").items()) {
                    previous_units[unit] = UnitState{
                        .timestamp = timestamp.at("timestamp").get<long long>(),
                        .size = timestamp.at("size").get<std::uint64_t>(),
                        .content_hash = timestamp.at("contentHash").get<std::uint64_t>(),
                    };
                }
                } catch (...) {
                previous_units.clear();
                previous_headers = -1;
                previous_header_count = 0;
                previous_headers_hash = 0;
                previous_target_signature.clear();
                previous_linked = false;
                }
            }
        }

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
            const auto previous = previous_units.find(source_relative);
            const bool needs_compile =
                !std::filesystem::is_regular_file(object_path)
                || previous == previous_units.end()
                || previous->second.timestamp != unit_state.timestamp
                || previous->second.size != unit_state.size
                || previous->second.content_hash != unit_state.content_hash
                || previous_headers != headers.newest
                || previous_header_count != headers.count
                || previous_headers_hash != headers.content_hash
                || previous_target_signature != target_signature;
            if (!needs_compile) {
                target_result.skipped_units.push_back(source_relative);
                continue;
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
        }

        if (!target_result.error_message.empty()) {
            all_success = false;
            result.targets.push_back(std::move(target_result));
            continue;
        }

        const std::string output_name = output_file_name(target);
        const std::filesystem::path output_path = target_directory / output_name;
        const bool need_link = any_rebuilt || !previous_linked
                            || !std::filesystem::is_regular_file(output_path)
                            || previous_headers != headers.newest
                            || previous_header_count != headers.count
                            || previous_headers_hash != headers.content_hash
                            || previous_target_signature != target_signature;
        if (need_link) {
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
                previous_linked = false;
                all_success = false;
            } else {
                previous_linked = true;
            }
        }

        if (target_result.error_message.empty()) {
            target_result.success = true;
            target_result.output_file = output_path;
        }
        Json units = Json::object();
        for (const auto& [source_relative, unit_state] : current_units) {
            units[source_relative] = {
                {"timestamp", unit_state.timestamp},
                {"size", unit_state.size},
                {"contentHash", unit_state.content_hash},
            };
        }
        Json state{
            {"headersSignature", headers.newest},
            {"headerCount", headers.count},
            {"headersContentHash", headers.content_hash},
            {"targetSignature", target_signature},
            {"linked", target_result.success},
            {"units", units},
        };
        std::string state_error;
        if (!write_json_atomic(state_path, state, state_error) && target_result.success) {
            target_result.success = false;
            target_result.error_message = "cannot save build state: " + state_error;
            all_success = false;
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
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(build_root.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES
        || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        error = "refusing to clean a reparse-point build directory";
        return false;
    }
#endif
    std::filesystem::recursive_directory_iterator iterator(
        build_root,
        std::filesystem::directory_options::skip_permission_denied,
        filesystem_error);
    const std::filesystem::recursive_directory_iterator end;
    while (!filesystem_error && iterator != end) {
#ifdef _WIN32
        const DWORD child_attributes = GetFileAttributesW(iterator->path().c_str());
        if (child_attributes != INVALID_FILE_ATTRIBUTES
            && (child_attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            error = "refusing to clean a build tree containing a junction or symbolic link: "
                  + path_utf8(iterator->path());
            return false;
        }
#else
        if (iterator->is_symlink(filesystem_error)) {
            error = "refusing to clean a build tree containing a symbolic link";
            return false;
        }
#endif
        iterator.increment(filesystem_error);
    }
    if (filesystem_error) {
        error = "cannot inspect project build tree: " + filesystem_error.message();
        return false;
    }
    std::filesystem::remove_all(build_root, filesystem_error);
    if (filesystem_error) {
        error = "cannot clean project build directory: " + filesystem_error.message();
        return false;
    }
    return true;
}

}  // namespace crystal::ide
