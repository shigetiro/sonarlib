// SPDX-License-Identifier: GPL-3.0-or-later
// sonarlib's test harness: a test executable is a set of TEST_CASEs run by the harness main. An executable that
// runs no case fails, so a test that exists but checks nothing is never reported as passing.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

namespace sonar::test {

using CaseFn = void (*)();

struct Case {
    const char* name;
    const char* file;
    int line;
    CaseFn fn;
    Case* next;
};

void register_case(Case* c);
void fail(const char* file, int line, const char* message);
[[noreturn]] void abort_case();
bool case_failed();
// The running case's failures so far, so that a case checking several inputs in turn can name the one that failed.
int case_failures();

struct Registrar {
    explicit Registrar(Case* c) { register_case(c); }
};

void print_string(char* out, size_t size, const char* value);

template <class T>
void print_value(char* out, size_t size, const T& value) {
    if constexpr (std::is_same_v<T, bool>)
        std::snprintf(out, size, "%s", value ? "true" : "false");
    else if constexpr (std::is_floating_point_v<T>)
        std::snprintf(out, size, "%.9g", static_cast<double>(value));
    else if constexpr (std::is_enum_v<T>)
        std::snprintf(out, size, "%lld", static_cast<long long>(value));
    else if constexpr (std::is_integral_v<T> && std::is_signed_v<T>)
        std::snprintf(out, size, "%lld", static_cast<long long>(value));
    else if constexpr (std::is_integral_v<T>)
        std::snprintf(out, size, "%llu (0x%llx)", static_cast<unsigned long long>(value),
                      static_cast<unsigned long long>(value));
    else if constexpr (std::is_convertible_v<T, const char*>)
        print_string(out, size, value);
    else if constexpr (std::is_pointer_v<T>)
        std::snprintf(out, size, "%p", static_cast<const void*>(value));
    else
        std::snprintf(out, size, "(value)");
}

template <class A, class B>
bool check_eq(const A& a, const B& b, const char* expr_a, const char* expr_b, const char* file, int line) {
    bool equal;
    if constexpr (std::is_convertible_v<A, const char*> && std::is_convertible_v<B, const char*>)
        equal = std::strcmp(a, b) == 0;
    else
        equal = a == b;
    if (equal)
        return true;
    char va[96], vb[96], message[512];
    print_value(va, sizeof va, a);
    print_value(vb, sizeof vb, b);
    std::snprintf(message, sizeof message, "%.128s == %.128s\n      left:  %.95s\n      right: %.95s", expr_a, expr_b,
                  va, vb);
    fail(file, line, message);
    return false;
}

bool check_near(double a, double b, double tolerance, const char* expr_a, const char* expr_b, const char* file,
                int line);

} // namespace sonar::test

#define SL_TEST_CONCAT2(a, b) a##b
#define SL_TEST_CONCAT(a, b) SL_TEST_CONCAT2(a, b)

#define TEST_CASE(name)                                                                                                \
    static void SL_TEST_CONCAT(sl_test_fn_, __LINE__)();                                                               \
    static ::sonar::test::Case SL_TEST_CONCAT(sl_test_case_, __LINE__){                                                \
        name, __FILE__, __LINE__, &SL_TEST_CONCAT(sl_test_fn_, __LINE__), nullptr};                                    \
    static ::sonar::test::Registrar SL_TEST_CONCAT(sl_test_reg_, __LINE__){&SL_TEST_CONCAT(sl_test_case_, __LINE__)};  \
    static void SL_TEST_CONCAT(sl_test_fn_, __LINE__)()

#define CHECK(expr) ((expr) ? (void)0 : ::sonar::test::fail(__FILE__, __LINE__, #expr))
#define REQUIRE(expr) ((expr) ? (void)0 : (::sonar::test::fail(__FILE__, __LINE__, #expr), ::sonar::test::abort_case()))
#define CHECK_EQ(a, b) ((void)::sonar::test::check_eq((a), (b), #a, #b, __FILE__, __LINE__))
#define REQUIRE_EQ(a, b)                                                                                               \
    (::sonar::test::check_eq((a), (b), #a, #b, __FILE__, __LINE__) ? (void)0 : ::sonar::test::abort_case())
#define CHECK_NEAR(a, b, tolerance)                                                                                    \
    ((void)::sonar::test::check_near(static_cast<double>(a), static_cast<double>(b), (tolerance), #a, #b, __FILE__,    \
                                     __LINE__))
