// SPDX-License-Identifier: GPL-3.0-or-later
// Settings' rows, their controls, details and the snapshot Undo goes back to (ui/pages.hpp).
#include "runtime/settings.hpp"
#include "ui/layout.hpp"
#include "ui/pages.hpp"

#include <cctype>
#include <cerrno>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace sonar::ui {
namespace {

// Ranges a slider covers; wider ones get a number field, since a slider could not reach each value.
constexpr int64_t max_int_slider_range = 100000;
constexpr double max_float_slider_range = 1e9;
// A choice is a segmented control with at most this many choices whose labels add up to at most this length.
constexpr uint32_t max_segments = 4;
constexpr size_t max_segment_text = 26;

bool int_slider(const sl_setting_info& info) {
    return info.min_int > INT64_MIN && info.max_int < INT64_MAX && info.max_int - info.min_int <= max_int_slider_range;
}

bool float_slider(const sl_setting_info& info) {
    return std::isfinite(info.min_float) && std::isfinite(info.max_float) &&
           info.max_float - info.min_float <= max_float_slider_range;
}

bool visible_info(sl_setting setting, sl_setting_info& info) {
    return setting.id && sl_settings_get_info(setting, &info) == SL_OK && !(info.flags & SL_SETTING_HIDDEN);
}

bool segmented(sl_setting setting, const sl_setting_info& info) {
    if (info.choice_count == 0 || info.choice_count > max_segments)
        return false;
    size_t length = 0;
    char label[SL_SETTINGS_KEY_SIZE * 2];
    for (uint32_t i = 0; i < info.choice_count; ++i) {
        choice_text(label, sizeof label, setting, i);
        length += std::strlen(label);
    }
    return length <= max_segment_text;
}

// The sheet's way with a choice's name: the first letter in capitals and '_' as a space.
void name_label(char* out, size_t capacity, const char* name) {
    if (!capacity)
        return;
    std::snprintf(out, capacity, "%s", name ? name : "");
    for (char* c = out; *c; ++c)
        if (*c == '_')
            *c = ' ';
    out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
}

// A float as "%.3f" without its trailing zeros.
void float_text(char* out, size_t capacity, double value) {
    std::snprintf(out, capacity, "%.3f", value);
    char* end = out + std::strlen(out);
    if (std::strchr(out, '.')) {
        while (end > out && end[-1] == '0')
            *--end = '\0';
        if (end > out && end[-1] == '.')
            *--end = '\0';
    }
    if (std::strcmp(out, "-0") == 0)
        std::snprintf(out, capacity, "0");
}

// An INT's or FLOAT's value as the sheet shows it: its zero's label for 0, else the number and its unit. `plain`
// gives the number alone, for a field whose text is edited.
void number_text(char* out, size_t capacity, sl_setting setting, bool is_int, int64_t i, double f, bool plain) {
    const bool zero = is_int ? i == 0 : f == 0.0;
    const char* zero_label = plain ? nullptr : sl_settings_get_zero_label(setting);
    if (zero && zero_label && zero_label[0]) {
        std::snprintf(out, capacity, "%s", zero_label);
        return;
    }
    char number[64];
    if (is_int)
        std::snprintf(number, sizeof number, "%" PRId64, i);
    else
        float_text(number, sizeof number, f);
    const char* unit = plain ? nullptr : sl_settings_get_unit(setting);
    std::snprintf(out, capacity, "%s%s", number, unit ? unit : "");
}

// The setting's target as its row shows it.
void value_text(char* out, size_t capacity, sl_setting setting, const sl_setting_info& info, bool plain = false) {
    switch (info.type) {
    case SL_SETTING_BOOL: std::snprintf(out, capacity, "%s", info.target_int ? "On" : "Off"); break;
    case SL_SETTING_INT:
    case SL_SETTING_FLOAT:
        number_text(out, capacity, setting, info.type == SL_SETTING_INT, info.target_int, info.target_float, plain);
        break;
    case SL_SETTING_CHOICE: choice_text(out, capacity, setting, static_cast<uint32_t>(info.target_int)); break;
    case SL_SETTING_STRING:
        if (sl_settings_get_string(setting, out, capacity, nullptr) != SL_OK && capacity)
            out[0] = '\0';
        break;
    }
}

template <typename T>
T clamp(T value, T low, T high) {
    return value < low ? low : value > high ? high : value;
}

void write_control(Markup& m, sl_setting setting, const sl_setting_info& info, const char* row) {
    char value[512];
    switch (info.type) {
    case SL_SETTING_BOOL:
        m.format("<div class=\"switch%s\" id=\"sw-%s\" data-act=\"toggle\" data-v=\"%s\"><div class=\"knob\"></div>"
                 "</div>",
                 info.target_int && !info.unavailable ? " on" : "", row, row);
        return;
    case SL_SETTING_CHOICE:
        if (segmented(setting, info)) {
            m.raw("<div class=\"seg\">");
            for (uint32_t i = 0; i < info.choice_count; ++i) {
                choice_text(value, sizeof value, setting, i);
                m.format("<div class=\"opt%s%s\" id=\"seg-%s-%u\" data-act=\"choice\" data-v=\"%s:%u\">",
                         static_cast<int64_t>(i) == info.target_int ? " on" : "",
                         sl_settings_get_choice_note(setting, i) ? " unavailable" : "", row, i, row, i);
                m.text(value);
                m.raw("</div>");
            }
            m.raw("</div>");
        } else {
            value_text(value, sizeof value, setting, info);
            m.format("<div class=\"select\" id=\"sel-%s\" data-act=\"open\" data-v=\"%s\"><span class=\"value\">", row,
                     row);
            m.text(value);
            m.format("</span><span class=\"icon\">%s</span></div>", icon::chevron_down);
        }
        return;
    case SL_SETTING_INT:
    case SL_SETTING_FLOAT: {
        const bool is_int = info.type == SL_SETTING_INT;
        if (is_int ? int_slider(info) : float_slider(info)) {
            const double low = is_int ? static_cast<double>(info.min_int) : info.min_float;
            const double high = is_int ? static_cast<double>(info.max_int) : info.max_float;
            const double at = is_int ? static_cast<double>(info.target_int) : info.target_float;
            const double fraction = high > low ? clamp((at - low) / (high - low), 0.0, 1.0) : 0.0;
            value_text(value, sizeof value, setting, info);
            m.format("<div class=\"slider\"><div class=\"track\" id=\"tr-%s\" data-act=\"slide\" data-v=\"%s\">"
                     "<div class=\"rail\"></div><div class=\"fill\" style=\"width: %.2f%%;\"></div>"
                     "<div class=\"thumb\" style=\"left: %.2f%%;\"></div></div><span class=\"val\">",
                     row, row, fraction * 100.0, fraction * 100.0);
            m.text(value);
            m.raw("</span></div>");
            return;
        }
        [[fallthrough]];
    }
    case SL_SETTING_STRING:
        value_text(value, sizeof value, setting, info, true);
        m.format("<input type=\"text\" class=\"field%s\" id=\"in-%s\" data-field=\"set:%u\" value=\"",
                 info.type == SL_SETTING_STRING ? "" : " num", row, setting.id);
        m.text(value);
        m.raw("\"/>");
        return;
    }
}

} // namespace

