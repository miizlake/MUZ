#pragma once

#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace muz::test {

struct TestFailure : public std::runtime_error {
    explicit TestFailure(const std::string& msg) : std::runtime_error(msg) {}
};

struct TestCase {
    std::string name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> tests;
    return tests;
}

inline int registerTest(std::string name, std::function<void()> fn) {
    registry().push_back(TestCase{std::move(name), std::move(fn)});
    return 0;
}

#define MUZ_TEST(name) \
    static void test_##name(); \
    static int reg_##name = ::muz::test::registerTest(#name, test_##name); \
    static void test_##name()

#define MUZ_ASSERT(cond) \
    do { \
        if (!(cond)) { \
            std::ostringstream oss; \
            oss << __FILE__ << ":" << __LINE__ << ": Assertion failed: " #cond; \
            throw ::muz::test::TestFailure(oss.str()); \
        } \
    } while (0)

#define MUZ_ASSERT_EQ(a, b) \
    do { \
        auto _a = (a); \
        auto _b = (b); \
        if (!(_a == _b)) { \
            std::ostringstream oss; \
            oss << __FILE__ << ":" << __LINE__ << ": Expected (" << _a << ") == (" << _b << ")"; \
            throw ::muz::test::TestFailure(oss.str()); \
        } \
    } while (0)

#define MUZ_ASSERT_CONTAINS(haystack, needle) \
    do { \
        std::string _h = (haystack); \
        std::string _n = (needle); \
        if (_h.find(_n) == std::string::npos) { \
            std::ostringstream oss; \
            oss << __FILE__ << ":" << __LINE__ << ": Expected \"" << _h << "\" to contain \"" << _n << "\""; \
            throw ::muz::test::TestFailure(oss.str()); \
        } \
    } while (0)

} // namespace muz::test
