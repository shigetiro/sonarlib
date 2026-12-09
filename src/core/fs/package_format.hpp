// SPDX-License-Identifier: GPL-3.0-or-later
// sonarlib's package: the native data a port's importer writes (sonar/import.h) and fs mounts (SL_MOUNT_PACKAGE).
// Every integer is little-endian. All offsets are from the start of the file.
//
// Header, 128 bytes at offset 0:
//     0  u8[8]    magic "SLPACK\x1A\n" (53 4C 50 41 43 4B 1A 0A)
//     8  u16      format version, 1 (uncompressed) or 2 (optional per-entry seekable LZ4 blocks)
//    10  u16      header size, 128
//    12  u32      flags, 0
//    16  u8       pointer size (bytes 16 to 18 are the ABI of the importer's build, which laid out the converted
//                 structures)
//    17  u8       long size
//    18  u8       byte order, 1 (little-endian)
//    19  u8       0
//    20  u32      importer version
//    24  u32      entry count
//    28  u32      entry size, 48
//    32  u64      file size: the file is exactly this long
//    40  u64      names offset
//    48  u64      names size
//    56  u64      provenance offset
//    64  u64      provenance size
//    72  u64      tables hash: XXH3-64, seed 0, of the entry table, names and provenance
//    80  char[32] importer id, 1 to 31 characters of a-z, 0-9, '_', '-' and '.', NUL-padded
//   112  u64      reserved, 0
//   120  u64      header hash: XXH3-64, seed 0, of bytes 0 to 119
// Bytes 0 to 11 and 120 to 127 keep their meaning in every format version, so a reader checks the header hash and
// then refuses a newer format version (SL_ERROR_VERSION_MISMATCH) instead of calling the file damaged.
//
// Entry table at offset 128: one 48-byte entry per file, in byte-wise order of the paths.
//     0  u64  name offset
//     8  u32  name length, without the NUL
//    12  u32  flags: 0 (uncompressed), or 1 in format v2 (seekable LZ4 blocks)
//    16  u64  data offset
//    24  u64  data size (uncompressed size)
//    32  u64  data hash: XXH3-64, seed 0, of the entry's uncompressed bytes
//    40  u64  stored size: 0 when flags == 0, or compressed byte count when flags == 1 (format v2)
//
// Names follow the table: each path NUL-terminated, in table order. A path is normalized as fs normalizes a path
// inside a mount (fs.h, Virtual paths), and no two paths are equal under ASCII case folding, nor is one equal so to
// a directory of another. The provenance follows the names: UTF-8 lines of tab-separated fields, each ending in a
// newline. The first is "source", the disc's ID, its disc number (0 for the first disc) and its revision; then for
// each path the importer left out (sl_import_leave), in byte-wise order of the paths, "left", the path, "pending",
// "unused" or "deferred", and the reason; then for each entry in table order "entry", its path, its recipe and the
// recipe's version, followed by one "input" line per input: the disc path as found, the offset, the size and the SHA-1
// of the bytes in hex. Numbers are decimal. A left path is no entry's, nor equal under ASCII case folding to one or to
// a directory of one.
//
// Data follows the provenance, in table order. Each entry's data starts at the first multiple of 32 at or after the
// end of the one before it (the first after the provenance's end); the gaps are zero bytes, and the file ends where
// the last entry's data ends, or where the provenance ends when there are no entries.
#pragma once

#include "fs/host_io.hpp"

#include <sonar/base/config.h>
#include <sonar/base/vector.hpp>

