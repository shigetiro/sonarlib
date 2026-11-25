// SPDX-License-Identifier: GPL-3.0-or-later
#include "sl_test.hpp"

#include <cmath>
#include <exception>

namespace sonar::test {
namespace {

Case* first = nullptr;
Case* last = nullptr;
int failures_in_case = 0;

struct AbortCase {};

} // namespace

void register_case(Case* c) {
    if (last)
        last->next = c;
    else
        first = c;
    last = c;
}

void fail(const char* file, int line, const char* message) {
    ++failures_in_case;
    std::fprintf(stderr, "  %s:%d: check failed: %s\n", file, line, message);
}

void abort_case() { throw AbortCase{}; }

bool case_failed() { return failures_in_case != 0; }
int case_failures() { return failures_in_case; }

void print_string(char* out, size_t size, const char* value) {
    std::snprintf(out, size, value ? "\"%s\"" : "%s", value ? value : "(null)");
}

bool check_near(double a, double b, double tolerance, const char* expr_a, const char* expr_b, const char* file,
                int line) {
    if (std::fabs(a - b) <= tolerance)
        return true;
    char message[512];
    std::snprintf(message, sizeof message, "%s ~= %s (within %g)\n      left:  %.9g\n      right: %.9g", expr_a, expr_b,
                  tolerance, a, b);
    fail(file, line, message);
    return false;
}

} // namespace sonar::test

// Usage: <test> [substring]  runs the cases whose names contain the substring, or every case.
int main(int argc, char** argv) {
    using namespace sonar::test;
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int ran = 0;
    int failed = 0;
    for (Case* c = first; c; c = c->next) {
        if (filter && !std::strstr(c->name, filter))
            continue;
        ++ran;
        failures_in_case = 0;
        try {
            c->fn();
        } catch (const AbortCase&) {
        } catch (const std::exception& e) { fail(c->file, c->line, e.what()); } catch (...) {
            fail(c->file, c->line, "unknown exception");
        }
        if (failures_in_case) {
            ++failed;
            std::fprintf(stderr, "FAIL %s (%s:%d)\n", c->name, c->file, c->line);
        }
    }
    if (ran == 0) {
        std::fprintf(stderr, "no test cases ran%s%s\n", filter ? " for filter " : "", filter ? filter : "");
        return 1;
    }
    std::printf("%d of %d cases passed\n", ran - failed, ran);
    return failed ? 1 : 0;
}
