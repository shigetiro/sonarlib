// SPDX-License-Identifier: GPL-3.0-or-later
// GX display-list decoding (display_list.h): a cursor over the list's commands, and a vertex reader driven by the
// vertex state's descriptor and formats.
#include <sonar/fmt/gx/display_list.h>

#include <sonar/endian.h>
#include <sonar/base/sized.h>

#include <bit>
#include <cstring>

namespace {

enum : uint32_t { none = 0, direct = 1, index8 = 2, index16 = 3 };
enum : uint32_t { type_u8 = 0, type_s8 = 1, type_u16 = 2, type_s16 = 3, type_f32 = 4 };
enum : uint32_t { rgb565 = 0, rgb8 = 1, rgbx8 = 2, rgba4 = 3, rgba6 = 4, rgba8 = 5 };

constexpr uint32_t bits(uint32_t v, uint32_t shift, uint32_t count) { return (v >> shift) & ((1u << count) - 1); }

class Cursor {
  public:
    Cursor(const uint8_t* data, size_t size) : data_(data), size_(size) {}
    size_t offset() const { return offset_; }
    bool has(size_t n) const { return size_ - offset_ >= n; }
    const uint8_t* take(size_t n) {
        if (!has(n))
            return nullptr;
        const uint8_t* p = data_ + offset_;
        offset_ += n;
        return p;
    }

  private:
    const uint8_t* data_;
    size_t size_;
    size_t offset_ = 0;
};

// How the descriptor delivers attribute a: NONE, DIRECT, INDEX8 or INDEX16. Matrix indices are only ever direct.
uint32_t delivery(const sl_gx_vertex_state& s, uint32_t a) {
    if (a <= 8)
        return bits(s.vcd_lo, a, 1);
    if (a <= SL_GX_VA_CLR1)
        return bits(s.vcd_lo, 9 + 2 * (a - SL_GX_VA_POS), 2);
    return bits(s.vcd_hi, 2 * (a - SL_GX_VA_TEX0), 2);
}

// An attribute's components in vertex format n: the count bit, the component type and the fraction bits.
struct Format {
    uint32_t count, type, frac;
};

Format format(const sl_gx_vertex_state& s, uint32_t n, uint32_t a) {
    const uint32_t va = s.vat_a[n], vb = s.vat_b[n], vc = s.vat_c[n];
    switch (a) {
    case SL_GX_VA_POS: return {bits(va, 0, 1), bits(va, 1, 3), bits(va, 4, 5)};
    case SL_GX_VA_NRM: return {bits(va, 9, 1), bits(va, 10, 3), 0};
    case SL_GX_VA_CLR0: return {bits(va, 13, 1), bits(va, 14, 3), 0};
    case SL_GX_VA_CLR1: return {bits(va, 17, 1), bits(va, 18, 3), 0};
    case SL_GX_VA_TEX0: return {bits(va, 21, 1), bits(va, 22, 3), bits(va, 25, 5)};
    case SL_GX_VA_TEX0 + 1: return {bits(vb, 0, 1), bits(vb, 1, 3), bits(vb, 4, 5)};
    case SL_GX_VA_TEX0 + 2: return {bits(vb, 9, 1), bits(vb, 10, 3), bits(vb, 13, 5)};
    case SL_GX_VA_TEX0 + 3: return {bits(vb, 18, 1), bits(vb, 19, 3), bits(vb, 22, 5)};
    case SL_GX_VA_TEX0 + 4: return {bits(vb, 27, 1), bits(vb, 28, 3), bits(vc, 0, 5)};
    case SL_GX_VA_TEX0 + 5: return {bits(vc, 5, 1), bits(vc, 6, 3), bits(vc, 9, 5)};
    case SL_GX_VA_TEX0 + 6: return {bits(vc, 14, 1), bits(vc, 15, 3), bits(vc, 18, 5)};
    default: return {bits(vc, 23, 1), bits(vc, 24, 3), bits(vc, 27, 5)};
    }
}

uint32_t component_size(uint32_t type) {
    switch (type) {
    case type_u8:
    case type_s8: return 1;
    case type_u16:
    case type_s16: return 2;
    case type_f32: return 4;
    default: return 0;
    }
}

uint32_t color_size(uint32_t type) {
    switch (type) {
    case rgb565:
    case rgba4: return 2;
    case rgb8:
    case rgba6: return 3;
    case rgbx8:
    case rgba8: return 4;
    default: return 0;
    }
}

float component(const uint8_t* p, uint32_t type, float scale) {
    switch (type) {
    case type_u8: return static_cast<float>(p[0]) * scale;
    case type_s8: return static_cast<float>(static_cast<int8_t>(p[0])) * scale;
    case type_u16: return static_cast<float>(sl_load_be16(p)) * scale;
    case type_s16: return static_cast<float>(static_cast<int16_t>(sl_load_be16(p))) * scale;
    default: return std::bit_cast<float>(sl_load_be32(p));
    }
}

uint8_t expand4(uint32_t v) { return static_cast<uint8_t>(v * 17); }
uint8_t expand5(uint32_t v) { return static_cast<uint8_t>((v << 3) | (v >> 2)); }
uint8_t expand6(uint32_t v) { return static_cast<uint8_t>((v << 2) | (v >> 4)); }

void color(const uint8_t* p, uint32_t type, uint8_t out[4]) {
    switch (type) {
    case rgb565: {
        const uint32_t v = sl_load_be16(p);
        out[0] = expand5(v >> 11);
        out[1] = expand6(bits(v, 5, 6));
        out[2] = expand5(v & 0x1F);
        out[3] = 255;
        return;
    }
    case rgb8:
    case rgbx8:
        out[0] = p[0];
        out[1] = p[1];
        out[2] = p[2];
        out[3] = 255;
        return;
    case rgba4: {
        const uint32_t v = sl_load_be16(p);
        for (int i = 0; i < 4; ++i)
            out[i] = expand4(bits(v, 12 - 4 * static_cast<uint32_t>(i), 4));
        return;
    }
    case rgba6: {
        const uint32_t v = uint32_t{p[0]} << 16 | uint32_t{p[1]} << 8 | p[2];
        for (int i = 0; i < 4; ++i)
            out[i] = expand6(bits(v, 18 - 6 * static_cast<uint32_t>(i), 6));
        return;
    }
    default: std::memcpy(out, p, 4); return;
    }
}

class Decoder {
  public:
    Decoder(sl_gx_vertex_state& state, const sl_gx_dl_callbacks* callbacks, sl_gx_vertex* scratch,
            uint32_t scratch_count)
        : state_(state), callbacks_(callbacks ? *callbacks : sl_gx_dl_callbacks{}), scratch_(scratch),
          scratch_count_(scratch_count) {}

