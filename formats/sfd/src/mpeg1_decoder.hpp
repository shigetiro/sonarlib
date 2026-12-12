// SPDX-License-Identifier: GPL-3.0-or-later
// Self-contained ISO/IEC 11172-2 (MPEG-1 Video) & MPEG-1 Program Stream (PS/ES) decoder for CRI Sofdec (.sfd) files
// over sonarlib's VFS. Used on platforms without FFmpeg (e.g. Sega Dreamcast) and directly unit-tested on host.
#pragma once

#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fs.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sonar::sfd {

namespace detail {

struct VlcEntry {
    int16_t next;  // >= 0: jump to subtable offset; < 0: leaf (value = value)
    int16_t value; // decoded symbol
};

// Compact lookup helper: decode from MSB-first bit stream using a table of (code, bits, value).
struct VlcDef {
    uint16_t code;
    uint8_t bits;
    int16_t value;
};

// Standard MPEG-1 intra quantizer matrix (ISO/IEC 11172-2).
inline constexpr uint8_t kDefaultIntraQuant[64] = {
    8,  16, 19, 22, 26, 27, 29, 34, 16, 16, 22, 24, 27, 29, 34, 37, 19, 22, 26, 27, 29, 34,
    34, 38, 22, 22, 26, 27, 29, 34, 37, 40, 22, 26, 27, 29, 32, 35, 40, 48, 26, 27, 29, 32,
    35, 40, 48, 58, 26, 27, 29, 34, 38, 46, 56, 69, 27, 29, 35, 38, 46, 56, 69, 83,
};

inline constexpr uint8_t kDefaultNonIntraQuant[64] = {
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
    16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16, 16,
};

inline constexpr uint8_t kZigZag[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
    41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
    30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

inline constexpr float kFrameRates[16] = {
    29.97f, 23.976f, 24.0f,  25.0f,  29.97f, 30.0f,  50.0f,  59.94f,
    60.0f,  29.97f,  29.97f, 29.97f, 29.97f, 29.97f, 29.97f, 29.97f,
};

// Table B.1: macroblock_address_increment (34 = escape, 35 = stuffing).
inline constexpr VlcDef kMbAddrIncDefs[] = {
    {0x001, 1, 1},   {0x003, 3, 2},   {0x002, 3, 3},   {0x003, 4, 4},   {0x002, 4, 5},   {0x003, 5, 6},
    {0x002, 5, 7},   {0x007, 7, 8},   {0x006, 7, 9},   {0x00B, 8, 10},  {0x00A, 8, 11},  {0x009, 8, 12},
    {0x008, 8, 13},  {0x007, 8, 14},  {0x006, 8, 15},  {0x017, 10, 16}, {0x016, 10, 17}, {0x015, 10, 18},
    {0x014, 10, 19}, {0x013, 10, 20}, {0x012, 10, 21}, {0x023, 11, 22}, {0x022, 11, 23}, {0x021, 11, 24},
    {0x020, 11, 25}, {0x01F, 11, 26}, {0x01E, 11, 27}, {0x01D, 11, 28}, {0x01C, 11, 29}, {0x01B, 11, 30},
    {0x01A, 11, 31}, {0x019, 11, 32}, {0x018, 11, 33}, {0x008, 11, 34}, {0x00F, 11, 35},
};

// Macroblock type bitmask flags:
// bit 0: intra, bit 1: pattern (CBP), bit 2: motion_back, bit 3: motion_fwd, bit 4: quant
inline constexpr uint8_t kMbIntra = 1u << 0;
inline constexpr uint8_t kMbPattern = 1u << 1;
inline constexpr uint8_t kMbBack = 1u << 2;
inline constexpr uint8_t kMbFwd = 1u << 3;
inline constexpr uint8_t kMbQuant = 1u << 4;

// Table B.4: motion_code (signed value in [-16, 16]).
inline constexpr VlcDef kMotionCodeDefs[] = {
    {0x001, 1, 0},    {0x002, 3, 1},   {0x003, 3, -1},   {0x002, 4, 2},   {0x003, 4, -2},   {0x002, 5, 3},
    {0x003, 5, -3},   {0x006, 7, 4},   {0x007, 7, -4},   {0x00A, 8, 5},   {0x00B, 8, -5},   {0x008, 8, 6},
    {0x009, 8, -6},   {0x006, 8, 7},   {0x007, 8, -7},   {0x016, 10, 8},  {0x017, 10, -8},  {0x014, 10, 9},
    {0x015, 10, -9},  {0x012, 10, 10}, {0x013, 10, -10}, {0x022, 11, 11}, {0x023, 11, -11}, {0x020, 11, 12},
    {0x021, 11, -12}, {0x01E, 11, 13}, {0x01F, 11, -13}, {0x01C, 11, 14}, {0x01D, 11, -14}, {0x01A, 11, 15},
    {0x01B, 11, -15}, {0x018, 11, 16}, {0x019, 11, -16},
};

// Table B.9: coded_block_pattern (CBP, 1..63).
inline constexpr VlcDef kCbpDefs[] = {
    {0x07, 3, 60}, {0x0D, 4, 4},  {0x0C, 4, 8},  {0x0B, 4, 16}, {0x0A, 4, 32}, {0x13, 5, 12}, {0x12, 5, 48},
    {0x11, 5, 20}, {0x10, 5, 40}, {0x0F, 5, 28}, {0x0E, 5, 44}, {0x0D, 5, 52}, {0x0C, 5, 56}, {0x0B, 5, 1},
    {0x0A, 5, 61}, {0x09, 5, 2},  {0x08, 5, 62}, {0x0F, 6, 24}, {0x0E, 6, 36}, {0x0D, 6, 3},  {0x0C, 6, 63},
    {0x17, 7, 5},  {0x16, 7, 9},  {0x15, 7, 17}, {0x14, 7, 33}, {0x13, 7, 6},  {0x12, 7, 10}, {0x11, 7, 18},
    {0x10, 7, 34}, {0x1F, 8, 7},  {0x1E, 8, 11}, {0x1D, 8, 19}, {0x1C, 8, 35}, {0x1B, 8, 13}, {0x1A, 8, 49},
    {0x19, 8, 21}, {0x18, 8, 41}, {0x17, 8, 14}, {0x16, 8, 50}, {0x15, 8, 22}, {0x14, 8, 42}, {0x13, 8, 15},
    {0x12, 8, 51}, {0x11, 8, 23}, {0x10, 8, 43}, {0x0F, 8, 25}, {0x0E, 8, 37}, {0x0D, 8, 26}, {0x0C, 8, 38},
    {0x0B, 8, 29}, {0x0A, 8, 45}, {0x09, 8, 53}, {0x08, 8, 57}, {0x07, 8, 30}, {0x06, 8, 46}, {0x05, 8, 54},
    {0x04, 8, 58}, {0x07, 9, 31}, {0x06, 9, 47}, {0x05, 9, 55}, {0x04, 9, 59}, {0x03, 9, 27}, {0x02, 9, 39},
};

// Table B.14: MPEG-1 DCT coefficients (excluding sign bit, except EOB=0x7FFF and Escape=0x7FFE).
// Value encoding: (run << 8) | level (unsigned level, followed by 1 sign bit: 0=+, 1=-).
inline constexpr int16_t kDctEob = 0x7FFF;
inline constexpr int16_t kDctEsc = 0x7FFE;
inline constexpr VlcDef kDctCoeffDefs[] = {
    {0x0002, 2, kDctEob},      // 10 -> EOB (for non-first; first uses 1s -> (0,1))
    {0x0003, 2, (0 << 8) | 1}, // 11s -> run=0, level=1
    {0x0003, 3, (1 << 8) | 1}, // 011s -> (1,1)
    {0x0004, 4, (0 << 8) | 2}, // 0100s -> (0,2)
    {0x0005, 4, (2 << 8) | 1}, // 0101s -> (2,1)
    {0x0005, 5, (0 << 8) | 3}, // 00101s -> (0,3)
    {0x0007, 5, (3 << 8) | 1}, // 00111s -> (3,1)
    {0x0006, 5, (4 << 8) | 1}, // 00110s -> (4,1)
    {0x0006, 6, (1 << 8) | 2}, // 000110s -> (1,2)
    {0x0007, 6, (5 << 8) | 1}, // 000111s -> (5,1)
    {0x0005, 6, (6 << 8) | 1}, // 000101s -> (6,1)
    {0x0004, 6, (7 << 8) | 1}, // 000100s -> (7,1)
    {0x0006, 7, (0 << 8) | 4}, // 0000110s -> (0,4)
    {0x0004, 7, (2 << 8) | 2}, // 0000100s -> (2,2)
    {0x0007, 7, (8 << 8) | 1}, // 0000111s -> (8,1)
    {0x0005, 7, (9 << 8) | 1}, // 0000101s -> (9,1)
    {0x0001, 6, kDctEsc},      // 000001 -> Escape (no sign bit)
    {0x0026, 8, (0 << 8) | 5},   {0x0021, 8, (0 << 8) | 6},   {0x0025, 8, (1 << 8) | 3},   {0x0024, 8, (3 << 8) | 2},
    {0x0027, 8, (10 << 8) | 1},  {0x0023, 8, (11 << 8) | 1},  {0x0022, 8, (12 << 8) | 1},  {0x0020, 8, (13 << 8) | 1},
    {0x000A, 10, (0 << 8) | 7},  {0x000C, 10, (1 << 8) | 4},  {0x000B, 10, (2 << 8) | 3},  {0x000F, 10, (4 << 8) | 2},
    {0x0009, 10, (5 << 8) | 2},  {0x000E, 10, (14 << 8) | 1}, {0x000D, 10, (15 << 8) | 1}, {0x0008, 10, (16 << 8) | 1},
    {0x001D, 12, (0 << 8) | 8},  {0x0018, 12, (0 << 8) | 9},  {0x0013, 12, (0 << 8) | 10}, {0x0010, 12, (0 << 8) | 11},
    {0x001B, 12, (1 << 8) | 5},  {0x0014, 12, (2 << 8) | 4},  {0x001C, 12, (3 << 8) | 3},  {0x0012, 12, (4 << 8) | 3},
    {0x001E, 12, (6 << 8) | 2},  {0x0015, 12, (7 << 8) | 2},  {0x0011, 12, (8 << 8) | 2},  {0x001F, 12, (17 << 8) | 1},
    {0x001A, 12, (18 << 8) | 1}, {0x0019, 12, (19 << 8) | 1}, {0x0017, 12, (20 << 8) | 1}, {0x0016, 12, (21 << 8) | 1},
    {0x001A, 13, (0 << 8) | 12}, {0x0019, 13, (0 << 8) | 13}, {0x0018, 13, (0 << 8) | 14}, {0x0017, 13, (0 << 8) | 15},
    {0x0016, 13, (1 << 8) | 6},  {0x0015, 13, (1 << 8) | 7},  {0x0014, 13, (2 << 8) | 5},  {0x0013, 13, (3 << 8) | 4},
    {0x0012, 13, (5 << 8) | 3},  {0x0011, 13, (9 << 8) | 2},  {0x0010, 13, (10 << 8) | 2}, {0x001F, 13, (22 << 8) | 1},
    {0x001E, 13, (23 << 8) | 1}, {0x001D, 13, (24 << 8) | 1}, {0x001C, 13, (25 << 8) | 1}, {0x001B, 13, (26 << 8) | 1},
    {0x001F, 14, (0 << 8) | 16}, {0x001E, 14, (0 << 8) | 17}, {0x001D, 14, (0 << 8) | 18}, {0x001C, 14, (0 << 8) | 19},
    {0x001B, 14, (0 << 8) | 20}, {0x001A, 14, (0 << 8) | 21}, {0x0019, 14, (0 << 8) | 22}, {0x0018, 14, (0 << 8) | 23},
    {0x0017, 14, (0 << 8) | 24}, {0x0016, 14, (0 << 8) | 25}, {0x0015, 14, (0 << 8) | 26}, {0x0014, 14, (0 << 8) | 27},
    {0x0013, 14, (0 << 8) | 28}, {0x0012, 14, (0 << 8) | 29}, {0x0011, 14, (0 << 8) | 30}, {0x0010, 14, (0 << 8) | 31},
    {0x001F, 15, (1 << 8) | 8},  {0x001E, 15, (1 << 8) | 9},  {0x001D, 15, (1 << 8) | 10}, {0x001C, 15, (1 << 8) | 11},
    {0x001B, 15, (1 << 8) | 12}, {0x001A, 15, (1 << 8) | 13}, {0x0019, 15, (1 << 8) | 14}, {0x0018, 15, (0 << 8) | 32},
    {0x0017, 15, (0 << 8) | 33}, {0x0016, 15, (0 << 8) | 34}, {0x0015, 15, (0 << 8) | 35}, {0x0014, 15, (0 << 8) | 36},
    {0x0013, 15, (0 << 8) | 37}, {0x0012, 15, (0 << 8) | 38}, {0x0011, 15, (0 << 8) | 39}, {0x0010, 15, (0 << 8) | 40},
    {0x001F, 16, (27 << 8) | 1}, {0x001E, 16, (28 << 8) | 1}, {0x001D, 16, (29 << 8) | 1}, {0x001C, 16, (30 << 8) | 1},
    {0x001B, 16, (31 << 8) | 1}, {0x001A, 16, (11 << 8) | 2}, {0x0019, 16, (12 << 8) | 2}, {0x0018, 16, (13 << 8) | 2},
    {0x0017, 16, (14 << 8) | 2}, {0x0016, 16, (15 << 8) | 2}, {0x0015, 16, (16 << 8) | 2}, {0x0014, 16, (6 << 8) | 3},
    {0x0013, 16, (1 << 8) | 15}, {0x0012, 16, (1 << 8) | 16}, {0x0011, 16, (1 << 8) | 17}, {0x0010, 16, (1 << 8) | 18},
};

// Two-level fast VLC lookup table: 8-bit primary table + overflow subtables (O(1) decode).
struct FastVlc {
    static constexpr uint32_t kRootBits = 8;
    static constexpr uint32_t kRootSize = 1u << kRootBits;
    struct Entry {
        int16_t val; // symbol value when bits > 0; subtable index when bits < 0
        int8_t bits; // >0: consumed bits, 0: invalid, <0: subtable width = -bits
    };
    Entry root[kRootSize]{};
    Entry sub[512]{};
    uint32_t sub_used = 0;

    void init(const VlcDef* defs, size_t count) {
        std::memset(root, 0, sizeof root);
        std::memset(sub, 0, sizeof sub);
        sub_used = 0;
        // First find max remaining bits for each 8-bit prefix.
        uint8_t sub_bits[kRootSize]{};
        for (size_t i = 0; i < count; ++i) {
            if (defs[i].bits > kRootBits) {
                const uint32_t prefix = defs[i].code >> (defs[i].bits - kRootBits);
                const uint8_t rem = static_cast<uint8_t>(defs[i].bits - kRootBits);
                if (rem > sub_bits[prefix])
                    sub_bits[prefix] = rem;
            }
        }
        for (uint32_t p = 0; p < kRootSize; ++p) {
            if (sub_bits[p] > 0) {
                const uint32_t sz = 1u << sub_bits[p];
                if (sub_used + sz <= sizeof(sub) / sizeof(sub[0])) {
                    root[p].val = static_cast<int16_t>(sub_used);
                    root[p].bits = static_cast<int8_t>(-static_cast<int>(sub_bits[p]));
                    sub_used += sz;
                }
            }
        }
        for (size_t i = 0; i < count; ++i) {
            const uint32_t code = defs[i].code;
            const uint8_t bits = defs[i].bits;
            const int16_t val = defs[i].value;
            if (bits <= kRootBits) {
                const uint32_t shift = kRootBits - bits;
                const uint32_t base = code << shift;
                const uint32_t fill = 1u << shift;
                for (uint32_t k = 0; k < fill; ++k) {
                    root[base + k].val = val;
                    root[base + k].bits = static_cast<int8_t>(bits);
                }
            } else {
                const uint32_t prefix = code >> (bits - kRootBits);
                const int8_t sb = static_cast<int8_t>(-root[prefix].bits);
                if (sb <= 0)
                    continue;
                const uint32_t rem = bits - kRootBits;
                const uint32_t shift = static_cast<uint32_t>(sb) - rem;
                const uint32_t low = code & ((1u << rem) - 1u);
                const uint32_t base = static_cast<uint32_t>(root[prefix].val) + (low << shift);
                const uint32_t fill = 1u << shift;
                for (uint32_t k = 0; k < fill; ++k) {
                    sub[base + k].val = val;
                    sub[base + k].bits = static_cast<int8_t>(rem);
                }
            }
        }
    }
};

struct VlcTables {
    FastVlc mb_addr_inc;
    FastVlc motion_code;
    FastVlc cbp;
    FastVlc dct_coeff;
    bool ready = false;

    void ensure() {
        if (ready)
            return;
        mb_addr_inc.init(kMbAddrIncDefs, sizeof(kMbAddrIncDefs) / sizeof(kMbAddrIncDefs[0]));
        motion_code.init(kMotionCodeDefs, sizeof(kMotionCodeDefs) / sizeof(kMotionCodeDefs[0]));
        cbp.init(kCbpDefs, sizeof(kCbpDefs) / sizeof(kCbpDefs[0]));
        dct_coeff.init(kDctCoeffDefs, sizeof(kDctCoeffDefs) / sizeof(kDctCoeffDefs[0]));
        ready = true;
    }
};

inline VlcTables& vlc_tables() {
    static VlcTables t;
    t.ensure();
    return t;
}

inline uint8_t clamp_u8(int32_t v) {
    if (v < 0)
        return 0;
    if (v > 255)
        return 255;
    return static_cast<uint8_t>(v);
}

// Fast 1D-separable integer 8x8 IDCT (Chen-Wang butterfly, scaled by 2^11).
inline void idct_8x8(int32_t block[64]) {
    constexpr int32_t W1 = 2841; // 2048 * sqrt(2) * cos(1*pi/16)
    constexpr int32_t W2 = 2676; // 2048 * sqrt(2) * cos(2*pi/16)
    constexpr int32_t W3 = 2408; // 2048 * sqrt(2) * cos(3*pi/16)
    constexpr int32_t W5 = 1609; // 2048 * sqrt(2) * cos(5*pi/16)
    constexpr int32_t W6 = 1108; // 2048 * sqrt(2) * cos(6*pi/16)
    constexpr int32_t W7 = 565;  // 2048 * sqrt(2) * cos(7*pi/16)

    // Rows
    for (int r = 0; r < 8; ++r) {
        int32_t* const b = block + r * 8;
        const int32_t b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4], b5 = b[5], b6 = b[6], b7 = b[7];
        if ((b1 | b2 | b3 | b4 | b5 | b6 | b7) == 0) {
            const int32_t v = b[0] << 3;
            b[0] = b[1] = b[2] = b[3] = b[4] = b[5] = b[6] = b[7] = v;
            continue;
        }
        int32_t x0 = (b[0] << 11) + 128;
        int32_t x1 = b4 << 11;
        int32_t x2 = b6;
        int32_t x3 = b2;
        int32_t x4 = b1;
        int32_t x5 = b7;
        int32_t x6 = b5;
        int32_t x7 = b3;

        int32_t x8 = W7 * (x4 + x5);
        x4 = x8 + (W1 - W7) * x4;
        x5 = x8 - (W1 + W7) * x5;
        x8 = W3 * (x6 + x7);
        x6 = x8 - (W3 - W5) * x6;
        x7 = x8 - (W3 + W5) * x7;

        x8 = x0 + x1;
        x0 -= x1;
        x1 = W6 * (x3 + x2);
        x2 = x1 - (W2 + W6) * x2;
        x3 = x1 + (W2 - W6) * x3;
        x1 = x4 + x6;
        x4 -= x6;
        x6 = x5 + x7;
        x5 -= x7;

        x7 = x8 + x3;
        x8 -= x3;
        x3 = x0 + x2;
        x0 -= x2;
        x2 = (181 * (x4 + x5) + 128) >> 8;
        x4 = (181 * (x4 - x5) + 128) >> 8;

        b[0] = (x7 + x1) >> 8;
        b[1] = (x3 + x2) >> 8;
        b[2] = (x0 + x4) >> 8;
        b[3] = (x8 + x6) >> 8;
        b[4] = (x8 - x6) >> 8;
        b[5] = (x0 - x4) >> 8;
        b[6] = (x3 - x2) >> 8;
        b[7] = (x7 - x1) >> 8;
    }

    // Columns
    for (int c = 0; c < 8; ++c) {
        int32_t* const b = block + c;
        const int32_t b1 = b[8], b2 = b[16], b3 = b[24], b4 = b[32], b5 = b[40], b6 = b[48], b7 = b[56];
        if ((b1 | b2 | b3 | b4 | b5 | b6 | b7) == 0) {
            const int32_t v = (b[0] + 32) >> 6;
            b[0] = b[8] = b[16] = b[24] = b[32] = b[40] = b[48] = b[56] = v;
            continue;
        }
        int32_t x0 = (b[0] << 8) + 8192;
        int32_t x1 = b4 << 8;
        int32_t x2 = b6;
        int32_t x3 = b2;
        int32_t x4 = b1;
        int32_t x5 = b7;
        int32_t x6 = b5;
        int32_t x7 = b3;

        int32_t x8 = W7 * (x4 + x5) + 4;
        x4 = (x8 + (W1 - W7) * x4) >> 3;
        x5 = (x8 - (W1 + W7) * x5) >> 3;
        x8 = W3 * (x6 + x7) + 4;
        x6 = (x8 - (W3 - W5) * x6) >> 3;
        x7 = (x8 - (W3 + W5) * x7) >> 3;

        x8 = x0 + x1;
        x0 -= x1;
        x1 = W6 * (x3 + x2) + 4;
        x2 = (x1 - (W2 + W6) * x2) >> 3;
        x3 = (x1 + (W2 - W6) * x3) >> 3;
        x1 = x4 + x6;
        x4 -= x6;
        x6 = x5 + x7;
        x5 -= x7;

        x7 = x8 + x3;
        x8 -= x3;
        x3 = x0 + x2;
        x0 -= x2;
        x2 = (181 * (x4 + x5) + 128) >> 8;
        x4 = (181 * (x4 - x5) + 128) >> 8;

        b[0] = (x7 + x1) >> 14;
        b[8] = (x3 + x2) >> 14;
        b[16] = (x0 + x4) >> 14;
        b[24] = (x8 + x6) >> 14;
        b[32] = (x8 - x6) >> 14;
        b[40] = (x0 - x4) >> 14;
        b[48] = (x3 - x2) >> 14;
        b[56] = (x7 - x1) >> 14;
    }
}

struct PlaneFrame {
    sonar::Vector<uint8_t> y;
    sonar::Vector<uint8_t> cb;
    sonar::Vector<uint8_t> cr;
    bool valid = false;

