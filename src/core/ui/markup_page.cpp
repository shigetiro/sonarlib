// SPDX-License-Identifier: GPL-3.0-or-later
// A port's markup page and its writer (ui/markup_page.hpp).
#include "ui/markup_page.hpp"

#include "ui/layout.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>

namespace sonar::ui {
namespace {

// The tags the stylesheet displays.
constexpr const char* tags[] = {"div", "p",     "h1", "h2", "h3", "span",  "em",
                                "b",   "table", "tr", "td", "th", "thead", "tbody"};

// Markup's own limit on what is open (pages.hpp's Markup::open_).
constexpr uint32_t max_markup_depth = 16;

[[gnu::format(printf, 2, 3)]] void fail(sl_ui_writer& w, const char* format, ...) {
    if (w.fault[0])
        return;
    va_list args;
    va_start(args, format);
    std::vsnprintf(w.fault, sizeof w.fault, format, args);
    va_end(args);
    if (!w.fault[0])
        std::snprintf(w.fault, sizeof w.fault, "a fault");
}

// The writer, when it may be written to now.
sl_ui_writer* usable(sl_ui_writer* w) { return w && w->active && !w->fault[0] && !w->markup->failed() ? w : nullptr; }

bool tag_allowed(const char* tag) {
    if (!tag)
        return false;
    for (const char* t : tags)
        if (std::strcmp(t, tag) == 0)
            return true;
    return false;
}

// Checks the port's id and takes it for this frame. False, with the fault, for a bad or repeated one.
bool take_id(sl_ui_writer& w, const char* id) {
    const size_t length = std::strlen(id);
    bool ok = length > 0 && length <= SL_UI_WRITER_ID_MAX_LEN;
    for (size_t i = 0; ok && i < length; ++i) {
        const char c = id[i];
        ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_';
    }
    if (!ok) {
        fail(w, "the id \"%.48s\" is not letters, digits, '-' and '_', at most %d bytes", id, SL_UI_WRITER_ID_MAX_LEN);
        return false;
    }
    for (const sl_ui_writer::Id& used : w.ids)
        if (std::strcmp(used.id, id) == 0) {
            fail(w, "the id \"%s\" is written twice", id);
            return false;
        }
    sl_ui_writer::Id* taken = w.ids.emplace_back();
    if (!taken) {
        fail(w, "out of memory");
        return false;
    }
    std::memcpy(taken->id, id, length + 1);
    return true;
}

// The element id the port's id is written as; "" for none.
void element_id(char (&out)[SL_UI_WRITER_ID_MAX_LEN + 6], const char* id) {
    if (id)
        std::snprintf(out, sizeof out, "port-%s", id);
    else
        out[0] = '\0';
}

bool push(sl_ui_writer& w, uint8_t kind, uint32_t markup_levels) {
    if (w.depth == sizeof w.stack || w.markup_depth + markup_levels > max_markup_depth) {
        fail(w, "elements nested more than %u deep", max_markup_depth);
        return false;
    }
    w.stack[w.depth++] = kind;
    w.markup_depth += markup_levels;
    return true;
}

// A row of the port's own: its stop, with the label written. False when it could not be.
bool control_row(sl_ui_writer& w, const char* id, const char* label, StopKind kind, const char* value) {
    if (!id) {
        fail(w, "a control without an id");
        return false;
    }
    if (!take_id(w, id))
        return false;
    PortControl* control = w.state->controls.emplace_back();
    if (!control) {
        fail(w, "out of memory");
        return false;
    }
    std::snprintf(control->id, sizeof control->id, "%s", id);
    control->kind = kind;
    std::snprintf(control->value, sizeof control->value, "%s", value ? value : "");
    char row[SL_UI_WRITER_ID_MAX_LEN + 6];
    element_id(row, id);
    Stop stop{};
    if (kind == StopKind::field) {
        char field[sizeof Stop::value];
        std::snprintf(field, sizeof field, "pf-%s", id);
        stop = action_stop(kind, "", field);
    } else {
        stop = action_stop(kind, "port", id);
    }
    w.markup->stop("div", row, w.first ? "row first" : "row", stop);
    w.first = false;
    w.markup->raw("<div class=\"lbl\"><div class=\"dot\"></div><span class=\"name\">");
    w.markup->text(label ? label : "");
    w.markup->raw("</span></div><div class=\"ctl\">");
    return true;
}

} // namespace

bool write_markup_page(sl_ui_writer& w, Markup& markup, Snapshot& snapshot, const SettingRules& rules,
                       MarkupPageState& state, void (*write)(void* user, sl_ui_writer* writer), void* user) {
    w.markup = &markup;
    w.snapshot = &snapshot;
    w.rules = &rules;
    w.state = &state;
    w.first = true;
    w.depth = 0;
    w.markup_depth = 0;
    w.in_leaf = false;
    w.ids.clear();
    w.fault[0] = '\0';
    state.controls.clear();
    state.settings.clear();
    w.active = true;
    write(user, &w);
    w.active = false;
    if (!w.fault[0] && w.depth != 0)
        fail(w, "%u element%s left open", w.depth, w.depth == 1 ? "" : "s");
    if (!w.fault[0] && markup.failed())
        fail(w, "more than the page's buffers hold");
    return !w.fault[0];
}

const PortControl* find_control(const MarkupPageState& state, const char* id) {
    if (id)
        for (const PortControl& control : state.controls)
            if (std::strcmp(control.id, id) == 0)
                return &control;
    return nullptr;
}

} // namespace sonar::ui

using namespace sonar::ui;

