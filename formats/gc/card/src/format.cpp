// SPDX-License-Identifier: GPL-3.0-or-later
// GameCube memory card formats (card.h), written from the card's documented layout and checked against card
// images and GCI files Dolphin wrote. sl_card_savefile_read is adapted from Dolphin
// (https://github.com/dolphin-emu/dolphin, tag 2609, commit f84df020, GPL-2.0-or-later, copyright 2020 Dolphin
// Emulator Project): ReadSavefile and its GCI, GCS and SAV readers in
// Source/Core/Core/HW/GCMemcard/GCMemcardUtils.cpp.
#include "image.hpp"

#include <sonar/alloc.h>
#include <sonar/endian.h>
#include <sonar/base/sized.h>

#include <cstring>
#include <initializer_list>
#include <new>
#include <utility>

namespace {

constexpr size_t header_checked = 0x1fc; // the header's checksum covers its first 0x1FC bytes
constexpr size_t header_device_id = 0x20;
constexpr size_t header_size_mbits = 0x22;
constexpr size_t header_encoding = 0x24;
constexpr size_t dir_counter = 0x1ffa; // the directory's update counter, then its two sums
constexpr size_t dir_sums = 0x1ffc;
constexpr size_t table_counter = 2; // the block table, as 16-bit words: sums, counter, free, last
constexpr size_t table_free = 3;
constexpr size_t table_last = 4;
constexpr uint16_t link_free = 0;
constexpr uint16_t link_last = 0xffff;

constexpr uint32_t blocks_per_mbit = SL_CARD_MBIT_BYTES / SL_CARD_BLOCK_SIZE;

bool valid_mbits(uint32_t mbits) {
    return mbits == 4 || mbits == 8 || mbits == 16 || mbits == 32 || mbits == 64 || mbits == 128;
}

const uint8_t* block(const uint8_t* data, uint32_t index) { return data + size_t{index} * SL_CARD_BLOCK_SIZE; }
uint8_t* block(uint8_t* data, uint32_t index) { return data + size_t{index} * SL_CARD_BLOCK_SIZE; }

uint16_t word(const uint8_t* table, size_t index) { return sl_load_be16(table + 2 * index); }
void set_word(uint8_t* table, size_t index, uint16_t value) { sl_store_be16(table + 2 * index, value); }

bool sums_hold(const uint8_t* data, size_t size, const uint8_t* stored) {
    uint16_t sum = 0, inverse = 0;
    sl_card_checksum(data, size, &sum, &inverse);
    return sl_load_be16(stored) == sum && sl_load_be16(stored + 2) == inverse;
}

void store_sums(const uint8_t* data, size_t size, uint8_t* stored) {
    uint16_t sum = 0, inverse = 0;
    sl_card_checksum(data, size, &sum, &inverse);
    sl_store_be16(stored, sum);
    sl_store_be16(stored + 2, inverse);
}

bool dir_holds(const uint8_t* dir) { return sums_hold(dir, dir_sums, dir + dir_sums); }
bool table_holds(const uint8_t* table) { return sums_hold(table + 4, SL_CARD_BLOCK_SIZE - 4, table); }

// Of two copies, the one to use: whichever holds, and the newer when both do. 0 or 1, or -1 when neither holds.
// The counters compare as signed 16-bit numbers, as the console compares them, so both read a card alike.
int current_copy(bool holds0, uint16_t counter0, bool holds1, uint16_t counter1) {
    if (holds0 && holds1)
        return static_cast<int16_t>(counter0) < static_cast<int16_t>(counter1) ? 1 : 0;
    return holds0 ? 0 : holds1 ? 1 : -1;
}

uint32_t total_blocks(const sl_card_image& image) { return uint32_t{image.info.blocks} + SL_CARD_SYSTEM_BLOCKS; }

const uint8_t* entry_bytes(const sl_card_image& image, uint32_t slot) {
    return block(image.data, image.directory) + size_t{slot} * SL_CARD_DIR_ENTRY_SIZE;
}

// CP1252's characters from 0x80 to 0x9F as code points, 0 for the five it leaves undefined. From 0xA0 a byte is
// its own code point.
constexpr uint16_t cp1252_80_9f[32] = {0x20ac, 0,      0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
                                       0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017d, 0,
                                       0,      0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
                                       0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0,      0x017e, 0x0178};

// A GCI file name built as Dolphin's EscapeFileName escapes it, one decoded byte or escape at a time. A '_' waits
// until the next byte shows whether it makes a "__", which becomes "__5f____5f__". Dolphin's other rule, a name of
// only dots, never applies: the name holds two dashes.
struct GciName {
    char text[SL_CARD_GCI_NAME_SIZE];
    size_t n = 0;
    bool underscore = false;