namespace sonar::fs::package {

inline constexpr uint8_t magic[8] = {0x53, 0x4C, 0x50, 0x41, 0x43, 0x4B, 0x1A, 0x0A};
inline constexpr uint16_t format_version = 1;
inline constexpr uint16_t format_version_compressed = 2;
inline constexpr uint16_t format_version_max = 2;
inline constexpr uint32_t entry_flag_lz4_blocks = 1u;
inline constexpr uint32_t default_lz4_block_size = 64u * 1024u;
inline constexpr uint32_t min_lz4_block_size = 4u * 1024u;
inline constexpr uint32_t max_lz4_block_size = 1024u * 1024u;
inline constexpr size_t header_size = 128;
inline constexpr size_t entry_size = 48;
inline constexpr size_t importer_field_size = 32;
inline constexpr uint64_t data_alignment = 32;

// The ABI of this build: the one it writes and the one it mounts.
inline constexpr uint8_t abi_pointer_size = sizeof(void*);
inline constexpr uint8_t abi_long_size = sizeof(long);
inline constexpr uint8_t abi_byte_order = 1;

constexpr uint64_t align_data(uint64_t value) { return (value + data_alignment - 1) & ~(data_alignment - 1); }

// 1 to 31 characters of a-z, 0-9, '_', '-' and '.'.
bool valid_importer_id(const char* id);
// A path inside a mount as parse_virtual_path leaves it, the root excepted: nonempty, at most SL_FS_PATH_SIZE - 1
// bytes, components separated by single '/', none of them "." or "..", and no '\', ':' or control characters.
bool normalized_path(const char* path, size_t size);
// Byte-wise order, with ASCII case folded when `fold` is set.
int compare_paths(const char* a, size_t a_size, const char* b, size_t b_size, bool fold);

struct Header {
    uint8_t pointer_size;
    uint8_t long_size;
    uint8_t byte_order;
    uint32_t importer_version;
    uint32_t entry_count;
    uint64_t file_size;
    uint64_t names_offset;
    uint64_t names_size;
    uint64_t provenance_offset;
    uint64_t provenance_size;
    uint64_t tables_hash;
    char importer[importer_field_size]; // NUL-terminated
    uint16_t version = format_version;
};

struct Entry {
    uint64_t name_offset;
    uint32_t name_size;
    uint64_t data_offset;
    uint64_t data_size;
    uint64_t data_hash;
    uint32_t flags = 0;
    uint64_t stored_size = 0; // 0 when flags == 0; compressed byte count when flags == entry_flag_lz4_blocks
};

// Seek table for a format v2 LZ4-block compressed entry.
struct BlockTable {
    uint32_t block_size = 0;
    Vector<uint32_t> offsets; // block_count + 1 byte offsets relative to entry.data_offset
};

// Writes a header, its hash included. The importer id must be valid.
void store_header(const Header& header, uint8_t out[header_size]);
void store_entry(const Entry& entry, uint8_t out[entry_size]);

// A checked package's index.
struct Index {
    Header header{};
    // The entry table, the names and the provenance (or its "left" prefix on console targets), as the file holds them.
    ByteBuffer tables;
    struct File {
        const char* path; // into tables
#if defined(SL_PLATFORM_CONSOLE)
        uint32_t data_offset;
        uint32_t data_size;
        uint32_t stored_size; // on-disk byte count (equals data_size when flags == 0)
        uint16_t path_size;
        uint16_t flags;
#else
        size_t path_size;
        uint64_t data_offset;
        uint64_t data_size;
        uint64_t data_hash;
        uint32_t flags;
        uint64_t stored_size; // on-disk byte count (equals data_size when flags == 0)
#endif
    };
    Vector<File> files;
    // Indices into files, in the folded order of their paths.
    Vector<uint32_t> folded;
    const char* provenance = nullptr; // into tables, provenance_loaded_size bytes, not NUL-terminated
    size_t provenance_loaded_size = 0;
};

// Reads and checks everything of a package but its data hashes: SL_ERROR_IO when it is damaged, and
// SL_ERROR_VERSION_MISMATCH when it has a newer format version, another ABI than this build's (when `check_abi` is
// true), or another importer id or version than `importer` and `importer_version`. A NULL importer compares neither.
// On a failure, `*failure` names it, when failure is not NULL.
sl_result read_index(const HostFile& file, const char* importer, uint32_t importer_version, Index& out,
                     const char** failure = nullptr, bool check_abi = true);
// Reads and validates the block seek table of an entry with `entry_flag_lz4_blocks`.
sl_result read_block_table(const HostFile& file, const Index::File& entry, BlockTable& out);
// Reads and decompresses block `block_index` of a compressed entry into `dst` (at least `table.block_size` bytes).
sl_result read_block(const HostFile& file, const Index::File& entry, const BlockTable& table, uint32_t block_index,
                     ByteBuffer& scratch, uint8_t* dst, size_t* raw_size_out);
// Checks a file's data against its hash: SL_ERROR_IO when it differs or cannot be read.
sl_result check_data(const HostFile& file, const Index::File& entry);

} // namespace sonar::fs::package
