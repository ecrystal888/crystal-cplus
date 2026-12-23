#ifdef _WIN32
#include <windows.h>
#endif

int main() {
#ifdef _WIN32
    Sleep(30U * 1000U);
#endif
    return 0;
}
