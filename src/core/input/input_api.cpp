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
#include "input/layout.hpp"
#include "input/presets.hpp"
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
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <mutex>
#include <thread>

namespace sonar {
namespace {

using input::Input;

constexpr const char* log_module = "input";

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
constexpr const char* seats_names[] = {"shared", "press", "plug"};
constexpr const char* seats_labels[] = {"Auto (Keyboard + P1 share, co-op ready)", "Local co-op (press Start / Enter)",
                                        "As plugged in"};
constexpr sl_input_seating seats_values[] = {SL_INPUT_SEATING_SHARED, SL_INPUT_SEATING_PRESS, SL_INPUT_SEATING_PLUG};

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

// A device's own layout (sl_input_device_set_bindings) as the settings keep it, once sl_input_settings_bind ran:
// sonar.input.layout.<profile>.<device>, a hidden string of binding text (layout.hpp). The device is named by its
// product, as SDL's GUID names a model of controller, else by its name, else by its kind, each character a key cannot
// hold written as '-'. Its setting is registered as the device is added, which adopts a value the file holds; a change
// from the file or the command line reaches the devices at the next sl_input_update, as a watch may run on any thread.
// A device script's devices take none and write none, so a script plays the same whatever the file holds.
constexpr const char* layout_prefix = "sonar.input.layout.";
constexpr const char* type_prefix = "sonar.input.type.";
std::atomic<bool> layouts_changed{false};

bool layouts_on(const Input& input) { return !input.script_loaded() && sl_settings_find(seats_key).id != 0; }

const char* device_base_id(const sl_input_device_info& info) {
    const char* id = info.product[0] ? info.product : info.name;
    if (!id[0])
        id = info.kind == SL_INPUT_DEVICE_GAMEPAD    ? "gamepad"
             : info.kind == SL_INPUT_DEVICE_KEYBOARD ? "keyboard"
                                                     : "mouse";
    return id;
}

// Writes sanitized device id, reserving room for an optional "-<16hex>" persistent_id suffix when `persistent_id != 0`.
void append_device_segment(char (&key)[SL_SETTINGS_KEY_SIZE], size_t& n, const char* id, uint64_t persistent_id) {
    const size_t suffix_len = persistent_id != 0 ? 17 : 0; // "-" + 16 hex chars
    const size_t id_limit = (sizeof key - 1 > n + suffix_len) ? (sizeof key - 1 - suffix_len) : n;
    for (const char* c = id; *c && n < id_limit; ++c) {
        const char ch = *c;
        const bool ok =
            (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '-';
        key[n++] = ok ? ch : '-';
    }
    if (persistent_id != 0 && n + suffix_len < sizeof key)
        n += static_cast<size_t>(
            std::snprintf(key + n, sizeof key - n, "-%016llx", static_cast<unsigned long long>(persistent_id)));
    key[n] = '\0';
}

// True when another currently connected device of the same kind shares the same model id (with a distinct instance id),
// so per-instance persistence keeps identical co-op controllers independent.
bool has_duplicate_model(Input& input, sl_input_device device, const sl_input_device_info& info) {
    if (info.persistent_id == 0)
        return false;
    const char* base = device_base_id(info);
    sl_input_device devices[64];
    const uint32_t count = input.device_list(devices, static_cast<uint32_t>(std::size(devices)));
    for (uint32_t i = 0; i < count && i < std::size(devices); ++i) {
        if (devices[i].id == device.id)
            continue;
        sl_input_device_info other{};
        other.struct_size = sizeof other;
        if (!input.device_info(devices[i], other))
            continue;
        if (other.kind == info.kind && other.persistent_id != info.persistent_id &&
            std::strcmp(device_base_id(other), base) == 0)
            return true;
    }
    return false;
}

// Builds `sonar.input.type.<device>` (or `<device>-<16hex>` when `instance` is true and persistent_id != 0).
bool type_key(const sl_input_device_info& info, bool instance, char (&key)[SL_SETTINGS_KEY_SIZE]) {
    if (instance && info.persistent_id == 0)
        return false;
    size_t n = 0;
    for (const char* c = type_prefix; *c && n + 1 < sizeof key; ++c)
        key[n++] = *c;
    append_device_segment(key, n, device_base_id(info), instance ? info.persistent_id : 0);
    return true;
}

sl_setting type_setting(const char* key) {
    sl_setting setting = sl_settings_find(key);
    if (setting.id)
        return setting;
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_INT;
    desc.apply = SL_SETTING_APPLY_NOW;
    desc.flags = SL_SETTING_HIDDEN;
    desc.label = "Controller type";
    desc.default_int = 0;
    desc.min_int = 0;
    desc.max_int = SL_INPUT_CONTROLLER_GAMECUBE;
    if (sl_settings_register(&desc, &setting) != SL_OK)
        return sl_setting{0};
    return setting;
}

void load_controller_type(Input& input, sl_input_device device) {
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!input.device_info(device, info) || info.kind != SL_INPUT_DEVICE_GAMEPAD)
        return;
    char inst_key[SL_SETTINGS_KEY_SIZE];
    if (type_key(info, true, inst_key)) {
        const sl_setting setting = type_setting(inst_key);
        if (setting.id) {
            const int64_t val = sl_settings_get_int(setting);
            if (val > 0 && val <= SL_INPUT_CONTROLLER_GAMECUBE) {
                (void)input.device_set_controller_type(device, static_cast<sl_input_controller_type>(val));
                return;
            }
        }
    }
    char key[SL_SETTINGS_KEY_SIZE];
    if (!type_key(info, false, key))
        return;
    const sl_setting setting = type_setting(key);
    if (!setting.id)
        return;
    const int64_t val = sl_settings_get_int(setting);
    if (val >= 0 && val <= SL_INPUT_CONTROLLER_GAMECUBE)
        (void)input.device_set_controller_type(device, static_cast<sl_input_controller_type>(val));
}

void save_controller_type(Input& input, sl_input_device device, sl_input_controller_type type) {
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!input.device_info(device, info))
        return;
    char inst_key[SL_SETTINGS_KEY_SIZE];
    bool use_instance = false;
    if (type_key(info, true, inst_key)) {
        const sl_setting existing = sl_settings_find(inst_key);
        const bool has_inst = existing.id != 0 && sl_settings_get_int(existing) != 0;
        use_instance = has_inst || has_duplicate_model(input, device, info);
    }
    char key[SL_SETTINGS_KEY_SIZE];
    if (!type_key(info, use_instance, key))
        return;
    const sl_setting setting = type_setting(key);
    if (!setting.id)
        return;
    if (type == SL_INPUT_CONTROLLER_UNKNOWN)
        (void)sl_settings_reset(setting);
    else
        (void)sl_settings_set_int(setting, static_cast<int64_t>(type));
}

// The device's layout key for a profile (model-level, or instance-level when `instance` is true and persistent_id !=
// 0).
bool layout_key(const sl_input_device_info& info, const input::ProfileDesc& profile, bool instance,
                char (&key)[SL_SETTINGS_KEY_SIZE]) {
    if (instance && info.persistent_id == 0)
        return false;
    size_t n = 0;
    // A segment's character, lowercase for the profile's name.
    auto put = [&](char c, bool lower) {
        const bool ok =
            (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
        if (lower && c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        if (n + 1 < sizeof key)
            key[n++] = ok ? c : '-';
    };
    for (const char* c = layout_prefix; *c && n + 1 < sizeof key; ++c)
        key[n++] = *c;
    for (const char* c = profile.name; *c; ++c)
        put(*c, true);
    if (n + 1 < sizeof key)
        key[n++] = '.';
    append_device_segment(key, n, device_base_id(info), instance ? info.persistent_id : 0);
    return true;
}

// The layout's setting, registered on first use.
sl_setting layout_setting(const char* key) {
    sl_setting setting = sl_settings_find(key);
    if (setting.id)
        return setting;
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_STRING;
    desc.apply = SL_SETTING_APPLY_NOW;
    desc.flags = SL_SETTING_HIDDEN;
    desc.label = "Controller layout";
    if (sl_settings_register(&desc, &setting) != SL_OK)
        return sl_setting{0};
    return setting;
}

bool setting_has_text(const char* key) {
    const sl_setting setting = sl_settings_find(key);
    if (!setting.id)
        return false;
    size_t len = 0;
    char probe[2];
    return sl_settings_get_string(setting, probe, sizeof probe, &len) == SL_OK && len > 0;
}

// Gives a device the layout its setting holds for each profile, unless it has it: none when the setting is empty.
// Checks the device's per-instance key first (for identical co-op controllers), then falls back to the model key.
void load_layout(Input& input, sl_input_device device, bool register_keys, uint64_t time_ns) {
    static char text[SL_INPUT_BINDINGS_TEXT_SIZE]; // main thread only
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!input.device_info(device, info))
        return;
    for (uint32_t id = SL_INPUT_PROFILE_GAMECUBE; const input::ProfileDesc* profile = input::find_profile(id); ++id) {
        char key[SL_SETTINGS_KEY_SIZE];
        char inst_key[SL_SETTINGS_KEY_SIZE];
        const char* chosen_key = nullptr;
        size_t length = 0;
        bool loaded_setting = false;
        if (layout_key(info, *profile, true, inst_key)) {
            const sl_setting setting = register_keys ? layout_setting(inst_key) : sl_settings_find(inst_key);
            if (setting.id && sl_settings_get_string(setting, text, sizeof text, &length) == SL_OK && length > 0) {
                chosen_key = inst_key;
                loaded_setting = true;
            }
        }
        if (!loaded_setting) {
            if (!layout_key(info, *profile, false, key))
                return;
            const sl_setting setting = register_keys ? layout_setting(key) : sl_settings_find(key);
            if (!setting.id || sl_settings_get_string(setting, text, sizeof text, &length) != SL_OK)
                continue;
            chosen_key = key;
        }
        sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
        uint32_t count = 0;
        size_t error_at = 0;
        sl_input_profile own = SL_INPUT_PROFILE_NONE;
        sl_input_binding current[SL_INPUT_MAX_BINDINGS];
        const uint32_t current_count = input.device_bindings(device, &own, current, SL_INPUT_MAX_BINDINGS);
        if (length == 0) {
            if (own == profile->id)
                (void)input.device_set_bindings(device, SL_INPUT_PROFILE_NONE, nullptr, 0, time_ns);
            continue;
        }
        if (const char* why =
                input::parse_bindings(*profile, {text, length}, bindings, SL_INPUT_MAX_BINDINGS, count, error_at)) {
            SL_WARN(log_module, "%s: %s at byte %zu; the device keeps its bindings", chosen_key, why, error_at);
            continue;
        }
        if (own == profile->id && current_count == count &&
            std::memcmp(current, bindings, count * sizeof bindings[0]) == 0)
            continue;
        (void)input.device_set_bindings(device, profile->id, bindings, count, time_ns);
        return;
    }
}

// Writes a device's own layout to its setting, or forgets it for SL_INPUT_PROFILE_NONE.
// Uses a per-instance key when identical controllers of the same model are connected (or this instance already has
// one), preserving legacy model-key persistence for single controllers.
void save_layout(Input& input, sl_input_device device, sl_input_profile profile) {
    static char text[SL_INPUT_BINDINGS_TEXT_SIZE]; // main thread only
    const input::ProfileDesc* desc = input::find_profile(static_cast<uint32_t>(profile));
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!desc || !input.device_info(device, info))
        return;
    char inst_key[SL_SETTINGS_KEY_SIZE];
    bool use_instance = false;
    if (layout_key(info, *desc, true, inst_key))
        use_instance = setting_has_text(inst_key) || has_duplicate_model(input, device, info);
    char key[SL_SETTINGS_KEY_SIZE];
    if (!layout_key(info, *desc, use_instance, key))
        return;
    const sl_setting setting = layout_setting(key);
    if (!setting.id)
        return;
    sl_input_profile own = SL_INPUT_PROFILE_NONE;
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
    const uint32_t count = input.device_bindings(device, &own, bindings, SL_INPUT_MAX_BINDINGS);
    if (own != profile) {
        (void)sl_settings_reset(setting);
        return;
    }
    (void)input::format_bindings(*desc, bindings, count, text, sizeof text);
    (void)sl_settings_set_string(setting, text);
}

void rumble_watch(void*, sl_setting setting) {
    const sl_setting rumble = sl_settings_find(rumble_key);
    if (rumble.id != 0 && rumble.id == setting.id)
        apply_rumble(rumble);
    const sl_setting seats = sl_settings_find(seats_key);
    if (seats.id != 0 && seats.id == setting.id)
        apply_seats(seats, false);
    sl_setting_info info{};
    info.struct_size = sizeof info;
    if (sl_settings_get_info(setting, &info) == SL_OK && info.key &&
        std::strncmp(info.key, layout_prefix, std::strlen(layout_prefix)) == 0)
        layouts_changed.store(true, std::memory_order_release);
}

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
            if (step.width)
                input->script_size(step.width, step.height);
            else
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

bool input_take_script_size(uint32_t& width, uint32_t& height) {
    Use input;
    return input && input->take_script_size(width, height);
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

void input_mark_platform_device(sl_input_device device, uint64_t time_ns) {
    Use input;
    if (input)
        input->device_mark_platform(device, time_ns);
}

uint32_t input_effective_bindings(sl_input_device device, sl_input_binding* out, uint32_t capacity) {
    Use input;
    return input ? input->effective_bindings(device, out, capacity) : 0;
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
    const sl_input_device device = input->device_add(desc, time_ns);
    if (device.id && layouts_on(*input)) {
        load_controller_type(*input, device);
        load_layout(*input, device, true, time_ns);
    }
    return device;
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
    if (!input)
        return;
    if (layouts_changed.exchange(false, std::memory_order_acq_rel) && layouts_on(*input)) {
        sl_input_device devices[64];
        const uint32_t count = input->device_list(devices, static_cast<uint32_t>(std::size(devices)));
        for (uint32_t i = 0; i < count && i < std::size(devices); ++i)
            load_layout(*input, devices[i], false, 0);
    }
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

sl_result sl_input_split_shared_port(uint32_t port, uint64_t time_ns, sl_input_device* moved_device,
                                     uint32_t* target_port) {
    if (moved_device)
        *moved_device = sl_input_device{0};
    if (target_port)
        *target_port = SL_INPUT_PORT_NONE;
    Use input;
    return input ? input->split_shared_port(port, time_ns, moved_device, target_port) : SL_ERROR_NOT_INITIALIZED;
}

uint32_t sl_input_device_list(sl_input_device* out, uint32_t capacity) {
    Use input;
    return input ? input->device_list(out, capacity) : 0;
}

sl_result sl_input_device_get_info(sl_input_device device, sl_input_device_info* out) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    if (!out || !SL_SIZED_CHECK_GROWN(sl_input_device_info, controller_type, out))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_input_device_info info{};
    if (!input->device_info(device, info))
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_SIZED_WRITE_GROWN(sl_input_device_info, controller_type, out, info) ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

uint32_t sl_input_default_bindings(sl_input_profile profile, sl_input_binding* out, uint32_t capacity) {
    const input::ProfileDesc* desc = input::find_profile(static_cast<uint32_t>(profile));
    if (!desc)
        return 0;
    for (uint32_t i = 0; out && i < capacity && i < desc->default_binding_count; ++i)
        out[i] = desc->default_bindings[i];
    return desc->default_binding_count;
}

uint32_t sl_input_default_bindings_for_type(sl_input_profile profile, sl_input_controller_type type,
                                            sl_input_device_kind kind, sl_input_binding* out, uint32_t capacity) {
    return input::default_bindings_for_type(profile, type, kind, out, capacity);
}

const char* sl_input_controller_type_name(sl_input_controller_type type) { return input::controller_type_name(type); }

const char* sl_input_button_label(sl_input_controller_type type, sl_input_gamepad_button button) {
    return input::button_label(type, button);
}

const char* sl_input_axis_label(sl_input_controller_type type, sl_input_gamepad_axis axis) {
    return input::axis_label(type, axis);
}

const char* sl_input_source_label(sl_input_controller_type type, sl_input_source source, char* buffer,
                                  size_t capacity) {
    return input::source_label(type, source, buffer, capacity);
}

const char* sl_input_control_label(sl_input_profile profile, uint16_t control) {
    return input::control_label(profile, control);
}

sl_result sl_input_set_control_label(sl_input_profile profile, uint16_t control, const char* label) {
    return input::set_control_label(profile, control, label);
}

uint32_t sl_input_device_get_effective_bindings(sl_input_device device, sl_input_binding* out, uint32_t capacity) {
    return input_effective_bindings(device, out, capacity);
}

sl_result sl_input_device_set_controller_type(sl_input_device device, sl_input_controller_type type) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    const sl_result result = input->device_set_controller_type(device, type);
    if (result == SL_OK && layouts_on(*input))
        save_controller_type(*input, device, type);
    return result;
}

sl_result sl_input_device_reset_bindings(sl_input_device device, uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!input->device_info(device, info))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_input_profile profile = SL_INPUT_PROFILE_GAMECUBE;
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
    const uint32_t count =
        input::default_bindings_for_type(profile, info.controller_type, info.kind, bindings, SL_INPUT_MAX_BINDINGS);
    if (count == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = input->device_set_bindings(device, profile, bindings, count, time_ns);
    if (result == SL_OK && layouts_on(*input))
        save_layout(*input, device, profile);
    return result;
}

sl_result sl_input_register_preset(const char* name, sl_input_profile profile, sl_input_device_kind device_kind,
                                   const sl_input_binding* bindings, uint32_t count, int make_default) {
    const sl_result r = input::register_preset(name, profile, device_kind, bindings, count, make_default != 0);
    if (r == SL_OK && make_default != 0) {
        Use input;
        if (input)
            input->refresh_type_defaults(0);
    }
    return r;
}

uint32_t sl_input_preset_list(sl_input_profile profile, sl_input_preset_info* out, uint32_t capacity) {
    return input::preset_list(profile, out, capacity);
}

sl_result sl_input_preset_save(const char* name, sl_input_profile profile, const sl_input_binding* bindings,
                               uint32_t count) {
    return input::preset_save(name, profile, bindings, count);
}

sl_result sl_input_preset_load(const char* name, sl_input_profile profile, sl_input_binding* out, uint32_t capacity,
                               uint32_t* count) {
    return input::preset_load(name, profile, out, capacity, count);
}

sl_result sl_input_preset_delete(const char* name) { return input::preset_delete(name); }

sl_result sl_input_device_apply_preset(sl_input_device device, const char* name, uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_device_info info{};
    info.struct_size = sizeof info;
    if (!input->device_info(device, info))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_input_profile profile = SL_INPUT_PROFILE_GAMECUBE;
    sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
    uint32_t count = 0;
    const sl_result loaded = input::preset_load(name, profile, bindings, SL_INPUT_MAX_BINDINGS, &count);
    if (loaded != SL_OK)
        return loaded;
    const sl_result result = input->device_set_bindings(device, profile, bindings, count, time_ns);
    if (result == SL_OK && layouts_on(*input))
        save_layout(*input, device, profile);
    return result;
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

sl_result sl_input_device_set_bindings(sl_input_device device, sl_input_profile profile,
                                       const sl_input_binding* bindings, uint32_t count, uint64_t time_ns) {
    Use input;
    if (!input)
        return SL_ERROR_NOT_INITIALIZED;
    sl_input_profile before = SL_INPUT_PROFILE_NONE;
    (void)input->device_bindings(device, &before, nullptr, 0);
    const sl_result result = input->device_set_bindings(device, profile, bindings, count, time_ns);
    if (result == SL_OK && layouts_on(*input)) {
        if (before != SL_INPUT_PROFILE_NONE && before != profile)
            save_layout(*input, device, before);
        if (profile != SL_INPUT_PROFILE_NONE)
            save_layout(*input, device, profile);
    }
    return result;
}

uint32_t sl_input_device_get_bindings(sl_input_device device, sl_input_profile* profile, sl_input_binding* out,
                                      uint32_t capacity) {
    Use input;
    if (!input) {
        if (profile)
            *profile = SL_INPUT_PROFILE_NONE;
        return 0;
    }
    return input->device_bindings(device, profile, out, capacity);
}

sl_result sl_input_bindings_to_text(sl_input_profile profile, const sl_input_binding* bindings, uint32_t count,
                                    char* buffer, size_t capacity, size_t* length) {
    const input::ProfileDesc* desc = input::find_profile(static_cast<uint32_t>(profile));
    if (!desc || (count > 0 && !bindings) || (capacity > 0 && !buffer))
        return SL_ERROR_INVALID_ARGUMENT;
    const size_t size = input::format_bindings(*desc, bindings, count, buffer, capacity);
    if (length)
        *length = size;
    return size < capacity ? SL_OK : SL_ERROR_INVALID_ARGUMENT;
}

sl_result sl_input_bindings_from_text(sl_input_profile profile, const char* text, size_t size, sl_input_binding* out,
                                      uint32_t capacity, uint32_t* count, size_t* error_at) {
    const input::ProfileDesc* desc = input::find_profile(static_cast<uint32_t>(profile));
    if (error_at)
        *error_at = 0;
    if (count)
        *count = 0;
    if (!desc || !count || (size > 0 && !text) || (capacity > 0 && !out))
        return SL_ERROR_INVALID_ARGUMENT;
    size_t at = 0;
    if (input::parse_bindings(*desc, {text ? text : "", size}, out, capacity, *count, at)) {
        if (error_at)
            *error_at = at;
        *count = 0;
        return SL_ERROR_INVALID_ARGUMENT;
    }
    return SL_OK;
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
        desc.help = "How controllers and keyboard join players: Auto lets keyboard and controller 1 share Player 1 "
                    "while extra controllers join local co-op; Press waits for Start/Enter; Plug seats as plugged in";
        desc.choices = seats_names;
        desc.choice_count = static_cast<uint32_t>(std::size(seats_names));
        desc.choice_labels = seats_labels;
#if defined(SL_PLATFORM_CONSOLE)
        // Consoles have fixed physical controller ports: seat controllers as plugged in so port 0 is ready at boot.
        desc.default_int = 2;
#else
        desc.default_int = 0;
#endif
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
    {
        Use input;
        if (input)
            input->set_settings_bound(true, 0);
    }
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

sl_result sl_input_device_pulse_rumble(sl_input_device device, float intensity, uint32_t duration_ms) {
    Use input;
    return input ? input->device_pulse_rumble(device, intensity, duration_ms) : SL_ERROR_NOT_INITIALIZED;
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
        case input::ScriptStep::size: {
            Input::SetStep size;
            size.time_ns = time;
            size.width = step.width;
            size.height = step.height;
            ok = sets.push_back(std::move(size));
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
        if (seating == SL_INPUT_SEATING_SHARED) {
            // Keep the backend alive and pump lazily at each tick/retrace so mid-run port splits (such as
            // sl_input_split_shared_port) route subsequent scripted events to their updated ports.
            input->script_set(std::move(sets), rate, backend);
            input->script_pump(0);
            backend = nullptr;
        } else {
            input->script_set(std::move(sets), rate);
            (void)backend->pump(UINT64_MAX);
        }
    }
    mem_delete(backend);
    return result;
}

int sl_input_script_is_loaded(void) {
    Use input;
    return input && input->script_loaded() ? 1 : 0;
}

} // extern "C"
