// SPDX-License-Identifier: GPL-3.0-or-later
// GX display-list decoding (display_list.h): register writes and the vertex state they change, direct and indexed
// attributes in every component and color format, normal-binormal-tangent triples, matrix indices, the errors
// that stop a decode, a FIFO stream's calls and unknown opcodes, and triangulating each primitive.
#include <sonar/fmt/gx/display_list.h>

#include "sl_test.hpp"

#include <bit>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_gx_display_list_c(void);

namespace {

// Display-list bytes, big-endian.
struct List {
    std::vector<uint8_t> bytes;

    List& u8(uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v));
        return *this;
    }
    List& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    List& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    List& f32(float v) { return u32(std::bit_cast<uint32_t>(v)); }
    List& cp(uint32_t reg, uint32_t value) { return u8(0x08).u8(reg).u32(value); }
    List& bp(uint32_t value) { return u8(0x61).u32(value); }
    List& draw(uint32_t primitive, uint32_t format, uint32_t count) { return u8(primitive | format).u16(count); }
};

// GameCube memory from base: arrays live here.
struct Memory {
    uint32_t base = 0x80001000;
    std::vector<uint8_t> bytes;
};

const void* memory(void* user, uint32_t address, size_t size) {
    const auto* m = static_cast<const Memory*>(user);
    if (address < m->base || address - m->base > m->bytes.size() || m->bytes.size() - (address - m->base) < size)
        return nullptr;
    return m->bytes.data() + (address - m->base);
}

// What a decode reported.
struct Seen {
    Memory memory;
    std::vector<sl_gx_draw> draws;
    std::vector<std::vector<sl_gx_vertex>> vertices;
    std::vector<uint32_t> bp;
    std::vector<std::pair<uint32_t, uint32_t>> cp;
    std::vector<std::vector<uint32_t>> xf; // address, then the values
    int stop_after = -1;                   // draws to see before stopping
    // A FIFO stream's calls and unknown opcodes, when decoded with fifo_callbacks().
    std::vector<std::pair<uint32_t, uint32_t>> calls;
    std::vector<uint32_t> unknown;
    sl_gx_vertex_state* state = nullptr; // calls decode the called list from memory into this state
};

sl_gx_dl_callbacks callbacks(Seen& seen) {
    sl_gx_dl_callbacks c{};
    c.user = &seen;
    c.memory = [](void* user, uint32_t address, size_t size) {
        return memory(&static_cast<Seen*>(user)->memory, address, size);
    };
    c.draw = [](void* user, const sl_gx_draw* draw) {
        auto& s = *static_cast<Seen*>(user);
        s.draws.push_back(*draw);
        s.vertices.emplace_back(draw->vertices, draw->vertices + draw->vertex_count);
        return s.stop_after >= 0 && static_cast<int>(s.draws.size()) >= s.stop_after ? 1 : 0;
    };
    c.bp = [](void* user, uint32_t value) {
        static_cast<Seen*>(user)->bp.push_back(value);
        return 0;
    };
    c.cp = [](void* user, uint32_t reg, uint32_t value) {
        static_cast<Seen*>(user)->cp.emplace_back(reg, value);
        return 0;
    };
    c.xf = [](void* user, uint32_t address, const void* values, uint32_t count) {
        std::vector<uint32_t> load{address};
        for (uint32_t i = 0; i < count; ++i) {
            const auto* p = static_cast<const uint8_t*>(values) + 4 * i;
            load.push_back(uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3]);
        }
        static_cast<Seen*>(user)->xf.push_back(load);
        return 0;
    };
    c.xf_indexed = [](void* user, uint32_t array, uint32_t index, uint32_t address, const void* values,
                      uint32_t count) {
        std::vector<uint32_t> load{0xF000 | array << 8 | index, address};
        for (uint32_t i = 0; i < count; ++i)
            load.push_back(static_cast<const uint8_t*>(values)[4 * i + 3]);
        static_cast<Seen*>(user)->xf.push_back(load);
        return 0;
    };
    return c;
}

