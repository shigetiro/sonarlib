// SPDX-License-Identifier: GPL-3.0-or-later
// sonarlib's save container: the bytes of one save file ("<name>.slsave", save.h). Every integer is
// little-endian. All offsets are from the start of the file.
//
// Header, 64 bytes at offset 0:
//     0  u8[8]  magic "SLSAVE\x1A\n" (53 4C 53 41 56 45 1A 0A)
//     8  u16    format version, 1
//    10  u16    header size, 64
//    12  u32    section count, 1 to 1026 (SL_SAVE_MAX_SECTIONS plus the reserved sections)
//    16  u32    table entry size, 96
//    20  u32    flags, 0; a reader rejects bits it does not know
//    24  u64    file size: the file is exactly this long
//    32  u64    sequence: 1 for a save's first write, one more for each later write
//    40  u64    table hash: XXH3-64, seed 0, of the section table
//    48  u64    reserved, 0
//    56  u64    header hash: XXH3-64, seed 0, of bytes 0 to 55
// Bytes 0 to 11 and 56 to 63 keep their meaning in every format version, so a reader checks the header hash and
// then refuses a newer format version (SL_ERROR_VERSION_MISMATCH) instead of calling the file damaged.
//
// Section table at offset 64: one 96-byte entry per section, in file order.
//     0  char[64] id, 1 to 63 characters of a-z, 0-9, '_', '-' and '.', NUL-padded; no two entries share an id
//    64  u32      section version
//    68  u32      flags, 0
//    72  u64      offset of the data
//    80  u64      size of the data
//    88  u64      data hash: XXH3-64, seed 0, of the section's bytes
//
// Section data follows the table. Each section starts at the first multiple of 16 at or after the end of the one
// before it (the first at or after the table's end); the gaps are zero bytes, and the file ends where the last
// section's data ends. Section data is therefore 16-byte aligned in the file and in a 16-byte aligned copy of it.
//
// Reserved sections, written by sonarlib and never shown as game sections:
//   "sonar.meta", version 1, always the first section: the save's metadata (sl_save_metadata).
//         0  u64  play time in milliseconds
//         8  i64  saved-at time, Unix milliseconds
//        16  u32  image width
//        20  u32  image height
//        24  u32  mod count
//        28  u32  reserved, 0
//        32       strings, each a u32 byte length, the bytes (no NUL among them) and a NUL: the port id, the build,
//                 then one per mod. The strings end the section.
//   "sonar.image", version 1: the save manager's image, width * height * 4 bytes of RGBA8, rows top first.
//         Present exactly when width and height are both nonzero.
//
// A file is good when every check above holds. Anything else, a bad hash included, makes it damaged
// (SL_ERROR_IO), and loading moves on to the next backup.
#pragma once

#include "fs/path.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/save.h>

namespace sonar::fs::save {

inline constexpr uint8_t magic[8] = {0x53, 0x4C, 0x53, 0x41, 0x56, 0x45, 0x1A, 0x0A};
inline constexpr uint16_t format_version = 1;
inline constexpr size_t header_size = 64;
inline constexpr size_t entry_size = 96;
inline constexpr size_t id_field_size = 64;
inline constexpr uint32_t max_sections = SL_SAVE_MAX_SECTIONS + 2;
inline constexpr char meta_id[] = "sonar.meta";
inline constexpr char image_id[] = "sonar.image";
inline constexpr char reserved_prefix[] = "sonar.";

// 1 to SL_SAVE_NAME_MAX_LEN characters of a-z, 0-9, '_' and '-'.
bool valid_save_name(const char* name);
// 1 to SL_SAVE_SECTION_MAX_LEN characters of a-z, 0-9, '_', '-' and '.'.
bool valid_section_id(const char* id);
bool reserved_section_id(const char* id);

// Builds the container for a write. SL_ERROR_INVALID_ARGUMENT for bad sections or metadata (reserved or
// duplicate ids, too many sections, a missing data pointer).
sl_result encode(const sl_save_write_desc& desc, uint64_t sequence, ByteBuffer& out);
// Builds only the container prefix (header + section table + aligned metadata) for a single-section write without an
// image, hashing desc.sections[0].data in place so low-RAM console storage can stream prefix + section bytes directly.
sl_result encode_single_prefix(const sl_save_write_desc& desc, uint64_t sequence, ByteBuffer& prefix);

struct DecodedSection {
    const char* id; // into the decoded bytes
    uint32_t version;
    const uint8_t* data;
    size_t size;
};

struct Decoded {
    uint64_t sequence = 0;
    // Every section, the reserved ones included, in file order.
    Vector<DecodedSection> sections;
    // The metadata; strings and image point into the decoded bytes, mods into `mods`.
    sl_save_metadata metadata{};
    Vector<const char*> mods;
};

// Checks a container. Pointers in `out` point into `data`, which must outlive them. SL_ERROR_IO when damaged,
// SL_ERROR_VERSION_MISMATCH when written by a newer format, SL_ERROR_OUT_OF_MEMORY.
sl_result decode(const uint8_t* data, size_t size, Decoded& out);

} // namespace sonar::fs::save
