#include "test.hpp"

#include <exception>
#include <iostream>
#include <string>
#include <vector>

namespace redpanda::workbench::test {
namespace {
std::vector<Test>& registry() {
    static std::vector<Test> tests;
    return tests;
}
}  // namespace

void register_test(std::string name, void (*function)()) {
    registry().push_back(Test{std::move(name), function});
}
}  // namespace redpanda::workbench::test

int main(int argc, char* argv[]) {
    const std::string requested = argc > 1 ? argv[1] : "";
    std::size_t executed = 0;
    std::size_t failed = 0;
    for (const auto& test : redpanda::workbench::test::registry()) {
        if (!requested.empty() && test.name != requested) {
            continue;
        }
        ++executed;
        try {
            test.function();
            std::cout << "PASS " << test.name << '\n';
        } catch (const std::exception& error) {
            ++failed;
            std::cerr << "FAIL " << test.name << ": " << error.what() << '\n';
        }
    }
    if (executed == 0) {
        std::cerr << "no test matched: " << requested << '\n';
        return 2;
    }
    return failed == 0 ? 0 : 1;
}