    sl_gx_dl_result run(Cursor& in, size_t& failed) {
        while (in.has(1)) {
            failed = in.offset();
            const sl_gx_dl_result result = command(in);
            if (result != SL_GX_DL_OK)
                return result;
        }
        return SL_GX_DL_OK;
    }

  private:
    sl_gx_dl_result command(Cursor& in) {
        const size_t start = in.offset();
        const uint8_t op = *in.take(1);
        if (op == 0x00 || op == 0x48)
            return SL_GX_DL_OK; // NOP, invalidate the vertex cache
        if (op == 0x08) {
            const uint8_t* p = in.take(5);
            if (!p)
                return SL_GX_DL_TRUNCATED;
            return load_cp(p[0], sl_load_be32(p + 1));
        }
        if (op == 0x10) {
            const uint8_t* head = in.take(4);
            if (!head)
                return SL_GX_DL_TRUNCATED;
            const uint32_t count = sl_load_be16(head) + 1u;
            const uint8_t* values = in.take(size_t{count} * 4);
            if (!values)
                return SL_GX_DL_TRUNCATED;
            return stop_if(callbacks_.xf && callbacks_.xf(callbacks_.user, sl_load_be16(head + 2), values, count));
        }
        if (op == 0x20 || op == 0x28 || op == 0x30 || op == 0x38) {
            const uint8_t* p = in.take(4);
            if (!p)
                return SL_GX_DL_TRUNCATED;
            if (!callbacks_.xf_indexed)
                return SL_GX_DL_OK;
            const uint32_t array = 12u + (op - 0x20u) / 8u, index = sl_load_be16(p), word = sl_load_be16(p + 2);
            const uint32_t count = (word >> 12) + 1;
            const void* values = fetch(array, index, size_t{count} * 4, 0);
            if (!values)
                return SL_GX_DL_BAD_ADDRESS;
            return stop_if(callbacks_.xf_indexed(callbacks_.user, array, index, word & 0xFFF, values, count));
        }
        if (op == 0x61) {
            const uint8_t* p = in.take(4);
            if (!p)
                return SL_GX_DL_TRUNCATED;
            return stop_if(callbacks_.bp && callbacks_.bp(callbacks_.user, sl_load_be32(p)));
        }
        if (op == 0x40 && callbacks_.call) {
            const uint8_t* p = in.take(8);
            if (!p)
                return SL_GX_DL_TRUNCATED;
            return stop_if(callbacks_.call(callbacks_.user, sl_load_be32(p) & ~31u, sl_load_be32(p + 4) & ~31u));
        }
        if (op >= 0x80 && op <= 0xBF)
            return draw(in, op, start);
        if (op != 0x40 && callbacks_.unknown)
            return stop_if(callbacks_.unknown(callbacks_.user, op));
        return SL_GX_DL_BAD_OPCODE;
    }

