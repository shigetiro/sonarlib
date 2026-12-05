// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/layout.hpp"

#include "input/bindings.hpp"
#include "input/names.hpp"

#include <charconv>

namespace sonar::input {
namespace {

constexpr const char* direction_names[] = {"up", "down", "left", "right"};
constexpr std::string_view toggle_suffix = ",toggle";

// A control's name, at most 31 characters.
struct ControlName {
    char text[32] = {};
    size_t size = 0;
    std::string_view view() const { return {text, size}; }
    void put(std::string_view s) {
        for (char c : s)
            if (size + 1 < sizeof text)
                text[size++] = c;
    }
};

// A stick's name: its X axis's name without "-x".
std::string_view stick_name(const ProfileDesc& profile, uint32_t n) {
    std::string_view name = profile.axis_names[profile.sticks[n].axis_x];
    if (name.size() > 2 && name.substr(name.size() - 2) == "-x")
        name.remove_suffix(2);
    return name;
}

// The profile's name for a control; false when the profile has no such control.
bool control_name(const ProfileDesc& profile, uint16_t control, ControlName& out) {
    const uint32_t n = control & 0xffu;
    switch (control & 0xff00u) {
    case 0x000:
        for (uint32_t i = 0; i < profile.button_name_count; ++i)
            if (profile.button_names[i].bit == control) {
                out.put(profile.button_names[i].name);
                return true;
            }
        return false;
    case 0x100:
        if (n >= profile.stick_count)
            return false;
        out.put(stick_name(profile, n));
        return true;
    case 0x200:
        if ((n >> 2) >= profile.stick_count)
            return false;
        out.put(stick_name(profile, n >> 2));
        out.put("-");
        out.put(direction_names[n & 3u]);
        return true;
    case 0x300:
        if (n >= profile.trigger_count)
            return false;
        out.put(profile.axis_names[profile.triggers[n].axis]);
        return true;
    default: return false;
    }
}

// The control a name stands for.
bool find_control(const ProfileDesc& profile, std::string_view name, uint16_t& control) {
    auto match = [&](uint16_t candidate) {
        ControlName text;
        if (!control_name(profile, candidate, text) || text.view() != name)
            return false;
        control = candidate;
        return true;
    };
    for (uint32_t i = 0; i < profile.button_name_count; ++i)
        if (match(SL_INPUT_CONTROL_BUTTON(profile.button_names[i].bit)))
            return true;
    for (uint32_t s = 0; s < profile.stick_count; ++s) {
        if (match(SL_INPUT_CONTROL_STICK(s)))
            return true;
        for (uint32_t d = 0; d < 4; ++d)
            if (match(SL_INPUT_CONTROL_STICK_DIR(s, d)))
                return true;
    }
    for (uint32_t t = 0; t < profile.trigger_count; ++t)
        if (match(SL_INPUT_CONTROL_TRIGGER(t)))
            return true;
    return false;
}

bool number(std::string_view text, uint16_t& value) {
    const char* end = text.data() + text.size();
    const auto [ptr, ec] = std::from_chars(text.data(), end, value);
    return !text.empty() && ec == std::errc{} && ptr == end;
}

// One source from text such as "pad:south" or "axis:-left-y".
bool parse_source(std::string_view text, sl_input_source& source) {
    source = {};
    const size_t colon = text.find(':');
    if (colon == std::string_view::npos)
        return false;
    const std::string_view kind = text.substr(0, colon);
    std::string_view name = text.substr(colon + 1);
    if (kind == "pad") {
        source.kind = SL_INPUT_SOURCE_GAMEPAD_BUTTON;
        return gamepad_button_code(name, source.code) || number(name, source.code);
    }
    if (kind == "axis") {
        source.kind = SL_INPUT_SOURCE_GAMEPAD_AXIS;
        if (!name.empty() && name.front() == '-') {
            source.direction = -1;
            name.remove_prefix(1);
        }
        return gamepad_axis_code(name, source.code) || number(name, source.code);
    }
    if (kind == "key") {
        source.kind = SL_INPUT_SOURCE_KEY;
        return key_code(name, source.code) || number(name, source.code);
    }
    if (kind == "mouse") {
        source.kind = SL_INPUT_SOURCE_MOUSE_BUTTON;
        return number(name, source.code);
    }
    return false;
}

const char* parse_binding(const ProfileDesc& profile, std::string_view word, sl_input_binding& binding) {
    binding = {};
    if (word.size() > toggle_suffix.size() && word.substr(word.size() - toggle_suffix.size()) == toggle_suffix) {
        binding.flags = SL_INPUT_BINDING_TOGGLE;
        word.remove_suffix(toggle_suffix.size());
    }
    const size_t equals = word.find('=');
    if (equals == std::string_view::npos)
        return "a binding has no '='";
    if (!find_control(profile, word.substr(0, equals), binding.control))
        return "unknown control";
    std::string_view sources = word.substr(equals + 1);
    for (uint32_t i = 0;; ++i) {
        const size_t plus = sources.find('+');
        if (i == SL_INPUT_MAX_COMBO)
            return "too many sources";
        if (!parse_source(sources.substr(0, plus), binding.sources[i]))
            return "unknown source";
        if (plus == std::string_view::npos)
            break;
        sources.remove_prefix(plus + 1);
    }
    return binding_valid(profile, binding) ? nullptr : "the profile cannot use this binding";
}

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }

// Text into a buffer that may be too small, counting all of it.
class Writer {
  public:
    Writer(char* out, size_t capacity) : out_(out), capacity_(capacity) {}
    void put(std::string_view s) {
        for (char c : s) {
            if (size_ + 1 < capacity_)
                out_[size_] = c;
            ++size_;
        }
    }
    void put_number(uint32_t value) {
        char text[12];
        const auto [end, ec] = std::to_chars(text, text + sizeof text, value);
        put({text, static_cast<size_t>(end - text)});
    }
    size_t finish() {
        if (capacity_ > 0)
            out_[size_ < capacity_ ? size_ : capacity_ - 1] = '\0';
        return size_;
    }