    bool alloc(uint32_t mb_w, uint32_t mb_h) {
        const size_t y_sz = size_t{mb_w} * 16u * size_t{mb_h} * 16u;
        const size_t c_sz = size_t{mb_w} * 8u * size_t{mb_h} * 8u;
        if (y.size() == y_sz && cb.size() == c_sz && cr.size() == c_sz)
            return true;
        if (!y.resize(y_sz) || !cb.resize(c_sz) || !cr.resize(c_sz)) {
            clear();
            return false;
        }
        std::memset(y.data(), 16, y_sz);
        std::memset(cb.data(), 128, c_sz);
        std::memset(cr.data(), 128, c_sz);
        return true;
    }
    void clear() {
        y = sonar::Vector<uint8_t>{};
        cb = sonar::Vector<uint8_t>{};
        cr = sonar::Vector<uint8_t>{};
        valid = false;
    }
};

// Streaming MPEG-1 PS/ES byte source over VFS or raw memory buffer.
class EsBitReader {
  public:
    static constexpr size_t kRawBufSize = 32u * 1024u;
    static constexpr size_t kEsBufSize = 32u * 1024u;

    bool open_vfs(sl_file file, uint64_t size) {
        reset();
        file_ = file;
        file_size_ = size;
        mem_ = nullptr;
        mem_size_ = 0;
        if (!raw_.resize(kRawBufSize) || !es_.resize(kEsBufSize))
            return false;
        detect_container();
        return true;
    }

