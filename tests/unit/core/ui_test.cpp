// The overlay through its C API (ui.h) and its internal hooks (ui/ui.hpp), headless: ImGui with no GPU, driven
// by synthetic input events. Widgets are found by label through ImGui's item hooks and clicked at their
// rectangles.
#include "ui/ui.hpp"

#include <sonar/input.h>
#include <sonar/settings.h>
#include <sonar/ui.h>
#include <sonar/ui_imgui.hpp>

#include "sl_test.hpp"

#include <atomic>
#include <cstring>
#include <set>
#include <string>
#include <vector>

extern "C" int sl_test_ui_c(void);

namespace {

constexpr uint32_t key_f1 = 58, key_f2 = 59, key_a = 4, key_space = 44, key_return = 40, key_down = 81, key_up = 82,
                   key_right = 79, key_escape = 41;
constexpr uint32_t width = 1280, height = 720;

// Counts every library allocation, so a test can show a frame allocates nothing.
std::atomic<uint64_t> allocations{0};

void* counting_alloc(void*, size_t size, size_t align) {
    allocations.fetch_add(1);
    const sl_allocator* system = sl_allocator_system();
    return system->alloc(system->user, size, align);
}

void counting_free(void*, void* ptr, size_t size, size_t align) {
    const sl_allocator* system = sl_allocator_system();
    system->free(system->user, ptr, size, align);
}

const sl_allocator counting{counting_alloc, counting_free, nullptr};

struct Item {
    std::string label; // as submitted, without any "##" suffix
    float x0, y0, x1, y1;
};

// sl_init with the counting allocator and sl_ui_init for one test case, the widgets each frame submits, and
// input helpers; sl_shutdown at its end.
class Library {
  public:
    explicit Library(const sl_ui_desc* desc = nullptr) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "ui-test";
        init.log_level = SL_LOG_WARN;
        init.flags = SL_INIT_NO_LOG_FILE;
        init.allocator = &counting;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_ui_init(desc), SL_OK);
        items_.reserve(1024);
        sonar::ui_set_item_hook(record, this);
    }
    ~Library() {
        sonar::ui_set_item_hook(nullptr, nullptr);
        sl_shutdown();
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    void frame(int count = 1, const sl_resolved_frame* resolved = nullptr) {
        for (int i = 0; i < count; ++i) {
            items_.clear();
            sl_ui_frame_desc desc{};
            desc.width = width;
            desc.height = height;
            desc.resolved = resolved;
            REQUIRE_EQ(sl_ui_frame(&desc), SL_OK);
        }
    }

    // The widget the last frame submitted with this label, or null.
    const Item* find(const char* label) const {
        for (const Item& item : items_)
            if (item.label == label)
                return &item;
        return nullptr;
    }
    bool shows(const char* label) const { return find(label) != nullptr; }
    // Whether a label the last frame submitted contains `text`.
    bool shows_part(const char* text) const {
        for (const Item& item : items_)
            if (item.label.find(text) != std::string::npos)
                return true;
        return false;
    }

    int event(sl_ui_event_type type, uint32_t code, bool down, float x = 0, float y = 0) {
        sl_ui_event e{};
        e.type = type;
        e.code = code;
        e.down = down ? 1 : 0;
        e.x = x;
        e.y = y;
        return sl_ui_handle_event(&e);
    }
    int move(float x, float y) { return event(SL_UI_EVENT_MOUSE_MOVE, 0, false, x, y); }

    // Clicks a widget at a fraction of its width, across three frames: over it, pressed, released.
    void click(const char* label, float across = 0.5f) {
        const Item* item = find(label);
        REQUIRE(item != nullptr);
        const float x = item->x0 + (item->x1 - item->x0) * across, y = (item->y0 + item->y1) * 0.5f;
        move(x, y);
        frame();
        event(SL_UI_EVENT_MOUSE_BUTTON, 0, true);
        frame();
        event(SL_UI_EVENT_MOUSE_BUTTON, 0, false);
        frame();
    }

    // Presses and releases a key, a frame each.
    void key(uint32_t code) {
        event(SL_UI_EVENT_KEY, code, true);
        frame();
        event(SL_UI_EVENT_KEY, code, false);
        frame();
    }

  private:
    static void record(void* user, const char* label, float x0, float y0, float x1, float y1) {
        auto& self = *static_cast<Library*>(user);
        const char* hashes = std::strstr(label, "##");
        self.items_.push_back(Item{
            hashes ? std::string(label, static_cast<size_t>(hashes - label)) : std::string(label), x0, y0, x1, y1});
    }

    std::vector<Item> items_;
};

