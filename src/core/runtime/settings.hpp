// SPDX-License-Identifier: GPL-3.0-or-later
// The settings store behind include/sonar/settings.h, which documents the model: namespaced dotted keys, default,
// stored and override values, apply modes, and keys the file holds before anything registers them.
//
// Settings is single-threaded; the C API wraps one instance in a lock. Registration, loading and saving allocate.
// Applying pending changes never does, except to copy a string value longer than any the setting held before.
#pragma once

#include "runtime/toml.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/settings.h>

#include <cstdint>
#include <span>
#include <string_view>

namespace sonar {

class Settings {
  public:
    // A value crossing the store's boundary: `i` for BOOL, INT and CHOICE (the index), `f` for FLOAT, `s` for
    // STRING.
    struct Value {
        int64_t i = 0;
        double f = 0.0;
        std::string_view s;
    };

    // Validates the descriptor and registers it under a new id, adopting any file value or override for the key.
    sl_result declare(const sl_setting_desc& desc, uint32_t& id);
    // The id of the registered setting with this key, or 0.
    uint32_t find(std::string_view key) const;
    // The type of a registered setting, or 0 for an id that names none.
    sl_setting_type type(uint32_t id) const;
    // Registered settings in registration order.
    uint32_t count() const { return static_cast<uint32_t>(order_.size()); }
    uint32_t at(uint32_t index) const { return index < order_.size() ? order_[index] : 0; }
    // The descriptor and value state. The strings live in the slot, which never moves or changes them while the
    // store lives. False for an id that names no registered setting.
    bool info(uint32_t id, sl_setting_info& out) const;
    // A CHOICE setting's name, or null.
    const char* choice_name(uint32_t id, uint32_t index) const;
    const char* choice_label(uint32_t id, uint32_t index) const;
    bool cost(uint32_t id, uint32_t index, sl_setting_cost& out) const;
    const char* unit(uint32_t id) const;
    const char* zero_label(uint32_t id) const;

    // The value in effect. False for an id that names no registered setting.
    bool current(uint32_t id, Value& out) const;
    // The default, as registered. False for an id that names no registered setting.
    bool fallback(uint32_t id, Value& out) const;
    bool overridden(uint32_t id) const;
    // Marks a registered setting available or not, with the note (settings.h); the note is copied and kept until
    // the store's end, so info()'s pointer stays valid. SL_ERROR_INVALID_ARGUMENT for an id that names no
    // registered setting.
    sl_result set_available(uint32_t id, bool available, std::string_view note);
    // Marks a CHOICE setting's index-th choice available or not, with the note kept as set_available keeps it.
    // SL_ERROR_INVALID_ARGUMENT for an id that names no registered CHOICE setting or an index out of range.
    sl_result set_choice_available(uint32_t id, uint32_t index, bool available, std::string_view note);
    // Why a CHOICE setting's index-th choice is unavailable, valid until the store's end; null while it is
    // available, for any other setting or an index out of range.
    const char* choice_note(uint32_t id, uint32_t index) const;

    // Each change sets `changed` when the value in effect changed at once (SL_SETTING_APPLY_NOW); otherwise a
    // change of the target leaves the setting pending until apply() for its mode.
    sl_result set(uint32_t id, const Value& value, bool& changed);
    sl_result set_text(uint32_t id, std::string_view text, bool& changed);
    sl_result reset(uint32_t id, bool& changed);
    // "key=value". The key need not be registered yet.
    sl_result override_assignment(std::string_view assignment, uint32_t& id, bool& changed);

    // Replaces every stored value with the document's and applies every target at once; changed(NOW) then lists
    // the settings whose value in effect changed.
    sl_result load(std::string_view text, toml::Error& error);
    sl_result save(String& out) const;
    // Writes "key = value" for each registered setting, in registration order, with the value in effect as TOML
    // spells it and "# override" after a command-line override. Settings that do not fit whole are left out and a
    // last line says so. NUL-terminates `out` when capacity is not 0 and returns the length. Never allocates.
    size_t describe(char* out, size_t capacity) const;

    // Applies the pending changes of one mode (TICK or FRAME) and returns how many values in effect changed;
    // changed(mode) lists them.
    size_t apply(sl_setting_apply mode);
    // The settings the last apply() of `mode` changed, or the last load() for NOW. Registration may move the
    // list, so a caller that drops a lock in between reads it again by index.
    std::span<const uint32_t> changed(sl_setting_apply mode) const;