    static sl_gx_dl_result stop_if(bool stop) { return stop ? SL_GX_DL_STOPPED : SL_GX_DL_OK; }

    sl_gx_dl_result load_cp(uint32_t reg, uint32_t value) {
        const uint32_t n = reg & 0xF;
        switch (reg & 0xF0) {
        case 0x30: state_.matrix_index_a = value; break;
        case 0x40: state_.matrix_index_b = value; break;
        case 0x50: state_.vcd_lo = value; break;
        case 0x60: state_.vcd_hi = value; break;
        case 0x70:
            if (n < 8)
                state_.vat_a[n] = value;
            break;
        case 0x80:
            if (n < 8)
                state_.vat_b[n] = value;
            break;
        case 0x90:
            if (n < 8)
                state_.vat_c[n] = value;
            break;
        case 0xA0: state_.array_base[n] = value; break;
        case 0xB0: state_.array_stride[n] = value; break;
        default: break;
        }
        return stop_if(callbacks_.cp && callbacks_.cp(callbacks_.user, reg, value));
    }

    // size bytes of array element index, offset bytes into it.
    const uint8_t* fetch(uint32_t array, uint32_t index, size_t size, size_t offset) const {
        if (!callbacks_.memory)
            return nullptr;
        const uint64_t address =
            uint64_t{state_.array_base[array]} + uint64_t{index} * state_.array_stride[array] + offset;
        if (address > UINT32_MAX)
            return nullptr;
        return static_cast<const uint8_t*>(callbacks_.memory(callbacks_.user, static_cast<uint32_t>(address), size));
    }

    // An attribute's bytes for this vertex: in the list, or in its array through the index in the list.
    sl_gx_dl_result source(Cursor& in, uint32_t a, uint32_t how, size_t size, size_t offset, const uint8_t*& out) {
        if (how == direct) {
            out = in.take(size);
            return out ? SL_GX_DL_OK : SL_GX_DL_TRUNCATED;
        }
        const uint8_t* p = in.take(how == index8 ? 1 : 2);
        if (!p)
            return SL_GX_DL_TRUNCATED;
        const uint32_t index = how == index8 ? p[0] : sl_load_be16(p);
        out = fetch(a - SL_GX_VA_POS, index, size, offset);
        return out ? SL_GX_DL_OK : SL_GX_DL_BAD_ADDRESS;
    }