// ---- Markup's text ----

bool append_escaped(String& out, std::string_view text) {
    size_t start = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        const char* entity = nullptr;
        switch (text[i]) {
        case '&': entity = "&amp;"; break;
        case '<': entity = "&lt;"; break;
        case '>': entity = "&gt;"; break;
        case '"': entity = "&quot;"; break;
        default: continue;
        }
        if (!out.append(text.substr(start, i - start)) || !out.append(entity))
            return false;
        start = i + 1;
    }
    return out.append(text.substr(start));
}

Stop setting_stop(uint32_t setting) {
    Stop stop{};
    stop.kind = StopKind::setting;
    stop.setting = setting;
    return stop;
}

Stop action_stop(StopKind kind, const char* act, const char* value) {
    Stop stop{};
    stop.kind = kind;
    std::snprintf(stop.act, sizeof stop.act, "%s", act ? act : "");
    std::snprintf(stop.value, sizeof stop.value, "%s", value ? value : "");
    return stop;
}

// ---- The port's rules ----

sl_result SettingRules::set(const sl_ui_setting_rule& rule) {
    constexpr uint32_t known = SL_UI_SETTING_HIDDEN | SL_UI_SETTING_LOCKED;
    if (!rule.key || !rule.key[0] || std::strlen(rule.key) >= SL_SETTINGS_KEY_SIZE || (rule.flags & ~known) ||
        rule.flags == known || (rule.note && (!rule.note[0] || std::strlen(rule.note) >= SL_UI_NOTE_SIZE)))
        return SL_ERROR_INVALID_ARGUMENT;
    Rule* at = nullptr;
    for (size_t i = 0; i < rules_.size(); ++i)
        if (std::strcmp(rules_[i].key, rule.key) == 0) {
            if (rule.flags == 0) {
                rules_.erase(i);
                ++generation_;
                return SL_OK;
            }
            at = &rules_[i];
        }
    if (rule.flags == 0)
        return SL_OK;
    String note;
    if (!note.assign(rule.note ? rule.note : "Set by this port"))
        return SL_ERROR_OUT_OF_MEMORY;
    if (!at) {
        if (rules_.size() == SL_UI_MAX_SETTING_RULES)
            return SL_ERROR_BUSY;
        at = rules_.emplace_back();
        if (!at)
            return SL_ERROR_OUT_OF_MEMORY;
        std::snprintf(at->key, sizeof at->key, "%s", rule.key);
        at->setting = sl_settings_find(rule.key).id;
    }
    at->flags = rule.flags;
    at->note = std::move(note);
    ++generation_;
    return SL_OK;
}

