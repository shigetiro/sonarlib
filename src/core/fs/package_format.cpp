// SPDX-License-Identifier: GPL-3.0-or-later
#include "fs/package_format.hpp"

#include <sonar/endian.h>
#include <sonar/hash.h>

#include <algorithm>

namespace sonar::fs::package {
namespace {

constexpr size_t hashed_header_size = 120;

// Reads exactly `size` bytes at `offset`.
bool read_exact(const HostFile& file, uint64_t offset, void* buffer, size_t size) {
    size_t read = 0;
    return file.read_at(offset, buffer, size, &read) == SL_OK && read == size;
}

// Fails with `result`, naming the failure.
sl_result fail(const char** failure, const char* what, sl_result result = SL_ERROR_IO) {
    if (failure)
        *failure = what;
    return result;
}

// Whether `prefix` followed by '/' starts `path`, under folding.
bool folded_parent(const char* prefix, size_t prefix_size, const char* path, size_t path_size) {
    return path_size > prefix_size && path[prefix_size] == '/' && equal_folded(prefix, prefix_size, path, prefix_size);
}

sl_result check_header(const uint8_t* data, uint64_t file_size, const char* importer, uint32_t importer_version,
                       Header& out, const char** failure) {
    if (std::memcmp(data, magic, sizeof magic) != 0)
        return fail(failure, "not a package: bad magic");
    if (sl_load_le64(data + hashed_header_size) != sl_hash_xxh3(data, hashed_header_size, 0))
        return fail(failure, "header hash differs");
    if (sl_load_le16(data + 8) > format_version)
        return fail(failure, "newer format version", SL_ERROR_VERSION_MISMATCH);
    // The importer id is NUL-terminated inside its field and zero after the terminator.
    const char* id = reinterpret_cast<const char*>(data + 80);
    const void* nul = std::memchr(id, 0, importer_field_size);
    if (!nul)
        return fail(failure, "importer id not terminated");
    for (size_t i = static_cast<size_t>(static_cast<const char*>(nul) - id); i < importer_field_size; ++i) {
        if (id[i] != 0)
            return fail(failure, "importer id not zero-padded");
    }
    if (sl_load_le16(data + 8) != format_version || sl_load_le16(data + 10) != header_size ||
        sl_load_le32(data + 12) != 0 || data[19] != 0 || sl_load_le32(data + 28) != entry_size ||
        sl_load_le64(data + 112) != 0)
        return fail(failure, "bad header field");
    if (!valid_importer_id(id))
        return fail(failure, "bad importer id");
    out.pointer_size = data[16];
    out.long_size = data[17];
    out.byte_order = data[18];
    out.importer_version = sl_load_le32(data + 20);
    out.entry_count = sl_load_le32(data + 24);
    out.file_size = sl_load_le64(data + 32);
    out.names_offset = sl_load_le64(data + 40);
    out.names_size = sl_load_le64(data + 48);
    out.provenance_offset = sl_load_le64(data + 56);
    out.provenance_size = sl_load_le64(data + 64);
    out.tables_hash = sl_load_le64(data + 72);
    std::memcpy(out.importer, id, importer_field_size);
    if (out.pointer_size != abi_pointer_size || out.long_size != abi_long_size || out.byte_order != abi_byte_order)
        return fail(failure, "another ABI than this build's", SL_ERROR_VERSION_MISMATCH);
    if (importer && (std::strcmp(out.importer, importer) != 0 || out.importer_version != importer_version))
        return fail(failure, "another importer id or version", SL_ERROR_VERSION_MISMATCH);

    // The table, the names and the provenance follow each other, inside the file.
    if (out.file_size != file_size)
        return fail(failure, "file size differs from the header's");
    const uint64_t table_end = header_size + uint64_t{entry_size} * out.entry_count;
    if (table_end > file_size || out.names_offset != table_end || out.names_size > file_size - table_end)
        return fail(failure, "entry table or names past the file");
    const uint64_t names_end = out.names_offset + out.names_size;
    if (out.provenance_offset != names_end || out.provenance_size > file_size - names_end)
        return fail(failure, "provenance past the file");
    return SL_OK;
}

// Checks the entries against each other, the names and the file, reading the gaps between their data.
sl_result check_entries(const HostFile& file, Index& out, const char** failure) {
    const Header& h = out.header;
    const uint8_t* tables = out.tables.data();
    const char* names = reinterpret_cast<const char*>(tables) + (h.names_offset - header_size);
    uint64_t name_at = 0;
    uint64_t end = h.provenance_offset + h.provenance_size;
    if (!out.files.reserve(h.entry_count) || !out.folded.reserve(h.entry_count))
        return fail(failure, "out of memory", SL_ERROR_OUT_OF_MEMORY);
    uint8_t gap[data_alignment];
    for (uint32_t i = 0; i < h.entry_count; ++i) {
        const uint8_t* entry = tables + size_t{i} * entry_size;
        const uint64_t name_offset = sl_load_le64(entry);
        const uint32_t name_size = sl_load_le32(entry + 8);
        // Each name follows the one before it, NUL-terminated.
        if (name_offset != h.names_offset + name_at || name_size >= h.names_size - name_at ||
            names[name_at + name_size] != '\0')
            return fail(failure, "entry name out of place");
        if (sl_load_le32(entry + 12) != 0 || sl_load_le64(entry + 40) != 0)
            return fail(failure, "entry flags or reserved field not zero");
        const char* path = names + name_at;
        if (!normalized_path(path, name_size) || std::memchr(path, 0, name_size) != nullptr)
            return fail(failure, "entry path not normalized");
        if (i > 0) {
            const Index::File& before = out.files[i - 1];
            if (compare_paths(before.path, before.path_size, path, name_size, false) >= 0)
                return fail(failure, "entries out of order");
        }
        name_at += uint64_t{name_size} + 1;

        const uint64_t offset = sl_load_le64(entry + 16);
        const uint64_t size = sl_load_le64(entry + 24);
        if (offset != align_data(end) || offset > h.file_size || size > h.file_size - offset)
            return fail(failure, "entry data out of place");
        const size_t gap_size = static_cast<size_t>(offset - end);
        if (!read_exact(file, end, gap, gap_size))
            return fail(failure, "read failed");
        for (size_t j = 0; j < gap_size; ++j) {
            if (gap[j] != 0)
                return fail(failure, "padding not zero");
        }
        (void)out.files.push_back(Index::File{path, name_size, offset, size, sl_load_le64(entry + 32)}); // reserved
        (void)out.folded.push_back(i);
        end = offset + size;
    }
    if (name_at != h.names_size)
        return fail(failure, "names size differs from the entries'");
    if (end != h.file_size)
        return fail(failure, "file does not end at the last entry's data");

    // No two paths are equal under folding, and none is a directory of another. In folded order the paths inside a
    // directory follow each other, from the first not below "<directory>/".
    const Index::File* files = out.files.data();
    std::sort(out.folded.begin(), out.folded.end(), [&](uint32_t a, uint32_t b) {
        return compare_paths(files[a].path, files[a].path_size, files[b].path, files[b].path_size, true) < 0;
    });
    char probe[SL_FS_PATH_SIZE + 1];
    for (size_t i = 0; i < out.folded.size(); ++i) {
        const Index::File& f = files[out.folded[i]];
        if (i > 0) {
            const Index::File& before = files[out.folded[i - 1]];
            if (compare_paths(before.path, before.path_size, f.path, f.path_size, true) == 0)
                return fail(failure, "entry paths equal under case folding");
        }
        std::memcpy(probe, f.path, f.path_size);
        probe[f.path_size] = '/';
        const size_t probe_size = f.path_size + 1;
        const uint32_t* inside =
            std::lower_bound(out.folded.begin(), out.folded.end(), probe, [&](uint32_t a, const char* p) {
                return compare_paths(files[a].path, files[a].path_size, p, probe_size, true) < 0;
            });
        if (inside != out.folded.end() &&
            folded_parent(f.path, f.path_size, files[*inside].path, files[*inside].path_size))
            return fail(failure, "entry path under another entry's path");
    }
    return SL_OK;
}

} // namespace

bool valid_importer_id(const char* id) {
    if (!id)
        return false;
    size_t size = 0;
    for (; id[size] != '\0'; ++size) {
        const char c = id[size];
        if (size == importer_field_size - 1 ||
            !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return false;
    }
    return size > 0;
}

bool normalized_path(const char* path, size_t size) {
    if (size == 0 || size >= SL_FS_PATH_SIZE)
        return false;
    size_t start = 0;
    for (size_t i = 0; i <= size; ++i) {
        if (i < size && path[i] != '/') {
            const auto c = static_cast<unsigned char>(path[i]);
            if (c < 0x20 || c == 0x7f || c == ':' || c == '\\')
                return false;
            continue;
        }
        const size_t length = i - start;
        if (length == 0 || (length == 1 && path[start] == '.') ||
            (length == 2 && path[start] == '.' && path[start + 1] == '.'))
            return false;
        start = i + 1;
    }
    return true;
}

int compare_paths(const char* a, size_t a_size, const char* b, size_t b_size, bool fold) {
    const size_t n = a_size < b_size ? a_size : b_size;
    for (size_t i = 0; i < n; ++i) {
        const auto ca = static_cast<unsigned char>(fold ? fold_ascii(a[i]) : a[i]);
        const auto cb = static_cast<unsigned char>(fold ? fold_ascii(b[i]) : b[i]);
        if (ca != cb)
            return ca < cb ? -1 : 1;
    }
    return a_size == b_size ? 0 : (a_size < b_size ? -1 : 1);
}

void store_header(const Header& header, uint8_t out[header_size]) {
    std::memset(out, 0, header_size);
    std::memcpy(out, magic, sizeof magic);
    sl_store_le16(out + 8, format_version);
    sl_store_le16(out + 10, static_cast<uint16_t>(header_size));
    out[16] = header.pointer_size;
    out[17] = header.long_size;
    out[18] = header.byte_order;
    sl_store_le32(out + 20, header.importer_version);
    sl_store_le32(out + 24, header.entry_count);
    sl_store_le32(out + 28, static_cast<uint32_t>(entry_size));
    sl_store_le64(out + 32, header.file_size);
    sl_store_le64(out + 40, header.names_offset);
    sl_store_le64(out + 48, header.names_size);
    sl_store_le64(out + 56, header.provenance_offset);
    sl_store_le64(out + 64, header.provenance_size);
    sl_store_le64(out + 72, header.tables_hash);
    std::memcpy(out + 80, header.importer, std::strlen(header.importer));
    sl_store_le64(out + hashed_header_size, sl_hash_xxh3(out, hashed_header_size, 0));
}

void store_entry(const Entry& entry, uint8_t out[entry_size]) {
    std::memset(out, 0, entry_size);
    sl_store_le64(out, entry.name_offset);
    sl_store_le32(out + 8, entry.name_size);
    sl_store_le64(out + 16, entry.data_offset);
    sl_store_le64(out + 24, entry.data_size);
    sl_store_le64(out + 32, entry.data_hash);
}

sl_result read_index(const HostFile& file, const char* importer, uint32_t importer_version, Index& out,
                     const char** failure) {
    out.files.clear();
    out.folded.clear();
    out.tables.clear();
    out.provenance = nullptr;
    uint64_t size = 0;
    if (file.size(&size) != SL_OK)
        return fail(failure, "read failed");
    uint8_t header[header_size];
    if (size < header_size)
        return fail(failure, "not a package: shorter than a header");
    if (!read_exact(file, 0, header, header_size))
        return fail(failure, "read failed");
    sl_result result = check_header(header, size, importer, importer_version, out.header, failure);
    if (result != SL_OK)
        return result;
    const uint64_t tables_size = out.header.provenance_offset + out.header.provenance_size - header_size;
    if (tables_size > SIZE_MAX || !out.tables.resize(static_cast<size_t>(tables_size)))
        return fail(failure, "out of memory", SL_ERROR_OUT_OF_MEMORY);
    if (!read_exact(file, header_size, out.tables.data(), out.tables.size()))
        return fail(failure, "read failed");
    if (sl_hash_xxh3(out.tables.data(), out.tables.size(), 0) != out.header.tables_hash)
        return fail(failure, "tables hash differs");
    out.provenance = reinterpret_cast<const char*>(out.tables.data()) + (out.header.provenance_offset - header_size);
    result = check_entries(file, out, failure);
    if (result != SL_OK) {
        out.files.clear();
        out.folded.clear();
    }
    return result;
}

sl_result check_data(const HostFile& file, const Index::File& entry) {
    sl_hash_state state;
    sl_hash_reset(&state, 0);
    uint8_t buffer[16 * 1024];
    for (uint64_t at = 0; at < entry.data_size;) {
        const uint64_t left = entry.data_size - at;
        const size_t take = left < sizeof buffer ? static_cast<size_t>(left) : sizeof buffer;
        if (!read_exact(file, entry.data_offset + at, buffer, take))
            return SL_ERROR_IO;
        sl_hash_update(&state, buffer, take);
        at += take;
    }
    return sl_hash_digest(&state) == entry.data_hash ? SL_OK : SL_ERROR_IO;
}

} // namespace sonar::fs::package
