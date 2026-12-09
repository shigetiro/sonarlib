// SPDX-License-Identifier: GPL-3.0-or-later
// The C API over the library's one settings store: a lock around Settings, the watches, which run after the
// lock is released, and the autosave's thread.
#include "runtime/settings.hpp"

#include "os/host_thread.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/config.h>
#include <sonar/base/sized.h>
#include <sonar/fs.h>
#include <sonar/log.h>

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>

namespace sonar {
namespace {

struct Watch {
    sl_settings_watch_fn fn;
    void* user;
};

struct State {
    std::mutex mutex;
    Settings settings;
    Watch watches[SL_SETTINGS_MAX_WATCHES] = {};
    uint32_t watch_count = 0;
};

State& state() {
    static State instance;
    return instance;
}

// settings_snapshot()'s text, outside State so that reading it never runs a static initializer. A refresh writes
// the buffer not published, under the settings lock, then publishes it.
struct Snapshot {
#if defined(SL_PLATFORM_CONSOLE)
    static constexpr size_t capacity = 4 << 10;
#else
    static constexpr size_t capacity = 16 << 10;
#endif
    char text[2][capacity];
    size_t size[2];
    std::atomic<uint32_t> published;
};
constinit Snapshot snapshot{};

// sl_settings_autosave's thread and what it shares. `on` through `flush_result` are under the settings lock, which
// the thread's waits release; `path`, `settle_ns` and `saved` are set before the thread starts, then only the thread
// touches `saved`, and `result` is read once it has ended.
struct Autosave {
    std::condition_variable wake;    // the thread waits here for a change, its settling, a flush or the stop
    std::condition_variable written; // a flush waits here for the round that serves it
    os::HostThread thread;
    bool on = false;                // the thread is running and counts changes
    bool stopping = false;          // the thread writes what changed and ends
    bool ended = false;             // the thread has served its last round
    bool idle = false;              // the thread waits for a first change, so that change wakes it
    bool writing = false;           // the thread writes a round's document, outside the lock
    uint64_t changed_ns = 0;        // steady-clock time of the last change not yet written; 0 for none
    uint64_t flushes = 0;           // flushes asked for, ever: each is served by a round that starts after it
    uint64_t flushed = 0;           // flushes the rounds have served, ever
    sl_result flush_result = SL_OK; // the outcome of the round that served the last flush
    String path;                    // the file's virtual path
    uint64_t settle_ns = 0;         // how long a change holds before it is written
    String saved;                   // the document as the file holds it: as autosave found it, or as last written
    sl_result result = SL_OK;       // the last write's outcome
};

// Never destroyed: a program that exits without sl_shutdown may leave the thread waiting on `wake`, and a condition
// variable destroyed under a waiter blocks the exit.
Autosave& autosave() {
    alignas(Autosave) static unsigned char storage[sizeof(Autosave)];
    static Autosave* const instance = new (storage) Autosave;
    return *instance;
}

uint64_t steady_ns() {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    const uint64_t ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    return ns != 0 ? ns : 1;
}

// After every change, with the settings lock held. Proportional to the number of settings, never per tick. Wakes
// the autosave only when it waits for a first change: one that comes while a change settles moves the time it
// waits for, and the thread finds that when its wait ends.
void refresh_snapshot() {
    const uint32_t next = snapshot.published.load(std::memory_order_relaxed) ^ 1u;
    snapshot.size[next] = state().settings.describe(snapshot.text[next], Snapshot::capacity);
    snapshot.published.store(next, std::memory_order_release);
    Autosave& a = autosave();
    if (!a.on)
        return;
    a.changed_ns = steady_ns();
    if (a.idle) {
        a.idle = false;
        a.wake.notify_one();
    }
}

// The autosave's thread: waits for a change, then for it to hold settle_ns with no other, then writes the document
// when it differs from the file's. A flush writes at once what changed, and a stop does and ends the thread. The
// document is built under the settings lock, as sl_settings_save_file builds it; the disk is written outside it.
void autosave_main(void*) {
    os::host_thread_set_name("sl-settings");
    Autosave& a = autosave();
    std::unique_lock lock(state().mutex);
    for (;;) {
        a.idle = a.changed_ns == 0;
        a.wake.wait(lock, [&] { return a.stopping || a.changed_ns != 0 || a.flushes != a.flushed; });
        a.idle = false;
        for (;;) {
            const uint64_t now = steady_ns();
            const uint64_t due =
                a.settle_ns > UINT64_MAX - a.changed_ns ? UINT64_MAX : a.changed_ns + a.settle_ns; // saturated
            if (a.stopping || a.flushes != a.flushed || a.changed_ns == 0 || now >= due)
                break;
            constexpr uint64_t hour = uint64_t{3600} * 1000000000u; // a wait the clocks' types always hold
            a.wake.wait_for(lock, std::chrono::nanoseconds(static_cast<int64_t>(due - now < hour ? due - now : hour)));
        }
        const bool stopping = a.stopping;
        const uint64_t serving = a.flushes; // asked before this round's document, so it holds their changes
        a.changed_ns = 0;
        a.writing = true;
        String text;
        sl_result result = state().settings.save(text);
        lock.unlock();
        if (result == SL_OK && text != a.saved) {
            result = sl_fs_write_atomic(a.path.c_str(), text.c_str(), text.size());
            if (result == SL_OK)
                a.saved = std::move(text);
        }
        if (result != SL_OK)
            SL_WARN("settings", "cannot save the settings to %s: %s", a.path.c_str(), sl_result_string(result));
        lock.lock();
        a.writing = false;
        a.flushed = stopping ? a.flushes : serving; // the last round answers every flush: none follows it
        a.flush_result = result;
        a.written.notify_all();
        if (stopping) {
            a.ended = true;
            a.result = result;
            return;
        }
    }
}

// Runs every watch for one setting, outside the lock. The watches are copied first, so one may add or remove
// watches; a watch added meanwhile first runs for the next change.
void notify(uint32_t id) {
    Watch watches[SL_SETTINGS_MAX_WATCHES];
    uint32_t count;
    {
        std::lock_guard lock(state().mutex);
        count = state().watch_count;
        std::memcpy(watches, state().watches, count * sizeof(Watch));
    }
    for (uint32_t i = 0; i < count; ++i)
        watches[i].fn(watches[i].user, to_handle<sl_setting>(id));
}

// Runs the watches for the first `count` settings of changed(mode). Each id is read under the lock, since
// registration on another thread may move the list; a shutdown meanwhile ends the walk.
void notify_changed(sl_setting_apply mode, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        uint32_t id;
        {
            std::lock_guard lock(state().mutex);
            const std::span<const uint32_t> changed = state().settings.changed(mode);
            if (i >= changed.size())
                return;
            id = changed[i];
        }
        notify(id);
    }
}

void notify_one(uint32_t id, bool changed) {
    if (changed)
        notify(id);
}

// A setter's common path: the change under the lock, then the watches.
template <class Change>
sl_result change(sl_setting setting, Change&& fn) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    bool changed = false;
    sl_result result;
    {
        std::lock_guard lock(state().mutex);
        result = fn(state().settings, changed);
        if (result == SL_OK)
            refresh_snapshot();
    }
    notify_one(setting.id, changed);
    return result;
}