void SettingRules::refresh() {
    const uint32_t count = sl_settings_count();
    if (count == seen_)
        return;
    seen_ = count;
    for (Rule& rule : rules_)
        if (!rule.setting)
            rule.setting = sl_settings_find(rule.key).id;
}

void SettingRules::clear() {
    rules_.reset();
    ++generation_;
}

const SettingRules::Rule* SettingRules::find(uint32_t setting) const {
    if (setting)
        for (const Rule& rule : rules_)
            if (rule.setting == setting)
                return &rule;
    return nullptr;
}

uint32_t SettingRules::flags(sl_setting setting) const {
    const Rule* rule = find(setting.id);
    return rule ? rule->flags : 0;
}

const char* SettingRules::note(sl_setting setting) const {
    const Rule* rule = find(setting.id);
    return rule && (rule->flags & SL_UI_SETTING_LOCKED) ? rule->note.c_str() : nullptr;
}

bool setting_shown(sl_setting setting, const SettingRules& rules) {
    sl_setting_info info;
    return visible_info(setting, info) && !rules.hidden(setting);
}

bool setting_fixed(sl_setting setting, const SettingRules& rules) {
    sl_setting_info info;
    return rules.locked(setting) || (sl_settings_get_info(setting, &info) == SL_OK && info.unavailable);
}

// ---- The snapshot ----

void Snapshot::take() {
    entries_.clear();
    const uint32_t count = sl_settings_count();
    (void)entries_.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        const sl_setting setting = sl_settings_at(i);
        sl_setting_info info;
        if (visible_info(setting, info))
            (void)keep(setting, info);
    }
}

Snapshot::Entry* Snapshot::find(uint32_t id) {
    for (Entry& entry : entries_)
        if (entry.id == id)
            return &entry;
    return nullptr;
}

bool Snapshot::keep(sl_setting setting, const sl_setting_info& info) {
    Entry* entry = entries_.emplace_back();
    if (!entry)
        return false;
    entry->id = setting.id;
    entry->type = info.type;
    entry->i = info.target_int;
    entry->f = info.target_float;
    if (info.type == SL_SETTING_STRING) {
        if (sl_settings_get_string(setting, text_, sizeof text_, nullptr) != SL_OK)
            text_[0] = '\0';
        if (!entry->s.assign(text_)) {
            entries_.pop_back();
            return false;
        }
    }
    return true;
}

bool Snapshot::differs(Entry& entry) {
    sl_setting_info info;
    if (sl_settings_get_info(sl_setting{entry.id}, &info) != SL_OK)
        return false;
    switch (entry.type) {
    case SL_SETTING_FLOAT: return info.target_float != entry.f;
    case SL_SETTING_STRING:
        if (sl_settings_get_string(sl_setting{entry.id}, text_, sizeof text_, nullptr) != SL_OK)
            text_[0] = '\0';
        return entry.s.view() != std::string_view(text_);
    default: return info.target_int != entry.i;
    }
}

