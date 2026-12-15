// SPDX-License-Identifier: GPL-3.0-or-later
// GameCube disc images (disc.h). The layout is the disc's own: Dolphin's Source/Core/DiscIO (VolumeGC.cpp,
// FileSystemGCWii.cpp, DiscUtils.cpp; GPL-2.0-or-later) reads the same fields, and the container magic numbers are
// those its Blob readers check.
#include <sonar/fmt/disc/disc.h>

#include <sonar/alloc.h>
#include <sonar/endian.h>
#include <sonar/base/sized.h>

#include <cstring>
#include <new>

namespace {

constexpr size_t boot_size = 0x440;
constexpr uint64_t bi2_offset = 0x440;
constexpr uint64_t bi2_size = 0x2000;
constexpr uint64_t apploader_offset = 0x2440;
constexpr size_t apploader_header_size = 0x20;
constexpr size_t dol_header_size = 0x100;
constexpr size_t entry_size = 12;
constexpr uint32_t gc_magic = 0xc2339f3du; // at 0x1c

// Whether [offset, offset + size) lies within total bytes.
bool within(uint64_t offset, uint64_t size, uint64_t total) { return offset <= total && size <= total - offset; }

bool read_source(const sl_disc_source& source, uint64_t offset, void* buffer, size_t size) {
    return size == 0 || source.read(source.user, offset, buffer, size) != 0;
}

char fold(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Whether name equals the length bytes of component without regard to ASCII case.
bool same_name(const char* name, const char* component, size_t length) {
    for (size_t i = 0; i < length; ++i)
        if (name[i] == '\0' || fold(name[i]) != fold(component[i]))
            return false;
    return name[length] == '\0';
}

} // namespace

// The system areas sl_disc_system names, SL_DISC_BOOT to SL_DISC_FST.
constexpr uint32_t system_count = 5;

struct sl_disc {
    sl_disc_source source;
    sl_disc_info info;
    sl_disc_range system[system_count];
    unsigned char* table; // the FST's bytes, then a uint32_t parent per entry
    size_t table_bytes;
    size_t fst_size;
    const char* names;
    size_t names_size;
    const uint32_t* parents;

