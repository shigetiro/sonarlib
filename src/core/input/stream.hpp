// The profile event stream and the views built from it (platform.md, Input; time-and-interpolation.md, Input
// timing).
//
// The main side turns raw device events into profile events: a port's button went down or up, an axis took a
// value, the port connected or disconnected (in a profile). These are what crosses to the game side, in time
// order, and what recordings hold. A view applies them to per-port states and accumulates the edges since its
// last publish; publishing hands the game a snapshot: the state as of the partition's deadline and every
// transition within the partition.
//
// The game side keeps two views of one stream, each with its own cursor: the tick view advances at each tick's
// deadline, the retrace view at each retrace's. Not thread-safe: the game side owns the views. Never allocates.
#pragma once

#include "input/profile.hpp"

#include <sonar/input.h>

#include <cstdint>

namespace sonar::input {

enum EventKind : uint8_t {
    event_button = 0,     // index: the button bit; value: nonzero down
    event_axis = 1,       // index: the axis; value: the axis value
    event_connection = 2, // index: nonzero connected; value: the profile. Resets the port to rest.
};

struct Event {
    uint64_t time_ns = 0;
    int32_t value = 0;
    uint8_t port = 0;
    uint8_t kind = 0; // EventKind
    uint8_t index = 0;
    uint8_t reserved = 0;
};
static_assert(sizeof(Event) == 16);

// One port's profile state.
struct PortState {
    uint8_t connected = 0;
    uint8_t profile = 0;
    uint8_t axis_count = 0;
    uint64_t buttons = 0;
    int32_t axes[SL_INPUT_MAX_AXES] = {};

    // At rest in `profile`.
    static PortState rest(bool connected, uint8_t profile) {
        PortState s;
        s.connected = connected ? 1 : 0;
        s.profile = profile;
        s.axis_count = profile_axis_count(profile);
        return s;
    }
};

struct View {
    PortState ports[SL_INPUT_MAX_PORTS];
    uint64_t pressed[SL_INPUT_MAX_PORTS] = {};
    uint64_t released[SL_INPUT_MAX_PORTS] = {};
    sl_input_state published[SL_INPUT_MAX_PORTS] = {};

    // Every port at rest, disconnected, with no edges, published as such.
    void reset(uint32_t port_count, const uint8_t* profiles) {
        for (uint32_t p = 0; p < SL_INPUT_MAX_PORTS; ++p) {
            ports[p] = PortState::rest(false, p < port_count ? profiles[p] : 0);
            pressed[p] = released[p] = 0;
        }
        publish(port_count);
    }

    void apply(const Event& e) {
        if (e.port >= SL_INPUT_MAX_PORTS)
            return;
        PortState& s = ports[e.port];
        switch (e.kind) {
        case event_button: {
            if (e.index >= 64)
                return;
            const uint64_t bit = uint64_t{1} << e.index;
            if (e.value != 0 && !(s.buttons & bit)) {
                s.buttons |= bit;
                pressed[e.port] |= bit;
            } else if (e.value == 0 && (s.buttons & bit)) {
                s.buttons &= ~bit;
                released[e.port] |= bit;
            }
            break;
        }
        case event_axis:
            if (e.index < SL_INPUT_MAX_AXES)
                s.axes[e.index] = e.value;
            break;
        case event_connection:
            released[e.port] |= s.buttons;
            s = PortState::rest(e.index != 0, static_cast<uint8_t>(e.value));
            break;
        default: break;
        }
    }

    // Snapshots every port and starts new edges.
    void publish(uint32_t port_count) {
        for (uint32_t p = 0; p < port_count; ++p) {
            const PortState& s = ports[p];
            sl_input_state& out = published[p];
            out.connected = s.connected;
            out.profile = s.profile;
            out.axis_count = s.axis_count;
            out.reserved = 0;
            out.buttons = s.buttons;
            out.pressed = pressed[p];
            out.released = released[p];
            for (uint32_t a = 0; a < SL_INPUT_MAX_AXES; ++a)
                out.axes[a] = s.axes[a];
            pressed[p] = released[p] = 0;
        }
    }
};

} // namespace sonar::input
