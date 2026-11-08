// The C API of input.h over the library's one Input.
//
// Every call holds the instance for its length: it counts itself in `users` before it loads the pointer, and a
// shutdown clears the pointer before it waits for `users` to reach zero, so a call on another thread either sees
// no instance or finishes with it before it is freed. sl_shutdown may therefore shut input down while a game
// thread is still inside a call, such as a retrace firing in a wait.
#include "input/input.hpp"
#include "runtime/window.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/settings.h>

#include <atomic>
#include <mutex>
#include <thread>

namespace sonar {
namespace {

using input::Input;

struct State {
    std::mutex lifetime; // init and shutdown, one at a time
    std::atomic<Input*> instance{nullptr};
    std::atomic<uint32_t> users{0};
    std::atomic<uint64_t> generation{0}; // successful inits
};

State& state() {
    static State instance;
    return instance;
}

// The instance for one call, or null before init and after shutdown.
class Use {
  public:
    Use() {
        state().users.fetch_add(1);
        input_ = state().instance.load();
    }
    ~Use() { state().users.fetch_sub(1); }
    Use(const Use&) = delete;
    Use& operator=(const Use&) = delete;

    explicit operator bool() const { return input_ != nullptr; }
    Input* operator->() const { return input_; }

  private:
    Input* input_ = nullptr;
};

// The rumble strength setting (sl_input_settings_bind), looked up by key on each use, as sl_shutdown forgets it.
constexpr const char* rumble_key = "sonar.input.rumble";

// Sets every port's strength to the setting over 100.
void apply_rumble(sl_setting rumble) {
    const float strength = static_cast<float>(sl_settings_get_int(rumble)) / 100.0f;
    Use input;
    if (!input)
        return;
    for (uint32_t port = 0; port < input->port_count(); ++port)
        (void)input->port_set_rumble_strength(port, strength);
}

void rumble_watch(void*, sl_setting setting) {
    const sl_setting rumble = sl_settings_find(rumble_key);
    if (rumble.id != 0 && rumble.id == setting.id)
        apply_rumble(rumble);
}

} // namespace

void input_shutdown() {
    State& s = state();
    std::lock_guard lock(s.lifetime);
    Input* input = s.instance.exchange(nullptr);
    if (!input)
        return;
    while (s.users.load() != 0)
        std::this_thread::yield();
    input->stop_rumble();
    mem_delete(input);
}

uint64_t input_generation() { return state().generation.load(); }

void input_begin_tick(uint64_t deadline_ns) {
    Use input;
    if (input)
        input->begin_tick(deadline_ns);
}

void input_begin_retrace(uint64_t deadline_ns) {
    Use input;
    if (input)
        input->begin_retrace(deadline_ns);
}

} // namespace sonar

using namespace sonar;

extern "C" {

// ---- Lifetime ---------------------------------------------------------------------------------------------------

sl_result sl_input_init(const sl_input_desc* desc) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    State& s = state();
    std::lock_guard lock(s.lifetime);
    if (s.instance.load())
        return SL_ERROR_ALREADY_INITIALIZED;
    // No rumble backend named: the window system's gamepads.
    sl_input_desc d = desc ? *desc : sl_input_desc{};
    if (!d.backend.rumble)
        d.backend = window_input_backend();
    Input* input = mem_new<Input>();
    if (!input)
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result result = input->init(&d);
    if (result != SL_OK) {
        mem_delete(input);
        return result;
    }
    s.instance.store(input);
    s.generation.fetch_add(1);
    return SL_OK;
}

void sl_input_shutdown(void) { input_shutdown(); }

int sl_input_is_initialized(void) {
    Use input;
    return input ? 1 : 0;
}

// ---- Main side --------------------------------------------------------------------------------------------------

sl_input_device sl_input_device_add(const sl_input_device_desc* desc, uint64_t time_ns) {
    Use input;
    return input ? input->device_add(desc, time_ns) : sl_input_device{0};
}

