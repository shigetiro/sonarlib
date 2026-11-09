// sl-replay's script reader and recording builder (script.hpp).
#include "script.hpp"

#include "input/profile.hpp"
#include "input/replay.hpp"
#include "input/stream.hpp"

#include <cstdio>
#include <string_view>

namespace sonar::replay_script {
namespace {

using input::Event;
using input::ProfileDesc;

constexpr std::string_view usage = "usage: sl-replay build SCRIPT RECORDING\n"
                                   "\n"
                                   "Builds an input recording, SLIR version 1, from SCRIPT: a text file of a\n"
                                   "controller's connections, presses and moves, each at a retrace (platform.md,\n"
                                   "Replay scripts). Exits 0 when RECORDING is written, 1 when the script is\n"
                                   "refused or a file cannot be read or written, 2 on wrong arguments.\n";

// ticks times retraces-per-tick stays below it.
constexpr uint64_t retrace_limit = uint64_t{1} << 32;

bool read_text(const std::string& path, std::string& out) {
    std::FILE* file = std::fopen(path.c_str(), "rb");
    if (!file)
        return false;
    char buffer[65536];
    size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof buffer, file)) > 0)
        out.append(buffer, got);
    const bool ok = std::ferror(file) == 0;
    std::fclose(file);
    return ok;
}

bool write_bytes(const std::string& path, const std::vector<uint8_t>& bytes) {
    std::FILE* file = std::fopen(path.c_str(), "wb");
    if (!file)
        return false;
    const bool written = std::fwrite(bytes.data(), 1, bytes.size(), file) == bytes.size();
    const bool closed = std::fclose(file) == 0;
    if (written && closed)
        return true;
    std::remove(path.c_str());
    return false;
}

// A line's words, without its comment. Words are separated by spaces or tabs; a CR before the line's end is
// part of the end.
std::vector<std::string_view> words(std::string_view line) {
    const size_t hash = line.find('#');
    if (hash != std::string_view::npos)
        line = line.substr(0, hash);
    else if (!line.empty() && line.back() == '\r')
        line.remove_suffix(1);
    std::vector<std::string_view> out;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
            ++i;
        const size_t start = i;
        while (i < line.size() && line[i] != ' ' && line[i] != '\t')
            ++i;
        if (i > start)
            out.push_back(line.substr(start, i - start));
    }
    return out;
}

// A decimal count: digits only, no sign. False for anything else and for values past uint64.
bool parse_count(std::string_view word, uint64_t& out) {
    if (word.empty())
        return false;
    uint64_t v = 0;
    for (const char c : word) {
        if (c < '0' || c > '9')
            return false;
        const uint64_t digit = static_cast<uint64_t>(c - '0');
        if (v > (UINT64_MAX - digit) / 10)
            return false;
        v = v * 10 + digit;
    }
    out = v;
    return true;
}

// A decimal value with an optional '-'. Values past int64 are not numbers.
bool parse_value(std::string_view word, int64_t& out) {
    const bool negative = !word.empty() && word.front() == '-';
    uint64_t magnitude = 0;
    if (!parse_count(negative ? word.substr(1) : word, magnitude) || magnitude > uint64_t{INT64_MAX})
        return false;
    out = negative ? -static_cast<int64_t>(magnitude) : static_cast<int64_t>(magnitude);
    return true;
}

std::string quote(std::string_view word) { return "'" + std::string(word) + "'"; }

bool same_lowercase(const char* name, std::string_view word) {
    size_t i = 0;
    for (; name[i] != '\0'; ++i) {
        const char c = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] - 'A' + 'a') : name[i];
        if (i >= word.size() || word[i] != c)
            return false;
    }
    return i == word.size();
}

const ProfileDesc* profile_named(std::string_view word) {
    for (uint32_t id = 1; id < 256; ++id) {
        const ProfileDesc* p = input::find_profile(id);
        if (p && same_lowercase(p->name, word))
            return p;
    }
    return nullptr;
}

// The range of an axis's values, from the stick or trigger that fills it.
void axis_range(const ProfileDesc& p, uint8_t axis, int32_t& min, int32_t& max) {
    min = max = 0;
    for (uint32_t s = 0; s < p.stick_count; ++s)
        if (p.sticks[s].axis_x == axis || p.sticks[s].axis_y == axis) {
            min = p.sticks[s].value_min;
            max = p.sticks[s].value_max;
        }
    for (uint32_t t = 0; t < p.trigger_count; ++t)
        if (p.triggers[t].axis == axis)
            max = p.triggers[t].max;
}