sl_gx_dl_result decode(const List& list, sl_gx_vertex_state& state, Seen& seen, size_t* offset = nullptr,
                       uint32_t scratch = 64) {
    std::vector<sl_gx_vertex> vertices(scratch);
    const sl_gx_dl_callbacks c = callbacks(seen);
    return sl_gx_dl_decode(list.bytes.data(), list.bytes.size(), &state, &c, vertices.data(), scratch, offset);
}

// The callbacks a FIFO stream needs besides a display list's: calls and unknown opcodes, an unknown 0xFF stopping.
sl_gx_dl_callbacks fifo_callbacks(Seen& seen) {
    sl_gx_dl_callbacks c = callbacks(seen);
    c.call = [](void* user, uint32_t address, uint32_t size) {
        auto& s = *static_cast<Seen*>(user);
        s.calls.emplace_back(address, size);
        if (!s.state)
            return 0;
        const void* list = memory(&s.memory, address, size);
        std::vector<sl_gx_vertex> vertices(64);
        const sl_gx_dl_callbacks inner = callbacks(s);
        return list && sl_gx_dl_decode(list, size, s.state, &inner, vertices.data(), 64, nullptr) == SL_GX_DL_OK ? 0
                                                                                                                 : 1;
    };
    c.unknown = [](void* user, uint32_t opcode) {
        static_cast<Seen*>(user)->unknown.push_back(opcode);
        return opcode == 0xFF ? 1 : 0;
    };
    return c;
}

sl_gx_dl_result decode_fifo(const List& list, sl_gx_vertex_state& state, Seen& seen, size_t* offset = nullptr) {
    std::vector<sl_gx_vertex> vertices(64);
    const sl_gx_dl_callbacks c = fifo_callbacks(seen);
    return sl_gx_dl_decode(list.bytes.data(), list.bytes.size(), &state, &c, vertices.data(), 64, offset);
}

// Vertex descriptor and format bits.
constexpr uint32_t direct = 1, index8 = 2, index16 = 3;
constexpr uint32_t vcd_pos(uint32_t how) { return how << 9; }
constexpr uint32_t vcd_nrm(uint32_t how) { return how << 11; }
constexpr uint32_t vcd_clr(int n, uint32_t how) { return how << (13 + 2 * n); }
constexpr uint32_t vcd_tex(int n, uint32_t how) { return how << (2 * n); }
enum : uint32_t { u8 = 0, s8 = 1, u16 = 2, s16 = 3, f32 = 4 };
constexpr uint32_t vat_pos(uint32_t xyz, uint32_t type, uint32_t frac) { return xyz | type << 1 | frac << 4; }
constexpr uint32_t vat_nrm(uint32_t nbt, uint32_t type) { return nbt << 9 | type << 10; }
constexpr uint32_t vat_clr(int n, uint32_t type) { return 1u << (13 + 4 * n) | type << (14 + 4 * n); }
constexpr uint32_t vat_tex0(uint32_t st, uint32_t type, uint32_t frac) { return st << 21 | type << 22 | frac << 25; }

bool near(float a, float b) { return a - b < 1e-6f && b - a < 1e-6f; }

} // namespace