sl_result sl_input_device_remove(sl_input_device device, uint64_t time_ns) {
    Use input;
    return input ? input->device_remove(device, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_device_event(sl_input_device device, const sl_input_event* event) {
    Use input;
    return input ? input->device_event(device, event) : SL_ERROR_NOT_INITIALIZED;
}

void sl_input_update(void) {
    Use input;
    if (input)
        input->update();
}

sl_result sl_input_device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns) {
    Use input;
    return input ? input->device_set_port(device, port, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

uint32_t sl_input_device_port(sl_input_device device) {
    Use input;
    return input ? input->device_port(device) : SL_INPUT_PORT_NONE;
}

uint32_t sl_input_port_count(void) {
    Use input;
    return input ? input->port_count() : 0;
}

uint32_t sl_input_port_device_count(uint32_t port) {
    Use input;
    return input ? input->port_device_count(port) : 0;
}

sl_result sl_input_port_set_profile(uint32_t port, sl_input_profile profile, uint64_t time_ns) {
    Use input;
    return input ? input->port_set_profile(port, profile, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

uint32_t sl_input_default_bindings(sl_input_profile profile, sl_input_binding* out, uint32_t capacity) {
    const input::ProfileDesc* desc = input::find_profile(static_cast<uint32_t>(profile));
    if (!desc)
        return 0;
    for (uint32_t i = 0; out && i < capacity && i < desc->default_binding_count; ++i)
        out[i] = desc->default_bindings[i];
    return desc->default_binding_count;
}

sl_result sl_input_port_set_bindings(uint32_t port, const sl_input_binding* bindings, uint32_t count,
                                     uint64_t time_ns) {
    Use input;
    return input ? input->port_set_bindings(port, bindings, count, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

uint32_t sl_input_port_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity) {
    Use input;
    return input ? input->port_bindings(port, out, capacity) : 0;
}

sl_result sl_input_port_set_stick(uint32_t port, uint32_t stick, const sl_input_stick_settings* settings,
                                  uint64_t time_ns) {
    Use input;
    return input ? input->port_set_stick(port, stick, settings, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_port_stick(uint32_t port, uint32_t stick, sl_input_stick_settings* out) {
    Use input;
    return input ? input->port_stick(port, stick, out) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_port_set_trigger(uint32_t port, uint32_t trigger, const sl_input_trigger_settings* settings,
                                    uint64_t time_ns) {
    Use input;
    return input ? input->port_set_trigger(port, trigger, settings, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_port_trigger(uint32_t port, uint32_t trigger, sl_input_trigger_settings* out) {
    Use input;
    return input ? input->port_trigger(port, trigger, out) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_port_set_rumble_strength(uint32_t port, float strength) {
    Use input;
    return input ? input->port_set_rumble_strength(port, strength) : SL_ERROR_NOT_INITIALIZED;
}

float sl_input_port_rumble_strength(uint32_t port) {
    Use input;
    return input ? input->port_rumble_strength(port) : 0.0f;
}

sl_result sl_input_settings_bind(void) {
    if (!sl_is_initialized() || !sl_input_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (!sl_settings_find(rumble_key).id) {
        sl_setting_desc desc{};
        desc.key = rumble_key;
        desc.type = SL_SETTING_INT;
        desc.apply = SL_SETTING_APPLY_NOW;
        desc.label = "Rumble strength";
        desc.default_int = 100;
        desc.min_int = 0;
        desc.max_int = 100;
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    // Taken out and put back, the watch is installed once, though an earlier bind failed before installing it.
    (void)sl_settings_remove_watch(rumble_watch, nullptr);
    if (const sl_result result = sl_settings_add_watch(rumble_watch, nullptr); result != SL_OK)
        return result;
    apply_rumble(sl_settings_find(rumble_key));
    return SL_OK;
}

// ---- Game side --------------------------------------------------------------------------------------------------

void sl_input_begin_tick(uint64_t deadline_ns) { input_begin_tick(deadline_ns); }

void sl_input_begin_retrace(uint64_t deadline_ns) { input_begin_retrace(deadline_ns); }

sl_result sl_input_read(uint32_t port, sl_input_view view, sl_input_state* out) {
    Use input;
    if (input)
        return input->read(port, view, out);
    if (out)
        *out = sl_input_state{};
    return SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_gc_read(uint32_t port, sl_input_view view, sl_input_gc_pad* out) {
    Use input;
    if (input)
        return input->gc_read(port, view, out);
    if (out)
        *out = sl_input_gc_pad{};
    return SL_ERROR_NOT_INITIALIZED;
}

int sl_input_port_connected(uint32_t port, sl_input_view view) {
    Use input;
    return input && input->port_connected(port, view) ? 1 : 0;
}

sl_result sl_input_rumble(uint32_t port, sl_input_rumble_command command) {
    Use input;
    return input ? input->rumble(port, command) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_record_start(const sl_input_record_desc* desc) {
    Use input;
    return input ? input->record_start(desc) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_record_stop(void) {
    Use input;
    return input ? input->record_stop() : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_replay_start(const void* data, size_t size) {
    Use input;
    return input ? input->replay_start(data, size) : SL_ERROR_NOT_INITIALIZED;
}

void sl_input_replay_stop(void) {
    Use input;
    if (input)
        input->replay_stop();
}

int sl_input_replay_active(void) {
    Use input;
    return input && input->replay_active() ? 1 : 0;
}

} // extern "C"