sl_result set_value(sl_setting setting, sl_setting_type type, const Settings::Value& value) {
    return change(setting, [&](Settings& settings, bool& changed) {
        if (settings.type(setting.id) != type)
            return SL_ERROR_INVALID_ARGUMENT;
        return settings.set(setting.id, value, changed);
    });
}

// The value in effect, or a zero value for a wrong type or an invalid handle.
Settings::Value get_value(sl_setting setting, sl_setting_type type) {
    Settings::Value value;
    if (!sl_is_initialized())
        return value;
    std::lock_guard lock(state().mutex);
    const bool fits = state().settings.type(setting.id) == type && state().settings.current(setting.id, value);
    SL_ASSERT(fits);
    if (!fits)
        value = {};
    value.s = {}; // never outlives the lock
    return value;
}

} // namespace

void settings_apply(sl_setting_apply mode) {
    size_t count;
    {
        std::lock_guard lock(state().mutex);
        count = state().settings.apply(mode);
        if (count)
            refresh_snapshot();
    }
    notify_changed(mode, count);
}

sl_result settings_autosave_stop() {
    Autosave& a = autosave();
    {
        std::lock_guard lock(state().mutex);
        if (!a.on)
            return SL_OK;
        a.stopping = true;
        a.wake.notify_one();
    }
    os::host_thread_join(a.thread);
    std::lock_guard lock(state().mutex);
    a.on = false;
    a.stopping = false;
    a.ended = false;
    a.idle = false;
    a.changed_ns = 0;
    a.path = String{};
    a.saved = String{};
    return a.result;
}

