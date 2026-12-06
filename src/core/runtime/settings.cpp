// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/settings.hpp"

#include <sonar/log.h>
#include <sonar/base/config.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstring>
#include <utility>

namespace sonar {
namespace {

constexpr const char* log_module = "settings";

int length(std::string_view text) { return static_cast<int>(text.size()); }

// Why `key` is not a valid settings key, or nullptr.
const char* check_key(std::string_view key) {
    if (key.empty() || key.size() >= SL_SETTINGS_KEY_SIZE)
        return "a key is 1 to SL_SETTINGS_KEY_SIZE - 1 bytes";
    size_t segments = 0;
    for (size_t start = 0;;) {
        const size_t dot = key.find('.', start);
        if (!toml::is_bare_key(key.substr(start, dot == std::string_view::npos ? std::string_view::npos : dot - start)))
            return "each segment of a key is a bare key";
        ++segments;
        if (dot == std::string_view::npos)
            break;
        start = dot + 1;
    }
    const std::string_view space = key.substr(0, key.find('.'));
    if (space == "mod")
        return segments >= 3 ? nullptr : "a mod's key is mod.<id>.<name>";
    if (space == "sonar" || space == "port" || space == "kit")
        return segments >= 2 ? nullptr : "a key needs a name after its namespace";
    return "a key is in the sonar, port, kit or mod namespace";
}

// True when one key is a table that holds the other: "a.b" and "a.b.c".
bool collide(std::string_view a, std::string_view b) {
    if (a.size() == b.size())
        return false;
    const std::string_view shorter = a.size() < b.size() ? a : b;
    const std::string_view longer = a.size() < b.size() ? b : a;
    return longer.substr(0, shorter.size()) == shorter && longer[shorter.size()] == '.';
}

// A presentation text: NULL or "" for none, otherwise at most SL_SETTINGS_LABEL_MAX_LEN bytes.
bool label_fits(const char* text) { return !text || std::strlen(text) <= SL_SETTINGS_LABEL_MAX_LEN; }

bool cost_valid(sl_setting_cost cost) { return cost >= SL_SETTING_COST_UNKNOWN && cost <= SL_SETTING_COST_SAVES; }

// Why the overlay's presentation fields cannot be registered, or nullptr.
const char* check_presentation(const sl_setting_desc& desc) {
    if (!cost_valid(desc.gpu_cost))
        return "unknown gpu_cost";
    if (desc.type != SL_SETTING_CHOICE && (desc.choice_labels || desc.choice_costs))
        return "choice_labels and choice_costs are for a choice setting";
    for (uint32_t i = 0; desc.choice_labels && i < desc.choice_count; ++i)
        if (!desc.choice_labels[i] || !desc.choice_labels[i][0] || !label_fits(desc.choice_labels[i]))
            return "each choice label is 1 to SL_SETTINGS_LABEL_MAX_LEN bytes";
    for (uint32_t i = 0; desc.choice_costs && i < desc.choice_count; ++i)
        if (!cost_valid(desc.choice_costs[i]))
            return "unknown choice cost";
    const bool number = desc.type == SL_SETTING_INT || desc.type == SL_SETTING_FLOAT;
    const bool has_unit = desc.unit && desc.unit[0], has_zero = desc.zero_label && desc.zero_label[0];
    if (!number && (has_unit || has_zero))
        return "unit and zero_label are for an int or float setting";
    if (!label_fits(desc.unit) || !label_fits(desc.zero_label))
        return "a unit or zero label is over SL_SETTINGS_LABEL_MAX_LEN bytes";
    if (has_zero) {
        const bool holds_zero =
            desc.type == SL_SETTING_INT
                ? (desc.min_int == 0 && desc.max_int == 0) || (desc.min_int <= 0 && desc.max_int >= 0)
                : (desc.min_float == 0.0 && desc.max_float == 0.0) || (desc.min_float <= 0.0 && desc.max_float >= 0.0);
        if (!holds_zero)
            return "zero_label on a range without 0";
    }
    return nullptr;
}

// Why the descriptor cannot be registered, or nullptr. The key is checked separately.
const char* check_desc(const sl_setting_desc& desc) {
    if (desc.apply < SL_SETTING_APPLY_NOW || desc.apply > SL_SETTING_APPLY_FRAME)
        return "unknown apply mode";
    if (desc.flags & ~(SL_SETTING_HIDDEN | SL_SETTING_TRANSIENT))
        return "unknown flags";
    switch (desc.type) {
    case SL_SETTING_BOOL: return desc.default_int == 0 || desc.default_int == 1 ? nullptr : "default is not 0 or 1";
    case SL_SETTING_INT:
        if (desc.min_int > desc.max_int)
            return "min_int is above max_int";
        if ((desc.min_int || desc.max_int) && (desc.default_int < desc.min_int || desc.default_int > desc.max_int))
            return "default is outside the range";
        return nullptr;
    case SL_SETTING_FLOAT:
        if (std::isnan(desc.default_float) || std::isnan(desc.min_float) || std::isnan(desc.max_float))
            return "NaN in the default or the range";
        if (desc.min_float > desc.max_float)
            return "min_float is above max_float";
        if ((desc.min_float != 0.0 || desc.max_float != 0.0) &&
            (desc.default_float < desc.min_float || desc.default_float > desc.max_float))
            return "default is outside the range";
        return nullptr;
    case SL_SETTING_STRING: return nullptr;
    case SL_SETTING_CHOICE:
        if (!desc.choices || desc.choice_count == 0 || desc.choice_count > SL_SETTINGS_MAX_CHOICES)
            return "a choice setting has 1 to SL_SETTINGS_MAX_CHOICES choices";
        for (uint32_t i = 0; i < desc.choice_count; ++i) {
            if (!desc.choices[i] || !toml::is_bare_key(desc.choices[i]))
                return "each choice is a bare key";
            for (uint32_t j = 0; j < i; ++j)
                if (std::string_view(desc.choices[i]) == desc.choices[j])
                    return "a choice is listed twice";
        }
        return desc.default_int >= 0 && desc.default_int < desc.choice_count ? nullptr : "default is not a choice";
    }
    return "unknown type";
}

// The descriptor's own checks, then its presentation's.
const char* check_all(const sl_setting_desc& desc) {
    const char* why = check_desc(desc);
    return why ? why : check_presentation(desc);
}

} // namespace

const Settings::Scalar& Settings::target(const Slot& slot) const {
    if (slot.has_replay)
        return slot.replayed;
    if (replaying_ && slot.apply == SL_SETTING_APPLY_TICK)
        return slot.fallback;
    return slot.player_target();
}

Settings::Slot* Settings::registered_slot(uint32_t id) {
    Slot* slot = slots_.get(id);
    return slot && slot->registered() ? slot : nullptr;
}

const Settings::Slot* Settings::registered_slot(uint32_t id) const {
    const Slot* slot = slots_.get(id);
    return slot && slot->registered() ? slot : nullptr;
}

uint32_t Settings::find_any(std::string_view key) const {
    const uint32_t* id = index_.find(key);
    return id ? *id : 0;
}

uint32_t Settings::find(std::string_view key) const {
    const uint32_t id = find_any(key);
    return registered_slot(id) ? id : 0;
}

uint32_t Settings::find_or_add(std::string_view key) {
    if (const uint32_t id = find_any(key))
        return id;
    const uint32_t id = slots_.create();
    if (!id)
        return 0;
    Slot& slot = *slots_.get(id);
    if (!slot.key.assign(key) || !index_.insert(slot.key.view(), id).value) {
        slots_.destroy(id);
        return 0;
    }
    return id;
}

sl_setting_type Settings::type(uint32_t id) const {
    const Slot* slot = registered_slot(id);
    return slot ? slot->type : sl_setting_type{};
}

bool Settings::current(uint32_t id, Value& out) const {
    const Slot* slot = registered_slot(id);
    if (!slot)
        return false;
    out = {slot->current.i, slot->current.f, slot->current.s.view()};
    return true;
}

bool Settings::fallback(uint32_t id, Value& out) const {
    const Slot* slot = registered_slot(id);
    if (!slot)
        return false;
    out = {slot->fallback.i, slot->fallback.f, slot->fallback.s.view()};
    return true;
}

bool Settings::overridden(uint32_t id) const {
    const Slot* slot = registered_slot(id);
    return slot && slot->has_override;
}

bool Settings::info(uint32_t id, sl_setting_info& out) const {
    const Slot* slot = registered_slot(id);
    if (!slot)
        return false;
    // The player's target, so the overlay shows a change the replay layer holds back as pending.
    const Scalar& target = slot->player_target();
    out = {};
    out.key = slot->key.c_str();
    out.label = slot->label.c_str();
    out.help = slot->help.c_str();
    out.type = slot->type;
    out.apply = slot->apply;
    out.flags = slot->flags;
    out.choice_count = static_cast<uint32_t>(slot->choices.size());
    out.min_int = slot->min_i;
    out.max_int = slot->max_i;
    out.min_float = slot->min_f;
    out.max_float = slot->max_f;
    out.target_int = target.i;
    out.target_float = target.f;
    out.pending = slot->pending || !(slot->current == target) ? 1 : 0;
    out.overridden = slot->has_override ? 1 : 0;
    out.unavailable = slot->unavailable ? 1 : 0;
    out.unavailable_note = slot->unavailable ? slot->note : "";
    return true;
}

sl_result Settings::set_available(uint32_t id, bool available, std::string_view note) {
    Slot* slot = registered_slot(id);
    if (!slot)
        return SL_ERROR_INVALID_ARGUMENT;
    if (available) {
        slot->unavailable = false;
        slot->note = "";
        return SL_OK;
    }
    const char* kept = keep_note(note);
    if (!kept)
        return SL_ERROR_OUT_OF_MEMORY;
    slot->unavailable = true;
    slot->note = kept;
    return SL_OK;
}

sl_result Settings::set_choice_available(uint32_t id, uint32_t index, bool available, std::string_view note) {
    Slot* slot = registered_slot(id);
    if (!slot || slot->type != SL_SETTING_CHOICE || index >= slot->choices.size())
        return SL_ERROR_INVALID_ARGUMENT;
    if (available) {
        if (index < slot->choice_notes.size())
            slot->choice_notes[index] = nullptr;
        return SL_OK;
    }
    const char* kept = keep_note(note);
    if (!kept || !slot->choice_notes.resize(slot->choices.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    slot->choice_notes[index] = kept;
    return SL_OK;
}

const char* Settings::choice_note(uint32_t id, uint32_t index) const {
    const Slot* slot = registered_slot(id);
    return slot && index < slot->choice_notes.size() ? slot->choice_notes[index] : nullptr;
}

const char* Settings::keep_note(std::string_view note) {
    // A String's text stays where it is when notes_ grows, so a note once kept never moves.
    for (const String& text : notes_)
        if (text.view() == note)
            return text.c_str();
    String text;
    const String* added = text.assign(note) ? notes_.emplace_back(std::move(text)) : nullptr;
    return added ? added->c_str() : nullptr;
}

const char* Settings::choice_name(uint32_t id, uint32_t index) const {
    const Slot* slot = registered_slot(id);
    return slot && slot->type == SL_SETTING_CHOICE && index < slot->choices.size() ? slot->choices[index].c_str()
                                                                                   : nullptr;
}

const char* Settings::choice_label(uint32_t id, uint32_t index) const {
    const Slot* slot = registered_slot(id);
    return slot && index < slot->choice_labels.size() ? slot->choice_labels[index].c_str() : nullptr;
}

bool Settings::cost(uint32_t id, uint32_t index, sl_setting_cost& out) const {
    const Slot* slot = registered_slot(id);
    if (!slot)
        return false;
    out = index < slot->choice_costs.size() ? slot->choice_costs[index] : slot->cost;
    return true;
}

const char* Settings::unit(uint32_t id) const {
    const Slot* slot = registered_slot(id);
    return slot ? slot->unit.c_str() : nullptr;
}

const char* Settings::zero_label(uint32_t id) const {
    const Slot* slot = registered_slot(id);
    return slot ? slot->zero_label.c_str() : nullptr;
}

bool Settings::reserve_lists() {
    const size_t needed = size_t{slots_.slot_count()} + 1;
    for (size_t mode = 0; mode < mode_count; ++mode)
        if (!pending_[mode].reserve(needed) || !changed_[mode].reserve(needed))
            return false;
    return order_.reserve(needed);
}

sl_result Settings::declare(const sl_setting_desc& desc, uint32_t& id) {
    id = 0;
    const std::string_view key = desc.key ? desc.key : "";
    const char* why = check_key(key);
    if (!why)
        why = check_all(desc);
    const uint32_t existing = find_any(key);
    if (!why && existing && slots_.get(existing)->registered())
        why = "the key is already registered";
    if (!why)
        slots_.for_each([&](uint32_t, const Slot& other) {
            if (other.registered() && collide(other.key, key))
                why = "the key collides with a registered key";
        });
    if (why) {
        SL_ERROR(log_module, "cannot register setting \"%.*s\": %s", length(key), key.data(), why);
        return SL_ERROR_INVALID_ARGUMENT;
    }

    const uint32_t slot_id = existing ? existing : find_or_add(key);
    if (!slot_id || !reserve_lists())
        return SL_ERROR_OUT_OF_MEMORY;
    Slot& slot = *slots_.get(slot_id);

    // Everything that allocates comes before the slot counts as registered.
    if (!slot.label.assign(desc.label ? desc.label : "") || !slot.help.assign(desc.help ? desc.help : "") ||
        !slot.fallback.s.assign(desc.type == SL_SETTING_STRING && desc.default_string ? desc.default_string : "") ||
        !slot.current.s.reserve(slot.fallback.s.size()) || !slot.choices.reserve(desc.choice_count) ||
        !slot.unit.assign(desc.unit ? desc.unit : "") ||
        !slot.zero_label.assign(desc.zero_label ? desc.zero_label : ""))
        return SL_ERROR_OUT_OF_MEMORY;
    const bool choice = desc.type == SL_SETTING_CHOICE;
    slot.choices.clear();
    slot.choice_labels.clear();
    slot.choice_costs.clear();
    if (choice && ((desc.choice_labels && !slot.choice_labels.reserve(desc.choice_count)) ||
                   (desc.choice_costs && !slot.choice_costs.reserve(desc.choice_count))))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; choice && i < desc.choice_count; ++i) {
        String* name = slot.choices.emplace_back();
        if (!name || !name->assign(desc.choices[i]))
            return SL_ERROR_OUT_OF_MEMORY;
        if (desc.choice_labels) {
            String* label = slot.choice_labels.emplace_back();
            if (!label || !label->assign(desc.choice_labels[i]))
                return SL_ERROR_OUT_OF_MEMORY;
        }
        if (desc.choice_costs) {
            sl_setting_cost* cost = slot.choice_costs.emplace_back();
            if (!cost)
                return SL_ERROR_OUT_OF_MEMORY;
            *cost = desc.choice_costs[i];
        }
    }
    slot.cost = desc.gpu_cost;
    slot.apply = desc.apply;
    slot.flags = desc.flags;
    const bool int_bounded = desc.min_int != 0 || desc.max_int != 0;
    slot.min_i = int_bounded ? desc.min_int : INT64_MIN;
    slot.max_i = int_bounded ? desc.max_int : INT64_MAX;
    const bool float_bounded = desc.min_float != 0.0 || desc.max_float != 0.0;
    slot.min_f = float_bounded ? desc.min_float : -HUGE_VAL;
    slot.max_f = float_bounded ? desc.max_float : HUGE_VAL;
    slot.fallback.i = desc.type == SL_SETTING_FLOAT || desc.type == SL_SETTING_STRING ? 0 : desc.default_int;
    slot.fallback.f = desc.type == SL_SETTING_FLOAT ? desc.default_float : 0.0;
    slot.type = desc.type;
    const bool listed = order_.push_back(slot_id); // reserved above
    SL_ASSERT(listed);
    (void)listed;

    // Values for keys that this one now holds as a table can never be read.
    slots_.for_each([&](uint32_t, Slot& other) {
        if (!other.registered() && (other.has_file || other.has_override || other.has_replay_text) &&
            collide(other.key, key)) {
            SL_WARN(log_module, "dropping \"%.*s\", which collides with the new setting \"%.*s\"", length(other.key),
                    other.key.c_str(), length(key), key.data());
            other.has_file = other.has_override = other.has_replay_text = false;
        }
    });
    adopt(slot);
    if (!slot.current.assign(target(slot))) {
        SL_WARN(log_module, "out of memory adopting \"%.*s\", keeping its default", length(key), key.data());
        slot.has_stored = slot.has_override = slot.has_replay = false;
        const bool fits = slot.current.assign(slot.fallback); // reserved above
        SL_ASSERT(fits);
        (void)fits;
    }
    id = slot_id;
    return SL_OK;
}

void Settings::adopt(Slot& slot) {
    if (slot.has_file) {
        Value value;
        const char* why = convert(slot, slot.file.value(), value);
        if (!why && !store(slot.stored, value))
            why = "out of memory";
        if (why)
            SL_WARN(log_module, "line %u: \"%s\": %s; keeping the default", slot.file.line, slot.key.c_str(), why);
        else
            slot.has_stored = true;
        slot.has_file = false;
        slot.file = toml::Entry{};
    }
    if (slot.has_override) {
        Value value;
        toml::Entry scratch;
        const char* why = convert_text(slot, slot.override_text, value, scratch);
        if (!why && !store(slot.forced, value))
            why = "out of memory";
        if (why) {
            SL_WARN(log_module, "ignoring the override of \"%s\": %s", slot.key.c_str(), why);
            slot.has_override = false;
        }
        slot.override_text.reset();
    }
    if (slot.has_replay_text) {
        if (const char* why = take_replay(slot, slot.replay_text))
            SL_WARN(log_module, "ignoring the replayed value of \"%s\": %s", slot.key.c_str(), why);
        slot.has_replay_text = false;
        slot.replay_text.reset();
    }
}

const char* Settings::take_replay(Slot& slot, std::string_view text) {
    slot.has_replay = false;
    if (slot.apply != SL_SETTING_APPLY_TICK)
        return "only a setting that applies at a tick boundary is replayed";
    Value value;
    toml::Entry scratch;
    if (const char* why = convert_text(slot, text, value, scratch))
        return why;
    if (!store(slot.replayed, value))
        return "out of memory";
    slot.has_replay = true;
    return nullptr;
}

const char* Settings::check(const Slot& slot, const Value& value) const {
    switch (slot.type) {
    case SL_SETTING_BOOL: return value.i == 0 || value.i == 1 ? nullptr : "a boolean is 0 or 1";
    case SL_SETTING_INT: return value.i >= slot.min_i && value.i <= slot.max_i ? nullptr : "outside the range";
    case SL_SETTING_FLOAT:
        if (std::isnan(value.f))
            return "NaN is not a value";
        return value.f >= slot.min_f && value.f <= slot.max_f ? nullptr : "outside the range";
    case SL_SETTING_STRING: return nullptr;
    case SL_SETTING_CHOICE:
        return value.i >= 0 && static_cast<uint64_t>(value.i) < slot.choices.size() ? nullptr : "not a choice";
    }
    return "not registered";
}

const char* Settings::convert(const Slot& slot, const toml::Value& value, Value& out) const {
    out = {};
    bool fits = false;
    switch (slot.type) {
    case SL_SETTING_BOOL:
        fits = value.type == toml::Type::boolean;
        out.i = value.boolean ? 1 : 0;
        break;
    case SL_SETTING_INT:
        fits = value.type == toml::Type::integer;
        out.i = value.integer;
        break;
    case SL_SETTING_FLOAT:
        fits = value.type == toml::Type::real || value.type == toml::Type::integer;
        out.f = value.type == toml::Type::real ? value.real : static_cast<double>(value.integer);
        break;
    case SL_SETTING_STRING:
        fits = value.type == toml::Type::string;
        out.s = value.string;
        break;
    case SL_SETTING_CHOICE:
        if (value.type != toml::Type::string)
            break;
        for (size_t i = 0; i < slot.choices.size(); ++i) {
            if (slot.choices[i] == value.string) {
                fits = true;
                out.i = static_cast<int64_t>(i);
            }
        }
        break;
    }
    if (!fits) {
        static constexpr const char* expected[] = {"expected a value",    "expected a boolean",
                                                   "expected an integer", "expected a number",
                                                   "expected a string",   "expected one of the choices"};
        return expected[slot.type <= SL_SETTING_CHOICE ? slot.type : 0];
    }
    return check(slot, out);
}

const char* Settings::convert_text(const Slot& slot, std::string_view text, Value& out, toml::Entry& scratch) const {
    toml::Error error;
    const char* why = toml::parse_value(text, scratch, error) ? convert(slot, scratch.value(), out) : error.message;
    if (!why || (slot.type != SL_SETTING_STRING && slot.type != SL_SETTING_CHOICE))
        return why;
    // Strings and choices also take bare text: --set sonar.video.anisotropy=4x.
    toml::Value bare;
    bare.type = toml::Type::string;
    bare.string = text;
    return convert(slot, bare, out);
}

bool Settings::store(Scalar& to, const Value& value) {
    to.i = value.i;
    to.f = value.f;
    return to.s.assign(value.s);
}

void Settings::retarget(uint32_t id, Slot& slot, bool& changed) {
    changed = false;
    const Scalar& target = this->target(slot);
    if (slot.current == target)
        return;
    if (slot.apply == SL_SETTING_APPLY_NOW) {
        if (!slot.current.assign(target)) {
            SL_ERROR(log_module, "out of memory applying \"%s\"", slot.key.c_str());
            return;
        }
        changed = true;
        return;
    }
    if (!slot.pending) {
        slot.pending = true;
        const bool queued = pending_[slot.apply].push_back(id); // reserved for every slot
        SL_ASSERT(queued);
        (void)queued;
    }
}

sl_result Settings::set(uint32_t id, const Value& value, bool& changed) {
    changed = false;
    Slot* slot = registered_slot(id);
    if (!slot)
        return SL_ERROR_INVALID_ARGUMENT;
    if (check(*slot, value))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!store(slot->stored, value))
        return SL_ERROR_OUT_OF_MEMORY;
    slot->has_stored = true;
    slot->has_override = false;
    retarget(id, *slot, changed);
    return SL_OK;
}

sl_result Settings::set_text(uint32_t id, std::string_view text, bool& changed) {
    changed = false;
    const Slot* slot = registered_slot(id);
    if (!slot)
        return SL_ERROR_INVALID_ARGUMENT;
    Value value;
    toml::Entry scratch;
    if (convert_text(*slot, text, value, scratch))
        return SL_ERROR_INVALID_ARGUMENT;
    return set(id, value, changed);
}

sl_result Settings::reset(uint32_t id, bool& changed) {
    changed = false;
    Slot* slot = registered_slot(id);
    if (!slot)
        return SL_ERROR_INVALID_ARGUMENT;
    slot->has_stored = slot->has_override = false;
    retarget(id, *slot, changed);
    return SL_OK;
}

sl_result Settings::override_assignment(std::string_view assignment, uint32_t& id, bool& changed) {
    id = 0;
    changed = false;
    const auto trim = [](std::string_view text) {
        while (!text.empty() && (text.front() == ' ' || text.front() == '\t'))
            text.remove_prefix(1);
        while (!text.empty() && (text.back() == ' ' || text.back() == '\t'))
            text.remove_suffix(1);
        return text;
    };
    const size_t eq = assignment.find('=');
    if (eq == std::string_view::npos)
        return SL_ERROR_INVALID_ARGUMENT;
    const std::string_view key = trim(assignment.substr(0, eq));
    const std::string_view text = trim(assignment.substr(eq + 1));
    if (const char* why = check_key(key)) {
        SL_ERROR(log_module, "cannot override \"%.*s\": %s", length(key), key.data(), why);
        return SL_ERROR_INVALID_ARGUMENT;
    }

    if (const uint32_t registered = find(key)) {
        Slot& slot = *slots_.get(registered);
        Value value;
        toml::Entry scratch;
        if (const char* why = convert_text(slot, text, value, scratch)) {
            SL_ERROR(log_module, "cannot override \"%.*s\": %s", length(key), key.data(), why);
            return SL_ERROR_INVALID_ARGUMENT;
        }
        if (!store(slot.forced, value))
            return SL_ERROR_OUT_OF_MEMORY;
        slot.has_override = true;
        retarget(registered, slot, changed);
        id = registered;
        return SL_OK;
    }

    bool collides = false;
    slots_.for_each([&](uint32_t, const Slot& other) { collides |= other.registered() && collide(other.key, key); });
    if (collides) {
        SL_ERROR(log_module, "cannot override \"%.*s\": it collides with a registered key", length(key), key.data());
        return SL_ERROR_INVALID_ARGUMENT;
    }
    const uint32_t slot_id = find_or_add(key);
    if (!slot_id || !reserve_lists())
        return SL_ERROR_OUT_OF_MEMORY;
    Slot& slot = *slots_.get(slot_id);
    if (!slot.override_text.assign(text))
        return SL_ERROR_OUT_OF_MEMORY;
    slot.has_override = true;
    return SL_OK;
}

sl_result Settings::load(std::string_view text, toml::Error& error) {
    changed_[SL_SETTING_APPLY_NOW].clear();
    Vector<toml::Entry> entries;
    if (!toml::parse(text, entries, error))
        return error.line == 0 ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_INVALID_ARGUMENT;

    // TOML's own rules: no key twice, and no key that is also a table.
    HashMap<std::string_view, uint32_t> seen;
    if (!seen.reserve(entries.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    for (size_t i = 0; i < entries.size(); ++i) {
        const auto result = seen.insert(entries[i].key.view(), static_cast<uint32_t>(i));
        if (!result.value)
            return SL_ERROR_OUT_OF_MEMORY;
        if (!result.inserted) {
            error = {entries[i].line, 1, "a key is defined twice"};
            return SL_ERROR_INVALID_ARGUMENT;
        }
    }
    for (const toml::Entry& entry : entries) {
        const std::string_view key = entry.key.view();
        for (size_t dot = key.find('.'); dot != std::string_view::npos; dot = key.find('.', dot + 1)) {
            if (seen.contains(key.substr(0, dot))) {
                error = {entry.line, 1, "a key is both a value and a table"};
                return SL_ERROR_INVALID_ARGUMENT;
            }
        }
    }

    // Find or make every slot before changing anything, so running out of memory changes nothing. Empty slots
    // left behind are harmless.
    Vector<uint32_t> ids;
    if (!ids.reserve(entries.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    for (const toml::Entry& entry : entries) {
        uint32_t id = 0;
        if (const char* why = check_key(entry.key))
            SL_WARN(log_module, "line %u: skipping \"%s\": %s", entry.line, entry.key.c_str(), why);
        else if (!(id = find_or_add(entry.key)))
            return SL_ERROR_OUT_OF_MEMORY;
        const bool kept = ids.push_back(id); // reserved
        SL_ASSERT(kept);
        (void)kept;
    }
    if (!reserve_lists())
        return SL_ERROR_OUT_OF_MEMORY;

    slots_.for_each([](uint32_t, Slot& slot) {
        slot.has_stored = false;
        slot.has_file = false;
    });
    for (size_t i = 0; i < entries.size(); ++i) {
        if (!ids[i])
            continue;
        Slot& slot = *slots_.get(ids[i]);
        if (!slot.registered()) {
            bool collides = false;
            slots_.for_each(
                [&](uint32_t, const Slot& other) { collides |= other.registered() && collide(other.key, slot.key); });
            if (collides) {
                SL_WARN(log_module, "line %u: skipping \"%s\", which collides with a registered key", entries[i].line,
                        slot.key.c_str());
                continue;
            }
            slot.file = std::move(entries[i]);
            slot.has_file = true;
            continue;
        }
        Value value;
        const char* why = convert(slot, entries[i].value(), value);
        if (!why && !store(slot.stored, value))
            why = "out of memory";
        if (why) {
            SL_WARN(log_module, "line %u: \"%s\": %s; keeping the default", entries[i].line, slot.key.c_str(), why);
            continue;
        }
        slot.has_stored = true;
    }

    // Loading is for startup, so every target applies at once, whatever the apply mode.
    Vector<uint32_t>& applied = changed_[SL_SETTING_APPLY_NOW];
    applied.clear();
    slots_.for_each([&](uint32_t id, Slot& slot) {
        if (!slot.registered())
            return;
        slot.pending = false;
        if (slot.current == target(slot))
            return;
        if (!slot.current.assign(target(slot))) {
            SL_ERROR(log_module, "out of memory applying \"%s\"", slot.key.c_str());
            return;
        }
        const bool listed = applied.push_back(id); // reserved
        SL_ASSERT(listed);
        (void)listed;
    });
    pending_[SL_SETTING_APPLY_TICK].clear();
    pending_[SL_SETTING_APPLY_FRAME].clear();
    return SL_OK;
}

size_t Settings::apply(sl_setting_apply mode) {
    SL_ASSERT(mode == SL_SETTING_APPLY_TICK || mode == SL_SETTING_APPLY_FRAME);
    if (mode != SL_SETTING_APPLY_TICK && mode != SL_SETTING_APPLY_FRAME)
        return 0;
    Vector<uint32_t>& applied = changed_[mode];
    applied.clear();
    for (const uint32_t id : pending_[mode]) {
        Slot& slot = *slots_.get(id);
        slot.pending = false;
        if (slot.current == target(slot))
            continue;
        if (!slot.current.assign(target(slot))) {
            SL_ERROR(log_module, "out of memory applying \"%s\"", slot.key.c_str());
            continue;
        }
        const bool listed = applied.push_back(id); // reserved
        SL_ASSERT(listed);
        (void)listed;
    }
    pending_[mode].clear();
    return applied.size();
}

std::span<const uint32_t> Settings::changed(sl_setting_apply mode) const {
    if (mode < SL_SETTING_APPLY_NOW || mode > SL_SETTING_APPLY_FRAME)
        return {};
    return {changed_[mode].data(), changed_[mode].size()};
}

void Settings::retarget_tick() {
    for (const uint32_t id : order_) {
        Slot& slot = *slots_.get(id);
        bool changed;
        if (slot.apply == SL_SETTING_APPLY_TICK)
            retarget(id, slot, changed);
    }
}

void Settings::replay_begin() {
    slots_.for_each([](uint32_t, Slot& slot) {
        slot.has_replay = slot.has_replay_text = false;
        slot.replay_text.reset();
    });
    replaying_ = true;
    retarget_tick();
}

void Settings::replay_end() {
    slots_.for_each([](uint32_t, Slot& slot) {
        slot.has_replay = slot.has_replay_text = false;
        slot.replay_text.reset();
    });
    replaying_ = false;
    retarget_tick();
}

void Settings::replay_set(std::string_view key, std::string_view text) {
    if (const uint32_t id = find(key)) {
        Slot& slot = *slots_.get(id);
        if (const char* why = take_replay(slot, text))
            SL_WARN(log_module, "ignoring the replayed value of \"%.*s\": %s", length(key), key.data(), why);
        bool changed;
        retarget(id, slot, changed);
        return;
    }
    const char* why = check_key(key);
    if (!why) {
        slots_.for_each([&](uint32_t, const Slot& other) {
            if (other.registered() && collide(other.key, key))
                why = "it collides with a registered key";
        });
    }
    const uint32_t id = why ? 0 : find_or_add(key);
    if (!why && (!id || !reserve_lists() || !slots_.get(id)->replay_text.assign(text)))
        why = "out of memory";
    if (why) {
        SL_WARN(log_module, "ignoring the replayed value of \"%.*s\": %s", length(key), key.data(), why);
        return;
    }
    slots_.get(id)->has_replay_text = true;
}

const char* Settings::check_text(std::string_view key, std::string_view text) const {
    const uint32_t id = find(key);
    if (!id)
        return "not a registered setting";
    Value value;
    toml::Entry scratch;
    return convert_text(*slots_.get(id), text, value, scratch);
}

bool Settings::chosen(std::string_view key, std::string_view name) const {
    const Slot* slot = slots_.get(find_any(key));
    if (!slot)
        return false;
    if (slot->registered())
        return slot->type == SL_SETTING_CHOICE &&
               slot->choices[static_cast<size_t>(slot->player_target().i)].view() == name;
    if (slot->has_override) {
        toml::Entry value;
        toml::Error error;
        if (toml::parse_value(slot->override_text.view(), value, error))
            return value.type == toml::Type::string && value.string.view() == name;
        return slot->override_text.view() == name; // bare text, as convert_text takes it
    }
    return slot->has_file && slot->file.type == toml::Type::string && slot->file.string.view() == name;
}

bool Settings::chosen_bool(std::string_view key, bool fallback) const {
    const Slot* slot = slots_.get(find_any(key));
    if (!slot)
        return fallback;
    if (slot->registered())
        return slot->type == SL_SETTING_BOOL ? slot->player_target().i != 0 : fallback;
    if (slot->has_override) {
        toml::Entry value;
        toml::Error error;
        if (toml::parse_value(slot->override_text.view(), value, error))
            return value.type == toml::Type::boolean ? value.boolean : fallback;
        if (slot->override_text.view() == "true")
            return true;
        if (slot->override_text.view() == "false")
            return false;
        return fallback;
    }
    return slot->has_file && slot->file.type == toml::Type::boolean ? slot->file.boolean : fallback;
}

bool Settings::current_text(uint32_t id, String& out) const {
    const Slot* slot = registered_slot(id);
    if (!slot)
        return false;
    out.clear();
    if (slot->type == SL_SETTING_CHOICE)
        return out.assign(slot->choices[static_cast<size_t>(slot->current.i)]);
    toml::Value value;
    switch (slot->type) {
    case SL_SETTING_BOOL:
        value.type = toml::Type::boolean;
        value.boolean = slot->current.i != 0;
        break;
    case SL_SETTING_INT:
        value.type = toml::Type::integer;
        value.integer = slot->current.i;
        break;
    case SL_SETTING_FLOAT:
        value.type = toml::Type::real;
        value.real = slot->current.f;
        break;
    default:
        value.type = toml::Type::string;
        value.string = slot->current.s;
        break;
    }
    toml::Writer writer(out);
    writer.scalar(value);
    return writer.ok();
}

sl_result Settings::save(String& out) const {
    Vector<uint32_t> ids;
    bool ok = ids.reserve(slots_.size());
    slots_.for_each([&](uint32_t id, const Slot& slot) {
        const bool written =
            slot.registered() ? slot.has_stored && !(slot.flags & SL_SETTING_TRANSIENT) : slot.has_file;
        if (written)
            ok = ok && ids.push_back(id);
    });
    if (!ok)
        return SL_ERROR_OUT_OF_MEMORY;

    // Each table once: by table, then by name within it.
    const auto split = [](std::string_view key) {
        const size_t dot = key.rfind('.');
        return std::pair{key.substr(0, dot), key.substr(dot + 1)};
    };
    std::sort(ids.begin(), ids.end(),
              [&](uint32_t a, uint32_t b) { return split(slots_.get(a)->key) < split(slots_.get(b)->key); });

    out.clear();
    toml::Writer writer(out);
    writer.comment("sonarlib settings. Removing a line restores that setting's default.");
    std::string_view table;
    for (const uint32_t id : ids) {
        const Slot& slot = *slots_.get(id);
        const auto [name, leaf] = split(slot.key);
        if (name != table) {
            writer.table(name);
            table = name;
        }
        toml::Value value;
        if (!slot.registered()) {
            value = slot.file.value();
        } else {
            switch (slot.type) {
            case SL_SETTING_BOOL:
                value.type = toml::Type::boolean;
                value.boolean = slot.stored.i != 0;
                break;
            case SL_SETTING_INT:
                value.type = toml::Type::integer;
                value.integer = slot.stored.i;
                break;
            case SL_SETTING_FLOAT:
                value.type = toml::Type::real;
                value.real = slot.stored.f;
                break;
            case SL_SETTING_STRING:
                value.type = toml::Type::string;
                value.string = slot.stored.s;
                break;
            case SL_SETTING_CHOICE:
                value.type = toml::Type::string;
                value.string = slot.choices[static_cast<size_t>(slot.stored.i)];
                break;
            }
        }
        writer.value(leaf, value);
    }
    return writer.ok() ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

size_t Settings::describe(char* out, size_t capacity) const {
    static constexpr std::string_view more = "# more settings than fit\n";
    if (capacity <= more.size()) {
        if (capacity)
            out[0] = '\0';
        return 0;
    }
    // Room for the last line and the NUL stays free until the end.
    const size_t limit = capacity - more.size() - 1;
    size_t size = 0;
    bool full = false;
    const auto put = [&](std::string_view text) {
        if (full || text.size() > limit - size) {
            full = true;
            return;
        }
        std::memcpy(out + size, text.data(), text.size());
        size += text.size();
    };
    const auto put_string = [&](std::string_view text) {
        put("\"");
        for (const char c : text) {
            const auto u = static_cast<unsigned char>(c);
            if (c == '"' || c == '\\') {
                const char escaped[2] = {'\\', c};
                put({escaped, 2});
            } else if (u < 0x20 || u == 0x7f) {
                static constexpr char hex[] = "0123456789ABCDEF";
                const char escaped[6] = {'\\', 'u', '0', '0', hex[u >> 4], hex[u & 15]};
                put({escaped, 6});
            } else {
                put({&c, 1});
            }
        }
        put("\"");
    };
    slots_.for_each([&](uint32_t, const Slot& slot) {
        if (full || !slot.registered())
            return;
        const size_t start = size;
        char text[32];
        put(slot.key);
        put(" = ");
        switch (slot.type) {
        case SL_SETTING_BOOL: put(slot.current.i ? "true" : "false"); break;
        case SL_SETTING_INT:
            put({text, static_cast<size_t>(std::to_chars(text, text + sizeof text, slot.current.i).ptr - text)});
            break;
        case SL_SETTING_FLOAT: put({text, toml::format_real(slot.current.f, text)}); break;
        case SL_SETTING_STRING: put_string(slot.current.s); break;
        case SL_SETTING_CHOICE: put_string(slot.choices[static_cast<size_t>(slot.current.i)]); break;
        }
        put(slot.has_override ? " # override\n" : "\n");
        if (full)
            size = start;
    });
    if (full) {
        std::memcpy(out + size, more.data(), more.size());
        size += more.size();
    }
    out[size] = '\0';
    return size;
}

} // namespace sonar