// The recording's bytes as RecordWriter hands them over.
int append(void* user, const void* data, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(data);
    static_cast<std::vector<uint8_t>*>(user)->insert(static_cast<std::vector<uint8_t>*>(user)->end(), bytes,
                                                     bytes + size);
    return 1;
}

class Builder {
  public:
    Builder(Recording& out, Refusal& refusal) : out_(out), refusal_(refusal) {}

    bool line(uint32_t number, const std::vector<std::string_view>& w) {
        line_ = number;
        const char first = w[0][0];
        return first >= '0' && first <= '9' ? timed(w) : directive(w);
    }

    // Writes the retraces after the last line's and END.
    bool finish(uint32_t last_line) {
        line_ = last_line;
        if (!start())
            return false;
        advance_to(last_retrace_);
        close(last_retrace_);
        if (!writer_.finish())
            return fail("the recording cannot be built");
        out_.ticks = ticks_;
        out_.retraces = ticks_ * retraces_per_tick_;
        return true;
    }

  private:
    // A port's state as the recording leaves it, and the holds running on it.
    struct Port {
        bool connected = false;
        uint64_t buttons = 0;
        int32_t axes[SL_INPUT_MAX_AXES] = {};
        uint64_t held_buttons = 0;
        uint32_t held_axes = 0;
    };
    // A button to release or an axis to return to 0 at the end retrace.
    struct Hold {
        uint64_t end;
        uint8_t port;
        uint8_t kind;
        uint8_t index;
    };

    bool fail(std::string reason) {
        refusal_.line = line_;
        refusal_.reason = std::move(reason);
        return false;
    }

    bool directive(const std::vector<std::string_view>& w) {
        const std::string_view name = w[0];
        bool* seen = nullptr;
        if (name == "ticks")
            seen = &seen_ticks_;
        else if (name == "retraces-per-tick")
            seen = &seen_retraces_;
        else if (name == "ports")
            seen = &seen_ports_;
        else if (name == "profile")
            seen = &seen_profile_;
        else
            return fail("unknown directive " + quote(name));
        if (started_)
            return fail(quote(name) + " after the first timed line");
        if (*seen)
            return fail(quote(name) + " given twice");
        if (w.size() != 2)
            return fail(quote(name) + " takes one value");
        *seen = true;
        if (name == "profile") {
            profile_ = profile_named(w[1]);
            return profile_ ? true : fail("unknown profile " + quote(w[1]));
        }
        uint64_t v = 0;
        if (!parse_count(w[1], v))
            return fail(quote(w[1]) + " is not a number");
        if (name == "ports") {
            if (v < 1 || v > SL_INPUT_MAX_PORTS)
                return fail("ports " + std::string(w[1]) + " is not 1 to " + std::to_string(SL_INPUT_MAX_PORTS));
            port_count_ = static_cast<uint32_t>(v);
            return true;
        }
        if (v == 0)
            return fail(std::string(name) + " is 0");
        (name == "ticks" ? ticks_ : retraces_per_tick_) = v;
        if (ticks_ >= retrace_limit || retraces_per_tick_ >= retrace_limit ||
            ticks_ * retraces_per_tick_ >= retrace_limit)
            return fail("ticks times retraces-per-tick is 2^32 or more");
        return true;
    }

    // Starts the recording once the directives are done: every port at rest and disconnected in the profile.
    bool start() {
        if (started_)
            return true;
        if (!seen_ticks_)
            return fail("no 'ticks' directive");
        started_ = true;
        last_retrace_ = ticks_ * retraces_per_tick_ - 1;
        uint8_t profiles[SL_INPUT_MAX_PORTS] = {};
        for (uint32_t p = 0; p < port_count_; ++p)
            profiles[p] = static_cast<uint8_t>(profile_->id);
        input::View view;
        view.reset(port_count_, profiles);
        if (!writer_.init())
            return fail("out of memory");
        writer_.start({&append, &out_.bytes}, port_count_, view, view, 0);
        return true;
    }