bool Snapshot::changed(sl_setting setting) {
    if (Entry* entry = find(setting.id))
        return differs(*entry);
    sl_setting_info info;
    if (sl_settings_get_info(setting, &info) == SL_OK)
        (void)keep(setting, info);
    return false;
}

uint32_t Snapshot::changed_count(const SettingRules& rules) {
    uint32_t count = 0;
    for (Entry& entry : entries_)
        count += rules.flags(sl_setting{entry.id}) == 0 && !setting_fixed(sl_setting{entry.id}, rules) && differs(entry)
                     ? 1u
                     : 0u;
    return count;
}

void Snapshot::undo(const SettingRules& rules) {
    for (Entry& entry : entries_) {
        const sl_setting setting{entry.id};
        if (setting_fixed(setting, rules) || !differs(entry))
            continue;
        switch (entry.type) {
        case SL_SETTING_BOOL: (void)sl_settings_set_bool(setting, entry.i ? 1 : 0); break;
        case SL_SETTING_INT: (void)sl_settings_set_int(setting, entry.i); break;
        case SL_SETTING_FLOAT: (void)sl_settings_set_float(setting, entry.f); break;
        case SL_SETTING_CHOICE: (void)sl_settings_set_choice(setting, static_cast<uint32_t>(entry.i)); break;
        case SL_SETTING_STRING: (void)sl_settings_set_string(setting, entry.s.c_str()); break;
        }
    }
}

// ---- Rows ----

bool write_setting(Markup& m, sl_setting setting, const char* row, bool first, Snapshot& snapshot,
                   const SettingRules& rules) {
    sl_setting_info info;
    if (!visible_info(setting, info) || rules.hidden(setting))
        return false;
    const bool dirty = snapshot.changed(setting);
    const bool locked = rules.locked(setting);
    char cls[32];
    std::snprintf(cls, sizeof cls, "row%s%s%s", first ? " first" : "", dirty ? " dirty" : "",
                  locked || info.unavailable ? " locked" : "");
    m.stop("div", row, cls, setting_stop(setting.id));
    m.raw("<div class=\"lbl\"><div class=\"dot\"></div><span class=\"name\">");
    m.text(info.label[0] ? info.label : info.key);
    m.raw("</span>");
    // The setting, or the choice it is set to (sl_settings_set_choice_available), which this system cannot honor.
    if (info.unavailable) {
        const bool wip = info.unavailable_note && std::strncmp(info.unavailable_note, "Experimental WIP", 16) == 0;
        m.raw(wip ? "<span class=\"tag locked\">EXPERIMENTAL WIP</span>"
                  : "<span class=\"tag locked\">NOT AVAILABLE</span>");
    } else if (info.type == SL_SETTING_CHOICE &&
               sl_settings_get_choice_note(setting, static_cast<uint32_t>(info.target_int))) {
        m.raw("<span class=\"tag locked\">NOT AVAILABLE</span>");
    }
    if (locked)
        m.raw("<span class=\"tag locked\">SET BY PORT</span>");
    if (info.apply == SL_SETTING_APPLY_TICK)
        m.raw("<span class=\"tag\">SIM</span>");
    if (info.pending) {
        char target[512];
        value_text(target, sizeof target, setting, info);
        m.raw("<span class=\"pending\">");
        m.text(target);
        m.raw(" pending</span>");
    }
    if (info.overridden)
        m.raw("<span class=\"note\">command line</span>");
    m.raw("</div><div class=\"ctl\">");
    write_control(m, setting, info, row);
    m.raw("</div>");
    return true;
}

bool setting_notice(char* out, size_t capacity, sl_setting setting) {
    sl_setting_info info;
    if (!capacity || !visible_info(setting, info))
        return false;
    const char* label = info.label[0] ? info.label : info.key;
    const char* tick = info.apply == SL_SETTING_APPLY_TICK ? ", at the next tick" : "";
    if (info.type == SL_SETTING_BOOL) {
        std::snprintf(out, capacity, "%s %s%s", label, info.target_int ? "on" : "off", tick);
    } else {
        char value[128];
        value_text(value, sizeof value, setting, info);
        std::snprintf(out, capacity, "%s: %s%s", label, value, tick);
    }
    return true;
}

