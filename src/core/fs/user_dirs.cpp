// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/user_dirs.hpp"

#include <sonar/base/config.h>

#include "fs/host_io.hpp"

#if defined(SL_PLATFORM_WINDOWS)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <knownfolders.h>
#include <shlobj.h>
#elif defined(SL_PLATFORM_LINUX) || defined(SL_PLATFORM_MACOS)
#include <pwd.h>
#include <unistd.h>
#endif

namespace sonar::fs {
namespace {

#if !defined(SL_PLATFORM_DREAMCAST)
// Appends "<org>/<app>", or "<app>" without an org.
bool join_app(PathBuf& path, const char* org, const char* app) { return (!org || path.join(org)) && path.join(app); }
#endif

#if defined(SL_PLATFORM_WINDOWS)

sl_result known_folder(REFKNOWNFOLDERID id, PathBuf& out) {
    PWSTR wide = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &wide))) {
        CoTaskMemFree(wide);
        return SL_ERROR_NOT_FOUND;
    }
    const int size =
        WideCharToMultiByte(CP_UTF8, 0, wide, -1, out.data(), static_cast<int>(max_host_path), nullptr, nullptr);
    CoTaskMemFree(wide);
    if (size <= 0)
        return SL_ERROR_INVALID_ARGUMENT;
    return out.assign(out.c_str()) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

#elif defined(SL_PLATFORM_LINUX) || defined(SL_PLATFORM_MACOS)

// $HOME, or the password database's home directory when HOME is unset.
sl_result home_directory(PathBuf& out) {
    const char* home = host_getenv("HOME");
    if (home && home[0] == '/')
        return out.assign(home) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
    passwd entry;
    passwd* found = nullptr;
    char buffer[4096];
    if (getpwuid_r(getuid(), &entry, buffer, sizeof buffer, &found) != 0 || !found || !found->pw_dir)
        return SL_ERROR_NOT_FOUND;
    return out.assign(found->pw_dir) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

#endif

#if defined(SL_PLATFORM_LINUX)

// An XDG base directory: the variable when it holds an absolute path (the specification says to ignore relative
// ones), otherwise $HOME/<fallback>.
sl_result xdg_directory(const char* variable, const char* fallback, PathBuf& out) {
    const char* value = host_getenv(variable);
    if (value && value[0] == '/')
        return out.assign(value) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = home_directory(out);
    if (result != SL_OK)
        return result;
    return out.join(fallback) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

#endif

} // namespace

const PathBuf* UserDirs::get(sl_user_dir_kind which) const {
    switch (which) {
    case SL_USER_DIR_DATA: return &data;
    case SL_USER_DIR_SAVES: return &saves;
    case SL_USER_DIR_CONFIG: return &config;
    case SL_USER_DIR_CACHE: return &cache;
    }
    return nullptr;
}

bool valid_dir_name(const char* name) {
    if (!name || name[0] == '\0')
        return false;
    if (std::strcmp(name, ".") == 0 || std::strcmp(name, "..") == 0)
        return false;
    size_t size = 0;
    for (; name[size] != '\0'; ++size) {
        const auto c = static_cast<unsigned char>(name[size]);
        if (c < 0x20 || c == 0x7f || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
            c == '<' || c == '>' || c == '|')
            return false;
    }
    return size <= 255;
}

sl_result compute_user_dirs(const char* org, const char* app, const char* root, UserDirs& out) {
    if ((org && !valid_dir_name(org)) || !valid_dir_name(app))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_result result = SL_OK;
    if (root) {
        if (root[0] == '\0' || !out.data.assign(root))
            return SL_ERROR_INVALID_ARGUMENT;
        if (!out.config.assign(root) || !out.config.join("config") || !out.cache.assign(root) ||
            !out.cache.join("cache"))
            return SL_ERROR_INVALID_ARGUMENT;
    } else {
#if defined(SL_PLATFORM_LINUX)
        if ((result = xdg_directory("XDG_DATA_HOME", ".local/share", out.data)) != SL_OK ||
            (result = xdg_directory("XDG_CONFIG_HOME", ".config", out.config)) != SL_OK ||
            (result = xdg_directory("XDG_CACHE_HOME", ".cache", out.cache)) != SL_OK)
            return result;
        if (!join_app(out.data, org, app) || !join_app(out.config, org, app) || !join_app(out.cache, org, app))
            return SL_ERROR_INVALID_ARGUMENT;
#elif defined(SL_PLATFORM_MACOS)
        if ((result = home_directory(out.data)) != SL_OK)
            return result;
        if (!out.cache.assign(out.data.c_str()) || !out.data.join("Library/Application Support") ||
            !out.cache.join("Library/Caches") || !join_app(out.data, org, app) || !join_app(out.cache, org, app) ||
            !out.config.assign(out.data.c_str()))
            return SL_ERROR_INVALID_ARGUMENT;
#elif defined(SL_PLATFORM_WINDOWS)
        if ((result = known_folder(FOLDERID_RoamingAppData, out.data)) != SL_OK ||
            (result = known_folder(FOLDERID_LocalAppData, out.cache)) != SL_OK)
            return result;
        if (!join_app(out.data, org, app) || !join_app(out.cache, org, app) || !out.cache.join("cache") ||
            !out.config.assign(out.data.c_str()))
            return SL_ERROR_INVALID_ARGUMENT;
#elif defined(SL_PLATFORM_DREAMCAST)
        (void)result;
        // KallistiOS /ram is a flat writable root directory (neither /ram nor /vmu/a1 implements mkdir).
        if (!out.data.assign("/ram") || !out.config.assign("/ram") || !out.cache.assign("/ram") ||
            !out.saves.assign("/ram"))
            return SL_ERROR_INVALID_ARGUMENT;
        return SL_OK;
#elif defined(SL_PLATFORM_CONSOLE)
        (void)result;
#if defined(SL_PLATFORM_PSP)
        const char* base = "ms0:/PSP/SAVEDATA";
#elif defined(SL_PLATFORM_VITA)
        const char* base = "ux0:data";
#elif defined(SL_PLATFORM_3DS)
        const char* base = "sdmc:/3ds";
#elif defined(SL_PLATFORM_GAMECUBE) || defined(SL_PLATFORM_WII)
        const char* base = "sd:/";
#elif defined(SL_PLATFORM_PS2)
        const char* base = "mc0:/";
#else
        const char* base = ".";
#endif
        if (!out.data.assign(base) || !join_app(out.data, org, app) || !out.config.assign(out.data.c_str()) ||
            !out.cache.assign(out.data.c_str()) || !out.cache.join("cache"))
            return SL_ERROR_INVALID_ARGUMENT;
#else
        (void)result;
        return SL_ERROR_UNSUPPORTED;
#endif
    }
    if (!out.saves.assign(out.data.c_str()) || !out.saves.join("saves"))
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

} // namespace sonar::fs