    bool timed(const std::vector<std::string_view>& w) {
        if (!start())
            return false;
        uint64_t retrace = 0, port = 0;
        if (!parse_count(w[0], retrace))
            return fail(quote(w[0]) + " is not a number");
        if (w.size() < 3)
            return fail("a timed line is <retrace> <port> <action>");
        if (!parse_count(w[1], port))
            return fail(quote(w[1]) + " is not a number");
        if (port >= port_count_)
            return fail("port " + std::string(w[1]) + " is not below the port count, " + std::to_string(port_count_));
        if (retrace < previous_)
            return fail("retrace " + std::string(w[0]) + " comes before the line before's, " +
                        std::to_string(previous_));
        if (retrace > last_retrace_)
            return fail("retrace " + std::string(w[0]) + " is past the last, " + std::to_string(last_retrace_));
        previous_ = retrace;
        advance_to(retrace);

        const auto p = static_cast<uint8_t>(port);
        const std::string_view action = w[2];
        if (action == "connect" || action == "disconnect")
            return connection(w, p, action == "connect");
        if (action == "press" || action == "move")
            return hold(w, p, action == "press");
        return fail("unknown action " + quote(action));
    }

    bool connection(const std::vector<std::string_view>& w, uint8_t p, bool connect) {
        if (w.size() != 3)
            return fail(quote(w[2]) + " takes nothing after it");
        if (ports_[p].connected == connect)
            return fail("port " + std::to_string(p) + (connect ? " is connected" : " is disconnected"));
        uint64_t until = 0;
        bool held = false;
        for (const Hold& h : holds_)
            if (h.port == p) {
                held = true;
                until = h.end > until ? h.end : until;
            }
        if (held)
            return fail("a hold on port " + std::to_string(p) + " runs until retrace " + std::to_string(until));
        // Always a change: the port goes to rest, connected or not, and nothing holds it away from rest.
        Port& port = ports_[p];
        port = Port{};
        port.connected = connect;
        Event e;
        e.port = p;
        e.kind = input::event_connection;
        e.index = connect ? 1 : 0;
        e.value = static_cast<int32_t>(profile_->id);
        writer_.event(e);
        ++out_.events;
        return true;
    }

    // press <button>... <hold>, or move <axis>=<value>... <hold>.
    bool hold(const std::vector<std::string_view>& w, uint8_t p, bool press) {
        if (w.size() < 5)
            return fail(press ? "a press is press <button>... <hold>" : "a move is move <axis>=<value>... <hold>");
        uint64_t length = 0;
        if (!parse_count(w.back(), length))
            return fail(quote(w.back()) + " is not a number");
        if (length < 1)
            return fail("hold " + std::string(w.back()) + " is below 1");
        if (length > last_retrace_ - previous_)
            return fail("the hold ends past the last retrace, " + std::to_string(last_retrace_));
        Port& port = ports_[p];
        if (!port.connected)
            return fail("port " + std::to_string(p) + " is disconnected");
        const uint64_t end = previous_ + length;
        for (size_t i = 3; i + 1 < w.size(); ++i) {
            if (press) {
                uint8_t bit = 0;
                if (!button(w[i], bit))
                    return fail("unknown button " + quote(w[i]));
                if (port.held_buttons & (uint64_t{1} << bit))
                    return fail("button " + quote(w[i]) + " is held");
                port.held_buttons |= uint64_t{1} << bit;
                holds_.push_back({end, p, input::event_button, bit});
                emit(p, input::event_button, bit, 1);
                continue;
            }
            const size_t eq = w[i].find('=');
            const std::string_view name = w[i].substr(0, eq);
            uint8_t axis = 0;
            if (!axis_named(name, axis))
                return fail("unknown axis " + quote(name));
            if (eq == std::string_view::npos)
                return fail("axis " + quote(name) + " has no =<value>");
            int64_t value = 0;
            const std::string_view text = w[i].substr(eq + 1);
            if (!parse_value(text, value))
                return fail(quote(text) + " is not a number");
            int32_t min = 0, max = 0;
            axis_range(*profile_, axis, min, max);
            if (value < min || value > max)
                return fail("value " + std::string(text) + " is outside " + std::string(name) + "'s range, " +
                            std::to_string(min) + " to " + std::to_string(max));
            if (port.held_axes & (1u << axis))
                return fail("axis " + quote(name) + " is held");
            port.held_axes |= 1u << axis;
            holds_.push_back({end, p, input::event_axis, axis});
            emit(p, input::event_axis, axis, static_cast<int32_t>(value));
        }
        return true;
    }

    bool button(std::string_view name, uint8_t& bit) const {
        for (uint32_t i = 0; i < profile_->button_name_count; ++i)
            if (name == profile_->button_names[i].name) {
                bit = profile_->button_names[i].bit;
                return true;
            }
        return false;
    }

