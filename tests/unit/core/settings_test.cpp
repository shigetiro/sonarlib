// SPDX-License-Identifier: GPL-3.0-or-later
#include "runtime/settings.hpp"

#include <sonar/fs.h>

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <thread>

namespace {

// Starts the library for one case and stops it after, so every case begins with an empty store.
struct Library {
    Library() {
        sl_init_desc desc{};
        desc.log_level = SL_LOG_OFF;
        REQUIRE_EQ(sl_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
};

sl_setting add(sl_setting_desc desc) {
    sl_setting setting{};
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    REQUIRE(setting.id != 0);
    return setting;
}

sl_setting add_bool(const char* key, int fallback, sl_setting_apply apply = SL_SETTING_APPLY_NOW) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_BOOL;
    desc.apply = apply;
    desc.default_int = fallback;
    return add(desc);
}

sl_setting add_int(const char* key, int64_t fallback, int64_t min, int64_t max,
                   sl_setting_apply apply = SL_SETTING_APPLY_NOW) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_INT;
    desc.apply = apply;
    desc.default_int = fallback;
    desc.min_int = min;
    desc.max_int = max;
    return add(desc);
}

const char* const backends[] = {"vulkan", "metal", "d3d12", "gl"};

sl_setting add_choice(const char* key, uint32_t fallback) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_CHOICE;
    desc.choices = backends;
    desc.choice_count = 4;
    desc.default_int = fallback;
    return add(desc);
}

std::string_view saved(char* buffer, size_t capacity) {
    size_t length = 0;
    REQUIRE_EQ(sl_settings_save_text(buffer, capacity, &length), SL_OK);
    return {buffer, length};
}

sl_result load(const char* text, sl_settings_error* error = nullptr) {
    return sl_settings_load_text(text, std::strlen(text), error);
}

struct Recorder {
    uint32_t ids[16] = {};
    uint32_t count = 0;
    static void record(void* user, sl_setting setting) {
        auto* self = static_cast<Recorder*>(user);
        if (self->count < 16)
            self->ids[self->count++] = setting.id;
    }
};

} // namespace

