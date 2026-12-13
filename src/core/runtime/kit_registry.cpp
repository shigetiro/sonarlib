// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/kit_registry.hpp"

#include <sonar/base/sized.h>
#include <sonar/kit.h>
#include <sonar/log.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace sonar {
namespace {

constexpr uint32_t kKnownKitFlags = SL_KIT_FLAG_RENDER | SL_KIT_FLAG_AUDIO | SL_KIT_FLAG_SDK | SL_KIT_FLAG_THIRD_PARTY;

struct KitEntry {
    std::string name;
    std::string version;
    std::string description;
    uint32_t flags = 0;
    uint32_t sonar_version = 0;
    void* user = nullptr;
    void (*on_frame_begin)(void* user, sl_frame* frame) = nullptr;
    void (*on_frame_end)(void* user, sl_frame* frame) = nullptr;
    void (*on_shutdown)(void* user) = nullptr;
    size_t (*on_stats)(void* user, char* buf, size_t buf_size) = nullptr;
};

struct KitRegistry {
    std::mutex mutex;
    std::vector<KitEntry> entries;
};

KitRegistry& registry() {
    static KitRegistry instance;
    return instance;
}

bool valid_kit_name(const char* name) {
    if (!name || name[0] == '\0')
        return false;
    size_t len = 0;
    for (const char* p = name; *p != '\0'; ++p, ++len) {
        if (len >= SL_KIT_MAX_NAME - 1)
            return false;
        const char c = *p;
        const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
                        c == '-' || c == '.';
        if (!ok)
            return false;
    }
    return len > 0;
}

void fill_info(const KitEntry& entry, sl_kit_info* out) {
    *out = sl_kit_info{};
    out->struct_size = sizeof(*out);
    std::snprintf(out->name, sizeof(out->name), "%s", entry.name.c_str());
    std::snprintf(out->version, sizeof(out->version), "%s", entry.version.c_str());
    std::snprintf(out->description, sizeof(out->description), "%s", entry.description.c_str());
    out->flags = entry.flags;
    out->sonar_version = entry.sonar_version;
}

} // namespace

