// SPDX-License-Identifier: GPL-3.0-or-later
// The input module's state and logic (input.hpp). The C API over the library's instance is input_api.cpp.
#include "input/input.hpp"

#include "input/presets.hpp"
#include "input/profile.hpp"
#include "input/synthetic_backend.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/time.h>

#include <cmath>
#include <cstring>
#include <utility>

namespace sonar::input {

namespace {

constexpr uint32_t default_port_count = 4;
#if defined(SL_PLATFORM_CONSOLE)
constexpr uint32_t default_event_capacity = 512;
#else
constexpr uint32_t default_event_capacity = 4096;
#endif
constexpr uint32_t max_event_capacity = 1u << 20;
constexpr uint8_t port_none = SL_INPUT_PORT_NONE;

bool valid_float_range(float lo, float hi, float v) { return v >= lo && v <= hi; }

// Copies a device's name, cut at the last whole UTF-8 character that fits, and terminated; empty for NULL.
void copy_name(char (&out)[SL_INPUT_DEVICE_NAME_SIZE], const char* in) {
    size_t size = in ? std::strlen(in) : 0;
    if (size >= sizeof out) {
        size = sizeof out - 1;
        while (size > 0 && (static_cast<unsigned char>(in[size]) & 0xC0) == 0x80)
            --size;
    }
    if (size)
        std::memcpy(out, in, size);
    out[size] = '\0';
}

} // namespace

// ---- Lifetime ---------------------------------------------------------------------------------------------------

Input::~Input() {
    if (SyntheticBackend* backend = script_backend_.exchange(nullptr, std::memory_order_acq_rel))
        mem_delete(backend);
}

sl_result Input::init(const sl_input_desc* desc) {
    if (port_count_ != 0)
        return SL_ERROR_ALREADY_INITIALIZED;
    const sl_input_desc d = desc ? *desc : sl_input_desc{};
    const uint32_t port_count = d.port_count ? d.port_count : default_port_count;
    const uint32_t capacity = d.event_capacity ? d.event_capacity : default_event_capacity;
    // Read as an integer: a C caller may store any value in the enum field, which C++ may not load as the enum.
    uint32_t requested_profile;
    static_assert(sizeof d.profile == sizeof requested_profile);
    std::memcpy(&requested_profile, &d.profile, sizeof requested_profile);
    const uint32_t profile_id =
        requested_profile ? requested_profile : static_cast<uint32_t>(SL_INPUT_PROFILE_GAMECUBE);
    const ProfileDesc* profile = find_profile(profile_id);
    if (port_count > SL_INPUT_MAX_PORTS || capacity > max_event_capacity || !profile ||
        (d.keyboard_port != SL_INPUT_PORT_NONE && d.keyboard_port >= port_count))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!queue_.init(capacity) || !staging_.init(queue_.capacity()) || !recorder_.init())
        return SL_ERROR_OUT_OF_MEMORY;

    port_count_ = port_count;
    if (d.backend)
        backend_ = *d.backend;
    keyboard_port_ = static_cast<uint8_t>(d.keyboard_port);
    uint8_t profiles[SL_INPUT_MAX_PORTS] = {};
    for (uint32_t p = 0; p < port_count; ++p) {
        MainPort& port = ports_[p];
        port.settings.reset(profile);
        port.profile = static_cast<uint8_t>(profile_id);
        port.current = port.sent = PortState::rest(false, port.profile);
        profiles[p] = port.profile;
    }
    tick_view_.reset(port_count, profiles);
    retrace_view_.reset(port_count, profiles);
    return SL_OK;
}

// ---- Main side: internals ---------------------------------------------------------------------------------------

bool Input::push(MainPort& port, uint8_t port_index, uint64_t time, EventKind kind, uint8_t index, int32_t value) {
    if (time < sent_time_)
        time = sent_time_;
    Event e;
    e.time_ns = time;
    e.value = value;
    e.port = port_index;
    e.kind = kind;
    e.index = index;
    if (!queue_.try_push(e)) {
        if (!port.pending) {
            port.pending = true;
            port.pending_time = time;
        }
        any_pending_ = true;
        return false;
    }
    sent_time_ = time;
    return true;
}

// Sends the difference between what the game side has and the port's state.
void Input::send(uint8_t p, uint64_t time) {
    MainPort& port = ports_[p];
    PortState& sent = port.sent;
    const PortState& now = port.current;
    if (sent.connected != now.connected || sent.profile != now.profile) {
        if (!push(port, p, time, event_connection, now.connected, now.profile))
            return;
        sent = PortState::rest(now.connected != 0, now.profile);
    }
    for (uint64_t diff = sent.buttons ^ now.buttons; diff != 0; diff &= diff - 1) {
        uint8_t bit = 0;
        while (!((diff >> bit) & 1u))
            ++bit;
        const uint64_t mask = uint64_t{1} << bit;
        if (!push(port, p, time, event_button, bit, (now.buttons & mask) ? 1 : 0))
            return;
        sent.buttons ^= mask;
    }
    for (uint8_t a = 0; a < now.axis_count; ++a) {
        if (sent.axes[a] == now.axes[a])
            continue;
        if (!push(port, p, time, event_axis, a, now.axes[a]))
            return;
        sent.axes[a] = now.axes[a];
    }
    port.pending = false;
}

// Retries ports that the full queue held back, oldest changes first.
void Input::send_pending() {
    if (!any_pending_)
        return;
    any_pending_ = false;
    for (uint8_t p = 0; p < port_count_; ++p) {
        if (!ports_[p].pending)
            continue;
        ports_[p].pending = false;
        send(p, ports_[p].pending_time);
    }
}

// Recomputes a port's profile state from its devices' cached contributions and sends the difference.
void Input::refresh(uint8_t p, uint64_t time) {
    MainPort& port = ports_[p];
    Contribution all;
    devices_.for_each([&](uint32_t, Device& d) {
        if (d.port == p)
            combine(all, d.contribution);
    });
    const bool connected = port.devices > 0 && port.settings.profile != nullptr;
    port.current = PortState::rest(connected, port.profile);
    if (connected)
        resolve(port.settings, all, port.current.buttons, port.current.axes);
    send(p, time);
}