sl_setting add_setting(const sl_setting_desc& desc) {
    sl_setting setting{0};
    REQUIRE_EQ(sl_settings_register(&desc, &setting), SL_OK);
    return setting;
}

sl_setting add_bool(const char* key, const char* label, uint32_t flags = 0) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_BOOL;
    desc.label = label;
    desc.flags = flags;
    return add_setting(desc);
}

sl_setting add_int(const char* key, const char* label, int64_t value, int64_t min, int64_t max,
                   sl_setting_apply apply = SL_SETTING_APPLY_NOW) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_INT;
    desc.label = label;
    desc.apply = apply;
    desc.default_int = value;
    desc.min_int = min;
    desc.max_int = max;
    return add_setting(desc);
}

const char* const modes[] = {"low", "mid", "high"};

sl_setting add_choice(const char* key, const char* label) {
    sl_setting_desc desc{};
    desc.key = key;
    desc.type = SL_SETTING_CHOICE;
    desc.label = label;
    desc.choices = modes;
    desc.choice_count = 3;
    return add_setting(desc);
}

// A statistics source with fixed data, counting its calls.
class StubStats final : public sonar::ui::StatsSource {
  public:
    uint32_t frame_records(sl_window, sl_frame_record* out, uint32_t capacity) override {
        ++frame_calls;
        const uint32_t count = capacity < 3 ? capacity : 3;
        for (uint32_t i = 0; i < count; ++i) {
            out[i] = sl_frame_record{};
            out[i].index = 10 + i;
            out[i].cpu_ns = 4'000'000;
            out[i].interval_ns = i ? 16'666'667 : 0;
            out[i].wait_ns = 1'000'000;
            out[i].alpha = 0.5f;
        }
        return count;
    }
    void render_stats(sl_render_stats& out) override {
        ++render_calls;
        out = sl_render_stats{};
        out.frames_submitted = 42;
        out.meshes = 7;
        out.resolution_target_ns = 16'666'666;
        out.gpu_present_ns = 12'000'000;
        out.presents_timed = 9;
        out.presents_over = 2;
    }
    bool target_layout(sl_target_layout& out) override {
        ++layout_calls;
        out = sl_target_layout{};
        out.width = 640;
        out.height = 480;
        out.scale = 2;
        out.draw_scale = 24;
        out.target_width = 1280;
        out.target_height = 960;
        return true;
    }
    uint32_t heaps(sonar::ui::HeapRow* out, uint32_t capacity, bool& more) override {
        ++heap_calls;
        const uint32_t count = capacity < 2 ? capacity : 2;
        for (uint32_t i = 0; i < count; ++i) {
            out[i] = sonar::ui::HeapRow{};
            std::strcpy(out[i].arena, "main");
            std::strcpy(out[i].name, i ? "audio" : "game");
            out[i].size = uint64_t{8} << 20;
            out[i].used = uint64_t{3} << 20;
            out[i].high_water = uint64_t{5} << 20;
        }
        more = true;
        return count;
    }

    int frame_calls = 0, render_calls = 0, heap_calls = 0, layout_calls = 0;
};

// Records what the overlay hands a renderer.
class RecordingRenderer final : public sonar::ui::Renderer {
  public:
    void texture_update(const sonar::ui::UiTexture& texture) override {
        ++updates;
        if (texture.id && texture.rgba8 && texture.width && texture.height && texture.update_w && texture.update_h)
            live.insert(texture.id);
    }
    void texture_destroy(uint64_t id) override { live.erase(id); }
    void draw(const sonar::ui::UiDrawData& data) override {
        ++draws;
        last_commands = data.command_count;
        textures_known = true;
        for (uint32_t i = 0; i < data.command_count; ++i) {
            const sonar::ui::UiCommand& c = data.commands[i];
            if (!live.count(c.texture) || c.first_index + c.index_count > data.index_count)
                textures_known = false;
            for (uint32_t j = 0; j < c.index_count; ++j)
                if (c.vertex_offset + data.indices[c.first_index + j] >= data.vertex_count)
                    textures_known = false;
        }
    }