TEST_CASE("gx display list: register writes reach the callbacks, CP ones the vertex state") {
    Seen seen;
    seen.memory.bytes.resize(64);
    seen.memory.bytes[16 * 2 + 3] = 0x77; // indexed XF load A's element 2, of stride 16
    sl_gx_vertex_state state{};
    state.array_base[12] = seen.memory.base;
    state.array_stride[12] = 16;
    List list;
    list.u8(0x00).bp(0x41000123).cp(0x50, 0x200).cp(0x72, 0x5).cp(0xA3, 0x1234).cp(0x30, 0x3F).u8(0x48);
    list.u8(0x10).u16(1).u16(0x1008).u32(0xAABBCCDD).u32(0x11223344);
    list.u8(0x20).u16(2).u16(0x1000 | 0x020); // 2 registers from 0x020
    list.u8(0x00).u8(0x00);
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);

    CHECK_EQ(state.vcd_lo, 0x200u);
    CHECK_EQ(state.vat_a[2], 0x5u);
    CHECK_EQ(state.array_base[3], 0x1234u);
    CHECK_EQ(state.matrix_index_a, 0x3Fu);
    REQUIRE_EQ(seen.bp.size(), size_t{1});
    CHECK_EQ(seen.bp[0], 0x41000123u);
    REQUIRE_EQ(seen.cp.size(), size_t{4});
    CHECK_EQ(seen.cp[1].first, 0x72u);
    CHECK_EQ(seen.cp[1].second, 0x5u);
    REQUIRE_EQ(seen.xf.size(), size_t{2});
    CHECK(seen.xf[0] == (std::vector<uint32_t>{0x1008, 0xAABBCCDD, 0x11223344}));
    CHECK(seen.xf[1] == (std::vector<uint32_t>{0xFC02, 0x020, 0x77, 0}));
    CHECK(seen.draws.empty());
}

TEST_CASE("gx display list: direct vertices decode in the list's own vertex state") {
    Seen seen;
    sl_gx_vertex_state state{};
    List list;
    list.cp(0x50, vcd_pos(direct) | vcd_clr(0, direct)).cp(0x75, vat_pos(1, f32, 0) | vat_clr(0, 5));
    const size_t start = list.bytes.size();
    list.draw(0x90, 5, 3);
    for (int i = 0; i < 3; ++i)
        list.f32(1.0f + static_cast<float>(i)).f32(-2.0f).f32(0.5f).u32(0x10203040u + static_cast<uint32_t>(i));
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);

    REQUIRE_EQ(seen.draws.size(), size_t{1});
    const sl_gx_draw& d = seen.draws[0];
    CHECK_EQ(d.primitive, SL_GX_TRIANGLES);
    CHECK_EQ(d.format, 5u);
    CHECK_EQ(d.attributes, 1u << SL_GX_VA_POS | 1u << SL_GX_VA_CLR0);
    CHECK_EQ(d.normals, 0u);
    CHECK_EQ(d.vertex_count, 3u);
    CHECK(d.bytes == list.bytes.data() + start);
    CHECK_EQ(d.size, size_t{3 + 3 * 16});
    const auto& v = seen.vertices[0];
    CHECK(near(v[2].position[0], 3.0f));
    CHECK(near(v[2].position[1], -2.0f));
    CHECK(near(v[2].position[2], 0.5f));
    CHECK_EQ(v[1].color[0][0], 0x10);
    CHECK_EQ(v[1].color[0][3], 0x41);
    CHECK_EQ(v[1].color[1][0], 0); // CLR1 is absent
}

TEST_CASE("gx display list: fixed-point components scale by their fraction bits") {
    Seen seen;
    sl_gx_vertex_state state{};
    state.vcd_lo = vcd_pos(direct) | vcd_nrm(direct);
    state.vcd_hi = vcd_tex(0, direct);
    state.vat_a[3] = vat_pos(0, s16, 8) | vat_nrm(0, s8) | vat_tex0(0, u8, 2);
    state.vat_a[4] = vat_pos(1, u8, 0) | vat_nrm(0, s16) | vat_tex0(1, s16, 15);
    List list;
    list.draw(0xB8, 3, 1).u16(0x0180).u16(0xFF00).u8(64).u8(0xE0).u8(0).u8(6);
    list.draw(0xB8, 4, 1).u8(1).u8(2).u8(255).u16(0x4000).u16(0xE000).u16(0).u16(0x8000).u16(0x4000);
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);
    REQUIRE_EQ(seen.vertices.size(), size_t{2});

    const sl_gx_vertex& a = seen.vertices[0][0];
    CHECK(near(a.position[0], 1.5f));
    CHECK(near(a.position[1], -1.0f));
    CHECK(near(a.position[2], 0.0f)); // XY
    CHECK(near(a.normal[0], 1.0f));   // 8-bit normals have 6 fraction bits
    CHECK(near(a.normal[1], -0.5f));
    CHECK(near(a.texcoord[0][0], 1.5f));
    CHECK(near(a.texcoord[0][1], 0.0f)); // S only
    const sl_gx_vertex& b = seen.vertices[1][0];
    CHECK(near(b.position[2], 255.0f));
    CHECK(near(b.normal[0], 1.0f)); // 16-bit normals have 14
    CHECK(near(b.normal[1], -0.5f));
    CHECK(near(b.texcoord[0][0], -1.0f));
    CHECK(near(b.texcoord[0][1], 0.5f));
}