bool Input::uses_type_defaults(const Device& d, uint8_t p) const {
#if defined(SL_PLATFORM_CONSOLE)
    (void)d;
    (void)p;
    return false;
#else
    if (!d.platform_device || !settings_bound_ || script_loaded() ||
        (d.kind != SL_INPUT_DEVICE_GAMEPAD && d.kind != SL_INPUT_DEVICE_KEYBOARD))
        return false;
    const MainPort& port = ports_[p];
    return d.own_profile == SL_INPUT_PROFILE_NONE && !port.custom_bindings && port.profile == SL_INPUT_PROFILE_GAMECUBE;
#endif
}

const sl_input_binding* Input::bindings_of(const Device& d, uint8_t p, uint32_t& count) const {
    const MainPort& port = ports_[p];
    if (d.own_profile != SL_INPUT_PROFILE_NONE && d.own_profile == port.profile) {
        count = d.own_count;
        return d.own;
    }
    if (uses_type_defaults(d, p)) {
        const sl_input_controller_type effective =
            d.override_type != SL_INPUT_CONTROLLER_UNKNOWN ? d.override_type : d.detected_type;
        if (const sl_input_binding* span =
                default_bindings_for_type_span(static_cast<sl_input_profile>(port.profile), effective, d.kind, count))
            return span;
    }
    count = port.settings.binding_count;
    return port.settings.bindings;
}

void Input::evaluate_device(Device& d) {
    if (d.port == port_none)
        return;
    uint32_t count = 0;
    const sl_input_binding* bindings = bindings_of(d, d.port, count);
    evaluate(ports_[d.port].settings, bindings, count, d.kind, d.raw, d.toggles, d.contribution);
}

// Re-evaluates every device on the port, after its settings changed.
void Input::reevaluate_port(uint8_t p, bool reset) {
    devices_.for_each([&](uint32_t, Device& d) {
        if (d.port != p)
            return;
        if (reset) {
            uint32_t count = 0;
            const sl_input_binding* bindings = bindings_of(d, p, count);
            reset_toggles(bindings, count, d.kind, d.raw, d.toggles);
        }
        evaluate_device(d);
    });
}

void Input::attach(Device& d, uint8_t p) {
    d.port = p;
    if (p == port_none)
        return;
    MainPort& port = ports_[p];
    ++port.devices;
    if (d.kind == SL_INPUT_DEVICE_GAMEPAD)
        ++port.gamepads;
    uint32_t count = 0;
    const sl_input_binding* bindings = bindings_of(d, p, count);
    reset_toggles(bindings, count, d.kind, d.raw, d.toggles);
    evaluate_device(d);
}

void Input::detach(Device& d) {
    if (d.port == port_none)
        return;
    MainPort& port = ports_[d.port];
    --port.devices;
    if (d.kind == SL_INPUT_DEVICE_GAMEPAD)
        --port.gamepads;
    d.port = port_none;
    d.contribution = Contribution{};
    d.toggles = ToggleState{};
}

uint8_t Input::choose_port(sl_input_device_kind kind, uint64_t persistent_id) const {
    const bool press = seating_ == SL_INPUT_SEATING_PRESS;
    if (kind != SL_INPUT_DEVICE_GAMEPAD)
        return press && keyboard_port_ != port_none ? keyboard_seat() : keyboard_port_;
    if (persistent_id != 0)
        for (uint8_t p = 0; p < port_count_; ++p)
            if (ports_[p].waiting_for == persistent_id && ports_[p].gamepads == 0)
                return p;
    if (press)
        return port_none;
    for (uint8_t p = 0; p < port_count_; ++p)
        if (ports_[p].gamepads == 0 && ports_[p].waiting_for == 0)
            return p;
    for (uint8_t p = 0; p < port_count_; ++p)
        if (ports_[p].gamepads == 0)
            return p;
    return port_none;
}

uint8_t Input::keyboard_seat() const {
    // The earliest added keyboard or mouse with a port has it.
    uint8_t seat = port_none;
    uint64_t order = UINT64_MAX;
    devices_.for_each([&](uint32_t, const Device& d) {
        if (d.kind != SL_INPUT_DEVICE_GAMEPAD && d.port != port_none && d.order < order) {
            seat = d.port;
            order = d.order;
        }
    });
    return seat;
}

uint8_t Input::free_seat() const {
    for (uint8_t p = 0; p < port_count_; ++p)
        if (ports_[p].devices == 0 && ports_[p].waiting_for == 0)
            return p;
    for (uint8_t p = 0; p < port_count_; ++p)
        if (ports_[p].devices == 0)
            return p;
    return port_none;
}

// Nobody plays yet: no port has a device or waits for one that left.
bool Input::nobody_seated() const {
    for (uint8_t p = 0; p < port_count_; ++p)
        if (ports_[p].devices != 0 || ports_[p].waiting_for != 0)
            return false;
    return true;
}

// One of the bindings the device would use on port p reads the source.
bool Input::reads(const Device& d, uint8_t p, uint8_t kind, uint16_t code) const {
    uint32_t count = 0;
    const sl_input_binding* bindings = bindings_of(d, p, count);
    for (uint32_t b = 0; b < count; ++b)
        for (const sl_input_source& source : bindings[b].sources)
            if (source.kind == kind && source.code == code)
                return true;
    return false;
}

// A press seats a device without a port: the caller evaluates it and refreshes its port.
void Input::claim(Device& d) {
    const bool gamepad = d.kind == SL_INPUT_DEVICE_GAMEPAD;
    if (!gamepad && keyboard_port_ == port_none)
        return;
    const uint8_t p = free_seat();
    if (p == port_none)
        return;
    ports_[p].waiting_for = 0;
    attach(d, p);
    if (!gamepad)
        devices_.for_each([&](uint32_t, Device& other) {
            if (other.kind != SL_INPUT_DEVICE_GAMEPAD && other.port == port_none)
                attach(other, p);
        });
}

// ---- Main side: the backend -------------------------------------------------------------------------------------