    std::set<uint64_t> live;
    int updates = 0, draws = 0;
    uint32_t last_commands = 0;
    bool textures_known = false;
};

} // namespace

TEST_CASE("the overlay reports its lifecycle errors") {
    sl_ui_frame_desc frame{};
    frame.width = width;
    frame.height = height;
    sl_ui_event event{};
    event.type = SL_UI_EVENT_KEY;
    event.code = key_f1;
    event.down = 1;
    sl_ui_page_desc page{};
    page.title = "Page";
    CHECK_EQ(sl_ui_init(nullptr), SL_ERROR_NOT_INITIALIZED); // before sl_init
    CHECK_EQ(sl_ui_is_initialized(), 0);
    CHECK_EQ(sl_ui_show(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_ui_hide(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_ui_toggle(), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_ui_frame(&frame), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_ui_handle_event(&event), 0);
    CHECK_EQ(sl_ui_wants_input(), 0u);
    CHECK_EQ(sl_ui_is_visible(), 0);
    CHECK_EQ(sl_ui_add_page(&page, nullptr), SL_ERROR_NOT_INITIALIZED);
    CHECK_EQ(sl_ui_find_page("Settings").id, 0u);
    CHECK_EQ(sonar::ui_set_renderer(nullptr), false);
    CHECK_EQ(sonar::ui_draw_data().vertex_count, 0u);

    {
        Library library;
        CHECK_EQ(sl_ui_is_initialized(), 1);
        CHECK_EQ(sl_ui_init(nullptr), SL_ERROR_ALREADY_INITIALIZED);
        CHECK_EQ(sl_ui_frame(nullptr), SL_ERROR_INVALID_ARGUMENT);
        sl_ui_frame_desc empty{};
        CHECK_EQ(sl_ui_frame(&empty), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_ui_handle_event(nullptr), 0);

        // sonarlib's pages, which stay.
        const sl_ui_page settings = sl_ui_find_page("Settings");
        CHECK(settings.id != 0);
        CHECK(sl_ui_find_page("Statistics").id != 0);
        CHECK(sl_ui_find_page("Saves").id != 0);
        CHECK_EQ(sl_ui_find_page("Nope").id, 0u);
        CHECK_EQ(sl_ui_find_page(nullptr).id, 0u);
        CHECK_EQ(sl_ui_remove_page(settings), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_ui_remove_page(sl_ui_page{0}), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_ui_select_page(sl_ui_page{999}), SL_ERROR_INVALID_ARGUMENT);

        // Descriptors.
        CHECK_EQ(sl_ui_add_page(nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
        sl_ui_page_desc untitled{};
        CHECK_EQ(sl_ui_add_page(&untitled, nullptr), SL_ERROR_INVALID_ARGUMENT);
        std::string long_title(SL_UI_MAX_TITLE, 'x');
        sl_ui_page_desc too_long{};
        too_long.title = long_title.c_str();
        CHECK_EQ(sl_ui_add_page(&too_long, nullptr), SL_ERROR_INVALID_ARGUMENT);
        const sl_ui_item no_text{SL_UI_ITEM_TEXT, nullptr};
        sl_ui_page_desc bad_item{};
        bad_item.title = "Bad";
        bad_item.items = &no_text;
        bad_item.item_count = 1;
        CHECK_EQ(sl_ui_add_page(&bad_item, nullptr), SL_ERROR_INVALID_ARGUMENT);
        bad_item.items = nullptr;
        CHECK_EQ(sl_ui_add_page(&bad_item, nullptr), SL_ERROR_INVALID_ARGUMENT);
        sl_ui_custom_page_desc no_draw{};
        no_draw.title = "Custom";
        CHECK_EQ(sl_ui_add_custom_page(&no_draw, nullptr), SL_ERROR_INVALID_ARGUMENT);

        // Page slots: sonarlib's three and the port's.
        sl_ui_page added{0};
        for (int i = 3; i < SL_UI_MAX_PAGES; ++i)
            REQUIRE_EQ(sl_ui_add_page(&page, &added), SL_OK);
        CHECK_EQ(sl_ui_add_page(&page, nullptr), SL_ERROR_BUSY);
        CHECK_EQ(sl_ui_find_page("Page").id + SL_UI_MAX_PAGES - 4, added.id);
        CHECK_EQ(sl_ui_remove_page(added), SL_OK);
        CHECK_EQ(sl_ui_remove_page(added), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_ui_add_page(&page, nullptr), SL_OK);
        CHECK_EQ(sl_ui_set_save_store(sl_save_store{0}), SL_OK);
    }
    // sl_shutdown stopped the overlay.
    CHECK_EQ(sl_ui_is_initialized(), 0);

    sl_init_desc init{};
    init.api_version = SL_API_VERSION;
    init.app_name = "ui-test";
    init.log_level = SL_LOG_WARN;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_ui_desc unknown_flag{};
    unknown_flag.flags = 0x80;
    CHECK_EQ(sl_ui_init(&unknown_flag), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ui_is_initialized(), 0);
    CHECK_EQ(sl_ui_init(nullptr), SL_OK);
    sl_ui_shutdown();
    CHECK_EQ(sl_ui_is_initialized(), 0);
    sl_ui_shutdown();
    sl_shutdown();
}

TEST_CASE("the toggle key shows and hides the overlay, which then takes input") {
    Library library;
    CHECK_EQ(sl_ui_is_visible(), 0);
    CHECK_EQ(sl_ui_wants_input(), 0u);
    // Hidden: only the toggle key is taken.
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_a, true), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_a, false), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, true), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, true), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_TEXT, 0, false), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f1, true), 1);
    CHECK_EQ(sl_ui_is_visible(), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f1, false), 0); // releases pass to the game

    // Shown: keys and gamepad buttons are taken, their releases are not.
    library.move(width - 8.0f, height - 8.0f); // away from the window
    library.frame(2);
    CHECK_EQ(sl_ui_wants_input(), SL_UI_WANTS_KEYBOARD | SL_UI_WANTS_GAMEPAD);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_a, true), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_a, false), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, true), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, false), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, false, 0.5f), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_GAMEPAD_AXIS, SL_INPUT_GAMEPAD_LEFT_X, false, 0.0f), 1);
    sl_ui_event text{};
    text.type = SL_UI_EVENT_TEXT;
    text.text = "a";
    CHECK_EQ(sl_ui_handle_event(&text), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_FOCUS, 0, true), 0);
    // The mouse away from the window goes to the game; over it, to the overlay.
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, true), 0);
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, false), 0);
    // ImGui takes queued events a change per frame, so these few frames drain the queue.
    library.frame(8);
    library.move(100, 100);
    library.frame();
    CHECK_EQ(sl_ui_wants_input(), SL_UI_WANTS_KEYBOARD | SL_UI_WANTS_GAMEPAD | SL_UI_WANTS_MOUSE);
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, true), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_WHEEL, 0, false, 0, -1), 1);
    CHECK_EQ(library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, false), 0);
    library.frame();

    // The toggle key hides it again, and hidden it wants nothing.
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f1, true), 1);
    CHECK_EQ(sl_ui_is_visible(), 0);
    CHECK_EQ(sl_ui_wants_input(), 0u);
    CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f1, false), 0);

    // The C calls.
    CHECK_EQ(sl_ui_toggle(), SL_OK);
    CHECK_EQ(sl_ui_is_visible(), 1);
    CHECK_EQ(sl_ui_hide(), SL_OK);
    CHECK_EQ(sl_ui_is_visible(), 0);
    CHECK_EQ(sl_ui_show(), SL_OK);
    CHECK_EQ(sl_ui_show(), SL_OK);
    CHECK_EQ(sl_ui_is_visible(), 1);

    // The window's close button, at its title bar's right end (the window's first placement: 16, 16, 640 wide),
    // hides it.
    library.move(645, 25);
    library.frame(2);
    library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, true);
    library.frame();
    library.event(SL_UI_EVENT_MOUSE_BUTTON, 0, false);
    library.frame();
    CHECK_EQ(sl_ui_is_visible(), 0);
}

