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

    // The value in effect. False for an id that names no registered setting.
    bool current(uint32_t id, Value& out) const;
    bool overridden(uint32_t id) const;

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
        int64_t min_i = 0, max_i = 0;
        double min_f = 0.0, max_f = 0.0;
        // Values.
        Scalar fallback; // the default
        Scalar stored;
        Scalar forced; // the command-line override
        Scalar current;
        bool has_stored = false;
        bool has_override = false;
        bool pending = false;
        // Before registration: the file's value, written back as it was, and the override's text.
        toml::Entry file;
        bool has_file = false;
        String override_text;

        bool registered() const { return type != 0; }
        const Scalar& target() const { return has_override ? forced : has_stored ? stored : fallback; }
    };

    static constexpr size_t mode_count = 3;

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
    // Adopts the file value and the override text an unregistered slot held.
    void adopt(Slot& slot);
    [[nodiscard]] bool reserve_lists();

    HandlePool<Slot> slots_;
    HashMap<std::string_view, uint32_t> index_; // every slot's key, registered or not; views of Slot::key
    Vector<uint32_t> order_;                    // registered ids in registration order
    Vector<uint32_t> pending_[mode_count];      // by apply mode; NOW is never pending
    Vector<uint32_t> changed_[mode_count];      // apply()'s result by mode; NOW holds load()'s
};

// Hooks for the runtime, implemented by the C API (settings_api.cpp), which owns the library's one store.
// Applies the pending changes of `mode` and runs the watches: TICK at each tick boundary on the game thread, FRAME
// at the start of each presented frame on the main thread.
void settings_apply(sl_setting_apply mode);
// Forgets every setting and watch; sl_shutdown calls it while the allocator is still the game's.
void settings_shutdown();
// The settings in effect as describe() writes them, rewritten after every change, for crash reports. Reads one
// atomic and returns a published buffer, so a signal handler may call it. Empty before the first change.
std::string_view settings_snapshot();

} // namespace sonar
