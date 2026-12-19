// SPDX-License-Identifier: GPL-3.0-or-later
#include "input/synthetic_backend.hpp"

namespace sonar::input {

const sl_input_backend* SyntheticBackend::backend() {
    backend_ = {.rumble = &SyntheticBackend::on_rumble, .user = this};
    return &backend_;
}

bool SyntheticBackend::add(uint64_t time, uint32_t slot, sl_input_device_kind kind, uint32_t caps,
                           uint64_t persistent_id) {
    if (slot >= max_slots)
        return false;
    Step step;
    step.time = time;
    step.kind = Step::Kind::add;
    step.slot = slot;
    step.desc.kind = kind;
    step.desc.caps = caps;
    step.desc.backend_id = 1000u + slot;
    step.desc.persistent_id = persistent_id;
    return steps_.push_back(step);
}

bool SyntheticBackend::remove(uint64_t time, uint32_t slot) {
    if (slot >= max_slots)
        return false;
    Step step;
    step.time = time;
    step.kind = Step::Kind::remove;
    step.slot = slot;
    return steps_.push_back(step);
}

bool SyntheticBackend::raw(uint64_t time, uint32_t slot, sl_input_event_type type, uint16_t code, int32_t value) {
    if (slot >= max_slots)
        return false;
    Step step;
    step.time = time;
    step.kind = Step::Kind::event;
    step.slot = slot;
    step.raw.time_ns = time;
    step.raw.type = static_cast<uint16_t>(type);
    step.raw.code = code;
    step.raw.value = value;
    return steps_.push_back(step);
}

namespace {

// The C API, shaped like an Input.
struct LibraryInput {
    sl_input_device device_add(const sl_input_device_desc* desc, uint64_t time) {
        return sl_input_device_add(desc, time);
    }
    sl_result device_remove(sl_input_device device, uint64_t time) { return sl_input_device_remove(device, time); }
    sl_result device_event(sl_input_device device, const sl_input_event* e) { return sl_input_device_event(device, e); }
    void update() { sl_input_update(); }
};

} // namespace

template <class Target>
uint32_t SyntheticBackend::deliver(Target& input, uint64_t now) {
    uint32_t delivered = 0;
    while (next_ < steps_.size() && steps_[next_].time <= now) {
        const Step& step = steps_[next_++];
        switch (step.kind) {
        case Step::Kind::add: devices_[step.slot] = input.device_add(&step.desc, step.time); break;
        case Step::Kind::remove:
            (void)input.device_remove(devices_[step.slot], step.time);
            devices_[step.slot] = sl_input_device{0};
            break;
        default: (void)input.device_event(devices_[step.slot], &step.raw); break;
        }
        ++delivered;
    }
    input.update();
    return delivered;
}

uint32_t SyntheticBackend::pump(Input& input, uint64_t now) { return deliver(input, now); }

uint32_t SyntheticBackend::pump(uint64_t now) {
    LibraryInput input;
    return deliver(input, now);
}

void SyntheticBackend::rewind() {
    next_ = 0;
    for (sl_input_device& d : devices_)
        d = sl_input_device{0};
    call_count_ = 0;
}

void SyntheticBackend::on_rumble(void* user, sl_input_device device, uint64_t backend_id, float intensity,
                                 int hard_stop) {
    auto* self = static_cast<SyntheticBackend*>(user);
    if (self->call_count_ < max_rumble_calls)
        self->calls_[self->call_count_++] = RumbleCall{device, backend_id, intensity, hard_stop};
}

} // namespace sonar::input
