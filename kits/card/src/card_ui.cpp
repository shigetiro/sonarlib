// SPDX-License-Identifier: GPL-3.0-or-later
// Connects sonarlib's GameCube memory card kit (kits/card) to the overlay's Saves page (sl_ui_set_card_provider).
#include <sonar/kit/card/store.h>

#include <sonar/base/byte_buffer.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fs.h>
#include <sonar/settings.h>
#if defined(SONAR_WITH_UI)
#include <sonar/ui.h>
#endif

#include <cstdio>
#include <cstring>
#include <string_view>

namespace {

#if defined(SONAR_WITH_UI)

sl_save_store g_ui_store{0};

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

sl_result write_bytes(const char* path, const void* data, size_t size) {
    if (!path || !path[0])
        return SL_ERROR_INVALID_ARGUMENT;
    if (is_vfs_path(path))
        return sl_fs_write_atomic(path, data, size);
    std::FILE* f = std::fopen(path, "wb");
    if (!f)
        return SL_ERROR_IO;
    const bool ok = size == 0 || std::fwrite(data, 1, size, f) == size;
    const bool closed = std::fclose(f) == 0;
    return (ok && closed) ? SL_OK : SL_ERROR_IO;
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

// Temporarily ejects a card while modifying it in the store, then re-inserts it into the same slot.
struct TempEject {
    int slot = -1;
    char name[SL_MEMCARD_CARD_NAME_MAX_LEN + 1] = {};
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

uint32_t cb_list_cards(void*, sl_ui_card_entry* out, uint32_t capacity) {
    if (!g_ui_store.id)
        return 0;
    struct Collect {
        sl_ui_card_entry* out;
        uint32_t cap;
        uint32_t total = 0;
    } ctx{out, capacity, 0};
    (void)sl_memcard_store_cards(
        g_ui_store,
        [](void* user, const char* card) -> int {
            auto* c = static_cast<Collect*>(user);
            if (c->out && c->total < c->cap) {
                sl_ui_card_entry entry{};
                std::snprintf(entry.name, sizeof entry.name, "%s", card);
                sl_card_image_info info{};
                if (sl_memcard_store_info(g_ui_store, card, &info) == SL_MEMCARD_READY) {
                    entry.total_blocks = info.blocks;
                    entry.free_blocks = info.free_blocks;
                    entry.file_count = info.file_count;
                }
                entry.inserted_slot = slot_of_card(card);
                c->out[c->total] = entry;
            }
            ++c->total;
            return 0;
        },
        &ctx);
    return ctx.total;
}

int cb_get_slot(void*, uint32_t slot, char* name, size_t capacity) {
    if (slot >= 2 || !name || capacity == 0)
        return 0;
    return sl_memcard_get_card(slot, name, capacity) == SL_MEMCARD_READY ? 1 : 0;
}

sl_result cb_set_slot(void*, uint32_t slot, const char* card_name) {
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

sl_result cb_create_card(void*, const char* card_name, uint32_t size_mbits) {
    if (!g_ui_store.id || !card_name || !sl_memcard_store_valid_name(card_name))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_card_format_desc fmt{};
    fmt.size_mbits = static_cast<uint16_t>(size_mbits ? size_mbits : 16);
    sl_memcard_store_new_serial(card_name, 0, fmt.serial);
    return to_sl_result(sl_memcard_store_create(g_ui_store, card_name, &fmt, 0));
}

sl_result cb_import_file(void*, const char* card_name, const char* path) {
    if (!g_ui_store.id || !card_name || !sl_memcard_store_valid_name(card_name) || !path || !path[0])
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
        if (sl_memcard_store_info(g_ui_store, card_name, &existing) == SL_MEMCARD_NO_CARD) {
            sl_card_format_desc fmt{};
            fmt.size_mbits = 16;
            sl_memcard_store_new_serial(card_name, 0, fmt.serial);
            const sl_memcard_result created = sl_memcard_store_create(g_ui_store, card_name, &fmt, 0);
            if (created != SL_MEMCARD_READY)
                return to_sl_result(created);
        }
        return to_sl_result(
            sl_memcard_store_add_gci(g_ui_store, card_name, gci.data(), gci.size(), SL_MEMCARD_STORE_REPLACE, nullptr));
    }

    // Otherwise import as a full memory card image (.raw / .gcp).
    TempEject guard(card_name);
    return to_sl_result(
        sl_memcard_store_import_image(g_ui_store, card_name, bytes.data(), bytes.size(), SL_MEMCARD_STORE_REPLACE));
}

sl_result cb_export_card(void*, const char* card_name, const char* path) {
    if (!g_ui_store.id || !card_name || !path || !path[0])
        return SL_ERROR_INVALID_ARGUMENT;
    size_t sz = 0;
    sl_memcard_result r = sl_memcard_store_export_image(g_ui_store, card_name, nullptr, 0, &sz);
    if (r != SL_MEMCARD_READY && !(r == SL_MEMCARD_FATAL_ERROR && sz > 0))
        return to_sl_result(r);
    sonar::ByteBuffer bytes;
    if (!bytes.resize(sz))
        return SL_ERROR_OUT_OF_MEMORY;
    r = sl_memcard_store_export_image(g_ui_store, card_name, bytes.data(), bytes.size(), &sz);
    if (r != SL_MEMCARD_READY)
        return to_sl_result(r);
    return write_bytes(path, bytes.data(), sz);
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

uint32_t cb_list_files(void*, const char* card_name, sl_ui_card_file* out, uint32_t capacity) {
    if (!g_ui_store.id || !card_name || !card_name[0])
        return 0;
    struct Collect {
        sl_ui_card_file* out;
        uint32_t cap;
        uint32_t total = 0;
    } ctx{out, capacity, 0};
    (void)sl_memcard_store_files(
        g_ui_store, card_name,
        [](void* user, uint32_t file_no, const sl_card_dir_entry* entry, const void* gci, size_t size) -> int {
            auto* c = static_cast<Collect*>(user);
            if (c->out && c->total < c->cap) {
                sl_ui_card_file f{};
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
                c->out[c->total] = f;
            }
            ++c->total;
            return 0;
        },
        &ctx);
    return ctx.total;
}

sl_result cb_copy_file(void*, const char* src_card, uint32_t file_no, const char* dst_card) {
    if (!g_ui_store.id || !src_card || !dst_card || std::strcmp(src_card, dst_card) == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    size_t sz = 0;
    sl_memcard_result r = sl_memcard_store_get_gci(g_ui_store, src_card, file_no, nullptr, 0, &sz);
    if (r != SL_MEMCARD_READY && !(r == SL_MEMCARD_FATAL_ERROR && sz > 0))
        return to_sl_result(r);
    sonar::ByteBuffer gci;
    if (!gci.resize(sz))
        return SL_ERROR_OUT_OF_MEMORY;
    r = sl_memcard_store_get_gci(g_ui_store, src_card, file_no, gci.data(), gci.size(), &sz);
    if (r != SL_MEMCARD_READY)
        return to_sl_result(r);
    TempEject guard(dst_card);
    return to_sl_result(
        sl_memcard_store_add_gci(g_ui_store, dst_card, gci.data(), sz, SL_MEMCARD_STORE_REPLACE, nullptr));
}

sl_result cb_export_file(void*, const char* card_name, uint32_t file_no, const char* path) {
    if (!g_ui_store.id || !card_name || !path || !path[0])
        return SL_ERROR_INVALID_ARGUMENT;
    size_t sz = 0;
    sl_memcard_result r = sl_memcard_store_get_gci(g_ui_store, card_name, file_no, nullptr, 0, &sz);
    if (r != SL_MEMCARD_READY && !(r == SL_MEMCARD_FATAL_ERROR && sz > 0))
        return to_sl_result(r);
    sonar::ByteBuffer gci;
    if (!gci.resize(sz))
        return SL_ERROR_OUT_OF_MEMORY;
    r = sl_memcard_store_get_gci(g_ui_store, card_name, file_no, gci.data(), gci.size(), &sz);
    if (r != SL_MEMCARD_READY)
        return to_sl_result(r);
    return write_bytes(path, gci.data(), sz);
}

sl_result cb_remove_file(void*, const char* card_name, uint32_t file_no) {
    if (!g_ui_store.id || !card_name)
        return SL_ERROR_INVALID_ARGUMENT;
    TempEject guard(card_name);
    return to_sl_result(sl_memcard_store_remove_file(g_ui_store, card_name, file_no));
}

#endif

} // namespace

extern "C" {

sl_result sl_memcard_ui_register(sl_save_store store) {
#if defined(SONAR_WITH_UI)
    if (!store.id)
        return SL_ERROR_INVALID_ARGUMENT;
    g_ui_store = store;
    sl_ui_card_provider p{};
    p.list_cards = cb_list_cards;
    p.get_slot = cb_get_slot;
    p.set_slot = cb_set_slot;
    p.create_card = cb_create_card;
    p.import_file = cb_import_file;
    p.export_card = cb_export_card;
    p.list_files = cb_list_files;
    p.copy_file = cb_copy_file;
    p.export_file = cb_export_file;
    p.remove_file = cb_remove_file;
    return sl_ui_set_card_provider(&p);
#else
    (void)store;
    return SL_ERROR_UNSUPPORTED;
#endif
}

void sl_memcard_ui_unregister(void) {
#if defined(SONAR_WITH_UI)
    g_ui_store = sl_save_store{0};
    if (sl_ui_is_initialized())
        (void)sl_ui_set_card_provider(nullptr);
#endif
}

} // extern "C"
