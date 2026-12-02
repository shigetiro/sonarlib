// SPDX-License-Identifier: GPL-3.0-or-later
// Reading the console's bytes: big-endian or host-order words from a buffer, and through an sl_ninja_source.
#pragma once

#include <sonar/kit/ninja/ninja.h>

#include <cstdint>
#include <cstring>

namespace sonar::ninja {

inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
inline uint32_t be32(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 |
           p[3];
}
inline uint32_t le32(const uint8_t* p) {
    return static_cast<uint32_t>(p[3]) << 24 | static_cast<uint32_t>(p[2]) << 16 | static_cast<uint32_t>(p[1]) << 8 |
           p[0];
}
inline float as_float(uint32_t bits) {
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

// A source's bytes, read in its order.
class Reader {
  public:
    explicit Reader(const sl_ninja_source& source) : source_(source) {}

    // The size bytes at address, or nullptr: none for address 0.
    const uint8_t* bytes(uint32_t address, size_t size) const {
        if (address == 0 || !source_.memory)
            return nullptr;
        return static_cast<const uint8_t*>(source_.memory(source_.user, address, size));
    }
    uint32_t u32(const uint8_t* p) const {
        if (source_.flags & SL_NINJA_SOURCE_HOST_ORDER) {
            uint32_t v;
            std::memcpy(&v, p, sizeof v);
            return v;
        }
        return be32(p);
    }
    uint16_t u16(const uint8_t* p) const {
        if (source_.flags & SL_NINJA_SOURCE_HOST_ORDER) {
            uint16_t v;
            std::memcpy(&v, p, sizeof v);
            return v;
        }
        return be16(p);
    }
    int16_t s16(const uint8_t* p) const { return static_cast<int16_t>(u16(p)); }
    float f32(const uint8_t* p) const { return as_float(u32(p)); }
    // A pointer word: 0 stays 0, anything else gains the source's base.
    uint32_t pointer(const uint8_t* p) const {
        const uint32_t v = u32(p);
        return v == 0 ? 0 : v + source_.pointer_base;
    }

  private:
    const sl_ninja_source& source_;
};

// sl_ninja_chunk_list_size of a list whose words are in the host's order, as a port's host build keeps one in its own
// memory (import.cpp).
sl_result host_list_size(const void* list, size_t size, sl_ninja_list kind, size_t* out);

} // namespace sonar::ninja