    sl_gx_dl_result vertex(Cursor& in, uint32_t n, sl_gx_vertex& v) {
        v = sl_gx_vertex{};
        const uint32_t ma = state_.matrix_index_a, mb = state_.matrix_index_b;
        v.position_matrix = static_cast<uint8_t>(bits(ma, 0, 6));
        for (uint32_t t = 0; t < 8; ++t)
            v.texture_matrix[t] = static_cast<uint8_t>(t < 4 ? bits(ma, 6 * (t + 1), 6) : bits(mb, 6 * (t - 4), 6));
        for (uint32_t a = 0; a <= 8; ++a) {
            if (!delivery(state_, a))
                continue;
            const uint8_t* p = in.take(1);
            if (!p)
                return SL_GX_DL_TRUNCATED;
            const auto index = static_cast<uint8_t>(p[0] & 0x3F);
            if (a == 0) {
                v.position_matrix = index;
            } else {
                v.texture_matrix[a - 1] = index;
            }
        }
        for (uint32_t a = SL_GX_VA_POS; a < SL_GX_VA_COUNT; ++a) {
            const uint32_t how = delivery(state_, a);
            if (how == none)
                continue;
            const Format f = format(state_, n, a);
            if (a == SL_GX_VA_CLR0 || a == SL_GX_VA_CLR1) {
                const uint32_t size = color_size(f.type);
                if (size == 0)
                    return SL_GX_DL_BAD_FORMAT;
                const uint8_t* p = nullptr;
                if (const sl_gx_dl_result r = source(in, a, how, size, 0, p); r != SL_GX_DL_OK)
                    return r;
                color(p, f.type, v.color[a - SL_GX_VA_CLR0]);
                continue;
            }
            const uint32_t csize = component_size(f.type);
            if (csize == 0)
                return SL_GX_DL_BAD_FORMAT;
            if (a == SL_GX_VA_NRM) {
                // Normals' fractions are fixed: 6 bits for 8-bit components, 14 for 16-bit.
                const float scale = csize == 1 ? 1.0f / 64 : 1.0f / 16384;
                float* targets[3] = {v.normal, v.binormal, v.tangent};
                const uint32_t vectors = f.count ? 3 : 1;
                const bool index3 = vectors == 3 && how != direct && bits(state_.vat_a[n], 31, 1);
                const uint8_t* p = nullptr;
                for (uint32_t i = 0; i < vectors; ++i) {
                    // Three indices pick each vector of the element on its own; one picks all three.
                    if (i == 0 || index3) {
                        const size_t size = size_t{csize} * 3 * (index3 ? 1 : vectors);
                        if (const sl_gx_dl_result r = source(in, a, how, size, index3 ? size * i : 0, p);
                            r != SL_GX_DL_OK) {
                            return r;
                        }
                    }
                    const uint8_t* vector = index3 ? p : p + size_t{csize} * 3 * i;
                    for (uint32_t c = 0; c < 3; ++c)
                        targets[i][c] = component(vector + csize * c, f.type, scale);
                }
                continue;
            }
            const uint32_t components = a == SL_GX_VA_POS ? 2 + f.count : 1 + f.count;
            const float scale = 1.0f / static_cast<float>(1u << f.frac);
            const uint8_t* p = nullptr;
            if (const sl_gx_dl_result r = source(in, a, how, size_t{csize} * components, 0, p); r != SL_GX_DL_OK)
                return r;
            float* out = a == SL_GX_VA_POS ? v.position : v.texcoord[a - SL_GX_VA_TEX0];
            for (uint32_t c = 0; c < components; ++c)
                out[c] = component(p + csize * c, f.type, scale);
        }
        return SL_GX_DL_OK;
    }

    sl_gx_dl_result draw(Cursor& in, uint8_t op, size_t start) {
        const uint8_t* p = in.take(2);
        if (!p)
            return SL_GX_DL_TRUNCATED;
        const uint32_t count = sl_load_be16(p), n = op & 7u;
        if (count > scratch_count_)
            return SL_GX_DL_TOO_MANY_VERTICES;
        for (uint32_t i = 0; i < count; ++i)
            if (const sl_gx_dl_result r = vertex(in, n, scratch_[i]); r != SL_GX_DL_OK)
                return r;
        if (!callbacks_.draw)
            return SL_GX_DL_OK;
        sl_gx_draw d{};
        d.primitive = static_cast<sl_gx_primitive>(op & 0xF8u);
        d.format = n;
        for (uint32_t a = 0; a < SL_GX_VA_COUNT; ++a)
            if (delivery(state_, a))
                d.attributes |= 1u << a;
        if (delivery(state_, SL_GX_VA_NRM))
            d.normals = format(state_, n, SL_GX_VA_NRM).count ? 3 : 1;
        d.vertex_count = count;
        d.vertices = scratch_;
        d.bytes = p - 1;
        d.size = in.offset() - start;
        return stop_if(callbacks_.draw(callbacks_.user, &d));
    }

    sl_gx_vertex_state& state_;
    sl_gx_dl_callbacks callbacks_;
    sl_gx_vertex* scratch_;
    uint32_t scratch_count_;
};

} // namespace

