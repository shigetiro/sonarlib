// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Byte swaps, and unaligned loads and stores in the console's byte order or the host's. Hosts are little-endian;
   console data is big-endian. These helpers are for converters and format
   decoders at the edges, not for swap-on-read in game code. */
#ifndef SONAR_ENDIAN_H
#define SONAR_ENDIAN_H

#include <sonar/config.h>

#include <string.h>

/** @name Byte swap macros */
/** @{ */
/** SL_BSWAP16, SL_BSWAP32 and SL_BSWAP64 reverse the bytes of a 16-, 32- or 64-bit value with the compiler's
    intrinsic: __builtin_bswap16 and its relatives on GCC and Clang, _byteswap_ushort and its relatives on MSVC.
    sl_bswap16 and its relatives are the typed functions. */
#if defined(_MSC_VER) && !defined(__clang__)
#include <stdlib.h>
#define SL_BSWAP16(x) _byteswap_ushort(x)
#define SL_BSWAP32(x) _byteswap_ulong(x)
#define SL_BSWAP64(x) _byteswap_uint64(x)
#else
#define SL_BSWAP16(x) __builtin_bswap16(x)
#define SL_BSWAP32(x) __builtin_bswap32(x)
#define SL_BSWAP64(x) __builtin_bswap64(x)
#endif
/** @} */

/** @name Byte swaps */
/** @{ */
/** `v` with its bytes reversed. Any thread. */
static inline uint16_t sl_bswap16(uint16_t v) { return (uint16_t)SL_BSWAP16(v); }
static inline uint32_t sl_bswap32(uint32_t v) { return (uint32_t)SL_BSWAP32(v); }
static inline uint64_t sl_bswap64(uint64_t v) { return (uint64_t)SL_BSWAP64(v); }
/** @} */

/** @name Unaligned loads */
/** @{ */
/** The 16-, 32- or 64-bit value at `p`, any alignment. `be` reads console (big-endian) order, `le` host order. Any
    thread. */
static inline uint16_t sl_load_be16(const void* p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return sl_bswap16(v);
}
static inline uint32_t sl_load_be32(const void* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return sl_bswap32(v);
}
static inline uint64_t sl_load_be64(const void* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return sl_bswap64(v);
}
static inline uint16_t sl_load_le16(const void* p) {
    uint16_t v;
    memcpy(&v, p, 2);
    return v;
}
static inline uint32_t sl_load_le32(const void* p) {
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}
static inline uint64_t sl_load_le64(const void* p) {
    uint64_t v;
    memcpy(&v, p, 8);
    return v;
}
/** @} */

/** @name Unaligned float loads */
/** @{ */
/** The float or double at `p`, any alignment, stored in console (big-endian) order, or for `le` in the host's,
    little-endian. Any thread. */
static inline float sl_load_be_f32(const void* p) {
    uint32_t v = sl_load_be32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static inline double sl_load_be_f64(const void* p) {
    uint64_t v = sl_load_be64(p);
    double d;
    memcpy(&d, &v, 8);
    return d;
}
static inline float sl_load_le_f32(const void* p) {
    uint32_t v = sl_load_le32(p);
    float f;
    memcpy(&f, &v, 4);
    return f;
}
static inline double sl_load_le_f64(const void* p) {
    uint64_t v = sl_load_le64(p);
    double d;
    memcpy(&d, &v, 8);
    return d;
}
/** @} */

/** @name Unaligned stores */
/** @{ */
/** Writes the 16-, 32- or 64-bit value `v` at `p`, any alignment. `be` writes console (big-endian) order, `le` host
    order. Any thread. */
static inline void sl_store_be16(void* p, uint16_t v) {
    v = sl_bswap16(v);
    memcpy(p, &v, 2);
}
static inline void sl_store_be32(void* p, uint32_t v) {
    v = sl_bswap32(v);
    memcpy(p, &v, 4);
}
static inline void sl_store_be64(void* p, uint64_t v) {
    v = sl_bswap64(v);
    memcpy(p, &v, 8);
}
static inline void sl_store_le16(void* p, uint16_t v) { memcpy(p, &v, 2); }
static inline void sl_store_le32(void* p, uint32_t v) { memcpy(p, &v, 4); }
static inline void sl_store_le64(void* p, uint64_t v) { memcpy(p, &v, 8); }
/** @} */

/** @name Unaligned float stores */
/** @{ */
/** Writes a float or double at `p`, any alignment, in console (big-endian) order, or for `le` in the host's,
    little-endian. Any thread. */
static inline void sl_store_be_f32(void* p, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    sl_store_be32(p, v);
}
static inline void sl_store_be_f64(void* p, double d) {
    uint64_t v;
    memcpy(&v, &d, 8);
    sl_store_be64(p, v);
}
static inline void sl_store_le_f32(void* p, float f) {
    uint32_t v;
    memcpy(&v, &f, 4);
    sl_store_le32(p, v);
}
static inline void sl_store_le_f64(void* p, double d) {
    uint64_t v;
    memcpy(&v, &d, 8);
    sl_store_le64(p, v);
}
/** @} */

/** @name Array swaps */
/** @{ */
/** Swaps `count` consecutive 16-, 32- or 64-bit values in place. `data` needs no alignment. Any thread. */
static inline void sl_bswap16_array(void* data, size_t count) {
    unsigned char* p = (unsigned char*)data;
    for (size_t i = 0; i < count; ++i, p += 2)
        sl_store_be16(p, sl_load_le16(p));
}
static inline void sl_bswap32_array(void* data, size_t count) {
    unsigned char* p = (unsigned char*)data;
    for (size_t i = 0; i < count; ++i, p += 4)
        sl_store_be32(p, sl_load_le32(p));
}
static inline void sl_bswap64_array(void* data, size_t count) {
    unsigned char* p = (unsigned char*)data;
    for (size_t i = 0; i < count; ++i, p += 8)
        sl_store_be64(p, sl_load_le64(p));
}
/** @} */

#endif
