// SPDX-License-Identifier: GPL-3.0-or-later
// Core os started and the test's thread a game thread, as a port's boot thread is, for one case. A deterministic
// boot runs on a clock the test moves, from time base 0.
#pragma once

#include <sonar/kit/dolphin_os/dolphin_os.h>

#include "os/hold.h"

#include <atomic>
#include <cstdint>

namespace dolphin_os_test {

struct Boot {
    explicit Boot(bool deterministic = false) {
        sl_os_desc desc{};
        sl_os_calendar start{};
        if (deterministic) {
            desc.deterministic = 1;
            desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
            desc.time_user = &ns;
            start.year = 2000;
            start.month = 1;
            start.day = 1;
            desc.start_calendar = &start;
        }
        started = sl_os_start(&desc) == SL_OK;
        sl_os_thread_desc thread{};
        thread.priority = 0;
        thread.name = "test-main";
        attached = started && sl_os_thread_attach(&thread, &self) == SL_OK;
    }
    ~Boot() {
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
        sl_dolphin_os_reset();
    }
    Boot(const Boot&) = delete;
    Boot& operator=(const Boot&) = delete;

    // Deterministic: moves time to the start of time base tick `tick` with no game thread running, and delivers
    // what is due.
    void run_to(uint64_t tick) {
        sl_os_hold_begin();
        ns.store(sl_os_ticks_to_ns(tick));
        sl_os_irq_dispatch();
        sl_os_hold_end();
    }

    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    bool started = false;
    bool attached = false;
};

} // namespace dolphin_os_test