void kit_registry_shutdown() {
    std::vector<KitEntry> snapshot;
    {
        std::lock_guard<std::mutex> lock(registry().mutex);
        snapshot.swap(registry().entries);
    }
    for (auto it = snapshot.rbegin(); it != snapshot.rend(); ++it) {
        if (it->on_shutdown) {
            SL_INFO("kit", "shutting down kit %s", it->name.c_str());
            it->on_shutdown(it->user);
        }
    }
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_kit_register_versioned(const sl_kit_desc* desc, uint32_t header_version) {
    if (!version_compatible(header_version, SL_VERSION)) {
        SL_ERROR("kit", "kit built for sonarlib %u.%u.%u is incompatible with sonarlib %s",
                 unsigned{SL_VERSION_GET_MAJOR(header_version)}, unsigned{SL_VERSION_GET_MINOR(header_version)},
                 unsigned{SL_VERSION_GET_PATCH(header_version)}, SL_VERSION_STRING);
        return SL_ERROR_VERSION_MISMATCH;
    }
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_kit_desc scratch{};
    desc = SL_SIZED_READ(sl_kit_desc, desc, &scratch);
    if (!desc || !valid_kit_name(desc->name))
        return SL_ERROR_INVALID_ARGUMENT;
    if ((desc->flags & ~kKnownKitFlags) != 0)
        return SL_ERROR_INVALID_ARGUMENT;

    std::lock_guard<std::mutex> lock(registry().mutex);
    for (const auto& existing : registry().entries) {
        if (existing.name == desc->name)
            return SL_ERROR_ALREADY_INITIALIZED;
    }

    KitEntry entry;
    entry.name = desc->name;
    entry.version = (desc->version && desc->version[0]) ? desc->version : "0.0.0";
    entry.description = desc->description ? desc->description : "";
    entry.flags = desc->flags;
    entry.sonar_version = header_version;
    entry.user = desc->user;
    entry.on_frame_begin = desc->on_frame_begin;
    entry.on_frame_end = desc->on_frame_end;
    entry.on_shutdown = desc->on_shutdown;
    entry.on_stats = desc->on_stats;
    registry().entries.push_back(entry);

    SL_INFO("kit", "registered %skit %s %s", (entry.flags & SL_KIT_FLAG_THIRD_PARTY) ? "third-party " : "",
            entry.name.c_str(), entry.version.c_str());
    return SL_OK;
}

sl_result sl_kit_unregister(const char* name) {
    if (!name || name[0] == '\0')
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(registry().mutex);
    auto& entries = registry().entries;
    for (auto it = entries.begin(); it != entries.end(); ++it) {
        if (it->name == name) {
            entries.erase(it);
            return SL_OK;
        }
    }
    return SL_ERROR_NOT_FOUND;
}

int sl_kit_is_registered(const char* name) {
    if (!name || name[0] == '\0')
        return 0;
    std::lock_guard<std::mutex> lock(registry().mutex);
    for (const auto& entry : registry().entries) {
        if (entry.name == name)
            return 1;
    }
    return 0;
}

sl_result sl_kit_get_info(const char* name, sl_kit_info* out) {
    if (!name || name[0] == '\0' || !out || out->struct_size < sizeof(sl_kit_info))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(registry().mutex);
    for (const auto& entry : registry().entries) {
        if (entry.name == name) {
            fill_info(entry, out);
            return SL_OK;
        }
    }
    return SL_ERROR_NOT_FOUND;
}

void* sl_kit_get_user(const char* name) {
    if (!name || name[0] == '\0')
        return nullptr;
    std::lock_guard<std::mutex> lock(registry().mutex);
    for (const auto& entry : registry().entries) {
        if (entry.name == name)
            return entry.user;
    }
    return nullptr;
}

uint32_t sl_kit_count(void) {
    std::lock_guard<std::mutex> lock(registry().mutex);
    return static_cast<uint32_t>(registry().entries.size());
}

sl_result sl_kit_list(sl_kit_info* out, uint32_t capacity, uint32_t* out_count) {
    if (capacity > 0 && !out)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lock(registry().mutex);
    const auto total = static_cast<uint32_t>(registry().entries.size());
    if (out_count)
        *out_count = total;
    const uint32_t n = capacity < total ? capacity : total;
    for (uint32_t i = 0; i < n; ++i) {
        if (out[i].struct_size != 0 && out[i].struct_size < sizeof(sl_kit_info))
            return SL_ERROR_INVALID_ARGUMENT;
        fill_info(registry().entries[i], &out[i]);
    }
    return SL_OK;
}

sl_result sl_kit_format_stats(const char* name, char* buf, size_t buf_size) {
    if (!name || name[0] == '\0' || !buf || buf_size == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    size_t (*fn)(void*, char*, size_t) = nullptr;
    void* user = nullptr;
    {
        std::lock_guard<std::mutex> lock(registry().mutex);
        bool found = false;
        for (const auto& entry : registry().entries) {
            if (entry.name == name) {
                found = true;
                fn = entry.on_stats;
                user = entry.user;
                break;
            }
        }
        if (!found)
            return SL_ERROR_NOT_FOUND;
    }
    buf[0] = '\0';
    if (fn)
        (void)fn(user, buf, buf_size);
    return SL_OK;
}

void sl_kit_notify_frame_begin(sl_frame* frame) {
    struct Hook {
        void (*fn)(void*, sl_frame*);
        void* user;
    };
    std::vector<Hook> hooks;
    {
        std::lock_guard<std::mutex> lock(registry().mutex);
        hooks.reserve(registry().entries.size());
        for (const auto& entry : registry().entries) {
            if (entry.on_frame_begin)
                hooks.push_back({entry.on_frame_begin, entry.user});
        }
    }
    for (const auto& h : hooks)
        h.fn(h.user, frame);
}

void sl_kit_notify_frame_end(sl_frame* frame) {
    struct Hook {
        void (*fn)(void*, sl_frame*);
        void* user;
    };
    std::vector<Hook> hooks;
    {
        std::lock_guard<std::mutex> lock(registry().mutex);
        hooks.reserve(registry().entries.size());
        for (auto it = registry().entries.rbegin(); it != registry().entries.rend(); ++it) {
            if (it->on_frame_end)
                hooks.push_back({it->on_frame_end, it->user});
        }
    }
    for (const auto& h : hooks)
        h.fn(h.user, frame);
}

} // extern "C"
