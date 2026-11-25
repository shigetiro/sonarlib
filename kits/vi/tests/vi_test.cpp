// SPDX-License-Identifier: GPL-3.0-or-later
// The video kit on the runtime's retrace clock in deterministic mode: the kit's lifetime, the retrace count, the
// pre- and post-retrace callbacks around the flush, the latched frame buffer and black, the pan, and with os the
// callbacks in interrupt context and the threads waiting on them.
#include <sonar/os.h>
#include <sonar/runtime.h>
#include <sonar/kit/vi/vi.h>

#include "sl_test.hpp"

#include <cstdint>

extern "C" int sl_test_vi_c(void);

namespace {

// What the callbacks saw, in order. Written by one thread at a time: the thread firing the retrace, or with os
// interrupt context and the token holder.
struct Entry {
    int kind; // pre, post, the runtime's own callback, or a waiting thread
    uint32_t count;
    uint32_t vi_count;
    void* current;
    int black;
    bool in_interrupt;
};
enum { kPre = 1, kPost = 2, kRuntime = 3, kWaiter = 4 };

struct Log {
    Entry entries[64] = {};
    int count = 0;
    sl_result wait_in_callback = SL_OK;

    void add(int kind, uint32_t count_value) {
        if (count < 64)
            entries[count++] = {kind,
                                count_value,
                                sl_vi_retrace_count(),
                                sl_vi_current_frame_buffer(),
                                sl_vi_black(),
                                sl_os_is_irq_active() != 0};
    }
};

Log g_log;

void pre(uint32_t count) { g_log.add(kPre, count); }
void post(uint32_t count) { g_log.add(kPost, count); }
void other(uint32_t) {}
void runtime_callback(void*, uint64_t retrace) { g_log.add(kRuntime, static_cast<uint32_t>(retrace + 1)); }
void pre_waits(uint32_t count) {
    g_log.add(kPre, count);
    g_log.wait_in_callback = sl_vi_wait_for_retrace();
}

// The library and a deterministic runtime without os, for one case.
struct Runtime {
    Runtime() {
        g_log = Log{};
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        initialized = sl_init(&init) == SL_OK;
        sl_runtime_desc desc{};
        desc.deterministic = 1;
        running = initialized && sl_runtime_start(&desc) == SL_OK;
    }
    ~Runtime() {
        sl_vi_shutdown();
        sl_runtime_stop();
        sl_shutdown();
    }
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    bool initialized = false;
    bool running = false;
};

} // namespace

TEST_CASE("vi.h compiles as C") { CHECK_EQ(sl_test_vi_c(), 0); }

TEST_CASE("the kit starts once the runtime runs, once, and again after shutdown, which stops its callbacks") {
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    CHECK_EQ(sl_vi_init(nullptr), SL_ERROR_NOT_INITIALIZED);
    sl_shutdown();

    Runtime rt;
    REQUIRE(rt.running);
    sl_vi_desc bad{.tv_format = 6};
    CHECK_EQ(sl_vi_init(&bad), SL_ERROR_INVALID_ARGUMENT);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_init(nullptr), SL_ERROR_ALREADY_INITIALIZED);
    sl_vi_set_pre_retrace_callback(pre);
    sl_vi_set_post_retrace_callback(post);
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(g_log.count, 2);

    sl_vi_shutdown();
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(g_log.count, 2);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(g_log.count, 2); // shutdown cleared the callbacks
    CHECK(sl_vi_set_pre_retrace_callback(pre) == nullptr);
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(g_log.count, 3);
}

TEST_CASE("init leaves black in effect and no frame buffers, whatever the last run left") {
    Runtime rt;
    REQUIRE(rt.running);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_black(), 1);
    CHECK_EQ(sl_vi_next_frame_buffer(), static_cast<void*>(nullptr));
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(nullptr));

    int frame_buffer = 0;
    sl_vi_set_next_frame_buffer(&frame_buffer);
    sl_vi_set_black(0);
    sl_vi_flush();
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(&frame_buffer));
    CHECK_EQ(sl_vi_black(), 0);

    sl_vi_shutdown();
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_black(), 1);
    CHECK_EQ(sl_vi_next_frame_buffer(), static_cast<void*>(nullptr));
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(nullptr));
}

TEST_CASE("without os, each wait raises the retrace count by one from 1, as the runtime counts") {
    Runtime rt;
    REQUIRE(rt.running);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_retrace_count(), 1u); // sl_runtime_start fired retrace 0
    for (uint32_t n = 1; n <= 5; ++n) {
        REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
        CHECK_EQ(sl_vi_retrace_count(), 1u + n);
        CHECK_EQ(sl_vi_retrace_count(), static_cast<uint32_t>(sl_retrace_count()));
    }
}

