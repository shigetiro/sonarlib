// The input module (include/sonar/input.h). Two halves share an Input:
//
//   main side   devices, their raw state and toggles, port assignment and settings. Every change recomputes the
//               affected port's profile state and sends the difference from what the game side was last sent as
//               profile events (stream.hpp) through a lock-free queue. Event times only move forward: an event
//               stamped before one already sent counts as simultaneous with it, so the stream stays ordered.
//   game side   drains the queue into a staging ring and advances two cursors over it. begin_tick applies every
//               event at or before the tick's deadline to the tick view; begin_retrace does the same for the
//               retrace view, which never falls behind the tick view (an event the tick takes before any retrace
//               reached it is applied to the retrace view too, unpublished). Events stay staged until the tick
//               view has taken them. Recording writes each event when the retrace cursor (always the front one)
//               first reaches it, and a marker per partition; replay (replay.hpp) reads it back.
//
// Overflow. When the queue is full, a port's changes wait on the main side and go out, as the difference between
// what was last sent and the port's state then, at the next change or update(). Transitions that began and ended
// while waiting are lost. The game side drains the queue at every partition, so with the default capacity this
// needs thousands of events between two retraces. The staging ring is the queue's size; when the retrace view
// runs that far ahead of the tick view, it waits for the tick.
//
// Rumble: the game side stores each port's latest command in an atomic, and any thread its strength in another;
// update() reads them and tells the backend about devices whose motor should change.
//
// The methods are the C API's functions without the sl_input_ prefix, with the same arguments, results and thread
// rules (input.h). init() comes first, once; nothing allocates after it. The library's one instance lives in
// input_api.cpp; tests may make their own.
#pragma once

