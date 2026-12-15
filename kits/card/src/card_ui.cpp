// SPDX-License-Identifier: GPL-3.0-or-later
// GameCube Memory Card Manager overlay section (kits/card), attached to the overlay's Saves page via
// sl_ui_add_page_section.
#include "card_store.hpp"

#include <sonar/kit/card/store.h>

#include <sonar/base/byte_buffer.hpp>
#include <sonar/fs.h>
#include <sonar/settings.h>
#if defined(SONAR_WITH_UI)
#include <sonar/ui.h>
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {

#if defined(SONAR_WITH_UI)

constexpr uint32_t max_cards = 32;
constexpr uint32_t max_card_files = 64;

struct CardEntry {
    char name[64];
    uint32_t total_blocks;
    uint32_t free_blocks;
    uint32_t file_count;
    int32_t inserted_slot;
};

struct CardFile {
    uint32_t file_no;
    char game_code[8];
    char file_name[40];
    char title[96];
    uint32_t blocks;
};

struct CardUiState {
    sl_save_store store{0};
    sl_ui_section section{0};
    uint64_t seen_generation = 0;
    char seen_slot_a[64] = {};
    char seen_slot_b[64] = {};
    CardEntry cards[max_cards]{};
    uint32_t card_count = 0;
    int selected_card = -1;
    CardFile files[max_card_files]{};
    uint32_t file_count = 0;
    char new_card_name[64] = {};
    char import_name[64] = {};
    char import_path[SL_FS_PATH_SIZE] = {};
};

CardUiState g_ui;

template <size_t N>
void copy_text(char (&to)[N], const char* from) {
    std::snprintf(to, N, "%s", from ? from : "");
}

bool is_vfs_path(const char* path) {
    if (!path)
        return false;
    const char* colon = std::strchr(path, ':');
    return colon && (colon - path) > 1;
}

sl_result read_bytes(const char* path, sonar::ByteBuffer& out) {
    if (!path || !path[0])
        return SL_ERROR_INVALID_ARGUMENT;
    if (is_vfs_path(path)) {
        sl_file file{0};
        sl_result r = sl_fs_open(path, 0, &file);
        if (r != SL_OK)
            return r;
        uint64_t sz = 0;
        r = sl_fs_size(file, &sz);
        if (r != SL_OK || sz > (32u << 20)) {
            (void)sl_fs_close(file);
            return r != SL_OK ? r : SL_ERROR_INVALID_ARGUMENT;
        }
        if (!out.resize(static_cast<size_t>(sz))) {
            (void)sl_fs_close(file);
            return SL_ERROR_OUT_OF_MEMORY;
        }
        size_t done = 0;
        while (done < sz) {
            size_t got = 0;
            r = sl_fs_read(file, done, out.data() + done, static_cast<size_t>(sz) - done, &got);
            if (r != SL_OK || got == 0) {
                (void)sl_fs_close(file);
                return r != SL_OK ? r : SL_ERROR_IO;
            }
            done += got;
        }
        (void)sl_fs_close(file);
        return SL_OK;
    }
    std::FILE* f = std::fopen(path, "rb");
    if (!f)
        return SL_ERROR_NOT_FOUND;
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return SL_ERROR_IO;
    }
    const long sz = std::ftell(f);
    if (sz < 0 || static_cast<uint64_t>(sz) > (32u << 20) || std::fseek(f, 0, SEEK_SET) != 0) {
        std::fclose(f);
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (!out.resize(static_cast<size_t>(sz))) {
        std::fclose(f);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    if (sz > 0 && std::fread(out.data(), 1, static_cast<size_t>(sz), f) != static_cast<size_t>(sz)) {
        std::fclose(f);
        return SL_ERROR_IO;
    }
    std::fclose(f);
    return SL_OK;
}

sl_result to_sl_result(sl_memcard_result r) {
    switch (r) {
    case SL_MEMCARD_READY: return SL_OK;
    case SL_MEMCARD_BUSY: return SL_ERROR_BUSY;
    case SL_MEMCARD_NO_CARD:
    case SL_MEMCARD_NO_FILE: return SL_ERROR_NOT_FOUND;
    case SL_MEMCARD_IO_ERROR: return SL_ERROR_IO;
    default: return SL_ERROR_INVALID_ARGUMENT;
    }
}

int slot_of_card(const char* card_name) {
    if (!card_name || !card_name[0])
        return -1;
    char inserted[SL_MEMCARD_CARD_NAME_MAX_LEN + 1];
    for (uint32_t s = 0; s < 2; ++s) {
        if (sl_memcard_get_card(s, inserted, sizeof inserted) == SL_MEMCARD_READY &&
            std::strcmp(inserted, card_name) == 0)
            return static_cast<int>(s);
    }
    return -1;
}

bool get_slot_name(uint32_t slot, char (&out)[64]) {
    out[0] = '\0';
    return slot < 2 && sl_memcard_get_card(slot, out, sizeof out) == SL_MEMCARD_READY && out[0] != '\0';
}

// Temporarily ejects a card while modifying it in the store, then re-inserts it into the same slot.
struct TempEject {
    int slot = -1;
    char name[64] = {};
    explicit TempEject(const char* card_name) {
        slot = slot_of_card(card_name);
        if (slot >= 0) {
            std::snprintf(name, sizeof name, "%s", card_name);
            sl_memcard_eject(static_cast<uint32_t>(slot));
        }
    }
    ~TempEject() {
        if (slot >= 0 && name[0]) {
            sl_memcard_card_desc desc{};
            desc.name = name;
            (void)sl_memcard_insert(static_cast<uint32_t>(slot), &desc);
        }
    }
};

sl_result set_slot_card(uint32_t slot, const char* card_name) {
    if (slot >= 2)
        return SL_ERROR_INVALID_ARGUMENT;
    const char* key = slot == 0 ? "sonar.card.slot_a" : "sonar.card.slot_b";
    if (const sl_setting s = sl_settings_find(key); s.id)
        return sl_settings_set_string(s, card_name ? card_name : "");
    sl_memcard_eject(slot);
    if (!card_name || !card_name[0])
        return SL_OK;
    sl_memcard_card_desc desc{};
    desc.name = card_name;
    return sl_memcard_insert(slot, &desc);
}

sl_result create_card(const char* card_name, uint32_t size_mbits) {
    if (!g_ui.store.id || !card_name || !sl_memcard_store_valid_name(card_name))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_card_format_desc fmt{};
    fmt.size_mbits = static_cast<uint16_t>(size_mbits ? size_mbits : 16);
    sl_memcard_store_new_serial(card_name, 0, fmt.serial);
    return to_sl_result(sl_memcard_store_create(g_ui.store, card_name, &fmt, 0));
}

sl_result import_file(const char* card_name, const char* path) {
    if (!g_ui.store.id || !card_name || !sl_memcard_store_valid_name(card_name) || !path || !path[0])
        return SL_ERROR_INVALID_ARGUMENT;
    sonar::ByteBuffer bytes;
    if (const sl_result r = read_bytes(path, bytes); r != SL_OK)
        return r;
    if (bytes.empty())
        return SL_ERROR_INVALID_ARGUMENT;

    // Try standalone save file (.gci / .gcs / .sav) first.
    sl_card_dir_entry dir{};
    size_t blocks_offset = 0;
    if (sl_card_savefile_read(bytes.data(), bytes.size(), &dir, &blocks_offset) == SL_CARD_OK) {
        const size_t body_size = static_cast<size_t>(dir.block_count) * SL_CARD_BLOCK_SIZE;
        sonar::ByteBuffer gci;
        if (!gci.resize(SL_CARD_GCI_HEADER_SIZE + body_size))
            return SL_ERROR_OUT_OF_MEMORY;
        sl_card_dir_entry_encode(&dir, gci.data());
        std::memcpy(gci.data() + SL_CARD_GCI_HEADER_SIZE, bytes.data() + blocks_offset, body_size);

        TempEject guard(card_name);
        sl_card_image_info existing{};
        if (sl_memcard_store_info(g_ui.store, card_name, &existing) == SL_MEMCARD_NO_CARD) {
            sl_card_format_desc fmt{};
            fmt.size_mbits = 16;
            sl_memcard_store_new_serial(card_name, 0, fmt.serial);
            const sl_memcard_result created = sl_memcard_store_create(g_ui.store, card_name, &fmt, 0);
            if (created != SL_MEMCARD_READY)
                return to_sl_result(created);
        }
        return to_sl_result(
            sl_memcard_store_add_gci(g_ui.store, card_name, gci.data(), gci.size(), SL_MEMCARD_STORE_REPLACE, nullptr));
    }

    // Otherwise import as a full memory card image (.raw / .gcp).
    TempEject guard(card_name);
    return to_sl_result(
        sl_memcard_store_import_image(g_ui.store, card_name, bytes.data(), bytes.size(), SL_MEMCARD_STORE_REPLACE));
}

void extract_title(const sl_card_dir_entry& entry, const uint8_t* gci, size_t gci_size, char* out, size_t cap) {
    out[0] = '\0';
    if (entry.comment_address != SL_CARD_ADDRESS_NONE &&
        SL_CARD_GCI_HEADER_SIZE + entry.comment_address + 64 <= gci_size) {
        const uint8_t* c = gci + SL_CARD_GCI_HEADER_SIZE + entry.comment_address;
        size_t n = 0;
        for (int line = 0; line < 2; ++line) {
            const uint8_t* p = c + line * 32;
            size_t len = 0;
            while (len < 32 && p[len] != '\0')
                ++len;
            while (len > 0 && p[len - 1] == ' ')
                --len;
            if (len == 0)
                continue;
            if (n > 0 && n + 3 < cap) {
                out[n++] = ' ';
                out[n++] = '-';
                out[n++] = ' ';
            }
            for (size_t i = 0; i < len && n + 1 < cap; ++i)
                out[n++] = (p[i] >= 0x20 && p[i] < 0x7F) ? static_cast<char>(p[i]) : '?';
        }
        out[n] = '\0';
    }
}

sl_result copy_file(const char* src_card, uint32_t file_no, const char* dst_card) {
    if (!g_ui.store.id || !src_card || !dst_card || std::strcmp(src_card, dst_card) == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    size_t sz = 0;
    sl_memcard_result r = sl_memcard_store_get_gci(g_ui.store, src_card, file_no, nullptr, 0, &sz);
    if (r != SL_MEMCARD_READY && !(r == SL_MEMCARD_FATAL_ERROR && sz > 0))
        return to_sl_result(r);
    sonar::ByteBuffer gci;
    if (!gci.resize(sz))
        return SL_ERROR_OUT_OF_MEMORY;
    r = sl_memcard_store_get_gci(g_ui.store, src_card, file_no, gci.data(), gci.size(), &sz);
    if (r != SL_MEMCARD_READY)
        return to_sl_result(r);
    TempEject guard(dst_card);
    return to_sl_result(
        sl_memcard_store_add_gci(g_ui.store, dst_card, gci.data(), sz, SL_MEMCARD_STORE_REPLACE, nullptr));
}

sl_result remove_file(const char* card_name, uint32_t file_no) {
    if (!g_ui.store.id || !card_name)
        return SL_ERROR_INVALID_ARGUMENT;
    TempEject guard(card_name);
    return to_sl_result(sl_memcard_store_remove_file(g_ui.store, card_name, file_no));
}

void refresh_files() {
    g_ui.file_count = 0;
    if (!g_ui.store.id || g_ui.selected_card < 0 || static_cast<uint32_t>(g_ui.selected_card) >= g_ui.card_count)
        return;
    struct Collect {
        CardFile* out;
        uint32_t cap;
        uint32_t total = 0;
    } ctx{g_ui.files, max_card_files, 0};
    (void)sl_memcard_store_files(
        g_ui.store, g_ui.cards[g_ui.selected_card].name,
        [](void* user, uint32_t file_no, const sl_card_dir_entry* entry, const void* gci, size_t size) -> int {
            auto* c = static_cast<Collect*>(user);
            if (c->total < c->cap) {
                CardFile f{};
                f.file_no = file_no;
                std::snprintf(f.game_code, sizeof f.game_code, "%.4s%.2s",
                              reinterpret_cast<const char*>(entry->game_code),
                              reinterpret_cast<const char*>(entry->maker_code));
                size_t fn_len = 0;
                while (fn_len < SL_CARD_NAME_MAX_LEN && entry->file_name[fn_len] != '\0')
                    ++fn_len;
                if (fn_len >= sizeof f.file_name)
                    fn_len = sizeof f.file_name - 1;
                std::memcpy(f.file_name, entry->file_name, fn_len);
                f.file_name[fn_len] = '\0';
                extract_title(*entry, static_cast<const uint8_t*>(gci), size, f.title, sizeof f.title);
                f.blocks = entry->block_count;
                c->out[c->total++] = f;
            }
            return 0;
        },
        &ctx);
    g_ui.file_count = ctx.total;
}

void refresh_cards() {
    char prev_sel[64] = {};
    if (g_ui.selected_card >= 0 && static_cast<uint32_t>(g_ui.selected_card) < g_ui.card_count)
        copy_text(prev_sel, g_ui.cards[g_ui.selected_card].name);
    g_ui.card_count = 0;
    g_ui.file_count = 0;
    g_ui.selected_card = -1;
    g_ui.seen_generation = sonar::card::store_generation();
    (void)get_slot_name(0, g_ui.seen_slot_a);
    (void)get_slot_name(1, g_ui.seen_slot_b);
    if (!g_ui.store.id)
        return;

    struct Collect {
        CardEntry* out;
        uint32_t cap;
        uint32_t total = 0;
    } ctx{g_ui.cards, max_cards, 0};
    (void)sl_memcard_store_cards(
        g_ui.store,
        [](void* user, const char* card) -> int {
            auto* c = static_cast<Collect*>(user);
            if (c->total < c->cap) {
                CardEntry entry{};
                std::snprintf(entry.name, sizeof entry.name, "%s", card);
                sl_card_image_info info{};
                if (sl_memcard_store_info(g_ui.store, card, &info) == SL_MEMCARD_READY) {
                    entry.total_blocks = info.blocks;
                    entry.free_blocks = info.free_blocks;
                    entry.file_count = info.file_count;
                }
                entry.inserted_slot = slot_of_card(card);
                c->out[c->total++] = entry;
            }
            return 0;
        },
        &ctx);
    g_ui.card_count = ctx.total;
    for (uint32_t i = 0; i < g_ui.card_count; ++i)
        if (prev_sel[0] && std::strcmp(g_ui.cards[i].name, prev_sel) == 0)
            g_ui.selected_card = static_cast<int>(i);
    if (g_ui.selected_card < 0 && g_ui.card_count > 0)
        g_ui.selected_card = 0;
    refresh_files();
}

void write_section(void*, sl_ui_writer* w, int opened) {
    char slot_a[64] = {}, slot_b[64] = {};
    const bool has_a = get_slot_name(0, slot_a);
    const bool has_b = get_slot_name(1, slot_b);
    const uint64_t gen = sonar::card::store_generation();
    if (opened || gen != g_ui.seen_generation || std::strcmp(slot_a, g_ui.seen_slot_a) != 0 ||
        std::strcmp(slot_b, g_ui.seen_slot_b) != 0)
        refresh_cards();

    // Slot A / Slot B overview.
    sl_ui_write_section(w, "Memory card slots");
    sl_ui_write_leaf(w, "div", "mc-slot-a", "row first");
    sl_ui_write_markup(w, "<div class=\"lbl\"><span class=\"name\">Slot A</span>");
    if (has_a) {
        sl_ui_write_markup(w, "<span class=\"tag good\">");
        sl_ui_write_text(w, slot_a);
        sl_ui_write_markup(w, "</span>");
    } else {
        sl_ui_write_markup(w, "<span class=\"note\">Empty</span>");
    }
    sl_ui_write_markup(w, "</div><div class=\"ctl\">");
    if (has_a)
        sl_ui_write_inline_button(w, "mc-ej-0", "Eject", "0:", nullptr);
    sl_ui_write_markup(w, "</div>");

    sl_ui_write_leaf(w, "div", "mc-slot-b", "row");
    sl_ui_write_markup(w, "<div class=\"lbl\"><span class=\"name\">Slot B</span>");
    if (has_b) {
        sl_ui_write_markup(w, "<span class=\"tag accent\">");
        sl_ui_write_text(w, slot_b);
        sl_ui_write_markup(w, "</span>");
    } else {
        sl_ui_write_markup(w, "<span class=\"note\">Empty</span>");
    }
    sl_ui_write_markup(w, "</div><div class=\"ctl\">");
    if (has_b)
        sl_ui_write_inline_button(w, "mc-ej-1", "Eject", "1:", nullptr);
    sl_ui_write_markup(w, "</div>");
    sl_ui_write_section_close(w);

    // Memory cards list.
    sl_ui_write_open(w, "div", "mc-list", "section");
    sl_ui_write_leaf(w, "h2", nullptr, nullptr);
    sl_ui_write_text(w, "Memory cards");
    if (g_ui.card_count == 0) {
        sl_ui_write_leaf(w, "div", "mc-empty", "lines");
        sl_ui_write_markup(
            w, "<div class=\"line\">No memory cards yet. Create one or import a .raw / .gcp / .gci below.</div>");
    } else {
        sl_ui_write_open(w, "div", "mc-list-box", "box");
        sl_ui_write_open(w, "table", "mc-table", "t");
        sl_ui_write_leaf(w, "tr", "mc-head", nullptr);
        sl_ui_write_markup(w, "<th>Card</th><th class=\"n\">Files</th><th class=\"n\">Free</th><th>Insert</th>");
        char id[32], val[32], nums[96];
        for (uint32_t i = 0; i < g_ui.card_count; ++i) {
            const CardEntry& c = g_ui.cards[i];
            std::snprintf(id, sizeof id, "mc-c%u", i);
            std::snprintf(val, sizeof val, "%u", i);
            sl_ui_write_stop(w, "tr", id, static_cast<int>(i) == g_ui.selected_card ? "pick sel" : "pick", val);
            sl_ui_write_markup(w, "<td><b>");
            sl_ui_write_text(w, c.name);
            sl_ui_write_markup(w, "</b>");
            if (c.inserted_slot == 0)
                sl_ui_write_markup(w, " <span class=\"tag good\">Slot A</span>");
            else if (c.inserted_slot == 1)
                sl_ui_write_markup(w, " <span class=\"tag accent\">Slot B</span>");
            std::snprintf(nums, sizeof nums,
                          "</td><td class=\"n\">%u</td><td class=\"n\">%u/%u</td><td><span class=\"btns\">",
                          c.file_count, c.free_blocks, c.total_blocks);
            sl_ui_write_markup(w, nums);
            std::snprintf(id, sizeof id, "mc-sa-%u", i);
            std::snprintf(val, sizeof val, "0:%u", i);
            sl_ui_write_inline_button(w, id, "Slot A", val, c.inserted_slot == 0 ? "active" : nullptr);
            std::snprintf(id, sizeof id, "mc-sb-%u", i);
            std::snprintf(val, sizeof val, "1:%u", i);
            sl_ui_write_inline_button(w, id, "Slot B", val, c.inserted_slot == 1 ? "active" : nullptr);
            sl_ui_write_markup(w, "</span></td>");
        }
        sl_ui_write_close(w);
        sl_ui_write_close(w);
    }
    sl_ui_write_close(w);

    // Files on selected card, with single-file copy to Slot A / Slot B.
    if (g_ui.selected_card >= 0 && static_cast<uint32_t>(g_ui.selected_card) < g_ui.card_count) {
        const CardEntry& sel = g_ui.cards[g_ui.selected_card];
        sl_ui_write_open(w, "div", "mc-files", "section");
        sl_ui_write_leaf(w, "h2", nullptr, nullptr);
        sl_ui_write_text(w, "Files on ");
        sl_ui_write_text(w, sel.name);
        if (g_ui.file_count == 0) {
            sl_ui_write_leaf(w, "div", "mc-files-empty", "lines");
            sl_ui_write_markup(w, "<div class=\"line\">This card is empty.</div>");
        } else {
            sl_ui_write_open(w, "div", "mc-files-box", "box");
            sl_ui_write_open(w, "table", "mc-files-t", "t");
            sl_ui_write_leaf(w, "tr", "mc-files-h", nullptr);
            sl_ui_write_markup(w, "<th>Game</th><th>Save File</th><th class=\"n\">Blocks</th><th>Actions</th>");
            char id[32], val[32], cells[64];
            for (uint32_t i = 0; i < g_ui.file_count; ++i) {
                const CardFile& f = g_ui.files[i];
                std::snprintf(id, sizeof id, "mc-f%u", i);
                sl_ui_write_leaf(w, "tr", id, nullptr);
                sl_ui_write_markup(w, "<td class=\"m\">");
                sl_ui_write_text(w, f.game_code);
                sl_ui_write_markup(w, "</td><td>");
                sl_ui_write_text(w, f.title[0] ? f.title : f.file_name);
                std::snprintf(cells, sizeof cells, "</td><td class=\"n\">%u</td><td><span class=\"btns\">", f.blocks);
                sl_ui_write_markup(w, cells);
                if (has_a && std::strcmp(slot_a, sel.name) != 0) {
                    std::snprintf(id, sizeof id, "mc-cpa-%u", i);
                    std::snprintf(val, sizeof val, "%u:0", f.file_no);
                    sl_ui_write_inline_button(w, id, "Copy \xE2\x86\x92 A", val, nullptr);
                }
                if (has_b && std::strcmp(slot_b, sel.name) != 0) {
                    std::snprintf(id, sizeof id, "mc-cpb-%u", i);
                    std::snprintf(val, sizeof val, "%u:1", f.file_no);
                    sl_ui_write_inline_button(w, id, "Copy \xE2\x86\x92 B", val, nullptr);
                }
                std::snprintf(id, sizeof id, "mc-del-%u", i);
                std::snprintf(val, sizeof val, "%u", f.file_no);
                sl_ui_write_inline_button(w, id, "Del", val, "danger");
                sl_ui_write_markup(w, "</span></td>");
            }
            sl_ui_write_close(w);
            sl_ui_write_close(w);
        }
        sl_ui_write_close(w);
    }

    // Create / Import .raw, .gcp, or .gci right in the GUI.
    sl_ui_write_open(w, "div", "mc-tools", "section");
    sl_ui_write_leaf(w, "h2", nullptr, nullptr);
    sl_ui_write_text(w, "Import card / .gci or create card");
    sl_ui_write_open(w, "div", "mc-tools-box", "rows");
    sl_ui_write_field(w, "mc-imp-path", "File (.raw/.gci)", g_ui.import_path);
    sl_ui_write_field(w, "mc-imp-name", "Target card", g_ui.import_name);
    sl_ui_write_field(w, "mc-new-name", "New card name", g_ui.new_card_name);
    sl_ui_write_close(w);
    sl_ui_write_open(w, "div", "mc-tools-btns", "btns");
    sl_ui_write_stop(w, "div", "mc-imp-btn", "btn primary", "");
    sl_ui_write_text(w, "Import Card / GCI");
    sl_ui_write_stop(w, "div", "mc-create-btn", "btn", "");
    sl_ui_write_text(w, "Create Empty Card");
    sl_ui_write_close(w);
    sl_ui_write_close(w);
}

void on_field(void*, const char* id, const char* text) {
    if (std::strcmp(id, "mc-new-name") == 0)
        copy_text(g_ui.new_card_name, text);
    else if (std::strcmp(id, "mc-imp-name") == 0)
        copy_text(g_ui.import_name, text);
    else if (std::strcmp(id, "mc-imp-path") == 0)
        copy_text(g_ui.import_path, text);
}

void on_act(void*, const char* id, const char* value) {
    char msg[160];
    if (std::strncmp(id, "mc-c", 4) == 0 && id[4] >= '0' && id[4] <= '9') {
        const long idx = std::strtol(value ? value : "-1", nullptr, 10);
        if (idx >= 0 && static_cast<uint32_t>(idx) < g_ui.card_count) {
            g_ui.selected_card = static_cast<int>(idx);
            refresh_files();
        }
        return;
    }
    if (std::strncmp(id, "mc-ej-", 6) == 0 || std::strncmp(id, "mc-sa-", 6) == 0 ||
        std::strncmp(id, "mc-sb-", 6) == 0) {
        const char* colon = value ? std::strchr(value, ':') : nullptr;
        if (!colon)
            return;
        const uint32_t slot = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        const char* card = nullptr;
        if (colon[1] != '\0') {
            const uint32_t idx = static_cast<uint32_t>(std::strtoul(colon + 1, nullptr, 10));
            if (idx >= g_ui.card_count)
                return;
            card = g_ui.cards[idx].name;
        }
        const sl_result r = set_slot_card(slot, card);
        if (r == SL_OK) {
            if (card)
                std::snprintf(msg, sizeof msg, "Slot %c: %s", slot == 0 ? 'A' : 'B', card);
            else
                std::snprintf(msg, sizeof msg, "Ejected Slot %c", slot == 0 ? 'A' : 'B');
        } else {
            std::snprintf(msg, sizeof msg, "Slot change failed: %s", sl_result_string(r));
        }
        (void)sl_ui_notify(msg, r != SL_OK);
        refresh_cards();
        return;
    }
    if (std::strcmp(id, "mc-create-btn") == 0) {
        if (!g_ui.new_card_name[0]) {
            (void)sl_ui_notify("Enter a new memory card name first", 1);
            return;
        }
        const sl_result r = create_card(g_ui.new_card_name, 16);
        if (r == SL_OK) {
            std::snprintf(msg, sizeof msg, "Created card %s", g_ui.new_card_name);
            g_ui.new_card_name[0] = '\0';
        } else {
            std::snprintf(msg, sizeof msg, "Create failed: %s", sl_result_string(r));
        }
        (void)sl_ui_notify(msg, r != SL_OK);
        refresh_cards();
        return;
    }
    if (std::strcmp(id, "mc-imp-btn") == 0) {
        const char* target = g_ui.import_name[0]
                                 ? g_ui.import_name
                                 : (g_ui.selected_card >= 0 ? g_ui.cards[g_ui.selected_card].name : "card-a");
        if (!g_ui.import_path[0]) {
            (void)sl_ui_notify("Enter a .raw, .gcp, or .gci file path first", 1);
            return;
        }
        const sl_result r = import_file(target, g_ui.import_path);
        if (r == SL_OK)
            std::snprintf(msg, sizeof msg, "Imported into %s", target);
        else
            std::snprintf(msg, sizeof msg, "Import failed: %s", sl_result_string(r));
        (void)sl_ui_notify(msg, r != SL_OK);
        refresh_cards();
        return;
    }
    if ((std::strncmp(id, "mc-cpa-", 7) == 0 || std::strncmp(id, "mc-cpb-", 7) == 0) && value &&
        g_ui.selected_card >= 0 && static_cast<uint32_t>(g_ui.selected_card) < g_ui.card_count) {
        const char* colon = std::strchr(value, ':');
        if (!colon)
            return;
        const uint32_t file_no = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        const uint32_t dst_slot = static_cast<uint32_t>(std::strtoul(colon + 1, nullptr, 10));
        char dst_card[64] = {};
        if (!get_slot_name(dst_slot, dst_card)) {
            (void)sl_ui_notify(dst_slot == 0 ? "No card in Slot A" : "No card in Slot B", 1);
            return;
        }
        const sl_result r = copy_file(g_ui.cards[g_ui.selected_card].name, file_no, dst_card);
        if (r == SL_OK)
            std::snprintf(msg, sizeof msg, "Copied save to %s", dst_card);
        else
            std::snprintf(msg, sizeof msg, "Copy failed: %s", sl_result_string(r));
        (void)sl_ui_notify(msg, r != SL_OK);
        refresh_cards();
        return;
    }
    if (std::strncmp(id, "mc-del-", 7) == 0 && value && g_ui.selected_card >= 0 &&
        static_cast<uint32_t>(g_ui.selected_card) < g_ui.card_count) {
        const uint32_t file_no = static_cast<uint32_t>(std::strtoul(value, nullptr, 10));
        const sl_result r = remove_file(g_ui.cards[g_ui.selected_card].name, file_no);
        (void)sl_ui_notify(r == SL_OK ? "Removed file from card" : sl_result_string(r), r != SL_OK);
        refresh_cards();
    }
}

#endif

} // namespace

extern "C" {

sl_result sl_memcard_ui_register(sl_save_store store) {
#if defined(SONAR_WITH_UI)
    if (!store.id)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sl_ui_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    const sl_ui_page saves = sl_ui_find_page("Saves");
    if (!saves.id)
        return SL_ERROR_NOT_INITIALIZED;
    if (g_ui.section.id) {
        (void)sl_ui_remove_page_section(g_ui.section);
        g_ui.section = sl_ui_section{0};
    }
    g_ui = CardUiState{};
    g_ui.store = store;
    refresh_cards();
    sl_ui_section_desc desc{};
    desc.flags = SL_UI_SECTION_BEFORE;
    desc.order = 0;
    desc.write = write_section;
    desc.act = on_act;
    desc.field = on_field;
    const sl_result r = sl_ui_add_page_section(saves, &desc, &g_ui.section);
    if (r != SL_OK)
        g_ui = CardUiState{};
    return r;
#else
    (void)store;
    return SL_ERROR_UNSUPPORTED;
#endif
}

void sl_memcard_ui_unregister(void) {
#if defined(SONAR_WITH_UI)
    if (g_ui.section.id && sl_ui_is_initialized())
        (void)sl_ui_remove_page_section(g_ui.section);
    g_ui = CardUiState{};
#endif
}

} // extern "C"