TEST_CASE("settings need the library") {
    sl_setting_desc desc{};
    desc.key = "sonar.x";
    desc.type = SL_SETTING_BOOL;
    sl_setting setting{};
    CHECK_EQ(sl_settings_register(&desc, &setting), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_settings_find("sonar.x").id, 0u);
    CHECK_EQ(sl_settings_get_bool(setting), 0);
    CHECK_EQ(sl_settings_autosave(nullptr, 0), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_settings_autosave_stop(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_settings_autosave_flush(), SL_ERROR_NOT_INITIALIZED);
}

TEST_CASE("registration validates keys, namespaces and descriptors") {
    Library library;
    const auto rejected = [](sl_setting_desc desc) {
        sl_setting setting{};
        return sl_settings_register(&desc, &setting) == SL_ERROR_INVALID_ARGUMENT && setting.id == 0;
    };
    sl_setting_desc desc{};
    desc.type = SL_SETTING_BOOL;
    for (const char* key : {"", "sonar", "video.vsync", "mod.only", "sonar..x", "sonar.a b", "sonar.x.", "port.é"}) {
        desc.key = key;
        CHECK(rejected(desc));
    }
    desc.key = "mod.my-mod.speed";
    add(desc);
    desc.key = "kit.jsys.x";
    add(desc);

    desc.key = "sonar.bad";
    desc.default_int = 2;
    CHECK(rejected(desc));
    desc.default_int = 0;
    desc.type = sl_setting_type{}; // no type
    CHECK(rejected(desc));
    desc.type = SL_SETTING_INT;
    desc.min_int = 10;
    desc.max_int = 5;
    CHECK(rejected(desc));
    desc.min_int = 1;
    desc.max_int = 5;
    CHECK(rejected(desc)); // the default 0 is outside 1..5
    desc.type = SL_SETTING_FLOAT;
    desc.default_float = std::nan("");
    CHECK(rejected(desc));
    desc.default_float = 0.0;
    desc.type = SL_SETTING_CHOICE;
    CHECK(rejected(desc)); // no choices
    const char* const twice[] = {"a", "a"};
    desc.choices = twice;
    desc.choice_count = 2;
    CHECK(rejected(desc));
    const char* const spaced[] = {"a b"};
    desc.choices = spaced;
    desc.choice_count = 1;
    CHECK(rejected(desc));
    desc.type = SL_SETTING_BOOL;
    desc.flags = 0x80;
    CHECK(rejected(desc));
}

TEST_CASE("a key is taken once and is always a leaf") {
    Library library;
    const sl_setting vsync = add_bool("sonar.video.vsync", 1);
    CHECK_EQ(sl_settings_find("sonar.video.vsync").id, vsync.id);
    CHECK_EQ(sl_settings_find("sonar.video").id, 0u);
    sl_setting_desc desc{};
    desc.type = SL_SETTING_BOOL;
    sl_setting out{};
    desc.key = "sonar.video.vsync";
    CHECK_EQ(sl_settings_register(&desc, &out), SL_ERROR_INVALID_ARGUMENT);
    desc.key = "sonar.video";
    CHECK_EQ(sl_settings_register(&desc, &out), SL_ERROR_INVALID_ARGUMENT);
    desc.key = "sonar.video.vsync.mode";
    CHECK_EQ(sl_settings_register(&desc, &out), SL_ERROR_INVALID_ARGUMENT);
    desc.key = "sonar.video.vsync2";
    CHECK_EQ(sl_settings_register(&desc, &out), SL_OK);
}

TEST_CASE("a choice is known by name before it is registered") {
    // settings_chosen: the file's value, then an override's, bare or quoted, and once registered the player's target.
    Library library;
    CHECK(!sonar::settings_chosen("port.gpu.backend", "metal"));
    REQUIRE_EQ(load("[port.gpu]\nbackend = \"metal\"\n"), SL_OK);
    CHECK(sonar::settings_chosen("port.gpu.backend", "metal"));
    CHECK(!sonar::settings_chosen("port.gpu.backend", "gl"));
    REQUIRE_EQ(sl_settings_override("port.gpu.backend=gl"), SL_OK);
    CHECK(sonar::settings_chosen("port.gpu.backend", "gl"));
    REQUIRE_EQ(sl_settings_override("port.gpu.backend='d3d12'"), SL_OK);
    CHECK(sonar::settings_chosen("port.gpu.backend", "d3d12"));
    CHECK(!sonar::settings_chosen("port.gpu.backend", "metal"));
    const sl_setting backend = add_choice("port.gpu.backend", 0);
    CHECK_EQ(sl_settings_get_choice(backend), 2u);
    CHECK(sonar::settings_chosen("port.gpu.backend", "d3d12"));
    CHECK(!sonar::settings_chosen("port.gpu.backend", "vulkan"));
    // A registered setting that is no choice is never chosen by name.
    add_bool("port.gpu.debug", 1);
    CHECK(!sonar::settings_chosen("port.gpu.debug", "true"));
}

TEST_CASE("getters and setters check type and range") {
    Library library;
    const sl_setting vsync = add_bool("sonar.video.vsync", 1);
    const sl_setting fps = add_int("sonar.video.fps_limit", 60, 0, 1000);
    const sl_setting backend = add_choice("sonar.video.backend", 2);
    sl_setting_desc desc{};
    desc.key = "sonar.video.scale";
    desc.type = SL_SETTING_FLOAT;
    desc.default_float = 1.0;
    desc.min_float = 0.25;
    desc.max_float = 4.0;
    const sl_setting scale = add(desc);
    desc = {};
    desc.key = "port.player.name";
    desc.type = SL_SETTING_STRING;
    desc.default_string = "Link";
    const sl_setting name = add(desc);

    CHECK_EQ(sl_settings_get_bool(vsync), 1);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{60});
    CHECK_EQ(sl_settings_get_choice(backend), 2u);
    CHECK_EQ(sl_settings_get_float(scale), 1.0);
    char text[16];
    size_t length = 0;
    CHECK_EQ(sl_settings_get_string(name, text, sizeof text, &length), SL_OK);
    CHECK_EQ(length, size_t{4});
    CHECK(std::strcmp(text, "Link") == 0);
    CHECK_EQ(sl_settings_get_string(name, text, 4, &length), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(length, size_t{4});

    CHECK_EQ(sl_settings_set_bool(vsync, 0), SL_OK);
    CHECK_EQ(sl_settings_get_bool(vsync), 0);
    CHECK_EQ(sl_settings_set_int(fps, 1001), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_int(fps, 144), SL_OK);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{144});
    CHECK_EQ(sl_settings_set_choice(backend, 4), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_choice(backend, 0), SL_OK);
    CHECK_EQ(sl_settings_set_float(scale, 8.0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_float(scale, std::nan("")), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_float(scale, 2.5), SL_OK);
    CHECK_EQ(sl_settings_get_float(scale), 2.5);
    CHECK_EQ(sl_settings_set_string(name, "Zelda"), SL_OK);
    CHECK_EQ(sl_settings_get_string(name, text, sizeof text, nullptr), SL_OK);
    CHECK(std::strcmp(text, "Zelda") == 0);

    // The wrong type is refused.
    CHECK_EQ(sl_settings_set_int(vsync, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_bool(sl_setting{}, 1), SL_ERROR_INVALID_ARGUMENT);

    // Text in each type's spelling.
    CHECK_EQ(sl_settings_set_text(vsync, "true"), SL_OK);
    CHECK_EQ(sl_settings_get_bool(vsync), 1);
    CHECK_EQ(sl_settings_set_text(vsync, "yes"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_text(fps, "0x40"), SL_OK);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{64});
    CHECK_EQ(sl_settings_set_text(scale, "3"), SL_OK);
    CHECK_EQ(sl_settings_get_float(scale), 3.0);
    CHECK_EQ(sl_settings_set_text(backend, "metal"), SL_OK);
    CHECK_EQ(sl_settings_get_choice(backend), 1u);
    CHECK_EQ(sl_settings_set_text(backend, "'gl'"), SL_OK);
    CHECK_EQ(sl_settings_get_choice(backend), 3u);
    CHECK_EQ(sl_settings_set_text(backend, "glide"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_text(name, "60"), SL_OK);
    CHECK_EQ(sl_settings_get_string(name, text, sizeof text, nullptr), SL_OK);
    CHECK(std::strcmp(text, "60") == 0);
    CHECK_EQ(sl_settings_set_text(name, "\"a\\tb\""), SL_OK);
    CHECK_EQ(sl_settings_get_string(name, text, sizeof text, nullptr), SL_OK);
    CHECK(std::strcmp(text, "a\tb") == 0);

    CHECK_EQ(sl_settings_reset(fps), SL_OK);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{60});
}

TEST_CASE("only stored values are saved, grouped by table") {
    Library library;
    const sl_setting vsync = add_bool("sonar.video.vsync", 1);
    const sl_setting fps = add_int("sonar.video.fps_limit", 60, 0, 1000);
    const sl_setting backend = add_choice("sonar.video.backend", 0);
    const sl_setting width = add_int("sonar.video.window.width", 640, 0, 0);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);
    add_bool("port.cheats", 0);
    sl_setting_desc desc{};
    desc.key = "port.session_token";
    desc.type = SL_SETTING_STRING;
    desc.flags = SL_SETTING_TRANSIENT;
    const sl_setting token = add(desc);

    char text[512];
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n");

    REQUIRE_EQ(sl_settings_set_int(width, 1280), SL_OK);
    REQUIRE_EQ(sl_settings_set_bool(vsync, 1), SL_OK); // stored even though it equals the default
    REQUIRE_EQ(sl_settings_set_choice(backend, 3), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(fps, 30), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 80), SL_OK);
    REQUIRE_EQ(sl_settings_set_string(token, "secret"), SL_OK);
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n"
                                      "\n[sonar.audio]\nvolume = 80\n"
                                      "\n[sonar.video]\nbackend = \"gl\"\nfps_limit = 30\nvsync = true\n"
                                      "\n[sonar.video.window]\nwidth = 1280\n");

    size_t length = 0;
    CHECK_EQ(sl_settings_save_text(text, 10, &length), SL_ERROR_INVALID_ARGUMENT);
    CHECK(length > 10);
    CHECK_EQ(sl_settings_save_text(nullptr, 0, &length), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("load replaces stored values and keeps keys nothing has registered") {
    Library library;
    const sl_setting vsync = add_bool("sonar.video.vsync", 1);
    const sl_setting fps = add_int("sonar.video.fps_limit", 60, 0, 1000);
    REQUIRE_EQ(sl_settings_set_int(fps, 30), SL_OK);

    const char* file = "[sonar.video]\n"
                       "vsync = false\n"
                       "[mod.speedrun]\n"
                       "timer = true\n"
                       "split = \"any%\"\n";
    REQUIRE_EQ(load(file), SL_OK);
    CHECK_EQ(sl_settings_get_bool(vsync), 0);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{60}); // absent from the file: back to the default

    char text[512];
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n"
                                      "\n[mod.speedrun]\nsplit = \"any%\"\ntimer = true\n"
                                      "\n[sonar.video]\nvsync = false\n");

    // The mod registers later and adopts its value.
    const sl_setting timer = add_bool("mod.speedrun.timer", 0);
    CHECK_EQ(sl_settings_get_bool(timer), 1);
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n"
                                      "\n[mod.speedrun]\nsplit = \"any%\"\ntimer = true\n"
                                      "\n[sonar.video]\nvsync = false\n");
}