    bool open_memory(const uint8_t* data, size_t size) {
        reset();
        file_ = {0};
        file_size_ = 0;
        mem_ = data;
        mem_size_ = size;
        if (!raw_.resize(kRawBufSize) || !es_.resize(kEsBufSize))
            return false;
        detect_container();
        return true;
    }

    void reset() {
        file_ = {0};
        file_size_ = 0;
        file_pos_ = 0;
        mem_ = nullptr;
        mem_size_ = 0;
        mem_pos_ = 0;
        raw_pos_ = raw_len_ = 0;
        es_pos_ = es_len_ = 0;
        is_ps_ = false;
        pes_remain_ = 0;
        bit_buf_ = 0;
        bit_cnt_ = 0;
        eof_ = false;
    }

    bool eof() const { return eof_ && bit_cnt_ == 0 && es_pos_ >= es_len_; }

    inline void refill_bits() {
        while (bit_cnt_ <= 24) {
            if (es_pos_ >= es_len_) {
                if (!fill_es())
                    break;
            }
            bit_buf_ = (bit_buf_ << 8) | es_[es_pos_++];
            bit_cnt_ += 8;
        }
    }

    inline uint32_t peek_bits(uint32_t n) {
        if (bit_cnt_ < n)
            refill_bits();
        if (bit_cnt_ == 0)
            return 0;
        if (bit_cnt_ < n)
            return (bit_buf_ << (n - bit_cnt_)) & ((1u << n) - 1u);
        return (bit_buf_ >> (bit_cnt_ - n)) & ((1u << n) - 1u);
    }