sl_input_device Input::device_add(const sl_input_device_desc* desc, uint64_t time_ns) {
    if (!desc || desc->kind < SL_INPUT_DEVICE_GAMEPAD || desc->kind > SL_INPUT_DEVICE_MOUSE)
        return sl_input_device{0};
    send_pending();
    const uint32_t id = devices_.create();
    Device* d = devices_.get(id);
    if (!d)
        return sl_input_device{0};
    d->kind = desc->kind;
    d->caps = desc->caps;
    d->backend_id = desc->backend_id;
    d->persistent_id = desc->persistent_id;
    d->order = ++added_;
    copy_name(d->name, desc->name);
    copy_name(d->product, desc->product);
    if (desc->kind == SL_INPUT_DEVICE_GAMEPAD) {
        const uint32_t raw_type = static_cast<uint32_t>(desc->controller_type);
        d->detected_type = (raw_type >= SL_INPUT_CONTROLLER_GENERIC && raw_type <= SL_INPUT_CONTROLLER_GAMECUBE)
                               ? desc->controller_type
                               : infer_controller_type(desc->kind, d->name);
    } else {
        d->detected_type = SL_INPUT_CONTROLLER_UNKNOWN;
    }
    d->override_type = SL_INPUT_CONTROLLER_UNKNOWN;
    const uint8_t p = choose_port(desc->kind, desc->persistent_id);
    if (p != port_none && desc->kind == SL_INPUT_DEVICE_GAMEPAD)
        ports_[p].waiting_for = 0;
    attach(*d, p);
    if (p != port_none)
        refresh(p, time_ns);
    return sl_input_device{id};
}

sl_result Input::device_remove(sl_input_device device, uint64_t time_ns) {
    Device* d = devices_.get(device);
    if (!d)
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    const uint8_t p = d->port;
    const bool gamepad = d->kind == SL_INPUT_DEVICE_GAMEPAD;
    const uint64_t persistent_id = d->persistent_id;
    detach(*d);
    (void)devices_.destroy(device);
    if (p != port_none) {
        if (gamepad && persistent_id != 0 && ports_[p].gamepads == 0)
            ports_[p].waiting_for = persistent_id;
        refresh(p, time_ns);
    }
    return SL_OK;
}

sl_result Input::device_event(sl_input_device device, const sl_input_event* event) {
    Device* d = devices_.get(device);
    if (!d || !event)
        return SL_ERROR_INVALID_ARGUMENT;
    DeviceRaw& raw = d->raw;
    const bool down = event->value != 0;
    // By press, a press of Start or Enter seats a device without a port; while nobody plays, so does any press
    // the first port's bindings read, so one player needs no join.
    bool claims = false;
    uint8_t source = SL_INPUT_SOURCE_NONE; // the kind of source a fresh press is
    switch (event->type) {
    case SL_INPUT_EVENT_GAMEPAD_BUTTON: {
        if (d->kind != SL_INPUT_DEVICE_GAMEPAD || event->code >= SL_INPUT_GAMEPAD_BUTTON_COUNT)
            return SL_ERROR_INVALID_ARGUMENT;
        const uint32_t bit = 1u << event->code;
        if (down && !(raw.buttons & bit)) {
            claims = event->code == SL_INPUT_GAMEPAD_START;
            source = SL_INPUT_SOURCE_GAMEPAD_BUTTON;
        }
        raw.buttons = down ? raw.buttons | bit : raw.buttons & ~bit;
        break;
    }
    case SL_INPUT_EVENT_GAMEPAD_AXIS:
        if (d->kind != SL_INPUT_DEVICE_GAMEPAD || event->code >= SL_INPUT_GAMEPAD_AXIS_COUNT)
            return SL_ERROR_INVALID_ARGUMENT;
        raw.axes[event->code] = event->value;
        break;
    case SL_INPUT_EVENT_KEY: {
        if (d->kind != SL_INPUT_DEVICE_KEYBOARD || event->code >= SL_INPUT_KEY_COUNT)
            return SL_ERROR_INVALID_ARGUMENT;
        const uint64_t bit = uint64_t{1} << (event->code % 64);
        uint64_t& word = raw.keys[event->code / 64];
        if (down && !(word & bit)) {
            claims = event->code == SL_INPUT_KEY_RETURN || event->code == SL_INPUT_KEY_KP_ENTER ||
                     event->code == SL_INPUT_KEY_ESCAPE;
            source = SL_INPUT_SOURCE_KEY;
        }
        word = down ? word | bit : word & ~bit;
        break;
    }
    case SL_INPUT_EVENT_MOUSE_BUTTON: {
        if (d->kind != SL_INPUT_DEVICE_MOUSE || event->code >= 32)
            return SL_ERROR_INVALID_ARGUMENT;
        const uint32_t bit = 1u << event->code;
        if (down && !(raw.mouse & bit))
            source = SL_INPUT_SOURCE_MOUSE_BUTTON;
        raw.mouse = down ? raw.mouse | bit : raw.mouse & ~bit;
        break;
    }
    default: return SL_ERROR_INVALID_ARGUMENT;
    }
    if (source != SL_INPUT_SOURCE_NONE) {
        d->last_event_ns = event->time_ns;
        d->last_event_seq = ++activity_seq_;
    }
    send_pending();
    // In press and shared seating, an unseated device pressing Start or Enter claims the next free port;
    // in press seating while nobody plays yet, any press port 0's bindings read also seats player 1.
    if (source != SL_INPUT_SOURCE_NONE && source != SL_INPUT_SOURCE_MOUSE_BUTTON && d->port == port_none &&
        ((claims && seating_ != SL_INPUT_SEATING_PLUG) ||
         (seating_ == SL_INPUT_SEATING_PRESS && nobody_seated() && reads(*d, 0, source, event->code))))
        claim(*d);
    if (d->port != port_none) {
        evaluate_device(*d);
        refresh(d->port, event->time_ns);
    }
    return SL_OK;
}