TEST_CASE("pre and post run once per retrace with the runtime's index + 1; the setters swap them") {
    Runtime rt;
    REQUIRE(rt.running);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    // Added after the kit's, so it runs after both of the kit's callbacks with the same retrace.
    REQUIRE_EQ(sl_retrace_add_callback(runtime_callback, nullptr), SL_OK);
    CHECK(sl_vi_set_pre_retrace_callback(pre) == nullptr);
    CHECK(sl_vi_set_post_retrace_callback(post) == nullptr);
    for (int i = 0; i < 3; ++i)
        REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    REQUIRE_EQ(g_log.count, 9);
    for (int i = 0; i < 3; ++i) {
        const Entry* e = &g_log.entries[3 * i];
        const uint32_t count = 2u + static_cast<uint32_t>(i);
        CHECK_EQ(e[0].kind, kPre);
        CHECK_EQ(e[1].kind, kPost);
        CHECK_EQ(e[2].kind, kRuntime);
        CHECK_EQ(e[2].count, count);
        for (int k = 0; k < 2; ++k) {
            CHECK_EQ(e[k].count, count);
            CHECK_EQ(e[k].vi_count, count);
        }
    }

    CHECK(sl_vi_set_pre_retrace_callback(other) == pre);
    CHECK(sl_vi_set_pre_retrace_callback(nullptr) == other);
    CHECK(sl_vi_set_post_retrace_callback(nullptr) == post);
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    REQUIRE_EQ(g_log.count, 10); // only the runtime's own callback ran
    CHECK_EQ(g_log.entries[9].kind, kRuntime);
    CHECK_EQ(sl_retrace_remove_callback(runtime_callback, nullptr), SL_OK);
}

TEST_CASE("the frame buffer and black wait for a flush, which takes effect between pre and post") {
    Runtime rt;
    REQUIRE(rt.running);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    int a = 0, b = 0, c = 0;

    // Set without a flush: nothing changes at the next retrace.
    sl_vi_set_next_frame_buffer(&a);
    sl_vi_set_black(0);
    CHECK_EQ(sl_vi_next_frame_buffer(), static_cast<void*>(&a));
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(nullptr));
    CHECK_EQ(sl_vi_black(), 1);

    // Flushed: pre still sees the old ones, post the new.
    sl_vi_set_pre_retrace_callback(pre);
    sl_vi_set_post_retrace_callback(post);
    sl_vi_flush();
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    REQUIRE_EQ(g_log.count, 2);
    CHECK_EQ(g_log.entries[0].kind, kPre);
    CHECK_EQ(g_log.entries[0].current, static_cast<void*>(nullptr));
    CHECK_EQ(g_log.entries[0].black, 1);
    CHECK_EQ(g_log.entries[1].kind, kPost);
    CHECK_EQ(g_log.entries[1].current, static_cast<void*>(&a));
    CHECK_EQ(g_log.entries[1].black, 0);

    // The flush snapshots: a set after it, before its retrace, waits for the next flush.
    sl_vi_set_next_frame_buffer(&b);
    sl_vi_flush();
    sl_vi_set_next_frame_buffer(&c);
    sl_vi_set_black(1);
    CHECK_EQ(sl_vi_next_frame_buffer(), static_cast<void*>(&c));
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(&b));
    CHECK_EQ(sl_vi_black(), 0);
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(&b));
    sl_vi_flush();
    REQUIRE_EQ(sl_vi_wait_for_retrace(), SL_OK);
    CHECK_EQ(sl_vi_current_frame_buffer(), static_cast<void*>(&c));
    CHECK_EQ(sl_vi_black(), 1);
}

TEST_CASE("the TV format is the desc's, folded as VIGetTvFormat folds it; DTV follows the component cable") {
    Runtime rt;
    REQUIRE(rt.running);
    const uint32_t expected[] = {SL_VI_TV_NTSC, SL_VI_TV_PAL, SL_VI_TV_MPAL,
                                 SL_VI_TV_NTSC, SL_VI_TV_PAL, SL_VI_TV_EURGB60};
    for (uint32_t format = 0; format <= SL_VI_TV_EURGB60; ++format) {
        sl_vi_desc desc{.tv_format = format};
        REQUIRE_EQ(sl_vi_init(&desc), SL_OK);
        CHECK_EQ(sl_vi_tv_format(), expected[format]);
        sl_vi_shutdown();
    }
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_tv_format(), static_cast<uint32_t>(SL_VI_TV_NTSC));

    sl_os_settings saved;
    sl_os_settings_get(&saved);
    sl_os_settings settings = saved;
    settings.component_cable = SL_OS_TOGGLE_OFF;
    REQUIRE_EQ(sl_os_settings_set(&settings), SL_OK);
    CHECK_EQ(sl_vi_dtv_status(), 0u);
    settings.component_cable = SL_OS_TOGGLE_ON;
    REQUIRE_EQ(sl_os_settings_set(&settings), SL_OK);
    CHECK_EQ(sl_vi_dtv_status(), 1u);
    REQUIRE_EQ(sl_os_settings_set(&saved), SL_OK);
}