    void flush() {
        if (underscore)
            text[n++] = '_';
        underscore = false;
    }
    void escape(unsigned char c) {
        static constexpr char hex[] = "0123456789abcdef";
        flush();
        const char e[6] = {'_', '_', hex[c >> 4], hex[c & 15], '_', '_'};
        std::memcpy(text + n, e, sizeof e);
        n += sizeof e;
    }
    void put(unsigned char c) {
        if (c == '_') {
            if (underscore) {
                std::memcpy(text + n, "__5f____5f__", 12);
                n += 12;
            }
            underscore = !underscore;
        } else if (c <= 0x1f || c == 0x7f || std::strchr("\"*/:<>?\\|", c)) {
            escape(c);
        } else {
            flush();
            text[n++] = static_cast<char>(c);
        }
    }
    void put_code_point(uint32_t c) {
        if (c < 0x800) {
            put(static_cast<unsigned char>(0xc0 | c >> 6));
        } else {
            put(static_cast<unsigned char>(0xe0 | c >> 12));
            put(static_cast<unsigned char>(0x80 | (c >> 6 & 0x3f)));
        }
        put(static_cast<unsigned char>(0x80 | (c & 0x3f)));
    }
    // A code or the name, to its first NUL, decoded by the card's encoding.
    void put_text(const uint8_t* bytes, size_t size, uint16_t encoding) {
        for (size_t i = 0; i < size && bytes[i] != 0; ++i) {
            const uint8_t c = bytes[i];
            if (c < 0x80)
                put(c);
            else if (encoding != 0 || (c < 0xa0 && cp1252_80_9f[c - 0x80] == 0))
                escape(c);
            else
                put_code_point(c < 0xa0 ? cp1252_80_9f[c - 0x80] : c);
        }
    }
};

// Copies the current directory and block table over the older copies, so a change goes to those as the card
// writes it; the caller then updates their counters and sums with commit().
struct Update {
    uint8_t* dir;
    uint8_t* table;
};

Update begin_update(uint8_t* data, const sl_card_image& image) {
    Update u{block(data, image.directory == 1 ? 2 : 1), block(data, image.block_table == 3 ? 4 : 3)};
    std::memcpy(u.dir, block(data, image.directory), SL_CARD_BLOCK_SIZE);
    std::memcpy(u.table, block(data, image.block_table), SL_CARD_BLOCK_SIZE);
    return u;
}

void commit(const Update& u) {
    sl_store_be16(u.dir + dir_counter, static_cast<uint16_t>(sl_load_be16(u.dir + dir_counter) + 1));
    store_sums(u.dir, dir_sums, u.dir + dir_sums);
    set_word(u.table, table_counter, static_cast<uint16_t>(word(u.table, table_counter) + 1));
    store_sums(u.table + 4, SL_CARD_BLOCK_SIZE - 4, u.table);
}

} // namespace