TEST_CASE("the toggle key can be another key or none") {
    sl_ui_desc desc{};
    desc.toggle_key = key_f2;
    {
        Library library(&desc);
        CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f1, true), 0);
        CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f2, true), 1);
        CHECK_EQ(sl_ui_is_visible(), 1);
    }
    desc.flags = SL_UI_NO_TOGGLE_KEY;
    {
        Library library(&desc);
        CHECK_EQ(library.event(SL_UI_EVENT_KEY, key_f2, true), 0);
        CHECK_EQ(library.event(SL_UI_EVENT_KEY, SL_UI_DEFAULT_TOGGLE_KEY, true), 0);
        CHECK_EQ(sl_ui_is_visible(), 0);
    }
}

TEST_CASE("a declarative page changes settings by clicks and keys") {
    Library library;
    const sl_setting flag = add_bool("port.flag", "Flag");
    const sl_setting count = add_int("port.count", "Count", 3, 0, 10);
    const sl_setting mode = add_choice("port.mode", "Mode");
    const sl_ui_item items[] = {
        {SL_UI_ITEM_SECTION, "General"},   {SL_UI_ITEM_SETTING, "port.flag"},   {SL_UI_ITEM_SETTING, "port.count"},
        {SL_UI_ITEM_SETTING, "port.mode"}, {SL_UI_ITEM_TEXT, "Some help text"}, {SL_UI_ITEM_SETTING, "port.later"},
    };
    sl_ui_page_desc desc{};
    desc.title = "Game";
    desc.items = items;
    desc.item_count = 6;
    sl_ui_page page{0};
    REQUIRE_EQ(sl_ui_add_page(&desc, &page), SL_OK);
    CHECK_EQ(sl_ui_find_page("Game").id, page.id);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);

    // Tabs are clicked like any widget.
    REQUIRE(library.shows("Game"));
    CHECK(!library.shows("Flag"));
    library.click("Game");
    library.frame();
    REQUIRE(library.shows("Flag"));
    CHECK(library.shows("Count"));
    CHECK(library.shows("Mode"));
    CHECK(!library.shows_part("[sim]"));

    // Bool: a click, then Space on the checkbox. A click focuses a widget without showing the keyboard's cursor,
    // and keys act only once a move shows it: down to the slider and back.
    library.click("Flag");
    CHECK_EQ(sl_settings_get_bool(flag), 1);
    library.key(key_down);
    library.key(key_up);
    library.key(key_space);
    CHECK_EQ(sl_settings_get_bool(flag), 0);

    // Int: the slider's ends, then the arrow keys while it is active.
    library.click("Count", 0.01f);
    CHECK_EQ(sl_settings_get_int(count), int64_t{0});
    library.click("Count", 0.99f);
    CHECK_EQ(sl_settings_get_int(count), int64_t{10});
    library.click("Count", 0.01f);
    library.key(key_up);
    library.key(key_down);
    library.key(key_space); // activates the slider, for the arrow keys
    library.key(key_right);
    library.key(key_right);
    library.key(key_space); // and lets it go
    CHECK_EQ(sl_settings_get_int(count), int64_t{2});

    // Choice: open the combo and click a choice; then open it and choose by keys.
    library.click("Mode");
    library.frame(); // a new popup sizes itself before it shows
    REQUIRE(library.shows("high"));
    library.click("high");
    CHECK_EQ(sl_settings_get_choice(mode), 2u);
    library.click("Mode");
    library.frame(); // a new popup sizes itself before it shows
    REQUIRE(library.shows("low"));
    library.key(key_escape);
    library.frame();
    CHECK(!library.shows("low"));
    library.click("Mode");
    library.frame(); // a new popup sizes itself before it shows
    library.click("low");
    CHECK_EQ(sl_settings_get_choice(mode), 0u);
    library.click("Mode");
    library.frame(); // a new popup sizes itself before it shows
    library.key(key_down);
    library.key(key_return);
    CHECK_EQ(sl_settings_get_choice(mode), 1u);

    // A key not registered yet shows once it is.
    library.frame();
    CHECK(!library.shows("Later"));
    const sl_setting later = add_bool("port.later", "Later");
    library.frame();
    CHECK(library.shows("Later"));
    library.click("Later");
    CHECK_EQ(sl_settings_get_bool(later), 1);

    // Removing the page shows another.
    REQUIRE_EQ(sl_ui_remove_page(page), SL_OK);
    library.frame(2);
    CHECK(!library.shows("Game"));
    CHECK(!library.shows("Flag"));
}

