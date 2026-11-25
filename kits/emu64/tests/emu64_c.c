// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: emu64/emu64.h must be valid C, because emu64's C glue calls it. With the render module running,
   makes an emu64 that validates, records a task of one static G_ENDDL into a frame after a forget, marks and no
   memory, marks the list written, which drops its program, and reads the stats. */
#include <sonar/kit/emu64/emu64.h>

int sl_test_emu64_c(void);

int sl_test_emu64_c(void) {
    static const sl_emu64_gfx list[1] = {{0xDF000000u, 0}};
    const sl_emu64_desc desc = {SL_SIZE(sl_emu64_desc), .flags = SL_EMU64_VALIDATE};
    sl_emu64* emu = sl_emu64_create(&desc);
    if (!emu)
        return 1;
    sl_emu64_static_range(emu, list, list + 1);
    sl_frame* frame = sl_frame_begin();
    if (!frame) {
        sl_emu64_destroy(emu);
        return 1;
    }
    sl_emu64_forget(emu, 5);
    sl_emu64_snap(emu, sl_emu64_part(5, 1));
    sl_emu64_snap_all(emu);
    sl_emu64_snap_lights(emu);
    sl_emu64_set_memory(emu, NULL, NULL);
    sl_emu64_task(emu, frame, list);
    int failed = sl_frame_submit(frame) != SL_OK;
    sl_emu64_written(emu, list, list + 1);
    sl_emu64_refresh(emu);
    sl_emu64_stats stats = {SL_SIZE(sl_emu64_stats)};
    failed = failed || sl_emu64_get_stats(emu, &stats) != SL_OK;
    failed = failed || stats.compiles != 1 || stats.programs != 0 || stats.instances != 0 || stats.refused != 0 ||
             stats.strays != 0;
    sl_emu64_destroy(emu);
    return failed;
}