TEST_CASE("values that do not fit are skipped; invalid documents change nothing") {
    Library library;
    const sl_setting vsync = add_bool("sonar.video.vsync", 1);
    const sl_setting fps = add_int("sonar.video.fps_limit", 60, 0, 1000);
    REQUIRE_EQ(load("sonar.video.vsync = 1\nsonar.video.fps_limit = 5000\nbogus.key = 1\n"), SL_OK);
    CHECK_EQ(sl_settings_get_bool(vsync), 1);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{60});
    char text[512];
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n");

    REQUIRE_EQ(load("sonar.video.fps_limit = 30\n"), SL_OK);
    sl_settings_error error{};
    CHECK_EQ(load("sonar.video.fps_limit = 20\nsonar.video.fps_limit = 40\n", &error), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(error.line, 2u);
    CHECK(std::strcmp(error.message, "a key is defined twice") == 0);
    CHECK_EQ(load("sonar.a = 1\n[sonar.a]\nb = 2\n", &error), SL_ERROR_INVALID_ARGUMENT);
    CHECK(std::strcmp(error.message, "a key is both a value and a table") == 0);
    CHECK_EQ(load("sonar.video.fps_limit = [1]\n", &error), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(error.line, 1u);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{30});

    // A file key that a registered key holds as a table is dropped.
    REQUIRE_EQ(load("sonar.video = 1\n"), SL_OK);
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n");
}

TEST_CASE("overrides win for the session and are never saved") {
    Library library;
    const sl_setting fps = add_int("sonar.video.fps_limit", 60, 0, 1000);
    REQUIRE_EQ(load("sonar.video.fps_limit = 30\n"), SL_OK);
    CHECK_EQ(sl_settings_override("sonar.video.fps_limit = 120"), SL_OK);
    CHECK_EQ(sl_settings_get_int(fps), int64_t{120});
    CHECK(sl_settings_is_overridden(fps));
    char text[512];
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n"
                                      "\n[sonar.video]\nfps_limit = 30\n");

    CHECK_EQ(sl_settings_override("sonar.video.fps_limit=5000"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_override("no equals sign"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_override("video=1"), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_override("sonar.video=1"), SL_ERROR_INVALID_ARGUMENT); // a table of a registered key

    // A setter replaces the override.
    CHECK_EQ(sl_settings_set_int(fps, 90), SL_OK);
    CHECK(!sl_settings_is_overridden(fps));
    CHECK_EQ(sl_settings_get_int(fps), int64_t{90});

    // Overrides for keys registered later, including bad ones.
    CHECK_EQ(sl_settings_override("port.debug.level=3"), SL_OK);
    CHECK_EQ(sl_settings_override("port.debug.name=bare words"), SL_OK);
    CHECK_EQ(sl_settings_override("port.debug.on=maybe"), SL_OK);
    const sl_setting level = add_int("port.debug.level", 0, 0, 5);
    CHECK_EQ(sl_settings_get_int(level), int64_t{3});
    CHECK(sl_settings_is_overridden(level));
    sl_setting_desc desc{};
    desc.key = "port.debug.name";
    desc.type = SL_SETTING_STRING;
    const sl_setting name = add(desc);
    CHECK_EQ(sl_settings_get_string(name, text, sizeof text, nullptr), SL_OK);
    CHECK(std::strcmp(text, "bare words") == 0);
    const sl_setting on = add_bool("port.debug.on", 1);
    CHECK_EQ(sl_settings_get_bool(on), 1);
    CHECK(!sl_settings_is_overridden(on));

    // An override survives a load.
    REQUIRE_EQ(load("port.debug.level = 1\n"), SL_OK);
    CHECK_EQ(sl_settings_get_int(level), int64_t{3});
}

TEST_CASE("tick and frame settings change only when applied") {
    Library library;
    const sl_setting mode = add_int("port.game.difficulty", 1, 0, 3, SL_SETTING_APPLY_TICK);
    const sl_setting scale = add_int("sonar.video.render_scale", 1, 1, 8, SL_SETTING_APPLY_FRAME);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);
    Recorder recorder;
    REQUIRE_EQ(sl_settings_add_watch(&Recorder::record, &recorder), SL_OK);

    REQUIRE_EQ(sl_settings_set_int(volume, 50), SL_OK);
    REQUIRE_EQ(recorder.count, 1u);
    CHECK_EQ(recorder.ids[0], volume.id);

    REQUIRE_EQ(sl_settings_set_int(mode, 3), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(scale, 2), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(scale, 4), SL_OK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{1});
    CHECK_EQ(sl_settings_get_int(scale), int64_t{1});
    CHECK_EQ(recorder.count, 1u);

    sonar::settings_apply(SL_SETTING_APPLY_FRAME);
    CHECK_EQ(sl_settings_get_int(scale), int64_t{4});
    CHECK_EQ(sl_settings_get_int(mode), int64_t{1});
    REQUIRE_EQ(recorder.count, 2u);
    CHECK_EQ(recorder.ids[1], scale.id);

    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{3});
    REQUIRE_EQ(recorder.count, 3u);
    CHECK_EQ(recorder.ids[2], mode.id);

    // A change and its reversal before the boundary change nothing.
    REQUIRE_EQ(sl_settings_set_int(mode, 2), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(mode, 3), SL_OK);
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(recorder.count, 3u);

    // Loading applies at once, whatever the mode.
    REQUIRE_EQ(load("port.game.difficulty = 0\nsonar.video.render_scale = 8\n"), SL_OK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{0});
    CHECK_EQ(sl_settings_get_int(scale), int64_t{8});
    CHECK_EQ(sl_settings_get_int(volume), int64_t{100});
    CHECK_EQ(recorder.count, 6u);

    CHECK_EQ(sl_settings_remove_watch(&Recorder::record, &recorder), SL_OK);
    CHECK_EQ(sl_settings_remove_watch(&Recorder::record, &recorder), SL_ERROR_NOT_FOUND);
}