  private:
    char* out_;
    size_t capacity_;
    size_t size_ = 0;
};

void put_source(Writer& w, const sl_input_source& source) {
    const char* name = nullptr;
    switch (source.kind) {
    case SL_INPUT_SOURCE_GAMEPAD_BUTTON:
        w.put("pad:");
        name = gamepad_button_name(source.code);
        break;
    case SL_INPUT_SOURCE_GAMEPAD_AXIS:
        w.put(source.direction < 0 ? "axis:-" : "axis:");
        name = gamepad_axis_name(source.code);
        break;
    case SL_INPUT_SOURCE_KEY:
        w.put("key:");
        name = key_name(source.code);
        break;
    default: w.put("mouse:"); break;
    }
    if (name)
        w.put(name);
    else
        w.put_number(source.code);
}

} // namespace

size_t format_bindings(const ProfileDesc& profile, const sl_input_binding* bindings, uint32_t count, char* out,
                       size_t capacity) noexcept {
    Writer w(out, capacity);
    bool first = true;
    for (uint32_t b = 0; b < count; ++b) {
        const sl_input_binding& binding = bindings[b];
        ControlName control;
        if (!binding_valid(profile, binding) || !control_name(profile, binding.control, control))
            continue;
        if (!first)
            w.put(" ");
        first = false;
        w.put(control.view());
        w.put("=");
        bool any = false;
        for (const sl_input_source& source : binding.sources) {
            if (source.kind == SL_INPUT_SOURCE_NONE)
                continue;
            if (any)
                w.put("+");
            any = true;
            put_source(w, source);
        }
        if (binding.flags & SL_INPUT_BINDING_TOGGLE)
            w.put(toggle_suffix);
    }
    return w.finish();
}

const char* parse_bindings(const ProfileDesc& profile, std::string_view text, sl_input_binding* out, uint32_t capacity,
                           uint32_t& count, size_t& error_at) noexcept {
    count = 0;
    size_t at = 0;
    while (at < text.size()) {
        if (space(text[at])) {
            ++at;
            continue;
        }
        size_t end = at;
        while (end < text.size() && !space(text[end]))
            ++end;
        error_at = at;
        if (count == capacity)
            return "too many bindings";
        if (const char* why = parse_binding(profile, text.substr(at, end - at), out[count]))
            return why;
        ++count;
        at = end;
    }
    return nullptr;
}

} // namespace sonar::input