sl_result Input::device_pulse_rumble(sl_input_device device, float intensity, uint32_t duration_ms, uint64_t now_ns) {
    ScriptLock sl(*this);
    Device* d = devices_.get(device);
    if (!d || std::isnan(intensity) || duration_ms == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (script_loaded() || !(d->caps & SL_INPUT_DEVICE_CAN_RUMBLE))
        return SL_OK;
    const float clamped = intensity < 0.0f ? 0.0f : (intensity > 1.0f ? 1.0f : intensity);
    const uint32_t clamped_ms = duration_ms > 2000u ? 2000u : duration_ms;
    const uint64_t now = now_ns != 0 ? now_ns : sl_time_now_ns();
    d->pulse_intensity = clamped;
    d->pulse_until_ns = now + uint64_t{clamped_ms} * 1000000ull;
    update(now);
    return SL_OK;
}

void Input::update(uint64_t now_ns) {
    ScriptLock sl(*this);
    send_pending();
    if (const uint8_t seating = seating_request_.exchange(no_request, std::memory_order_acq_rel);
        seating != no_request && !script_loaded())
        (void)set_seating(seating, sent_time_);
    if (!backend_.rumble)
        return;
    uint64_t now = now_ns;
    devices_.for_each([&](uint32_t id, Device& d) {
        if (!(d.caps & SL_INPUT_DEVICE_CAN_RUMBLE))
            return;
        uint8_t command = SL_INPUT_RUMBLE_STOP;
        float strength = port_count_ > 0 ? ports_[0].rumble_strength.load(std::memory_order_relaxed) : 1.0f;
        if (d.port != port_none) {
            command = rumble_command_[d.port].load(std::memory_order_acquire);
            strength = ports_[d.port].rumble_strength.load(std::memory_order_relaxed);
        }
        float intensity = command == SL_INPUT_RUMBLE_START ? strength : 0.0f;
        bool hard = command == SL_INPUT_RUMBLE_HARD_STOP;
        if (d.pulse_until_ns != 0) {
            if (now == 0)
                now = sl_time_now_ns();
            if (now < d.pulse_until_ns) {
                intensity = d.pulse_intensity * strength;
                hard = false;
            } else {
                d.pulse_until_ns = 0;
                d.pulse_intensity = 0.0f;
            }
        }
        if (intensity == d.rumble_intensity && hard == d.rumble_hard)
            return;
        d.rumble_intensity = intensity;
        d.rumble_hard = hard;
        backend_.rumble(backend_.user, sl_input_device{id}, d.backend_id, intensity, hard ? 1 : 0);
    });
}

void Input::stop_rumble() {
    ScriptLock sl(*this);
    for (std::atomic<uint8_t>& command : rumble_command_)
        command.store(SL_INPUT_RUMBLE_STOP, std::memory_order_relaxed);
    devices_.for_each([](uint32_t, Device& d) {
        d.pulse_until_ns = 0;
        d.pulse_intensity = 0.0f;
    });
    update();
}

// ---- Main side: ports and settings ------------------------------------------------------------------------------

sl_result Input::set_seating(uint32_t seating, uint64_t time_ns) {
    if (seating != SL_INPUT_SEATING_PLUG && seating != SL_INPUT_SEATING_PRESS && seating != SL_INPUT_SEATING_SHARED)
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    seating_ = static_cast<uint8_t>(seating);
    if (seating != SL_INPUT_SEATING_PLUG && seating != SL_INPUT_SEATING_SHARED)
        return SL_OK;
    // Each device without a port takes one as plug/shared adds it, in the order they were added.
    sl_input_device list[max_devices];
    const uint32_t count = device_list(list, max_devices);
    uint32_t touched = 0;
    for (uint32_t i = 0; i < count; ++i) {
        Device* d = devices_.get(list[i]);
        if (!d || d->port != port_none)
            continue;
        const uint8_t p = choose_port(d->kind, d->persistent_id);
        if (p == port_none)
            continue;
        if (d->kind == SL_INPUT_DEVICE_GAMEPAD)
            ports_[p].waiting_for = 0;
        attach(*d, p);
        touched |= 1u << p;
    }
    for (uint8_t p = 0; p < port_count_; ++p)
        if (touched & (1u << p))
            refresh(p, time_ns);
    return SL_OK;
}

sl_result Input::port_swap(uint32_t a, uint32_t b, uint64_t time_ns) {
    ScriptLock sl(*this);
    if (a >= port_count_ || b >= port_count_)
        return SL_ERROR_INVALID_ARGUMENT;
    if (a == b)
        return SL_OK;
    send_pending();
    // Every device leaves both ports before any joins the other, so the counts never pass through a mixed state.
    struct Move {
        uint32_t id;
        uint8_t to;
    };
    Move moves[max_devices];
    uint32_t count = 0;
    devices_.for_each([&](uint32_t id, Device& d) {
        if (d.port != a && d.port != b)
            return;
        moves[count++] = {id, static_cast<uint8_t>(d.port == a ? b : a)};
        detach(d);
    });
    for (uint32_t i = 0; i < count; ++i)
        if (Device* d = devices_.get(moves[i].id))
            attach(*d, moves[i].to);
    std::swap(ports_[a].waiting_for, ports_[b].waiting_for);
    refresh(static_cast<uint8_t>(a), time_ns);
    refresh(static_cast<uint8_t>(b), time_ns);
    return SL_OK;
}

sl_result Input::device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns) {
    ScriptLock sl(*this);
    Device* d = devices_.get(device);
    if (!d || (port != SL_INPUT_PORT_NONE && port >= port_count_))
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    const uint8_t from = d->port;
    const uint8_t to = static_cast<uint8_t>(port);
    if (from == to)
        return SL_OK;
    detach(*d);
    if (to != port_none && d->kind == SL_INPUT_DEVICE_GAMEPAD)
        ports_[to].waiting_for = 0;
    attach(*d, to);
    if (from != port_none)
        refresh(from, time_ns);
    if (to != port_none)
        refresh(to, time_ns);
    return SL_OK;
}

