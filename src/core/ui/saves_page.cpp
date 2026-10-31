// The Saves page: the save manager.
//
// The list is read when the page opens, after each action and on Refresh, never per frame: loading a save to read
// its metadata allocates. Exports and imports move a save's container bytes (sl_save_export, sl_save_import)
// to and from a virtual path the player types, through the file system, so they work wherever the port mounted
// a writable directory ("user:" by default).
#include "ui/pages.hpp"

#include <sonar/base/alloc.h>

#include <imgui.h>

#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace sonar::ui {
namespace {

template <size_t N>
void copy_text(char (&to)[N], const char* from) {
    std::snprintf(to, N, "%s", from ? from : "");
}

// A Unix time in milliseconds as "YYYY-MM-DD hh:mm" UTC (days to civil date: H. Hinnant's algorithm).
void format_time(char* out, size_t capacity, int64_t unix_ms) {
    if (unix_ms <= 0) {
        std::snprintf(out, capacity, "-");
        return;
    }
    const int64_t seconds = unix_ms / 1000;
    const int64_t days = seconds / 86400;
    const int64_t in_day = seconds % 86400;
    const int64_t z = days + 719468;
    const int64_t era = z / 146097;
    const int64_t doe = z - era * 146097;
    const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const int64_t mp = (5 * doy + 2) / 153;
    const int64_t day = doy - (153 * mp + 2) / 5 + 1;
    const int64_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = yoe + era * 400 + (month <= 2 ? 1 : 0);
    std::snprintf(out, capacity, "%04" PRId64 "-%02" PRId64 "-%02" PRId64 " %02" PRId64 ":%02" PRId64, year, month, day,
                  in_day / 3600, in_day / 60 % 60);
}

void format_duration(char* out, size_t capacity, uint64_t ms) {
    const uint64_t seconds = ms / 1000;
    std::snprintf(out, capacity, "%" PRIu64 ":%02" PRIu64 ":%02" PRIu64, seconds / 3600, seconds / 60 % 60,
                  seconds % 60);
}

constexpr const char confirm_title[] = "Save manager###sonar.saves.confirm";

} // namespace

void SavesPage::set_store(sl_save_store store) {
    store_ = store;
    row_count_ = 0;
    selected_ = -1;
    pending_ = Action::none;
    status_[0] = '\0';
    refresh();
}

int SavesPage::list_one(void* user, const char* name) {
    SavesPage& page = *static_cast<SavesPage*>(user);
    if (page.row_count_ == SL_UI_MAX_SAVES) {
        page.truncated_ = true;
        return 1;
    }
    Row& row = page.rows_[page.row_count_++];
    row = {};
    copy_text(row.name, name);
    return 0;
}

void SavesPage::refresh() {
    char selected[SL_SAVE_MAX_NAME + 1] = {};
    if (selected_ >= 0)
        copy_text(selected, rows_[selected_].name);
    row_count_ = 0;
    truncated_ = false;
    selected_ = -1;
    if (!store_.id)
        return;
    const sl_result listed = sl_save_list(store_, list_one, this);
    if (listed != SL_OK)
        std::snprintf(status_, sizeof status_, "Could not list the saves: %s.", sl_result_string(listed));
    for (uint32_t i = 0; i < row_count_; ++i) {
        Row& row = rows_[i];
        sl_save save{0};
        row.load = sl_save_load(store_, row.name, &save, nullptr);
        if (row.load != SL_OK)
            continue;
        sl_save_metadata metadata{};
        if (sl_save_get_metadata(save, &metadata) == SL_OK) {
            copy_text(row.port_id, metadata.port_id);
            copy_text(row.build, metadata.build);
            row.play_time_ms = metadata.play_time_ms;
            row.saved_at_unix_ms = metadata.saved_at_unix_ms;
            row.mod_count = metadata.mod_count;
            row.image_width = metadata.image_rgba8 ? metadata.image_width : 0;
            row.image_height = metadata.image_rgba8 ? metadata.image_height : 0;
        }
        sl_save_release(save);
        if (selected[0] && std::strcmp(selected, row.name) == 0)
            selected_ = static_cast<int>(i);
    }
}

void SavesPage::select(int row) {
    selected_ = row;
    std::snprintf(export_path_, sizeof export_path_, "user:%s.slsave", rows_[row].name);
}

sl_result SavesPage::export_save(const char* name, const char* path) {
    size_t size = 0;
    sl_result result = sl_save_export(store_, name, nullptr, 0, &size);
    if (result != SL_OK)
        return result;
    void* bytes = sl_mem_alloc(size ? size : 1, 0);
    if (!bytes)
        return SL_ERROR_OUT_OF_MEMORY;
    result = sl_save_export(store_, name, bytes, size, &size);
    if (result == SL_OK)
        result = sl_fs_write_atomic(path, bytes, size);
    sl_mem_free(bytes, size ? size : 1, 0);
    return result;
}

sl_result SavesPage::import_save(const char* name, const char* path) {
    sl_file file{0};
    sl_result result = sl_fs_open(path, 0, &file);
    if (result != SL_OK)
        return result;
    uint64_t size64 = 0;
    result = sl_fs_size(file, &size64);
    if (result == SL_OK && size64 > SIZE_MAX)
        result = SL_ERROR_OUT_OF_MEMORY;
    const size_t size = static_cast<size_t>(size64);
    void* bytes = result == SL_OK ? sl_mem_alloc(size ? size : 1, 0) : nullptr;
    if (result == SL_OK && !bytes)
        result = SL_ERROR_OUT_OF_MEMORY;
    size_t done = 0;
    while (result == SL_OK && done < size) {
        size_t read = 0;
        result = sl_fs_read(file, done, static_cast<char*>(bytes) + done, size - done, &read);
        if (result == SL_OK && read == 0)
            result = SL_ERROR_IO;
        done += read;
    }
    (void)sl_fs_close(file);
    if (result == SL_OK)
        result = sl_save_import(store_, name, bytes, size);
    if (bytes)
        sl_mem_free(bytes, size ? size : 1, 0);
    return result;
}