void setting_toggle(sl_setting setting) {
    sl_setting_info info;
    if (visible_info(setting, info) && info.type == SL_SETTING_BOOL)
        (void)sl_settings_set_bool(setting, info.target_int ? 0 : 1);
}

void setting_step(sl_setting setting, int direction) {
    sl_setting_info info;
    if (!visible_info(setting, info) || direction == 0)
        return;
    switch (info.type) {
    case SL_SETTING_BOOL: (void)sl_settings_set_bool(setting, info.target_int ? 0 : 1); break;
    case SL_SETTING_CHOICE: {
        if (info.choice_count == 0)
            return;
        const int64_t step = direction > 0 ? 1 : -1;
        for (int64_t at = info.target_int + step; at >= 0 && at < static_cast<int64_t>(info.choice_count); at += step) {
            if (!sl_settings_get_choice_note(setting, static_cast<uint32_t>(at))) {
                (void)sl_settings_set_choice(setting, static_cast<uint32_t>(at));
                break;
            }
        }
        break;
    }
    case SL_SETTING_INT: {
        const int64_t at = direction > 0 ? (info.target_int < info.max_int ? info.target_int + 1 : info.max_int)
                                         : (info.target_int > info.min_int ? info.target_int - 1 : info.min_int);
        if (at != info.target_int)
            (void)sl_settings_set_int(setting, at);
        break;
    }
    case SL_SETTING_FLOAT: {
        if (!float_slider(info))
            return;
        const double step = (info.max_float - info.min_float) / 100.0;
        const double at = clamp(info.target_float + (direction > 0 ? step : -step), info.min_float, info.max_float);
        if (at != info.target_float)
            (void)sl_settings_set_float(setting, at);
        break;
    }
    case SL_SETTING_STRING: break;
    }
}

void setting_slide(sl_setting setting, float fraction) {
    sl_setting_info info;
    if (!visible_info(setting, info))
        return;
    const double f = clamp(static_cast<double>(fraction), 0.0, 1.0);
    if (info.type == SL_SETTING_INT && int_slider(info)) {
        const int64_t at =
            info.min_int + static_cast<int64_t>(std::llround(f * static_cast<double>(info.max_int - info.min_int)));
        if (at != info.target_int)
            (void)sl_settings_set_int(setting, clamp(at, info.min_int, info.max_int));
    } else if (info.type == SL_SETTING_FLOAT && float_slider(info)) {
        const double at = clamp(info.min_float + f * (info.max_float - info.min_float), info.min_float, info.max_float);
        if (at != info.target_float)
            (void)sl_settings_set_float(setting, at);
    }
}

bool setting_commit(sl_setting setting, const char* text) {
    sl_setting_info info;
    if (!visible_info(setting, info) || !text)
        return false;
    char* end = nullptr;
    switch (info.type) {
    case SL_SETTING_INT: {
        errno = 0;
        const long long value = std::strtoll(text, &end, 10);
        while (end && std::isspace(static_cast<unsigned char>(*end)))
            ++end;
        if (end == text || !end || *end || errno == ERANGE)
            return false;
        return sl_settings_set_int(setting, clamp<int64_t>(value, info.min_int, info.max_int)) == SL_OK;
    }
    case SL_SETTING_FLOAT: {
        const double value = std::strtod(text, &end);
        while (end && std::isspace(static_cast<unsigned char>(*end)))
            ++end;
        if (end == text || !end || *end || !std::isfinite(value))
            return false;
        return sl_settings_set_float(setting, clamp(value, info.min_float, info.max_float)) == SL_OK;
    }
    case SL_SETTING_STRING: return sl_settings_set_string(setting, text) == SL_OK;
    default: return false;
    }
}

uint32_t setting_choice_count(sl_setting setting) {
    sl_setting_info info;
    return visible_info(setting, info) && info.type == SL_SETTING_CHOICE ? info.choice_count : 0;
}