sl_result Input::split_shared_port(uint32_t port, uint64_t time_ns, sl_input_device* moved_device,
                                   uint32_t* target_port) {
    ScriptLock sl(*this);
    if (moved_device)
        *moved_device = sl_input_device{0};
    if (target_port)
        *target_port = SL_INPUT_PORT_NONE;
    if (port >= port_count_)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint8_t target = free_seat();
    if (target == port_none)
        return SL_ERROR_NOT_FOUND;

    struct Group {
        bool is_kb_mouse = false;
        sl_input_device primary = sl_input_device{0};
        uint64_t last_event_ns = 0;
        uint64_t last_event_seq = 0;
        uint64_t order = UINT64_MAX;
    };

    Group groups[max_devices];
    uint32_t group_count = 0;

    // Keyboards and mice on `port` form one group only when a keyboard is present; a lone mouse is never split out.
    Group kb_group{};
    kb_group.is_kb_mouse = true;
    bool has_kb = false;
    uint64_t kb_primary_order = UINT64_MAX;
    devices_.for_each([&](uint32_t id, const Device& d) {
        if (d.port != port || d.kind == SL_INPUT_DEVICE_GAMEPAD)
            return;
        if (d.kind == SL_INPUT_DEVICE_KEYBOARD) {
            has_kb = true;
            if (d.order < kb_primary_order) {
                kb_primary_order = d.order;
                kb_group.primary = sl_input_device{id};
            }
        }
        if (d.order < kb_group.order)
            kb_group.order = d.order;
        if (d.last_event_seq != 0 &&
            (kb_group.last_event_seq == 0 || d.last_event_ns > kb_group.last_event_ns ||
             (d.last_event_ns == kb_group.last_event_ns && d.last_event_seq > kb_group.last_event_seq))) {
            kb_group.last_event_ns = d.last_event_ns;
            kb_group.last_event_seq = d.last_event_seq;
        }
    });
    if (has_kb)
        groups[group_count++] = kb_group;

    // Each gamepad on `port` is its own independent group.
    devices_.for_each([&](uint32_t id, const Device& d) {
        if (d.port != port || d.kind != SL_INPUT_DEVICE_GAMEPAD)
            return;
        Group g{};
        g.is_kb_mouse = false;
        g.primary = sl_input_device{id};
        g.last_event_ns = d.last_event_ns;
        g.last_event_seq = d.last_event_seq;
        g.order = d.order;
        groups[group_count++] = g;
    });

    if (group_count < 2)
        return SL_ERROR_NOT_FOUND;

    // Keep the most recently active group on `port`. On a tie (or before any press), keep Keyboard+Mouse first,
    // otherwise keep the earliest-added gamepad.
    const auto keep_better = [](const Group& a, const Group& b) {
        const bool a_active = a.last_event_seq != 0;
        const bool b_active = b.last_event_seq != 0;
        if (a_active != b_active)
            return a_active;
        if (a_active) {
            if (a.last_event_ns != b.last_event_ns)
                return a.last_event_ns > b.last_event_ns;
            if (a.last_event_seq != b.last_event_seq)
                return a.last_event_seq > b.last_event_seq;
        }
        if (a.is_kb_mouse != b.is_kb_mouse)
            return a.is_kb_mouse;
        return a.order < b.order;
    };

    uint32_t keeper = 0;
    for (uint32_t i = 1; i < group_count; ++i)
        if (keep_better(groups[i], groups[keeper]))
            keeper = i;

    // Pick which other group moves to `target`: most active among remaining, else gamepad over kb, else earliest added.
    uint32_t mover = keeper == 0 ? 1u : 0u;
    for (uint32_t i = 0; i < group_count; ++i) {
        if (i == keeper || i == mover)
            continue;
        const Group& a = groups[i];
        const Group& b = groups[mover];
        const bool a_active = a.last_event_seq != 0;
        const bool b_active = b.last_event_seq != 0;
        bool better = false;
        if (a_active != b_active)
            better = a_active;
        else if (a_active && a.last_event_ns != b.last_event_ns)
            better = a.last_event_ns > b.last_event_ns;
        else if (a_active && a.last_event_seq != b.last_event_seq)
            better = a.last_event_seq > b.last_event_seq;
        else if (a.is_kb_mouse != b.is_kb_mouse)
            better = !a.is_kb_mouse;
        else
            better = a.order < b.order;
        if (better)
            mover = i;
    }

    send_pending();
    const Group& moving = groups[mover];
    if (moving.is_kb_mouse) {
        uint32_t ids[max_devices];
        uint32_t n = 0;
        devices_.for_each([&](uint32_t id, Device& d) {
            if (d.port == port && d.kind != SL_INPUT_DEVICE_GAMEPAD) {
                ids[n++] = id;
                detach(d);
            }
        });
        for (uint32_t i = 0; i < n; ++i)
            if (Device* d = devices_.get(ids[i]))
                attach(*d, target);
    } else {
        Device* d = devices_.get(moving.primary);
        if (!d)
            return SL_ERROR_NOT_FOUND;
        detach(*d);
        ports_[target].waiting_for = 0;
        attach(*d, target);
    }
    refresh(static_cast<uint8_t>(port), time_ns);
    refresh(target, time_ns);
    if (moved_device)
        *moved_device = moving.primary;
    if (target_port)
        *target_port = target;
    return SL_OK;
}

uint32_t Input::device_port(sl_input_device device) const {
    ScriptLock sl(*this);
    const Device* d = devices_.get(device);
    return d ? d->port : SL_INPUT_PORT_NONE;
}

uint32_t Input::device_list(sl_input_device* out, uint32_t capacity) const {
    ScriptLock sl(*this);
    // In the order added: each device's place is how many were added before it.
    const uint32_t count = devices_.size();
    devices_.for_each([&](uint32_t id, const Device& d) {
        uint32_t place = 0;
        devices_.for_each([&](uint32_t, const Device& other) { place += other.order < d.order ? 1 : 0; });
        if (out && place < capacity)
            out[place] = sl_input_device{id};
    });
    return count;
}

bool Input::device_info(sl_input_device device, sl_input_device_info& out) const {
    ScriptLock sl(*this);
    const Device* d = devices_.get(device);
    if (!d)
        return false;
    out.kind = d->kind;
    out.caps = d->caps;
    out.port = d->port;
    out.backend_id = d->backend_id;
    out.persistent_id = d->persistent_id;
    std::memcpy(out.name, d->name, sizeof out.name);
    std::memcpy(out.product, d->product, sizeof out.product);
    out.detected_type = d->detected_type;
    out.controller_type = d->override_type != SL_INPUT_CONTROLLER_UNKNOWN ? d->override_type : d->detected_type;
    return true;
}

