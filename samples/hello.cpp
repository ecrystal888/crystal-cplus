#include <iostream>

int main(int argc, char** argv) {
    const char* name = argc > 1 ? argv[1] : "C++";
    std::cout << "Hello, " << name << "!\n";
    return 0;
}
