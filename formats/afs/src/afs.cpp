// SPDX-License-Identifier: GPL-3.0-or-later
#include "sonar/fmt/afs/afs.h"

#include <sonar/base/sized.h>

#include <cstring>

namespace {

constexpr uint64_t kHeader = 8;      // "AFS\0" and the count
constexpr uint64_t kPair = 8;        // an offset and a size
constexpr uint64_t kTimeOffset = 32; // a name record's time, after its name
constexpr uint64_t kSizeOffset = 44; // its size, after the time
static_assert(kSizeOffset + 4 == SL_AFS_NAME_RECORD, "a name record is its name, its time and its size");

uint32_t le32(const uint8_t* p) {
    return uint32_t{p[0]} | uint32_t{p[1]} << 8 | uint32_t{p[2]} << 16 | uint32_t{p[3]} << 24;
}

uint16_t le16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }

void put32(uint8_t* p, uint32_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
    p[2] = static_cast<uint8_t>(v >> 16);
    p[3] = static_cast<uint8_t>(v >> 24);
}

void put16(uint8_t* p, uint16_t v) {
    p[0] = static_cast<uint8_t>(v);
    p[1] = static_cast<uint8_t>(v >> 8);
}

uint64_t sector_up(uint64_t v) { return (v + SL_AFS_SECTOR - 1) / SL_AFS_SECTOR * SL_AFS_SECTOR; }

// The table's end: the header, the members' pairs and, with a name table, its pair, wherever it goes.
uint64_t table_end(uint64_t count, bool names) { return kHeader + kPair * count + (names ? kPair : 0); }

// Where each part of a written archive goes.
struct Plan {
    uint64_t data_start = 0;
    bool names = false;        // whether it has a name table
    uint64_t names_pair = 0;   // where the name table's offset and size go, with one
    uint64_t names_offset = 0; // the name table's, with one
    uint64_t end = 0;          // the archive's size, a sector's multiple
};

sl_afs_result plan(const sl_afs_layout* layout, const sl_afs_entry* entries, uint32_t count, Plan& out) {
    sl_afs_layout scratch;
    if (!layout || !(layout = SL_SIZED_READ(sl_afs_layout, layout, &scratch)) || (count && !entries))
        return SL_AFS_INVALID_ARGUMENT;
    // An archive with no members has no first member to keep the name table's pair before.
    if (layout->names > SL_AFS_NAMES_BEFORE_MEMBERS || (layout->names == SL_AFS_NAMES_BEFORE_MEMBERS && !count))
        return SL_AFS_INVALID_ARGUMENT;
    const bool names = layout->names != SL_AFS_NAMES_NONE;
    const uint64_t table = table_end(count, names);
    Plan p;
    p.data_start = layout->data_start ? layout->data_start : sector_up(table);
    if (p.data_start % SL_AFS_SECTOR != 0 || p.data_start < table)
        return SL_AFS_INVALID_ARGUMENT;
    p.names = names;
    p.names_pair = layout->names == SL_AFS_NAMES_BEFORE_MEMBERS ? p.data_start - kPair : table_end(count, false);
    uint64_t at = p.data_start;
    for (uint32_t i = 0; i < count; ++i) {
        const sl_afs_entry& e = entries[i];
        if ((!e.data && e.size) || (names && !e.name))
            return SL_AFS_INVALID_ARGUMENT;
        // The offset and the size are 32-bit words, and the next member's offset is this one's end at a sector.
        if (uint64_t{e.size} > UINT32_MAX || at + e.size > UINT32_MAX)
            return SL_AFS_TOO_LARGE;
        at = sector_up(at + e.size);
    }
    if (names) {
        p.names_offset = at;
        at += uint64_t{SL_AFS_NAME_RECORD} * count;
        if (at > UINT32_MAX)
            return SL_AFS_TOO_LARGE;
    }
    p.end = sector_up(at);
    if (p.end != static_cast<size_t>(p.end))
        return SL_AFS_TOO_LARGE;
    out = p;
    return SL_AFS_OK;
}

} // namespace