    // The replay layer (settings.h). While it is on, a TICK setting's target is its replayed value, else its
    // default; the player's own changes are stored and wait. Beginning or ending it, and each replayed value,
    // leave the TICK settings it moves pending until apply(TICK). Ending it forgets every replayed value.
    void replay_begin();
    void replay_end();
    bool replaying() const { return replaying_; }
    // A replayed value, as set_text reads it. A key not registered yet is kept and taken at its registration. A
    // setting that does not apply at TICK, or a value it cannot take, is logged and left alone.
    void replay_set(std::string_view key, std::string_view text);
    // Why `text` cannot be set on the registered setting `key` with set_text, or nullptr.
    const char* check_text(std::string_view key, std::string_view text) const;
    // The value in effect as set_text reads it back: a bool as true or false, an INT or FLOAT as TOML spells it,
    // a STRING as a TOML string, a CHOICE as its bare name. False for an id that names no registered setting, or
    // out of memory.
    [[nodiscard]] bool current_text(uint32_t id, String& out) const;
    // Whether `name` is the player's choice for the CHOICE setting `key`, registered or not yet: an override, else
    // the file's value, else, once registered, its default. For what must know a choice before it is registered.
    bool chosen(std::string_view key, std::string_view name) const;
    // The player's target for the BOOL setting `key`, registered or not yet: an override, else the file's value, else
    // its default (or `fallback` if unregistered without an override or file value).
    bool chosen_bool(std::string_view key, bool fallback = false) const;

  private:
    struct Scalar {
        int64_t i = 0;
        double f = 0.0;
        String s;

        [[nodiscard]] bool assign(const Scalar& other) {
            i = other.i;
            f = other.f;
            return s.assign(other.s);
        }
        bool operator==(const Scalar& other) const { return i == other.i && f == other.f && s == other.s; }
    };

    struct Slot {
        String key;
        // Registration. type stays 0 while only the file or the command line knows the key.
        sl_setting_type type{};
        sl_setting_apply apply = SL_SETTING_APPLY_NOW;
        uint32_t flags = 0;
        String label;
        String help;
        Vector<String> choices;
        // The overlay's presentation.
        Vector<String> choice_labels; // empty when the descriptor gave none
        Vector<sl_setting_cost> choice_costs;
        sl_setting_cost cost = SL_SETTING_COST_UNKNOWN;
        String unit;
        String zero_label;
        int64_t min_i = 0, max_i = 0;
        double min_f = 0.0, max_f = 0.0;
        // Values.
        Scalar fallback; // the default
        Scalar stored;
        Scalar forced; // the command-line override
        Scalar replayed;
        Scalar current;
        bool has_stored = false;
        bool has_override = false;
        bool has_replay = false;
        bool pending = false;
        // Availability: while unavailable, why, one of notes_.
        bool unavailable = false;
        const char* note = "";
        // By choice, null while that choice is available, else one of notes_; empty until a choice is marked.
        Vector<const char*> choice_notes;
        // Before registration: the file's value, written back as it was, and the override's and the replay's
        // text.
        toml::Entry file;
        bool has_file = false;
        String override_text;
        String replay_text;
        bool has_replay_text = false;

        bool registered() const { return type != 0; }
        // The target the player chose, which the replay layer may set aside.
        const Scalar& player_target() const { return has_override ? forced : has_stored ? stored : fallback; }
    };

    static constexpr size_t mode_count = 3;

    const Scalar& target(const Slot& slot) const;
    Slot* registered_slot(uint32_t id);
    const Slot* registered_slot(uint32_t id) const;
    uint32_t find_any(std::string_view key) const;
    // The slot for `key`, made unregistered when it is new. 0 when out of memory.
    uint32_t find_or_add(std::string_view key);