TEST_CASE("settings that change the simulation are marked, and their changes wait for a tick") {
    Library library;
    const sl_setting speed = add_int("sonar.test.speed", "Speed", 5, 0, 10, SL_SETTING_APPLY_TICK);
    add_bool("sonar.test.secret", "Secret", SL_SETTING_HIDDEN);
    add_bool("sonar.other.plain", "Plain");
    REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page("Settings")), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);
    // The Settings page shows sonar.* settings and leaves out hidden ones.
    CHECK(library.shows("Speed [sim]"));
    CHECK(library.shows("Plain"));
    CHECK(!library.shows("Secret"));
    CHECK(!library.shows("Speed"));

    library.click("Speed [sim]", 0.99f);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(speed, &info), SL_OK);
    CHECK_EQ(info.target_int, int64_t{10});
    CHECK_EQ(info.pending, 1);
    CHECK_EQ(sl_settings_get_int(speed), int64_t{5}); // until the next tick boundary
}

TEST_CASE("the statistics page reads its source") {
    StubStats stats;
    Library library;
    REQUIRE(sonar::ui_set_stats_source(&stats));
    REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page("Statistics")), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);
    sl_resolved_frame resolved{};
    resolved.snap_counts[SL_SNAP_NONE] = 12;
    resolved.snap_counts[SL_SNAP_CUT] = 3;
    library.frame(2, &resolved);
    CHECK(stats.frame_calls >= 4);
    CHECK(stats.render_calls >= 4);
    CHECK(stats.heap_calls >= 4);
    CHECK(stats.layout_calls >= 4); // the dynamic resolution line, its target set
    CHECK(sonar::ui_draw_data().vertex_count > 0);

    // The live source, with no window, renderer or heaps, draws too.
    REQUIRE(sonar::ui_set_stats_source(nullptr));
    library.frame(2);
    const int calls = stats.frame_calls;
    library.frame();
    CHECK_EQ(stats.frame_calls, calls);
}

