// SPDX-License-Identifier: GPL-3.0-or-later
// Reset: the code and region a hot reset carries to the next boot, serialized as
//   u32 magic "SLRS", u32 version 1, u32 code, u32 region size, region bytes
// in host byte order, since the same build reads it back.
#include "os/cpu.hpp"
#include "runtime/runtime.hpp"
#include "runtime/settings.hpp"

#include <sonar/alloc.h>
#include <sonar/base/config.h>
#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>
#include <sonar/dev/input_script.h>
#include <sonar/input.h>
#include <sonar/log.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>

#if defined(SL_PLATFORM_LINUX)
#include <unistd.h>
#endif

namespace sonar::os {
namespace {

constexpr uint32_t reset_magic = 0x534c5253u; // "SLRS"
constexpr uint32_t reset_version = 1;
constexpr size_t header_size = 16;
#if defined(SL_PLATFORM_LINUX)
constexpr const char* reset_env = "SONAR_RESET_STATE";
#endif

std::mutex reset_lock;
sl_os_reset_fn handler_fn = nullptr; // under reset_lock
void* handler_user = nullptr;

// The reset this process booted from, under reset_lock.
bool boot_loaded = false;
bool boot_present = false;
uint32_t boot_code = 0;
size_t boot_size = 0;
sonar::Vector<unsigned char> boot_region;

uint32_t read_u32(const unsigned char* p) {
    uint32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

void write_u32(unsigned char* p, uint32_t v) { std::memcpy(p, &v, sizeof v); }

// Under reset_lock.
bool parse_locked(const void* state, size_t state_size) {
    const auto* bytes = static_cast<const unsigned char*>(state);
    if (!bytes || state_size < header_size || read_u32(bytes) != reset_magic || read_u32(bytes + 4) != reset_version)
        return false;
    const uint32_t size = read_u32(bytes + 12);
    if (size > SL_OS_RESET_REGION_MAX || state_size != header_size + size)
        return false;
    boot_present = true;
    boot_code = read_u32(bytes + 8);
    boot_size = size;
    if (size) {
        if (!boot_region.resize(size))
            return false;
        std::memcpy(boot_region.data(), bytes + header_size, size);
    } else {
        boot_region.clear();
    }
    boot_loaded = true;
    return true;
}

// Why the run ends at its reset instead of booting again, or null when it boots again: no player drives it, so a
// launch with the same arguments would play the same input from its first tick and come to the same reset, without
// end.
const char* reset_end_reason() {
    if (sl_input_script_is_loaded())
        return "a device script drives it";
    if (sl_input_replay_is_active())
        return "a replay drives it";
    if (runtime_is_unpaced_virtual())
        return "it runs headless, on virtual time no host clock paces";
    return nullptr;
}

// The state the default handler left in a file for this process. Under reset_lock.
void load_boot_locked() {
    if (boot_loaded)
        return;
    boot_loaded = true;
#if defined(SL_PLATFORM_LINUX)
    const char* path = std::getenv(reset_env);
    if (!path || !*path)
        return;
    static unsigned char buffer[header_size + SL_OS_RESET_REGION_MAX];
    size_t size = 0;
    if (std::FILE* file = std::fopen(path, "rb")) {
        size = std::fread(buffer, 1, sizeof buffer, file);
        std::fclose(file);
    }
    std::remove(path);
    unsetenv(reset_env);
    boot_loaded = false;
    if (!parse_locked(buffer, size)) {
        boot_loaded = true;
        SL_WARN("os", "the reset state this process was launched with is damaged; booting cold");
    }
#endif
}

#if defined(SL_PLATFORM_LINUX)
// Writes the state to a file, names it in the environment, and re-executes this program with its arguments.
sl_result default_reset(void*, const void* state, size_t state_size) {
    const char* dir = std::getenv("TMPDIR");
    char path[512];
    std::snprintf(path, sizeof path, "%s/sonar-reset-XXXXXX", dir && *dir ? dir : "/tmp");
    const int fd = mkstemp(path);
    if (fd < 0)
        return SL_ERROR_IO;
    const auto* bytes = static_cast<const unsigned char*>(state);
    size_t written = 0;
    while (written < state_size) {
        const ssize_t n = write(fd, bytes + written, state_size - written);
        if (n <= 0)
            break;
        written += static_cast<size_t>(n);
    }
    close(fd);
    if (written != state_size) {
        unlink(path);
        return SL_ERROR_IO;
    }

    // argv from /proc/self/cmdline: NUL-separated arguments.
    static char cmdline[64 * 1024];
    static char* argv[1024];
    size_t length = 0;
    if (std::FILE* file = std::fopen("/proc/self/cmdline", "rb")) {
        length = std::fread(cmdline, 1, sizeof cmdline - 1, file);
        std::fclose(file);
    }
    cmdline[length] = 0;
    size_t argc = 0;
    for (size_t i = 0; i < length && argc + 1 < sizeof argv / sizeof argv[0];) {
        argv[argc++] = cmdline + i;
        i += std::strlen(cmdline + i) + 1;
    }
    argv[argc] = nullptr;
    if (argc == 0) {
        unlink(path);
        return SL_ERROR_IO;
    }
    if (setenv(reset_env, path, 1) != 0) {
        unlink(path);
        return SL_ERROR_IO;
    }
    std::fflush(nullptr);
    execv("/proc/self/exe", argv);
    unsetenv(reset_env);
    unlink(path);
    return SL_ERROR_IO;
}
#endif

} // namespace
} // namespace sonar::os

using namespace sonar;
using namespace sonar::os;

extern "C" {

sl_result sl_os_reset(const sl_os_reset_desc* desc) {
    sl_os_reset_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_os_reset_desc, desc, &scratch)) ||
        desc->region_size > SL_OS_RESET_REGION_MAX || (desc->region_size && !desc->region))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_os_reset_fn fn;
    void* user;
    {
        std::lock_guard<std::mutex> guard(reset_lock);
        fn = handler_fn;
        user = handler_user;
    }