sl_result Input::device_set_controller_type(sl_input_device device, sl_input_controller_type type) {
    ScriptLock sl(*this);
    Device* d = devices_.get(device);
    const uint32_t raw_type = static_cast<uint32_t>(type);
    if (!d || raw_type > SL_INPUT_CONTROLLER_GAMECUBE)
        return SL_ERROR_INVALID_ARGUMENT;
    d->override_type = type;
    if (d->port != port_none && uses_type_defaults(*d, d->port)) {
        uint32_t used = 0;
        const sl_input_binding* list = bindings_of(*d, d->port, used);
        reset_toggles(list, used, d->kind, d->raw, d->toggles);
        evaluate_device(*d);
        refresh(d->port, sent_time_);
    }
    return SL_OK;
}

void Input::device_mark_platform(sl_input_device device, uint64_t time_ns) {
    ScriptLock sl(*this);
    Device* d = devices_.get(device);
    if (!d || d->platform_device)
        return;
    d->platform_device = true;
    if (d->port != port_none && uses_type_defaults(*d, d->port)) {
        uint32_t used = 0;
        const sl_input_binding* list = bindings_of(*d, d->port, used);
        reset_toggles(list, used, d->kind, d->raw, d->toggles);
        evaluate_device(*d);
        refresh(d->port, time_ns);
    }
}

void Input::set_settings_bound(bool bound, uint64_t time_ns) {
    ScriptLock sl(*this);
    if (settings_bound_ == bound)
        return;
    settings_bound_ = bound;
    if (!bound)
        return;
    refresh_type_defaults(time_ns);
}

void Input::refresh_type_defaults(uint64_t time_ns) {
    ScriptLock sl(*this);
    uint32_t touched = 0;
    devices_.for_each([&](uint32_t, Device& d) {
        if (d.port != port_none && uses_type_defaults(d, d.port)) {
            uint32_t used = 0;
            const sl_input_binding* list = bindings_of(d, d.port, used);
            reset_toggles(list, used, d.kind, d.raw, d.toggles);
            evaluate_device(d);
            touched |= 1u << d.port;
        }
    });
    for (uint8_t p = 0; p < port_count_; ++p)
        if (touched & (1u << p))
            refresh(p, time_ns);
}

uint32_t Input::effective_bindings(sl_input_device device, sl_input_binding* out, uint32_t capacity) const {
    ScriptLock sl(*this);
    const Device* d = devices_.get(device);
    if (!d || port_count_ == 0)
        return 0;
    const uint8_t p = d->port != port_none ? d->port : 0;
    uint32_t count = 0;
    const sl_input_binding* bindings = bindings_of(*d, p, count);
    for (uint32_t i = 0; out && i < capacity && i < count; ++i)
        out[i] = bindings[i];
    return count;
}

uint32_t Input::port_device_count(uint32_t port) const {
    ScriptLock sl(*this);
    const MainPort* p = port_at(port);
    return p ? p->devices : 0;
}

sl_result Input::port_set_profile(uint32_t port, sl_input_profile profile, uint64_t time_ns) {
    MainPort* p = port_at(port);
    const ProfileDesc* desc = find_profile(static_cast<uint32_t>(profile));
    if (!p || (!desc && profile != SL_INPUT_PROFILE_NONE))
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    p->settings.reset(desc);
    p->profile = static_cast<uint8_t>(profile);
    p->custom_bindings = false;
    const uint8_t index = static_cast<uint8_t>(port);
    reevaluate_port(index, true);
    refresh(index, time_ns);
    return SL_OK;
}

sl_result Input::port_set_bindings(uint32_t port, const sl_input_binding* bindings, uint32_t count, uint64_t time_ns) {
    MainPort* p = port_at(port);
    if (!p || count > SL_INPUT_MAX_BINDINGS || (count > 0 && !bindings))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!p->settings.profile)
        return count == 0 ? SL_OK : SL_ERROR_UNSUPPORTED;
    for (uint32_t i = 0; i < count; ++i)
        if (!binding_valid(*p->settings.profile, bindings[i]))
            return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    for (uint32_t i = 0; i < count; ++i)
        p->settings.bindings[i] = bindings[i];
    p->settings.binding_count = count;
    p->custom_bindings = true;
    const uint8_t index = static_cast<uint8_t>(port);
    reevaluate_port(index, true);
    refresh(index, time_ns);
    return SL_OK;
}

sl_result Input::device_set_bindings(sl_input_device device, sl_input_profile profile, const sl_input_binding* bindings,
                                     uint32_t count, uint64_t time_ns) {
    ScriptLock sl(*this);
    Device* d = devices_.get(device);
    const ProfileDesc* desc = find_profile(static_cast<uint32_t>(profile));
    if (!d || (!desc && profile != SL_INPUT_PROFILE_NONE) || count > SL_INPUT_MAX_BINDINGS || (count > 0 && !bindings))
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; desc && i < count; ++i)
        if (!binding_valid(*desc, bindings[i]))
            return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    d->own_profile = static_cast<uint8_t>(profile);
    d->own_count = desc ? count : 0;
    for (uint32_t i = 0; i < d->own_count; ++i)
        d->own[i] = bindings[i];
    if (d->port != port_none) {
        uint32_t used = 0;
        const sl_input_binding* list = bindings_of(*d, d->port, used);
        reset_toggles(list, used, d->kind, d->raw, d->toggles);
        evaluate_device(*d);
        refresh(d->port, time_ns);
    }
    return SL_OK;
}

uint32_t Input::device_bindings(sl_input_device device, sl_input_profile* profile, sl_input_binding* out,
                                uint32_t capacity) const {
    ScriptLock sl(*this);
    const Device* d = devices_.get(device);
    if (profile)
        *profile = d ? static_cast<sl_input_profile>(d->own_profile) : SL_INPUT_PROFILE_NONE;
    if (!d)
        return 0;
    for (uint32_t i = 0; out && i < capacity && i < d->own_count; ++i)
        out[i] = d->own[i];
    return d->own_count;
}

uint32_t Input::port_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity) const {
    const MainPort* p = port_at(port);
    if (!p)
        return 0;
    for (uint32_t i = 0; out && i < capacity && i < p->settings.binding_count; ++i)
        out[i] = p->settings.bindings[i];
    return p->settings.binding_count;
}

