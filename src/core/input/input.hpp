// SPDX-License-Identifier: GPL-3.0-or-later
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
// Settings. A recording holds the TICK settings (settings.h) with the tick boundary each change applied at, and a
// replay hands them back there; a device script's set steps fall due at their tick's boundary. The runtime calls
// the boundary hooks (input_boundary_before and _after), and input_api.cpp moves the values between this class
// and the settings store, outside it.
//
// Locking. The game side's recording, replay and script state is under one mutex: in real time a tick boundary
// runs outside the runtime's lock, so a retrace may begin on another thread meanwhile. Lock order: the runtime's,
// then this one, then the settings store's.
//
// The methods are the C API's functions without the sl_input_ prefix, with the same arguments, results and thread
// rules (input.h). init() comes first, once; after it, only loading a script, starting a recording or a replay,
// and a boundary that writes a recording's SETTINGS record allocate. The library's one instance lives in
// input_api.cpp; tests may make their own.
#pragma once

#include "input/bindings.hpp"
#include "input/replay.hpp"
#include "input/stream.hpp"

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/handle_pool.hpp>
#include <sonar/rate.h>
#include <sonar/base/ring_buffer.hpp>
#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/input.h>
#include <sonar/dev/input_script.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <span>
#include <string_view>

namespace sonar::input {

class SyntheticBackend;

#if defined(SL_COMPILER_MSVC)
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier: holds SpscRing
#endif

class Input {
  public:
    Input() = default;
    ~Input();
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
    sl_result device_pulse_rumble(sl_input_device device, float intensity, uint32_t duration_ms, uint64_t now_ns = 0);
    void update(uint64_t now_ns = 0);
    // Stops every motor the backend was told to run, for shutdown: the backend hears of each one as a stop.
    void stop_rumble();

