// SPDX-License-Identifier: GPL-3.0-or-later
// The C API of input.h over the library's one Input.
//
// Every call holds the instance for its length: it counts itself in `users` before it loads the pointer, and a
// shutdown clears the pointer before it waits for `users` to reach zero, so a call on another thread either sees
// no instance or finishes with it before it is freed. sl_shutdown may therefore shut input down while a game
// thread is still inside a call, such as a retrace firing in a wait.
#include "dump/image.hpp"
#include "fs/file_system.hpp"
#include "input/input.hpp"
#include "input/profile.hpp"
#include "input/script.hpp"
#include "input/synthetic_backend.hpp"
#include "log/log.hpp"
#include "os/cpu.hpp"
#include "runtime/settings.hpp"
#include "runtime/window.hpp"

#include <sonar/dev/input_script.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/runtime.h>
#include <sonar/settings.h>

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <iterator>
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
    Input& operator*() const { return *input_; }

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

// The seating setting: its choices in the overlay's order, and the seating each names.
constexpr const char* seats_key = "sonar.input.seats";
constexpr const char* seats_names[] = {"press", "plug"};
constexpr const char* seats_labels[] = {"First to press Start or Enter", "As plugged in"};
constexpr sl_input_seating seats_values[] = {SL_INPUT_SEATING_PRESS, SL_INPUT_SEATING_PLUG};

// Asks for the setting's seating, which the next sl_input_update sets, as a watch may run on any thread; on the main
// thread, `now` sets it at once. A loaded script keeps its own.
void apply_seats(sl_setting seats, bool now) {
    const uint32_t index = sl_settings_get_choice(seats);
    Use input;
    if (!input || index >= std::size(seats_values) || input->script_loaded())
        return;
    input->request_seating(seats_values[index]);
    if (now)
        input->update();
}

void rumble_watch(void*, sl_setting setting) {
    const sl_setting rumble = sl_settings_find(rumble_key);
    if (rumble.id != 0 && rumble.id == setting.id)
        apply_rumble(rumble);
    const sl_setting seats = sl_settings_find(seats_key);
    if (seats.id != 0 && seats.id == setting.id)
        apply_seats(seats, false);
}

constexpr const char* log_module = "input";

// ---- Recording: the start block and the settings ----------------------------------------------------------------

// Key and value strings appended to a writer, counted.
struct PairWriter {
    input::ByteWriter* out;
    uint64_t count = 0;
};

void write_pair(void* user, std::string_view key, std::string_view value) {
    PairWriter& pairs = *static_cast<PairWriter*>(user);
    pairs.out->string(key);
    pairs.out->string(value);
    ++pairs.count;
}

// The TICK settings a boundary changed, for Input::record_boundary.
bool collect_settings(void*, uint32_t& since, input::ByteWriter& out, uint64_t& count) {
    PairWriter pairs{&out};
    const bool ok = settings_tick_values(false, since, write_pair, &pairs);
    count = pairs.count;
    return ok;
}

// The names sl_save_list gives, each with its terminator.
struct SaveNames {
    ByteBuffer bytes;
    bool out_of_memory = false;
    static int add(void* user, const char* name) {
        auto& self = *static_cast<SaveNames*>(user);
        if (self.bytes.append(name, std::strlen(name) + 1))
            return 0;
        self.out_of_memory = true;
        return 1;
    }
};

