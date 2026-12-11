// SPDX-License-Identifier: GPL-3.0-or-later
// Self-contained standard LZ4 block encoder and decoder for format v2 compressed package entries.
#pragma once

#include <cstddef>
#include <cstdint>

namespace sonar::fs::package {

// Upper bound on the compressed size of `input_size` bytes in the standard LZ4 block format.
constexpr size_t lz4_compress_bound(size_t input_size) { return input_size + input_size / 255 + 16; }

// Compresses `src_size` bytes from `src` into `dst` (of capacity `dst_capacity`) using standard LZ4 block encoding.
// Returns the compressed byte count, or 0 if the compressed stream would not fit in `dst_capacity`.
size_t lz4_compress_block(const uint8_t* src, size_t src_size, uint8_t* dst, size_t dst_capacity);

// Compresses the concatenation of `[p0, p0 + l0)` and `[p1, p1 + l1)` into a single standard LZ4 block without
// allocating a temporary joined input buffer. Returns the compressed byte count, or 0 if it does not fit.
size_t lz4_compress_block_two_parts(const uint8_t* p0, size_t l0, const uint8_t* p1, size_t l1, uint8_t* dst,
                                    size_t dst_capacity);

// Decompresses `src_size` bytes of a standard LZ4 block from `src` into `dst`, expecting exactly `expected_size`
// output bytes. Returns true only if the entire input is consumed cleanly and produces exactly `expected_size` bytes.
bool lz4_decompress_block(const uint8_t* src, size_t src_size, uint8_t* dst, size_t expected_size);

// Decompresses up to `want_size` leading bytes from a standard LZ4 block (which may be a truncated prefix of a larger
// compressed block). Returns the number of output bytes decoded (up to `want_size`).
size_t lz4_decompress_prefix(const uint8_t* src, size_t src_size, uint8_t* dst, size_t want_size);

} // namespace sonar::fs::package
