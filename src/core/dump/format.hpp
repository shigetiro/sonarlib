// SPDX-License-Identifier: GPL-3.0-or-later
// The state-dump and symbol-manifest file layouts. Both are little-endian, as every supported host is, with
// 8-byte-aligned fields; readers reject other versions and skip chunk types they do not know.
//
// Dump (.sldump):
//   header       dump_header_size bytes, offsets below
//   chunks       each: u32 type, u32 reserved, u64 payload size, the payload, zero padding to 8 bytes
//     image      u64 link address, u64 size, the bytes: one range of the image's writable data
//     arena      u64 base (run-time address), u64 size, u64 stored, u32 kind, u32 heap count, u8 tail, 7 reserved,
//                char name[32], then per heap: u64 offset, u64 size, u64 used, u64 high water, char name[32];
//                then the first `stored` bytes. The rest of the arena, size - stored bytes, all equal `tail`.
//     stack      u64 lowest address, u64 anchor (run-time addresses), u32 os thread id, u32 reserved, char name[32]:
//                one game thread's stack, from its lowest address as the host gives it up to the anchor os took
//                before the thread's game code. The bytes are not stored.
//
// Manifest (.slsym):
//   header       manifest_header_size bytes, offsets below
//   ranges       u64 link address, u64 size: the image's writable ranges, to check a dump against
//   symbols      u64 link address, u64 size, u32 name, u32 display name, u32 file, u8 kind, u8 flags, u16 reserved;
//                strings are offsets into the string table, 0 meaning empty
//   strings      NUL-terminated
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::dump {

inline constexpr char dump_magic[8] = {'S', 'L', 'D', 'U', 'M', 'P', 0, 0};
inline constexpr uint32_t dump_version = 1;
inline constexpr size_t dump_header_size = 96;
inline constexpr size_t dump_off_version = 8;
inline constexpr size_t dump_off_header_size = 12;
inline constexpr size_t dump_off_tick = 16;
inline constexpr size_t dump_off_load_bias = 24;
inline constexpr size_t dump_off_image_start = 32;
inline constexpr size_t dump_off_image_end = 40;
inline constexpr size_t dump_off_flags = 48;
inline constexpr size_t dump_off_pointer_size = 52;
inline constexpr size_t dump_off_build_id_size = 53;
inline constexpr size_t dump_off_chunk_count = 56;
inline constexpr size_t dump_off_build_id = 64;
inline constexpr uint32_t dump_flag_boundary = 0x1; // written at a tick boundary, before the tick's work

inline constexpr uint32_t chunk_image = 1;
inline constexpr uint32_t chunk_arena = 2;
inline constexpr uint32_t chunk_stack = 3;
inline constexpr size_t chunk_header_size = 16;
inline constexpr size_t image_chunk_head = 16;
inline constexpr size_t arena_chunk_head = 72;
inline constexpr size_t heap_record_size = 64;
inline constexpr size_t stack_chunk_size = 56;
inline constexpr size_t record_name_size = 32;

inline constexpr char manifest_magic[8] = {'S', 'L', 'S', 'Y', 'M', 'S', 0, 0};
inline constexpr uint32_t manifest_version = 1;
inline constexpr size_t manifest_header_size = 96;
inline constexpr size_t manifest_off_version = 8;
inline constexpr size_t manifest_off_header_size = 12;
inline constexpr size_t manifest_off_symbol_count = 16;
inline constexpr size_t manifest_off_range_count = 20;
inline constexpr size_t manifest_off_strings_size = 24;
inline constexpr size_t manifest_off_pointer_size = 28;
inline constexpr size_t manifest_off_build_id_size = 29;
inline constexpr size_t manifest_off_format = 30;
inline constexpr size_t manifest_off_image_start = 32;
inline constexpr size_t manifest_off_image_end = 40;
inline constexpr size_t manifest_off_build_id = 48;
inline constexpr size_t manifest_range_size = 16;
inline constexpr size_t manifest_symbol_size = 32;

inline constexpr size_t max_build_id = 32;
inline constexpr size_t max_writable_ranges = 16;

inline constexpr size_t pad8(size_t n) { return (n + 7) & ~size_t{7}; }

} // namespace sonar::dump