extern "C" {

sl_afs_result sl_afs_read(const void* data, size_t size, sl_afs_archive* archive) {
    if ((!data && size) || !archive || !SL_SIZED_CHECK(sl_afs_archive, archive))
        return SL_AFS_INVALID_ARGUMENT;
    const auto* b = static_cast<const uint8_t*>(data);
    if (size < 4 || std::memcmp(b, "AFS", 4) != 0)
        return SL_AFS_NOT_AFS;
    if (size < kHeader)
        return SL_AFS_TRUNCATED;
    sl_afs_archive a{};
    a.count = le32(b + 4);
    const uint64_t table = table_end(a.count, false);
    if (table > size)
        return SL_AFS_TRUNCATED;
    a.packed = 1;
    uint64_t next = 0; // where a packed archive's next member starts
    for (uint32_t i = 0; i < a.count; ++i) {
        const uint32_t offset = le32(b + kHeader + kPair * i);
        const uint32_t member = le32(b + kHeader + kPair * i + 4);
        if (uint64_t{offset} + member > size)
            return SL_AFS_TRUNCATED;
        if (offset < table)
            return SL_AFS_BAD_TABLE;
        if (i == 0) {
            a.data_start = offset;
            a.packed = offset % SL_AFS_SECTOR == 0;
        } else if (offset != next) {
            a.packed = 0;
        }
        next = sector_up(uint64_t{offset} + member);
    }
    // The name table's pair follows the members', when the table has room for it before the first member; when
    // those words are zero, it may be in the last 8 bytes before the first member instead.
    const auto nonzero_pair = [b](uint64_t at) { return le32(b + at) || le32(b + at + 4); };
    const uint64_t room = a.count ? a.data_start : size;
    uint64_t pair = 0;
    if (table + kPair <= room && nonzero_pair(table)) {
        a.names = SL_AFS_NAMES_AFTER_TABLE;
        pair = table;
    } else if (a.count && a.data_start >= table + kPair && nonzero_pair(a.data_start - kPair)) {
        a.names = SL_AFS_NAMES_BEFORE_MEMBERS;
        pair = a.data_start - kPair;
    }
    if (a.names != SL_AFS_NAMES_NONE) {
        const uint32_t offset = le32(b + pair);
        const uint32_t names = le32(b + pair + 4);
        if (offset < pair + kPair || names != uint64_t{SL_AFS_NAME_RECORD} * a.count)
            return SL_AFS_BAD_TABLE;
        if (uint64_t{offset} + names > size)
            return SL_AFS_TRUNCATED;
        a.names_offset = offset;
        a.names_size = names;
    }
    SL_SIZED_WRITE(sl_afs_archive, archive, a);
    return SL_AFS_OK;
}

sl_afs_result sl_afs_get_member(const void* data, const sl_afs_archive* archive, uint32_t index,
                                sl_afs_member* member) {
    sl_afs_archive scratch;
    if (!data || !archive || !(archive = SL_SIZED_READ(sl_afs_archive, archive, &scratch)) || !member ||
        index >= archive->count)
        return SL_AFS_INVALID_ARGUMENT;
    const uint8_t* pair = static_cast<const uint8_t*>(data) + kHeader + kPair * index;
    member->offset = le32(pair);
    member->size = le32(pair + 4);
    return SL_AFS_OK;
}

sl_afs_result sl_afs_get_name(const void* data, const sl_afs_archive* archive, uint32_t index, sl_afs_name* name) {
    sl_afs_archive scratch;
    if (!data || !archive || !(archive = SL_SIZED_READ(sl_afs_archive, archive, &scratch)) || !name ||
        index >= archive->count)
        return SL_AFS_INVALID_ARGUMENT;
    if (archive->names_size == 0)
        return SL_AFS_NO_NAMES;
    const uint8_t* record =
        static_cast<const uint8_t*>(data) + archive->names_offset + uint64_t{SL_AFS_NAME_RECORD} * index;
    sl_afs_name n{};
    std::memcpy(n.name, record, SL_AFS_NAME_SIZE);
    for (int i = 0; i < 6; ++i)
        n.time[i] = le16(record + kTimeOffset + 2 * i);
    n.size = le32(record + kSizeOffset);
    *name = n;
    return SL_AFS_OK;
}

sl_afs_result sl_afs_write_size(const sl_afs_layout* layout, const sl_afs_entry* entries, uint32_t count,
                                size_t* size) {
    if (!size)
        return SL_AFS_INVALID_ARGUMENT;
    Plan p;
    const sl_afs_result r = plan(layout, entries, count, p);
    if (r != SL_AFS_OK)
        return r;
    *size = static_cast<size_t>(p.end);
    return SL_AFS_OK;
}

sl_afs_result sl_afs_write(const sl_afs_layout* layout, const sl_afs_entry* entries, uint32_t count, void* out,
                           size_t capacity, size_t* written) {
    if ((!out && capacity) || !written)
        return SL_AFS_INVALID_ARGUMENT;
    Plan p;
    const sl_afs_result r = plan(layout, entries, count, p);
    if (r != SL_AFS_OK)
        return r;
    if (p.end > capacity)
        return SL_AFS_BUFFER_TOO_SMALL;
    auto* b = static_cast<uint8_t*>(out);
    std::memset(b, 0, static_cast<size_t>(p.end));
    std::memcpy(b, "AFS", 4);
    put32(b + 4, count);
    uint64_t at = p.data_start;
    for (uint32_t i = 0; i < count; ++i) {
        const sl_afs_entry& e = entries[i];
        put32(b + kHeader + kPair * i, static_cast<uint32_t>(at));
        put32(b + kHeader + kPair * i + 4, static_cast<uint32_t>(e.size));
        if (e.size)
            std::memcpy(b + at, e.data, e.size);
        at = sector_up(at + e.size);
    }
    if (p.names) {
        put32(b + p.names_pair, static_cast<uint32_t>(p.names_offset));
        put32(b + p.names_pair + 4, SL_AFS_NAME_RECORD * count);
        for (uint32_t i = 0; i < count; ++i) {
            uint8_t* record = b + p.names_offset + uint64_t{SL_AFS_NAME_RECORD} * i;
            const sl_afs_name& n = *entries[i].name;
            const void* nul = std::memchr(n.name, 0, SL_AFS_NAME_SIZE);
            std::memcpy(record, n.name,
                        nul ? static_cast<size_t>(static_cast<const char*>(nul) - n.name) : SL_AFS_NAME_SIZE);
            for (int t = 0; t < 6; ++t)
                put16(record + kTimeOffset + 2 * t, n.time[t]);
            put32(record + kSizeOffset, static_cast<uint32_t>(entries[i].size));
        }
    }
    *written = static_cast<size_t>(p.end);
    return SL_AFS_OK;
}

const char* sl_afs_result_string(sl_afs_result result) {
    switch (result) {
    case SL_AFS_OK: return "ok";
    case SL_AFS_NOT_AFS: return "not an AFS archive";
    case SL_AFS_TRUNCATED: return "the table, a member or the name table runs past the archive's end";
    case SL_AFS_BAD_TABLE: return "the archive's table is malformed";
    case SL_AFS_NO_NAMES: return "the archive has no name table";
    case SL_AFS_BUFFER_TOO_SMALL: return "the archive does not fit in the buffer";
    case SL_AFS_TOO_LARGE: return "an offset or a size passes 32 bits";
    case SL_AFS_INVALID_ARGUMENT: return "invalid argument";
    }
    return "unknown result";
}

} // extern "C"