// A SAVE chunk's body: every save in `store`, in sl_save_list's order, as sl_save_export gives it.
sl_result write_saves(sl_save_store store, ByteBuffer& body) {
    SaveNames names;
    if (const sl_result result = sl_save_list(store, SaveNames::add, &names); result != SL_OK)
        return result;
    if (names.out_of_memory)
        return SL_ERROR_OUT_OF_MEMORY;
    Vector<std::string_view> list;
    for (size_t at = 0; at < names.bytes.size();) {
        const std::string_view name(reinterpret_cast<const char*>(names.bytes.data()) + at);
        if (!list.push_back(name))
            return SL_ERROR_OUT_OF_MEMORY;
        at += name.size() + 1;
    }
    input::ByteWriter w(body);
    w.varint(list.size());
    ByteBuffer container;
    for (const std::string_view name : list) {
        size_t size = 0;
        if (const sl_result result = sl_save_export(store, name.data(), nullptr, 0, &size); result != SL_OK)
            return result;
        if (!container.resize(size))
            return SL_ERROR_OUT_OF_MEMORY;
        if (const sl_result result = sl_save_export(store, name.data(), container.data(), size, &size); result != SL_OK)
            return result;
        w.string(name);
        w.varint(size);
        w.bytes({container.data(), size});
    }
    return w.ok() ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

// The start block (replay.hpp) from what the library knows, and the settings index its SETS reached.
// SL_ERROR_OUT_OF_MEMORY, or the save store's error.
sl_result write_start_block(const sl_input_record_desc& desc, ByteBuffer& block, uint32_t& since) {
    ByteBuffer program;
    {
        ProgramNames names;
        log_program(names);
        input::ByteWriter w(program);
        w.varint(sl_get_version());
        w.string(names.app);
        w.string(names.port_version);
        w.string(names.package_version);
        dump::ImageLayout layout;
        if (dump::image_layout(layout))
            w.bytes({layout.build_id, layout.build_id_size});
        if (!w.ok())
            return SL_ERROR_OUT_OF_MEMORY;
    }
    ByteBuffer packages;
    {
        Vector<fs::FileSystem::MountedPackage> mounted;
        if (fs::global_file_system().mounted_packages(mounted) != SL_OK)
            return SL_ERROR_OUT_OF_MEMORY;
        input::ByteWriter w(packages);
        w.varint(mounted.size());
        for (const fs::FileSystem::MountedPackage& package : mounted) {
            w.string(package.name);
            w.string(package.importer);
            w.varint(package.importer_version);
            w.u64(package.tables_hash);
        }
        if (!w.ok())
            return SL_ERROR_OUT_OF_MEMORY;
    }
    ByteBuffer calendar;
    sl_os_calendar start;
    const bool has_calendar = os::start_calendar(start);
    if (has_calendar) {
        input::ByteWriter w(calendar);
        w.zigzag(start.year);
        for (const int32_t field : {start.month, start.day, start.hour, start.minute, start.second, start.millisecond,
                                    start.microsecond, start.weekday, start.year_day})
            w.varint(static_cast<uint32_t>(field));
        if (!w.ok())
            return SL_ERROR_OUT_OF_MEMORY;
    }
    ByteBuffer settings;
    {
        ByteBuffer pair_bytes;
        input::ByteWriter pairs_out(pair_bytes);
        PairWriter pairs{&pairs_out};
        if (!settings_tick_values(true, since, write_pair, &pairs) || !pairs_out.ok())
            return SL_ERROR_OUT_OF_MEMORY;
        input::ByteWriter w(settings);
        w.varint(pairs.count);
        w.bytes({pair_bytes.data(), pair_bytes.size()});
        if (!w.ok())
            return SL_ERROR_OUT_OF_MEMORY;
    }
    ByteBuffer port;
    if (desc.port_data_size != 0) {
        input::ByteWriter w(port);
        w.bytes({static_cast<const uint8_t*>(desc.port_data), desc.port_data_size});
        if (!w.ok())
            return SL_ERROR_OUT_OF_MEMORY;
    }

    ByteBuffer saves;
    const bool has_saves = desc.saves.id != 0;
    if (has_saves)
        if (const sl_result result = write_saves(desc.saves, saves); result != SL_OK)
            return result;

    input::ByteWriter w(block);
    w.varint(3u + (has_calendar ? 1u : 0u) + (desc.port_data_size != 0 ? 1u : 0u) + (has_saves ? 1u : 0u));
    w.chunk(input::chunk_program, program);
    w.chunk(input::chunk_packages, packages);
    if (has_calendar)
        w.chunk(input::chunk_calendar, calendar);
    w.chunk(input::chunk_settings, settings);
    if (desc.port_data_size != 0)
        w.chunk(input::chunk_port, port);
    if (has_saves)
        w.chunk(input::chunk_saves, saves);
    return w.ok() ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

// ---- Replay: the start and the settings layer --------------------------------------------------------------------

void replay_pair(void*, std::string_view key, std::string_view value) { settings_replay_set(key, value); }

// Whether a recorded package is mounted under its name as it was recorded.
bool package_mounted(void* user, const input::RecordedPackage& package) {
    const auto& mounted = *static_cast<const Vector<fs::FileSystem::MountedPackage>*>(user);
    for (const fs::FileSystem::MountedPackage& m : mounted) {
        if (package.name != m.name)
            continue;
        if (package.importer == m.importer && package.importer_version == m.importer_version &&
            package.tables_hash == m.tables_hash)
            return true;
        SL_ERROR(log_module,
                 "replay: package \"%s\" is %s %u, tables %016llx; the recording's was %.*s %u, tables %016llx", m.name,
                 m.importer, m.importer_version, static_cast<unsigned long long>(m.tables_hash),
                 static_cast<int>(package.importer.size()), package.importer.data(), package.importer_version,
                 static_cast<unsigned long long>(package.tables_hash));
        return false;
    }
    SL_ERROR(log_module, "replay: package \"%.*s\" is not mounted", static_cast<int>(package.name.size()),
             package.name.data());
    return false;
}

void warn_other_program(const input::RecordStart& start) {
    ProgramNames names;
    log_program(names);
    dump::ImageLayout layout;
    const std::span<const uint8_t> build = dump::image_layout(layout)
                                               ? std::span<const uint8_t>{layout.build_id, layout.build_id_size}
                                               : std::span<const uint8_t>{};
    const bool same_build = build.size() == start.build_id.size() &&
                            (build.empty() || std::memcmp(build.data(), start.build_id.data(), build.size()) == 0);
    if (start.library_version == sl_get_version() && start.app == names.app &&
        start.port_version == names.port_version && start.package_version == names.package_version && same_build)
        return;
    SL_WARN(log_module,
            "replay: recorded by %.*s %.*s (package %.*s, sonarlib %u.%u.%u%s); this is %s %s (package %s, sonarlib "
            "%s): it may play differently",
            static_cast<int>(start.app.size()), start.app.data(), static_cast<int>(start.port_version.size()),
            start.port_version.data(), static_cast<int>(start.package_version.size()), start.package_version.data(),
            unsigned{SL_VERSION_GET_MAJOR(start.library_version)},
            unsigned{SL_VERSION_GET_MINOR(start.library_version)},
            unsigned{SL_VERSION_GET_PATCH(start.library_version)}, same_build ? "" : ", another build", names.app,
            names.port_version, names.package_version, sl_get_version_string());
}

// Input::replay_start's begin: checks the packages and the program, then turns the settings layer on with the
// start's settings, and before the runtime runs those of the tick the recording started in. `user` is a bool,
// true while the runtime runs.
sl_result begin_replay(void* user, input::Player& player) {
    const input::RecordStart& start = player.start_block();
    if (start.has_packages) {
        Vector<fs::FileSystem::MountedPackage> mounted;
        if (fs::global_file_system().mounted_packages(mounted) != SL_OK)
            return SL_ERROR_OUT_OF_MEMORY;
        if (!input::read_packages(start.packages, start.package_count, package_mounted, &mounted))
            return SL_ERROR_VERSION_MISMATCH;
    }
    if (start.has_program)
        warn_other_program(start);
    if (!player.counts().complete)
        SL_WARN(log_module,
                "replay: the recording was cut short: the run that wrote it did not end it. It holds %llu ticks",
                static_cast<unsigned long long>(player.counts().ticks));
    settings_replay_begin();
    if (start.has_settings)
        input::read_pairs(start.settings, start.setting_count, replay_pair, nullptr);
    if (!*static_cast<const bool*>(user))
        (void)player.boundary_settings(replay_pair, nullptr);
    return SL_OK;
}

// Turns a replay's settings layer off at once, with the runtime stopped, or at its next boundary.
void close_replay(Input& input) {
    if (!input.replay_close())
        return;
    settings_replay_end();
    if (!sl_runtime_is_running())
        settings_apply(SL_SETTING_APPLY_TICK);
}

void copy_name(char (&out)[SL_INPUT_REPLAY_NAME_SIZE], std::string_view name) {
    std::memcpy(out, name.data(), name.size());
    out[name.size()] = '\0';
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
    close_replay(*input);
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

void input_boundary_before() {
    Use input;
    if (!input)
        return;
    if (input->replay_boundary(replay_pair, nullptr) == Input::Layer::end)
        settings_replay_end();
    size_t begin = 0;
    size_t end = 0;
    input->script_due(begin, end);
    for (size_t i = begin; i < end; ++i) {
        const Input::SetStep& step = input->script_step(i);
        if (step.key.empty()) {
            input->script_close();
            continue;
        }
        if (const sl_result result = sl_settings_set_text(sl_settings_find(step.key.c_str()), step.value.c_str());
            result != SL_OK)
            SL_WARN(log_module, "script: set %s=%s failed (%d)", step.key.c_str(), step.value.c_str(), result);
    }
}

bool input_take_script_close() {
    Use input;
    return input && input->take_script_close();
}

void input_boundary_after() {
    Use input;
    if (input)
        input->record_boundary(collect_settings, nullptr);
}

void input_runtime_stopped() {
    Use input;
    if (!input)
        return;
    input->record_end_waiting();
    if (!input->replay_active())
        close_replay(*input);
}

bool input_script_rate(sl_rate& rate) {
    Use input;
    if (!input || !input->script_loaded())
        return false;
    rate = input->script_rate();
    return true;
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
    sl_input_desc scratch;
    const sl_input_desc defaults{};
    desc = desc ? SL_SIZED_READ(sl_input_desc, desc, &scratch) : &defaults;
    if (!desc)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_input_desc d = *desc;
    // No rumble backend named: the window system's gamepads.
    sl_input_backend backend_scratch;
    if (d.backend && !(d.backend = SL_SIZED_READ(sl_input_backend, d.backend, &backend_scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_input_backend window_backend = window_input_backend();
    if (!d.backend || !d.backend->rumble)
        d.backend = &window_backend;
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
    sl_input_device_desc scratch;
    if (!input || !desc || !(desc = SL_SIZED_READ_GROWN(sl_input_device_desc, name, desc, &scratch)))
        return sl_input_device{0};
    return input->device_add(desc, time_ns);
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

uint32_t sl_input_device_get_port(sl_input_device device) {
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

sl_result sl_input_set_seating(sl_input_seating seating, uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    // Read as an integer: a C caller may store any value in the enum, which C++ may not load as the enum.
    uint32_t value;
    static_assert(sizeof seating == sizeof value);
    std::memcpy(&value, &seating, sizeof value);
    return input->set_seating(value, time_ns);
}

sl_input_seating sl_input_get_seating(void) {
    Use input;
    return input ? input->seating() : SL_INPUT_SEATING_PLUG;
}

sl_result sl_input_device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns) {
    Use input;
    return input ? input->device_set_port(device, port, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_port_swap(uint32_t a, uint32_t b, uint64_t time_ns) {
    Use input;
    return input ? input->port_swap(a, b, time_ns) : SL_ERROR_NOT_INITIALIZED;
}

uint32_t sl_input_device_list(sl_input_device* out, uint32_t capacity) {
    Use input;
    return input ? input->device_list(out, capacity) : 0;
}

sl_result sl_input_device_get_info(sl_input_device device, sl_input_device_info* out) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !SL_SIZED_CHECK(sl_input_device_info, out))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_input_device_info info{};
    if (!input->device_info(device, info))
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_SIZED_WRITE(sl_input_device_info, out, info) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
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

uint32_t sl_input_port_get_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity) {
    Use input;
    return input ? input->port_bindings(port, out, capacity) : 0;
}

sl_result sl_input_port_set_stick(uint32_t port, uint32_t stick, const sl_input_stick_settings* settings,
                                  uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_stick_settings scratch;
    if (!settings || !(settings = SL_SIZED_READ(sl_input_stick_settings, settings, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    input::StickSettings s{};
    s.deadzone = settings->deadzone;
    s.saturation = settings->saturation;
    s.octagonal_gate = settings->octagonal_gate;
    s.origin_x = settings->origin_x;
    s.origin_y = settings->origin_y;
    return input->port_set_stick(port, stick, &s, time_ns);
}

sl_result sl_input_port_get_stick(uint32_t port, uint32_t stick, sl_input_stick_settings* out) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !SL_SIZED_CHECK(sl_input_stick_settings, out))
        return SL_ERROR_INVALID_ARGUMENT;
    input::StickSettings s{};
    if (const sl_result result = input->port_stick(port, stick, &s); result != SL_OK)
        return result;
    sl_input_stick_settings value{};
    value.deadzone = s.deadzone;
    value.saturation = s.saturation;
    value.octagonal_gate = s.octagonal_gate;
    value.origin_x = s.origin_x;
    value.origin_y = s.origin_y;
    (void)SL_SIZED_WRITE(sl_input_stick_settings, out, value); // checked above
    return SL_OK;
}

sl_result sl_input_port_set_trigger(uint32_t port, uint32_t trigger, const sl_input_trigger_settings* settings,
                                    uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_trigger_settings scratch;
    if (!settings || !(settings = SL_SIZED_READ(sl_input_trigger_settings, settings, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    const input::TriggerSettings s{settings->deadzone, settings->saturation, settings->click};
    return input->port_set_trigger(port, trigger, &s, time_ns);
}

sl_result sl_input_port_get_trigger(uint32_t port, uint32_t trigger, sl_input_trigger_settings* out) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !SL_SIZED_CHECK(sl_input_trigger_settings, out))
        return SL_ERROR_INVALID_ARGUMENT;
    input::TriggerSettings s{};
    if (const sl_result result = input->port_trigger(port, trigger, &s); result != SL_OK)
        return result;
    sl_input_trigger_settings value{};
    value.deadzone = s.deadzone;
    value.saturation = s.saturation;
    value.click = s.click;
    (void)SL_SIZED_WRITE(sl_input_trigger_settings, out, value); // checked above
    return SL_OK;
}

float sl_input_port_get_rumble_strength(uint32_t port) {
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
        desc.unit = "%";
        desc.zero_label = "Off";
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    if (!sl_settings_find(seats_key).id) {
        sl_setting_desc desc{};
        desc.key = seats_key;
        desc.type = SL_SETTING_CHOICE;
        desc.apply = SL_SETTING_APPLY_NOW;
        desc.label = "Players join";
        desc.help = "Which controller is which player: the first to press Start, or Enter on a keyboard, or as each is "
                    "plugged in";
        desc.choices = seats_names;
        desc.choice_count = static_cast<uint32_t>(std::size(seats_names));
        desc.choice_labels = seats_labels;
        desc.default_int = 0;
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    // Taken out and put back, the watch is installed once, though an earlier bind failed before installing it.
    (void)sl_settings_remove_watch(rumble_watch, nullptr);
    if (const sl_result result = sl_settings_add_watch(rumble_watch, nullptr); result != SL_OK)
        return result;
    apply_rumble(sl_settings_find(rumble_key));
    // Before the window's devices join input, which they do at its next pump.
    apply_seats(sl_settings_find(seats_key), true);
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

int sl_input_port_is_connected(uint32_t port, sl_input_view view) {
    Use input;
    return input && input->port_connected(port, view) ? 1 : 0;
}

sl_result sl_input_rumble(uint32_t port, sl_input_rumble_command command) {
    Use input;
    return input ? input->rumble(port, command) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_input_record_start(const sl_input_record_desc* desc) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_record_desc scratch;
    if (desc)
        desc = SL_SIZED_READ(sl_input_record_desc, desc, &scratch);
    if (!desc || !desc->write || (desc->port_data_size != 0 && !desc->port_data))
        return SL_ERROR_INVALID_ARGUMENT;
    ByteBuffer block;
    uint32_t since = 0;
    if (const sl_result result = write_start_block(*desc, block, since); result != SL_OK)
        return result;
    return input->record_start(desc, {block.data(), block.size()}, since);
}

sl_result sl_input_record_stop(void) {
    Use input;
    return input ? input->record_stop(sl_runtime_is_running() != 0) : SL_ERROR_NOT_INITIALIZED;
}

sl_input_record_state sl_input_record_get_state(void) {
    Use input;
    return input ? input->record_state() : SL_INPUT_RECORD_NONE;
}

sl_result sl_input_replay_read_info(const void* data, size_t size, sl_input_replay_info* out) {
    if (!out || !SL_SIZED_CHECK(sl_input_replay_info, out))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_input_replay_info value{};
    input::RecordHead head;
    if (const sl_result result = input::read_head(data, size, head); result != SL_OK) {
        SL_SIZED_WRITE(sl_input_replay_info, out, value);
        return result;
    }
    const input::RecordStart& start = head.start;
    value.version = head.version;
    value.port_count = head.port_count;
    if (start.has_program) {
        value.has_program = 1;
        value.library_version = start.library_version;
        copy_name(value.app, start.app);
        copy_name(value.port_version, start.port_version);
        copy_name(value.package_version, start.package_version);
        std::memcpy(value.build_id, start.build_id.data(), start.build_id.size());
        value.build_id_size = static_cast<uint32_t>(start.build_id.size());
    }
    if (start.has_calendar) {
        value.has_calendar = 1;
        value.calendar = start.calendar;
    }
    if (start.has_port) {
        value.port_data = start.port.data();
        value.port_data_size = start.port.size();
    }
    if (start.has_saves) {
        value.has_saves = 1;
        value.save_count = static_cast<uint32_t>(start.save_count);
    }
    input::RecordCounts counts;
    if (const sl_result result = input::check_records({static_cast<const uint8_t*>(data), size}, head, counts);
        result != SL_OK) {
        value = {};
        SL_SIZED_WRITE(sl_input_replay_info, out, value);
        return result;
    }
    value.complete = counts.complete ? 1 : 0;
    value.tick_count = counts.ticks;
    SL_SIZED_WRITE(sl_input_replay_info, out, value);
    return SL_OK;
}

sl_result sl_input_replay_import_saves(const void* data, size_t size, sl_save_store store) {
    input::RecordHead head;
    if (const sl_result result = input::read_head(data, size, head); result != SL_OK)
        return result;
    if (!head.start.has_saves)
        return SL_ERROR_NOT_FOUND;
    struct Import {
        sl_save_store store;
        ByteBuffer name;
        sl_result result = SL_OK;
        static bool save(void* user, const input::RecordedSave& recorded) {
            auto& self = *static_cast<Import*>(user);
            if (!self.name.assign(recorded.name.data(), recorded.name.size()) || !self.name.append("", 1)) {
                self.result = SL_ERROR_OUT_OF_MEMORY;
                return false;
            }
            self.result = sl_save_import(self.store, reinterpret_cast<const char*>(self.name.data()),
                                         recorded.container.data(), recorded.container.size());
            return self.result == SL_OK;
        }
    } import{store, {}, SL_OK};
    input::read_saves(head.start.saves, head.start.save_count, Import::save, &import);
    return import.result;
}

sl_result sl_input_replay_start(const void* data, size_t size) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (input->script_loaded())
        return SL_ERROR_BUSY;
    bool running = sl_runtime_is_running() != 0;
    const sl_result result = input->replay_start(data, size, begin_replay, &running);
    // Before the runtime runs, the start's settings take effect at once.
    if (result == SL_OK && !running)
        settings_apply(SL_SETTING_APPLY_TICK);
    return result;
}

void sl_input_replay_stop(void) {
    Use input;
    if (!input)
        return;
    if (sl_runtime_is_running())
        input->replay_stop();
    else
        close_replay(*input);
}

int sl_input_replay_is_active(void) {
    Use input;
    return input && input->replay_active() ? 1 : 0;
}

// ---- Device scripts ---------------------------------------------------------------------------------------------

sl_result sl_input_script_load(const sl_input_script_desc* desc, sl_input_script_error* error) {
    sl_input_script_error ignored;
    sl_input_script_error& refused = error ? *error : ignored;
    refused = {};
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (!desc || (!desc->text && desc->size != 0))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_rate rate =
        desc->video_rate.num == 0 && desc->video_rate.den == 0 ? sl_rate{60000, 1001} : desc->video_rate;
    if (!sl_rate_is_valid(rate)) {
        refused.message = "the video rate is not valid";
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (sl_runtime_is_running() || input->script_loaded() || input->device_count() != 0 || input->replay_active())
        return SL_ERROR_BUSY;

    Vector<input::ScriptStep> steps;
    input::ScriptError parse_error;
    if (const sl_result result = input::parse_script({desc->text ? desc->text : "", desc->size}, steps, parse_error);
        result != SL_OK) {
        refused = {parse_error.line, parse_error.message};
        return result;
    }
    // Checked whole before anything is delivered.
    auto* backend = mem_new<input::SyntheticBackend>();
    if (!backend)
        return SL_ERROR_OUT_OF_MEMORY;
    Vector<Input::SetStep> sets;
    uint64_t device_steps = 0;
    uint32_t seating = SL_INPUT_SEATING_PLUG;
    sl_result result = SL_OK;
    for (const input::ScriptStep& step : steps) {
        const uint64_t time = sl_rate_time_ns(rate, step.retrace);
        if (time == UINT64_MAX) {
            refused = {step.line, "the retrace is past what the clock reaches"};
            result = SL_ERROR_INVALID_ARGUMENT;
            break;
        }
        bool ok = true;
        switch (step.kind) {
        case input::ScriptStep::set: {
            if (const char* why = settings_check_text(step.key, step.text)) {
                refused = {step.line, why};
                result = SL_ERROR_INVALID_ARGUMENT;
                break;
            }
            Input::SetStep set;
            set.time_ns = time;
            ok = set.key.assign(step.key) && set.value.assign(step.text) && sets.push_back(std::move(set));
            break;
        }
        case input::ScriptStep::close: {
            Input::SetStep close;
            close.time_ns = time;
            ok = sets.push_back(std::move(close));
            break;
        }
        case input::ScriptStep::seats: seating = static_cast<uint32_t>(step.value); continue;
        case input::ScriptStep::add: ok = backend->add(time, step.device, step.device_kind); break;
        case input::ScriptStep::remove: ok = backend->remove(time, step.device); break;
        case input::ScriptStep::event:
            ok = backend->raw(time, step.device, step.event_type, step.code, step.value);
            break;
        }
        if (result != SL_OK)
            break;
        if (!ok) {
            result = SL_ERROR_OUT_OF_MEMORY;
            break;
        }
        if (step.kind != input::ScriptStep::set)
            ++device_steps;
    }
    if (result == SL_OK && device_steps > input->queue_free() / input::max_profile_events())
        result = SL_ERROR_OUT_OF_MEMORY;
    if (result == SL_OK) {
        // The script's seating, whatever sonar.input.seats says, before its devices come.
        (void)input->set_seating(seating, 0);
        input->script_set(std::move(sets), rate);
        (void)backend->pump(UINT64_MAX);
    }
    mem_delete(backend);
    return result;
}

int sl_input_script_is_loaded(void) {
    Use input;
    return input && input->script_loaded() ? 1 : 0;
}

} // extern "C"
