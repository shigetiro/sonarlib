// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/audio.hpp"
#include "dump/dump.hpp"
#include "fs/mods.hpp"
#include "input/input.hpp"
#include "input/presets.hpp"
#include "log/log.hpp"
#include "net/net.hpp"
#include "render/render.hpp"
#include "render/user_files.hpp"
#include "runtime/kit_registry.hpp"
#include "runtime/runtime.hpp"
#include "runtime/settings.hpp"
#include "runtime/window.hpp"
#if SONAR_WITH_UI
#include "ui/ui.hpp"
#endif

#include <sonar/fs.h>
#include <sonar/base/alloc.h>
#include <sonar/base/sized.h>
#include <sonar/dev/goldens.h>
#include <sonar/dev/measure.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

#include <platform/platform.hpp>

#include <atomic>
#include <cstdio>
#include <cstring>

namespace sonar {
namespace {

std::atomic<bool> initialized{false};
char app_name[64] = {}; // sl_init_desc.app_name, for the overlay's rail

} // namespace

const char* runtime_app_name() { return app_name; }

bool app_id_valid(const char* id) {
    const size_t length = std::strlen(id);
    if (length == 0 || length > 255)
        return false;
    uint32_t parts = 0;
    bool part_start = true;
    for (size_t i = 0; i < length; ++i) {
        const char c = id[i];
        if (c == '.') {
            if (part_start)
                return false;
            part_start = true;
            continue;
        }
        const bool digit = c >= '0' && c <= '9';
        const bool other = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || c == '-';
        if (!digit && !other)
            return false;
        if (part_start) {
            if (digit)
                return false;
            ++parts;
            part_start = false;
        }
    }
    return !part_start && parts >= 2;
}

bool version_compatible(uint32_t header, uint32_t library) {
    const uint32_t major = SL_VERSION_GET_MAJOR(library);
    const uint32_t minor = SL_VERSION_GET_MINOR(library);
    if (SL_VERSION_GET_MAJOR(header) != major)
        return false;
    // Before 1.0 any minor release may change the API; from 1.0 a newer minor only adds to it.
    return major == 0 ? SL_VERSION_GET_MINOR(header) == minor : SL_VERSION_GET_MINOR(header) <= minor;
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_init_versioned(const sl_init_desc* desc, uint32_t header_version) {
    if (!version_compatible(header_version, SL_VERSION)) {
        SL_ERROR("sonar", "the caller was built against sonarlib %u.%u.%u headers, which sonarlib %s cannot run",
                 unsigned{SL_VERSION_GET_MAJOR(header_version)}, unsigned{SL_VERSION_GET_MINOR(header_version)},
                 unsigned{SL_VERSION_GET_PATCH(header_version)}, SL_VERSION_STRING);
        return SL_ERROR_VERSION_MISMATCH;
    }
    const sl_init_desc defaults{};
    sl_init_desc scratch;
    desc = desc ? SL_SIZED_READ(sl_init_desc, desc, &scratch) : &defaults;
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    if ((desc->flags & ~(SL_INIT_NO_LOG_FILE | SL_INIT_NO_CRASH_HANDLER)) != 0) {
        SL_ERROR("sonar", "unknown init flags 0x%x", static_cast<unsigned>(desc->flags));
        return SL_ERROR_INVALID_ARGUMENT;
    }
    bool expected = false;
    if (!initialized.compare_exchange_strong(expected, true))
        return SL_ERROR_ALREADY_INITIALIZED;

    std::snprintf(app_name, sizeof app_name, "%s", desc->app_name && desc->app_name[0] ? desc->app_name : "sonarlib");
    sl_mem_set_allocator(desc->allocator);
    sl_log_set_level(nullptr, desc->log_level);
    sonar::log_start(*desc);
    SL_INFO("sonar", "sonarlib %s starting for %s, version %s, packages %s", SL_VERSION_STRING,
            desc->app_name ? desc->app_name : "sonarlib", desc->port_version ? desc->port_version : "unknown",
            desc->package_version ? desc->package_version : "unknown");
    if (!render::user_files_set_game_id(desc->game_id))
        SL_WARN("sonar",
                "the game ID is not 1 to 15 letters and digits, so no texture pack or class rule file is used");
    else if (desc->game_id)
        SL_INFO("sonar", "game ID %s", desc->game_id);
    const char* app_id = desc->app_id;
    if (app_id && !app_id_valid(app_id)) {
        SL_WARN("sonar", "the app ID is not a reverse-domain name such as org.example.Game, so none is given");
        app_id = nullptr;
    }
    platform::set_app_metadata(app_name, desc->port_version, app_id);
    return SL_OK;
}

void sl_shutdown(void) {
    if (!initialized.exchange(false))
        return;
    sonar::kit_registry_shutdown(); // before render/audio shutdown so kits can release core resources
#if SONAR_WITH_UI
    sonar::ui_shutdown(); // before the renderer: the overlay releases its textures in it
#endif
    sonar::audio_shutdown();
    sonar::input_shutdown();
    sonar::input::reset_registered_presets();
    sl_goldens_close(); // before the renderer it reads back
    sl_measure_close(); // and the renderer it presents
    sonar::render_shutdown();
    sonar::window_shutdown();
    sonar::runtime_shutdown();
    sonar::net::net_shutdown(); // before the CPU model: its call backs raise a kit's interrupts
    sl_os_stop();
    (void)sonar::settings_autosave_stop(); // after the last change, before the file system it writes through
    sonar::mods_shutdown();                // unmount mod overlays before the file system stops
    sl_fs_shutdown();                      // after the game threads that read through it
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

uint32_t sl_get_version(void) { return SL_VERSION; }

const char* sl_get_version_string(void) { return SL_VERSION_STRING; }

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
