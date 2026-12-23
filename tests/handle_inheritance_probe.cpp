#include <cstdint>
#include <cstdlib>

#ifdef _WIN32
#include <windows.h>
#endif

int main(int argc, char* argv[]) {
#ifdef _WIN32
    if (argc != 2) {
        return 2;
    }
    char* end = nullptr;
    const unsigned long long numeric = std::strtoull(argv[1], &end, 10);
    if (end == argv[1] || *end != '\0') {
        return 2;
    }
    const HANDLE handle = reinterpret_cast<HANDLE>(
        static_cast<std::uintptr_t>(numeric));
    DWORD flags = 0;
    if (GetHandleInformation(handle, &flags) == 0) {
        return GetLastError() == ERROR_INVALID_HANDLE ? 0 : 4;
    }
    // A reused handle-table slot can contain a pipe or another non-event object.
    return SetEvent(handle) != 0 ? 3 : 0;
#else
    static_cast<void>(argc);
    static_cast<void>(argv);
    return 0;
#endif
}
