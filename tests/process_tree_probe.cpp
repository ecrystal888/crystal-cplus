#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>

#ifdef _WIN32
#include <windows.h>
#endif

#ifdef _WIN32
std::wstring current_executable() {
    std::wstring path(32768, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (length == 0 || length >= static_cast<DWORD>(path.size())) {
        return {};
    }
    path.resize(static_cast<std::size_t>(length));
    return path;
}

int run_child(const std::filesystem::path& pid_file) {
    std::ofstream output(pid_file, std::ios::binary | std::ios::trunc);
    if (!output) {
        return 2;
    }
    output << GetCurrentProcessId() << '\n';
    output.close();
    Sleep(30U * 1000U);
    return 0;
}

int run_parent(const std::filesystem::path& pid_file) {
    const std::wstring executable = current_executable();
    if (executable.empty()) {
        return 2;
    }
    std::wstring command_line = L"\"" + executable + L"\" tree-child \""
                              + pid_file.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(
            executable.c_str(),
            command_line.data(),
            nullptr,
            nullptr,
            TRUE,
            0,
            nullptr,
            nullptr,
            &startup,
            &process)
        == 0) {
        return 2;
    }
    CloseHandle(process.hThread);
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    unsigned long child_pid = 0;
    const auto read_pid = [&pid_file, &child_pid]() {
        std::ifstream input(pid_file);
        unsigned long value = 0;
        if (input >> value && value != 0) {
            child_pid = value;
            return true;
        }
        return false;
    };
    while (!read_pid() && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    const bool ready = child_pid != 0;
    if (!ready) {
        TerminateProcess(process.hProcess, 2);
    }
    CloseHandle(process.hProcess);
    return ready ? 0 : 2;
}

int wmain(int argc, wchar_t* argv[]) {
    if (argc != 3) {
        return 2;
    }
    const std::wstring mode = argv[1];
    const std::filesystem::path pid_file(argv[2]);
    if (mode == L"tree-child") {
        return run_child(pid_file);
    }
    if (mode == L"tree-parent") {
        return run_parent(pid_file);
    }
    return 2;
}
#else
int main() {
    return 0;
}
#endif