#if defined(SL_PLATFORM_LINUX)
    if (!fn)
        fn = default_reset;
#endif
    if (!fn) {
        SL_ERROR("os", "reset needs a reset handler on this platform (sl_os_set_reset_handler)");
        return SL_ERROR_UNSUPPORTED;
    }
    const size_t size = header_size + desc->region_size;
    auto* state = static_cast<unsigned char*>(sl_mem_alloc(size, 16));
    if (!state)
        return SL_ERROR_OUT_OF_MEMORY;
    write_u32(state, reset_magic);
    write_u32(state + 4, reset_version);
    write_u32(state + 8, desc->code);
    write_u32(state + 12, static_cast<uint32_t>(desc->region_size));
    if (desc->region_size)
        std::memcpy(state + header_size, desc->region, desc->region_size);
    SL_INFO("os", "reset with code %u and %zu bytes kept", desc->code, desc->region_size);
    // The program ends or is launched again without sl_shutdown: a setting the player changed and that still settles
    // is written first, and the log file gets every line so far, this one among them.
    (void)settings_autosave_flush();
    sl_log_flush();
    if (const char* reason = reset_end_reason()) {
        SL_INFO("os", "the reset ends the program: %s", reason);
        sl_mem_free(state, size, 16);
        sl_log_flush();
        std::fflush(nullptr);
        std::_Exit(0);
    }
    const sl_result result = fn(user, state, size);
    sl_mem_free(state, size, 16);
    return result == SL_OK ? SL_ERROR_IO : result; // returning means it did not happen
}

void sl_os_set_reset_handler(sl_os_reset_fn fn, void* user) {
    std::lock_guard<std::mutex> guard(reset_lock);
    handler_fn = fn;
    handler_user = fn ? user : nullptr;
}

int sl_os_boot_reset(uint32_t* code, void* region, size_t capacity, size_t* region_size) {
    std::lock_guard<std::mutex> guard(reset_lock);
    load_boot_locked();
    if (code)
        *code = boot_present ? boot_code : 0;
    if (region_size)
        *region_size = boot_present ? boot_size : 0;
    if (boot_present && region && capacity && boot_size && !boot_region.empty())
        std::memcpy(region, boot_region.data(), capacity < boot_size ? capacity : boot_size);
    return boot_present ? 1 : 0;
}

sl_result sl_os_reset_state_parse(const void* state, size_t state_size) {
    std::lock_guard<std::mutex> guard(reset_lock);
    const bool saved_loaded = boot_loaded;
    if (!parse_locked(state, state_size)) {
        boot_loaded = saved_loaded;
        return SL_ERROR_INVALID_ARGUMENT;
    }
    return SL_OK;
}

} // extern "C"