    inline void skip_bits(uint32_t n) {
        if (bit_cnt_ < n)
            refill_bits();
        if (n >= bit_cnt_) {
            bit_buf_ = 0;
            bit_cnt_ = 0;
        } else {
            bit_cnt_ -= n;
        }
    }

    inline uint32_t read_bits(uint32_t n) {
        const uint32_t v = peek_bits(n);
        skip_bits(n);
        return v;
    }

    inline bool read_bit() { return read_bits(1) != 0; }

    inline void align_byte() {
        const uint32_t rem = bit_cnt_ & 7u;
        if (rem)
            bit_cnt_ -= rem;
    }

    inline int16_t decode_vlc(const FastVlc& tbl, bool& ok) {
        if (bit_cnt_ < 16)
            refill_bits();
        const uint32_t p8 = peek_bits(8);
        const FastVlc::Entry& e = tbl.root[p8];
        if (e.bits > 0) {
            skip_bits(static_cast<uint32_t>(e.bits));
            ok = true;
            return e.val;
        }
        if (e.bits < 0) {
            skip_bits(8);
            const uint32_t sb = static_cast<uint32_t>(-e.bits);
            const uint32_t idx = static_cast<uint32_t>(e.val) + peek_bits(sb);
            const FastVlc::Entry& se = tbl.sub[idx];
            if (se.bits > 0) {
                skip_bits(static_cast<uint32_t>(se.bits));
                ok = true;
                return se.val;
            }
        }
        ok = false;
        return 0;
    }

    // Scans forward to next 00 00 01 XX start code in the ES stream, returning XX (or -1 on EOF).
    int next_start_code() {
        align_byte();
        // Push unused aligned bytes in bit_buf_ back to es_pos_? Easier: read bytes directly through read_byte().
        int zeros = 0;
        for (;;) {
            const int b = read_aligned_byte();
            if (b < 0)
                return -1;
            if (b == 0) {
                ++zeros;
            } else if (b == 1 && zeros >= 2) {
                return read_aligned_byte();
            } else {
                zeros = 0;
            }
        }
    }

  private:
    int read_aligned_byte() {
        if (bit_cnt_ >= 8) {
            bit_cnt_ -= 8;
            return static_cast<int>((bit_buf_ >> bit_cnt_) & 0xFFu);
        }
        bit_cnt_ = 0;
        if (es_pos_ >= es_len_ && !fill_es())
            return -1;
        return es_[es_pos_++];
    }

    bool fill_raw() {
        raw_pos_ = 0;
        raw_len_ = 0;
        if (mem_) {
            if (mem_pos_ >= mem_size_)
                return false;
            const size_t take = std::min(raw_.size(), mem_size_ - mem_pos_);
            std::memcpy(raw_.data(), mem_ + mem_pos_, take);
            mem_pos_ += take;
            raw_len_ = take;
            return take > 0;
        }
        if (!file_.id || file_pos_ >= file_size_)
            return false;
        const size_t want = static_cast<size_t>(std::min<uint64_t>(raw_.size(), file_size_ - file_pos_));
        size_t got = 0;
        if (sl_fs_read(file_, file_pos_, raw_.data(), want, &got) != SL_OK || got == 0)
            return false;
        file_pos_ += got;
        raw_len_ = got;
        return true;
    }

    int raw_byte() {
        if (raw_pos_ >= raw_len_ && !fill_raw())
            return -1;
        return raw_[raw_pos_++];
    }

    bool raw_skip(size_t n) {
        while (n > 0) {
            if (raw_pos_ >= raw_len_ && !fill_raw())
                return false;
            const size_t take = std::min(n, raw_len_ - raw_pos_);
            raw_pos_ += take;
            n -= take;
        }
        return true;
    }

    void detect_container() {
        if (!fill_raw()) {
            eof_ = true;
            return;
        }
        if (raw_len_ >= 4 && raw_[0] == 0x00 && raw_[1] == 0x00 && raw_[2] == 0x01 && raw_[3] == 0xBA) {
            is_ps_ = true;
        }
    }

    bool fill_es() {
        es_pos_ = 0;
        es_len_ = 0;
        if (!is_ps_) {
            if (raw_pos_ >= raw_len_ && !fill_raw()) {
                eof_ = true;
                return false;
            }
            const size_t take = std::min(es_.size(), raw_len_ - raw_pos_);
            std::memcpy(es_.data(), raw_.data() + raw_pos_, take);
            raw_pos_ += take;
            es_len_ = take;
            return true;
        }
        // MPEG-1 Program Stream demux: extract video PES (0xE0..0xEF) payloads.
        while (es_len_ == 0) {
            if (pes_remain_ > 0) {
                if (raw_pos_ >= raw_len_ && !fill_raw()) {
                    eof_ = true;
                    return false;
                }
                const size_t take = std::min({es_.size(), pes_remain_, raw_len_ - raw_pos_});
                std::memcpy(es_.data(), raw_.data() + raw_pos_, take);
                raw_pos_ += take;
                pes_remain_ -= take;
                es_len_ = take;
                return true;
            }
            // Find next 00 00 01 XX pack/PES start code.
            int zeros = 0;
            int code = -1;
            for (;;) {
                const int b = raw_byte();
                if (b < 0) {
                    eof_ = true;
                    return false;
                }
                if (b == 0) {
                    ++zeros;
                } else if (b == 1 && zeros >= 2) {
                    code = raw_byte();
                    break;
                } else {
                    zeros = 0;
                }
            }
            if (code < 0) {
                eof_ = true;
                return false;
            }
            if (code == 0xBA) {
                // Pack header: MPEG-1 (01xxxxxx -> 8 more bytes) or MPEG-2 (0010xxxx -> 10 + stuffing)
                const int b0 = raw_byte();
                if (b0 < 0) {
                    eof_ = true;
                    return false;
                }
                if ((b0 & 0xC0) == 0x40) {
                    // MPEG-2 pack header
                    if (!raw_skip(8)) {
                        eof_ = true;
                        return false;
                    }
                    const int st = raw_byte();
                    if (st < 0 || !raw_skip(static_cast<size_t>(st & 7))) {
                        eof_ = true;
                        return false;
                    }
                } else {
                    // MPEG-1 pack header (7 remaining bytes)
                    if (!raw_skip(7)) {
                        eof_ = true;
                        return false;
                    }
                }
            } else if (code == 0xB9) {
                // Program end code
                eof_ = true;
                return false;
            } else if (code >= 0xBB) {
                const int hi = raw_byte();
                const int lo = raw_byte();
                if (hi < 0 || lo < 0) {
                    eof_ = true;
                    return false;
                }
                size_t pkt_len = (static_cast<size_t>(hi) << 8) | static_cast<size_t>(lo);
                if (code >= 0xE0 && code <= 0xEF) {
                    // Video PES packet: parse MPEG-1/2 PES optional header
                    size_t consumed = 0;
                    int b = -1;
                    while (consumed < pkt_len) {
                        b = raw_byte();
                        if (b < 0) {
                            eof_ = true;
                            return false;
                        }
                        ++consumed;
                        if (b != 0xFF)
                            break;
                    }
                    if (b < 0)
                        continue;
                    if ((b & 0xC0) == 0x80) {
                        // MPEG-2 PES header
                        const int flags = raw_byte();
                        const int hlen = raw_byte();
                        if (flags < 0 || hlen < 0) {
                            eof_ = true;
                            return false;
                        }
                        consumed += 2;
                        if (static_cast<size_t>(hlen) > pkt_len - consumed) {
                            eof_ = true;
                            return false;
                        }
                        if (!raw_skip(static_cast<size_t>(hlen))) {
                            eof_ = true;
                            return false;
                        }
                        consumed += static_cast<size_t>(hlen);
                    } else {
                        // MPEG-1 PES header
                        if ((b & 0xC0) == 0x40) {
                            if (consumed + 2 > pkt_len || !raw_skip(1)) {
                                eof_ = true;
                                return false;
                            }
                            b = raw_byte();
                            if (b < 0) {
                                eof_ = true;
                                return false;
                            }
                            consumed += 2;
                        }
                        if ((b & 0xF0) == 0x20) {
                            if (!raw_skip(4)) {
                                eof_ = true;
                                return false;
                            }
                            consumed += 4;
                        } else if ((b & 0xF0) == 0x30) {
                            if (!raw_skip(9)) {
                                eof_ = true;
                                return false;
                            }
                            consumed += 9;
                        }
                    }
                    if (pkt_len > consumed)
                        pes_remain_ = pkt_len - consumed;
                } else {
                    if (!raw_skip(pkt_len)) {
                        eof_ = true;
                        return false;
                    }
                }
            }
        }
        return es_len_ > 0;
    }

