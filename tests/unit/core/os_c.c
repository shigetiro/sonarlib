// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: os.h is valid C, and the CPU model works when called from C, as game code calls it. */
#include "os/hold.h"

#include <sonar/mem.h>
#include <sonar/os.h>

#include <stdint.h>

int sl_test_os_c(void);

static uint64_t fixed_time(void* user) { return *(const uint64_t*)user; }

static void count_alarm(void* user, sl_os_alarm alarm) {
    (void)alarm;
    ++*(int*)user;
}

int sl_test_os_c(void) {
    uint64_t now_ns = 0;
    sl_os_calendar start = {.year = 2001, .month = 3, .day = 4};
    sl_os_desc desc = {SL_SIZE(sl_os_desc),  .time_base_hz = SL_OS_TIME_BASE_WII,
                       .deterministic = 1,   .time_fn = fixed_time,
                       .time_user = &now_ns, .start_calendar = &start};
    if (sl_os_start(&desc) != SL_OK)
        return 1;
    int failures = 0;
    failures += sl_os_time_base_hz() == SL_OS_TIME_BASE_WII ? 0 : 1;
    failures += sl_os_ns_to_ticks(1000000000u) == SL_OS_TIME_BASE_WII ? 0 : 1;

    void* storage[2];
    sl_os_queue_desc qd = {SL_SIZE(sl_os_queue_desc), .capacity = 2, .storage = storage, .name = "c"};
    sl_os_queue queue = sl_os_queue_create(&qd);
    int message = 5;
    void* received = NULL;
    failures += sl_os_queue_send(queue, &message, SL_OS_NOBLOCK) == SL_OK ? 0 : 1;
    failures += sl_os_queue_receive(queue, &received, SL_OS_NOBLOCK) == SL_OK && received == &message ? 0 : 1;
    sl_os_queue_destroy(queue);

    int fired = 0;
    sl_os_alarm_desc ad = {SL_SIZE(sl_os_alarm_desc), .fn = count_alarm, .user = &fired};
    sl_os_alarm alarm = sl_os_alarm_create(&ad);
    failures += sl_os_alarm_set_in(alarm, 100, 0) == SL_OK ? 0 : 1;
    sl_os_hold_begin();
    now_ns = sl_os_ticks_to_ns(100);
    sl_os_irq_dispatch();
    sl_os_hold_end();
    failures += fired == 1 ? 0 : 1;
    sl_os_alarm_destroy(alarm);

    sl_os_calendar today;
    sl_os_ticks_to_calendar(sl_os_get_ticks(), &today);
    failures += today.year == 2001 && today.month == 3 && today.day == 4 ? 0 : 1;

    failures += sl_mem_scale_size(48, 2, 1) == 96 ? 0 : 1;
    sl_mem_console_size_next(48, 24);
    failures += sl_mem_console_size(48, 2) == 24 ? 0 : 1;
    sl_mem_console_size_done();
    failures += sl_mem_console_size(48, 2) == 48 ? 0 : 1;
    failures += sl_mem_console_size_overruns() == 0 ? 0 : 1;

    sl_mem_arena_desc placed = {SL_SIZE(sl_mem_arena_desc), .size = 4096, .place_align = 1u << 20,
                                .place_offset = 0x40};
    sl_mem_arena arena = sl_mem_arena_create(&placed);
    sl_mem_arena_info info = {SL_SIZE(sl_mem_arena_info)};
    failures += arena.id && sl_mem_arena_get_info(arena, &info) == SL_OK ? 0 : 1;
    failures += (uintptr_t)info.base % (1u << 20) == 0x40 ? 0 : 1;
    sl_mem_arena_destroy(arena);
    sl_os_stop();
    return failures;
}