void SavesPage::perform() {
    sl_result result = SL_OK;
    const char* done = "";
    switch (pending_) {
    case Action::none: return;
    case Action::export_save:
        result = export_save(action_name_, action_path_);
        done = "Exported";
        break;
    case Action::import_save:
        result = import_save(action_name_, action_path_);
        done = "Imported";
        break;
    case Action::remove_save:
        result = sl_save_remove(store_, action_name_);
        done = "Removed";
        break;
    }
    if (result == SL_OK)
        std::snprintf(status_, sizeof status_, "%s \"%s\".", done, action_name_);
    else
        std::snprintf(status_, sizeof status_, "\"%s\" failed: %s.", action_name_, sl_result_string(result));
    pending_ = Action::none;
    refresh();
}

// The confirmation every action waits for.
void SavesPage::confirm() {
    if (open_confirm_) {
        ImGui::OpenPopup(confirm_title);
        open_confirm_ = false;
    }
    if (!ImGui::BeginPopupModal(confirm_title, nullptr, ImGuiWindowFlags_AlwaysAutoResize))
        return;
    sl_file_info info{};
    switch (pending_) {
    case Action::none: break;
    case Action::export_save:
        ImGui::Text("Export save \"%s\" to \"%s\"?", action_name_, action_path_);
        if (sl_fs_stat(action_path_, &info) == SL_OK)
            ImGui::TextUnformatted("The file exists and will be replaced.");
        break;
    case Action::import_save: {
        ImGui::Text("Import \"%s\" as save \"%s\"?", action_path_, action_name_);
        for (uint32_t i = 0; i < row_count_; ++i)
            if (std::strcmp(rows_[i].name, action_name_) == 0)
                ImGui::TextUnformatted("A save with this name exists and will be replaced.");
        break;
    }
    case Action::remove_save:
        ImGui::Text("Remove save \"%s\" and its backups? This cannot be undone.", action_name_);
        break;
    }
    if (ImGui::Button("Confirm")) {
        perform();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel") || pending_ == Action::none) {
        pending_ = Action::none;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void SavesPage::draw(bool opened) {
    if (!store_.id) {
        ImGui::TextDisabled("No save store.");
        return;
    }
    if (opened)
        refresh();
    if (ImGui::Button("Refresh"))
        refresh();

    char when[128], played[96]; // wide enough for any 64-bit time, as the compiler checks
    const ImGuiTableFlags flags =
        ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingFixedFit;
    if (row_count_ == 0) {
        ImGui::TextDisabled("No saves.");
    } else if (ImGui::BeginTable("saves", 5, flags)) {
        ImGui::TableSetupColumn("Save");
        ImGui::TableSetupColumn("Saved");
        ImGui::TableSetupColumn("Play time");
        ImGui::TableSetupColumn("Build");
        ImGui::TableSetupColumn("Mods");
        ImGui::TableHeadersRow();
        for (uint32_t i = 0; i < row_count_; ++i) {
            const Row& row = rows_[i];
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            if (ImGui::Selectable(row.name, selected_ == static_cast<int>(i), ImGuiSelectableFlags_SpanAllColumns))
                select(static_cast<int>(i));
            ImGui::TableNextColumn();
            if (row.load != SL_OK) {
                ImGui::TextDisabled("unreadable: %s", sl_result_string(row.load));
                continue;
            }
            format_time(when, sizeof when, row.saved_at_unix_ms);
            ImGui::TextUnformatted(when);
            ImGui::TableNextColumn();
            format_duration(played, sizeof played, row.play_time_ms);
            ImGui::TextUnformatted(played);
            ImGui::TableNextColumn();
            ImGui::Text("%s%s%s", row.port_id, row.port_id[0] && row.build[0] ? " " : "", row.build);
            ImGui::TableNextColumn();
            ImGui::Text("%u", row.mod_count);
        }
        ImGui::EndTable();
    }
    if (truncated_)
        ImGui::TextDisabled("Only the first %d saves are listed.", SL_UI_MAX_SAVES);

    if (selected_ >= 0) {
        const Row& row = rows_[selected_];
        ImGui::SeparatorText("Selected save");
        ImGui::Text("\"%s\"", row.name);
        if (row.image_width && row.image_height) {
            ImGui::SameLine();
            ImGui::TextDisabled("(%ux%u image)", row.image_width, row.image_height);
        }
        ImGui::InputText("File###sonar.saves.export_path", export_path_, sizeof export_path_);
        if (ImGui::Button("Export")) {
            pending_ = Action::export_save;
            copy_text(action_name_, row.name);
            copy_text(action_path_, export_path_);
            open_confirm_ = true;
        }
        ImGui::SameLine();
        if (ImGui::Button("Remove")) {
            pending_ = Action::remove_save;
            copy_text(action_name_, row.name);
            action_path_[0] = '\0';
            open_confirm_ = true;
        }
    }

    ImGui::SeparatorText("Import");
    ImGui::InputText("Save name###sonar.saves.import_name", import_name_, sizeof import_name_);
    ImGui::InputText("From file###sonar.saves.import_path", import_path_, sizeof import_path_);
    if (ImGui::Button("Import") && import_name_[0] && import_path_[0]) {
        pending_ = Action::import_save;
        copy_text(action_name_, import_name_);
        copy_text(action_path_, import_path_);
        open_confirm_ = true;
    }

    confirm();
    if (status_[0])
        ImGui::TextWrapped("%s", status_);
}

} // namespace sonar::ui