TEST_CASE("the save manager lists and removes saves in a memory store") {
    Library library;
    sl_save_store_desc store_desc{};
    store_desc.flags = SL_SAVE_STORE_MEMORY;
    sl_save_store store{0};
    REQUIRE_EQ(sl_save_store_open(&store_desc, &store), SL_OK);
    const char game[] = "progress";
    for (const char* name : {"slot_a", "slot_b"}) {
        sl_save_section section{"game", 1, game, sizeof game};
        sl_save_write_desc write{};
        write.name = name;
        write.metadata.port_id = "test";
        write.metadata.play_time_ms = 3'723'000;
        write.metadata.saved_at_unix_ms = 1'700'000'000'000;
        write.sections = &section;
        write.section_count = 1;
        REQUIRE_EQ(sl_save_write(store, &write), SL_OK);
    }
    REQUIRE_EQ(sl_ui_set_save_store(store), SL_OK);
    REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page("Saves")), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);
    REQUIRE(library.shows("slot_a"));
    REQUIRE(library.shows("slot_b"));
    CHECK(!library.shows("Remove"));

    // Cancelled: the save stays.
    library.click("slot_b");
    REQUIRE(library.shows("Remove"));
    library.click("Remove");
    library.frame();
    REQUIRE(library.shows("Cancel"));
    library.click("Cancel");
    library.frame();
    CHECK(!library.shows("Cancel"));
    CHECK(library.shows("slot_b"));

    // Confirmed: the save goes, the other stays.
    library.click("slot_a");
    library.click("Remove");
    library.frame();
    REQUIRE(library.shows("Confirm"));
    library.click("Confirm");
    library.frame();
    CHECK(!library.shows("slot_a"));
    CHECK(library.shows("slot_b"));
    sl_save save{0};
    CHECK_EQ(sl_save_load(store, "slot_a", &save, nullptr), SL_ERROR_NOT_FOUND);
    REQUIRE_EQ(sl_save_load(store, "slot_b", &save, nullptr), SL_OK);
    sl_save_release(save);

    // Refresh picks up a save written meanwhile.
    sl_save_section section{"game", 1, game, sizeof game};
    sl_save_write_desc write{};
    write.name = "slot_c";
    write.sections = &section;
    write.section_count = 1;
    REQUIRE_EQ(sl_save_write(store, &write), SL_OK);
    library.frame();
    CHECK(!library.shows("slot_c"));
    library.click("Refresh");
    library.frame();
    CHECK(library.shows("slot_c"));

    REQUIRE_EQ(sl_ui_set_save_store(sl_save_store{0}), SL_OK);
    sl_save_store_close(store);
    library.frame();
    CHECK(!library.shows("slot_b"));
}