TEST_CASE("the replay layer") {
    Library library;
    const sl_setting mode = add_int("port.game.difficulty", 1, 0, 3, SL_SETTING_APPLY_TICK);
    const sl_setting speed = add_int("port.game.speed", 5, 0, 9, SL_SETTING_APPLY_TICK);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);
    REQUIRE_EQ(load("port.game.difficulty = 2\nport.game.speed = 6\n"), SL_OK);
    REQUIRE_EQ(sl_settings_override("port.game.difficulty=3"), SL_OK);
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    REQUIRE_EQ(sl_settings_get_int(mode), int64_t{3});
    REQUIRE_EQ(sl_settings_get_int(speed), int64_t{6});

    // A replayed value wins over an override and a stored value, at the next boundary; a TICK setting the
    // recording doesn't name holds its default; a setting of another mode is left alone.
    sonar::settings_replay_begin();
    sonar::settings_replay_set("port.game.difficulty", "0");
    sonar::settings_replay_set("sonar.audio.volume", "10");
    sonar::settings_replay_set("port.later.level", "4");
    CHECK_EQ(sl_settings_get_int(mode), int64_t{3});
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{0});
    CHECK_EQ(sl_settings_get_int(speed), int64_t{5});
    CHECK_EQ(sl_settings_get_int(volume), int64_t{100});

    // One for a setting not yet registered is taken at registration.
    const sl_setting level = add_int("port.later.level", 1, 0, 9, SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(level), int64_t{4});

    // A change while replaying is stored and not applied; the overlay sees it pending.
    REQUIRE_EQ(sl_settings_set_int(speed, 8), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(mode, 2), SL_OK);
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(speed), int64_t{5});
    CHECK_EQ(sl_settings_get_int(mode), int64_t{0});
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(speed, &info), SL_OK);
    CHECK_EQ(info.target_int, int64_t{8});
    CHECK(info.pending);
    char text[512];
    CHECK(saved(text, sizeof text) == "# sonarlib settings. Removing a line restores that setting's default.\n"
                                      "\n[port.game]\ndifficulty = 2\nspeed = 8\n");

    // A later replayed value moves the setting at the next boundary.
    sonar::settings_replay_set("port.game.difficulty", "1");
    CHECK_EQ(sl_settings_get_int(mode), int64_t{0});
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{1});

    // The layer's end applies the player's targets at the next boundary.
    sonar::settings_replay_end();
    CHECK_EQ(sl_settings_get_int(speed), int64_t{5});
    CHECK_EQ(sl_settings_get_int(level), int64_t{4});
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    CHECK_EQ(sl_settings_get_int(mode), int64_t{2});
    CHECK_EQ(sl_settings_get_int(speed), int64_t{8});
    CHECK_EQ(sl_settings_get_int(level), int64_t{1});
    REQUIRE_EQ(sl_settings_get_info(speed, &info), SL_OK);
    CHECK(!info.pending);
}

TEST_CASE("a watch may read and change settings") {
    Library library;
    const sl_setting a = add_int("port.a", 0, 0, 0);
    const sl_setting b = add_int("port.b", 0, 0, 0);
    struct Mirror {
        sl_setting from, to;
        static void copy(void* user, sl_setting setting) {
            auto* self = static_cast<Mirror*>(user);
            if (setting.id == self->from.id)
                (void)sl_settings_set_int(self->to, sl_settings_get_int(self->from) * 2);
        }
    } mirror{a, b};
    REQUIRE_EQ(sl_settings_add_watch(&Mirror::copy, &mirror), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(a, 21), SL_OK);
    CHECK_EQ(sl_settings_get_int(b), int64_t{42});
}