sl_result settings_autosave_flush() {
    Autosave& a = autosave();
    std::unique_lock lock(state().mutex);
    if (!a.on || a.ended || (a.changed_ns == 0 && !a.writing))
        return SL_OK; // nothing changed that the file does not hold, or is not being written
    const uint64_t ticket = ++a.flushes;
    a.wake.notify_one();
    a.written.wait(lock, [&] { return a.flushed >= ticket; });
    return a.flush_result;
}

void settings_shutdown() {
    SL_ASSERT(!autosave().on);
    std::lock_guard lock(state().mutex);
    state().settings = Settings{};
    state().watch_count = 0;
    refresh_snapshot();
}

std::string_view settings_snapshot() {
    const uint32_t index = snapshot.published.load(std::memory_order_acquire);
    return {snapshot.text[index], snapshot.size[index]};
}

void settings_replay_begin() {
    std::lock_guard lock(state().mutex);
    state().settings.replay_begin();
}

void settings_replay_set(std::string_view key, std::string_view text) {
    std::lock_guard lock(state().mutex);
    state().settings.replay_set(key, text);
}

void settings_replay_end() {
    std::lock_guard lock(state().mutex);
    state().settings.replay_end();
}

bool settings_replaying() {
    std::lock_guard lock(state().mutex);
    return state().settings.replaying();
}

bool settings_default_int(sl_setting setting, int64_t* out) {
    if (!sl_is_initialized())
        return false;
    std::lock_guard lock(state().mutex);
    const Settings& settings = state().settings;
    const sl_setting_type type = settings.type(setting.id);
    Settings::Value value;
    if ((type != SL_SETTING_BOOL && type != SL_SETTING_INT && type != SL_SETTING_CHOICE) ||
        !settings.fallback(setting.id, value))
        return false;
    *out = value.i;
    return true;
}

bool settings_default_text(sl_setting setting, char* out, size_t capacity) {
    if (capacity)
        out[0] = '\0';
    if (!sl_is_initialized() || !capacity)
        return false;
    std::lock_guard lock(state().mutex);
    const Settings& settings = state().settings;
    Settings::Value value;
    if (!settings.fallback(setting.id, value))
        return false;
    switch (settings.type(setting.id)) {
    case SL_SETTING_BOOL: std::snprintf(out, capacity, "%s", value.i ? "On" : "Off"); break;
    case SL_SETTING_INT: std::snprintf(out, capacity, "%" PRId64, value.i); break;
    case SL_SETTING_FLOAT: std::snprintf(out, capacity, "%g", value.f); break;
    case SL_SETTING_CHOICE: {
        const char* name = settings.choice_name(setting.id, static_cast<uint32_t>(value.i));
        std::snprintf(out, capacity, "%s", name ? name : "");
        break;
    }
    case SL_SETTING_STRING:
        std::snprintf(out, capacity, "\"%.*s\"", static_cast<int>(value.s.size()), value.s.data());
        break;
    default: return false;
    }
    return true;
}

bool settings_default_number(sl_setting setting, int64_t& i, double& f) {
    i = 0;
    f = 0.0;
    if (!sl_is_initialized())
        return false;
    std::lock_guard lock(state().mutex);
    Settings::Value value;
    if (!state().settings.fallback(setting.id, value))
        return false;
    i = value.i;
    f = value.f;
    return true;
}

const char* settings_check_text(std::string_view key, std::string_view text) {
    std::lock_guard lock(state().mutex);
    return state().settings.check_text(key, text);
}

bool settings_chosen(std::string_view key, std::string_view name) {
    std::lock_guard lock(state().mutex);
    return state().settings.chosen(key, name);
}

