// SPDX-License-Identifier: GPL-3.0-or-later
// The Saves page: the save manager.
//
// The list is read when the page opens, after each action and on Refresh, never per frame: loading a save to read its
// metadata allocates. Each save is a card with its picture, copied from the save's metadata when the list is read and
// made into a texture as the card first draws; the textures go when the page closes. Exports and imports move a save's
// container bytes (sl_save_export, sl_save_import) to and from a virtual path the player types, through the file
// system, so they work wherever the port mounted a writable directory ("user:" by default).
#include "ui/pages.hpp"

#include <sonar/alloc.h>

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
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
    if (page.row_count_ == max_saves) {
        page.truncated_ = true;
        return 1;
    }
    Row& row = page.rows_[page.row_count_++];
    row = {};
    copy_text(row.name, name);
    return 0;
}

void SavesPage::refresh() {
    char selected[SL_SAVE_NAME_MAX_LEN + 1] = {};
    if (selected_ >= 0)
        copy_text(selected, rows_[selected_].name);
    drop_pictures();
    for (uint32_t i = 0; i < row_count_; ++i)
        pictures_[i].reset();
    ++list_;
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
            const size_t bytes = size_t{metadata.image_width} * metadata.image_height * 4;
            if (metadata.image_rgba8 && bytes && pictures_[i].resize(bytes)) {
                std::memcpy(pictures_[i].data(), metadata.image_rgba8, bytes);
                row.image_width = metadata.image_width;
                row.image_height = metadata.image_height;
            }
        }
        sl_save_release(save);
        if (selected[0] && std::strcmp(selected, row.name) == 0)
            selected_ = static_cast<int>(i);
    }
}

bool SavesPage::picture(const char* source, const uint8_t*& rgba, uint32_t& width, uint32_t& height) const {
    unsigned list = 0, row = 0;
    char end = 0;
    if (std::sscanf(source, "sl-save:%u/%u%c", &list, &row, &end) != 2 || list != list_ || row >= row_count_)
        return false;
    if (!rows_[row].image_width || pictures_[row].size() == 0)
        return false;
    rgba = pictures_[row].data();
    width = rows_[row].image_width;
    height = rows_[row].image_height;
    return true;
}