TEST_CASE("watches are limited") {
    Library library;
    Recorder recorders[SL_SETTINGS_MAX_WATCHES + 1];
    for (uint32_t i = 0; i < SL_SETTINGS_MAX_WATCHES; ++i)
        CHECK_EQ(sl_settings_add_watch(&Recorder::record, &recorders[i]), SL_OK);
    CHECK_EQ(sl_settings_add_watch(&Recorder::record, &recorders[SL_SETTINGS_MAX_WATCHES]), SL_ERROR_BUSY);
    CHECK_EQ(sl_settings_add_watch(nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("a saved document loads back to the same values") {
    Library library;
    sl_setting_desc desc{};
    desc.key = "port.text";
    desc.type = SL_SETTING_STRING;
    const sl_setting text_setting = add(desc);
    desc = {};
    desc.key = "port.ratio";
    desc.type = SL_SETTING_FLOAT;
    const sl_setting ratio = add(desc);
    const sl_setting count = add_int("port.count", 0, 0, 0);
    REQUIRE_EQ(sl_settings_set_string(text_setting, "line\nbreak \"quoted\" \xe2\x9c\x93"), SL_OK);
    REQUIRE_EQ(sl_settings_set_float(ratio, 1.0 / 3.0), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(count, INT64_MIN), SL_OK);

    char first[512];
    const std::string_view document = saved(first, sizeof first);
    REQUIRE_EQ(sl_settings_reset(text_setting), SL_OK);
    REQUIRE_EQ(sl_settings_reset(ratio), SL_OK);
    REQUIRE_EQ(sl_settings_reset(count), SL_OK);
    REQUIRE_EQ(sl_settings_load_text(document.data(), document.size(), nullptr), SL_OK);
    CHECK_EQ(sl_settings_get_float(ratio), 1.0 / 3.0);
    CHECK_EQ(sl_settings_get_int(count), INT64_MIN);
    char second[512];
    CHECK(saved(second, sizeof second) == document);
}

TEST_CASE("settings load from and save to the settings file") {
    sonar::test::TempDir tmp("settings_file");
    Library library;
    const std::string root = tmp.str();
    sl_fs_desc fs{};
    fs.user_root = root.c_str();
    fs.io_threads = 1;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);

    // A first run has no file.
    CHECK_EQ(sl_settings_load_file(nullptr, nullptr), SL_ERROR_NOT_FOUND);
    REQUIRE_EQ(sl_settings_set_int(volume, 40), SL_OK);
    REQUIRE_EQ(sl_settings_save_file(nullptr), SL_OK);
    char dir[SL_FS_PATH_SIZE];
    REQUIRE_EQ(sl_fs_user_dir(SL_USER_DIR_CONFIG, dir, sizeof dir, nullptr), SL_OK);
    CHECK(std::filesystem::exists(std::filesystem::path(dir) / "settings.toml"));

    REQUIRE_EQ(sl_settings_reset(volume), SL_OK);
    CHECK_EQ(sl_settings_get_int(volume), int64_t{100});
    REQUIRE_EQ(sl_settings_load_file(SL_SETTINGS_DEFAULT_PATH, nullptr), SL_OK);
    CHECK_EQ(sl_settings_get_int(volume), int64_t{40});

    // A broken file reports its place and changes nothing.
    static const char broken[] = "[sonar.audio]\nvolume = \n";
    REQUIRE_EQ(sl_fs_write_atomic("config:settings.toml", broken, sizeof broken - 1), SL_OK);
    sl_settings_error error{};
    CHECK_EQ(sl_settings_load_file(nullptr, &error), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(error.line, 2u);
    CHECK(error.message != nullptr);
    CHECK_EQ(sl_settings_get_int(volume), int64_t{40});

    // Any virtual path; an empty file stores nothing.
    REQUIRE_EQ(sl_fs_write_atomic("user:empty.toml", "", 0), SL_OK);
    REQUIRE_EQ(sl_settings_load_file("user:empty.toml", nullptr), SL_OK);
    CHECK_EQ(sl_settings_get_int(volume), int64_t{100});
    sl_fs_shutdown();
}

namespace {

// The settings file's host path under a started file system's config directory.
std::string settings_file() {
    char dir[SL_FS_PATH_SIZE];
    REQUIRE_EQ(sl_fs_user_dir(SL_USER_DIR_CONFIG, dir, sizeof dir, nullptr), SL_OK);
    return (std::filesystem::path(dir) / "settings.toml").string();
}

// The stored values' document, as a save writes it.
std::string document() {
    char text[512];
    return std::string(saved(text, sizeof text));
}

// Waits up to ten seconds for the host file to hold `text`, as a loaded machine may be slow to run the autosave.
bool file_becomes(const std::string& path, std::string_view text) {
    for (int i = 0; i < 2000; ++i) {
        if (sonar::test::read_host_file(path) == text)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    return false;
}

} // namespace

TEST_CASE("the autosave writes a change once it holds, and only a change") {
    sonar::test::TempDir tmp("settings_autosave");
    Library library;
    const std::string root = tmp.str();
    sl_fs_desc fs{};
    fs.user_root = root.c_str();
    fs.io_threads = 1;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);
    REQUIRE_EQ(sl_settings_set_int(volume, 40), SL_OK);
    const std::string file = settings_file();

    // A change that holds is written with no stop.
    REQUIRE_EQ(sl_settings_autosave(nullptr, 0), SL_OK);
    CHECK_EQ(sl_settings_autosave(nullptr, 0), SL_ERROR_ALREADY_INITIALIZED);
    REQUIRE_EQ(sl_settings_set_int(volume, 60), SL_OK);
    CHECK(file_becomes(file, document()));
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);

    // The file as the player left it, which a run that changes nothing, or changes a setting and back, never
    // rewrites, even at its stop.
    static const char player[] = "# the player's\n[sonar.audio]\nvolume = 60\n";
    const uint64_t hour = uint64_t{3600} * 1000000000u;
    REQUIRE_EQ(sl_fs_write_atomic(SL_SETTINGS_DEFAULT_PATH, player, sizeof player - 1), SL_OK);
    REQUIRE_EQ(sl_settings_autosave(nullptr, hour), SL_OK);
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);
    CHECK_EQ(sonar::test::read_host_file(file), std::string(player));
    REQUIRE_EQ(sl_settings_autosave(nullptr, hour), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 50), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 60), SL_OK);
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);
    CHECK_EQ(sonar::test::read_host_file(file), std::string(player));

    // A change waits for its settle, however long; the stop writes it at once.
    REQUIRE_EQ(sl_settings_autosave(nullptr, hour), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 70), SL_OK);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    CHECK_EQ(sonar::test::read_host_file(file), std::string(player));
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);
    CHECK_EQ(sonar::test::read_host_file(file), document());

    // So does sl_shutdown, before the file system stops.
    REQUIRE_EQ(sl_settings_autosave(nullptr, hour), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 80), SL_OK);
    const std::string last = document();
    sl_shutdown();
    CHECK_EQ(sonar::test::read_host_file(file), last);
}