bool settings_chosen_bool(std::string_view key, bool fallback) {
    std::lock_guard lock(state().mutex);
    return state().settings.chosen_bool(key, fallback);
}

bool settings_tick_values(bool all, uint32_t& since, SettingsValueFn fn, void* user) {
    std::lock_guard lock(state().mutex);
    const Settings& settings = state().settings;
    String text;
    bool ok = true;
    const auto put = [&](uint32_t id) {
        sl_setting_info info;
        if (!settings.info(id, info) || info.apply != SL_SETTING_APPLY_TICK)
            return;
        if (!settings.current_text(id, text)) {
            ok = false;
            return;
        }
        fn(user, info.key, text.view());
    };
    const uint32_t count = settings.count();
    if (!all) {
        // Changed and not new: a new setting is listed below with the value it has now.
        for (const uint32_t id : settings.changed(SL_SETTING_APPLY_TICK)) {
            bool registered_since = false;
            for (uint32_t i = since; i < count && !registered_since; ++i)
                registered_since = settings.at(i) == id;
            if (!registered_since)
                put(id);
        }
    }
    for (uint32_t i = all ? 0 : since; i < count; ++i)
        put(settings.at(i));
    since = count;
    return ok;
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_settings_register(const sl_setting_desc* desc, sl_setting* out) {
    if (out)
        *out = {};
    sl_setting_desc scratch;
    if (desc)
        desc = SL_SIZED_READ(sl_setting_desc, desc, &scratch);
    if (!desc || !out)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    uint32_t id = 0;
    const sl_result result = state().settings.declare(*desc, id);
    if (result == SL_OK)
        refresh_snapshot();
    out->id = id;
    return result;
}

sl_setting sl_settings_find(const char* key) {
    if (!key || !sl_is_initialized())
        return {};
    std::lock_guard lock(state().mutex);
    return to_handle<sl_setting>(state().settings.find(key));
}

uint32_t sl_settings_count(void) {
    if (!sl_is_initialized())
        return 0;
    std::lock_guard lock(state().mutex);
    return state().settings.count();
}

sl_setting sl_settings_at(uint32_t index) {
    if (!sl_is_initialized())
        return {};
    std::lock_guard lock(state().mutex);
    return to_handle<sl_setting>(state().settings.at(index));
}

sl_result sl_settings_get_info(sl_setting setting, sl_setting_info* info) {
    if (!info || !SL_SIZED_CHECK(sl_setting_info, info))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_setting_info value{};
    sl_result result = SL_ERROR_NOT_INITIALIZED;
    if (sl_is_initialized()) {
        std::lock_guard lock(state().mutex);
        result = state().settings.info(setting.id, value) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
    }
    if (result != SL_OK)
        value = {};
    SL_SIZED_WRITE(sl_setting_info, info, value);
    return result;
}

const char* sl_settings_get_choice_name(sl_setting setting, uint32_t index) {
    if (!sl_is_initialized())
        return nullptr;
    std::lock_guard lock(state().mutex);
    return state().settings.choice_name(setting.id, index);
}

const char* sl_settings_get_choice_label(sl_setting setting, uint32_t index) {
    if (!sl_is_initialized())
        return nullptr;
    std::lock_guard lock(state().mutex);
    return state().settings.choice_label(setting.id, index);
}

sl_setting_cost sl_settings_get_cost(sl_setting setting, uint32_t index) {
    sl_setting_cost cost = SL_SETTING_COST_UNKNOWN;
    if (!sl_is_initialized())
        return cost;
    std::lock_guard lock(state().mutex);
    return state().settings.cost(setting.id, index, cost) ? cost : SL_SETTING_COST_UNKNOWN;
}

const char* sl_settings_get_unit(sl_setting setting) {
    if (!sl_is_initialized())
        return nullptr;
    std::lock_guard lock(state().mutex);
    return state().settings.unit(setting.id);
}

const char* sl_settings_get_zero_label(sl_setting setting) {
    if (!sl_is_initialized())
        return nullptr;
    std::lock_guard lock(state().mutex);
    return state().settings.zero_label(setting.id);
}

int sl_settings_get_bool(sl_setting setting) { return get_value(setting, SL_SETTING_BOOL).i != 0; }
int64_t sl_settings_get_int(sl_setting setting) { return get_value(setting, SL_SETTING_INT).i; }
double sl_settings_get_float(sl_setting setting) { return get_value(setting, SL_SETTING_FLOAT).f; }
uint32_t sl_settings_get_choice(sl_setting setting) {
    return static_cast<uint32_t>(get_value(setting, SL_SETTING_CHOICE).i);
}

sl_result sl_settings_get_string(sl_setting setting, char* buffer, size_t capacity, size_t* length) {
    if (length)
        *length = 0;
    if (!buffer && capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    Settings::Value value;
    if (state().settings.type(setting.id) != SL_SETTING_STRING || !state().settings.current(setting.id, value))
        return SL_ERROR_INVALID_ARGUMENT;
    if (length)
        *length = value.s.size();
    if (value.s.size() >= capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(buffer, value.s.data(), value.s.size());
    buffer[value.s.size()] = '\0';
    return SL_OK;
}

sl_result sl_settings_set_bool(sl_setting setting, int value) {
    return set_value(setting, SL_SETTING_BOOL, {value ? 1 : 0, 0.0, {}});
}
sl_result sl_settings_set_int(sl_setting setting, int64_t value) {
    return set_value(setting, SL_SETTING_INT, {value, 0.0, {}});
}
sl_result sl_settings_set_float(sl_setting setting, double value) {
    return set_value(setting, SL_SETTING_FLOAT, {0, value, {}});
}
sl_result sl_settings_set_choice(sl_setting setting, uint32_t index) {
    return set_value(setting, SL_SETTING_CHOICE, {index, 0.0, {}});
}
sl_result sl_settings_set_string(sl_setting setting, const char* value) {
    if (!value)
        return SL_ERROR_INVALID_ARGUMENT;
    return set_value(setting, SL_SETTING_STRING, {0, 0.0, value});
}

sl_result sl_settings_set_text(sl_setting setting, const char* value) {
    if (!value)
        return SL_ERROR_INVALID_ARGUMENT;
    return change(setting,
                  [&](Settings& settings, bool& changed) { return settings.set_text(setting.id, value, changed); });
}

sl_result sl_settings_reset(sl_setting setting) {
    return change(setting, [&](Settings& settings, bool& changed) { return settings.reset(setting.id, changed); });
}

sl_result sl_settings_set_available(sl_setting setting, int32_t available, const char* note) {
    if (!available && note && (!note[0] || std::strlen(note) > SL_SETTINGS_NOTE_MAX_LEN))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    return state().settings.set_available(setting.id, available != 0, note ? note : "Not available on this system");
}

sl_result sl_settings_set_choice_available(sl_setting setting, uint32_t index, int32_t available, const char* note) {
    if (!available && note && (!note[0] || std::strlen(note) > SL_SETTINGS_NOTE_MAX_LEN))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    return state().settings.set_choice_available(setting.id, index, available != 0,
                                                 note ? note : "Not available on this system");
}

const char* sl_settings_get_choice_note(sl_setting setting, uint32_t index) {
    if (!sl_is_initialized())
        return nullptr;
    std::lock_guard lock(state().mutex);
    return state().settings.choice_note(setting.id, index);
}

sl_result sl_settings_override(const char* assignment) {
    if (!assignment)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    uint32_t id = 0;
    bool changed = false;
    sl_result result;
    {
        std::lock_guard lock(state().mutex);
        result = state().settings.override_assignment(assignment, id, changed);
        if (result == SL_OK)
            refresh_snapshot();
    }
    notify_one(id, changed);
    return result;
}

int sl_settings_is_overridden(sl_setting setting) {
    if (!sl_is_initialized())
        return 0;
    std::lock_guard lock(state().mutex);
    return state().settings.overridden(setting.id) ? 1 : 0;
}

sl_result sl_settings_load_text(const char* text, size_t size, sl_settings_error* error) {
    if (error)
        *error = {};
    if (!text && size)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    toml::Error parse_error;
    sl_result result;
    size_t count;
    {
        std::lock_guard lock(state().mutex);
        result = state().settings.load(std::string_view(text ? text : "", size), parse_error);
        count = state().settings.changed(SL_SETTING_APPLY_NOW).size();
        if (result == SL_OK)
            refresh_snapshot();
    }
    if (error && result != SL_OK)
        *error = {parse_error.line, parse_error.column, parse_error.message};
    notify_changed(SL_SETTING_APPLY_NOW, count);
    return result;
}

sl_result sl_settings_save_text(char* buffer, size_t capacity, size_t* length) {
    if (length)
        *length = 0;
    if (!buffer && capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    String text;
    {
        std::lock_guard lock(state().mutex);
        if (const sl_result result = state().settings.save(text); result != SL_OK)
            return result;
    }
    if (length)
        *length = text.size();
    if (text.size() >= capacity)
        return SL_ERROR_INVALID_ARGUMENT;
    std::memcpy(buffer, text.c_str(), text.size() + 1);
    return SL_OK;
}

sl_result sl_settings_load_file(const char* path, sl_settings_error* error) {
    if (error)
        *error = {};
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    sl_file file{};
    if (const sl_result result = sl_fs_open(path ? path : SL_SETTINGS_DEFAULT_PATH, 0, &file); result != SL_OK)
        return result;
    ByteBuffer data;
    uint64_t size = 0;
    size_t read = 0;
    sl_result result = sl_fs_size(file, &size);
    if (result == SL_OK && size > SL_SETTINGS_MAX_FILE_SIZE) {
        if (error)
            *error = {0, 0, "the settings file is too large"};
        result = SL_ERROR_INVALID_ARGUMENT;
    }
    if (result == SL_OK && !data.resize(static_cast<size_t>(size)))
        result = SL_ERROR_OUT_OF_MEMORY;
    if (result == SL_OK && data.size() > 0)
        result = sl_fs_read(file, 0, data.data(), data.size(), &read);
    (void)sl_fs_close(file);
    if (result != SL_OK)
        return result;
    return sl_settings_load_text(reinterpret_cast<const char*>(data.data()), read, error);
}

sl_result sl_settings_save_file(const char* path) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    String text;
    {
        std::lock_guard lock(state().mutex);
        if (const sl_result result = state().settings.save(text); result != SL_OK)
            return result;
    }
    return sl_fs_write_atomic(path ? path : SL_SETTINGS_DEFAULT_PATH, text.c_str(), text.size());
}

sl_result sl_settings_autosave(const char* path, uint64_t settle_ns) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    Autosave& a = autosave();
    {
        std::lock_guard lock(state().mutex);
        if (a.on)
            return SL_ERROR_ALREADY_INITIALIZED;
        if (!a.path.assign(path ? path : SL_SETTINGS_DEFAULT_PATH))
            return SL_ERROR_OUT_OF_MEMORY;
        if (const sl_result result = state().settings.save(a.saved); result != SL_OK)
            return result;
        a.settle_ns = settle_ns;
        a.result = SL_OK;
        a.on = true;
    }
    if (!os::host_thread_start(a.thread, autosave_main, nullptr, 0)) {
        std::lock_guard lock(state().mutex);
        a.on = false;
        a.path = String{};
        a.saved = String{};
        return SL_ERROR_UNSUPPORTED;
    }
    return SL_OK;
}

sl_result sl_settings_autosave_stop(void) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    return settings_autosave_stop();
}

sl_result sl_settings_autosave_flush(void) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    return settings_autosave_flush();
}

sl_result sl_settings_add_watch(sl_settings_watch_fn fn, void* user) {
    if (!fn)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    if (state().watch_count == SL_SETTINGS_MAX_WATCHES)
        return SL_ERROR_BUSY;
    state().watches[state().watch_count++] = {fn, user};
    return SL_OK;
}

sl_result sl_settings_remove_watch(sl_settings_watch_fn fn, void* user) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    std::lock_guard lock(state().mutex);
    State& s = state();
    for (uint32_t i = 0; i < s.watch_count; ++i) {
        if (s.watches[i].fn == fn && s.watches[i].user == user) {
            std::memmove(&s.watches[i], &s.watches[i + 1], (s.watch_count - i - 1) * sizeof(Watch));
            --s.watch_count;
            return SL_OK;
        }
    }
    return SL_ERROR_NOT_FOUND;
}

} // extern "C"
