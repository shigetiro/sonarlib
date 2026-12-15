// SPDX-License-Identifier: GPL-3.0-or-later
// The save store code the kit and the store API share (card_store.hpp).
#include "card_store.hpp"

#include <sonar/base/config.h>
#include <sonar/endian.h>
#include <sonar/kit/card/card.h>
#include <sonar/fmt/gx/texture.h>
#if defined(SL_PLATFORM_CONSOLE)
#include <sonar/os.h>
#endif

#include <atomic>
#include <cstdio>
#include <utility>

namespace sonar::card {

namespace {

constexpr uint32_t section_version = 1;
constexpr size_t header_bytes = 32 + 2 + 2 + 2; // serial, device ID, size in megabits, encoding
static_assert(SL_MEMCARD_CARD_NAME_MAX_LEN == SL_SAVE_NAME_MAX_LEN - 5, "a card's saves add \"-f<slot>\" to its name");

std::mutex g_codec_mutex;
sl_memcard_storage_codec g_codec{};
std::atomic<uint64_t> g_store_generation{1};

sl_memcard_storage_codec get_codec() {
    std::lock_guard<std::mutex> lock(g_codec_mutex);
    return g_codec;
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

struct NameList {
    const char* prefix;
    size_t prefix_length;
    sonar::Vector<uint32_t> slots;
    bool failed = false;
};

int collect_file_save(void* user, const char* name) {
    auto* list = static_cast<NameList*>(user);
    if (std::strncmp(name, list->prefix, list->prefix_length) != 0)
        return 0;
    const char* digits = name + list->prefix_length;
    if (std::strlen(digits) != 3)
        return 0;
    uint32_t n = 0;
    for (int i = 0; i < 3; ++i) {
        if (digits[i] < '0' || digits[i] > '9')
            return 0;
        n = n * 10 + static_cast<uint32_t>(digits[i] - '0');
    }
    if (!list->slots.push_back(n))
        list->failed = true;
    return list->failed;
}

#if !defined(SL_PLATFORM_CONSOLE)
constexpr uint32_t banner_width = 96, banner_height = 32;

// A file's banner as RGBA8: 96x32, C8 with its RGB5A3 palette or RGB5A3, where sl_card_graphics_layout puts it in the
// file's data. False for a file with none, or one too short to hold it.
bool decode_banner(const sl_card_dir_entry& entry, const void* gci, size_t size,
                   uint8_t (&out)[banner_width * banner_height * 4]) {
    if (size < SL_CARD_GCI_HEADER_SIZE)
        return false;
    const uint8_t* data = static_cast<const uint8_t*>(gci) + SL_CARD_GCI_HEADER_SIZE;
    const size_t data_size = size - SL_CARD_GCI_HEADER_SIZE;
    sl_card_graphics graphics;
    sl_card_graphics_layout(&entry, &graphics);
    if (graphics.banner == SL_CARD_ADDRESS_NONE)
        return false;
    const bool c8 = graphics.banner_palette != SL_CARD_ADDRESS_NONE;
    sl_gx_texture texture{};
    texture.format = c8 ? SL_GX_TF_CI8 : SL_GX_TF_RGB5A3;
    texture.width = banner_width;
    texture.height = banner_height;
    texture.size = sl_gx_texture_size(texture.format, banner_width, banner_height);
    if (graphics.banner > data_size || data_size - graphics.banner < texture.size)
        return false;
    texture.data = data + graphics.banner;
    if (c8) {
        if (graphics.banner_palette > data_size || data_size - graphics.banner_palette < 2 * 256)
            return false;
        texture.tlut = data + graphics.banner_palette;
        texture.tlut_format = SL_GX_TL_RGB5A3;
        texture.tlut_count = 256;
    }
    return sl_gx_texture_decode(&texture, SL_GX_TARGET_RGBA8, out, sizeof out) == sizeof out;
}
#endif

struct OsTokenReleaseGuard {
#if defined(SL_PLATFORM_CONSOLE)
    bool released = false;
    OsTokenReleaseGuard() {
        if (!sl_os_is_started() || sl_os_is_deterministic() || sl_os_is_irq_active())
            return;
        const sl_os_thread cur = sl_os_thread_current();
        if (cur.id == 0)
            return;
        sl_os_thread_info info{};
        info.struct_size = sizeof info;
        if (sl_os_thread_get_info(cur, &info) == SL_OK && info.state == SL_OS_THREAD_RUNNING &&
            info.interrupts_disabled == 0) {
            sl_os_token_release();
            released = true;
        }
    }
    ~OsTokenReleaseGuard() {
        if (released)
            sl_os_token_acquire();
    }
#else
    OsTokenReleaseGuard() {}
    ~OsTokenReleaseGuard() {}
#endif
};

} // namespace

bool valid_card_name(std::string_view name) {
    const size_t n = name.size();
    if (n == 0 || n > SL_MEMCARD_CARD_NAME_MAX_LEN)
        return false;
    for (const char c : name) {
        if (!((c >= 'a' && c <= 'z') || is_digit(c) || c == '_' || c == '-'))
            return false;
    }
    if (n < 5)
        return true;
    const std::string_view end = name.substr(n - 5);
    return !(end.substr(0, 2) == "-f" && is_digit(end[2]) && is_digit(end[3]) && is_digit(end[4]));
}

bool valid_mbits(uint32_t mbits) {
    return mbits == 4 || mbits == 8 || mbits == 16 || mbits == 32 || mbits == 64 || mbits == 128;
}

uint32_t data_blocks(uint16_t size_mbits) {
    return uint32_t{size_mbits} * (SL_CARD_MBIT_BYTES / SL_CARD_BLOCK_SIZE) - SL_CARD_SYSTEM_BLOCKS;
}

void file_save_name(const char* card, uint32_t file_no, char (&out)[SL_SAVE_NAME_MAX_LEN + 1]) {
    std::snprintf(out, sizeof out, "%s-f%03u", card, static_cast<unsigned>(file_no));
}

void new_serial(const char* card, uint64_t format_time, uint8_t serial[32]) {
    // An FNV-1a hash of the card's name where the card keeps its flash ID, then the format time, as a card's are.
    uint64_t hash = 0xcbf29ce484222325u;
    for (const char* c = card; *c; ++c)
        hash = (hash ^ static_cast<uint8_t>(*c)) * 0x100000001b3u;
    std::memset(serial, 0, 32);
    for (int i = 0; i < 8; ++i)
        serial[i] = static_cast<uint8_t>(hash >> (56 - 8 * i));
    sl_store_be32(serial + 12, static_cast<uint32_t>(format_time >> 32));
    sl_store_be32(serial + 16, static_cast<uint32_t>(format_time));
}

bool write_header(sl_save_store store, const char* card, const Header& header) {
    uint8_t bytes[header_bytes];
    std::memcpy(bytes, header.serial, 32);
    sl_store_be16(bytes + 32, header.device_id);
    sl_store_be16(bytes + 34, header.size_mbits);
    sl_store_be16(bytes + 36, header.encoding);
    const sl_save_section section{header_section, section_version, bytes, sizeof bytes};
    sl_save_write_desc desc{};
    desc.name = card;
    desc.sections = &section;
    desc.section_count = 1;
    OsTokenReleaseGuard guard;
    const bool ok = sl_save_write(store, &desc) == SL_OK;
    if (ok)
        bump_store_generation();
    return ok;
}

HeaderRead read_header(sl_save_store store, const char* card, Header* out) {
    sl_save save;
    sl_result r;
    {
        OsTokenReleaseGuard guard;
        r = sl_save_load(store, card, &save, nullptr);
    }
    if (r == SL_ERROR_NOT_FOUND)
        return HeaderRead::missing;
    if (r != SL_OK && r != SL_ERROR_IO) // SL_ERROR_IO: every copy is damaged
        return HeaderRead::failed;
    sl_save_section section;
    if (r != SL_OK || sl_save_find_section(save, header_section, &section) != SL_OK || section.size != header_bytes ||
        !valid_mbits(sl_load_be16(static_cast<const uint8_t*>(section.data) + 34))) {
        if (r == SL_OK)
            sl_save_release(save);
        SL_WARN(log_module, "%s: the card's header save is damaged", card);
        return HeaderRead::damaged;
    }
    const auto* bytes = static_cast<const uint8_t*>(section.data);
    std::memcpy(out->serial, bytes, 32);
    out->device_id = sl_load_be16(bytes + 32);
    out->size_mbits = sl_load_be16(bytes + 34);
    out->encoding = sl_load_be16(bytes + 36);
    sl_save_release(save);
    return HeaderRead::ok;
}

void set_storage_codec(const sl_memcard_storage_codec* codec) {
    std::lock_guard<std::mutex> lock(g_codec_mutex);
    if (codec)
        g_codec = *codec;
    else
        g_codec = sl_memcard_storage_codec{};
}

uint64_t store_generation() { return g_store_generation.load(std::memory_order_relaxed); }

void bump_store_generation() { g_store_generation.fetch_add(1, std::memory_order_relaxed); }

bool write_file(sl_save_store store, const char* card, uint32_t file_no, const sl_card_dir_entry& entry,
                const void* gci, size_t size, bool keep_backups) {
    char name[SL_SAVE_NAME_MAX_LEN + 1];
    file_save_name(card, file_no, name);
    sl_save_metadata metadata{};
    metadata.saved_at_unix_ms = (int64_t{946684800} + entry.time) * 1000; // the card counts from 2000
#if !defined(SL_PLATFORM_CONSOLE)
    // The banner, the save's picture: the overlay's Saves page shows it on the file's card. Console targets have no
    // desktop overlay and limited stack/storage (e.g. 200-block Dreamcast VMU), while the GCI data retains the banner.
    uint8_t banner[banner_width * banner_height * 4];
    if (decode_banner(entry, gci, size, banner)) {
        metadata.image_rgba8 = banner;
        metadata.image_width = banner_width;
        metadata.image_height = banner_height;
    }
#endif
    const void* sec_data = gci;
    size_t sec_size = size;
    uint32_t sec_ver = gci_raw_section_version;
    sonar::Vector<uint8_t> encoded;
    const sl_memcard_storage_codec codec = get_codec();
    if (codec.encode && size > SL_CARD_GCI_HEADER_SIZE) {
        const size_t raw_size = size - SL_CARD_GCI_HEADER_SIZE;
        const size_t out_cap = raw_size + 64u;
        if (encoded.resize(SL_CARD_GCI_HEADER_SIZE + out_cap)) {
            std::memcpy(encoded.data(), gci, SL_CARD_GCI_HEADER_SIZE);
            size_t enc_size = 0;
            const auto* raw_blocks = static_cast<const uint8_t*>(gci) + SL_CARD_GCI_HEADER_SIZE;
            if (codec.encode(codec.user, &entry, raw_blocks, raw_size, encoded.data() + SL_CARD_GCI_HEADER_SIZE,
                             out_cap, &enc_size) != 0 &&
                enc_size <= out_cap) {
                sec_data = encoded.data();
                sec_size = SL_CARD_GCI_HEADER_SIZE + enc_size;
                sec_ver = gci_codec_section_version;
            }
        }
    }
    const sl_save_section section{gci_section, sec_ver, sec_data, sec_size};
    sl_save_write_desc desc{};
    desc.name = name;
    desc.metadata = &metadata;
    desc.sections = &section;
    desc.section_count = 1;
    desc.flags = keep_backups ? SL_SAVE_WRITE_KEEP_BACKUPS : 0;
    OsTokenReleaseGuard guard;
    const bool ok = sl_save_write(store, &desc) == SL_OK;
    if (ok)
        bump_store_generation();
    return ok;
}

bool remove_file_save(sl_save_store store, const char* card, uint32_t file_no) {
    char name[SL_SAVE_NAME_MAX_LEN + 1];
    file_save_name(card, file_no, name);
    sl_result r;
    {
        OsTokenReleaseGuard guard;
        r = sl_save_remove(store, name);
    }
    if (r == SL_OK)
        bump_store_generation();
    return r == SL_OK || r == SL_ERROR_NOT_FOUND;
}

bool list_file_saves(sl_save_store store, const char* card, sonar::Vector<uint32_t>& out) {
    char prefix[SL_SAVE_NAME_MAX_LEN + 1];
    std::snprintf(prefix, sizeof prefix, "%s-f", card);
    NameList list{prefix, std::strlen(prefix), {}};
    sl_result r;
    {
        OsTokenReleaseGuard guard;
        r = sl_save_list(store, collect_file_save, &list);
    }
    if (r != SL_OK || list.failed)
        return false;
    out = std::move(list.slots);
    return true;
}

bool read_file_save(sl_save_store store, const char* name, sl_save* save, sl_save_section* section,
                    sl_card_dir_entry* entry) {
    sl_result r;
    {
        OsTokenReleaseGuard guard;
        r = sl_save_load(store, name, save, nullptr);
    }
    if (r != SL_OK) {
        SL_WARN(log_module, "%s: the save is damaged", name);
        return false;
    }
    if (sl_save_find_section(*save, gci_section, section) != SL_OK || section->version != gci_raw_section_version ||
        sl_card_gci_read(section->data, section->size, entry) != SL_CARD_OK) {
        SL_WARN(log_module, "%s: not a card file", name);
        sl_save_release(*save);
        return false;
    }
    return true;
}

bool read_file_gci(sl_save_store store, const char* name, sl_card_dir_entry* entry, sonar::Vector<uint8_t>& gci_out) {
    sl_save save;
    sl_result r;
    {
        OsTokenReleaseGuard guard;
        r = sl_save_load(store, name, &save, nullptr);
    }
    if (r != SL_OK) {
        SL_WARN(log_module, "%s: the save is damaged", name);
        return false;
    }
    sl_save_section section;
    if (sl_save_find_section(save, gci_section, &section) != SL_OK || !section.data ||
        section.size < SL_CARD_GCI_HEADER_SIZE) {
        SL_WARN(log_module, "%s: not a card file", name);
        sl_save_release(save);
        return false;
    }
    bool ok = false;
    if (section.version == gci_raw_section_version) {
        if (sl_card_gci_read(section.data, section.size, entry) != SL_CARD_OK) {
            SL_WARN(log_module, "%s: not a card file", name);
        } else if (!gci_out.resize(section.size)) {
            SL_WARN(log_module, "%s: out of memory", name);
        } else {
            std::memcpy(gci_out.data(), section.data, section.size);
            ok = true;
        }
    } else if (section.version == gci_codec_section_version) {
        sl_card_dir_entry_decode(section.data, entry);
        const size_t raw_size = size_t{entry->block_count} * SL_CARD_BLOCK_SIZE;
        const sl_memcard_storage_codec codec = get_codec();
        if (sl_card_dir_entry_is_free(entry) || entry->block_count == 0 || !codec.decode) {
            SL_WARN(log_module, "%s: not a decodable card file", name);
        } else if (!gci_out.resize(SL_CARD_GCI_HEADER_SIZE + raw_size)) {
            SL_WARN(log_module, "%s: out of memory", name);
        } else {
            std::memcpy(gci_out.data(), section.data, SL_CARD_GCI_HEADER_SIZE);
            const auto* stored = static_cast<const uint8_t*>(section.data) + SL_CARD_GCI_HEADER_SIZE;
            const size_t stored_size = section.size - SL_CARD_GCI_HEADER_SIZE;
            if (codec.decode(codec.user, entry, stored, stored_size, gci_out.data() + SL_CARD_GCI_HEADER_SIZE,
                             raw_size) != 0) {
                ok = true;
            } else {
                SL_WARN(log_module, "%s: storage decode failed", name);
                gci_out.clear();
            }
        }
    } else {
        SL_WARN(log_module, "%s: unsupported card file version %u", name, static_cast<unsigned>(section.version));
    }
    sl_save_release(save);
    return ok;
}

} // namespace sonar::card
