// SPDX-License-Identifier: GPL-3.0-or-later
/* Compiled as C11: every public header must be valid C, because C game code calls the API directly. */
#include <sonar/endian.h>
#include <sonar/dev/dump.h>
#include <sonar/dev/goldens.h>
#include <sonar/kit.h>
#include <sonar/log.h>
#include <sonar/dev/measure.h>
#include <sonar/mods.h>
#include <sonar/net.h>
#include <sonar/render.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>
#include <sonar/dev/state.h>
#include <sonar/window.h>
#ifdef SONAR_WITH_UI /* the overlay's header exists in every build, its functions only with the overlay */
#include <sonar/ui.h>
#endif

int sl_test_c_headers(void);

/* A port's input hook, in C: takes Ctrl+S. */
static int c_hook(void* user, const sl_window_input_record* record) {
    (void)user;
    return record->event.type == SL_INPUT_EVENT_KEY && record->event.code == 22 &&
           (record->modifiers & SL_WINDOW_MOD_CTRL) != 0;
}

/* A port's crash hook, in C. */
static void c_crash(void* user, const sl_crash_info* info) {
    (void)user;
    info->write(info->writer, info->cause);
}

/* Declared only: the attribute must parse in C. */
SL_DEPRECATED("not for use") int sl_test_deprecated(void);

int sl_test_c_headers(void) {
    sl_init_desc desc = {SL_SIZE(sl_init_desc), .app_name = "c-test", .log_level = SL_LOG_WARN, .port_version = "1.0",
                         .flags = SL_INIT_NO_LOG_FILE};
    desc.log_files_kept = 3;
    desc.crash_reports_kept = 3;
    desc.crash_fn = c_crash;
    if (sl_init(&desc) != SL_OK)
        return 1;
    unsigned char bytes[4];
    sl_store_be32(bytes, 0x01020304u);
    sl_setting missing = sl_settings_find("sonar.none.such");
    const sl_setting_cost cost = sl_settings_get_cost(missing, 0);
    sl_setting_desc look = {SL_SIZE(sl_setting_desc), .unit = "%", .zero_label = "Off",
                            .gpu_cost = SL_SETTING_COST_LIGHT};
    sl_log_flush();
    size_t length = 0;
    const int no_file = sl_log_file_path(NULL, 0, &length) == SL_ERROR_NOT_FOUND;
    sl_window_desc window = {SL_SIZE(sl_window_desc),
                             .title = "c-test",
                             .pacing = SL_WINDOW_PACING_LIMITER,
                             .frame_limit = {60, 1},
                             .flags = SL_WINDOW_AT_POSITION | SL_WINDOW_MAXIMIZED,
                             .x = -8,
                             .y = 8};
    sl_window_init_desc window_init = {SL_SIZE(sl_window_init_desc), .flags = SL_WINDOW_INIT_NO_FULLSCREEN_KEYS};
    sl_goldens_key key = {.name = "frame", .value = 1};
    sl_goldens_rect shown = {.x = 0, .y = 0, .width = 640, .height = 480};
    int ok = missing.id == 0 && cost == SL_SETTING_COST_UNKNOWN && sl_settings_get_unit(missing) == NULL &&
             sl_settings_get_choice_label(missing, 0) == NULL && look.gpu_cost == SL_SETTING_COST_LIGHT && no_file &&
             !sl_runtime_is_running() && sl_tick_count() == 0 && bytes[0] == 1 && sl_load_be32(bytes) == 0x01020304u &&
             sl_is_initialized() && !sl_window_is_initialized() && sl_window_create(&window).id == 0 &&
             window_init.flags == SL_WINDOW_INIT_NO_FULLSCREEN_KEYS &&
             sl_window_set_input_hook(c_hook, NULL) == SL_ERROR_NOT_INITIALIZED &&
             sl_window_toggle_fullscreen() == SL_ERROR_NOT_INITIALIZED && sl_dump_get_pending() == 0 &&
             sl_window_set_position(sl_window_create(&window), 10, 20) == SL_ERROR_NOT_INITIALIZED &&
             sl_window_set_icon(sl_window_create(&window), 1, 1, bytes, 0) == SL_ERROR_NOT_INITIALIZED &&
             sl_state_get_hash() == 0 && !sl_render_is_initialized() && SL_ID(1, 0) != 0 &&
             sl_goldens_frame(&key, 1, &shown) == SL_ERROR_NOT_INITIALIZED &&
             sl_measure_frame() == SL_ERROR_NOT_INITIALIZED && !sl_net_is_initialized() &&
             sl_net_watch((sl_net_socket){0}, SL_NET_READABLE, NULL, NULL) == SL_ERROR_NOT_INITIALIZED &&
             sl_get_version() == SL_VERSION && sl_kit_count() == 0 && !sl_kit_is_registered("none") &&
             SL_VERSION_AT_LEAST(SL_VERSION_MAJOR, SL_VERSION_MINOR, SL_VERSION_PATCH);
#ifdef SONAR_WITH_UI
    ok = ok && !sl_ui_is_initialized() && sl_ui_handle_event(NULL) == 0;
#endif
    sl_shutdown();
    return ok ? 0 : 2;
}