extern "C" {

void sl_ui_write_open(sl_ui_writer* writer, const char* tag, const char* id, const char* cls) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w)
        return;
    if (!tag_allowed(tag)) {
        fail(*w, "the tag \"%.24s\" is not one the sheet shows", tag ? tag : "(null)");
        return;
    }
    if ((id && !take_id(*w, id)) || !push(*w, 0, 1))
        return;
    char element[SL_UI_WRITER_ID_MAX_LEN + 6];
    element_id(element, id);
    w->markup->open(tag, element, cls);
}

void sl_ui_write_close(sl_ui_writer* writer) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w)
        return;
    if (w->depth == 0 || w->stack[w->depth - 1] != 0) {
        fail(*w, w->depth == 0 ? "a close with nothing open" : "a close where a section's end belongs");
        return;
    }
    --w->depth;
    --w->markup_depth;
    w->markup->close();
}

void sl_ui_write_leaf(sl_ui_writer* writer, const char* tag, const char* id, const char* cls) {
    sl_ui_writer* w = usable(writer);
    if (!w)
        return;
    if (!tag_allowed(tag)) {
        fail(*w, "the tag \"%.24s\" is not one the sheet shows", tag ? tag : "(null)");
        return;
    }
    if (id && !take_id(*w, id))
        return;
    char element[SL_UI_WRITER_ID_MAX_LEN + 6];
    element_id(element, id);
    w->markup->leaf(tag, element, cls);
    w->in_leaf = true;
}

void sl_ui_write_text(sl_ui_writer* writer, const char* text) {
    sl_ui_writer* w = usable(writer);
    if (!w || !text)
        return;
    if (!w->in_leaf) {
        fail(*w, "text outside a leaf");
        return;
    }
    w->markup->text(text);
}

void sl_ui_write_markup(sl_ui_writer* writer, const char* rml) {
    sl_ui_writer* w = usable(writer);
    if (!w || !rml)
        return;
    if (!w->in_leaf) {
        fail(*w, "markup outside a leaf");
        return;
    }
    w->markup->raw(rml);
}

void sl_ui_write_section(sl_ui_writer* writer, const char* title) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w || !push(*w, 1, 2))
        return;
    w->markup->open("div", nullptr, "section");
    if (title && title[0]) {
        w->markup->leaf("h2", nullptr, nullptr);
        w->markup->text(title);
    }
    w->markup->open("div", nullptr, "rows");
    w->first = true;
}

void sl_ui_write_section_close(sl_ui_writer* writer) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w)
        return;
    if (w->depth == 0 || w->stack[w->depth - 1] != 1) {
        fail(*w, w->depth == 0 ? "a section's end with no section open" : "a section's end where a close belongs");
        return;
    }
    --w->depth;
    w->markup_depth -= 2;
    w->markup->close();
    w->markup->close();
    w->first = true;
}

void sl_ui_write_setting(sl_ui_writer* writer, const char* key) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w || !key)
        return;
    const sl_setting setting = sl_settings_find(key);
    if (!setting.id)
        return;
    // A key written twice on the page: each row its own id.
    uint32_t repeat = 0;
    for (const sl_setting& s : w->state->settings)
        repeat += s.id == setting.id;
    char row[sizeof Stop::id];
    if (repeat)
        std::snprintf(row, sizeof row, "s%u-%u", setting.id, repeat);
    else
        std::snprintf(row, sizeof row, "s%u", setting.id);
    if (!write_setting(*w->markup, setting, row, w->first, *w->snapshot, *w->rules))
        return;
    w->first = false;
    if (!w->state->settings.push_back(setting))
        fail(*w, "out of memory");
}

void sl_ui_write_button(sl_ui_writer* writer, const char* id, const char* label, const char* value) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w)
        return;
    if (value && std::strlen(value) > SL_UI_WRITER_VALUE_MAX_LEN) {
        fail(*w, "the value of \"%.40s\" is longer than %d bytes", id ? id : "", SL_UI_WRITER_VALUE_MAX_LEN);
        return;
    }
    if (!control_row(*w, id, label, StopKind::button, value))
        return;
    if (value && value[0]) {
        w->markup->raw("<span class=\"btn small\">");
        w->markup->text(value);
        w->markup->raw("</span></div>");
    } else {
        w->markup->format("<span class=\"btn small\"><span class=\"icon\">%s</span></span></div>", icon::chevron_right);
    }
}

void sl_ui_write_toggle(sl_ui_writer* writer, const char* id, const char* label, int on) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w || !control_row(*w, id, label, StopKind::toggle, on ? "0" : "1"))
        return;
    w->markup->raw(on ? "<div class=\"switch on\"><div class=\"knob\"></div></div></div>"
                      : "<div class=\"switch\"><div class=\"knob\"></div></div></div>");
}

void sl_ui_write_field(sl_ui_writer* writer, const char* id, const char* label, const char* text) {
    sl_ui_writer* w = usable(writer);
    if (w)
        w->in_leaf = false;
    if (!w)
        return;
    if (text && std::strlen(text) > SL_UI_WRITER_TEXT_MAX_LEN) {
        fail(*w, "the text of \"%.40s\" is longer than %d bytes", id ? id : "", SL_UI_WRITER_TEXT_MAX_LEN);
        return;
    }
    if (!control_row(*w, id, label, StopKind::field, nullptr))
        return;
    w->markup->format("<input type=\"text\" class=\"field\" id=\"pf-%s\" data-field=\"port:%s\" value=\"", id, id);
    w->markup->text(text ? text : "");
    w->markup->raw("\"/></div>");
}

} // extern "C"