    sl_file file_{0};
    uint64_t file_size_ = 0;
    uint64_t file_pos_ = 0;
    const uint8_t* mem_ = nullptr;
    size_t mem_size_ = 0;
    size_t mem_pos_ = 0;
    sonar::Vector<uint8_t> raw_;
    size_t raw_pos_ = 0;
    size_t raw_len_ = 0;
    sonar::Vector<uint8_t> es_;
    size_t es_pos_ = 0;
    size_t es_len_ = 0;
    bool is_ps_ = false;
    size_t pes_remain_ = 0;
    uint32_t bit_buf_ = 0;
    uint32_t bit_cnt_ = 0;
    bool eof_ = false;
};

} // namespace detail

class Mpeg1Decoder {
  public:
    bool open_vfs(sl_file file, uint64_t size) {
        reset();
        if (!br_.open_vfs(file, size))
            return false;
        return parse_until_sequence();
    }

    bool open_memory(const uint8_t* data, size_t size) {
        reset();
        if (!br_.open_memory(data, size))
            return false;
        return parse_until_sequence();
    }

    void close() {
        reset();
        ref_fwd_.clear();
        ref_bwd_.clear();
        cur_b_.clear();
    }

    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    float fps() const { return fps_; }

    // Decodes the next frame in display order. Returns pointer to YUV420p frame, or nullptr on EOF/error.
    const detail::PlaneFrame* next_frame() {
        if (!has_seq_)
            return nullptr;
        if (stream_done_) {
            if (pending_ref_) {
                const detail::PlaneFrame* out = pending_ref_;
                pending_ref_ = nullptr;
                return out;
            }
            return nullptr;
        }
        for (;;) {
            const int code = have_pending_code_ ? pending_code_ : br_.next_start_code();
            have_pending_code_ = false;
            if (code < 0 || code == 0xB7) {
                stream_done_ = true;
                if (pending_ref_) {
                    const detail::PlaneFrame* out = pending_ref_;
                    pending_ref_ = nullptr;
                    return out;
                }
                return nullptr;
            }
            if (code == 0xB3) {
                if (!parse_sequence_header())
                    return nullptr;
                continue;
            }
            if (code == 0x00) {
                const detail::PlaneFrame* emitted = decode_picture();
                if (emitted)
                    return emitted;
                if (stream_done_) {
                    if (pending_ref_) {
                        const detail::PlaneFrame* out = pending_ref_;
                        pending_ref_ = nullptr;
                        return out;
                    }
                    return nullptr;
                }
            }
        }
    }

    static void yuv_to_rgba8(const detail::PlaneFrame& f, uint32_t src_w, uint32_t src_h, uint32_t mb_w, uint8_t* out,
                             uint32_t dst_w, uint32_t dst_h) {
        const uint32_t y_stride = mb_w * 16u;
        const uint32_t c_stride = mb_w * 8u;
        const uint8_t* const yp = f.y.data();
        const uint8_t* const cbp = f.cb.data();
        const uint8_t* const crp = f.cr.data();
        const uint32_t step_x = (src_w << 16) / dst_w;
        const uint32_t step_y = (src_h << 16) / dst_h;
        for (uint32_t dy = 0, sy_fp = 0; dy < dst_h; ++dy, sy_fp += step_y) {
            const uint32_t sy = sy_fp >> 16;
            const uint8_t* const yrow = yp + size_t{sy} * y_stride;
            const uint8_t* const cbrow = cbp + size_t{sy >> 1} * c_stride;
            const uint8_t* const crrow = crp + size_t{sy >> 1} * c_stride;
            uint8_t* dst = out + size_t{dy} * dst_w * 4u;
            for (uint32_t dx = 0, sx_fp = 0; dx < dst_w; ++dx, sx_fp += step_x) {
                const uint32_t sx = sx_fp >> 16;
                const int32_t c = static_cast<int32_t>(yrow[sx]) - 16;
                const int32_t d = static_cast<int32_t>(cbrow[sx >> 1]) - 128;
                const int32_t e = static_cast<int32_t>(crrow[sx >> 1]) - 128;
                const int32_t y298 = 298 * c + 128;
                dst[0] = detail::clamp_u8((y298 + 409 * e) >> 8);
                dst[1] = detail::clamp_u8((y298 - 100 * d - 208 * e) >> 8);
                dst[2] = detail::clamp_u8((y298 + 516 * d) >> 8);
                dst[3] = 255u;
                dst += 4;
            }
        }
    }

    static void yuv_to_rgb565(const detail::PlaneFrame& f, uint32_t src_w, uint32_t src_h, uint32_t mb_w, uint16_t* out,
                              uint32_t dst_w, uint32_t dst_h) {
        // Precomputed BT.601 fixed-point LUTs + clamp tables eliminate 5 multiplies and 6 clamp branches per pixel.
        struct YuvLut {
            int16_t y[256];
            int16_t rv[256];
            int16_t gu[256];
            int16_t gv[256];
            int16_t bu[256];
            uint16_t r5[1024];
            uint16_t g6[1024];
            uint16_t b5[1024];
            YuvLut() {
                for (int i = 0; i < 256; ++i) {
                    y[i] = static_cast<int16_t>((298 * (i - 16) + 128) >> 8);
                    rv[i] = static_cast<int16_t>((409 * (i - 128)) >> 8);
                    gu[i] = static_cast<int16_t>((-100 * (i - 128)) >> 8);
                    gv[i] = static_cast<int16_t>((-208 * (i - 128)) >> 8);
                    bu[i] = static_cast<int16_t>((516 * (i - 128)) >> 8);
                }
                for (int i = 0; i < 1024; ++i) {
                    const int v = i - 384;
                    const uint32_t c = v < 0 ? 0u : (v > 255 ? 255u : static_cast<uint32_t>(v));
                    r5[i] = static_cast<uint16_t>((c & 0xF8u) << 8);
                    g6[i] = static_cast<uint16_t>((c & 0xFCu) << 3);
                    b5[i] = static_cast<uint16_t>(c >> 3);
                }
            }
        };
        static const YuvLut lut;
        const uint32_t y_stride = mb_w * 16u;
        const uint32_t c_stride = mb_w * 8u;
        const uint8_t* const yp = f.y.data();
        const uint8_t* const cbp = f.cb.data();
        const uint8_t* const crp = f.cr.data();
        const uint32_t step_x = (src_w << 16) / dst_w;
        const uint32_t step_y = (src_h << 16) / dst_h;
        for (uint32_t dy = 0, sy_fp = 0; dy < dst_h; ++dy, sy_fp += step_y) {
            const uint32_t sy = sy_fp >> 16;
            const uint8_t* const yrow = yp + size_t{sy} * y_stride;
            const uint8_t* const cbrow = cbp + size_t{sy >> 1} * c_stride;
            const uint8_t* const crrow = crp + size_t{sy >> 1} * c_stride;
            uint16_t* dst = out + size_t{dy} * dst_w;
            for (uint32_t dx = 0, sx_fp = 0; dx < dst_w; ++dx, sx_fp += step_x) {
                const uint32_t sx = sx_fp >> 16;
                const uint32_t cx = sx >> 1;
                const int yv = lut.y[yrow[sx]] + 384;
                const uint8_t cb = cbrow[cx];
                const uint8_t cr = crrow[cx];
                dst[dx] = static_cast<uint16_t>(lut.r5[yv + lut.rv[cr]] | lut.g6[yv + lut.gu[cb] + lut.gv[cr]] |
                                                lut.b5[yv + lut.bu[cb]]);
            }
        }
    }

    uint32_t mb_width() const { return mb_w_; }

