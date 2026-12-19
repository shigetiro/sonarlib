// SPDX-License-Identifier: GPL-3.0-or-later
// The synthetic input backend: a script of device arrivals, removals and raw events, delivered through the backend
// calls (an Input's or the C API's) as time passes, as a real backend delivers what the OS queued. Tests drive the
// module with it, and a scripted run can feed a recording. It also captures what the module asks of the backend
// (rumble).
//
// Main thread only, like any backend. Steps are built before the run; pumping never allocates.
#pragma once

#include "input/input.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/input.h>

#include <cstdint>

namespace sonar::input {

class SyntheticBackend {
  public:
    static constexpr uint32_t max_slots = 16;
    static constexpr uint32_t max_rumble_calls = 256;

    struct Step {
        uint64_t time = 0;
        enum class Kind : uint8_t { add, remove, event } kind = Kind::event;
        uint32_t slot = 0; // the script's name for a device
        sl_input_device_desc desc = {};
        sl_input_event raw = {};
    };

    struct RumbleCall {
        sl_input_device device;
        uint64_t backend_id;
        float intensity;
        int hard_stop;
    };

    // The backend to put in sl_input_desc; this object must outlive the module.
    const sl_input_backend* backend();

    // Script building, in time order. False when out of memory or the slot is out of range.
    [[nodiscard]] bool add(uint64_t time, uint32_t slot, sl_input_device_kind kind, uint32_t caps = 0,
                           uint64_t persistent_id = 0);
    [[nodiscard]] bool remove(uint64_t time, uint32_t slot);
    [[nodiscard]] bool raw(uint64_t time, uint32_t slot, sl_input_event_type type, uint16_t code, int32_t value);
    [[nodiscard]] bool button(uint64_t time, uint32_t slot, uint16_t code, bool down) {
        return raw(time, slot, SL_INPUT_EVENT_GAMEPAD_BUTTON, code, down ? 1 : 0);
    }
    [[nodiscard]] bool axis(uint64_t time, uint32_t slot, uint16_t code, int32_t value) {
        return raw(time, slot, SL_INPUT_EVENT_GAMEPAD_AXIS, code, value);
    }
    [[nodiscard]] bool key(uint64_t time, uint32_t slot, uint16_t code, bool down) {
        return raw(time, slot, SL_INPUT_EVENT_KEY, code, down ? 1 : 0);
    }

    // Delivers every step at or before `now` not delivered yet, then calls update. Returns how many steps it
    // delivered. The first drives an Input directly, the second the library's through the C API.
    uint32_t pump(Input& input, uint64_t now);
    uint32_t pump(uint64_t now);
    // Starts the script over; devices it added are forgotten, not removed.
    void rewind();

    bool done() const { return next_ >= steps_.size(); }
    uint64_t next_time() const { return next_ < steps_.size() ? steps_[next_].time : UINT64_MAX; }
    sl_input_device device(uint32_t slot) const { return slot < max_slots ? devices_[slot] : sl_input_device{0}; }

    const RumbleCall* rumble_calls() const { return calls_; }
    uint32_t rumble_call_count() const { return call_count_; }
    void clear_rumble_calls() { call_count_ = 0; }

  private:
    template <class Target>
    uint32_t deliver(Target& target, uint64_t now);
    static void on_rumble(void* user, sl_input_device device, uint64_t backend_id, float intensity, int hard_stop);

    Vector<Step> steps_;
    size_t next_ = 0;
    sl_input_device devices_[max_slots] = {};
    RumbleCall calls_[max_rumble_calls] = {};
    uint32_t call_count_ = 0;
    sl_input_backend backend_ = {};
};

} // namespace sonar::input