#include "input/bindings.hpp"
#include "input/replay.hpp"
#include "input/stream.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/ring_buffer.hpp>
#include <sonar/input.h>

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace sonar::input {

class Input {
  public:
    Input() = default;
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    // Sets the module up from desc; NULL means every default. SL_ERROR_INVALID_ARGUMENT for an invalid desc,
    // SL_ERROR_OUT_OF_MEMORY, SL_ERROR_ALREADY_INITIALIZED. Before anything else; after a failure the object is
    // only fit for destruction. Until it succeeds, every other call fails or does nothing.
    sl_result init(const sl_input_desc* desc);
    uint32_t port_count() const { return port_count_; }

    // ---- Main side ------------------------------------------------------------------------------------------
    sl_input_device device_add(const sl_input_device_desc* desc, uint64_t time_ns);
    sl_result device_remove(sl_input_device device, uint64_t time_ns);
    sl_result device_event(sl_input_device device, const sl_input_event* event);
    void update();
    // Stops every motor the backend was told to run, for shutdown: the backend hears of each one as a stop.
    void stop_rumble();

    sl_result device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns);
    uint32_t device_port(sl_input_device device) const;
    uint32_t port_device_count(uint32_t port) const;
    sl_result port_set_profile(uint32_t port, sl_input_profile profile, uint64_t time_ns);
    sl_result port_set_bindings(uint32_t port, const sl_input_binding* bindings, uint32_t count, uint64_t time_ns);
    uint32_t port_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity) const;
    sl_result port_set_stick(uint32_t port, uint32_t stick, const sl_input_stick_settings* settings, uint64_t time_ns);
    sl_result port_stick(uint32_t port, uint32_t stick, sl_input_stick_settings* out) const;
    sl_result port_set_trigger(uint32_t port, uint32_t trigger, const sl_input_trigger_settings* settings,
                               uint64_t time_ns);
    sl_result port_trigger(uint32_t port, uint32_t trigger, sl_input_trigger_settings* out) const;
    sl_result port_set_rumble_strength(uint32_t port, float strength);
    float port_rumble_strength(uint32_t port) const;

    // ---- Game side ------------------------------------------------------------------------------------------
    void begin_tick(uint64_t deadline_ns);
    void begin_retrace(uint64_t deadline_ns);
    sl_result read(uint32_t port, sl_input_view view, sl_input_state* out) const;
    sl_result gc_read(uint32_t port, sl_input_view view, sl_input_gc_pad* out) const;
    bool port_connected(uint32_t port, sl_input_view view) const;
    sl_result rumble(uint32_t port, sl_input_rumble_command command);

    sl_result record_start(const sl_input_record_desc* desc);
    sl_result record_stop();
    sl_result replay_start(const void* data, size_t size);
    void replay_stop() { player_.stop(); }
    bool replay_active() const { return player_.active(); }

  private:
    static constexpr uint32_t max_devices = 64;

    struct Device {
        sl_input_device_kind kind = SL_INPUT_DEVICE_GAMEPAD;
        uint32_t caps = 0;
        uint64_t backend_id = 0;
        uint64_t persistent_id = 0;
        uint8_t port = SL_INPUT_PORT_NONE;
        DeviceRaw raw;
        ToggleState toggles;
        Contribution contribution;
        // The motor as the backend was last told.
        float rumble_intensity = 0.0f;
        bool rumble_hard = false;
    };

    struct MainPort {
        PortSettings settings;
        uint8_t profile = 0;
        uint32_t devices = 0;
        uint32_t gamepads = 0;
        uint64_t waiting_for = 0; // persistent id of the gamepad that left it, kept until it returns or is given away
        PortState current;        // the state now
        PortState sent;           // the state as of the last event sent
        bool pending = false;     // the queue was full: current and sent differ
        uint64_t pending_time = 0;
        std::atomic<float> rumble_strength{1.0f}; // set on any thread, read by update
    };

    // Main side.
    bool push(MainPort& port, uint8_t port_index, uint64_t time, EventKind kind, uint8_t index, int32_t value);
    void send(uint8_t p, uint64_t time);
    void send_pending();
    void refresh(uint8_t p, uint64_t time);
    void evaluate_device(Device& d);
    void reevaluate_port(uint8_t p, bool reset);
    void attach(Device& d, uint8_t p);
    void detach(Device& d);
    uint8_t choose_port(const sl_input_device_desc& desc) const;
    MainPort* port_at(uint32_t p) { return p < port_count_ ? &ports_[p] : nullptr; }
    const MainPort* port_at(uint32_t p) const { return p < port_count_ ? &ports_[p] : nullptr; }

    // Game side.
    const Event* staged(uint64_t offset);
    void retrace_take(const Event& e);
    const View& view(sl_input_view v) const;

    // ---- Shared -----------------------------------------------------------------------------------------------
    uint32_t port_count_ = 0;
    sl_input_backend backend_ = {};
    SpscRing<Event> queue_;
    std::atomic<uint8_t> rumble_command_[SL_INPUT_MAX_PORTS] = {};

    // ---- Main side --------------------------------------------------------------------------------------------
    HandlePool<Device, 16> devices_{max_devices};
    MainPort ports_[SL_INPUT_MAX_PORTS];
    uint8_t keyboard_port_ = 0;
    uint64_t sent_time_ = 0; // the latest time sent: event times never go back
    bool any_pending_ = false;

    // ---- Game side --------------------------------------------------------------------------------------------
    RingBuffer<Event> staging_; // staging_[0] is event number tick_events_
    uint64_t tick_events_ = 0;  // events the tick view applied
    uint64_t retrace_events_ = 0;
    uint64_t tick_deadline_ = 0;
    View tick_view_;
    View retrace_view_;
    RecordWriter recorder_;
    uint64_t record_base_ = 0; // tick_events_ when recording started
    Player player_;
};

} // namespace sonar::input

namespace sonar {

// Shuts the library's input down, for sl_shutdown.
void input_shutdown();
// Counts the library's input inits, so a backend that keeps devices knows when to add them again. Any thread.
uint64_t input_generation();

// The runtime's partition hooks: sl_input_begin_tick and sl_input_begin_retrace on the library's instance, doing
// nothing while input is not initialized. The runtime calls them under its lock, at each tick boundary: first
// begin_retrace for each retrace the previous tick still held, then begin_tick with the tick's wall_ns, then
// begin_retrace for the new tick's first retrace.
void input_begin_tick(uint64_t deadline_ns);
void input_begin_retrace(uint64_t deadline_ns);

} // namespace sonar
