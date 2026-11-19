// The overlay's pages: the widgets for settings, and sonarlib's four pages. Each draws with ImGui inside the
// overlay's window and tab, on the main thread, and allocates only when its contents change (a setting
// registered, saves refreshed), never per frame.
#pragma once

#include "ui/classes.hpp"
#include "ui/stats.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/fs.h>
#include <sonar/settings.h>
#include <sonar/ui.h>

#include <cstdint>

namespace sonar::ui {

// A widget per setting by its type. Settings marked SL_SETTING_HIDDEN draw nothing. A setting that changes the
// simulation (SL_SETTING_APPLY_TICK) carries " [sim]" in its label, so it is marked wherever it shows; a pending
// change shows its target with "(pending)" beside it. Changes go through sl_settings_set_*.
class SettingWidgets {
  public:
    void draw(sl_setting setting);

  private:
    void draw_string(sl_setting setting, const char* label);

    char label_[SL_SETTINGS_MAX_KEY + 160];
    char text_[512];            // a string setting's value, shown
    char edit_[512];            // the string being edited
    uint32_t edit_setting_ = 0; // whose string edit_ holds, or 0
};

// Every visible sonar.* setting, grouped by the key's second segment in order of first registration.
class SettingsPage {
  public:
    void draw(SettingWidgets& widgets);

  private:
    struct Group {
        char name[SL_SETTINGS_MAX_KEY];
        uint32_t first; // into ids_
        uint32_t count;
    };

    bool rebuild(uint32_t count);

    Vector<sl_setting> ids_;
    Vector<Group> groups_;
    uint32_t seen_count_ = UINT32_MAX; // sl_settings_count() when ids_ was built
};

// Presented frames, renderer counters, snaps and heaps.
class StatsPage {
  public:
    void draw(StatsSource& source, sl_window window, const uint32_t* snap_counts);

  private:
    sl_frame_record records_[SL_WINDOW_FRAME_RECORDS];
    float plot_[SL_WINDOW_FRAME_RECORDS];
    HeapRow heaps_[SL_UI_MAX_HEAPS];
    char text_[128];
};

// The scene's classes (render/classes.hpp): each class's count of draws with a Hide box, the counts of draws classed
// without a shape and of textures with no name, the rules loaded with their bad lines and Reload, and the frame's
// draws in a clipped table, each first texture's name with a button that copies it. The overlay wants classes found
// while it shows.
class ClassesPage {
  public:
    void draw(ClassesSource& source);

  private:
    static constexpr uint32_t chunk = 64; // rows copied at a time

    ClassesSummary summary_{};
    render::ClassesRow rows_[chunk];
    char flags_[96];
};

// The save manager: lists the store's saves with their metadata; exports a save to a file, imports a file as a
// save and removes a save, each after a confirmation. Files are virtual paths through the file system (fs.h).
class SavesPage {
  public:
    void set_store(sl_save_store store);
    // opened: the page did not show the frame before, so its list is refreshed.
    void draw(bool opened);

  private:
    enum class Action : uint8_t { none, export_save, import_save, remove_save };

    struct Row {
        char name[SL_SAVE_MAX_NAME + 1];
        char port_id[32];
        char build[32];
        uint64_t play_time_ms;
        int64_t saved_at_unix_ms;
        uint32_t mod_count;
        uint32_t image_width, image_height;
        sl_result load; // SL_OK, or why the save did not load
    };

    static int list_one(void* user, const char* name);
    void refresh();
    void select(int row);
    void confirm();
    void perform();
    sl_result export_save(const char* name, const char* path);
    sl_result import_save(const char* name, const char* path);

    sl_save_store store_{0};
    Row rows_[SL_UI_MAX_SAVES];
    uint32_t row_count_ = 0;
    bool truncated_ = false;
    int selected_ = -1;
    Action pending_ = Action::none;
    bool open_confirm_ = false;
    char action_name_[SL_SAVE_MAX_NAME + 1] = {};
    char action_path_[SL_FS_MAX_PATH] = {};
    char export_path_[SL_FS_MAX_PATH] = {};
    char import_name_[SL_SAVE_MAX_NAME + 1] = {};
    char import_path_[SL_FS_MAX_PATH] = {};
    char status_[SL_FS_MAX_PATH + 128] = {};
};

} // namespace sonar::ui