    // sl_input_set_seating and sl_input_get_seating. request_seating asks for a seating from any thread, for a
    // setting's watch: the next update() sets it at the latest time sent, unless a script is loaded.
    sl_result set_seating(uint32_t seating, uint64_t time_ns);
    sl_input_seating seating() const { return static_cast<sl_input_seating>(seating_); }
    void request_seating(sl_input_seating seating) {
        seating_request_.store(static_cast<uint8_t>(seating), std::memory_order_release);
    }
    sl_result device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns);
    sl_result port_swap(uint32_t a, uint32_t b, uint64_t time_ns);
    sl_result split_shared_port(uint32_t port, uint64_t time_ns, sl_input_device* moved_device, uint32_t* target_port);
    uint32_t device_port(sl_input_device device) const;
    // sl_input_device_list and sl_input_device_get_info.
    uint32_t device_list(sl_input_device* out, uint32_t capacity) const;
    bool device_info(sl_input_device device, sl_input_device_info& out) const;
    sl_result device_set_controller_type(sl_input_device device, sl_input_controller_type type);
    void device_mark_platform(sl_input_device device, uint64_t time_ns);
    void set_settings_bound(bool bound, uint64_t time_ns);
    void refresh_type_defaults(uint64_t time_ns);
    uint32_t effective_bindings(sl_input_device device, sl_input_binding* out, uint32_t capacity) const;
    uint32_t port_device_count(uint32_t port) const;
    sl_result port_set_profile(uint32_t port, sl_input_profile profile, uint64_t time_ns);
    sl_result port_set_bindings(uint32_t port, const sl_input_binding* bindings, uint32_t count, uint64_t time_ns);
    uint32_t port_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity) const;
    // sl_input_device_set_bindings and sl_input_device_get_bindings: a device's own bindings, which it uses on a
    // port of their profile in place of the port's.
    sl_result device_set_bindings(sl_input_device device, sl_input_profile profile, const sl_input_binding* bindings,
                                  uint32_t count, uint64_t time_ns);
    uint32_t device_bindings(sl_input_device device, sl_input_profile* profile, sl_input_binding* out,
                             uint32_t capacity) const;
    sl_result port_set_stick(uint32_t port, uint32_t stick, const StickSettings* settings, uint64_t time_ns);
    sl_result port_stick(uint32_t port, uint32_t stick, StickSettings* out) const;
    sl_result port_set_trigger(uint32_t port, uint32_t trigger, const TriggerSettings* settings, uint64_t time_ns);
    sl_result port_trigger(uint32_t port, uint32_t trigger, TriggerSettings* out) const;
    sl_result port_set_rumble_strength(uint32_t port, float strength);
    float port_rumble_strength(uint32_t port) const;
    // Devices added and not removed.
    uint32_t device_count() const { return devices_.size(); }
    // Room left in the queue to the game side, for a script's events.
    size_t queue_free() const { return queue_.capacity() - queue_.size_approx(); }

    // ---- Game side ------------------------------------------------------------------------------------------
    void begin_tick(uint64_t deadline_ns);
    void begin_retrace(uint64_t deadline_ns);
    sl_result read(uint32_t port, sl_input_view view, sl_input_state* out) const;
    sl_result gc_read(uint32_t port, sl_input_view view, sl_input_gc_pad* out) const;
    bool port_connected(uint32_t port, sl_input_view view) const;
    sl_result rumble(uint32_t port, sl_input_rumble_command command);

    // Recording. record_start also takes the start block's bytes from its chunk count on, and the settings index
    // its SETS reached (settings_tick_values), from which record_boundary goes on.
    sl_result record_start(const sl_input_record_desc* desc, std::span<const uint8_t> start_block = {},
                           uint32_t settings_since = 0);
    // Ends the recording now, or with `at_boundary` at the next record_boundary.
    sl_result record_stop(bool at_boundary = false);
    // sl_input_record_get_state. Any thread.
    sl_input_record_state record_state() const;
    // At a tick boundary, after settings_apply(TICK): while recording, writes the SETTINGS record `collect` fills,
    // then END when a stop waits. `collect` appends key and value strings to `out` and counts the pairs, from the
    // settings index it is given, which it moves on; false when out of memory, which fails the recording. It runs
    // under this class's lock and must not call input.
    using CollectFn = bool (*)(void* user, uint32_t& since, ByteWriter& out, uint64_t& count);
    void record_boundary(CollectFn collect, void* user);
    // When the runtime stops: a stop waiting for a boundary that won't come ends the recording now.
    void record_end_waiting();

    // Replay. `begin`, when given, runs under this class's lock once the player has started, and turns the replay
    // layer on: a result other than SL_OK stops the replay, and replay_start returns it.
    using ReplayBegin = sl_result (*)(void* user, Player& player);
    sl_result replay_start(const void* data, size_t size, ReplayBegin begin = nullptr, void* user = nullptr);
    // Stops the replay; the layer, if on, ends at the next replay_boundary. replay_close stops it and turns the
    // layer off at once: true when the layer was on.
    void replay_stop();
    bool replay_close();
    bool replay_active() const;
    // At a tick boundary, before settings_apply(TICK). `keep` while the layer is on and the replay runs, having
    // given `fn` the settings of the tick it published last (Player::boundary_settings); `end` once the replay has
    // ended, turning the layer off; `none` without the layer.
    enum class Layer : uint8_t { none, keep, end };
    Layer replay_boundary(PairFn fn, void* user);

    // Device scripts. script_set loads the set steps, each with the virtual time of its retrace, and marks the
    // script loaded; the device steps reach the main side through the C API. The steps are kept until the module
    // stops. script_due gives the set steps that fall due at a tick boundary, those up to the tick's deadline, as
    // a range of indexes into script_step; they stay valid while the module lives.
    struct SetStep {
        uint64_t time_ns = 0;
        String key; // empty for a close or a size step
        String value;
        uint32_t width = 0, height = 0; // a size step's; 0 for the others
    };
    void script_set(Vector<SetStep>&& steps, sl_rate video_rate, SyntheticBackend* deferred_backend = nullptr);
    void script_pump(uint64_t deadline_ns);
    bool script_loaded() const { return script_loaded_.load(std::memory_order_acquire); }
    sl_rate script_rate() const;
    void script_due(size_t& begin, size_t& end);
    const SetStep& script_step(size_t index) const { return set_steps_[index]; }
    // A script's close step, made at its boundary, for the window's pump to take as the platform's quit.
    void script_close() { script_close_.store(true, std::memory_order_release); }
    bool take_script_close() { return script_close_.exchange(false, std::memory_order_acq_rel); }
    // A script's size step, made at its boundary, for the window's pump to ask of the bound window: the last made.
    void script_size(uint32_t width, uint32_t height) {
        script_size_.store(uint64_t{width} << 32 | height, std::memory_order_release);
    }
    bool take_script_size(uint32_t& width, uint32_t& height) {
        const uint64_t size = script_size_.exchange(0, std::memory_order_acq_rel);
        width = static_cast<uint32_t>(size >> 32);
        height = static_cast<uint32_t>(size);
        return size != 0;
    }

  private:
    static constexpr uint32_t max_devices = 64;

    struct Device {
        sl_input_device_kind kind = SL_INPUT_DEVICE_GAMEPAD;
        uint32_t caps = 0;
        uint64_t backend_id = 0;
        uint64_t persistent_id = 0;
        uint8_t port = SL_INPUT_PORT_NONE;
        uint64_t order = 0; // when it was added, counting devices
        uint64_t last_event_ns = 0;
        uint64_t last_event_seq = 0;
        bool platform_device = false;
        char name[SL_INPUT_DEVICE_NAME_SIZE] = {};
        char product[SL_INPUT_DEVICE_NAME_SIZE] = {};
        sl_input_controller_type detected_type = SL_INPUT_CONTROLLER_UNKNOWN;
        sl_input_controller_type override_type = SL_INPUT_CONTROLLER_UNKNOWN;
        DeviceRaw raw;
        ToggleState toggles;
        Contribution contribution;
        // Its own bindings, used on a port whose profile is own_profile; SL_INPUT_PROFILE_NONE: the port's.
        uint8_t own_profile = SL_INPUT_PROFILE_NONE;
        uint32_t own_count = 0;
        sl_input_binding own[SL_INPUT_MAX_BINDINGS] = {};
        // The motor as the backend was last told.
        float rumble_intensity = 0.0f;
        bool rumble_hard = false;
        // One-shot identification rumble pulse (host clock ns, main thread only).
        uint64_t pulse_until_ns = 0;
        float pulse_intensity = 0.0f;
    };

    struct MainPort {
        PortSettings settings;
        uint8_t profile = 0;
        bool custom_bindings = false;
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
    // The bindings a device uses on port p: its own when their profile is the port's, else its controller-type
    // defaults for a bound desktop platform gamepad, else the port's.
    bool uses_type_defaults(const Device& d, uint8_t p) const;
    const sl_input_binding* bindings_of(const Device& d, uint8_t p, uint32_t& count) const;
    void evaluate_device(Device& d);
    void reevaluate_port(uint8_t p, bool reset);
    void attach(Device& d, uint8_t p);
    void detach(Device& d);
    // The port a device takes as it is added, or as plug seats it.
    uint8_t choose_port(sl_input_device_kind kind, uint64_t persistent_id) const;
    // By press: the port a keyboard claimed, which keyboards and mice join, and the port a press claims.
    uint8_t keyboard_seat() const;
    uint8_t free_seat() const;
    bool nobody_seated() const;
    bool reads(const Device& d, uint8_t p, uint8_t kind, uint16_t code) const;
    void claim(Device& d);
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
    uint8_t seating_ = SL_INPUT_SEATING_PLUG;
    static constexpr uint8_t no_request = 0xFF;
    std::atomic<uint8_t> seating_request_{no_request};
    uint64_t added_ = 0;        // devices added, for their order
    uint64_t activity_seq_ = 0; // fresh press counter, for tie-breaking last activity
    uint64_t sent_time_ = 0;    // the latest time sent: event times never go back
    bool any_pending_ = false;
    bool settings_bound_ = false;
    // Deferred synthetic backend for `seats shared` scripts, pumped lazily as ticks/retraces advance so runtime
    // port splits reroute subsequent scripted events cleanly. Null outside shared-seat scripts (zero lock overhead).
    std::atomic<SyntheticBackend*> script_backend_{nullptr};
    mutable std::recursive_mutex script_mutex_;

    struct ScriptLock {
        std::recursive_mutex* mutex = nullptr;
        explicit ScriptLock(const Input& in) {
            if (in.script_backend_.load(std::memory_order_acquire) != nullptr) {
                mutex = &in.script_mutex_;
                mutex->lock();
            }
        }
        ~ScriptLock() {
            if (mutex)
                mutex->unlock();
        }
        ScriptLock(const ScriptLock&) = delete;
        ScriptLock& operator=(const ScriptLock&) = delete;
    };

    // ---- Game side --------------------------------------------------------------------------------------------
    RingBuffer<Event> staging_; // staging_[0] is event number tick_events_
    uint64_t tick_events_ = 0;  // events the tick view applied
    uint64_t retrace_events_ = 0;
    uint64_t tick_deadline_ = 0;
    View tick_view_;
    View retrace_view_;
    // Recording, replay and scripts, under game_mutex_ but for the atomics.
    mutable std::mutex game_mutex_;
    RecordWriter recorder_;
    uint64_t record_base_ = 0; // tick_events_ when recording started
    enum RecordStatus : uint8_t { record_none, record_running, record_ending, record_ok, record_failed };
    std::atomic<uint8_t> record_status_{record_none};
    bool record_stop_pending_ = false;
    uint32_t record_settings_since_ = 0;
    ByteBuffer record_settings_; // a SETTINGS record's pairs
    Player player_;
    bool replay_layer_ = false;
    std::atomic<bool> script_loaded_{false};
    sl_rate script_rate_ = {};
    Vector<SetStep> set_steps_;
    std::atomic<bool> script_close_{false};
    std::atomic<uint64_t> script_size_{0}; // width << 32 | height; 0 while none waits
    size_t set_next_ = 0;
};

} // namespace sonar::input