  private:
    void reset() {
        br_.reset();
        width_ = height_ = mb_w_ = mb_h_ = 0;
        fps_ = 29.97f;
        has_seq_ = false;
        stream_done_ = false;
        have_pending_code_ = false;
        pending_code_ = -1;
        pending_ref_ = nullptr;
        std::memcpy(intra_quant_, detail::kDefaultIntraQuant, 64);
        std::memcpy(non_intra_quant_, detail::kDefaultNonIntraQuant, 64);
        ref_fwd_.valid = false;
        ref_bwd_.valid = false;
        cur_b_.valid = false;
    }

    bool parse_until_sequence() {
        for (int guard = 0; guard < 1024; ++guard) {
            const int code = br_.next_start_code();
            if (code < 0)
                return false;
            if (code == 0xB3)
                return parse_sequence_header();
        }
        return false;
    }

    bool parse_sequence_header() {
        const uint32_t w = br_.read_bits(12);
        const uint32_t h = br_.read_bits(12);
        const uint32_t aspect = br_.read_bits(4);
        const uint32_t fr_code = br_.read_bits(4);
        (void)aspect;
        br_.skip_bits(18 + 1 + 10 + 1); // bit_rate + marker + vbv + constrained
        if (br_.read_bit()) {
            for (int i = 0; i < 64; ++i)
                intra_quant_[detail::kZigZag[i]] = static_cast<uint8_t>(br_.read_bits(8));
        } else {
            std::memcpy(intra_quant_, detail::kDefaultIntraQuant, 64);
        }
        if (br_.read_bit()) {
            for (int i = 0; i < 64; ++i)
                non_intra_quant_[detail::kZigZag[i]] = static_cast<uint8_t>(br_.read_bits(8));
        } else {
            std::memcpy(non_intra_quant_, detail::kDefaultNonIntraQuant, 64);
        }
        if (w == 0 || h == 0 || w > 1920 || h > 1088)
            return false;
        width_ = w;
        height_ = h;
        mb_w_ = (w + 15u) >> 4;
        mb_h_ = (h + 15u) >> 4;
        fps_ = detail::kFrameRates[fr_code & 15u];
        if (!ref_fwd_.alloc(mb_w_, mb_h_) || !ref_bwd_.alloc(mb_w_, mb_h_))
            return false;
        has_seq_ = true;
        return true;
    }

    uint8_t decode_mb_type(uint32_t pic_type, bool& ok) {
        ok = true;
        if (pic_type == 1) {
            if (br_.read_bit())
                return detail::kMbIntra;
            if (br_.read_bit())
                return detail::kMbIntra | detail::kMbQuant;
            ok = false;
            return 0;
        }
        if (pic_type == 2) {
            if (br_.read_bit())
                return detail::kMbFwd | detail::kMbPattern;
            if (br_.read_bit())
                return detail::kMbPattern;
            if (br_.read_bit())
                return detail::kMbFwd;
            if (br_.read_bit()) {
                return br_.read_bit() ? detail::kMbIntra : (detail::kMbFwd | detail::kMbPattern | detail::kMbQuant);
            }
            if (br_.read_bit())
                return detail::kMbPattern | detail::kMbQuant;
            if (br_.read_bit())
                return detail::kMbIntra | detail::kMbQuant;
            ok = false;
            return 0;
        }
        // B-picture (pic_type == 3)
        if (br_.read_bit())
            return br_.read_bit() ? (detail::kMbFwd | detail::kMbBack | detail::kMbPattern)
                                  : (detail::kMbFwd | detail::kMbBack);
        if (br_.read_bit())
            return br_.read_bit() ? (detail::kMbBack | detail::kMbPattern) : detail::kMbBack;
        if (br_.read_bit())
            return br_.read_bit() ? (detail::kMbFwd | detail::kMbPattern) : detail::kMbFwd;
        if (br_.read_bit())
            return br_.read_bit() ? detail::kMbIntra
                                  : (detail::kMbFwd | detail::kMbBack | detail::kMbPattern | detail::kMbQuant);
        if (br_.read_bit())
            return br_.read_bit() ? (detail::kMbFwd | detail::kMbPattern | detail::kMbQuant)
                                  : (detail::kMbBack | detail::kMbPattern | detail::kMbQuant);
        if (br_.read_bit())
            return detail::kMbIntra | detail::kMbQuant;
        ok = false;
        return 0;
    }

    int32_t decode_dc_size_lum() {
        const uint32_t p = br_.peek_bits(7);
        if (p < 32) {
            br_.skip_bits(2);
            return 1;
        }
        if (p < 64) {
            br_.skip_bits(2);
            return 2;
        }
        if (p < 80) {
            br_.skip_bits(3);
            return 0;
        }
        if (p < 96) {
            br_.skip_bits(3);
            return 3;
        }
        if (p < 112) {
            br_.skip_bits(3);
            return 4;
        }
        if (p < 120) {
            br_.skip_bits(4);
            return 5;
        }
        if (p < 124) {
            br_.skip_bits(5);
            return 6;
        }
        if (p < 126) {
            br_.skip_bits(6);
            return 7;
        }
        if (p == 126) {
            br_.skip_bits(7);
            return 8;
        }
        return -1;
    }

    int32_t decode_dc_size_chrom() {
        const uint32_t p = br_.peek_bits(8);
        if (p < 64) {
            br_.skip_bits(2);
            return 0;
        }
        if (p < 128) {
            br_.skip_bits(2);
            return 1;
        }
        if (p < 192) {
            br_.skip_bits(2);
            return 2;
        }
        if (p < 224) {
            br_.skip_bits(3);
            return 3;
        }
        if (p < 240) {
            br_.skip_bits(4);
            return 4;
        }
        if (p < 248) {
            br_.skip_bits(5);
            return 5;
        }
        if (p < 252) {
            br_.skip_bits(6);
            return 6;
        }
        if (p < 254) {
            br_.skip_bits(7);
            return 7;
        }
        if (p == 254) {
            br_.skip_bits(8);
            return 8;
        }
        return -1;
    }

    int32_t decode_dc_diff(int32_t size) {
        if (size <= 0)
            return 0;
        const int32_t v = static_cast<int32_t>(br_.read_bits(static_cast<uint32_t>(size)));
        const int32_t half = 1 << (size - 1);
        return v < half ? (v - (2 * half - 1)) : v;
    }

    int32_t decode_mv_component(int32_t prev_mv, uint32_t f_code, bool full_pel, bool& ok) {
        const int32_t code = br_.decode_vlc(detail::vlc_tables().motion_code, ok);
        if (!ok)
            return prev_mv;
        const uint32_t r_size = f_code > 0 ? (f_code - 1u) : 0u;
        const int32_t f = 1 << r_size;
        int32_t delta = 0;
        if (code == 0 || f == 1) {
            delta = code;
        } else {
            const int32_t residual = static_cast<int32_t>(br_.read_bits(r_size));
            if (code > 0)
                delta = ((code - 1) << r_size) + residual + 1;
            else
                delta = -(((-code - 1) << r_size) + residual + 1);
        }
        const int32_t range = 16 << r_size;
        int32_t mv = prev_mv + delta;
        if (mv < -range)
            mv += 2 * range;
        else if (mv >= range)
            mv -= 2 * range;
        (void)full_pel;
        return mv;
    }