sl_gx_dl_result sl_gx_dl_decode(const void* list, size_t size, sl_gx_vertex_state* state,
                                const sl_gx_dl_callbacks* callbacks, sl_gx_vertex* scratch, uint32_t scratch_count,
                                size_t* error_offset) {
    size_t failed = 0;
    sl_gx_dl_result result = SL_GX_DL_INVALID_ARGUMENT;
    sl_gx_dl_callbacks scratch_callbacks;
    const bool sized = !callbacks || (callbacks = SL_SIZED_READ(sl_gx_dl_callbacks, callbacks, &scratch_callbacks));
    if (sized && state && (list || size == 0) && (scratch || scratch_count == 0)) {
        Cursor in(static_cast<const uint8_t*>(list), size);
        result = Decoder(*state, callbacks, scratch, scratch_count).run(in, failed);
    }
    if (result != SL_GX_DL_OK && error_offset)
        *error_offset = failed;
    return result;
}

uint32_t sl_gx_triangulate_count(sl_gx_primitive primitive, uint32_t vertex_count) {
    switch (primitive) {
    case SL_GX_QUADS:
    case SL_GX_QUADS2: return vertex_count / 4 * 6;
    case SL_GX_TRIANGLES: return vertex_count / 3 * 3;
    case SL_GX_TRIANGLE_STRIP:
    case SL_GX_TRIANGLE_FAN: return vertex_count < 3 ? 0 : (vertex_count - 2) * 3;
    case SL_GX_LINES: return vertex_count / 2 * 2;
    case SL_GX_LINE_STRIP: return vertex_count < 2 ? 0 : (vertex_count - 1) * 2;
    case SL_GX_POINTS: return vertex_count;
    }
    return 0;
}

uint32_t sl_gx_triangulate(sl_gx_primitive primitive, uint32_t vertex_count, uint32_t first, uint32_t* out,
                           uint32_t out_count) {
    const uint32_t count = sl_gx_triangulate_count(primitive, vertex_count);
    if (count == 0 || !out || out_count < count)
        return 0;
    uint32_t* o = out;
    const auto emit = [&](uint32_t a, uint32_t b, uint32_t c) {
        *o++ = first + a;
        *o++ = first + b;
        *o++ = first + c;
    };
    switch (primitive) {
    case SL_GX_QUADS:
    case SL_GX_QUADS2:
        for (uint32_t q = 0; q + 4 <= vertex_count; q += 4) {
            emit(q, q + 1, q + 2);
            emit(q, q + 2, q + 3);
        }
        break;
    case SL_GX_TRIANGLE_STRIP:
        // Every second triangle swaps its last two vertices, so all keep the first one's winding.
        for (uint32_t k = 0; k + 2 < vertex_count; ++k) {
            if (k & 1) {
                emit(k, k + 2, k + 1);
            } else {
                emit(k, k + 1, k + 2);
            }
        }
        break;
    case SL_GX_TRIANGLE_FAN:
        for (uint32_t i = 2; i < vertex_count; ++i)
            emit(0, i - 1, i);
        break;
    case SL_GX_LINE_STRIP:
        for (uint32_t i = 1; i < vertex_count; ++i) {
            *o++ = first + i - 1;
            *o++ = first + i;
        }
        break;
    case SL_GX_TRIANGLES:
    case SL_GX_LINES:
    case SL_GX_POINTS:
        for (uint32_t i = 0; i < count; ++i)
            *o++ = first + i;
        break;
    }
    return count;
}

const char* sl_gx_dl_result_string(sl_gx_dl_result result) {
    switch (result) {
    case SL_GX_DL_OK: return "ok";
    case SL_GX_DL_STOPPED: return "a callback stopped the decode";
    case SL_GX_DL_TRUNCATED: return "a command runs past the list's end";
    case SL_GX_DL_BAD_OPCODE: return "an opcode GX does not define";
    case SL_GX_DL_BAD_FORMAT: return "an attribute format GX does not define";
    case SL_GX_DL_BAD_ADDRESS: return "the memory callback refused an array element";
    case SL_GX_DL_TOO_MANY_VERTICES: return "a draw has more vertices than the scratch holds";
    case SL_GX_DL_INVALID_ARGUMENT: return "invalid argument";
    }
    return "unknown result";
}