TEST_CASE("gx display list: every color format decodes to RGBA8") {
    Seen seen;
    sl_gx_vertex_state state{};
    state.vcd_lo = vcd_pos(direct) | vcd_clr(0, direct) | vcd_clr(1, direct);
    for (uint32_t n = 0; n < 3; ++n) {
        state.vat_a[n] = vat_pos(0, u8, 0) | vat_clr(0, 2 * n) | vat_clr(1, 2 * n + 1);
    }
    List list;
    list.draw(0xB8, 0, 1).u16(0).u16(0xF800).u8(1).u8(2).u8(3);              // RGB565, RGB8
    list.draw(0xB8, 1, 1).u16(0).u32(0x0A0B0CFF).u16(0x1234);                // RGBX8, RGBA4
    list.draw(0xB8, 2, 1).u16(0).u8(0xFC).u8(0x08).u8(0x01).u32(0x01020304); // RGBA6, RGBA8
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);
    REQUIRE_EQ(seen.vertices.size(), size_t{3});
    const auto rgba = [&](size_t draw, int n) {
        const uint8_t* c = seen.vertices[draw][0].color[n];
        return std::vector<int>{c[0], c[1], c[2], c[3]};
    };
    CHECK(rgba(0, 0) == (std::vector<int>{255, 0, 0, 255}));
    CHECK(rgba(0, 1) == (std::vector<int>{1, 2, 3, 255}));
    CHECK(rgba(1, 0) == (std::vector<int>{10, 11, 12, 255}));
    CHECK(rgba(1, 1) == (std::vector<int>{0x11, 0x22, 0x33, 0x44}));
    CHECK(rgba(2, 0) == (std::vector<int>{255, 0, 130, 4}));
    CHECK(rgba(2, 1) == (std::vector<int>{1, 2, 3, 4}));
}