sl_result Input::port_set_stick(uint32_t port, uint32_t stick, const StickSettings* settings, uint64_t time_ns) {
    MainPort* p = port_at(port);
    if (!p || !settings || !p->settings.profile || stick >= p->settings.profile->stick_count ||
        !valid_float_range(0.0f, 1.0f, settings->deadzone) || !valid_float_range(0.0f, 1.0f, settings->saturation) ||
        !(settings->saturation > settings->deadzone))
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    p->settings.sticks[stick] = *settings;
    p->settings.sticks[stick].reserved = 0;
    const uint8_t index = static_cast<uint8_t>(port);
    reevaluate_port(index, false);
    refresh(index, time_ns);
    return SL_OK;
}

sl_result Input::port_stick(uint32_t port, uint32_t stick, StickSettings* out) const {
    const MainPort* p = port_at(port);
    if (!p || !out || !p->settings.profile || stick >= p->settings.profile->stick_count)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = p->settings.sticks[stick];
    return SL_OK;
}

sl_result Input::port_set_trigger(uint32_t port, uint32_t trigger, const TriggerSettings* settings, uint64_t time_ns) {
    MainPort* p = port_at(port);
    if (!p || !settings || !p->settings.profile || trigger >= p->settings.profile->trigger_count ||
        !valid_float_range(0.0f, 1.0f, settings->deadzone) || !valid_float_range(0.0f, 1.0f, settings->saturation) ||
        !(settings->saturation > settings->deadzone) || !valid_float_range(0.0f, 1.0f, settings->click))
        return SL_ERROR_INVALID_ARGUMENT;
    send_pending();
    p->settings.triggers[trigger] = *settings;
    const uint8_t index = static_cast<uint8_t>(port);
    reevaluate_port(index, false);
    refresh(index, time_ns);
    return SL_OK;
}

sl_result Input::port_trigger(uint32_t port, uint32_t trigger, TriggerSettings* out) const {
    const MainPort* p = port_at(port);
    if (!p || !out || !p->settings.profile || trigger >= p->settings.profile->trigger_count)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = p->settings.triggers[trigger];
    return SL_OK;
}

sl_result Input::port_set_rumble_strength(uint32_t port, float strength) {
    MainPort* p = port_at(port);
    if (!p || std::isnan(strength))
        return SL_ERROR_INVALID_ARGUMENT;
    p->rumble_strength.store(strength < 0.0f ? 0.0f : (strength > 1.0f ? 1.0f : strength), std::memory_order_relaxed);
    return SL_OK;
}

float Input::port_rumble_strength(uint32_t port) const {
    const MainPort* p = port_at(port);
    return p ? p->rumble_strength.load(std::memory_order_relaxed) : 0.0f;
}

// ---- Game side: partitions and reads ----------------------------------------------------------------------------

// The staged event `offset` places after the tick cursor, staging it from the queue if needed.
const Event* Input::staged(uint64_t offset) {
    while (staging_.size() <= offset) {
        Event* e = queue_.front();
        if (!e || !staging_.push(*e))
            return nullptr;
        queue_.pop();
    }
    return &staging_[static_cast<size_t>(offset)];
}

void Input::retrace_take(const Event& e) {
    retrace_view_.apply(e);
    ++retrace_events_;
    if (recorder_.active())
        recorder_.event(e);
}

const View& Input::view(sl_input_view v) const {
    const bool replay = player_.active();
    if (v == SL_INPUT_VIEW_RETRACE)
        return replay ? player_.retrace_view : retrace_view_;
    return replay ? player_.tick_view : tick_view_;
}

void Input::begin_tick(uint64_t deadline_ns) {
    if (port_count_ == 0)
        return;
    script_pump(deadline_ns);
    std::lock_guard lock(game_mutex_);
    if (deadline_ns < tick_deadline_)
        deadline_ns = tick_deadline_;
    tick_deadline_ = deadline_ns;
    while (const Event* e = staged(0)) {
        if (e->time_ns > deadline_ns)
            break;
        if (retrace_events_ == tick_events_)
            retrace_take(*e);
        tick_view_.apply(*e);
        staging_.pop();
        ++tick_events_;
    }
    tick_view_.publish(port_count_);
    if (recorder_.active())
        recorder_.marker(tag_tick, tick_events_ - record_base_);
    if (player_.active())
        (void)player_.tick();
}

void Input::begin_retrace(uint64_t deadline_ns) {
    if (port_count_ == 0)
        return;
    script_pump(deadline_ns);
    std::lock_guard lock(game_mutex_);
    while (const Event* e = staged(retrace_events_ - tick_events_)) {
        if (e->time_ns > deadline_ns)
            break;
        retrace_take(*e);
    }
    retrace_view_.publish(port_count_);
    if (recorder_.active())
        recorder_.marker(tag_retrace, retrace_events_ - record_base_);
    if (player_.active())
        player_.retrace();
}

sl_result Input::read(uint32_t port, sl_input_view view_kind, sl_input_state* out) const {
    if (!out || port >= port_count_ || (view_kind != SL_INPUT_VIEW_TICK && view_kind != SL_INPUT_VIEW_RETRACE))
        return SL_ERROR_INVALID_ARGUMENT;
    *out = view(view_kind).published[port];
    return SL_OK;
}

sl_result Input::gc_read(uint32_t port, sl_input_view view_kind, sl_input_gc_pad* out) const {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = sl_input_gc_pad{};
    sl_input_state s;
    const sl_result r = read(port, view_kind, &s);
    if (r != SL_OK)
        return r;
    if (s.profile != SL_INPUT_PROFILE_GAMECUBE)
        return SL_ERROR_UNSUPPORTED;
    if (!s.connected)
        return SL_OK;
    out->buttons = static_cast<uint16_t>(s.buttons);
    out->pressed = static_cast<uint16_t>(s.pressed);
    out->released = static_cast<uint16_t>(s.released);
    out->stick_x = static_cast<int8_t>(s.axes[SL_INPUT_GC_AXIS_STICK_X]);
    out->stick_y = static_cast<int8_t>(s.axes[SL_INPUT_GC_AXIS_STICK_Y]);
    out->substick_x = static_cast<int8_t>(s.axes[SL_INPUT_GC_AXIS_SUBSTICK_X]);
    out->substick_y = static_cast<int8_t>(s.axes[SL_INPUT_GC_AXIS_SUBSTICK_Y]);
    out->trigger_l = static_cast<uint8_t>(s.axes[SL_INPUT_GC_AXIS_TRIGGER_L]);
    out->trigger_r = static_cast<uint8_t>(s.axes[SL_INPUT_GC_AXIS_TRIGGER_R]);
    out->connected = 1;
    return SL_OK;
}