    bool axis_named(std::string_view name, uint8_t& axis) const {
        for (uint8_t i = 0; i < profile_->axis_count; ++i)
            if (name == profile_->axis_names[i]) {
                axis = i;
                return true;
            }
        return false;
    }

    // Writes an event to the open retrace, unless it changes nothing.
    void emit(uint8_t p, uint8_t kind, uint8_t index, int32_t value) {
        Port& port = ports_[p];
        if (kind == input::event_button) {
            const uint64_t bit = uint64_t{1} << index;
            if (((port.buttons & bit) != 0) == (value != 0))
                return;
            port.buttons ^= bit;
        } else {
            if (port.axes[index] == value)
                return;
            port.axes[index] = value;
        }
        Event e;
        e.port = p;
        e.kind = kind;
        e.index = index;
        e.value = value;
        writer_.event(e);
        ++out_.events;
    }

    // Closes every retrace before `retrace` and opens it, ending the holds that end there first.
    void advance_to(uint64_t retrace) {
        while (open_ < retrace) {
            close(open_);
            ++open_;
            end_holds(open_);
        }
    }

    // The ends of the holds at the open retrace, in the order of the lines that began them.
    void end_holds(uint64_t retrace) {
        size_t kept = 0;
        for (size_t i = 0; i < holds_.size(); ++i) {
            const Hold h = holds_[i];
            if (h.end != retrace) {
                holds_[kept++] = h;
                continue;
            }
            Port& port = ports_[h.port];
            if (h.kind == input::event_button)
                port.held_buttons &= ~(uint64_t{1} << h.index);
            else
                port.held_axes &= ~(1u << h.index);
            emit(h.port, h.kind, h.index, 0);
        }
        holds_.resize(kept);
    }

    // A retrace's markers, after its events: the tick's when the retrace begins one, then its own.
    void close(uint64_t retrace) {
        if (retrace % retraces_per_tick_ == 0)
            writer_.marker(input::tag_tick, out_.events);
        writer_.marker(input::tag_retrace, out_.events);
    }

    Recording& out_;
    Refusal& refusal_;
    uint32_t line_ = 0;
    bool seen_ticks_ = false, seen_retraces_ = false, seen_ports_ = false, seen_profile_ = false;
    uint64_t ticks_ = 0;
    uint64_t retraces_per_tick_ = 1;
    uint32_t port_count_ = 4;
    const ProfileDesc* profile_ = input::find_profile(SL_INPUT_PROFILE_GAMECUBE);
    bool started_ = false;
    uint64_t last_retrace_ = 0;
    uint64_t previous_ = 0; // the last timed line's retrace
    uint64_t open_ = 0;     // the retrace taking events, from the start
    Port ports_[SL_INPUT_MAX_PORTS];
    std::vector<Hold> holds_;
    input::RecordWriter writer_;
};

} // namespace

bool build(const std::string& script, Recording& out, Refusal& refusal) {
    out = Recording{};
    Builder builder(out, refusal);
    uint32_t number = 0;
    size_t at = 0;
    while (at < script.size()) {
        size_t end = script.find('\n', at);
        if (end == std::string::npos)
            end = script.size();
        ++number;
        const std::vector<std::string_view> w = words(std::string_view(script).substr(at, end - at));
        at = end + 1;
        if (!w.empty() && !builder.line(number, w))
            return false;
    }
    return builder.finish(number > 0 ? number : 1);
}

int run(int argc, const char* const* argv, std::string& out, std::string& err) {
    if (argc != 3 || std::string_view(argv[0]) != "build") {
        err += usage;
        return 2;
    }
    const std::string script_path = argv[1];
    const std::string recording_path = argv[2];
    std::string text;
    if (!read_text(script_path, text)) {
        err += "sl-replay: " + script_path + ": cannot be read\n";
        return 1;
    }
    Recording recording;
    Refusal refusal;
    if (!build(text, recording, refusal)) {
        err += script_path + ":" + std::to_string(refusal.line) + ": " + refusal.reason + "\n";
        return 1;
    }
    if (!write_bytes(recording_path, recording.bytes)) {
        err += "sl-replay: " + recording_path + ": cannot be written\n";
        return 1;
    }
    out += "sl-replay: " + recording_path + ": " + std::to_string(recording.ticks) + " ticks, " +
           std::to_string(recording.retraces) + " retraces, " + std::to_string(recording.events) + " events\n";
    return 0;
}

} // namespace sonar::replay_script