TEST_CASE("gx display list: indexed attributes read their arrays into unified vertices") {
    Seen seen;
    auto& bytes = seen.memory.bytes;
    bytes.resize(512);
    const uint32_t base = seen.memory.base;
    // Positions at 0, 3 bytes apart in a stride of 4; colors at 64; normal triples at 128, 18 bytes each.
    for (int i = 0; i < 8; ++i) {
        bytes[size_t(4 * i)] = static_cast<uint8_t>(i);
        bytes[size_t(4 * i + 1)] = static_cast<uint8_t>(10 + i);
        bytes[size_t(4 * i + 2)] = static_cast<uint8_t>(20 + i);
    }
    bytes[64 + 2 * 3] = 0x07; // color 3: green
    bytes[64 + 2 * 3 + 1] = 0xE0;
    const auto put_s16 = [&](size_t at, int v) {
        bytes[at] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
        bytes[at + 1] = static_cast<uint8_t>(v);
    };
    // Component c of element e is 1000 e + 100 (vector) + (axis), so each names its place.
    for (int e = 0; e < 4; ++e)
        for (int c = 0; c < 9; ++c)
            put_s16(128 + size_t(18 * e + 2 * c), 1000 * e + 100 * (c / 3) + c % 3);

    sl_gx_vertex_state state{};
    state.vcd_lo = vcd_pos(index16) | vcd_nrm(index8) | vcd_clr(1, index8);
    state.vat_a[0] = vat_pos(1, u8, 0) | vat_nrm(1, s16) | vat_clr(1, 0);
    state.array_base[0] = base;
    state.array_stride[0] = 4;
    state.array_base[1] = base + 128;
    state.array_stride[1] = 18;
    state.array_base[3] = base + 64;
    state.array_stride[3] = 2;
    List list;
    list.draw(0x98, 0, 2).u16(5).u8(1).u8(3).u16(2).u8(0).u8(0);
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);
    REQUIRE_EQ(seen.vertices.size(), size_t{1});
    const auto& v = seen.vertices[0];
    CHECK(near(v[0].position[0], 5.0f));
    CHECK(near(v[0].position[1], 15.0f));
    CHECK(near(v[0].position[2], 25.0f));
    CHECK(near(v[1].position[1], 12.0f));
    CHECK_EQ(seen.draws[0].normals, 3u);
    // One index picks a whole triple: element 1's normal, binormal and tangent.
    CHECK(near(v[0].normal[0], 1000 / 16384.0f));
    CHECK(near(v[0].binormal[0], 1100 / 16384.0f));
    CHECK(near(v[0].tangent[1], 1201 / 16384.0f));
    CHECK(near(v[1].tangent[2], 202 / 16384.0f));
    CHECK_EQ(v[0].color[1][1], 255);
    CHECK_EQ(v[1].color[1][1], 0);

    // With NORMALINDEX3, three indices pick each vector of their own elements.
    state.vat_a[0] |= 1u << 31;
    List three;
    three.draw(0x98, 0, 1).u16(0).u8(0).u8(1).u8(3).u8(0);
    Seen again;
    again.memory = seen.memory;
    REQUIRE_EQ(decode(three, state, again), SL_GX_DL_OK);
    const sl_gx_vertex& t = again.vertices[0][0];
    CHECK(near(t.normal[1], 1 / 16384.0f));
    CHECK(near(t.binormal[0], 1100 / 16384.0f)); // element 1's binormal
    CHECK(near(t.tangent[1], 3201 / 16384.0f));  // element 3's tangent
}

TEST_CASE("gx display list: matrix indices come from the vertex, else the vertex state") {
    Seen seen;
    sl_gx_vertex_state state{};
    state.vcd_lo = 1u | 1u << 2 | vcd_pos(direct); // PNMTXIDX and TEX1MTXIDX
    state.vat_a[0] = vat_pos(0, u8, 0);
    state.matrix_index_a = 3 | 30u << 6 | 31u << 12 | 32u << 18 | 33u << 24;
    state.matrix_index_b = 34 | 35u << 6 | 36u << 12 | 37u << 18;
    List list;
    list.draw(0xB8, 0, 1).u8(0xC6).u8(45).u8(0).u8(0);
    REQUIRE_EQ(decode(list, state, seen), SL_GX_DL_OK);
    const sl_gx_vertex& v = seen.vertices[0][0];
    CHECK_EQ(v.position_matrix, 6); // the low 6 bits
    CHECK_EQ(v.texture_matrix[0], 30);
    CHECK_EQ(v.texture_matrix[1], 45);
    CHECK_EQ(v.texture_matrix[3], 33);
    CHECK_EQ(v.texture_matrix[7], 37);
    CHECK_EQ(seen.draws[0].attributes, 1u | 1u << 2 | 1u << SL_GX_VA_POS);
}