TEST_CASE("a flush writes a settling change at once, on any thread, and the autosave goes on") {
    sonar::test::TempDir tmp("settings_autosave_flush");
    Library library;
    const std::string root = tmp.str();
    sl_fs_desc fs{};
    fs.user_root = root.c_str();
    fs.io_threads = 1;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);
    const std::string file = settings_file();
    const uint64_t hour = uint64_t{3600} * 1000000000u;
    CHECK_EQ(sl_settings_autosave_flush(), SL_OK); // none runs

    // Nothing changed, so nothing is written.
    REQUIRE_EQ(sl_settings_autosave(nullptr, hour), SL_OK);
    CHECK_EQ(sl_settings_autosave_flush(), SL_OK);
    CHECK(!sonar::test::host_exists(file));

    // A change that would hold an hour first is written at a flush, which another thread asks for, as a game's reset
    // does, and the autosave goes on.
    REQUIRE_EQ(sl_settings_set_int(volume, 30), SL_OK);
    sl_result flushed = SL_ERROR_IO;
    std::thread game([&] { flushed = sl_settings_autosave_flush(); });
    game.join();
    CHECK_EQ(flushed, SL_OK);
    CHECK_EQ(sonar::test::read_host_file(file), document());
    REQUIRE_EQ(sl_settings_set_int(volume, 20), SL_OK);
    CHECK_EQ(sl_settings_autosave_flush(), SL_OK);
    CHECK_EQ(sonar::test::read_host_file(file), document());

    // Flushes on another thread while the values change and the autosave stops: each returns, and the file holds the
    // last value.
    std::atomic<bool> done{false};
    std::thread flusher([&] {
        while (!done.load())
            (void)sl_settings_autosave_flush();
    });
    for (int i = 0; i < 200; ++i)
        CHECK_EQ(sl_settings_set_int(volume, i % 100), SL_OK);
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);
    done = true;
    flusher.join();
    CHECK_EQ(sonar::test::read_host_file(file), document());
    CHECK_EQ(sl_settings_autosave_flush(), SL_OK); // none runs
    sl_fs_shutdown();
}

TEST_CASE("an autosave that cannot write says so at its stop") {
    sonar::test::TempDir tmp("settings_autosave_fails");
    Library library;
    const std::string root = tmp.str();
    sl_fs_desc fs{};
    fs.user_root = root.c_str();
    fs.io_threads = 1;
    REQUIRE_EQ(sl_fs_init(&fs), SL_OK);
    const sl_setting volume = add_int("sonar.audio.volume", 100, 0, 100);

    // No mount has the name, so every write fails, is logged, and is made again at the next change and at the stop.
    REQUIRE_EQ(sl_settings_autosave("nowhere:settings.toml", 0), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 40), SL_OK);
    CHECK_EQ(sl_settings_autosave_stop(), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_settings_autosave_stop(), SL_OK);

    // And at a flush.
    REQUIRE_EQ(sl_settings_autosave("nowhere:settings.toml", uint64_t{3600} * 1000000000u), SL_OK);
    REQUIRE_EQ(sl_settings_set_int(volume, 50), SL_OK);
    CHECK_EQ(sl_settings_autosave_flush(), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_settings_autosave_stop(), SL_ERROR_NOT_FOUND);
    sl_fs_shutdown();
}