void SavesPage::drop_pictures() {
    if (!pictures_shown_)
        return;
    pictures_shown_ = false;
    if (!release_)
        return;
    char source[48];
    for (uint32_t i = 0; i < row_count_; ++i)
        if (rows_[i].image_width) {
            std::snprintf(source, sizeof source, "sl-save:%u/%u", list_, i);
            release_(source);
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
    // The toast: "Exported MemoryCard251", or what failed.
    if (result == SL_OK)
        std::snprintf(notice_, sizeof notice_, "%s %s", done, action_name_);
    else
        std::snprintf(notice_, sizeof notice_, "%s failed: %s", action_name_, sl_result_string(result));
    notice_warn_ = result != SL_OK;
    pending_ = Action::none;
    refresh();
}

void SavesPage::ask(Action action) {
    if (action == Action::import_save) {
        if (!import_name_[0] || !import_path_[0]) {
            std::snprintf(status_, sizeof status_, "Name the save and the file to import it from.");
            return;
        }
        copy_text(action_name_, import_name_);
        copy_text(action_path_, import_path_);
    } else {
        if (selected_ < 0)
            return;
        copy_text(action_name_, rows_[selected_].name);
        if (action == Action::export_save) {
            if (!export_path_[0]) {
                std::snprintf(status_, sizeof status_, "Name the file to export the save to.");
                return;
            }
            copy_text(action_path_, export_path_);
        } else {
            action_path_[0] = '\0';
        }
    }
    pending_ = action;
}

bool SavesPage::take_notice(char (&out)[notice_size], bool& warn) {
    if (!notice_[0])
        return false;
    std::memcpy(out, notice_, sizeof out);
    warn = notice_warn_;
    notice_[0] = '\0';
    return true;
}

bool SavesPage::cancel() {
    if (pending_ == Action::none)
        return false;
    pending_ = Action::none;
    return true;
}

void SavesPage::field(const char* name, const char* text) {
    if (std::strcmp(name, "export") == 0)
        copy_text(export_path_, text);
    else if (std::strcmp(name, "import-name") == 0)
        copy_text(import_name_, text);
    else if (std::strcmp(name, "import-path") == 0)
        copy_text(import_path_, text);
}

bool SavesPage::act(const char* act, const char* value) {
    if (std::strcmp(act, "refresh") == 0) {
        refresh();
        return true;
    }
    if (std::strcmp(act, "pick") == 0) {
        const long row = std::strtol(value, nullptr, 10);
        if (row >= 0 && static_cast<uint32_t>(row) < row_count_)
            select(static_cast<int>(row));
        return true;
    }
    if (std::strcmp(act, "export") == 0) {
        ask(Action::export_save);
        return true;
    }
    if (std::strcmp(act, "remove") == 0) {
        ask(Action::remove_save);
        return true;
    }
    if (std::strcmp(act, "import") == 0) {
        ask(Action::import_save);
        return true;
    }
    if (std::strcmp(act, "yes") == 0) {
        perform();
        return true;
    }
    if (std::strcmp(act, "no") == 0) {
        pending_ = Action::none;
        return true;
    }
    return false;
}

namespace {

// A labelled text field as a stop: Return takes the focus into it.
void field_row(Markup& m, const char* id, const char* label, const char* field, const char* text) {
    char input[48];
    std::snprintf(input, sizeof input, "%s-in", id);
    m.stop("div", id, "field-row", action_stop(StopKind::field, "", input));
    m.raw("<span class=\"k\">");
    m.text(label);
    m.format("</span><input type=\"text\" class=\"field\" id=\"%s\" data-field=\"%s\" value=\"", input, field);
    m.text(text);
    m.raw("\"/>");
}

} // namespace

void SavesPage::write(Markup& m, bool opened, bool has_sections) {
    if (!store_.id) {
        if (!has_sections) {
            m.leaf("div", "sv-none", "lines");
            m.raw("<div class=\"line\">No save store.</div>");
        } else if (status_[0]) {
            m.leaf("div", "sv-status", "statusline");
            m.text(status_);
        }
        return;
    }
    if (opened)
        refresh();

    // The confirmation, above everything while an action waits for it.
    if (pending_ != Action::none) {
        m.open("div", "sv-confirm", "confirm");
        m.leaf("p", "sv-ask", nullptr);
        bool replaces = false;
        sl_file_info info{};
        switch (pending_) {
        case Action::none: break;
        case Action::export_save:
            m.raw("Export save &quot;");
            m.text(action_name_);
            m.raw("&quot; to &quot;");
            m.text(action_path_);
            m.raw("&quot;?");
            replaces = sl_fs_stat(action_path_, &info) == SL_OK;
            break;
        case Action::import_save:
            m.raw("Import &quot;");
            m.text(action_path_);
            m.raw("&quot; as save &quot;");
            m.text(action_name_);
            m.raw("&quot;?");
            for (uint32_t i = 0; i < row_count_; ++i)
                replaces = replaces || std::strcmp(rows_[i].name, action_name_) == 0;
            break;
        case Action::remove_save:
            m.raw("Remove save &quot;");
            m.text(action_name_);
            m.raw("&quot; and its backups? This cannot be undone.");
            break;
        }
        if (replaces) {
            m.leaf("p", "sv-warn", "warn");
            m.raw(pending_ == Action::export_save ? "The file exists and will be replaced."
                                                  : "A save with this name exists and will be replaced.");
        }
        m.open("div", "sv-confirm-btns", "btns");
        m.stop("div", "sv-yes", pending_ == Action::remove_save ? "btn danger" : "btn primary",
               action_stop(StopKind::button, "yes", nullptr));
        m.raw(pending_ == Action::export_save ? "Export" : pending_ == Action::import_save ? "Import" : "Remove");
        m.stop("div", "sv-no", "btn", action_stop(StopKind::button, "no", nullptr));
        m.raw("Cancel");
        m.close();
        m.close();
    }

    // The saves.
    m.open("div", "sv-list", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Saves");
    char when[128], played[96], id[24], value[16]; // wide enough for any 64-bit time, as the compiler checks
    if (row_count_ == 0) {
        m.leaf("div", "sv-empty", "lines");
        m.raw("<div class=\"line\">No saves.</div>");
    } else {
        // The cards: the picture in its 4:3 frame (or the page's icon), the name, then "port · play time · date".
        m.open("div", "sv-cards", "cards");
        for (uint32_t i = 0; i < row_count_; ++i) {
            const Row& row = rows_[i];
            std::snprintf(id, sizeof id, "sv-r%u", i);
            std::snprintf(value, sizeof value, "%u", i);
            m.stop("div", id, selected_ == static_cast<int>(i) ? "card sel" : "card",
                   action_stop(StopKind::button, "pick", value));
            if (row.image_width) {
                m.format("<div class=\"pic\"><img id=\"sv-p%u\" src=\"sl-save:%u/%u\"/></div>", i, list_, i);
                pictures_shown_ = true;
            } else {
                m.raw("<div class=\"pic none\"><span class=\"icon\">&#xE14D;</span></div>");
            }
            m.format("<div class=\"nm\" id=\"sv-n%u\">", i);
            m.text(row.name);
            m.raw("</div>");
            if (row.load != SL_OK) {
                m.format("<div class=\"meta dim\">unreadable: %s</div>", sl_result_string(row.load));
                continue;
            }
            format_time(when, sizeof when, row.saved_at_unix_ms);
            format_duration(played, sizeof played, row.play_time_ms);
            m.raw("<div class=\"meta\">");
            if (row.port_id[0]) {
                m.text(row.port_id);
                m.raw(" &#xB7; ");
            }
            m.format("%s &#xB7; %s</div>", played, when);
        }
        m.close();
    }
    if (truncated_) {
        m.leaf("div", "sv-truncated", "lines");
        m.format("<div class=\"line\">Only the first %u saves are listed.</div>", max_saves);
    }
    m.open("div", "sv-list-btns", "btns");
    m.stop("div", "sv-refresh", "btn small", action_stop(StopKind::button, "refresh", nullptr));
    m.raw("Refresh");
    m.close();
    m.close();

    // The save selected.
    if (selected_ >= 0) {
        const Row& row = rows_[selected_];
        m.open("div", "sv-selected", "section");
        m.leaf("h2", nullptr, nullptr);
        m.raw("Selected save: ");
        m.text(row.name);
        if (row.load == SL_OK) {
            m.leaf("div", "sv-about", "lines");
            m.raw("<div class=\"line\"><span class=\"k\">Build</span> ");
            m.text(row.build[0] ? row.build : "-");
            m.format("</div><div class=\"line\"><span class=\"k\">Mods</span> %u</div>", row.mod_count);
            if (row.image_width)
                m.format("<div class=\"line\"><span class=\"k\">Picture</span> %ux%u</div>", row.image_width,
                         row.image_height);
        }
        field_row(m, "sv-export", "File", "export", export_path_);
        m.open("div", "sv-selected-btns", "btns");
        m.stop("div", "sv-export-btn", "btn", action_stop(StopKind::button, "export", nullptr));
        m.raw("Export");
        m.stop("div", "sv-remove-btn", "btn danger", action_stop(StopKind::button, "remove", nullptr));
        m.raw("Remove");
        m.close();
        m.close();
    }

    // Import.
    m.open("div", "sv-import", "section");
    m.leaf("h2", nullptr, nullptr);
    m.raw("Import");
    field_row(m, "sv-import-name", "Save name", "import-name", import_name_);
    field_row(m, "sv-import-path", "From file", "import-path", import_path_);
    m.open("div", "sv-import-btns", "btns");
    m.stop("div", "sv-import-btn", "btn", action_stop(StopKind::button, "import", nullptr));
    m.raw("Import");
    m.close();
    m.close();

    if (status_[0]) {
        m.leaf("div", "sv-status", "statusline");
        m.text(status_);
    }
}

} // namespace sonar::ui