TEST_CASE("the overlay hands its renderer draw data while shown and nothing while hidden") {
    RecordingRenderer renderer, second; // outlive the overlay, which destroys its textures in them
    Library library;
    REQUIRE(sonar::ui_set_renderer(&renderer));
    library.frame();
    CHECK_EQ(renderer.draws, 1);
    CHECK_EQ(renderer.last_commands, 0u);
    CHECK_EQ(sonar::ui_draw_data().vertex_count, 0u);
    CHECK_EQ(renderer.updates, 0);

    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);
    const sonar::ui::UiDrawData data = sonar::ui_draw_data();
    CHECK(data.vertex_count > 0);
    CHECK(data.index_count > 0);
    CHECK(data.command_count > 0);
    CHECK_EQ(data.display_size[0], static_cast<float>(width));
    CHECK_EQ(renderer.draws, 3);
    CHECK(renderer.last_commands > 0);
    CHECK(!renderer.live.empty()); // the font atlas
    CHECK(renderer.textures_known);

    // A renderer attached later receives the live textures; the one detached loses them.
    REQUIRE(sonar::ui_set_renderer(&second));
    CHECK(renderer.live.empty());
    CHECK_EQ(second.live.size(), size_t{1});
    library.frame();
    CHECK(second.textures_known);

    REQUIRE_EQ(sl_ui_hide(), SL_OK);
    library.frame();
    CHECK_EQ(second.last_commands, 0u);
    CHECK_EQ(sonar::ui_draw_data().vertex_count, 0u);
    CHECK_EQ(sonar::ui_draw_data().command_count, 0u);

    // Stopping the overlay destroys its textures in the renderer.
    sl_ui_shutdown();
    CHECK(second.live.empty());
}

TEST_CASE("the default renderer attaches to each overlay that starts, unless the port attached its own") {
    RecordingRenderer sink, next, own;
    sonar::ui_set_default_renderer(&sink);
    {
        Library library;
        CHECK_EQ(sonar::ui_renderer(), &sink);
        REQUIRE_EQ(sl_ui_show(), SL_OK);
        library.frame();
        CHECK_EQ(sink.draws, 1);
        CHECK(!sink.live.empty());

        // A new default takes over from the old one, textures and all.
        sonar::ui_set_default_renderer(&next);
        CHECK_EQ(sonar::ui_renderer(), &next);
        CHECK(sink.live.empty());
        CHECK_EQ(next.live.size(), size_t{1});

        // One the port attached stays when the default changes.
        REQUIRE(sonar::ui_set_renderer(&own));
        sonar::ui_set_default_renderer(nullptr);
        CHECK_EQ(sonar::ui_renderer(), &own);
    }
    CHECK_EQ(sonar::ui_renderer(), nullptr);
    CHECK(own.live.empty());

    // An overlay that started without one takes the next default.
    Library library;
    CHECK_EQ(sonar::ui_renderer(), nullptr);
    sonar::ui_set_default_renderer(&sink);
    CHECK_EQ(sonar::ui_renderer(), &sink);
    sonar::ui_set_default_renderer(nullptr);
    CHECK_EQ(sonar::ui_renderer(), nullptr);
}