void choice_text(char* out, size_t capacity, sl_setting setting, uint32_t index) {
    const char* label = sl_settings_get_choice_label(setting, index);
    if (label && capacity)
        std::snprintf(out, capacity, "%s", label);
    else
        name_label(out, capacity, sl_settings_get_choice_name(setting, index));
}

const char* cost_class(sl_setting_cost cost) {
    switch (cost) {
    case SL_SETTING_COST_FREE: return "cost-free";
    case SL_SETTING_COST_LIGHT: return "cost-light";
    case SL_SETTING_COST_MODERATE: return "cost-moderate";
    case SL_SETTING_COST_HEAVY: return "cost-heavy";
    case SL_SETTING_COST_SAVES: return "cost-saves";
    default: return nullptr;
    }
}

const char* cost_word(sl_setting_cost cost) {
    switch (cost) {
    case SL_SETTING_COST_FREE: return "Free";
    case SL_SETTING_COST_LIGHT: return "Light";
    case SL_SETTING_COST_MODERATE: return "Moderate";
    case SL_SETTING_COST_HEAVY: return "Heavy";
    case SL_SETTING_COST_SAVES: return "Saves GPU time";
    default: return nullptr;
    }
}

bool setting_is_select(sl_setting setting) {
    sl_setting_info info;
    return visible_info(setting, info) && info.type == SL_SETTING_CHOICE && !segmented(setting, info);
}

bool setting_is_field(sl_setting setting) {
    sl_setting_info info;
    if (!visible_info(setting, info))
        return false;
    switch (info.type) {
    case SL_SETTING_STRING: return true;
    case SL_SETTING_INT: return !int_slider(info);
    case SL_SETTING_FLOAT: return !float_slider(info);
    default: return false;
    }
}

namespace {

// A fact for each choice this system cannot honor: the choice and its note.
bool choice_notes(String& out, sl_setting setting, const sl_setting_info& info) {
    if (info.type != SL_SETTING_CHOICE)
        return true;
    char label[SL_SETTINGS_KEY_SIZE * 2];
    char head[128];
    for (uint32_t i = 0; i < info.choice_count; ++i) {
        const char* why = sl_settings_get_choice_note(setting, i);
        if (!why)
            continue;
        choice_text(label, sizeof label, setting, i);
        std::snprintf(head, sizeof head,
                      "<div class=\"fact\" id=\"detail-unavailable-%u\"><div class=\"k\">Not available</div>"
                      "<div class=\"v\">",
                      i);
        if (!out.append(head) || !append_escaped(out, label) || !out.append(": ") || !append_escaped(out, why) ||
            !out.append("</div></div>"))
            return false;
    }
    return true;
}

} // namespace