bool Input::port_connected(uint32_t port, sl_input_view view_kind) const {
    sl_input_state s;
    return read(port, view_kind, &s) == SL_OK && s.connected;
}

// ---- Game side: rumble ------------------------------------------------------------------------------------------

sl_result Input::rumble(uint32_t port, sl_input_rumble_command command) {
    if (port >= port_count_ || command < SL_INPUT_RUMBLE_STOP || command > SL_INPUT_RUMBLE_HARD_STOP)
        return SL_ERROR_INVALID_ARGUMENT;
    rumble_command_[port].store(static_cast<uint8_t>(command), std::memory_order_release);
    return SL_OK;
}

// ---- Game side: recording and replay ----------------------------------------------------------------------------

sl_result Input::record_start(const sl_input_record_desc* desc, std::span<const uint8_t> start_block,
                              uint32_t settings_since) {
    if (!desc || !desc->write || port_count_ == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(game_mutex_);
    if (recorder_.active() || player_.active())
        return SL_ERROR_BUSY;
    const uint64_t lead = retrace_events_ - tick_events_;
    record_base_ = tick_events_;
    record_stop_pending_ = false;
    record_settings_since_ = settings_since;
    recorder_.start(*desc, port_count_, tick_view_, retrace_view_, lead, start_block);
    for (uint64_t i = 0; i < lead; ++i)
        recorder_.event(staging_[static_cast<size_t>(i)]);
    recorder_.flush(); // from here on what is written is a recording, cut short until its END
    record_status_.store(record_running, std::memory_order_release);
    return SL_OK;
}

sl_result Input::record_stop(bool at_boundary) {
    std::lock_guard lock(game_mutex_);
    if (!recorder_.active())
        return SL_ERROR_NOT_FOUND;
    if (at_boundary) {
        record_stop_pending_ = true;
        record_status_.store(record_ending, std::memory_order_release);
        return SL_OK;
    }
    const bool ok = recorder_.finish();
    record_status_.store(ok ? record_ok : record_failed, std::memory_order_release);
    return ok ? SL_OK : SL_ERROR_IO;
}

sl_input_record_state Input::record_state() const {
    switch (record_status_.load(std::memory_order_acquire)) {
    case record_running: return SL_INPUT_RECORD_RECORDING;
    case record_ending: return SL_INPUT_RECORD_ENDING;
    case record_ok: return SL_INPUT_RECORD_DONE;
    case record_failed: return SL_INPUT_RECORD_FAILED;
    default: return SL_INPUT_RECORD_NONE;
    }
}

void Input::record_boundary(CollectFn collect, void* user) {
    std::lock_guard lock(game_mutex_);
    if (!recorder_.active())
        return;
    record_settings_.clear();
    ByteWriter out(record_settings_);
    uint64_t count = 0;
    if (!collect(user, record_settings_since_, out, count) || !out.ok())
        recorder_.fail();
    else if (count != 0)
        recorder_.settings(count, {record_settings_.data(), record_settings_.size()});
    if (record_stop_pending_) {
        record_stop_pending_ = false;
        record_status_.store(recorder_.finish() ? record_ok : record_failed, std::memory_order_release);
    }
}

void Input::record_end_waiting() {
    std::lock_guard lock(game_mutex_);
    if (!record_stop_pending_)
        return;
    record_stop_pending_ = false;
    record_status_.store(recorder_.finish() ? record_ok : record_failed, std::memory_order_release);
}

sl_result Input::replay_start(const void* data, size_t size, ReplayBegin begin, void* user) {
    if (port_count_ == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(game_mutex_);
    if (recorder_.active() || player_.active())
        return SL_ERROR_BUSY;
    if (const sl_result result = player_.start(data, size, port_count_); result != SL_OK)
        return result;
    if (begin) {
        if (const sl_result result = begin(user, player_); result != SL_OK) {
            player_.stop();
            return result;
        }
        replay_layer_ = true;
    }
    return SL_OK;
}

void Input::replay_stop() {
    std::lock_guard lock(game_mutex_);
    player_.stop();
}

bool Input::replay_close() {
    std::lock_guard lock(game_mutex_);
    player_.stop();
    const bool layer = replay_layer_;
    replay_layer_ = false;
    return layer;
}

bool Input::replay_active() const {
    std::lock_guard lock(game_mutex_);
    return player_.active();
}

Input::Layer Input::replay_boundary(PairFn fn, void* user) {
    std::lock_guard lock(game_mutex_);
    if (!replay_layer_)
        return Layer::none;
    if (!player_.active()) {
        replay_layer_ = false;
        return Layer::end;
    }
    (void)player_.boundary_settings(fn, user);
    return Layer::keep;
}

// ---- Game side: device scripts ----------------------------------------------------------------------------------

void Input::script_set(Vector<SetStep>&& steps, sl_rate video_rate, SyntheticBackend* deferred_backend) {
    {
        std::lock_guard lock(game_mutex_);
        set_steps_ = std::move(steps);
        set_next_ = 0;
        script_rate_ = video_rate;
        script_loaded_.store(true, std::memory_order_release);
    }
    if (SyntheticBackend* old = script_backend_.exchange(deferred_backend, std::memory_order_acq_rel))
        mem_delete(old);
}

void Input::script_pump(uint64_t deadline_ns) {
    SyntheticBackend* backend = script_backend_.load(std::memory_order_acquire);
    if (!backend)
        return;
    std::lock_guard lock(script_mutex_);
    if (!backend->done())
        (void)backend->pump(*this, deadline_ns);
}

sl_rate Input::script_rate() const {
    std::lock_guard lock(game_mutex_);
    return script_rate_;
}

void Input::script_due(size_t& begin, size_t& end) {
    std::lock_guard lock(game_mutex_);
    begin = set_next_;
    while (set_next_ < set_steps_.size() && set_steps_[set_next_].time_ns <= tick_deadline_)
        ++set_next_;
    end = set_next_;
}

} // namespace sonar::input