TEST_CASE("settings enumerate in registration order with their descriptors") {
    CHECK_EQ(sl_settings_count(), 0u);
    CHECK_EQ(sl_settings_at(0).id, 0u);
    Library library;
    // A key the file knows first does not count until it is registered.
    REQUIRE_EQ(load("port.later = 3\n"), SL_OK);
    CHECK_EQ(sl_settings_count(), 0u);

    sl_setting_desc desc{};
    desc.key = "port.game.difficulty";
    desc.type = SL_SETTING_INT;
    desc.apply = SL_SETTING_APPLY_TICK;
    desc.label = "Difficulty";
    desc.help = "How hard the game is.";
    desc.default_int = 1;
    desc.min_int = 0;
    desc.max_int = 3;
    const sl_setting difficulty = add(desc);
    const sl_setting backend = add_choice("sonar.video.backend", 2);
    const sl_setting later = add_int("port.later", 0, 0, 0);
    const sl_setting flag = add_bool("sonar.debug.flag", 1);

    REQUIRE_EQ(sl_settings_count(), 4u);
    CHECK_EQ(sl_settings_at(0).id, difficulty.id);
    CHECK_EQ(sl_settings_at(1).id, backend.id);
    CHECK_EQ(sl_settings_at(2).id, later.id);
    CHECK_EQ(sl_settings_at(3).id, flag.id);
    CHECK_EQ(sl_settings_at(4).id, 0u);

    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(difficulty, &info), SL_OK);
    CHECK_EQ(std::string_view(info.key), std::string_view("port.game.difficulty"));
    CHECK_EQ(std::string_view(info.label), std::string_view("Difficulty"));
    CHECK_EQ(std::string_view(info.help), std::string_view("How hard the game is."));
    CHECK_EQ(info.type, SL_SETTING_INT);
    CHECK_EQ(info.apply, SL_SETTING_APPLY_TICK);
    CHECK_EQ(info.min_int, int64_t{0});
    CHECK_EQ(info.max_int, int64_t{3});
    CHECK_EQ(info.target_int, int64_t{1});
    CHECK_EQ(info.pending, 0);

    // The target moves at once; the value in effect waits for the tick boundary.
    REQUIRE_EQ(sl_settings_set_int(difficulty, 3), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(difficulty, &info), SL_OK);
    CHECK_EQ(info.target_int, int64_t{3});
    CHECK_EQ(info.pending, 1);
    CHECK_EQ(sl_settings_get_int(difficulty), int64_t{1});
    sonar::settings_apply(SL_SETTING_APPLY_TICK);
    REQUIRE_EQ(sl_settings_get_info(difficulty, &info), SL_OK);
    CHECK_EQ(info.pending, 0);

    REQUIRE_EQ(sl_settings_get_info(later, &info), SL_OK);
    CHECK_EQ(info.target_int, int64_t{3}); // adopted from the file
    CHECK_EQ(info.min_int, INT64_MIN);
    CHECK_EQ(info.max_int, INT64_MAX);
    CHECK_EQ(std::string_view(info.label), std::string_view(""));

    REQUIRE_EQ(sl_settings_get_info(backend, &info), SL_OK);
    CHECK_EQ(info.choice_count, 4u);
    CHECK_EQ(info.target_int, int64_t{2});
    CHECK_EQ(std::string_view(sl_settings_get_choice_name(backend, 3)), std::string_view("gl"));
    CHECK(sl_settings_get_choice_name(backend, 4) == nullptr);
    CHECK(sl_settings_get_choice_name(difficulty, 0) == nullptr);

    CHECK_EQ(sl_settings_get_info(sl_setting{999}, &info), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_get_info(flag, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("a setting's presentation registers and comes back") {
    CHECK(sl_settings_get_choice_label(sl_setting{1}, 0) == nullptr);
    CHECK_EQ(sl_settings_get_cost(sl_setting{1}, 0), SL_SETTING_COST_UNKNOWN);
    CHECK(sl_settings_get_unit(sl_setting{1}) == nullptr);
    CHECK(sl_settings_get_zero_label(sl_setting{1}) == nullptr);
    Library library;

    // The caller's arrays and texts go away after registration: the library keeps its own copies.
    sl_setting choice{}, number{}, plain{}, flag{};
    {
        std::string labels[] = {"Vulkan", "Metal", "Direct3D 12", "OpenGL"};
        const char* label_ptrs[] = {labels[0].c_str(), labels[1].c_str(), labels[2].c_str(), labels[3].c_str()};
        sl_setting_cost costs[] = {SL_SETTING_COST_FREE, SL_SETTING_COST_LIGHT, SL_SETTING_COST_MODERATE,
                                   SL_SETTING_COST_HEAVY};
        sl_setting_desc desc{};
        desc.key = "port.video.backend";
        desc.type = SL_SETTING_CHOICE;
        desc.choices = backends;
        desc.choice_count = 4;
        desc.choice_labels = label_ptrs;
        desc.choice_costs = costs;
        desc.gpu_cost = SL_SETTING_COST_HEAVY;
        choice = add(desc);
        for (std::string& label : labels)
            label.assign(label.size(), 'x');
        for (sl_setting_cost& cost : costs)
            cost = SL_SETTING_COST_SAVES;

        std::string unit = " Hz", zero = "Display";
        desc = {};
        desc.key = "port.video.limit";
        desc.type = SL_SETTING_INT;
        desc.max_int = 500;
        desc.unit = unit.c_str();
        desc.zero_label = zero.c_str();
        desc.gpu_cost = SL_SETTING_COST_LIGHT;
        number = add(desc);
        unit.assign(3, 'x');
        zero.assign(7, 'x');
    }
    plain = add_choice("port.video.plain", 0);
    flag = add_bool("port.video.flag", 0);

    CHECK_EQ(std::string_view(sl_settings_get_choice_label(choice, 2)), std::string_view("Direct3D 12"));
    CHECK(sl_settings_get_choice_label(choice, 4) == nullptr);
    CHECK_EQ(sl_settings_get_cost(choice, 0), SL_SETTING_COST_FREE);
    CHECK_EQ(sl_settings_get_cost(choice, 3), SL_SETTING_COST_HEAVY);
    CHECK_EQ(sl_settings_get_cost(choice, 9), SL_SETTING_COST_HEAVY); // out of range: gpu_cost
    CHECK_EQ(std::string_view(sl_settings_get_unit(choice)), std::string_view(""));

    CHECK_EQ(std::string_view(sl_settings_get_unit(number)), std::string_view(" Hz"));
    CHECK_EQ(std::string_view(sl_settings_get_zero_label(number)), std::string_view("Display"));
    CHECK_EQ(sl_settings_get_cost(number, 0), SL_SETTING_COST_LIGHT);
    CHECK(sl_settings_get_choice_label(number, 0) == nullptr);

    // Zeroed, the presentation is none.
    CHECK(sl_settings_get_choice_label(plain, 0) == nullptr);
    CHECK_EQ(sl_settings_get_cost(plain, 0), SL_SETTING_COST_UNKNOWN);
    CHECK_EQ(std::string_view(sl_settings_get_unit(flag)), std::string_view(""));
    CHECK_EQ(std::string_view(sl_settings_get_zero_label(flag)), std::string_view(""));
    CHECK_EQ(sl_settings_get_cost(flag, 0), SL_SETTING_COST_UNKNOWN);

    CHECK(sl_settings_get_unit(sl_setting{999}) == nullptr);
    CHECK_EQ(sl_settings_get_cost(sl_setting{999}, 0), SL_SETTING_COST_UNKNOWN);
}

TEST_CASE("registration refuses a presentation that does not fit") {
    Library library;
    const auto rejected = [](sl_setting_desc desc) {
        sl_setting setting{};
        return sl_settings_register(&desc, &setting) == SL_ERROR_INVALID_ARGUMENT && setting.id == 0 &&
               sl_settings_find(desc.key).id == 0;
    };
    const std::string long_text(SL_SETTINGS_LABEL_MAX_LEN + 1, 'a'), longest(SL_SETTINGS_LABEL_MAX_LEN, 'a');

    sl_setting_desc choice{};
    choice.key = "port.p.choice";
    choice.type = SL_SETTING_CHOICE;
    choice.choices = backends;
    choice.choice_count = 4;
    const char* const missing[] = {"A", nullptr, "C", "D"};
    const char* const empty[] = {"A", "", "C", "D"};
    const char* const too_long[] = {"A", long_text.c_str(), "C", "D"};
    const char* const fits[] = {"A", longest.c_str(), "C", "D"};
    for (const char* const* labels : {missing, empty, too_long}) {
        choice.choice_labels = labels;
        CHECK(rejected(choice));
    }
    choice.choice_labels = nullptr;
    const sl_setting_cost bad_costs[] = {SL_SETTING_COST_FREE, static_cast<sl_setting_cost>(6), SL_SETTING_COST_FREE,
                                         SL_SETTING_COST_FREE};
    choice.choice_costs = bad_costs;
    CHECK(rejected(choice));
    choice.choice_costs = nullptr;
    choice.gpu_cost = static_cast<sl_setting_cost>(7);
    CHECK(rejected(choice));
    choice.gpu_cost = SL_SETTING_COST_UNKNOWN;
    choice.unit = "%";
    CHECK(rejected(choice)); // a unit is a number's
    choice.unit = nullptr;
    choice.choice_labels = fits;
    add(choice);

    sl_setting_desc flag{};
    flag.key = "port.p.flag";
    flag.type = SL_SETTING_BOOL;
    flag.choice_labels = fits;
    CHECK(rejected(flag)); // labels are a choice's
    flag.choice_labels = nullptr;
    flag.zero_label = "Off";
    CHECK(rejected(flag));

    sl_setting_desc number{};
    number.key = "port.p.number";
    number.type = SL_SETTING_INT;
    number.default_int = 5;
    number.min_int = 1;
    number.max_int = 10;
    number.zero_label = "None";
    CHECK(rejected(number)); // 0 is outside 1..10
    number.zero_label = nullptr;
    number.unit = long_text.c_str();
    CHECK(rejected(number));
    number.unit = longest.c_str();
    number.min_int = -10;
    number.zero_label = "None";
    add(number);

    sl_setting_desc real{};
    real.key = "port.p.real";
    real.type = SL_SETTING_FLOAT;
    real.default_float = 2.0;
    real.min_float = 1.0;
    real.max_float = 3.0;
    real.zero_label = "None";
    CHECK(rejected(real));
    real.min_float = real.max_float = 0.0; // unbounded holds 0
    add(real);
}

TEST_CASE("an unavailable setting keeps its value and says why") {
    CHECK_EQ(sl_settings_set_available(sl_setting{1}, 0, nullptr), SL_ERROR_NOT_INITIALIZED);
    Library library;
    const sl_setting bloom = add_bool("sonar.video.bloom", 1);
    const sl_setting level = add_int("sonar.video.level", 2, 0, 4);

    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK_EQ(info.unavailable, 0);
    CHECK_EQ(std::string_view(info.unavailable_note), std::string_view(""));

    // NULL gives the default note; a note is copied.
    REQUIRE_EQ(sl_settings_set_available(bloom, 0, nullptr), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK_EQ(info.unavailable, 1);
    CHECK_EQ(std::string_view(info.unavailable_note), std::string_view("Not available on this system"));
    char note[] = "Needs compute shaders";
    REQUIRE_EQ(sl_settings_set_available(level, 0, note), SL_OK);
    note[0] = 'X';
    REQUIRE_EQ(sl_settings_get_info(level, &info), SL_OK);
    CHECK_EQ(std::string_view(info.unavailable_note), std::string_view("Needs compute shaders"));
    // A note already kept stays where it is while others are added.
    const char* kept = info.unavailable_note;
    for (int i = 0; i < 40; ++i) {
        char other[32];
        std::snprintf(other, sizeof other, "reason %d", i);
        REQUIRE_EQ(sl_settings_set_available(bloom, 0, other), SL_OK);
    }
    CHECK_EQ(std::string_view(kept), std::string_view("Needs compute shaders"));
    REQUIRE_EQ(sl_settings_set_available(bloom, 0, "Needs compute shaders"), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK(info.unavailable_note == kept);

    // The value is untouched: changed, saved and read back as before.
    REQUIRE_EQ(sl_settings_set_int(level, 4), SL_OK);
    CHECK_EQ(sl_settings_get_int(level), int64_t{4});
    char text[256];
    CHECK(saved(text, sizeof text).find("level = 4") != std::string_view::npos);

    REQUIRE_EQ(sl_settings_set_available(level, 1, "ignored"), SL_OK);
    REQUIRE_EQ(sl_settings_get_info(level, &info), SL_OK);
    CHECK_EQ(info.unavailable, 0);
    CHECK_EQ(std::string_view(info.unavailable_note), std::string_view(""));

    CHECK_EQ(sl_settings_set_available(sl_setting{999}, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_available(bloom, 0, ""), SL_ERROR_INVALID_ARGUMENT);
    const std::string long_note(SL_SETTINGS_NOTE_MAX_LEN + 1, 'n');
    CHECK_EQ(sl_settings_set_available(bloom, 0, long_note.c_str()), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_available(bloom, 0, long_note.substr(1).c_str()), SL_OK);
}

TEST_CASE("an unavailable choice keeps the setting's value and says why") {
    CHECK_EQ(sl_settings_set_choice_available(sl_setting{1}, 0, 0, nullptr), SL_ERROR_NOT_INITIALIZED);
    CHECK(sl_settings_get_choice_note(sl_setting{1}, 0) == nullptr);
    Library library;
    const sl_setting backend = add_choice("sonar.video.backend", 0);
    const sl_setting bloom = add_bool("sonar.video.bloom", 1);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK(sl_settings_get_choice_note(backend, i) == nullptr);

    // NULL gives the default note; a note is copied and kept like a setting's.
    REQUIRE_EQ(sl_settings_set_choice_available(backend, 1, 0, nullptr), SL_OK);
    CHECK_EQ(std::string_view(sl_settings_get_choice_note(backend, 1)),
             std::string_view("Not available on this system"));
    char note[] = "No OpenGL here: Vulkan is used instead";
    REQUIRE_EQ(sl_settings_set_choice_available(backend, 3, 0, note), SL_OK);
    note[0] = 'X';
    const char* kept = sl_settings_get_choice_note(backend, 3);
    CHECK_EQ(std::string_view(kept), std::string_view("No OpenGL here: Vulkan is used instead"));
    CHECK(sl_settings_get_choice_note(backend, 0) == nullptr);
    CHECK(sl_settings_get_choice_note(backend, 2) == nullptr);
    REQUIRE_EQ(sl_settings_set_available(bloom, 0, "No OpenGL here: Vulkan is used instead"), SL_OK);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK(info.unavailable_note == kept);

    // The setting stays available and its value is untouched: chosen, saved and read back.
    REQUIRE_EQ(sl_settings_get_info(backend, &info), SL_OK);
    CHECK_EQ(info.unavailable, 0);
    REQUIRE_EQ(sl_settings_set_choice(backend, 3), SL_OK);
    CHECK_EQ(sl_settings_get_choice(backend), 3u);
    char text[256];
    CHECK(saved(text, sizeof text).find("backend = \"gl\"") != std::string_view::npos);

    REQUIRE_EQ(sl_settings_set_choice_available(backend, 3, 1, "ignored"), SL_OK);
    CHECK(sl_settings_get_choice_note(backend, 3) == nullptr);
    CHECK(sl_settings_get_choice_note(backend, 1) != nullptr);

    CHECK_EQ(sl_settings_set_choice_available(sl_setting{999}, 0, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_choice_available(bloom, 0, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_choice_available(backend, 4, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_settings_set_choice_available(backend, 0, 0, ""), SL_ERROR_INVALID_ARGUMENT);
    const std::string long_note(SL_SETTINGS_NOTE_MAX_LEN + 1, 'n');
    CHECK_EQ(sl_settings_set_choice_available(backend, 0, 0, long_note.c_str()), SL_ERROR_INVALID_ARGUMENT);
    CHECK(sl_settings_get_choice_note(backend, 4) == nullptr);
    CHECK(sl_settings_get_choice_note(bloom, 0) == nullptr);
}
