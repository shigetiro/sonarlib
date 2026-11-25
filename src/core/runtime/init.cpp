// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/audio.hpp"
#include "dump/dump.hpp"
#include "input/input.hpp"
#include "log/log.hpp"
#include "render/render.hpp"
#include "render/user_files.hpp"
#include "runtime/runtime.hpp"
#include "runtime/settings.hpp"
#include "runtime/window.hpp"
#if SONAR_WITH_UI
#include "ui/ui.hpp"
#endif

#include <sonar/fs.h>
#include <sonar/goldens.h>
#include <sonar/measure.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

#include <atomic>
#include <cstdio>

namespace sonar {
namespace {

std::atomic<bool> initialized{false};
char app_name[64] = {}; // sl_init_desc.app_name, for the overlay's rail

} // namespace

const char* runtime_app_name() { return app_name; }

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_init(const sl_init_desc* desc) {
    const sl_init_desc defaults{};
    if (!desc)
        desc = &defaults;
    if (desc->api_version) {
        const uint32_t major = desc->api_version >> 22;
        const uint32_t minor = (desc->api_version >> 12) & 0x3ff;
        // Before 1.0 any minor release may change the API.
        if (major != SL_API_VERSION_MAJOR || (major == 0 && minor != SL_API_VERSION_MINOR))
            return SL_ERROR_VERSION_MISMATCH;
    }
    bool expected = false;
    if (!initialized.compare_exchange_strong(expected, true))
        return SL_ERROR_ALREADY_INITIALIZED;

    std::snprintf(app_name, sizeof app_name, "%s", desc->app_name && desc->app_name[0] ? desc->app_name : "sonarlib");
    sl_mem_set_allocator(desc->allocator);
    sl_log_set_level(nullptr, desc->log_level);
    sonar::log_start(*desc);
    SL_INFO("sonar", "sonarlib %d.%d.%d starting for %s, version %s, packages %s", SL_API_VERSION_MAJOR,
            SL_API_VERSION_MINOR, SL_API_VERSION_PATCH, desc->app_name ? desc->app_name : "sonarlib",
            desc->port_version ? desc->port_version : "unknown",
            desc->package_version ? desc->package_version : "unknown");
    if (!render::user_files_set_game_id(desc->game_id))
        SL_WARN("sonar",
                "the game ID is not 1 to 15 letters and digits, so no texture pack or class rule file is used");
    else if (desc->game_id)
        SL_INFO("sonar", "game ID %s", desc->game_id);
    return SL_OK;
}

void sl_shutdown(void) {
    if (!initialized.exchange(false))
        return;
#if SONAR_WITH_UI
    sonar::ui_shutdown(); // before the renderer: the overlay releases its textures in it
#endif
    sonar::audio_shutdown();
    sonar::input_shutdown();
    sl_goldens_close(); // before the renderer it reads back
    sl_measure_close(); // and the renderer it presents
    sonar::render_shutdown();
    sonar::window_shutdown();
    sonar::runtime_shutdown();
    sl_os_stop();
    sl_fs_shutdown(); // after the game threads that read through it
    (void)render::user_files_set_game_id(nullptr);
    sonar::settings_shutdown();
    app_name[0] = '\0';
    sonar::dump_shutdown();
    sonar::state_shutdown();
    SL_INFO("sonar", "sonarlib stopped");
    sonar::log_shutdown();
    sl_mem_set_allocator(nullptr);
}

int sl_is_initialized(void) { return initialized.load() ? 1 : 0; }

uint32_t sl_api_version(void) { return SL_API_VERSION; }

const char* sl_result_string(sl_result result) {
    switch (result) {
    case SL_OK: return "ok";
    case SL_ERROR_INVALID_ARGUMENT: return "invalid argument";
    case SL_ERROR_OUT_OF_MEMORY: return "out of memory";
    case SL_ERROR_UNSUPPORTED: return "unsupported";
    case SL_ERROR_NOT_FOUND: return "not found";
    case SL_ERROR_IO: return "input/output error";
    case SL_ERROR_BUSY: return "busy";
    case SL_ERROR_ALREADY_INITIALIZED: return "already initialized";
    case SL_ERROR_NOT_INITIALIZED: return "not initialized";
    case SL_ERROR_VERSION_MISMATCH: return "API version mismatch";
    }
    return "unknown result";
}

} // extern "C"