extern "C" {

void sl_card_dir_entry_decode(const void* bytes, sl_card_dir_entry* entry) {
    const auto* b = static_cast<const uint8_t*>(bytes);
    std::memcpy(entry->game_code, b, 4);
    std::memcpy(entry->maker_code, b + 4, 2);
    entry->reserved0 = b[6];
    entry->banner_format = b[7];
    std::memcpy(entry->file_name, b + 8, SL_CARD_NAME_MAX_LEN);
    entry->time = sl_load_be32(b + 0x28);
    entry->icon_address = sl_load_be32(b + 0x2c);
    entry->icon_formats = sl_load_be16(b + 0x30);
    entry->icon_speeds = sl_load_be16(b + 0x32);
    entry->permissions = b[0x34];
    entry->copy_count = b[0x35];
    entry->first_block = sl_load_be16(b + 0x36);
    entry->block_count = sl_load_be16(b + 0x38);
    entry->reserved1 = sl_load_be16(b + 0x3a);
    entry->comment_address = sl_load_be32(b + 0x3c);
}

void sl_card_dir_entry_encode(const sl_card_dir_entry* entry, void* bytes) {
    auto* b = static_cast<uint8_t*>(bytes);
    std::memcpy(b, entry->game_code, 4);
    std::memcpy(b + 4, entry->maker_code, 2);
    b[6] = entry->reserved0;
    b[7] = entry->banner_format;
    std::memcpy(b + 8, entry->file_name, SL_CARD_NAME_MAX_LEN);
    sl_store_be32(b + 0x28, entry->time);
    sl_store_be32(b + 0x2c, entry->icon_address);
    sl_store_be16(b + 0x30, entry->icon_formats);
    sl_store_be16(b + 0x32, entry->icon_speeds);
    b[0x34] = entry->permissions;
    b[0x35] = entry->copy_count;
    sl_store_be16(b + 0x36, entry->first_block);
    sl_store_be16(b + 0x38, entry->block_count);
    sl_store_be16(b + 0x3a, entry->reserved1);
    sl_store_be32(b + 0x3c, entry->comment_address);
}

int sl_card_dir_entry_is_free(const sl_card_dir_entry* entry) { return entry->game_code[0] == 0xff; }

int sl_card_dir_entry_same_file(const sl_card_dir_entry* a, const sl_card_dir_entry* b) {
    if (std::memcmp(a->game_code, b->game_code, 4) != 0 || std::memcmp(a->maker_code, b->maker_code, 2) != 0)
        return 0;
    for (size_t i = 0; i < SL_CARD_NAME_MAX_LEN; ++i) {
        if (a->file_name[i] != b->file_name[i])
            return 0;
        if (a->file_name[i] == 0)
            break;
    }
    return 1;
}

void sl_card_graphics_layout(const sl_card_dir_entry* entry, sl_card_graphics* out) {
    out->banner = out->banner_palette = out->icon_palette = SL_CARD_ADDRESS_NONE;
    for (uint32_t& icon : out->icons)
        icon = SL_CARD_ADDRESS_NONE;
    if (entry->icon_address == SL_CARD_ADDRESS_NONE) {
        out->data = 0;
        return;
    }
    uint32_t at = entry->icon_address;
    switch (entry->banner_format & 3u) {
    case SL_CARD_GRAPHIC_C8:
        out->banner = at;
        at += 96 * 32;
        out->banner_palette = at;
        at += 2 * 256;
        break;
    case SL_CARD_GRAPHIC_RGB5A3:
        out->banner = at;
        at += 2 * 96 * 32;
        break;
    default: break;
    }
    bool icon_palette = false;
    for (uint32_t i = 0; i < SL_CARD_ICON_MAX; ++i) {
        switch ((entry->icon_formats >> (2 * i)) & 3u) {
        case SL_CARD_GRAPHIC_C8:
            out->icons[i] = at;
            at += 32 * 32;
            icon_palette = true;
            break;
        case SL_CARD_GRAPHIC_RGB5A3:
            out->icons[i] = at;
            at += 2 * 32 * 32;
            break;
        default: break;
        }
    }
    if (icon_palette) {
        out->icon_palette = at;
        at += 2 * 256;
    }
    out->data = at;
}

void sl_card_checksum(const void* data, size_t size, uint16_t* sum, uint16_t* inverse) {
    const auto* b = static_cast<const uint8_t*>(data);
    uint16_t s = 0, inv = 0;
    for (size_t i = 0; i + 1 < size; i += 2) {
        const uint16_t w = sl_load_be16(b + i);
        s = static_cast<uint16_t>(s + w);
        inv = static_cast<uint16_t>(inv + static_cast<uint16_t>(~w));
    }
    *sum = s == 0xffff ? 0 : s;
    *inverse = inv == 0xffff ? 0 : inv;
}

sl_card_result sl_card_gci_read(const void* data, size_t size, sl_card_dir_entry* entry) {
    if (!data || !entry)
        return SL_CARD_INVALID_ARGUMENT;
    if (size < SL_CARD_GCI_HEADER_SIZE)
        return SL_CARD_TRUNCATED;
    sl_card_dir_entry e;
    sl_card_dir_entry_decode(data, &e);
    if (sl_card_dir_entry_is_free(&e) || e.block_count == 0)
        return SL_CARD_BAD_FILE;
    if (size != SL_CARD_GCI_HEADER_SIZE + size_t{e.block_count} * SL_CARD_BLOCK_SIZE)
        return SL_CARD_TRUNCATED;
    *entry = e;
    return SL_CARD_OK;
}

sl_card_result sl_card_gci_file_name(const sl_card_dir_entry* entry, uint16_t encoding, char* buffer, size_t capacity,
                                     size_t* length) {
    if (!entry)
        return SL_CARD_INVALID_ARGUMENT;
    GciName name;
    name.put_text(entry->maker_code, sizeof entry->maker_code, encoding);
    name.put('-');
    name.put_text(entry->game_code, sizeof entry->game_code, encoding);
    name.put('-');
    name.put_text(entry->file_name, SL_CARD_NAME_MAX_LEN, encoding);
    for (char c : {'.', 'g', 'c', 'i'})
        name.put(static_cast<unsigned char>(c));
    const size_t n = name.n;
    if (length)
        *length = n;
    if (!buffer || capacity <= n)
        return SL_CARD_INVALID_ARGUMENT;
    std::memcpy(buffer, name.text, n);
    buffer[n] = '\0';
    return SL_CARD_OK;
}

sl_card_result sl_card_savefile_read(const void* data, size_t size, sl_card_dir_entry* entry, size_t* blocks_offset) {
    static constexpr size_t gcs_header = 0x150, gcs_entry = 0x110, sav_header = 0xc0, sav_entry = 0x80;
    if (!data || !entry || !blocks_offset)
        return SL_CARD_INVALID_ARGUMENT;
    const auto* d = static_cast<const uint8_t*>(data);
    const size_t header = size % SL_CARD_BLOCK_SIZE;
    if (header == SL_CARD_GCI_HEADER_SIZE) {
        const sl_card_result r = sl_card_gci_read(data, size, entry);
        if (r == SL_CARD_OK)
            *blocks_offset = SL_CARD_GCI_HEADER_SIZE;
        return r;
    }
    sl_card_dir_entry e;
    if (header == gcs_header) {
        if (std::memcmp(d, "GCSAVE", 6) != 0)
            return SL_CARD_BAD_HEADER;
        // The block count a GCS stores is its maker's (often 1); the file's size gives the real one.
        sl_card_dir_entry_decode(d + gcs_entry, &e);
        e.block_count = static_cast<uint16_t>((size - gcs_header) / SL_CARD_BLOCK_SIZE);
    } else if (header == sav_header) {
        if (std::memcmp(d, "DATELGC_SAVE", 12) != 0)
            return SL_CARD_BAD_HEADER;
        uint8_t bytes[SL_CARD_DIR_ENTRY_SIZE];
        std::memcpy(bytes, d + sav_entry, sizeof bytes);
        static constexpr size_t swapped[] = {0x06, 0x2c, 0x2e, 0x30, 0x32, 0x34, 0x36, 0x38, 0x3a, 0x3c, 0x3e};
        for (size_t p : swapped)
            std::swap(bytes[p], bytes[p + 1]);
        sl_card_dir_entry_decode(bytes, &e);
    } else {
        return SL_CARD_BAD_FILE;
    }
    if (sl_card_dir_entry_is_free(&e) || e.block_count == 0)
        return SL_CARD_BAD_FILE;
    if (header == sav_header && size != sav_header + size_t{e.block_count} * SL_CARD_BLOCK_SIZE)
        return SL_CARD_TRUNCATED;
    *entry = e;
    *blocks_offset = header;
    return SL_CARD_OK;
}

// Opens an image into the caller's storage: the reader's own calls keep theirs on the stack.
static sl_card_result open_image(const void* data, size_t size, sl_card_image* image) {
    if (!data || !image)
        return SL_CARD_INVALID_ARGUMENT;
    const auto* d = static_cast<const uint8_t*>(data);
    if (size < SL_CARD_SYSTEM_BLOCKS * SL_CARD_BLOCK_SIZE)
        return SL_CARD_TRUNCATED;
    if (!sums_hold(d, header_checked, d + header_checked))
        return SL_CARD_BAD_HEADER;
    const uint32_t mbits = sl_load_be16(d + header_size_mbits);
    if (!valid_mbits(mbits))
        return SL_CARD_BAD_HEADER;
    const uint32_t total = mbits * blocks_per_mbit;
    if (size < size_t{total} * SL_CARD_BLOCK_SIZE)
        return SL_CARD_TRUNCATED;

    const uint8_t* dirs[2] = {block(d, 1), block(d, 2)};
    const int dir = current_copy(dir_holds(dirs[0]), sl_load_be16(dirs[0] + dir_counter), dir_holds(dirs[1]),
                                 sl_load_be16(dirs[1] + dir_counter));
    if (dir < 0)
        return SL_CARD_BAD_DIRECTORY;
    const uint8_t* tables[2] = {block(d, 3), block(d, 4)};
    const int table = current_copy(table_holds(tables[0]), word(tables[0], table_counter), table_holds(tables[1]),
                                   word(tables[1], table_counter));
    if (table < 0)
        return SL_CARD_BAD_BLOCK_TABLE;

    sl_card_image img{};
    img.data = d;
    img.size = size;
    img.directory = 1 + static_cast<uint32_t>(dir);
    img.block_table = 3 + static_cast<uint32_t>(table);
    std::memcpy(img.info.serial, d, sizeof img.info.serial);
    img.info.device_id = sl_load_be16(d + header_device_id);
    img.info.size_mbits = static_cast<uint16_t>(mbits);
    img.info.encoding = sl_load_be16(d + header_encoding);
    img.info.blocks = static_cast<uint16_t>(total - SL_CARD_SYSTEM_BLOCKS);
    img.info.free_blocks = word(tables[table], table_free);

    // Every file's blocks: a chain of its length, within the card, sharing no block with another file.
    uint8_t owned[SL_CARD_MAX_MBITS * blocks_per_mbit] = {};
    const uint8_t* links = tables[table];
    for (uint32_t slot = 0; slot < SL_CARD_MAX_FILES; ++slot) {
        sl_card_dir_entry e;
        sl_card_dir_entry_decode(entry_bytes(img, slot), &e);
        if (sl_card_dir_entry_is_free(&e))
            continue;
        uint32_t at = e.first_block;
        for (uint32_t i = 0; i < e.block_count; ++i) {
            if (at < SL_CARD_SYSTEM_BLOCKS || at >= total || owned[at])
                return SL_CARD_BAD_FILE;
            owned[at] = 1;
            const uint16_t link = word(links, at);
            if (i + 1 == e.block_count ? link != link_last : link == link_free || link == link_last)
                return SL_CARD_BAD_FILE;
            at = link;
        }
        if (e.block_count == 0)
            return SL_CARD_BAD_FILE;
        img.info.file_count++;
    }
    *image = img;
    return SL_CARD_OK;
}

sl_card_result sl_card_image_open(const void* data, size_t size, sl_card_image** image) {
    if (!image)
        return SL_CARD_INVALID_ARGUMENT;
    *image = nullptr;
    sl_card_image opened;
    if (const sl_card_result r = open_image(data, size, &opened); r != SL_CARD_OK)
        return r;
    void* memory = sl_mem_alloc(sizeof(sl_card_image), alignof(sl_card_image));
    if (!memory)
        return SL_CARD_OUT_OF_MEMORY;
    *image = new (memory) sl_card_image(opened);
    return SL_CARD_OK;
}

void sl_card_image_close(sl_card_image* image) {
    if (image)
        sl_mem_free(image, sizeof(sl_card_image), alignof(sl_card_image));
}

const sl_card_image_info* sl_card_image_get_info(const sl_card_image* image) { return image ? &image->info : nullptr; }

sl_card_result sl_card_image_entry(const sl_card_image* image, uint32_t slot, sl_card_dir_entry* entry) {
    if (!image || !entry || slot >= SL_CARD_MAX_FILES)
        return SL_CARD_INVALID_ARGUMENT;
    sl_card_dir_entry e;
    sl_card_dir_entry_decode(entry_bytes(*image, slot), &e);
    if (sl_card_dir_entry_is_free(&e))
        return SL_CARD_NOT_FOUND;
    *entry = e;
    return SL_CARD_OK;
}

sl_card_result sl_card_image_read_file(const sl_card_image* image, uint32_t slot, void* buffer, size_t capacity) {
    sl_card_dir_entry e;
    const sl_card_result r = sl_card_image_entry(image, slot, &e);
    if (r != SL_CARD_OK)
        return r;
    if (!buffer || capacity < size_t{e.block_count} * SL_CARD_BLOCK_SIZE)
        return SL_CARD_INVALID_ARGUMENT;
    const uint8_t* links = block(image->data, image->block_table);
    uint32_t at = e.first_block;
    for (uint32_t i = 0; i < e.block_count; ++i) {
        std::memcpy(static_cast<uint8_t*>(buffer) + size_t{i} * SL_CARD_BLOCK_SIZE, block(image->data, at),
                    SL_CARD_BLOCK_SIZE);
        at = word(links, at);
    }
    return SL_CARD_OK;
}

sl_card_result sl_card_image_format(void* data, size_t size, const sl_card_format_desc* desc) {
    sl_card_format_desc scratch;
    if (!data || !desc || !(desc = SL_SIZED_READ(sl_card_format_desc, desc, &scratch)))
        return SL_CARD_INVALID_ARGUMENT;
    const uint32_t mbits = desc->size_mbits == 0 ? 16 : desc->size_mbits;
    if (!valid_mbits(mbits))
        return SL_CARD_INVALID_ARGUMENT;
    const uint32_t total = mbits * blocks_per_mbit;
    if (size < size_t{total} * SL_CARD_BLOCK_SIZE)
        return SL_CARD_TRUNCATED;
    auto* d = static_cast<uint8_t*>(data);
    std::memset(d, 0xff, size_t{total} * SL_CARD_BLOCK_SIZE);

    std::memcpy(d, desc->serial, sizeof desc->serial);
    sl_store_be16(d + header_device_id, desc->device_id);
    sl_store_be16(d + header_size_mbits, static_cast<uint16_t>(mbits));
    sl_store_be16(d + header_encoding, desc->encoding);
    store_sums(d, header_checked, d + header_checked);

    for (uint32_t copy = 0; copy < 2; ++copy) {
        uint8_t* dir = block(d, 1 + copy);
        sl_store_be16(dir + dir_counter, static_cast<uint16_t>(copy));
        store_sums(dir, dir_sums, dir + dir_sums);
        uint8_t* table = block(d, 3 + copy);
        std::memset(table, 0, SL_CARD_BLOCK_SIZE);
        set_word(table, table_counter, static_cast<uint16_t>(copy));
        set_word(table, table_free, static_cast<uint16_t>(total - SL_CARD_SYSTEM_BLOCKS));
        set_word(table, table_last, SL_CARD_SYSTEM_BLOCKS - 1);
        store_sums(table + 4, SL_CARD_BLOCK_SIZE - 4, table);
    }
    return SL_CARD_OK;
}

sl_card_result sl_card_image_add_file(void* data, size_t size, const sl_card_dir_entry* entry, const void* blocks,
                                      uint32_t* slot) {
    if (!data || !entry || !blocks || sl_card_dir_entry_is_free(entry) || entry->block_count == 0)
        return SL_CARD_INVALID_ARGUMENT;
    sl_card_image image;
    sl_card_result r = open_image(data, size, &image);
    if (r != SL_CARD_OK)
        return r;
    uint32_t free_slot = SL_CARD_MAX_FILES;
    for (uint32_t s = 0; s < SL_CARD_MAX_FILES; ++s) {
        sl_card_dir_entry e;
        sl_card_dir_entry_decode(entry_bytes(image, s), &e);
        if (sl_card_dir_entry_is_free(&e)) {
            if (free_slot == SL_CARD_MAX_FILES)
                free_slot = s;
        } else if (sl_card_dir_entry_same_file(&e, entry)) {
            return SL_CARD_EXISTS;
        }
    }
    if (free_slot == SL_CARD_MAX_FILES)
        return SL_CARD_NO_ENTRY;
    r = sl_card_image_add_file_at(data, size, entry, blocks, free_slot);
    if (r == SL_CARD_OK && slot)
        *slot = free_slot;
    return r;
}

sl_card_result sl_card_image_add_file_at(void* data, size_t size, const sl_card_dir_entry* entry, const void* blocks,
                                         uint32_t slot) {
    if (!data || !entry || !blocks || sl_card_dir_entry_is_free(entry) || entry->block_count == 0 ||
        slot >= SL_CARD_MAX_FILES)
        return SL_CARD_INVALID_ARGUMENT;
    sl_card_image image;
    sl_card_result r = open_image(data, size, &image);
    if (r != SL_CARD_OK)
        return r;
    for (uint32_t s = 0; s < SL_CARD_MAX_FILES; ++s) {
        sl_card_dir_entry e;
        sl_card_dir_entry_decode(entry_bytes(image, s), &e);
        if (!sl_card_dir_entry_is_free(&e) && (s == slot || sl_card_dir_entry_same_file(&e, entry)))
            return SL_CARD_EXISTS;
    }
    if (image.info.free_blocks < entry->block_count)
        return SL_CARD_NO_SPACE;

    // Find the blocks before changing anything, from the block after the last one allocated, wrapping.
    auto* d = static_cast<uint8_t*>(data);
    const uint32_t total = total_blocks(image);
    const uint8_t* links = block(d, image.block_table);
    uint16_t chosen[SL_CARD_MAX_MBITS * blocks_per_mbit];
    uint32_t at = word(links, table_last);
    for (uint32_t i = 0, scanned = 0; i < entry->block_count; ++scanned) {
        if (scanned >= total)
            return SL_CARD_NO_SPACE; // the table's free count overstated its free links
        at = at + 1 >= total ? SL_CARD_SYSTEM_BLOCKS : at + 1;
        if (at >= SL_CARD_SYSTEM_BLOCKS && word(links, at) == link_free)
            chosen[i++] = static_cast<uint16_t>(at);
    }

    const Update u = begin_update(d, image);
    for (uint32_t i = 0; i < entry->block_count; ++i) {
        std::memcpy(block(d, chosen[i]), static_cast<const uint8_t*>(blocks) + size_t{i} * SL_CARD_BLOCK_SIZE,
                    SL_CARD_BLOCK_SIZE);
        set_word(u.table, chosen[i], i + 1 == entry->block_count ? link_last : chosen[i + 1]);
    }
    set_word(u.table, table_free, static_cast<uint16_t>(image.info.free_blocks - entry->block_count));
    set_word(u.table, table_last, chosen[entry->block_count - 1]);
    sl_card_dir_entry placed = *entry;
    placed.first_block = chosen[0];
    sl_card_dir_entry_encode(&placed, u.dir + size_t{slot} * SL_CARD_DIR_ENTRY_SIZE);
    commit(u);
    return SL_CARD_OK;
}

sl_card_result sl_card_image_remove_file(void* data, size_t size, uint32_t slot) {
    if (!data || slot >= SL_CARD_MAX_FILES)
        return SL_CARD_INVALID_ARGUMENT;
    sl_card_image image;
    sl_card_result r = open_image(data, size, &image);
    if (r != SL_CARD_OK)
        return r;
    sl_card_dir_entry e;
    r = sl_card_image_entry(&image, slot, &e);
    if (r != SL_CARD_OK)
        return r;
    auto* d = static_cast<uint8_t*>(data);
    const Update u = begin_update(d, image);
    uint32_t at = e.first_block;
    for (uint32_t i = 0; i < e.block_count; ++i) {
        const uint16_t next = word(u.table, at);
        set_word(u.table, at, link_free);
        at = next;
    }
    set_word(u.table, table_free, static_cast<uint16_t>(image.info.free_blocks + e.block_count));
    std::memset(u.dir + size_t{slot} * SL_CARD_DIR_ENTRY_SIZE, 0xff, SL_CARD_DIR_ENTRY_SIZE);
    commit(u);
    return SL_CARD_OK;
}

const char* sl_card_result_string(sl_card_result result) {
    switch (result) {
    case SL_CARD_OK: return "ok";
    case SL_CARD_INVALID_ARGUMENT: return "invalid argument";
    case SL_CARD_TRUNCATED: return "the data ends before its header says";
    case SL_CARD_BAD_HEADER: return "the card header is damaged or not a card's";
    case SL_CARD_BAD_DIRECTORY: return "both copies of the card's directory are damaged";
    case SL_CARD_BAD_BLOCK_TABLE: return "both copies of the card's block table are damaged";
    case SL_CARD_BAD_FILE: return "a file's blocks are damaged";
    case SL_CARD_NOT_FOUND: return "no such file";
    case SL_CARD_EXISTS: return "the card already has a file of that name for that game";
    case SL_CARD_NO_ENTRY: return "the card has no free directory entry";
    case SL_CARD_NO_SPACE: return "the card has too few free blocks";
    case SL_CARD_OUT_OF_MEMORY: return "out of memory";
    }
    return "unknown result";
}

} // extern "C"