TEST_CASE("the pan is VIConfigurePan's rectangle at once, none before the first, forgotten by init and shutdown") {
    Runtime rt;
    REQUIRE(rt.running);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    sl_vi_pan pan{1, 2, 3, 4};
    CHECK_EQ(sl_vi_get_pan(&pan), SL_ERROR_NOT_FOUND);
    CHECK_EQ(pan.x, 1u); // untouched
    CHECK_EQ(sl_vi_get_pan(nullptr), SL_ERROR_INVALID_ARGUMENT);

    // VIConfigure's whole frame buffer, then jsyswrap.cpp's VIConfigurePan(20, 6, 598, 464), each with no flush.
    sl_vi_configure_pan(0, 0, 640, 480);
    REQUIRE_EQ(sl_vi_get_pan(&pan), SL_OK);
    CHECK_EQ(pan.x, 0u);
    CHECK_EQ(pan.y, 0u);
    CHECK_EQ(pan.width, 640u);
    CHECK_EQ(pan.height, 480u);
    sl_vi_configure_pan(20, 6, 598, 464);
    REQUIRE_EQ(sl_vi_get_pan(&pan), SL_OK);
    CHECK_EQ(pan.x, 20u);
    CHECK_EQ(pan.y, 6u);
    CHECK_EQ(pan.width, 598u);
    CHECK_EQ(pan.height, 464u);
    // Every field to its full width, none spilling into the next.
    sl_vi_configure_pan(0xFFFF, 1, 0xFFFF, 2);
    REQUIRE_EQ(sl_vi_get_pan(&pan), SL_OK);
    CHECK_EQ(pan.x, 0xFFFFu);
    CHECK_EQ(pan.y, 1u);
    CHECK_EQ(pan.width, 0xFFFFu);
    CHECK_EQ(pan.height, 2u);

    sl_vi_shutdown();
    CHECK_EQ(sl_vi_get_pan(&pan), SL_ERROR_NOT_FOUND);
    sl_vi_configure_pan(1, 2, 3, 4);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    CHECK_EQ(sl_vi_get_pan(&pan), SL_ERROR_NOT_FOUND);
}

namespace {

// Waits for two retraces, logging the count after each, as a pad manager's loop does.
void* waiter(void*) {
    for (int i = 0; i < 2; ++i)
        if (sl_vi_wait_for_retrace() == SL_OK)
            g_log.add(kWaiter, sl_vi_retrace_count());
    return nullptr;
}

} // namespace

TEST_CASE("with os, the callbacks run in interrupt context, before the waiting game thread wakes") {
    g_log = Log{};
    sl_init_desc init{};
    init.log_level = SL_LOG_OFF;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_os_desc os{};
    os.deterministic = 1; // on the runtime's virtual time
    REQUIRE_EQ(sl_os_start(&os), SL_OK);
    sl_os_thread_desc main_desc{};
    main_desc.name = "test-main";
    sl_os_thread self{};
    REQUIRE_EQ(sl_os_thread_attach(&main_desc, &self), SL_OK);
    sl_runtime_desc rd{};
    rd.deterministic = 1;
    REQUIRE_EQ(sl_runtime_start(&rd), SL_OK);
    REQUIRE_EQ(sl_vi_init(nullptr), SL_OK);
    sl_vi_set_pre_retrace_callback(pre_waits);
    sl_vi_set_post_retrace_callback(post);

    // The waiter outranks the tick thread, so it runs as soon as its retrace wakes it.
    sl_os_thread_desc waiter_desc{};
    waiter_desc.entry = waiter;
    waiter_desc.priority = 8;
    waiter_desc.name = "waiter";
    const sl_os_thread thread = sl_os_thread_create(&waiter_desc);
    REQUIRE(thread.id != 0);
    REQUIRE_EQ(sl_os_thread_start(thread), SL_OK);
    for (int i = 0; i < 3; ++i)
        REQUIRE_EQ(sl_tick_wait(nullptr), SL_OK);
    CHECK_EQ(sl_os_thread_join(thread, nullptr), SL_OK);
    CHECK_EQ(sl_os_thread_destroy(thread), SL_OK);

    sl_vi_shutdown();
    sl_runtime_stop();
    sl_os_thread_exit(nullptr);
    sl_os_stop();
    sl_shutdown();

    const int kinds[] = {kPre, kPost, kWaiter, kPre, kPost, kWaiter, kPre, kPost};
    const uint32_t counts[] = {2, 2, 2, 3, 3, 3, 4, 4};
    REQUIRE_EQ(g_log.count, 8);
    for (int i = 0; i < 8; ++i) {
        CHECK_EQ(g_log.entries[i].kind, kinds[i]);
        CHECK_EQ(g_log.entries[i].count, counts[i]);
        CHECK_EQ(g_log.entries[i].in_interrupt, kinds[i] != kWaiter);
    }
    CHECK_EQ(g_log.wait_in_callback, SL_ERROR_UNSUPPORTED);
}