    const unsigned char* raw(uint32_t index) const { return table + size_t{index} * entry_size; }
    bool is_directory(uint32_t index) const { return raw(index)[0] != 0; }
    uint32_t next(uint32_t index) const { return is_directory(index) ? sl_load_be32(raw(index) + 8) : index + 1; }
    const char* name(uint32_t index) const {
        return index == 0 ? "" : names + (sl_load_be32(raw(index)) & 0x00ffffffu);
    }
};

namespace {

// Checks the table's structure and file ranges, and records each entry's directory. Directories nest: each lies
// inside the one before it whose range holds it, and its parent field names that one.
sl_disc_result check_table(sl_disc& disc, uint32_t* parents) {
    const uint32_t count = disc.info.entry_count;
    constexpr uint32_t max_depth = 256;
    uint32_t stack[max_depth];
    uint32_t depth = 0;
    stack[depth++] = 0;
    parents[0] = 0;
    for (uint32_t i = 1; i < count; ++i) {
        while (disc.next(stack[depth - 1]) <= i)
            --depth; // the root's range holds every entry, so it is never popped
        const uint32_t holder = stack[depth - 1];
        parents[i] = holder;
        const unsigned char* raw = disc.raw(i);
        if (raw[0] > 1)
            return SL_DISC_BAD_TABLE;
        const uint32_t name_offset = sl_load_be32(raw) & 0x00ffffffu;
        if (name_offset >= disc.names_size ||
            !std::memchr(disc.names + name_offset, '\0', disc.names_size - name_offset))
            return SL_DISC_BAD_TABLE;
        const uint32_t a = sl_load_be32(raw + 4), b = sl_load_be32(raw + 8);
        if (raw[0] == 1) {
            if (a != holder || b <= i || b > disc.next(holder) || depth == max_depth)
                return SL_DISC_BAD_TABLE;
            stack[depth++] = i;
        } else if (!within(a, b, disc.source.size)) {
            return SL_DISC_TRUNCATED;
        }
    }
    return SL_DISC_OK;
}

// The end of a DOL's last section: seven text sections, then eleven data sections.
uint64_t dol_size(const unsigned char* header) {
    uint64_t end = dol_header_size;
    for (size_t i = 0; i < 18; ++i) {
        const uint64_t offset = sl_load_be32(header + 4 * i);
        const uint64_t size = sl_load_be32(header + 0x90 + 4 * i);
        if (size != 0 && offset + size > end)
            end = offset + size;
    }
    return end;
}

} // namespace

extern "C" {

sl_disc_result sl_disc_identify(const sl_disc_source* source, sl_disc_format* format) {
    sl_disc_source scratch;
    if (!source || !(source = SL_SIZED_READ(sl_disc_source, source, &scratch)) || !source->read || !format)
        return SL_DISC_INVALID_ARGUMENT;
    unsigned char head[32] = {};
    const size_t size = source->size < sizeof head ? static_cast<size_t>(source->size) : sizeof head;
    if (!read_source(*source, 0, head, size))
        return SL_DISC_READ_FAILED;
    struct Magic {
        size_t offset;
        unsigned char bytes[4];
        sl_disc_format format;
    };
    static constexpr Magic magics[] = {
        {0x1c, {0xc2, 0x33, 0x9f, 0x3d}, SL_DISC_FORMAT_GCM}, {0x18, {0x5d, 0x1c, 0x9e, 0xa3}, SL_DISC_FORMAT_WII},
        {0, {'R', 'V', 'Z', 0x01}, SL_DISC_FORMAT_RVZ},       {0, {'W', 'I', 'A', 0x01}, SL_DISC_FORMAT_WIA},
        {0, {0x01, 0xc0, 0x0b, 0xb1}, SL_DISC_FORMAT_GCZ},    {0, {'C', 'I', 'S', 'O'}, SL_DISC_FORMAT_CISO},
        {0, {'W', 'B', 'F', 'S'}, SL_DISC_FORMAT_WBFS},       {0, {0xae, 0x0f, 0x38, 0xa2}, SL_DISC_FORMAT_TGC},
    };
    *format = SL_DISC_FORMAT_UNKNOWN;
    for (const Magic& magic : magics) {
        if (magic.offset + 4 <= size && std::memcmp(head + magic.offset, magic.bytes, 4) == 0) {
            *format = magic.format;
            return SL_DISC_OK;
        }
    }
    return SL_DISC_NOT_A_DISC;
}

sl_disc_result sl_disc_open(const sl_disc_source* source, sl_disc** out) {
    if (!out)
        return SL_DISC_INVALID_ARGUMENT;
    *out = nullptr;
    sl_disc_source scratch;
    if (source && !(source = SL_SIZED_READ(sl_disc_source, source, &scratch)))
        return SL_DISC_INVALID_ARGUMENT;
    sl_disc_format format = SL_DISC_FORMAT_UNKNOWN;
    const sl_disc_result identified = sl_disc_identify(source, &format);
    if (identified != SL_DISC_OK)
        return identified;
    if (format != SL_DISC_FORMAT_GCM)
        return SL_DISC_UNSUPPORTED;
    if (source->size < apploader_offset + apploader_header_size)
        return SL_DISC_TRUNCATED;

    unsigned char boot[boot_size];
    unsigned char apploader[apploader_header_size];
    if (!read_source(*source, 0, boot, sizeof boot) ||
        !read_source(*source, apploader_offset, apploader, sizeof apploader))
        return SL_DISC_READ_FAILED;
    if (sl_load_be32(boot + 0x1c) != gc_magic)
        return SL_DISC_NOT_A_DISC;

    sl_disc_info info = {};
    sl_disc_range system[system_count] = {};
    std::memcpy(info.id, boot, 6);
    info.disc_number = boot[6];
    info.revision = boot[7];
    info.audio_streaming = boot[8];
    info.stream_buffer_size = boot[9];
    std::memcpy(info.name, boot + 0x20, 0x3e0);
    system[SL_DISC_BOOT] = {0, boot_size};
    system[SL_DISC_BI2] = {bi2_offset, bi2_size};
    system[SL_DISC_APPLOADER] = {apploader_offset, uint64_t{apploader_header_size} + sl_load_be32(apploader + 0x14) +
                                                       sl_load_be32(apploader + 0x18)};
    const uint64_t dol_offset = sl_load_be32(boot + 0x420);
    const uint64_t fst_offset = sl_load_be32(boot + 0x424);
    const uint64_t fst_size = sl_load_be32(boot + 0x428);
    if (!within(system[SL_DISC_APPLOADER].offset, system[SL_DISC_APPLOADER].size, source->size) ||
        !within(dol_offset, dol_header_size, source->size) || !within(fst_offset, fst_size, source->size))
        return SL_DISC_TRUNCATED;
    unsigned char dol[dol_header_size];
    if (!read_source(*source, dol_offset, dol, sizeof dol))
        return SL_DISC_READ_FAILED;
    system[SL_DISC_DOL] = {dol_offset, dol_size(dol)};
    system[SL_DISC_FST] = {fst_offset, fst_size};
    if (!within(dol_offset, system[SL_DISC_DOL].size, source->size))
        return SL_DISC_TRUNCATED;

    // The root holds the entry count; the names follow the entries.
    if (fst_size < entry_size)
        return SL_DISC_BAD_TABLE;
    unsigned char root[entry_size];
    if (!read_source(*source, fst_offset, root, sizeof root))
        return SL_DISC_READ_FAILED;
    const uint64_t count = sl_load_be32(root + 8);
    if (root[0] != 1 || count == 0 || count > fst_size / entry_size)
        return SL_DISC_BAD_TABLE;
    info.entry_count = static_cast<uint32_t>(count);

    // The parents follow the table's bytes, from the next multiple of 4.
    const size_t parents_at = (static_cast<size_t>(fst_size) + 3) & ~size_t{3};
    const size_t table_bytes = parents_at + static_cast<size_t>(count) * sizeof(uint32_t);
    auto* table = static_cast<unsigned char*>(sl_mem_alloc(table_bytes, alignof(uint32_t)));
    void* memory = sl_mem_alloc(sizeof(sl_disc), alignof(sl_disc));
    if (!table || !memory) {
        sl_mem_free(table, table_bytes, alignof(uint32_t));
        sl_mem_free(memory, sizeof(sl_disc), alignof(sl_disc));
        return SL_DISC_OUT_OF_MEMORY;
    }
    auto* disc = new (memory) sl_disc{};
    disc->source = *source;
    disc->info = info;
    std::memcpy(disc->system, system, sizeof system);
    disc->table = table;
    disc->table_bytes = table_bytes;
    disc->fst_size = static_cast<size_t>(fst_size);
    disc->names = reinterpret_cast<const char*>(table + count * entry_size);
    disc->names_size = static_cast<size_t>(fst_size - count * entry_size);
    auto* parents = reinterpret_cast<uint32_t*>(table + parents_at);
    disc->parents = parents;
    const sl_disc_result result =
        read_source(*source, fst_offset, table, disc->fst_size) ? check_table(*disc, parents) : SL_DISC_READ_FAILED;
    if (result != SL_DISC_OK) {
        sl_disc_close(disc);
        return result;
    }
    *out = disc;
    return SL_DISC_OK;
}

void sl_disc_close(sl_disc* disc) {
    if (!disc)
        return;
    sl_mem_free(disc->table, disc->table_bytes, alignof(uint32_t));
    disc->~sl_disc();
    sl_mem_free(disc, sizeof(sl_disc), alignof(sl_disc));
}

const sl_disc_info* sl_disc_get_info(const sl_disc* disc) { return disc ? &disc->info : nullptr; }

sl_disc_result sl_disc_get_system(const sl_disc* disc, sl_disc_system area, sl_disc_range* range) {
    if (!disc || !range)
        return SL_DISC_INVALID_ARGUMENT;
    if (static_cast<uint32_t>(area) >= system_count)
        return SL_DISC_NOT_FOUND;
    *range = disc->system[area];
    return SL_DISC_OK;
}

const char* sl_disc_system_name(sl_disc_system area) {
    switch (area) {
    case SL_DISC_BOOT: return "boot.bin";
    case SL_DISC_BI2: return "bi2.bin";
    case SL_DISC_APPLOADER: return "apploader.img";
    case SL_DISC_DOL: return "main.dol";
    case SL_DISC_FST: return "fst.bin";
    }
    return nullptr;
}

sl_disc_result sl_disc_entry_get(const sl_disc* disc, uint32_t index, sl_disc_entry* entry) {
    if (!disc || !entry || index >= disc->info.entry_count)
        return SL_DISC_INVALID_ARGUMENT;
    const unsigned char* raw = disc->raw(index);
    *entry = {};
    entry->name = disc->name(index);
    entry->parent = disc->parents[index];
    if (disc->is_directory(index)) {
        entry->is_directory = 1;
        entry->next = sl_load_be32(raw + 8);
    } else {
        entry->offset = sl_load_be32(raw + 4);
        entry->size = sl_load_be32(raw + 8);
    }
    return SL_DISC_OK;
}

sl_disc_result sl_disc_find(const sl_disc* disc, const char* path, uint32_t* index) {
    if (!disc || !path || !index)
        return SL_DISC_INVALID_ARGUMENT;
    uint32_t at = 0;
    for (const char* p = path; *p != '\0';) {
        if (*p == '/') {
            ++p;
            continue;
        }
        const char* end = p;
        while (*end != '\0' && *end != '/')
            ++end;
        const size_t length = static_cast<size_t>(end - p);
        if (!disc->is_directory(at))
            return SL_DISC_NOT_FOUND; // a file has no entries inside
        if (length == 1 && p[0] == '.') {
            // the same directory
        } else if (length == 2 && p[0] == '.' && p[1] == '.') {
            at = disc->parents[at];
        } else {
            uint32_t child = at + 1;
            const uint32_t stop = disc->next(at);
            while (child < stop && !same_name(disc->name(child), p, length))
                child = disc->next(child);
            if (child >= stop)
                return SL_DISC_NOT_FOUND;
            at = child;
        }
        p = end;
    }
    *index = at;
    return SL_DISC_OK;
}

sl_disc_result sl_disc_system_from_path(const char* path, sl_disc_system* area) {
    if (!path || !area)
        return SL_DISC_INVALID_ARGUMENT;
    // The path resolved as sl_disc_find resolves it, keeping only its first two names, which a system area's are.
    const char* names[2] = {};
    size_t lengths[2] = {};
    size_t depth = 0;
    for (const char* p = path; *p != '\0';) {
        if (*p == '/') {
            ++p;
            continue;
        }
        const char* end = p;
        while (*end != '\0' && *end != '/')
            ++end;
        const size_t length = static_cast<size_t>(end - p);
        if (length == 2 && p[0] == '.' && p[1] == '.') {
            if (depth > 0)
                --depth;
        } else if (length != 1 || p[0] != '.') {
            if (depth < 2) {
                names[depth] = p;
                lengths[depth] = length;
            }
            ++depth;
        }
        p = end;
    }
    if (depth != 2 || !same_name("sys", names[0], lengths[0]))
        return SL_DISC_NOT_FOUND;
    for (uint32_t i = 0; i < system_count; ++i) {
        const sl_disc_system candidate = static_cast<sl_disc_system>(i);
        if (same_name(sl_disc_system_name(candidate), names[1], lengths[1])) {
            *area = candidate;
            return SL_DISC_OK;
        }
    }
    return SL_DISC_NOT_FOUND;
}

sl_disc_result sl_disc_locate(const sl_disc* disc, const char* path, sl_disc_range* range) {
    if (!disc || !path || !range)
        return SL_DISC_INVALID_ARGUMENT;
    sl_disc_system area = SL_DISC_BOOT;
    if (sl_disc_system_from_path(path, &area) == SL_DISC_OK)
        return sl_disc_get_system(disc, area, range);
    uint32_t index = 0;
    const sl_disc_result result = sl_disc_find(disc, path, &index);
    if (result != SL_DISC_OK)
        return result;
    if (disc->is_directory(index))
        return SL_DISC_NOT_FOUND;
    const unsigned char* raw = disc->raw(index);
    *range = {sl_load_be32(raw + 4), sl_load_be32(raw + 8)};
    return SL_DISC_OK;
}

sl_disc_result sl_disc_entry_path(const sl_disc* disc, uint32_t index, char* buffer, size_t capacity, size_t* length) {
    if (!disc || index >= disc->info.entry_count || (!buffer && capacity != 0))
        return SL_DISC_INVALID_ARGUMENT;
    size_t total = 0;
    for (uint32_t at = index; at != 0; at = disc->parents[at])
        total += std::strlen(disc->name(at)) + (disc->parents[at] != 0 ? 1 : 0);
    if (length)
        *length = total;
    if (total >= capacity)
        return SL_DISC_INVALID_ARGUMENT;
    buffer[total] = '\0';
    size_t end = total;
    for (uint32_t at = index; at != 0; at = disc->parents[at]) {
        const char* name = disc->name(at);
        const size_t n = std::strlen(name);
        end -= n;
        std::memcpy(buffer + end, name, n);
        if (disc->parents[at] != 0)
            buffer[--end] = '/';
    }
    return SL_DISC_OK;
}

sl_disc_result sl_disc_read_file(const sl_disc* disc, uint32_t index, uint64_t offset, void* buffer, size_t size,
                                 size_t* bytes_read) {
    if (bytes_read)
        *bytes_read = 0;
    if (!disc || index >= disc->info.entry_count || disc->is_directory(index) || (!buffer && size != 0))
        return SL_DISC_INVALID_ARGUMENT;
    const uint64_t start = sl_load_be32(disc->raw(index) + 4);
    const uint64_t file_size = sl_load_be32(disc->raw(index) + 8);
    if (offset >= file_size)
        return SL_DISC_OK;
    const size_t take = file_size - offset < size ? static_cast<size_t>(file_size - offset) : size;
    if (!read_source(disc->source, start + offset, buffer, take))
        return SL_DISC_READ_FAILED;
    if (bytes_read)
        *bytes_read = take;
    return SL_DISC_OK;
}

sl_disc_result sl_disc_read(const sl_disc* disc, uint64_t offset, void* buffer, size_t size) {
    if (!disc || (!buffer && size != 0) || !within(offset, size, disc->source.size))
        return SL_DISC_INVALID_ARGUMENT;
    return read_source(disc->source, offset, buffer, size) ? SL_DISC_OK : SL_DISC_READ_FAILED;
}

const char* sl_disc_result_string(sl_disc_result result) {
    switch (result) {
    case SL_DISC_OK: return "ok";
    case SL_DISC_NOT_A_DISC: return "not a disc image";
    case SL_DISC_UNSUPPORTED: return "a Wii image or a compressed or container format, which is not read yet";
    case SL_DISC_TRUNCATED: return "the image ends before a range its header or file table names";
    case SL_DISC_BAD_TABLE: return "the file system table is malformed";
    case SL_DISC_NOT_FOUND: return "no such file or directory";
    case SL_DISC_READ_FAILED: return "reading the image failed";
    case SL_DISC_OUT_OF_MEMORY: return "out of memory";
    case SL_DISC_INVALID_ARGUMENT: return "invalid argument";
    }
    return "unknown result";
}

} // extern "C"
