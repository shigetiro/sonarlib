// The overlay (include/sonar/ui.h): one ImGui context, its pages, input and output.
//
// Input. Events are queued in ImGui while the overlay shows and ignored while it is hidden, apart from the toggle
// key, the modifiers' state and the pointer's position. Showing the overlay drops whatever ImGui still holds from
// the last time it showed, so a key released while hidden is never stuck down.
//
// Frames. A frame while shown runs ImGui's frame: the window with a tab per page, then ImGui's render, then the
// textures' requests and the flattened geometry for the renderer (ui/draw.hpp). A frame while hidden hands the
// renderer empty geometry and leaves ImGui alone.
//
// Memory. ImGui allocates through sl_mem. Its buffers and the overlay's own reach their size within the first
// frames each page shows, after which a frame allocates nothing; the save manager allocates when it refreshes.
//
// Classes. The Classes page wants the scene's classes found (render/classes.hpp) only while it shows: from the
// first frame it draws until the first it does not, the overlay is hidden or the overlay stops.
//
// The methods are the C API's functions without the sl_ui_ prefix, with its arguments, results and threads.
#pragma once

#include "ui/draw.hpp"
#include "ui/pages.hpp"
#include "ui/stats.hpp"

#include <sonar/base/string.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/ui_imgui.hpp>

#include <cstdint>

struct ImGuiContext;
struct ImTextureData;

namespace sonar::ui {

class Overlay {
  public:
    Overlay() = default;
    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;
    ~Overlay();

    sl_result init(const sl_ui_desc& desc);

    void set_visible(bool visible);
    bool visible() const { return visible_; }
    int handle_event(const sl_ui_event& event);
    uint32_t wants_input() const;
    sl_result frame(const sl_ui_frame_desc& desc);

    sl_result add_page(const sl_ui_page_desc& desc, sl_ui_page* out);
    sl_result add_custom_page(const sl_ui_custom_page_desc& desc, sl_ui_page* out);
    sl_result remove_page(sl_ui_page page);
    sl_ui_page find_page(const char* title) const;
    sl_result select_page(sl_ui_page page);
    void set_save_store(sl_save_store store) { saves_page_.set_store(store); }

    void set_renderer(Renderer* renderer);
    Renderer* renderer() const { return renderer_; }
    void set_stats_source(StatsSource* source) { stats_ = source ? source : &live_stats(); }
    // Replaces the Classes page's source, the old one no longer wanting classes; nullptr restores the live one.
    void set_classes_source(ClassesSource* source);
    const UiDrawData& draw_data() const { return draw_; }

  private:
    enum class Kind : uint8_t { settings, stats, classes, saves, items, custom };

    struct Item {
        sl_ui_item_type type = SL_UI_ITEM_TEXT;
        String text;
        sl_setting setting{0};
        uint32_t looked_up_at = UINT32_MAX; // sl_settings_count() when the key was last looked up
    };

    struct Page {
        uint32_t id = 0;
        Kind kind = Kind::items;
        char title[SL_UI_MAX_TITLE] = {};
        Vector<Item> items;
        void (*draw)(void* user) = nullptr;
        void* user = nullptr;
        uint64_t drawn_frame = UINT64_MAX; // the frame this page last showed
    };

    sl_result add(Kind kind, const char* title, Page** out);
    Page* find(uint32_t id) const;
    void build(const sl_ui_frame_desc& desc);
    void draw_page(Page& page);
    void feed_modifiers();
    void update_textures();
    void send_texture(ImTextureData& texture, bool whole);
    void destroy_textures();
    bool flatten();
    void want_classes(bool on);
    static const char* get_clipboard(ImGuiContext* context);
    static void set_clipboard(ImGuiContext* context, const char* text);

    ImGuiContext* context_ = nullptr;
    uint32_t toggle_key_ = 0; // 0: none
    bool visible_ = false;
    bool building_ = false;  // inside frame(): pages cannot change
    uint32_t modifiers_ = 0; // held modifier keys, a bit per HID usage 224-231
    float mouse_x_ = 0, mouse_y_ = 0;
    bool mouse_known_ = false;
    bool want_mouse_ = false; // as of the last frame

    Page* pages_[SL_UI_MAX_PAGES] = {};
    uint32_t page_count_ = 0;
    uint32_t next_page_id_ = 1;
    uint32_t select_request_ = 0;
    uint64_t frame_ = 0;

    SettingWidgets widgets_;
    SettingsPage settings_page_;
    StatsPage stats_page_;
    ClassesPage classes_page_;
    SavesPage saves_page_;
    StatsSource* stats_ = &live_stats();
    ClassesSource* classes_ = &live_classes();
    bool classes_wanted_ = false; // classes_ was told the page wants classes
    bool classes_shown_ = false;  // the Classes page showed in this frame's build
    char clipboard_[1024] = {};   // the text copied or pasted last, cut to fit
    sl_window window_{0};
    uint32_t snap_counts_[SL_SNAP_CAUSE_COUNT] = {};
    bool has_snaps_ = false;

    Renderer* renderer_ = nullptr;
    uint64_t next_texture_id_ = 1;
    Vector<UiVertex> vertices_;
    Vector<uint16_t> indices_;
    Vector<UiCommand> commands_;
    UiDrawData draw_;
};

} // namespace sonar::ui