TEST_CASE("gx display list: errors stop the decode at the failing command") {
    sl_gx_vertex_state state{};
    state.vcd_lo = vcd_pos(index8);
    state.vat_a[0] = vat_pos(0, u8, 0);
    size_t offset = 99;
    {
        Seen seen;
        List list;
        list.u8(0x00).u8(0x41);
        CHECK_EQ(decode(list, state, seen, &offset), SL_GX_DL_BAD_OPCODE);
        CHECK_EQ(offset, size_t{1});
    }
    {
        Seen seen; // CALL_DL: GX does not nest display lists
        List list;
        list.u8(0x40).u32(0).u32(32);
        CHECK_EQ(decode(list, state, seen, &offset), SL_GX_DL_BAD_OPCODE);
        CHECK_EQ(offset, size_t{0});
    }
    {
        Seen seen;
        List list;
        list.bp(0).u8(0x10).u16(3).u16(0x1000).u32(0);
        CHECK_EQ(decode(list, state, seen, &offset), SL_GX_DL_TRUNCATED);
        CHECK_EQ(offset, size_t{5});
        CHECK_EQ(seen.bp.size(), size_t{1});
    }
    {
        Seen seen; // index 3 of an array that holds 2
        seen.memory.bytes.resize(4);
        sl_gx_vertex_state s = state;
        s.array_base[0] = seen.memory.base;
        s.array_stride[0] = 2;
        List list;
        list.draw(0xB8, 0, 2).u8(1).u8(3);
        CHECK_EQ(decode(list, s, seen, &offset), SL_GX_DL_BAD_ADDRESS);
        CHECK_EQ(offset, size_t{0});
        list.bytes[4] = 0;
        CHECK_EQ(decode(list, s, seen), SL_GX_DL_OK);
        CHECK_EQ(decode(list, s, seen, nullptr, 1), SL_GX_DL_TOO_MANY_VERTICES);
    }
    {
        Seen seen;
        sl_gx_vertex_state s = state;
        s.vcd_lo = vcd_pos(direct);
        s.vat_a[0] = vat_pos(0, 5, 0);
        List list;
        list.draw(0xB8, 0, 1).u8(0).u8(0);
        CHECK_EQ(decode(list, s, seen), SL_GX_DL_BAD_FORMAT);
    }
    {
        Seen seen; // a callback stops it after the first draw
        seen.stop_after = 1;
        sl_gx_vertex_state s{};
        List list;
        list.draw(0xB8, 0, 0).draw(0xB8, 0, 0);
        CHECK_EQ(decode(list, s, seen, &offset), SL_GX_DL_STOPPED);
        CHECK_EQ(offset, size_t{0});
        CHECK_EQ(seen.draws.size(), size_t{1});
    }
    sl_gx_vertex scratch{};
    CHECK_EQ(sl_gx_dl_decode(nullptr, 0, &state, nullptr, &scratch, 1, nullptr), SL_GX_DL_OK);
    CHECK_EQ(sl_gx_dl_decode(nullptr, 4, &state, nullptr, &scratch, 1, nullptr), SL_GX_DL_INVALID_ARGUMENT);
    const uint8_t nop = 0;
    CHECK_EQ(sl_gx_dl_decode(&nop, 1, nullptr, nullptr, &scratch, 1, nullptr), SL_GX_DL_INVALID_ARGUMENT);
    CHECK_EQ(sl_gx_dl_decode(&nop, 1, &state, nullptr, nullptr, 1, nullptr), SL_GX_DL_INVALID_ARGUMENT);
}

TEST_CASE("gx display list: a FIFO stream's calls and unknown opcodes reach their callbacks") {
    sl_gx_vertex_state state{};
    state.vat_a[0] = vat_pos(0, u8, 0);
    {
        // The called list turns on direct positions, which the stream's draw after the call then reads.
        Seen seen;
        List called;
        called.cp(0x50, vcd_pos(direct));
        called.bytes.resize(32);
        seen.memory.bytes = called.bytes;
        seen.state = &state;
        List list;
        list.u8(0x44).u8(0x01).u8(0x40).u32(seen.memory.base + 0x1F).u32(0x3F).bp(0x45000002);
        list.draw(0xB8, 0, 1).u8(7).u8(8);
        REQUIRE_EQ(decode_fifo(list, state, seen), SL_GX_DL_OK);
        CHECK((seen.unknown == std::vector<uint32_t>{0x44, 0x01}));
        REQUIRE_EQ(seen.calls.size(), size_t{1});
        CHECK_EQ(seen.calls[0].first, seen.memory.base); // rounded down to 32 bytes
        CHECK_EQ(seen.calls[0].second, 32u);
        CHECK((seen.bp == std::vector<uint32_t>{0x45000002}));
        REQUIRE_EQ(seen.vertices.size(), size_t{1});
        CHECK_EQ(seen.vertices[0][0].position[1], 8.0f);
    }
    size_t offset = 99;
    {
        Seen seen; // an unknown callback returning nonzero stops at its opcode
        List list;
        list.u8(0x00).u8(0xFF).u8(0x41);
        CHECK_EQ(decode_fifo(list, state, seen, &offset), SL_GX_DL_STOPPED);
        CHECK_EQ(offset, size_t{1});
        CHECK((seen.unknown == std::vector<uint32_t>{0xFF}));
    }
    {
        Seen seen; // a call's 8 bytes must all be there
        List list;
        list.u8(0x40).u32(0).u16(0);
        CHECK_EQ(decode_fifo(list, state, seen, &offset), SL_GX_DL_TRUNCATED);
        CHECK_EQ(offset, size_t{0});
        CHECK(seen.calls.empty());
    }
    {
        Seen seen; // without a call callback, CALL_DL is not skipped as an unknown opcode
        sl_gx_dl_callbacks c = fifo_callbacks(seen);
        c.call = nullptr;
        List list;
        list.u8(0x40).u32(0).u32(32);
        CHECK_EQ(sl_gx_dl_decode(list.bytes.data(), list.bytes.size(), &state, &c, nullptr, 0, &offset),
                 SL_GX_DL_BAD_OPCODE);
        CHECK(seen.unknown.empty());
    }
}