    // A value of the slot's type that fits its range, or the reason it does not.
    const char* check(const Slot& slot, const Value& value) const;
    const char* convert(const Slot& slot, const toml::Value& value, Value& out) const;
    const char* convert_text(const Slot& slot, std::string_view text, Value& out, toml::Entry& scratch) const;
    [[nodiscard]] bool store(Scalar& to, const Value& value);
    // Moves the slot toward its target after any change, per its apply mode.
    void retarget(uint32_t id, Slot& slot, bool& changed);
    // Adopts the file value, the override text and the replayed text an unregistered slot held.
    void adopt(Slot& slot);
    // Takes a replayed value for a registered slot, or says why not.
    const char* take_replay(Slot& slot, std::string_view text);
    // Moves every registered TICK slot toward its target, for a change of the replay layer.
    void retarget_tick();
    [[nodiscard]] bool reserve_lists();
    // The kept copy of an availability note, one of notes_; null when out of memory.
    const char* keep_note(std::string_view note);

    HandlePool<Slot> slots_;
    HashMap<std::string_view, uint32_t> index_; // every slot's key, registered or not; views of Slot::key
    Vector<uint32_t> order_;                    // registered ids in registration order
    Vector<uint32_t> pending_[mode_count];      // by apply mode; NOW is never pending
    Vector<uint32_t> changed_[mode_count];      // apply()'s result by mode; NOW holds load()'s
    Vector<String> notes_;                      // each distinct availability note, never freed before the end
    bool replaying_ = false;
};

// Hooks for the runtime, implemented by the C API (settings_api.cpp), which owns the library's one store.
// Applies the pending changes of `mode` and runs the watches: TICK at each tick boundary on the game thread, FRAME
// at the start of each presented frame on the main thread.
void settings_apply(sl_setting_apply mode);
// Stops sl_settings_autosave's thread, which first writes what changed, and returns that write's outcome; SL_OK when
// none runs. sl_shutdown calls it before the file system stops. Main thread.
sl_result settings_autosave_stop();
// Has sl_settings_autosave's thread write at once a change still settling and waits for it; returns that write's
// outcome, SL_OK when nothing waits or none runs. sl_os_reset calls it before the program is launched again or ends.
// Any thread.
sl_result settings_autosave_flush();
// Forgets every setting and watch; sl_shutdown calls it while the allocator is still the game's.
void settings_shutdown();
// The settings in effect as describe() writes them, rewritten after every change, for crash reports. Reads one
// atomic and returns a published buffer, so a signal handler may call it. Empty before the first change.
std::string_view settings_snapshot();

// Input's replays and recordings (input.h). The replay calls take only the settings lock and run no watches, so
// the runtime may make them at a tick boundary, under its own lock; what they move applies at the next
// settings_apply(TICK).
void settings_replay_begin();
void settings_replay_set(std::string_view key, std::string_view text);
void settings_replay_end();
// Whether a replay's settings are in effect, between settings_replay_begin and settings_replay_end.
bool settings_replaying();
// A registered BOOL, INT or CHOICE setting's default, as registered, in *out (the choice's index); false for any
// other setting. For what reads a level from settings, as sonar.video.preset does. Any thread.
bool settings_default_int(sl_setting setting, int64_t* out);
// A registered setting's default as the overlay shows it: "On" or "Off", a number, a choice's name or a string in
// quotes, cut to fit `capacity`. False for an id that names no registered setting, `out` then "". Any thread.
bool settings_default_text(sl_setting setting, char* out, size_t capacity);
// A setting's default as a number: a BOOL's, INT's or CHOICE's in `i` (a choice's index), a FLOAT's in `f`.
bool settings_default_number(sl_setting setting, int64_t& i, double& f);
// Settings::check_text on the library's store; "not a registered setting" for a key no one registered.
const char* settings_check_text(std::string_view key, std::string_view text);
// Settings::chosen on the library's store, under the settings lock. Any thread.
bool settings_chosen(std::string_view key, std::string_view name);
// Settings::chosen_bool on the library's store, under the settings lock. Any thread.
bool settings_chosen_bool(std::string_view key, bool fallback = false);
// Calls `fn` with the key and value text (Settings::current_text) of TICK settings, under the settings lock: with
// `all`, every registered one; otherwise those the last apply(TICK) changed and those registered at index `since`
// or later. Then sets `since` to the registered count, for the next call. `fn` must not call into settings. False
// when out of memory.
using SettingsValueFn = void (*)(void* user, std::string_view key, std::string_view value);
[[nodiscard]] bool settings_tick_values(bool all, uint32_t& since, SettingsValueFn fn, void* user);

} // namespace sonar
