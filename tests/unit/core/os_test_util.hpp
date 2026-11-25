// SPDX-License-Identifier: GPL-3.0-or-later
// Shared pieces of the os tests. Game threads record what they do in a Log, which only the token holder (or
// interrupt context) writes; the test reads it on its own thread once it holds the token again or has joined, so
// the token's handoff orders every access. Game threads never use REQUIRE, which unwinds.
#pragma once

#include <sonar/os.h>

#include "sl_test.hpp"

#include <cstdio>
#include <initializer_list>

namespace os_test {

struct Log {
    int entries[128] = {};
    int count = 0;

    void add(int value) {
        if (count < 128)
            entries[count++] = value;
    }

    bool equals(std::initializer_list<int> expected) const {
        bool same = static_cast<int>(expected.size()) == count;
        int i = 0;
        for (int value : expected) {
            if (i < count && entries[i] != value)
                same = false;
            ++i;
        }
        if (!same) {
            std::fprintf(stderr, "    log:");
            for (int j = 0; j < count; ++j)
                std::fprintf(stderr, " %d", entries[j]);
            std::fprintf(stderr, "\n    expected:");
            for (int value : expected)
                std::fprintf(stderr, " %d", value);
            std::fprintf(stderr, "\n");
        }
        return same;
    }
};

// Starts the CPU model for one test case and stops it at the end.
struct Os {
    explicit Os(const sl_os_desc* desc = nullptr) { started = sl_os_start(desc) == SL_OK; }
    ~Os() { sl_os_stop(); }
    Os(const Os&) = delete;
    Os& operator=(const Os&) = delete;
    bool started = false;
};

// Makes the test's own thread a game thread for the case, as a port's boot thread is.
struct Attach {
    explicit Attach(int32_t priority = 0) {
        sl_os_thread_desc desc{};
        desc.priority = priority;
        desc.name = "test-main";
        attached = sl_os_thread_attach(&desc, &self) == SL_OK;
    }
    ~Attach() {
        if (attached)
            sl_os_thread_exit(nullptr);
    }
    Attach(const Attach&) = delete;
    Attach& operator=(const Attach&) = delete;
    sl_os_thread self{};
    bool attached = false;
};

inline sl_os_thread make_thread(sl_os_thread_fn entry, void* arg, int32_t priority, const char* name = nullptr) {
    sl_os_thread_desc desc{};
    desc.entry = entry;
    desc.arg = arg;
    desc.priority = priority;
    desc.name = name;
    return sl_os_thread_create(&desc);
}

inline void set_priority(int32_t priority) { sl_os_thread_set_priority(sl_os_thread_current(), priority); }

// Joins and destroys, returning the exit value.
inline void* finish(sl_os_thread thread) {
    void* value = nullptr;
    CHECK_EQ(sl_os_thread_join(thread, &value), SL_OK);
    CHECK_EQ(sl_os_thread_destroy(thread), SL_OK);
    return value;
}

} // namespace os_test