TEST_CASE("gx display list: primitives triangulate keeping GX's winding") {
    std::vector<uint32_t> out(32);
    const auto run = [&](sl_gx_primitive p, uint32_t count, uint32_t first = 0) {
        const uint32_t n = sl_gx_triangulate(p, count, first, out.data(), static_cast<uint32_t>(out.size()));
        CHECK_EQ(n, sl_gx_triangulate_count(p, count));
        return std::vector<uint32_t>(out.begin(), out.begin() + n);
    };
    CHECK(run(SL_GX_QUADS, 8, 10) == (std::vector<uint32_t>{10, 11, 12, 10, 12, 13, 14, 15, 16, 14, 16, 17}));
    CHECK(run(SL_GX_QUADS2, 5) == (std::vector<uint32_t>{0, 1, 2, 0, 2, 3}));
    CHECK(run(SL_GX_TRIANGLES, 7) == (std::vector<uint32_t>{0, 1, 2, 3, 4, 5}));
    CHECK(run(SL_GX_TRIANGLE_STRIP, 5) == (std::vector<uint32_t>{0, 1, 2, 1, 3, 2, 2, 3, 4}));
    CHECK(run(SL_GX_TRIANGLE_FAN, 5) == (std::vector<uint32_t>{0, 1, 2, 0, 2, 3, 0, 3, 4}));
    CHECK(run(SL_GX_LINES, 5) == (std::vector<uint32_t>{0, 1, 2, 3}));
    CHECK(run(SL_GX_LINE_STRIP, 3, 4) == (std::vector<uint32_t>{4, 5, 5, 6}));
    CHECK(run(SL_GX_POINTS, 2, 1) == (std::vector<uint32_t>{1, 2}));
    CHECK(run(SL_GX_TRIANGLE_STRIP, 2).empty());
    CHECK(run(SL_GX_LINE_STRIP, 1).empty());
    CHECK_EQ(sl_gx_triangulate_count(static_cast<sl_gx_primitive>(0x40), 3), 0u);
    CHECK_EQ(sl_gx_triangulate(SL_GX_TRIANGLE_FAN, 5, 0, out.data(), 8), 0u);
    CHECK_EQ(sl_gx_triangulate(SL_GX_TRIANGLE_FAN, 5, 0, nullptr, 9), 0u);
}

TEST_CASE("gx display list: results have descriptions") {
    for (int r = SL_GX_DL_OK; r <= SL_GX_DL_INVALID_ARGUMENT; ++r)
        CHECK(std::strcmp(sl_gx_dl_result_string(static_cast<sl_gx_dl_result>(r)), "unknown result") != 0);
}

TEST_CASE("gx display list: the header is valid C") { CHECK_EQ(sl_test_gx_display_list_c(), 0); }