    bool decode_block(int32_t block[64], bool intra, int32_t& dc_pred, bool is_chroma, int32_t qscale) {
        std::memset(block, 0, 64 * sizeof(int32_t));
        const uint8_t* const qm = intra ? intra_quant_ : non_intra_quant_;
        const auto& dct_tbl = detail::vlc_tables().dct_coeff;
        int idx = 0;

        if (intra) {
            const int32_t sz = is_chroma ? decode_dc_size_chrom() : decode_dc_size_lum();
            if (sz < 0)
                return false;
            dc_pred += decode_dc_diff(sz);
            block[0] = dc_pred * 8;
            idx = 1;
        } else {
            // Non-intra first coefficient: leading '1' means (run=0, level=±1) instead of EOB!
            if (br_.peek_bits(1) == 1) {
                br_.skip_bits(1);
                const bool neg = br_.read_bit();
                int32_t val = ((2 * 1 + 1) * qscale * static_cast<int32_t>(qm[0])) / 16;
                if ((val & 1) == 0 && val != 0)
                    --val;
                if (val > 2047)
                    val = 2047;
                block[0] = neg ? -val : val;
                idx = 1;
            }
        }

        int last_nz = 0;
        for (;;) {
            bool ok = false;
            const int16_t sym = br_.decode_vlc(dct_tbl, ok);
            if (!ok)
                return false;
            if (sym == detail::kDctEob)
                break;
            int32_t run = 0;
            int32_t level = 0;
            if (sym == detail::kDctEsc) {
                run = static_cast<int32_t>(br_.read_bits(6));
                const uint32_t raw8 = br_.read_bits(8);
                if (raw8 == 0) {
                    level = static_cast<int32_t>(br_.read_bits(8));
                } else if (raw8 == 128) {
                    level = static_cast<int32_t>(br_.read_bits(8)) - 256;
                } else {
                    level = static_cast<int8_t>(raw8);
                }
            } else {
                run = (sym >> 8) & 0x3F;
                level = sym & 0xFF;
                if (br_.read_bit())
                    level = -level;
            }
            idx += run;
            if (idx >= 64)
                return false;
            const uint8_t pos = detail::kZigZag[idx];
            const int32_t abs_lvl = level < 0 ? -level : level;
            int32_t val = intra ? ((2 * abs_lvl * qscale * static_cast<int32_t>(qm[pos])) / 16)
                                : (((2 * abs_lvl + 1) * qscale * static_cast<int32_t>(qm[pos])) / 16);
            if ((val & 1) == 0 && val != 0)
                --val;
            if (val > 2047)
                val = 2047;
            block[pos] = level < 0 ? -val : val;
            last_nz = pos;
            ++idx;
        }

        if (last_nz == 0) {
            // Fast DC-only IDCT!
            const int32_t v = (block[0] + 4) >> 3;
            for (int i = 0; i < 64; ++i)
                block[i] = v;
        } else {
            detail::idct_8x8(block);
        }
        return true;
    }

    static void copy_mc_plane(uint8_t* dst, const uint8_t* src, int32_t stride, int32_t max_w, int32_t max_h, int32_t x,
                              int32_t y, int32_t mv_x, int32_t mv_y, int32_t bw, bool avg) {
        const int32_t fx = mv_x >> 1;
        const int32_t fy = mv_y >> 1;
        const bool hx = (mv_x & 1) != 0;
        const bool hy = (mv_y & 1) != 0;
        const int32_t sx0 = std::clamp<int32_t>(x + fx, 0, max_w - bw - (hx ? 1 : 0));
        const int32_t sy0 = std::clamp<int32_t>(y + fy, 0, max_h - bw - (hy ? 1 : 0));
        const uint8_t* sp = src + sy0 * stride + sx0;
        uint8_t* dp = dst + y * stride + x;
        if (!hx && !hy) {
            if (!avg) {
                for (int r = 0; r < bw; ++r)
                    std::memcpy(dp + r * stride, sp + r * stride, static_cast<size_t>(bw));
            } else {
                for (int r = 0; r < bw; ++r) {
                    for (int c = 0; c < bw; ++c)
                        dp[r * stride + c] = static_cast<uint8_t>((dp[r * stride + c] + sp[r * stride + c] + 1) >> 1);
                }
            }
        } else if (hx && !hy) {
            for (int r = 0; r < bw; ++r) {
                const uint8_t* sr = sp + r * stride;
                uint8_t* dr = dp + r * stride;
                for (int c = 0; c < bw; ++c) {
                    const uint32_t p = (static_cast<uint32_t>(sr[c]) + sr[c + 1] + 1u) >> 1;
                    dr[c] = static_cast<uint8_t>(avg ? ((dr[c] + p + 1u) >> 1) : p);
                }
            }
        } else if (!hx && hy) {
            for (int r = 0; r < bw; ++r) {
                const uint8_t* sr0 = sp + r * stride;
                const uint8_t* sr1 = sr0 + stride;
                uint8_t* dr = dp + r * stride;
                for (int c = 0; c < bw; ++c) {
                    const uint32_t p = (static_cast<uint32_t>(sr0[c]) + sr1[c] + 1u) >> 1;
                    dr[c] = static_cast<uint8_t>(avg ? ((dr[c] + p + 1u) >> 1) : p);
                }
            }
        } else {
            for (int r = 0; r < bw; ++r) {
                const uint8_t* sr0 = sp + r * stride;
                const uint8_t* sr1 = sr0 + stride;
                uint8_t* dr = dp + r * stride;
                for (int c = 0; c < bw; ++c) {
                    const uint32_t p = (static_cast<uint32_t>(sr0[c]) + sr0[c + 1] + sr1[c] + sr1[c + 1] + 2u) >> 2;
                    dr[c] = static_cast<uint8_t>(avg ? ((dr[c] + p + 1u) >> 1) : p);
                }
            }
        }
    }

    void mc_macroblock(detail::PlaneFrame& dst, const detail::PlaneFrame& src, uint32_t mb_x, uint32_t mb_y,
                       int32_t mv_x, int32_t mv_y, bool avg) {
        const int32_t ys = static_cast<int32_t>(mb_w_ * 16u);
        const int32_t yh = static_cast<int32_t>(mb_h_ * 16u);
        const int32_t cs = static_cast<int32_t>(mb_w_ * 8u);
        const int32_t ch = static_cast<int32_t>(mb_h_ * 8u);
        copy_mc_plane(dst.y.data(), src.y.data(), ys, ys, yh, static_cast<int32_t>(mb_x * 16u),
                      static_cast<int32_t>(mb_y * 16u), mv_x, mv_y, 16, avg);
        copy_mc_plane(dst.cb.data(), src.cb.data(), cs, cs, ch, static_cast<int32_t>(mb_x * 8u),
                      static_cast<int32_t>(mb_y * 8u), mv_x / 2, mv_y / 2, 8, avg);
        copy_mc_plane(dst.cr.data(), src.cr.data(), cs, cs, ch, static_cast<int32_t>(mb_x * 8u),
                      static_cast<int32_t>(mb_y * 8u), mv_x / 2, mv_y / 2, 8, avg);
    }

    static void store_block(uint8_t* plane, uint32_t stride, uint32_t ox, uint32_t oy, const int32_t block[64],
                            bool intra) {
        uint8_t* dst = plane + size_t{oy} * stride + ox;
        if (intra) {
            for (uint32_t r = 0; r < 8u; ++r) {
                for (uint32_t c = 0; c < 8u; ++c)
                    dst[size_t{r} * stride + c] = detail::clamp_u8(block[r * 8u + c]);
            }
        } else {
            for (uint32_t r = 0; r < 8u; ++r) {
                for (uint32_t c = 0; c < 8u; ++c)
                    dst[size_t{r} * stride + c] =
                        detail::clamp_u8(static_cast<int32_t>(dst[size_t{r} * stride + c]) + block[r * 8u + c]);
            }
        }
    }