namespace {

int custom_draws = 0;

void draw_custom(void* user) {
    ++*static_cast<int*>(user);
    ImGui::TextUnformatted("Custom text");
    if (ImGui::Button("Custom button"))
        ++custom_draws;
}

} // namespace

TEST_CASE("a custom page draws with ImGui") {
    Library library;
    int calls = 0;
    sl_ui_custom_page_desc desc{};
    desc.title = "Custom";
    desc.draw = draw_custom;
    desc.user = &calls;
    sl_ui_page page{0};
    REQUIRE_EQ(sl_ui_add_custom_page(&desc, &page), SL_OK);
    REQUIRE_EQ(sl_ui_select_page(page), SL_OK);
    REQUIRE_EQ(sl_ui_show(), SL_OK);
    library.frame(2);
    CHECK_EQ(calls, 2);
    custom_draws = 0;
    library.click("Custom button");
    CHECK_EQ(custom_draws, 1);
    REQUIRE_EQ(sl_ui_remove_page(page), SL_OK);
}

TEST_CASE("a frame allocates nothing once each page has shown") {
    StubStats stats;
    RecordingRenderer renderer;
    Library library;
    add_bool("sonar.test.flag", "Flag");
    add_int("sonar.test.count", "Count", 3, 0, 10, SL_SETTING_APPLY_TICK);
    add_choice("sonar.test.mode", "Mode");
    sl_save_store_desc store_desc{};
    store_desc.flags = SL_SAVE_STORE_MEMORY;
    sl_save_store store{0};
    REQUIRE_EQ(sl_save_store_open(&store_desc, &store), SL_OK);
    REQUIRE_EQ(sl_ui_set_save_store(store), SL_OK);
    const sl_ui_item items[] = {{SL_UI_ITEM_SECTION, "Test"}, {SL_UI_ITEM_SETTING, "sonar.test.flag"}};
    sl_ui_page_desc page{};
    page.title = "Port";
    page.items = items;
    page.item_count = 2;
    REQUIRE_EQ(sl_ui_add_page(&page, nullptr), SL_OK);
    REQUIRE(sonar::ui_set_renderer(&renderer));

    // Hidden frames allocate nothing at all.
    allocations.store(0);
    library.frame(10);
    CHECK_EQ(allocations.load(), uint64_t{0});

    REQUIRE_EQ(sl_ui_show(), SL_OK);
    const char* const pages[] = {"Settings", "Statistics", "Saves", "Port"};
    sl_resolved_frame resolved{};
    for (int round = 0; round < 2; ++round) {
        for (const char* title : pages) {
            REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page(title)), SL_OK);
            library.frame(4, &resolved);
        }
    }
    // The statistics page with a stub, then the others, with the pointer moving over the window.
    REQUIRE(sonar::ui_set_stats_source(&stats));
    for (const char* title : pages) {
        REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page(title)), SL_OK);
        library.frame(4, &resolved);
    }

    allocations.store(0);
    for (const char* title : {"Settings", "Statistics", "Port"}) {
        REQUIRE_EQ(sl_ui_select_page(sl_ui_find_page(title)), SL_OK);
        for (int i = 0; i < 20; ++i) {
            library.move(static_cast<float>(width) - 4.0f, static_cast<float>(height) - 4.0f - static_cast<float>(i));
            library.frame(1, &resolved);
        }
    }
    CHECK_EQ(allocations.load(), uint64_t{0});

    REQUIRE_EQ(sl_ui_set_save_store(sl_save_store{0}), SL_OK);
    sl_save_store_close(store);
}

TEST_CASE("ui.h is valid C") { CHECK_EQ(sl_test_ui_c(), 0); }
