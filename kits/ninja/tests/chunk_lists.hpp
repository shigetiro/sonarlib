// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's tests: object trees and chunk lists built in the console's layout, in its byte order or the host's,
// and compiled.
#pragma once

#include <sonar/kit/ninja/ninja.h>

#include "sl_test.hpp"

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace ninja_test {

inline uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

// Bytes at an address, each field in the console's order or the host's.
struct Image {
    bool host = false;
    uint32_t base = 0x10000;
    std::vector<uint8_t> b;

    uint32_t at() const { return base + static_cast<uint32_t>(b.size()); }
    void u32(uint32_t x) {
        if (host) {
            uint8_t v[4];
            std::memcpy(v, &x, 4);
            b.insert(b.end(), v, v + 4);
        } else {
            for (int i = 3; i >= 0; --i)
                b.push_back(static_cast<uint8_t>(x >> (8 * i)));
        }
    }
    void u16(uint32_t x) {
        const auto h = static_cast<uint16_t>(x);
        if (host) {
            uint8_t v[2];
            std::memcpy(v, &h, 2);
            b.insert(b.end(), v, v + 2);
        } else {
            b.push_back(static_cast<uint8_t>(h >> 8));
            b.push_back(static_cast<uint8_t>(h));
        }
    }
    void f32(float f) { u32(bits(f)); }
    void align() {
        while (b.size() % 4)
            b.push_back(0);
    }
    void set32(uint32_t address, uint32_t x) {
        uint8_t* p = b.data() + (address - base);
        if (host) {
            std::memcpy(p, &x, 4);
        } else {
            for (int i = 0; i < 4; ++i)
                p[i] = static_cast<uint8_t>(x >> (24 - 8 * i));
        }
    }
};

struct Built {
    Image image;
    sl_ninja_buffer buffer{};
    sl_ninja_source source{};

    explicit Built(bool host = false) { image.host = host; }
    const sl_ninja_source* src() {
        buffer = sl_ninja_buffer{image.b.data(), image.b.size(), image.base};
        source.memory = sl_ninja_buffer_memory;
        source.user = &buffer;
        source.pointer_base = 0;
        source.flags = image.host ? SL_NINJA_SOURCE_HOST_ORDER : 0u;
        return &source;
    }
};

// An NJS_OBJECT with no rotation and a scale of 1; its model, child and sibling set later.
inline uint32_t object(Image& im, uint32_t flags, float x = 0, float y = 0, float z = 0) {
    const uint32_t a = im.at();
    im.u32(flags);
    im.u32(0);
    im.f32(x);
    im.f32(y);
    im.f32(z);
    for (int i = 0; i < 3; ++i)
        im.u32(0);
    for (int i = 0; i < 3; ++i)
        im.f32(1.0f);
    im.u32(0);
    im.u32(0);
    im.f32(1.0f);
    return a;
}
inline void set_model(Image& im, uint32_t obj, uint32_t model) { im.set32(obj + 4, model); }
inline void set_child(Image& im, uint32_t obj, uint32_t child) { im.set32(obj + 0x2C, child); }
inline void set_sibling(Image& im, uint32_t obj, uint32_t sibling) { im.set32(obj + 0x30, sibling); }

// A chunk model: its vertex list's and polygon list's addresses, set later.
inline uint32_t model(Image& im) {
    const uint32_t a = im.at();
    im.u32(0);
    im.u32(0);
    return a;
}
inline void set_lists(Image& im, uint32_t m, uint32_t vertices, uint32_t polygons) {
    im.set32(m, vertices);
    im.set32(m + 4, polygons);
}

struct P {
    float x, y, z;
};
inline const P up{0, 1, 0};

inline void chunk_header(Image& im, uint32_t type, uint32_t offset, uint32_t count, uint32_t record_words) {
    im.u32(type | (1u + count * record_words) << 16);
    im.u32(offset | count << 16);
}

// A 0x29 chunk: position and normal.
inline void vertices_29(Image& im, uint32_t offset, std::initializer_list<P> points, P normal = up) {
    chunk_header(im, 0x29, offset, static_cast<uint32_t>(points.size()), 6);
    for (const P& p : points) {
        im.f32(p.x), im.f32(p.y), im.f32(p.z);
        im.f32(normal.x), im.f32(normal.y), im.f32(normal.z);
    }
}

struct W {
    P p;
    int16_t weight; // 256 is 1
    uint16_t slot;  // added to the chunk's offset
};
// A 0x2C chunk: weighted, replacing (status 0) or adding.
inline void vertices_2c(Image& im, uint32_t status, uint32_t offset, std::initializer_list<W> ws, P normal = up) {
    chunk_header(im, 0x2Cu | status << 8, offset, static_cast<uint32_t>(ws.size()), 7);
    for (const W& w : ws) {
        im.f32(w.p.x), im.f32(w.p.y), im.f32(w.p.z);
        im.f32(normal.x), im.f32(normal.y), im.f32(normal.z);
        im.u16(static_cast<uint16_t>(w.weight));
        im.u16(w.slot);
    }
}

// A 0x23 chunk: position and an ARGB colour.
inline void vertices_23(Image& im, uint32_t offset, std::initializer_list<P> points, uint32_t colour) {
    chunk_header(im, 0x23, offset, static_cast<uint32_t>(points.size()), 4);
    for (const P& p : points) {
        im.f32(p.x), im.f32(p.y), im.f32(p.z);
        im.u32(colour);
    }
}

// A 0x2A chunk: position, normal and a colour as a float.
inline void vertices_2a(Image& im, uint32_t offset, std::initializer_list<P> points, float colour) {
    chunk_header(im, 0x2A, offset, static_cast<uint32_t>(points.size()), 7);
    for (const P& p : points) {
        im.f32(p.x), im.f32(p.y), im.f32(p.z);
        im.f32(0), im.f32(1), im.f32(0);
        im.f32(colour);
    }
}

inline void vertices_end(Image& im) { im.u32(0xFFu); }

// A strip chunk: its runs, each the shorts of its vertices (the index, then the coordinates on a textured path).
inline void strips(Image& im, uint32_t type, uint32_t flags, std::initializer_list<std::vector<int16_t>> runs,
                   uint32_t per_vertex = 1, uint32_t skip = 0) {
    uint32_t shorts = 1;
    for (const auto& r : runs)
        shorts += 1 + static_cast<uint32_t>(r.size());
    im.u16(type | flags << 8);
    im.u16(shorts);
    im.u16(static_cast<uint32_t>(runs.size()) | skip << 14);
    for (const auto& r : runs) {
        im.u16(static_cast<uint16_t>(r.size() / (per_vertex + skip)));
        for (int16_t s : r)
            im.u16(static_cast<uint16_t>(s));
    }
}
inline void polygons_end(Image& im) {
    im.u16(0x00FF);
    im.align();
}

using CompileFn = sl_result (*)(const sl_ninja_source*, uint32_t, uint32_t, sl_ninja_model**);

#ifdef NINJA_TEST_ROUNDTRIP
// kit_ninja_store's (store_roundtrip.cpp): the model compiled, under both walks and with SL_NINJA_COMPILE_ALL_NODES,
// written and read back and checked against the compile's, then *model replaced by the one read of flags.
void roundtrip(const sl_ninja_source* source, uint32_t address, uint32_t flags, CompileFn compile,
               sl_ninja_model** model);
#endif

// A model compiled by sl_ninja_compile_chunk, or by compile; in kit_ninja_store, the same model written and read.
struct Compiled {
    sl_ninja_model* model = nullptr;
    sl_result result = SL_OK;
    Compiled(const sl_ninja_source* source, uint32_t address, uint32_t flags,
             CompileFn compile = sl_ninja_compile_chunk) {
        result = compile(source, address, flags, &model);
#ifdef NINJA_TEST_ROUNDTRIP
        if (result == SL_OK)
            roundtrip(source, address, flags, compile, &model);
#endif
    }
    ~Compiled() { sl_ninja_model_release(model); }
    sl_ninja_model_counts counts() const {
        sl_ninja_model_counts c{};
        CHECK_EQ(sl_ninja_model_get_counts(model, &c), SL_OK);
        return c;
    }
};

// A chunk model with a vertex list of four points in a square, and a polygon list of one 0x40 strip of them.
inline uint32_t square_model(Image& im, uint32_t strip_flags = 0) {
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, strip_flags, {{0, 1, 2, 3}});
    polygons_end(im);
    set_lists(im, m, v, p);
    return m;
}

} // namespace ninja_test