#if defined(SL_COMPILER_MSVC)
#pragma warning(pop)
#endif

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
// The runtime's tick boundary hooks, around settings_apply(TICK), outside the runtime's lock (runtime_api.cpp):
// before, the replay's settings of the tick and the script's set steps due; after, the recording's SETTINGS
// record, then its END when a stop waits.
void input_boundary_before();
void input_boundary_after();
// The runtime's stop, once no boundary runs: a recording's stop that waits ends without a last SETTINGS record, and a
// replay that ended closes its settings layer, as the next boundary would have.
void input_runtime_stopped();
// Whether a script's close step was made since the last call, for the window's pump: once each.
bool input_take_script_close();
// Whether a script's size step was made since the last call, and the last one's size, for the window's pump.
bool input_take_script_size(uint32_t& width, uint32_t& height);
// sl_input_script_is_loaded and its video rate, for sl_runtime_start. False, leaving `rate` alone, without a script.
bool input_script_rate(sl_rate& rate);
// Marks a device added by the window/platform layer so bound desktop runs apply controller-type default layouts.
void input_mark_platform_device(sl_input_device device, uint64_t time_ns);
// Effective bindings currently driving `device` (own bindings, controller-type defaults, or port bindings).
uint32_t input_effective_bindings(sl_input_device device, sl_input_binding* out, uint32_t capacity);

} // namespace sonar
