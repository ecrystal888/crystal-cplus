#pragma once

#include <sstream>
#include <stdexcept>
#include <string>

namespace redpanda::workbench::test {

struct Test {
    std::string name;
    void (*function)();
};

void register_test(std::string name, void (*function)());

struct Registrar {
    Registrar(const char* name, void (*function)()) {
        register_test(name, function);
    }
};

template <typename Value>
std::string describe_value(const Value& value) {
    std::ostringstream output;
    if constexpr (requires { output << value; }) {
        output << value;
    } else {
        output << "<unprintable>";
    }
    return output.str();
}

}  // namespace redpanda::workbench::test

#define RP_TEST_CONCAT_IMPL(a, b) a##b
#define RP_TEST_CONCAT(a, b) RP_TEST_CONCAT_IMPL(a, b)
#define RP_TEST(name)                                                            \
    static void RP_TEST_CONCAT(register_test_, __LINE__)();                       \
    static const ::redpanda::workbench::test::Registrar                          \
        RP_TEST_CONCAT(registrar_, __LINE__)(name,                                  \
            &RP_TEST_CONCAT(register_test_, __LINE__));                             \
    static void RP_TEST_CONCAT(register_test_, __LINE__)()

#define RP_REQUIRE(expression)                                                   \
    do {                                                                          \
        if (!(expression)) {                                                      \
            std::ostringstream message;                                           \
            message << __FILE__ << ':' << __LINE__ << ": requirement failed: "    \
                    << #expression;                                               \
            throw std::runtime_error(message.str());                              \
        }                                                                         \
    } while (false)

#define RP_REQUIRE_EQ(actual, expected)                                          \
    do {                                                                          \
        const auto& actual_value = (actual);                                      \
        const auto& expected_value = (expected);                                  \
        if (!(actual_value == expected_value)) {                                  \
            std::ostringstream message;                                           \
            message << __FILE__ << ':' << __LINE__ << ": expected "              \
                    << #expected << " ["                                          \
                    << ::redpanda::workbench::test::describe_value(expected_value)\
                    << "] to equal " << #actual << " ["                         \
                    << ::redpanda::workbench::test::describe_value(actual_value)\
                    << ']';                                                       \
            throw std::runtime_error(message.str());                              \
        }                                                                         \
    } while (false)