bool write_details(String& out, sl_setting setting, const SettingRules& rules) {
    out.clear();
    sl_setting_info info;
    if (!visible_info(setting, info) || rules.hidden(setting))
        return true;
    const char* note = rules.note(setting);
    const char* applies = info.apply == SL_SETTING_APPLY_TICK    ? "At the next tick, recorded in replays"
                          : info.apply == SL_SETTING_APPLY_FRAME ? "At the next frame"
                                                                 : "Now";
    char fallback[256];
    int64_t default_i = 0;
    double default_f = 0.0;
    switch (info.type) {
    case SL_SETTING_CHOICE:
    case SL_SETTING_INT:
    case SL_SETTING_FLOAT:
        (void)settings_default_number(setting, default_i, default_f);
        if (info.type == SL_SETTING_CHOICE)
            choice_text(fallback, sizeof fallback, setting, static_cast<uint32_t>(default_i));
        else
            number_text(fallback, sizeof fallback, setting, info.type == SL_SETTING_INT, default_i, default_f, false);
        break;
    default: (void)settings_default_text(setting, fallback, sizeof fallback); break;
    }
    // Its cost: a choice's current choice's, a number's at the top of its range, a switch's when on.
    const sl_setting_cost cost =
        sl_settings_get_cost(setting, info.type == SL_SETTING_CHOICE ? static_cast<uint32_t>(info.target_int) : 0);
    const char* cost_cls = cost_class(cost);
    char cost_text[64] = "";
    if (cost_cls) {
        const bool number = info.type == SL_SETTING_INT || info.type == SL_SETTING_FLOAT;
        const bool saves = cost == SL_SETTING_COST_SAVES;
        const char* word = cost_word(cost);
        if (number && !saves)
            std::snprintf(cost_text, sizeof cost_text, "Up to %c%s", std::tolower(static_cast<unsigned char>(word[0])),
                          word + 1);
        else
            std::snprintf(cost_text, sizeof cost_text, "%s%s", word, info.type == SL_SETTING_BOOL ? " when on" : "");
    }
    bool ok = out.append("<h3>") && append_escaped(out, info.label[0] ? info.label : info.key) &&
              out.append("</h3><div id=\"detail-key\">") && append_escaped(out, info.key) && out.append("</div>");
    if (ok && info.help[0])
        ok = out.append("<div id=\"detail-help\">") && append_escaped(out, info.help) && out.append("</div>");
    return ok &&
           out.append("<div class=\"facts\"><div class=\"fact\"><div class=\"k\">Applies</div><div class=\"v\">") &&
           out.append(applies) && out.append("</div></div>") &&
           (!cost_cls ||
            (out.append("<div class=\"fact\" id=\"detail-cost\"><div class=\"k\">GPU cost</div><div class=\"v\">"
                        "<span id=\"detail-cost-dot\" class=\"cost ") &&
             out.append(cost_cls) && out.append("\"></span>") && out.append(cost_text) &&
             out.append("</div></div>"))) &&
           out.append("<div class=\"fact\"><div class=\"k\">Default</div><div class=\"v\">") &&
           append_escaped(out, fallback) && out.append("</div></div>") &&
           (!info.unavailable ||
            (out.append("<div class=\"fact\" id=\"detail-unavailable\"><div class=\"k\">Not available</div>"
                        "<div class=\"v\">") &&
             append_escaped(out, info.unavailable_note) && out.append("</div></div>"))) &&
           choice_notes(out, setting, info) &&
           (!note || (out.append("<div class=\"fact\" id=\"detail-port\"><div class=\"k\">Port</div>"
                                 "<div class=\"v\">") &&
                      append_escaped(out, note) && out.append("</div></div>"))) &&
           out.append("</div>");
}

// ---- Other ----

bool list_other(Vector<OtherSetting>& out, const SettingRules& rules) {
    out.clear();
    const uint32_t count = sl_settings_count();
    // Each setting with its group, the key's second part, in order of registration.
    for (uint32_t i = 0; i < count; ++i) {
        const sl_setting setting = sl_settings_at(i);
        sl_setting_info info;
        if (!visible_info(setting, info) || rules.hidden(setting) || std::strncmp(info.key, "sonar.", 6) != 0 ||
            layout_has_key(info.key))
            continue;
        const char* segment = info.key + 6;
        const char* dot = std::strchr(segment, '.');
        const size_t length = dot ? static_cast<size_t>(dot - segment) : std::strlen(segment);
        OtherSetting* entry = out.emplace_back();
        if (!entry)
            return false;
        entry->setting = setting;
        std::snprintf(entry->section, sizeof entry->section, "%.*s", static_cast<int>(length), segment);
    }
    // The groups in order of their first setting, each keeping its order: an insertion sort by the group's first
    // place.
    const auto first_of = [&](size_t index) {
        for (size_t j = 0; j < index; ++j)
            if (std::strcmp(out[j].section, out[index].section) == 0)
                return j;
        return index;
    };
    Vector<size_t> rank;
    if (!rank.resize(out.size()))
        return false;
    for (size_t i = 0; i < out.size(); ++i)
        rank[i] = first_of(i) == i ? i : rank[first_of(i)];
    for (size_t i = 1; i < out.size(); ++i) {
        for (size_t j = i; j > 0 && rank[j - 1] > rank[j]; --j) {
            const OtherSetting held = out[j - 1];
            out[j - 1] = out[j];
            out[j] = held;
            const size_t r = rank[j - 1];
            rank[j - 1] = rank[j];
            rank[j] = r;
        }
    }
    // A section's title on its first setting, capitalized.
    for (size_t i = out.size(); i-- > 0;) {
        if (i > 0 && std::strcmp(out[i - 1].section, out[i].section) == 0)
            out[i].section[0] = '\0';
        else
            out[i].section[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[i].section[0])));
    }
    return true;
}

} // namespace sonar::ui