    const detail::PlaneFrame* decode_picture() {
        const uint32_t temporal_ref = br_.read_bits(10);
        const uint32_t pic_type = br_.read_bits(3);
        const uint32_t vbv_delay = br_.read_bits(16);
        (void)temporal_ref;
        (void)vbv_delay;
        bool full_pel_fwd = false, full_pel_bwd = false;
        uint32_t fwd_f_code = 1, bwd_f_code = 1;
        if (pic_type == 2 || pic_type == 3) {
            full_pel_fwd = br_.read_bit();
            fwd_f_code = br_.read_bits(3);
            if (fwd_f_code == 0)
                fwd_f_code = 1;
        }
        if (pic_type == 3) {
            full_pel_bwd = br_.read_bit();
            bwd_f_code = br_.read_bits(3);
            if (bwd_f_code == 0)
                bwd_f_code = 1;
        }
        while (br_.read_bit())
            br_.skip_bits(8); // extra_information_picture

        // Select destination frame and reference frames (MPEG-1 I/P display reordering).
        detail::PlaneFrame* dst = nullptr;
        const detail::PlaneFrame* emit = nullptr;
        if (pic_type == 1 || pic_type == 2) {
            // Rotate ref_bwd -> ref_fwd (ref_fwd becomes previous reference, ref_bwd receives new I/P).
            if (ref_bwd_.valid) {
                std::swap(ref_fwd_.y, ref_bwd_.y);
                std::swap(ref_fwd_.cb, ref_bwd_.cb);
                std::swap(ref_fwd_.cr, ref_bwd_.cr);
                ref_fwd_.valid = true;
                emit = &ref_fwd_;
            }
            dst = &ref_bwd_;
            pending_ref_ = &ref_bwd_;
        } else if (pic_type == 3) {
            if (!cur_b_.alloc(mb_w_, mb_h_))
                return nullptr;
            dst = &cur_b_;
            emit = &cur_b_;
        } else {
            return nullptr;
        }

        const uint32_t total_mbs = mb_w_ * mb_h_;
        int32_t block[64];

        // Decode slices until next non-slice start code.
        for (;;) {
            const int code = br_.next_start_code();
            if (code < 0) {
                stream_done_ = true;
                break;
            }
            if (code == 0xB2 || code == 0xB5)
                continue; // user_data / extension
            if (code < 0x01 || code > 0xAF) {
                have_pending_code_ = true;
                pending_code_ = code;
                break;
            }
            const uint32_t slice_row = static_cast<uint32_t>(code - 1);
            if (slice_row >= mb_h_)
                continue;
            int32_t qscale = static_cast<int32_t>(br_.read_bits(5));
            if (qscale <= 0)
                qscale = 1;
            while (br_.read_bit())
                br_.skip_bits(8);

            int32_t dc_y = 128, dc_cb = 128, dc_cr = 128;
            int32_t mv_fx = 0, mv_fy = 0, mv_bx = 0, mv_by = 0;
            uint8_t prev_b_dir = detail::kMbFwd;
            int32_t mb_addr = static_cast<int32_t>(slice_row * mb_w_) - 1;
            bool first_in_slice = true;

            while (br_.peek_bits(23) != 0) {
                int32_t inc = 0;
                bool ok = true;
                for (;;) {
                    const int16_t sym = br_.decode_vlc(detail::vlc_tables().mb_addr_inc, ok);
                    if (!ok)
                        break;
                    if (sym == 35)
                        continue; // stuffing
                    if (sym == 34) {
                        inc += 33;
                        continue;
                    }
                    inc += sym;
                    break;
                }
                if (!ok || inc <= 0)
                    break;

                // Handle skipped macroblocks between mb_addr+1 and mb_addr+inc-1.
                if (!first_in_slice && inc > 1) {
                    dc_y = dc_cb = dc_cr = 128;
                    if (pic_type == 2) {
                        mv_fx = mv_fy = 0;
                        if (ref_fwd_.valid) {
                            for (int32_t s = 1; s < inc; ++s) {
                                const uint32_t ma = static_cast<uint32_t>(mb_addr + s);
                                if (ma < total_mbs)
                                    mc_macroblock(*dst, ref_fwd_, ma % mb_w_, ma / mb_w_, 0, 0, false);
                            }
                        }
                    } else if (pic_type == 3) {
                        const int32_t fx = full_pel_fwd ? (mv_fx << 1) : mv_fx;
                        const int32_t fy = full_pel_fwd ? (mv_fy << 1) : mv_fy;
                        const int32_t bx = full_pel_bwd ? (mv_bx << 1) : mv_bx;
                        const int32_t by = full_pel_bwd ? (mv_by << 1) : mv_by;
                        for (int32_t s = 1; s < inc; ++s) {
                            const uint32_t ma = static_cast<uint32_t>(mb_addr + s);
                            if (ma >= total_mbs)
                                continue;
                            const uint32_t mx = ma % mb_w_, my = ma / mb_w_;
                            bool wrote = false;
                            if ((prev_b_dir & detail::kMbFwd) && ref_fwd_.valid) {
                                mc_macroblock(*dst, ref_fwd_, mx, my, fx, fy, false);
                                wrote = true;
                            }
                            if ((prev_b_dir & detail::kMbBack) && ref_bwd_.valid)
                                mc_macroblock(*dst, ref_bwd_, mx, my, bx, by, wrote);
                        }
                    }
                }
                first_in_slice = false;
                mb_addr += inc;
                if (mb_addr < 0 || static_cast<uint32_t>(mb_addr) >= total_mbs)
                    break;
                const uint32_t mx = static_cast<uint32_t>(mb_addr) % mb_w_;
                const uint32_t my = static_cast<uint32_t>(mb_addr) / mb_w_;

                const uint8_t mtype = decode_mb_type(pic_type, ok);
                if (!ok)
                    break;
                if (mtype & detail::kMbQuant) {
                    qscale = static_cast<int32_t>(br_.read_bits(5));
                    if (qscale <= 0)
                        qscale = 1;
                }
                const bool is_intra = (mtype & detail::kMbIntra) != 0;
                if (mtype & detail::kMbFwd) {
                    mv_fx = decode_mv_component(mv_fx, fwd_f_code, full_pel_fwd, ok);
                    if (ok)
                        mv_fy = decode_mv_component(mv_fy, fwd_f_code, full_pel_fwd, ok);
                    if (!ok)
                        break;
                } else if (pic_type == 2) {
                    mv_fx = mv_fy = 0;
                }
                if (mtype & detail::kMbBack) {
                    mv_bx = decode_mv_component(mv_bx, bwd_f_code, full_pel_bwd, ok);
                    if (ok)
                        mv_by = decode_mv_component(mv_by, bwd_f_code, full_pel_bwd, ok);
                    if (!ok)
                        break;
                }
                if (is_intra) {
                    if (pic_type == 2)
                        mv_fx = mv_fy = 0;
                    if (pic_type == 3)
                        mv_fx = mv_fy = mv_bx = mv_by = 0;
                } else {
                    dc_y = dc_cb = dc_cr = 128;
                    if (pic_type == 2) {
                        if (ref_fwd_.valid) {
                            const int32_t fx = full_pel_fwd ? (mv_fx << 1) : mv_fx;
                            const int32_t fy = full_pel_fwd ? (mv_fy << 1) : mv_fy;
                            mc_macroblock(*dst, ref_fwd_, mx, my, fx, fy, false);
                        }
                    } else if (pic_type == 3) {
                        prev_b_dir = mtype & (detail::kMbFwd | detail::kMbBack);
                        bool wrote = false;
                        if ((mtype & detail::kMbFwd) && ref_fwd_.valid) {
                            const int32_t fx = full_pel_fwd ? (mv_fx << 1) : mv_fx;
                            const int32_t fy = full_pel_fwd ? (mv_fy << 1) : mv_fy;
                            mc_macroblock(*dst, ref_fwd_, mx, my, fx, fy, false);
                            wrote = true;
                        }
                        if ((mtype & detail::kMbBack) && ref_bwd_.valid) {
                            const int32_t bx = full_pel_bwd ? (mv_bx << 1) : mv_bx;
                            const int32_t by = full_pel_bwd ? (mv_by << 1) : mv_by;
                            mc_macroblock(*dst, ref_bwd_, mx, my, bx, by, wrote);
                        }
                    }
                }

                uint32_t cbp = is_intra ? 0x3Fu : 0u;
                if (mtype & detail::kMbPattern) {
                    const int16_t v = br_.decode_vlc(detail::vlc_tables().cbp, ok);
                    if (!ok)
                        break;
                    cbp = static_cast<uint32_t>(v);
                }

                const uint32_t ys = mb_w_ * 16u;
                const uint32_t cs = mb_w_ * 8u;
                for (int bi = 0; bi < 6; ++bi) {
                    if ((cbp & (1u << (5 - bi))) == 0)
                        continue;
                    int32_t& pred = (bi < 4) ? dc_y : (bi == 4 ? dc_cb : dc_cr);
                    if (!decode_block(block, is_intra, pred, bi >= 4, qscale)) {
                        ok = false;
                        break;
                    }
                    if (bi < 4) {
                        const uint32_t ox = mx * 16u + (static_cast<uint32_t>(bi & 1) * 8u);
                        const uint32_t oy = my * 16u + (static_cast<uint32_t>(bi >> 1) * 8u);
                        store_block(dst->y.data(), ys, ox, oy, block, is_intra);
                    } else if (bi == 4) {
                        store_block(dst->cb.data(), cs, mx * 8u, my * 8u, block, is_intra);
                    } else {
                        store_block(dst->cr.data(), cs, mx * 8u, my * 8u, block, is_intra);
                    }
                }
                if (!ok)
                    break;
            }
        }
        dst->valid = true;
        return emit;
    }

    detail::EsBitReader br_;
    uint32_t width_ = 0;
    uint32_t height_ = 0;
    uint32_t mb_w_ = 0;
    uint32_t mb_h_ = 0;
    float fps_ = 29.97f;
    bool has_seq_ = false;
    bool stream_done_ = false;
    bool have_pending_code_ = false;
    int pending_code_ = -1;
    uint8_t intra_quant_[64]{};
    uint8_t non_intra_quant_[64]{};
    detail::PlaneFrame ref_fwd_;
    detail::PlaneFrame ref_bwd_;
    detail::PlaneFrame cur_b_;
    const detail::PlaneFrame* pending_ref_ = nullptr;
};

} // namespace sonar::sfd
