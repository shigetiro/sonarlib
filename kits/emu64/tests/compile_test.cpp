// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's compiler: each command of emu64's dispatch table and the operation it becomes, the commands each handler
// advances over, loads and vertex holes, captures, compiled draws and CPU draws, models with their meshes, joints and
// sections, calls, owner and part markers and model ends, a list's end past its range or past 1<<20 commands, and the
// program cache. Each expected value is worked by hand from emu64.c in the Animal Crossing decompilation (dl_func_tbl,
// dl_G_VTX, set_position, setup_1tri_2tri_1quad and each command's handler) and the port's command views (gbi_views.h,
// gbi_extensions_views.h), never taken from a run. The cache drops what a write drops in compile order, so their
// handles go to later compiles in that order whatever the lists' addresses.
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/emu64/gfx.h>
#include <sonar/sonar.h>

#include "compile.hpp"

#include "sl_test.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

extern "C" int sl_test_emu64_gfx_c(void);

namespace {

namespace emu64 = sonar::emu64;
using emu64::Op;
using Gfx = sl_emu64_gfx;

class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "kit-emu64-compile-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        REQUIRE_EQ(sl_render_init(nullptr), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// gbi.h's Vtx as the port lays it out: ob[3], flag, tc[2], then cn[4], whose first three bytes are the normal n[3].
struct Vtx {
    int16_t ob[3];
    uint16_t flag;
    int16_t tc[2];
    uint8_t cn[4];
};
static_assert(sizeof(Vtx) == 16, "a Vtx is 16 bytes");

constexpr uint32_t cmd(uint32_t byte) { return byte << 24; }
Gfx gfx(uint32_t w0, uintptr_t w1 = 0) { return Gfx{w0, w1}; }

// gsSPVertex as Gvtx reads it: n in bits 12-19 and vn = (v0 + n) << 1 in bits 0-7, so dl_G_VTX's v0 = (vn >> 1) - n.
Gfx vtx(uint32_t v0, uint32_t n, const Vtx* at) {
    return gfx(cmd(0x01) | n << 12 | (v0 + n) << 1, reinterpret_cast<uintptr_t>(at));
}
// Gtri1, Gtri2 and Gquad0: each index doubled, as the handlers halve them.
Gfx tri1(uint32_t a, uint32_t b, uint32_t c) { return gfx(cmd(0x05) | a * 2 << 16 | b * 2 << 8 | c * 2); }
Gfx tri2(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f) {
    return gfx(cmd(0x06) | a * 2 << 16 | b * 2 << 8 | c * 2, d * 2 << 16 | e * 2 << 8 | f * 2);
}
Gfx quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    return gfx(cmd(0x07) | a * 2 << 16 | b * 2 << 8 | c * 2, d * 2);
}

const Gfx noop = gfx(cmd(0x00));
const Gfx end_dl = gfx(cmd(0xDF));
const Gfx prim_color = gfx(cmd(0xFA), 0x11223344);
const Gfx modelview = gfx(cmd(0xDA) | 0x01, 0x1000); // G_MTX type 1: not G_MTX_PROJECTION (4)
const Gfx projection = gfx(cmd(0xDA) | 0x04, 0x1000);
const Gfx pop_mtx = gfx(cmd(0xD8), 1 << 6);                        // dl_G_POPMTX: n = w1 >> 6
const Gfx texgen_on = gfx(cmd(0xD9) | 0xFFFFFF, 0x40000);          // set G_TEXTURE_GEN, keep the rest
const Gfx texgen_off = gfx(cmd(0xD9) | (0xFFFFFF & ~0x40000u), 0); // clear G_TEXTURE_GEN

// A shared vertex (flag 0) and a nonshared one (flag 1), with values each test reads back.
Vtx shared(int16_t k) {
    return Vtx{{k, static_cast<int16_t>(k + 1), static_cast<int16_t>(k + 2)},
               0,
               {static_cast<int16_t>(k * 2), static_cast<int16_t>(-k)},
               {static_cast<uint8_t>(k), 0, 0, 0xFF}};
}
Vtx nonshared(int16_t k) {
    Vtx v = shared(k);
    v.flag = 1;
    return v;
}

template <class T>
void add_static(emu64::StaticRanges& ranges, const T* first, size_t count) {
    const auto begin = reinterpret_cast<uintptr_t>(first);
    // Host pointers, which seg2k0 takes as they are: none lies in [0x03000000, 0x10000000).
    REQUIRE(begin >= 0x10000000u || begin + count * sizeof(T) <= 0x03000000u);
    REQUIRE(ranges.add(begin, begin + count * sizeof(T)));
}
template <class T>
void add_static(emu64::StaticRanges& ranges, const std::vector<T>& v) {
    add_static(ranges, v.data(), v.size());
}

void build(emu64::Program& p, const emu64::StaticRanges& ranges, const std::vector<Gfx>& list, bool texgen = false,
           size_t at = 0) {
    REQUIRE(emu64::compile(p, ranges, list.data() + at, texgen));
}

void check_face(const emu64::Face& f, uint32_t count, uint32_t a, uint32_t b, uint32_t c, uint32_t d = 0) {
    CHECK_EQ(f.count, count);
    CHECK_EQ(f.v[0], a);
    CHECK_EQ(f.v[1], b);
    CHECK_EQ(f.v[2], c);
    if (count == 4)
        CHECK_EQ(f.v[3], d);
}

// A model vertex against the Vtx it was loaded from, outside G_TEXTURE_GEN, and its joint.
void check_vertex(const emu64::MeshVertex& m, const Vtx& v, uint32_t joint) {
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(m.position[i], static_cast<float>(v.ob[i]));
        CHECK_EQ(m.normal[i], static_cast<float>(static_cast<int8_t>(v.cn[i])));
    }
    for (int i = 0; i < 4; ++i)
        CHECK_EQ(m.color[i], v.cn[i]);
    CHECK_EQ(m.texcoord[0], static_cast<float>(v.tc[0]));
    CHECK_EQ(m.texcoord[1], static_cast<float>(v.tc[1]));
    CHECK_EQ(m.joints[0], joint);
    CHECK_EQ(m.joints[1], 0u);
    CHECK_EQ(m.joints[2], 0u);
    CHECK_EQ(m.joints[3], 0u);
}

bool stops(Op kind) { return kind == Op::call || kind == Op::jump || kind == Op::end || kind == Op::abort; }

} // namespace

TEST_CASE("kit emu64 compile: the gfx header compiles as C") { CHECK_EQ(sl_test_emu64_gfx_c(), 0); }

TEST_CASE("kit emu64 compile: each command byte lands in its operation and advances as its handler") {
    // dl_func_tbl, index = byte - G_FIRST_CMD (0xCE) as a u8. A transient list (no static range), so G_VTX is a hole.
    struct Expect {
        Op kind;
        uint32_t commands;
    };
    const Expect table[64] = {
        {Op::state, 1},   // 0xCE dl_G_SETTEXEDGEALPHA
        {Op::state, 1},   // 0xCF dl_G_SETCOMBINE_NOTEV
        {Op::state, 1},   // 0xD0 dl_G_SETCOMBINE_TEV
        {Op::nothing, 1}, // 0xD1 dl_G_NOOP
        {Op::state, 1},   // 0xD2 dl_G_SETTILE_DOLPHIN
        {Op::nothing, 1}, // 0xD3 dl_G_NOOP
        {Op::nothing, 1}, // 0xD4 dl_G_NOOP
        {Op::state, 1},   // 0xD5 dl_G_SPECIAL_1
        {Op::nothing, 1}, // 0xD6 dl_G_NOOP
        {Op::state, 1},   // 0xD7 dl_G_TEXTURE
        {Op::pop, 1},     // 0xD8 dl_G_POPMTX
        {Op::state, 1},   // 0xD9 dl_G_GEOMETRYMODE
        {Op::matrix, 1},  // 0xDA dl_G_MTX
        {Op::state, 1},   // 0xDB dl_G_MOVEWORD, index 0 (G_MW_MATRIX): no extra command
        {Op::state, 1},   // 0xDC dl_G_MOVEMEM, index 0: no extra command
        {Op::nothing, 1}, // 0xDD dl_G_LOAD_UCODE
        {Op::call, 1},    // 0xDE dl_G_DL, par 0 = G_DL_PUSH
        {Op::end, 1},     // 0xDF dl_G_ENDDL
        {Op::nothing, 1}, // 0xE0 dl_G_SPNOOP
        {Op::state, 1},   // 0xE1 dl_G_RDPHALF_1
        {Op::state, 1},   // 0xE2 dl_G_SETOTHERMODE_L
        {Op::state, 1},   // 0xE3 dl_G_SETOTHERMODE_H
        {Op::rect, 3},    // 0xE4 dl_G_TEXRECT: gfx_p += 2, and the loop's 1
        {Op::nothing, 1}, // 0xE5 dl_G_NOOP
        {Op::nothing, 1}, // 0xE6 dl_G_RDPLOADSYNC
        {Op::nothing, 1}, // 0xE7 dl_G_RDPPIPESYNC
        {Op::nothing, 1}, // 0xE8 dl_G_RDPTILESYNC
        {Op::nothing, 1}, // 0xE9 dl_G_RDPFULLSYNC
        {Op::nothing, 1}, // 0xEA dl_G_NOOP
        {Op::nothing, 1}, // 0xEB dl_G_NOOP
        {Op::nothing, 1}, // 0xEC dl_G_NOOP
        {Op::state, 1},   // 0xED dl_G_SETSCISSOR
        {Op::state, 1},   // 0xEE dl_G_SETPRIMDEPTH
        {Op::state, 1},   // 0xEF dl_G_RDPSETOTHERMODE
        {Op::state, 1},   // 0xF0 dl_G_LOADTLUT
        {Op::nothing, 1}, // 0xF1 dl_G_NOOP
        {Op::state, 1},   // 0xF2 dl_G_SETTILESIZE
        {Op::state, 1},   // 0xF3 dl_G_LOADBLOCK
        {Op::state, 1},   // 0xF4 dl_G_LOADTILE
        {Op::state, 1},   // 0xF5 dl_G_SETTILE
        {Op::rect, 1},    // 0xF6 dl_G_FILLRECT
        {Op::state, 1},   // 0xF7 dl_G_SETFILLCOLOR
        {Op::state, 1},   // 0xF8 dl_G_SETFOGCOLOR
        {Op::state, 1},   // 0xF9 dl_G_SETBLENDCOLOR
        {Op::state, 1},   // 0xFA dl_G_SETPRIMCOLOR
        {Op::state, 1},   // 0xFB dl_G_SETENVCOLOR
        {Op::state, 1},   // 0xFC dl_G_SETCOMBINE
        {Op::state, 1},   // 0xFD dl_G_SETTIMG
        {Op::nothing, 1}, // 0xFE dl_G_SETZIMG
        {Op::nothing, 1}, // 0xFF dl_G_SETCIMG
        {Op::nothing, 1}, // 0x00 dl_G_NOOP
        {Op::hole, 1},    // 0x01 dl_G_VTX
        {Op::nothing, 1}, // 0x02 dl_G_MODIFYVTX
        {Op::cull, 1},    // 0x03 dl_G_CULLDL
        {Op::jump, 1},    // 0x04 dl_G_BRANCH_Z
        {Op::draw, 1},    // 0x05 dl_G_TRI1
        {Op::draw, 1},    // 0x06 dl_G_TRI2: a run of one, ended by the NOOP after it
        {Op::draw, 1},    // 0x07 dl_G_QUAD
        {Op::nothing, 1}, // 0x08 dl_G_LINE3D
        {Op::draw, 1},    // 0x09 dl_G_TRIN: count 0, one 5-bit face from its first command
        {Op::draw, 1},    // 0x0A dl_G_TRIN_INDEPEND, as dl_G_TRIN
        {Op::nothing, 1}, // 0x0B dl_G_NOOP
        {Op::nothing, 1}, // 0x0C dl_G_NOOP
        {Op::draw, 1},    // 0x0D dl_G_QUADN: count 0, one 5-bit face
    };
    const emu64::StaticRanges none;
    for (uint32_t i = 0; i < 64; ++i) {
        const uint32_t byte = (0xCE + i) & 0xFF;
        const std::vector<Gfx> list = {gfx(cmd(byte)), noop, noop, noop, noop, end_dl};
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 1);
        CHECK_EQ(static_cast<int>(p.operations[0].kind), static_cast<int>(table[i].kind));
        CHECK_EQ(p.operations[0].gfx, &list[0]);
        CHECK_EQ(p.operations[0].commands, table[i].commands);
        if (stops(table[i].kind)) {
            CHECK_EQ(p.operations.size(), 1u);
        } else {
            REQUIRE(p.operations.size() >= 2);
            CHECK_EQ(p.operations[1].gfx, &list[table[i].commands]);
            CHECK_EQ(static_cast<int>(p.operations.back().kind), static_cast<int>(Op::end));
        }
    }

    // Bytes outside the table abort: 0x0E is index 64, 0x80 index 0xB2.
    for (const uint32_t byte : {0x0Eu, 0x80u, 0xCDu}) {
        const std::vector<Gfx> list = {gfx(cmd(byte)), end_dl};
        emu64::Program p;
        build(p, none, list);
        REQUIRE_EQ(p.operations.size(), 1u);
        CHECK_EQ(static_cast<int>(p.operations[0].kind), static_cast<int>(Op::abort));
    }

    // The commands a command's parameters add, and where reading goes on.
    struct Advance {
        Gfx first;
        Op kind;
        uint32_t commands;
    };
    const Advance advances[] = {
        {gfx(cmd(0xDB) | 0x04 << 16), Op::state, 4}, // G_MOVEWORD G_MW_CLIP: gfx_p += 3
        {gfx(cmd(0xDB) | 0x0A << 16), Op::state, 2}, // G_MOVEWORD G_MW_LIGHTCOL: gfx_p++
        {gfx(cmd(0xDB) | 0x02 << 16), Op::state, 1}, // G_MOVEWORD G_MW_NUMLIGHT
        {gfx(cmd(0xDC) | 14), Op::state, 2},         // G_MOVEMEM G_MV_MATRIX: gfx_p++
        {gfx(cmd(0xDC) | 8), Op::state, 1},          // G_MOVEMEM G_MV_VIEWPORT
        {gfx(cmd(0xDE) | 1 << 16), Op::jump, 1},     // G_DL G_DL_NOPUSH
        {gfx(cmd(0xDE) | 2 << 16), Op::gx_list, 1},  // G_DL with another parameter: GXCallDisplayList
    };
    for (const Advance& a : advances) {
        const std::vector<Gfx> list = {a.first, noop, noop, noop, noop, end_dl};
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 1);
        CHECK_EQ(static_cast<int>(p.operations[0].kind), static_cast<int>(a.kind));
        CHECK_EQ(p.operations[0].commands, a.commands);
        if (stops(a.kind)) {
            CHECK_EQ(p.operations.size(), 1u);
        } else {
            REQUIRE(p.operations.size() >= 2);
            CHECK_EQ(p.operations[1].gfx, &list[a.commands]);
        }
    }

    // A G_NOOP (0x00) of tag SL_EMU64_TAG_OWNER, w0 bits 16 to 23, is an owner marker, one of tag
    // SL_EMU64_TAG_PART a part marker and one of tag SL_EMU64_TAG_ANCHOR an anchor marker, whatever its w1; another
    // tag, or one of those tags on one of the table's other dl_G_NOOP bytes, is nothing.
    struct Marker {
        Gfx first;
        Op kind;
    };
    const Marker markers[] = {
        {gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16, 0x1234), Op::owner},
        {gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16), Op::owner}, // a close
        {gfx(cmd(0x00) | SL_EMU64_TAG_PART << 16, 3), Op::part},
        {gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, 3), Op::anchor},
        {gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, 4), Op::anchor}, // no sl_anchor: the recorder counts it
        {gfx(cmd(0x00) | 0x52 << 16, 0x1234), Op::nothing},
        {gfx(cmd(0xD1) | SL_EMU64_TAG_OWNER << 16, 0x1234), Op::nothing},
        {gfx(cmd(0xD1) | SL_EMU64_TAG_PART << 16, 3), Op::nothing},
        {gfx(cmd(0xD1) | SL_EMU64_TAG_ANCHOR << 16, 3), Op::nothing},
    };
    for (const Marker& m : markers) {
        const std::vector<Gfx> list = {m.first, end_dl};
        emu64::Program p;
        build(p, none, list);
        REQUIRE_EQ(p.operations.size(), 2u);
        CHECK_EQ(static_cast<int>(p.operations[0].kind), static_cast<int>(m.kind));
        CHECK_EQ(p.operations[0].commands, 1u);
        CHECK_EQ(p.operations[0].gfx, &list[0]);
    }

    // dl_G_TRI2 draws the run of G_TRI2 and G_TRI1 commands from its own; a G_TRI1 first draws itself alone.
    {
        const std::vector<Gfx> list = {
            tri2(0, 1, 2, 3, 4, 5), tri1(6, 7, 8), tri2(9, 10, 11, 12, 13, 14), noop, tri1(1, 2, 3),
            tri2(4, 5, 6, 7, 8, 9), end_dl};
        emu64::Program p;
        build(p, none, list);
        REQUIRE_EQ(p.operations.size(), 5u);
        const emu64::Operation& run = p.operations[0];
        CHECK_EQ(static_cast<int>(run.kind), static_cast<int>(Op::draw));
        CHECK_EQ(run.commands, 3u);
        CHECK_EQ(run.group, 0u);
        REQUIRE_EQ(run.count, 5u);
        check_face(p.faces[run.first + 0], 3, 0, 1, 2);
        check_face(p.faces[run.first + 1], 3, 3, 4, 5);
        check_face(p.faces[run.first + 2], 3, 6, 7, 8);
        check_face(p.faces[run.first + 3], 3, 9, 10, 11);
        check_face(p.faces[run.first + 4], 3, 12, 13, 14);
        CHECK_EQ(p.operations[1].gfx, &list[3]);
        CHECK_EQ(p.operations[2].gfx, &list[4]); // the G_TRI1
        CHECK_EQ(p.operations[2].commands, 1u);
        CHECK_EQ(p.operations[2].group, 1u);
        CHECK_EQ(p.operations[3].gfx, &list[5]); // the G_TRI2, a run of one before G_ENDDL
        CHECK_EQ(p.operations[3].commands, 1u);
        CHECK_EQ(p.operations[3].count, 2u);
    }

    // G_TRIN, 5-bit (count 4: five faces): Gtrin_independ's first command gives f0, f1 and f2 (first pass), the next
    // Gtrin f0 and f1 before the faces run out. f1v2 = f1v2_1 (w0 bits 0-1) << 3 | f1v2_0 (w1 bits 29-31).
    {
        const std::vector<Gfx> list = {
            gfx(cmd(0x09) | 4 << 17 | 8 << 12 | 7 << 7 | 6 << 2 | (30 >> 3),
                1 << 4 | 2 << 9 | 3 << 14 | 4 << 19 | 5 << 24 | uint32_t(30 & 7) << 29),
            gfx(14 >> 3, 9 << 4 | 10 << 9 | 11 << 14 | 12 << 19 | 13 << 24 | uint32_t(14 & 7) << 29),
            noop,
            end_dl,
        };
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 2);
        const emu64::Operation& d = p.operations[0];
        CHECK_EQ(d.commands, 2u);
        CHECK_EQ(d.group, 1u); // f0v0
        REQUIRE_EQ(d.count, 5u);
        check_face(p.faces[d.first + 0], 3, 1, 2, 3);
        check_face(p.faces[d.first + 1], 3, 4, 5, 30);
        check_face(p.faces[d.first + 2], 3, 6, 7, 8);
        check_face(p.faces[d.first + 3], 3, 9, 10, 11);
        check_face(p.faces[d.first + 4], 3, 12, 13, 14);
        CHECK_EQ(p.operations[1].gfx, &list[2]);
    }

    // G_TRIN, 7-bit (w1 bit 0; count 4): Gtrin_7b gives f0 and f1 first, then f0, f1 and f2. f1v1 = f1v1_1 (w0 bits
    // 0-3) << 3 | f1v1_0 (w1 bits 29-31): 100 = 12 << 3 | 4.
    {
        const std::vector<Gfx> list = {
            gfx(cmd(0x09) | 4 << 17 | 6 << 4 | 12, 1 | 1 << 1 | 2 << 8 | 3 << 15 | 4 << 22 | 4u << 29),
            gfx((11 >> 3) | 12 << 4 | 13 << 11 | 14 << 18 | 15u << 25,
                1 | 7 << 1 | 8 << 8 | 9 << 15 | 10 << 22 | uint32_t(11 & 7) << 29),
            noop,
            end_dl,
        };
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 2);
        const emu64::Operation& d = p.operations[0];
        CHECK_EQ(d.commands, 2u);
        REQUIRE_EQ(d.count, 5u);
        check_face(p.faces[d.first + 0], 3, 1, 2, 3);
        check_face(p.faces[d.first + 1], 3, 4, 100, 6);
        check_face(p.faces[d.first + 2], 3, 7, 8, 9);
        check_face(p.faces[d.first + 3], 3, 10, 11, 12);
        check_face(p.faces[d.first + 4], 3, 13, 14, 15);
        CHECK_EQ(p.operations[1].gfx, &list[2]);
    }

    // G_QUADN, 5-bit (count 4): Gquad gives f0 and f1 first, then f0, f1 and f2. f1v1 = f1v1_1 (w0 bits 0-1) << 3
    // | f1v1_0 (w1 bits 29-31).
    {
        const std::vector<Gfx> list = {
            gfx(cmd(0x0D) | 4 << 17 | 7 << 7 | 6 << 2 | (9 >> 3),
                1 << 4 | 2 << 9 | 3 << 14 | 4 << 19 | 5 << 24 | uint32_t(9 & 7) << 29),
            gfx((13 >> 3) | 14 << 2 | 15 << 7 | 16 << 12 | 17 << 17 | 18 << 22 | 19u << 27,
                8 << 4 | 9 << 9 | 10 << 14 | 11 << 19 | 12 << 24 | uint32_t(13 & 7) << 29),
            noop,
            end_dl,
        };
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 2);
        const emu64::Operation& d = p.operations[0];
        CHECK_EQ(d.commands, 2u);
        REQUIRE_EQ(d.count, 5u);
        check_face(p.faces[d.first + 0], 4, 1, 2, 3, 4);
        check_face(p.faces[d.first + 1], 4, 5, 9, 6, 7);
        check_face(p.faces[d.first + 2], 4, 8, 9, 10, 11);
        check_face(p.faces[d.first + 3], 4, 12, 13, 14, 15);
        check_face(p.faces[d.first + 4], 4, 16, 17, 18, 19);
        CHECK_EQ(p.operations[1].gfx, &list[2]);
    }

    // G_QUADN, 7-bit (count 3: four faces): Gquad_7b gives f0 alone first, then f0 and f1, then f0. f1v0 = f1v0_1
    // (w0 bits 7-10) << 3 | f1v0_0 (w0 bits 4-6): 100 = 12 << 3 | 4.
    {
        const std::vector<Gfx> list = {
            gfx(cmd(0x0D) | 3 << 17, 1 | 1 << 4 | 2 << 11 | 3 << 18 | 4u << 25),
            gfx(4 << 4 | 12 << 7 | 9 << 11 | 10 << 18 | 11u << 25, 1 | 5 << 4 | 6 << 11 | 7 << 18 | 8u << 25),
            gfx(0, 1 | 12 << 4 | 13 << 11 | 14 << 18 | 15u << 25),
            noop,
            end_dl,
        };
        emu64::Program p;
        build(p, none, list);
        REQUIRE(p.operations.size() >= 2);
        const emu64::Operation& d = p.operations[0];
        CHECK_EQ(d.commands, 3u);
        REQUIRE_EQ(d.count, 4u);
        check_face(p.faces[d.first + 0], 4, 1, 2, 3, 4);
        check_face(p.faces[d.first + 1], 4, 5, 6, 7, 8);
        check_face(p.faces[d.first + 2], 4, 100, 9, 10, 11);
        check_face(p.faces[d.first + 3], 4, 12, 13, 14, 15);
        CHECK_EQ(p.operations[1].gfx, &list[3]);
    }
}

TEST_CASE("kit emu64 compile: a model's mesh holds its vertices' values and joints, its sections break at state") {
    Library library;
    const std::vector<Vtx> verts = {
        Vtx{{1, 2, 3}, 0, {4, 5}, {10, 20, 30, 40}},
        Vtx{{-1, 0, 7}, 2, {-8, 9}, {1, 2, 3, 4}}, // flag 2 & MTX_NONSHARED = 0: shared
        Vtx{{100, -200, 300}, 0, {0, 1}, {0xFF, 0x80, 0x7F, 0}},
        Vtx{{5, 5, 5}, 0, {2, 2}, {5, 6, 7, 8}},
    };
    const std::vector<Gfx> list = {
        vtx(0, 4, verts.data()), // 0 load
        tri1(0, 1, 2),           // 1 the model's first draw: section 0
        prim_color,              // 2 state
        quad(0, 1, 2, 3),        // 3 runs no dirty_check: joins section 0
        tri1(1, 2, 3),           // 4 dirty_check after a state operation: section 1
        tri1(3, 2, 1),           // 5 joins section 1
        end_dl,                  // 6
    };
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);

    CHECK(!p.transient);
    CHECK_EQ(p.counts.cpu_draws, 0u);
    REQUIRE_EQ(p.models.size(), 1u);
    const emu64::Model& m = p.models[0];
    CHECK_EQ(m.first_op, 1u);
    CHECK_EQ(m.end_op, 6u);
    CHECK(m.mesh.id != 0);
    CHECK(m.model.id != 0);

    // Every vertex shared: each drawn by the current capture of its load's span, taken at the load.
    REQUIRE_EQ(p.captures.size(), 1u);
    CHECK_EQ(static_cast<int>(p.captures[0].kind), static_cast<int>(emu64::CaptureKind::current));
    CHECK_EQ(p.captures[0].span, 0u);
    CHECK_EQ(p.captures[0].op, 0u);
    REQUIRE_EQ(m.joints.size(), 1u);
    CHECK_EQ(m.joints[0], 0u);

    // One vertex per (load, entry, capture), in order of first use; the quad as (0, 1, 2) and (0, 2, 3).
    REQUIRE_EQ(m.vertices.size(), 4u);
    for (size_t i = 0; i < 4; ++i)
        check_vertex(m.vertices[i], verts[i], 0);
    const std::vector<uint32_t> indices = {0, 1, 2, 0, 1, 2, 0, 2, 3, 1, 2, 3, 3, 2, 1};
    REQUIRE_EQ(m.indices.size(), indices.size());
    for (size_t i = 0; i < indices.size(); ++i)
        CHECK_EQ(m.indices[i], indices[i]);

    REQUIRE_EQ(m.sections.size(), 2u);
    CHECK_EQ(m.sections[0].first, 0u);
    CHECK_EQ(m.sections[0].count, 9u);
    CHECK_EQ(m.sections[0].op, 1u);
    CHECK_EQ(m.sections[1].first, 9u);
    CHECK_EQ(m.sections[1].count, 6u);
    CHECK_EQ(m.sections[1].op, 4u);
    const uint32_t sections[] = {0, 0, 0, 0, 1, 1};
    for (uint32_t op = 1; op <= 5; ++op) {
        if (p.operations[op].kind != Op::draw)
            continue;
        CHECK_EQ(p.operations[op].model, 0);
        CHECK_EQ(p.operations[op].section, sections[op]);
    }
}

TEST_CASE("kit emu64 compile: loads by shared and nonshared vertices, under G_TEXTURE_GEN and not") {
    Library library;
    const std::vector<Vtx> verts = {
        Vtx{{1, 2, 3}, 2, {4, 5}, {3, 4, 0, 9}},      // flag 2 & 1 = 0: shared
        Vtx{{-4, 5, -6}, 3, {7, 8}, {0, 0, 0xFE, 1}}, // flag 3 & 1 = 1: nonshared, normal (0, 0, -2)
        Vtx{{0, 0, 0}, 1, {0, 0}, {0, 12, 0xFB, 0}},  // nonshared, normal (0, 12, -5)
    };
    emu64::StaticRanges ranges;
    add_static(ranges, verts);

    // Outside G_TEXTURE_GEN: each value as it lies, the flag & MTX_NONSHARED.
    {
        const std::vector<Gfx> list = {vtx(4, 3, verts.data()), end_dl};
        add_static(ranges, list);
        emu64::Program p;
        build(p, ranges, list);
        REQUIRE_EQ(p.loads.size(), 1u);
        CHECK_EQ(p.loads[0].op, 0u);
        CHECK_EQ(p.loads[0].entry, 4u);
        CHECK_EQ(p.loads[0].count, 3u);
        CHECK_EQ(p.loads[0].first, 0u);
        CHECK_EQ(static_cast<int>(p.operations[0].kind), static_cast<int>(Op::load));
        CHECK_EQ(p.operations[0].first, 0u);
        REQUIRE_EQ(p.vertices.size(), 3u);
        const emu64::Vertex& a = p.vertices[0];
        CHECK_EQ(a.position[0], 1.0f);
        CHECK_EQ(a.position[1], 2.0f);
        CHECK_EQ(a.position[2], 3.0f);
        CHECK_EQ(a.normal[0], 3.0f);
        CHECK_EQ(a.normal[1], 4.0f);
        CHECK_EQ(a.normal[2], 0.0f);
        CHECK_EQ(a.color[0], 3u);
        CHECK_EQ(a.color[3], 9u);
        CHECK_EQ(a.texcoord[0], 4.0f);
        CHECK_EQ(a.texcoord[1], 5.0f);
        CHECK_EQ(a.flag, 0u);
        const emu64::Vertex& b = p.vertices[1];
        CHECK_EQ(b.position[0], -4.0f);
        CHECK_EQ(b.position[2], -6.0f);
        CHECK_EQ(b.normal[2], -2.0f);
        CHECK_EQ(b.color[2], 0xFEu);
        CHECK_EQ(b.flag, 1u);
        CHECK_EQ(p.vertices[2].flag, 1u);
        // The commands, then the vertices: 3 * 16 bytes.
        REQUIRE_EQ(p.ranges.size(), 2u);
        CHECK_EQ(p.ranges[1].begin, reinterpret_cast<uintptr_t>(verts.data()));
        CHECK_EQ(p.ranges[1].end, reinterpret_cast<uintptr_t>(verts.data()) + 48);
    }

    // Under G_TEXTURE_GEN, at entry or set by G_GEOMETRYMODE: every flag shared, each normal normalized
    // (PSVECNormalize): (3, 4, 0) / 5, (0, 0, -2) / 2, (0, 12, -5) / 13.
    {
        const std::vector<Gfx> at_entry = {vtx(0, 3, verts.data()), end_dl};
        const std::vector<Gfx> set = {texgen_on, vtx(0, 3, verts.data()), end_dl};
        add_static(ranges, at_entry);
        add_static(ranges, set);
        emu64::Program p, q;
        build(p, ranges, at_entry, true);
        build(q, ranges, set, false);
        for (const emu64::Program* r : {&p, &q}) {
            REQUIRE_EQ(r->vertices.size(), 3u);
            for (const emu64::Vertex& v : r->vertices)
                CHECK_EQ(v.flag, 0u);
            CHECK_NEAR(r->vertices[0].normal[0], 0.6f, 1e-6);
            CHECK_NEAR(r->vertices[0].normal[1], 0.8f, 1e-6);
            CHECK_EQ(r->vertices[0].normal[2], 0.0f);
            CHECK_EQ(r->vertices[1].normal[2], -1.0f);
            CHECK_NEAR(r->vertices[2].normal[1], 12.0f / 13.0f, 1e-6);
            CHECK_NEAR(r->vertices[2].normal[2], -5.0f / 13.0f, 1e-6);
            // The color keeps the normal's bytes as they lie.
            CHECK_EQ(r->vertices[1].color[2], 0xFEu);
        }

        // dl_G_GEOMETRYMODE clearing G_TEXTURE_GEN: the flags kept again.
        const std::vector<Gfx> cleared = {texgen_off, vtx(0, 3, verts.data()), end_dl};
        add_static(ranges, cleared);
        emu64::Program c;
        build(c, ranges, cleared, true);
        REQUIRE_EQ(c.vertices.size(), 3u);
        CHECK_EQ(c.vertices[1].flag, 1u);
        CHECK_EQ(c.vertices[1].normal[2], -2.0f);

        // Under G_TEXTURE_GEN, the nonshared vertices load shared: a shared group, compiled.
        const std::vector<Gfx> drawn = {vtx(0, 3, verts.data()), tri1(1, 2, 0), end_dl};
        add_static(ranges, drawn);
        emu64::Program d;
        build(d, ranges, drawn, true);
        CHECK_EQ(d.counts.cpu_draws, 0u);
        CHECK_EQ(d.models.size(), 1u);
    }

    // Captures across G_MTX and G_POPMTX.
    const std::vector<Vtx> more = {nonshared(10), nonshared(20), nonshared(30), shared(40),
                                   nonshared(50), shared(60),    nonshared(70)};
    add_static(ranges, more);
    const std::vector<Gfx> list = {
        vtx(0, 3, &more[0]), // 0 load 0: N10, N20, N30
        tri1(0, 1, 2),       // 1 nonshared group: nonshared capture of matrix span 0 (joint 0)
        modelview,           // 2 span 1, matrix span 1
        tri1(0, 1, 2),       // 3 nonshared capture of matrix span 1 (joint 1): the same entries, three new vertices
        pop_mtx,             // 4 span 2; the NONSHARED matrices stay
        tri1(0, 1, 2),       // 5 the same nonshared capture (joint 1) and vertices
        vtx(0, 3, &more[3]), // 6 load 1: S40, N50, S60
        tri1(0, 1, 2),       // 7 shared group: S40 and S60 by load 1's span-2 current capture, N50 by the
                             //   draw's span-2 current capture: the same one (joint 2)
        pop_mtx,             // 8 span 3
        vtx(1, 1, &more[6]), // 9 load 2: N70 into entry 1
        tri1(0, 1, 2),       // 10 S40, S60 by span 2's current capture; N70 by span 3's (joint 3)
        end_dl,              // 11
    };
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    CHECK_EQ(p.counts.cpu_draws, 0u);
    REQUIRE_EQ(p.captures.size(), 4u);
    const struct {
        emu64::CaptureKind kind;
        uint32_t span, op;
    } captures[] = {
        {emu64::CaptureKind::nonshared, 0, 1},
        {emu64::CaptureKind::nonshared, 1, 3},
        {emu64::CaptureKind::current, 2, 6},
        {emu64::CaptureKind::current, 3, 10},
    };
    for (size_t i = 0; i < 4; ++i) {
        CHECK_EQ(static_cast<int>(p.captures[i].kind), static_cast<int>(captures[i].kind));
        CHECK_EQ(p.captures[i].span, captures[i].span);
        CHECK_EQ(p.captures[i].op, captures[i].op);
    }
    // First used in the order of their operations: replayed in the order they were made.
    REQUIRE_EQ(p.capture_order.size(), 4u);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(p.capture_order[i], i);
    REQUIRE_EQ(p.models.size(), 1u);
    const emu64::Model& m = p.models[0];
    REQUIRE_EQ(m.joints.size(), 4u);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(m.joints[i], i);
    REQUIRE_EQ(m.vertices.size(), 10u);
    const Vtx* sources[] = {&more[0], &more[1], &more[2], &more[0], &more[1],
                            &more[2], &more[3], &more[4], &more[5], &more[6]};
    const uint32_t joints[] = {0, 0, 0, 1, 1, 1, 2, 2, 2, 3};
    for (size_t i = 0; i < 10; ++i)
        check_vertex(m.vertices[i], *sources[i], joints[i]);
    const std::vector<uint32_t> indices = {0, 1, 2, 3, 4, 5, 3, 4, 5, 6, 7, 8, 6, 9, 8};
    REQUIRE_EQ(m.indices.size(), indices.size());
    for (size_t i = 0; i < indices.size(); ++i)
        CHECK_EQ(m.indices[i], indices[i]);
    // No state operation between the draws: one section.
    REQUIRE_EQ(m.sections.size(), 1u);
    CHECK_EQ(m.sections[0].count, 15u);
    CHECK_EQ(p.operations[2].span, 1u);
    CHECK_EQ(p.operations[4].span, 2u);
    CHECK_EQ(p.operations[8].span, 3u);
}

TEST_CASE("kit emu64 compile: captures replay in the order of the operations they are taken at, not of first use") {
    Library library;
    emu64::StaticRanges ranges;
    const std::vector<Vtx> verts = {shared(1), shared(2), nonshared(3)};
    add_static(ranges, verts);
    const std::vector<Gfx> list = {
        vtx(0, 1, &verts[0]), // 0 load 0: S1 into entry 0, span 0
        modelview,            // 1 span 1
        vtx(1, 2, &verts[1]), // 2 load 1: S2 and N3 into entries 1 and 2, span 1
        tri1(1, 2, 0),        // 3 shared group (S2): S2 by load 1's span-1 current capture, made first; N3 by the
                              //   draw's span-1 current capture, the same one, taken at 2; S1 by load 0's span-0 one
        end_dl,               // 4
    };
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    CHECK_EQ(p.counts.cpu_draws, 0u);
    REQUIRE_EQ(p.captures.size(), 2u);
    CHECK_EQ(static_cast<int>(p.captures[0].kind), static_cast<int>(emu64::CaptureKind::current));
    CHECK_EQ(p.captures[0].span, 1u);
    CHECK_EQ(p.captures[0].op, 2u);
    CHECK_EQ(static_cast<int>(p.captures[1].kind), static_cast<int>(emu64::CaptureKind::current));
    CHECK_EQ(p.captures[1].span, 0u);
    CHECK_EQ(p.captures[1].op, 0u);
    // Span 0's is taken first, at operation 0.
    REQUIRE_EQ(p.capture_order.size(), 2u);
    CHECK_EQ(p.capture_order[0], 1u);
    CHECK_EQ(p.capture_order[1], 0u);
}

TEST_CASE("kit emu64 compile: each CPU draw case is counted") {
    Library library;
    const std::vector<Vtx> verts = {shared(1),    shared(2),    shared(3),    nonshared(4),
                                    nonshared(5), nonshared(6), nonshared(7), nonshared(8)};
    const std::vector<Vtx> loose = {shared(9), nonshared(10)}; // not static: a vertex hole
    const Vtx* S = &verts[0];
    const Vtx* N = &verts[3];
    emu64::StaticRanges ranges;
    add_static(ranges, verts);

    struct Case {
        const char* name;
        std::vector<Gfx> list;
        uint32_t cpu_draws;
        std::vector<int32_t> models; // each draw's model, in order
    };
    const Case cases[] = {
        // A shared group's set_position transforms its nonshared vertex in place: the next draw reads it moved.
        {"moved vertex",
         {vtx(0, 1, S), vtx(1, 1, N), vtx(2, 1, S + 1), tri1(0, 1, 2), tri1(0, 1, 2), end_dl},
         1,
         {0, -1}},
        // Entry 2 was never loaded: the caller's.
        {"caller's entry", {vtx(0, 2, S), tri1(0, 1, 2), end_dl}, 1, {-1}},
        {"vertex hole", {vtx(0, 2, S), vtx(2, 1, loose.data()), tri1(0, 1, 2), end_dl}, 1, {-1}},
        // setup_1tri_2tri_1quad picks NONSHARED by entry 0; set_position finds a shared vertex in the group.
        {"shared vertex in a nonshared group", {vtx(0, 2, N), vtx(2, 1, S), tri1(0, 1, 2), end_dl}, 1, {-1}},
        // The run's first triangle moves N4; its second reads it moved.
        {"nonshared vertex twice",
         {vtx(0, 1, S), vtx(1, 1, N), vtx(2, 1, S + 1), tri2(0, 1, 2, 2, 1, 0), end_dl},
         1,
         {-1}},
        // A group known only at replay moves every nonshared load vertex it names (entries 1 and 2): the next
        // draw in a nonshared group reads entry 1 moved; one over unmoved entries compiles.
        {"group not a load's",
         {vtx(0, 1, loose.data() + 1), vtx(1, 5, N), tri1(0, 1, 2), tri1(3, 4, 1), tri1(3, 4, 5), end_dl},
         2,
         {-1, -1, 0}},
        // Under G_TEXTURE_GEN a nonshared group's normals are transformed in place: a CPU draw that moves them.
        {"nonshared group under G_TEXTURE_GEN",
         {vtx(0, 3, N), texgen_on, tri1(0, 1, 2), texgen_off, tri1(0, 1, 2), end_dl},
         2,
         {-1, -1}},
        // The same group outside G_TEXTURE_GEN compiles, twice: a nonshared group moves nothing.
        {"nonshared group", {vtx(0, 3, N), tri1(0, 1, 2), tri1(0, 1, 2), end_dl}, 0, {0, 0}},
    };
    for (const Case& c : cases) {
        add_static(ranges, c.list);
        emu64::Program p;
        build(p, ranges, c.list);
        CHECK_EQ(p.counts.cpu_draws, c.cpu_draws);
        std::vector<int32_t> models;
        for (const emu64::Operation& o : p.operations)
            if (o.kind == Op::draw)
                models.push_back(o.model);
        REQUIRE_EQ(models.size(), c.models.size());
        for (size_t i = 0; i < models.size(); ++i)
            CHECK_EQ(models[i], c.models[i]);
    }
}

TEST_CASE("kit emu64 compile: G_TRIN's and G_QUADN's group is the header's 5-bit f0v0 with 7-bit faces") {
    Library library;
    const std::vector<Vtx> verts = {shared(1), shared(2), shared(3), shared(4), nonshared(5), nonshared(6)};
    // 7-bit G_TRIN faces (40, 41, 42): w1 = 1 | 40 << 1 | 41 << 8 | 42 << 15, whose 5-bit f0v0, (w1 >> 4) & 0x1F,
    // is 40 >> 3 | (41 & 1) << 4 = 21. 7-bit G_QUADN faces (40, 41, 42, 43): w1 = 1 | 40 << 4 | 41 << 11 | ..., whose
    // 5-bit f0v0 is 40 & 0x1F = 8.
    const Gfx trin = gfx(cmd(0x09), 1 | 40 << 1 | 41 << 8 | 42 << 15);
    const Gfx quadn = gfx(cmd(0x0D), 1 | 40 << 4 | 41 << 11 | 42 << 18 | 43u << 25);
    const std::vector<Gfx> list = {
        vtx(8, 1, &verts[4]),  // 0 entry 8 nonshared
        vtx(21, 1, &verts[5]), // 1 entry 21 nonshared
        vtx(40, 4, &verts[0]), // 2 entries 40-43 shared
        trin,                  // 3 a nonshared group (21) with shared vertices: CPU
        quadn,                 // 4 a nonshared group (8) with shared vertices: CPU
        vtx(8, 1, &verts[0]),  // 5 entry 8 shared
        vtx(21, 1, &verts[1]), // 6 entry 21 shared
        trin,                  // 7 compiled
        quadn,                 // 8 compiled
        end_dl,                // 9
    };
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    CHECK_EQ(p.counts.cpu_draws, 2u);
    CHECK_EQ(p.operations[3].group, 21u);
    CHECK_EQ(p.operations[4].group, 8u);
    CHECK_EQ(p.operations[3].model, -1);
    CHECK_EQ(p.operations[4].model, -1);
    CHECK_EQ(p.operations[7].model, 0);
    CHECK_EQ(p.operations[8].model, 0);
    REQUIRE_EQ(p.operations[3].count, 1u);
    check_face(p.faces[p.operations[3].first], 3, 40, 41, 42);
    REQUIRE_EQ(p.operations[4].count, 1u);
    check_face(p.faces[p.operations[4].first], 4, 40, 41, 42, 43);
    REQUIRE_EQ(p.models.size(), 1u);
    // (40, 41, 42) and the quad (40, 41, 42), (40, 42, 43).
    const std::vector<uint32_t> indices = {0, 1, 2, 0, 1, 2, 0, 2, 3};
    REQUIRE_EQ(p.models[0].indices.size(), indices.size());
    for (size_t i = 0; i < indices.size(); ++i)
        CHECK_EQ(p.models[0].indices[i], indices[i]);
}

TEST_CASE("kit emu64 compile: a call ends its program, whose return starts with the caller's entries") {
    Library library;
    const std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    const std::vector<Gfx> callee = {end_dl};
    const std::vector<Gfx> list = {
        vtx(0, 3, verts.data()),                                              // 0
        tri1(0, 1, 2),                                                        // 1 compiled
        gfx(cmd(0xDE) | 0 << 16, reinterpret_cast<uintptr_t>(callee.data())), // 2 G_DL G_DL_PUSH: the call
        tri1(0, 1, 2),                                                        // 3 the return's program
        end_dl,                                                               // 4
    };
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    add_static(ranges, list);
    add_static(ranges, callee);

    emu64::Program caller;
    build(caller, ranges, list);
    REQUIRE_EQ(caller.operations.size(), 3u);
    CHECK_EQ(static_cast<int>(caller.operations[2].kind), static_cast<int>(Op::call));
    CHECK_EQ(caller.operations[2].gfx, &list[2]);
    REQUIRE_EQ(caller.models.size(), 1u);
    CHECK_EQ(caller.models[0].end_op, 2u);
    // The program read its commands up to the call, and not the called list.
    CHECK_EQ(caller.ranges[0].begin, reinterpret_cast<uintptr_t>(&list[0]));
    CHECK_EQ(caller.ranges[0].end, reinterpret_cast<uintptr_t>(&list[3]));

    // The return's program: entries 0-2 are the caller's again, so its draw is a CPU draw.
    emu64::ProgramCache cache(ranges);
    emu64::Program* back = cache.find(&list[3], false);
    REQUIRE(back != nullptr);
    CHECK(!back->transient);
    REQUIRE_EQ(back->operations.size(), 2u);
    CHECK_EQ(back->operations[0].model, -1);
    CHECK_EQ(back->counts.cpu_draws, 1u);
    CHECK(back->models.empty());
    // Keyed by G_TEXTURE_GEN at the call's return.
    emu64::Program* back_texgen = cache.find(&list[3], true);
    REQUIRE(back_texgen != nullptr);
    CHECK(back_texgen != back);
    CHECK(back_texgen->texture_gen);
    CHECK(!back->texture_gen);
    CHECK_EQ(cache.size(), 2u);
    CHECK_EQ(cache.find(&list[3], false), back);
    CHECK_EQ(cache.compiled(), 2u);
}

TEST_CASE("kit emu64 compile: an anchor marker ends a model") {
    Library library;
    const std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    // Two runs of triangles with a marker between, each a G_TRI2 and the G_TRI1 after it: a model's draws take one
    // anchor from their instance, so the marker parts them into two models, as an owner marker does for the owner.
    const Gfx run = tri2(0, 1, 2, 2, 1, 0);
    struct Marked {
        Gfx marker;
        Op kind;
    };
    const Marked marked[] = {
        {gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, SL_ANCHOR_STRETCH), Op::anchor},
        {gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, SL_ANCHOR_CENTER), Op::anchor},
        {gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16, 7), Op::owner},
    };
    for (const Marked& m : marked) {
        const std::vector<Gfx> list = {vtx(0, 3, verts.data()), run,   tri1(0, 1, 2), m.marker, run,
                                       tri1(0, 1, 2),           end_dl};
        add_static(ranges, list);
        emu64::Program p;
        build(p, ranges, list);
        CHECK_EQ(p.counts.cpu_draws, 0u);
        REQUIRE_EQ(p.operations.size(), 5u); // the load, a run, the marker, a run, G_ENDDL
        CHECK_EQ(static_cast<int>(p.operations[2].kind), static_cast<int>(m.kind));
        CHECK_EQ(p.operations[2].gfx, &list[3]);
        REQUIRE_EQ(p.models.size(), 2u);
        CHECK_EQ(p.models[0].first_op, 1u);
        CHECK_EQ(p.models[0].end_op, 2u);
        CHECK_EQ(p.models[1].first_op, 3u);
        CHECK_EQ(p.models[1].end_op, 4u);
    }
    // With a G_NOOP of another tag there, the two runs are one model.
    const std::vector<Gfx> list = {vtx(0, 3, verts.data()), run,   tri1(0, 1, 2), gfx(cmd(0x00) | 0x56 << 16, 3), run,
                                   tri1(0, 1, 2),           end_dl};
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    REQUIRE_EQ(p.models.size(), 1u);
    CHECK_EQ(p.models[0].first_op, 1u);
    CHECK_EQ(p.models[0].end_op, 4u); // the load, a run, the G_NOOP, a run, then G_ENDDL
}

TEST_CASE("kit emu64 compile: each model boundary, and the 257th joint") {
    Library library;
    const std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    emu64::StaticRanges ranges;
    add_static(ranges, verts);

    struct Boundary {
        const char* name;
        std::vector<Gfx> commands;
        bool ends; // ends the model
    };
    const Boundary boundaries[] = {
        {"CPU draw", {tri1(9, 9, 9)}, true},
        {"cull", {gfx(cmd(0x03))}, true},
        {"texrect", {gfx(cmd(0xE4)), gfx(cmd(0xE1)), gfx(cmd(0xF1))}, true},
        {"fillrect", {gfx(cmd(0xF6))}, true},
        {"call", {gfx(cmd(0xDE) | 0 << 16)}, true},
        {"jump", {gfx(cmd(0xDE) | 1 << 16)}, true},
        {"branch_z", {gfx(cmd(0x04))}, true},
        {"gx list", {gfx(cmd(0xDE) | 2 << 16)}, true},
        {"end", {end_dl}, true},
        {"abort", {gfx(cmd(0x0E))}, true},
        {"projection", {projection}, true},
        {"viewport", {gfx(cmd(0xDC) | 8)}, true},
        {"scissor", {gfx(cmd(0xED))}, true},
        {"light movemem", {gfx(cmd(0xDC) | 10)}, true},            // G_MOVEMEM G_MV_LIGHT
        {"numlight", {gfx(cmd(0xDB) | 0x02 << 16)}, true},         // G_MOVEWORD G_MW_NUMLIGHT
        {"lightcol", {gfx(cmd(0xDB) | 0x0A << 16), gfx(0)}, true}, // G_MOVEWORD G_MW_LIGHTCOL, two commands
        {"owner", {gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16, 7)}, true},
        {"part", {gfx(cmd(0x00) | SL_EMU64_TAG_PART << 16, 7)}, true},
        {"anchor", {gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, 3)}, true},
        {"clip moveword", {gfx(cmd(0xDB) | 0x04 << 16), gfx(0), gfx(0), gfx(0)}, false}, // G_MW_CLIP, four
        {"modelview", {modelview}, false},
        {"pop", {pop_mtx}, false},
        {"matrix movemem", {gfx(cmd(0xDC) | 14), gfx(0)}, false},
        {"state", {prim_color}, false},
        {"load", {vtx(0, 3, verts.data())}, false},
        {"nothing", {noop}, false},
    };
    for (const Boundary& b : boundaries) {
        std::vector<Gfx> list = {vtx(0, 3, verts.data()), tri1(0, 1, 2)};
        list.insert(list.end(), b.commands.begin(), b.commands.end());
        list.push_back(tri1(0, 1, 2));
        list.push_back(end_dl);
        add_static(ranges, list);
        emu64::Program p;
        build(p, ranges, list);
        const emu64::Operation& op2 = p.operations[2];
        const bool stopped = stops(op2.kind);
        if (!b.ends) {
            REQUIRE_EQ(p.models.size(), 1u);
            CHECK_EQ(p.models[0].first_op, 1u);
            CHECK_EQ(p.models[0].end_op, 4u); // before G_ENDDL, operation 4
        } else if (stopped) {
            CHECK_EQ(p.operations.size(), 3u);
            REQUIRE_EQ(p.models.size(), 1u);
            CHECK_EQ(p.models[0].end_op, 2u);
        } else {
            REQUIRE_EQ(p.models.size(), 2u);
            CHECK_EQ(p.models[0].first_op, 1u);
            CHECK_EQ(p.models[0].end_op, 2u);
            CHECK_EQ(p.models[1].first_op, 3u);
            CHECK_EQ(p.models[1].end_op, 4u);
        }
    }

    // Each G_MTX starts a nonshared capture, a joint of the nonshared group's draw after it: 256 fit one model,
    // the 257th draw ends it and starts the next.
    const std::vector<Vtx> ns = {nonshared(1), nonshared(2), nonshared(3)};
    add_static(ranges, ns);
    std::vector<Gfx> list = {vtx(0, 3, ns.data())};
    for (int i = 0; i < 257; ++i) {
        list.push_back(modelview);
        list.push_back(tri1(0, 1, 2));
    }
    list.push_back(end_dl);
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    CHECK_EQ(p.counts.cpu_draws, 0u);
    REQUIRE_EQ(p.models.size(), 2u);
    const emu64::Model& first = p.models[0];
    CHECK_EQ(first.first_op, 2u);
    CHECK_EQ(first.end_op, 514u); // operation 2 + 2 * 256, the 257th draw
    CHECK_EQ(first.joints.size(), 256u);
    REQUIRE_EQ(first.vertices.size(), 768u);
    CHECK_EQ(first.vertices[0].joints[0], 0u);
    CHECK_EQ(first.vertices[767].joints[0], 255u);
    CHECK(first.model.id != 0);
    const emu64::Model& second = p.models[1];
    CHECK_EQ(second.first_op, 514u);
    CHECK_EQ(second.end_op, 515u);
    REQUIRE_EQ(second.joints.size(), 1u);
    CHECK_EQ(second.joints[0], 256u); // the program's 257th capture
    CHECK_EQ(second.vertices.size(), 3u);
    CHECK_EQ(p.operations[514].model, 1);
}

TEST_CASE("kit emu64 compile: a transient program has no models; a load past entry 127 is counted") {
    Library library;
    const std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    emu64::StaticRanges ranges;
    add_static(ranges, verts);

    // The list lies in no static range: its G_VTX is a hole even though its vertices are static.
    const std::vector<Gfx> transient = {vtx(0, 3, verts.data()), tri1(0, 1, 2), end_dl};
    emu64::Program t;
    build(t, ranges, transient);
    CHECK(t.transient);
    CHECK_EQ(static_cast<int>(t.operations[0].kind), static_cast<int>(Op::hole));
    CHECK(t.loads.empty());
    CHECK(t.models.empty());
    CHECK(t.ranges.empty());
    CHECK_EQ(t.counts.cpu_draws, 1u);

    // vn = 2 and n = 2: dl_G_VTX's v0 = (2 >> 1) - 2 wraps to 0xFFFFFFFF, past the 128 entries: the first vertex is
    // counted and not loaded, the second loads entry 0.
    const std::vector<Gfx> list = {gfx(cmd(0x01) | 2 << 12 | 2, reinterpret_cast<uintptr_t>(verts.data())),
                                   tri1(0, 0, 0), end_dl};
    add_static(ranges, list);
    emu64::Program p;
    build(p, ranges, list);
    CHECK_EQ(p.counts.past_entries, 1u);
    REQUIRE_EQ(p.loads.size(), 1u);
    CHECK_EQ(p.loads[0].entry, 0u);
    CHECK_EQ(p.loads[0].count, 1u);
    REQUIRE_EQ(p.vertices.size(), 1u);
    CHECK_EQ(p.vertices[0].position[0], 2.0f); // verts[1]
    CHECK_EQ(p.counts.cpu_draws, 0u);
    CHECK_EQ(p.models.size(), 1u);
}

TEST_CASE("kit emu64 compile: a list past its range or past 1<<20 commands ends with a jump") {
    Library library;

    // Past the range: three commands static, then the jump to the fourth.
    {
        const std::vector<Gfx> list = {noop, noop, noop, noop, noop, end_dl};
        emu64::StaticRanges ranges;
        add_static(ranges, list.data(), 3);
        emu64::Program p;
        build(p, ranges, list);
        CHECK_EQ(p.counts.past_range, 1u);
        REQUIRE_EQ(p.operations.size(), 4u);
        const emu64::Operation& jump = p.operations[3];
        CHECK_EQ(static_cast<int>(jump.kind), static_cast<int>(Op::jump));
        CHECK_EQ(jump.commands, 0u);
        CHECK_EQ(jump.gfx, &list[3]);
        CHECK_EQ(p.ranges[0].end, reinterpret_cast<uintptr_t>(&list[3]));
    }

    // A G_TEXRECT starting at the range's last command is read whole: the jump goes after it, and its two
    // commands outside the range are hashed.
    {
        std::vector<Gfx> list = {noop, noop, gfx(cmd(0xE4)), gfx(cmd(0xE1), 7), gfx(cmd(0xF1), 8), noop, end_dl};
        emu64::StaticRanges ranges;
        add_static(ranges, list.data(), 3);
        emu64::Program p;
        build(p, ranges, list);
        CHECK_EQ(p.counts.past_range, 1u);
        REQUIRE_EQ(p.operations.size(), 4u);
        CHECK_EQ(static_cast<int>(p.operations[2].kind), static_cast<int>(Op::rect));
        CHECK_EQ(p.operations[2].commands, 3u);
        CHECK_EQ(p.operations[3].gfx, &list[5]);
        CHECK_EQ(p.ranges[0].end, reinterpret_cast<uintptr_t>(&list[5]));
        CHECK_EQ(emu64::hash_ranges(p), p.hash);
        list[4].w1 = 9;
        CHECK(emu64::hash_ranges(p) != p.hash);
        list[4].w1 = 8;
        list[5].w1 = 9; // not read
        CHECK_EQ(emu64::hash_ranges(p), p.hash);
    }

    // A G_TRI2 run starting in the range is read whole, and the command dl_G_TRI2 reads to end it hashed with it.
    {
        std::vector<Gfx> list = {tri2(0, 1, 2, 3, 4, 5), tri2(1, 2, 3, 4, 5, 6), tri1(0, 1, 2), noop, noop, end_dl};
        emu64::StaticRanges ranges;
        add_static(ranges, list.data(), 1);
        emu64::Program p;
        build(p, ranges, list);
        CHECK_EQ(p.counts.past_range, 1u);
        REQUIRE_EQ(p.operations.size(), 2u);
        CHECK_EQ(p.operations[0].commands, 3u);
        CHECK_EQ(p.operations[0].count, 5u);
        CHECK_EQ(p.operations[1].gfx, &list[3]);
        CHECK_EQ(p.operations[1].commands, 0u);
        CHECK_EQ(p.ranges[0].end, reinterpret_cast<uintptr_t>(&list[4]));
        const uint64_t hash = p.hash;
        CHECK_EQ(emu64::hash_ranges(p), hash);
        list[3].w0 = cmd(0xE7); // the terminator, still not a G_TRI1 or G_TRI2
        CHECK(emu64::hash_ranges(p) != hash);
        list[3].w0 = cmd(0x00);
        list[4].w1 = 1; // not read
        CHECK_EQ(emu64::hash_ranges(p), hash);
    }

    // Past 1<<20 commands: a NOOP, then G_MW_CLIP's four commands at a time. The last starts at command
    // 1 + 4 * 262143 = (1 << 20) - 3, under the limit, and is read whole; the jump goes to (1 << 20) + 1.
    {
        std::vector<Gfx> list((1u << 20) + 8, noop);
        for (size_t i = 1; i + 4 <= (1u << 20) + 1; i += 4)
            list[i] = gfx(cmd(0xDB) | 0x04 << 16);
        const emu64::StaticRanges none;
        emu64::Program p;
        build(p, none, list);
        CHECK_EQ(p.counts.past_limit, 1u);
        CHECK_EQ(p.counts.past_range, 0u);
        REQUIRE_EQ(p.operations.size(), 1u + 262144u + 1u);
        CHECK_EQ(p.operations[262144].gfx, &list[(1u << 20) - 3]);
        CHECK_EQ(p.operations[262144].commands, 4u);
        const emu64::Operation& jump = p.operations.back();
        CHECK_EQ(static_cast<int>(jump.kind), static_cast<int>(Op::jump));
        CHECK_EQ(jump.gfx, &list[(1u << 20) + 1]);
    }
}

TEST_CASE("kit emu64 compile: the cache keeps a program per list and G_TEXTURE_GEN, and compiles changes again") {
    Library library;
    std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    const std::vector<Vtx> other = {shared(4)};
    const std::vector<Gfx> list = {vtx(0, 3, verts.data()), tri1(0, 1, 2), end_dl};
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    add_static(ranges, other);
    add_static(ranges, list);
    emu64::ProgramCache cache(ranges);

    emu64::Program* a = cache.find(list.data(), false);
    REQUIRE(a != nullptr);
    CHECK_EQ(cache.find(list.data(), false), a);
    CHECK_EQ(cache.compiled(), 1u);
    emu64::Program* b = cache.find(list.data(), true);
    REQUIRE(b != nullptr);
    CHECK(b != a);
    CHECK_EQ(cache.size(), 2u);
    CHECK_EQ(cache.compiled(), 2u);

    // A write elsewhere drops nothing; one over the vertices both programs read drops both.
    cache.mark_written(reinterpret_cast<uintptr_t>(other.data()), reinterpret_cast<uintptr_t>(other.data() + 1));
    CHECK_EQ(cache.size(), 2u);
    cache.mark_written(reinterpret_cast<uintptr_t>(&verts[1]), reinterpret_cast<uintptr_t>(&verts[2]));
    CHECK_EQ(cache.size(), 0u);
    emu64::Program* c = cache.find(list.data(), false);
    REQUIRE(c != nullptr);
    CHECK_EQ(cache.compiled(), 3u);
    CHECK_EQ(cache.size(), 1u);

    // Hashing again keeps an unchanged program, and compiles a changed one again, counted.
    cache.rehash();
    CHECK_EQ(cache.find(list.data(), false), c);
    CHECK_EQ(cache.compiled(), 3u);
    CHECK_EQ(cache.changed(), 0u);
    verts[0].ob[0] = 99;
    CHECK_EQ(cache.find(list.data(), false), c); // not hashed again yet
    cache.rehash();
    emu64::Program* d = cache.find(list.data(), false);
    REQUIRE(d != nullptr);
    CHECK_EQ(cache.compiled(), 4u);
    CHECK_EQ(cache.changed(), 1u);
    CHECK_EQ(d->vertices[0].position[0], 99.0f);
    CHECK_EQ(cache.size(), 1u);

    // A transient list is kept apart, and found again while its commands are the same.
    const std::vector<Gfx> transient = {tri1(0, 1, 2), end_dl};
    emu64::Program* t = cache.find(transient.data(), false);
    REQUIRE(t != nullptr);
    CHECK(t->transient);
    CHECK_EQ(cache.find(transient.data(), false), t);
    CHECK_EQ(cache.compiled(), 5u);
    CHECK_EQ(cache.size(), 1u);
    CHECK_EQ(cache.transients_kept(), 1u);
}

TEST_CASE("kit emu64 compile: a transient program is kept by its commands' words, and aged by tasks") {
    Library library;
    emu64::StaticRanges ranges;
    emu64::ProgramCache cache(ranges);

    // Found again while every word it compares is the same, each find counted.
    std::vector<Gfx> list = {prim_color, tri2(0, 1, 2, 2, 1, 0), texgen_off, end_dl};
    emu64::Program* a = cache.find(list.data(), false);
    REQUIRE(a != nullptr);
    CHECK(a->transient);
    CHECK_EQ(a->end, reinterpret_cast<uintptr_t>(list.data() + 4));
    CHECK_EQ(cache.find(list.data(), false), a);
    CHECK_EQ(cache.compiled(), 1u);
    CHECK_EQ(cache.transients(), 2u);

    // A second word the compile does not read, which the replay reads from the list as it runs, is not compared:
    // G_SETPRIMCOLOR's, and G_ENDDL's, which G_TRI2 peeks at by its first word.
    list[0].w1 = 0x55667788;
    list[3].w1 = 1;
    CHECK_EQ(cache.find(list.data(), false), a);
    CHECK_EQ(cache.compiled(), 1u);
    CHECK_EQ(cache.transients(), 3u);
    CHECK_EQ(cache.transients_kept(), 1u);

    // A draw's second word is, and G_GEOMETRYMODE's, and every first word: each compiles again.
    list[1].w1 = tri2(0, 1, 2, 0, 2, 1).w1;
    emu64::Program* b = cache.find(list.data(), false);
    REQUIRE(b != nullptr);
    CHECK_EQ(cache.compiled(), 2u);
    REQUIRE_EQ(b->faces.size(), 2u);
    check_face(b->faces[1], 3, 0, 2, 1);
    list[2].w1 = 0x40000;
    REQUIRE(cache.find(list.data(), false) != nullptr);
    CHECK_EQ(cache.compiled(), 3u);
    list[0].w0 ^= 1;
    REQUIRE(cache.find(list.data(), false) != nullptr);
    CHECK_EQ(cache.compiled(), 4u);
    list[3].w0 ^= 1;
    REQUIRE(cache.find(list.data(), false) != nullptr);
    CHECK_EQ(cache.compiled(), 5u);
    CHECK_EQ(cache.transients_kept(), 1u);

    // The padding between the words is not compared.
    if (offsetof(Gfx, w1) > sizeof(uint32_t)) {
        reinterpret_cast<unsigned char*>(&list[1])[sizeof(uint32_t)] ^= 0xFF;
        REQUIRE(cache.find(list.data(), false) != nullptr);
        CHECK_EQ(cache.compiled(), 5u);
    }

    // Under G_TEXTURE_GEN it is another program.
    REQUIRE(cache.find(list.data(), true) != nullptr);
    CHECK_EQ(cache.compiled(), 6u);
    CHECK_EQ(cache.transients_kept(), 2u);

    // Kept across one task with no find; dropped when two tasks pass with none.
    cache.begin_task();
    cache.begin_task();
    REQUIRE(cache.find(list.data(), false) != nullptr);
    CHECK_EQ(cache.compiled(), 6u);
    CHECK_EQ(cache.transients_kept(), 2u);
    cache.begin_task(); // the G_TEXTURE_GEN one, found in neither task before, is dropped
    CHECK_EQ(cache.transients_kept(), 1u);
    cache.begin_task();
    cache.begin_task();
    CHECK_EQ(cache.transients_kept(), 0u);
    REQUIRE(cache.find(list.data(), false) != nullptr);
    CHECK_EQ(cache.compiled(), 7u);

    // A list that comes into a static range compiles as a static list.
    add_static(ranges, list);
    emu64::Program* s = cache.find(list.data(), false);
    REQUIRE(s != nullptr);
    CHECK(!s->transient);
    CHECK_EQ(cache.compiled(), 8u);
    CHECK_EQ(cache.transients_kept(), 0u);
    CHECK_EQ(cache.size(), 1u);
}

TEST_CASE("kit emu64 compile: keeping a transient program past the limit drops the others first") {
    Library library;
    emu64::StaticRanges ranges;
    emu64::ProgramCache cache(ranges);
    const std::vector<Gfx> lists(emu64::transient_limit + 1, end_dl);
    for (uint32_t i = 0; i < emu64::transient_limit; ++i)
        REQUIRE(cache.find(&lists[i], false) != nullptr);
    CHECK_EQ(cache.transients_kept(), size_t{emu64::transient_limit});
    REQUIRE(cache.find(&lists[emu64::transient_limit], false) != nullptr);
    CHECK_EQ(cache.transients_kept(), 1u);
    REQUIRE(cache.find(&lists[0], false) != nullptr);
    CHECK_EQ(cache.compiled(), emu64::transient_limit + 2u);
    CHECK_EQ(cache.transients(), emu64::transient_limit + 2u);
}

TEST_CASE("kit emu64 compile: a write drops programs in compile order, whose handles go to the next compiles in it") {
    Library library;
    std::vector<Vtx> verts = {shared(1), shared(2), shared(3)};
    // Four lists back to back, each drawing the vertices, each under G_TEXTURE_GEN and not: eight keys.
    std::vector<Gfx> lists;
    for (int i = 0; i < 4; ++i) {
        lists.push_back(vtx(0, 3, verts.data()));
        lists.push_back(tri1(0, 1, 2));
        lists.push_back(end_dl);
    }
    const std::vector<Gfx> other = {vtx(0, 3, verts.data()), tri1(2, 1, 0), end_dl};
    emu64::StaticRanges ranges;
    add_static(ranges, verts);
    add_static(ranges, lists);
    add_static(ranges, other);
    auto key = [&](int k) {
        return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&lists[size_t(k / 2) * 3])) << 1 | uint64_t(k % 2);
    };

    // Two keys whose map, inserted first then second as the cache inserts them, iterates the second first: the
    // order in which the cache dropped them before.
    int first = -1, second = -1;
    for (int a = 0; a < 8 && first < 0; ++a) {
        for (int b = 0; b < 8 && first < 0; ++b) {
            if (a == b)
                continue;
            sonar::HashMap<uint64_t, int> map;
            REQUIRE(map.try_emplace(key(a), a).inserted);
            REQUIRE(map.try_emplace(key(b), b).inserted);
            if ((*map.begin()).value == b) {
                first = a;
                second = b;
            }
        }
    }
    REQUIRE(first >= 0);
    const auto list = [&](int k) { return &lists[size_t(k / 2) * 3]; };

    emu64::ProgramCache cache(ranges);
    emu64::Program* a = cache.find(list(first), first % 2 != 0);
    REQUIRE(a != nullptr);
    emu64::Program* b = cache.find(list(second), second % 2 != 0);
    REQUIRE(b != nullptr);
    REQUIRE_EQ(a->models.size(), 1u);
    REQUIRE_EQ(b->models.size(), 1u);
    const uint32_t a_mesh = sonar::handle_index(a->models[0].mesh.id);
    const uint32_t a_model = sonar::handle_index(a->models[0].model.id);
    const uint32_t b_mesh = sonar::handle_index(b->models[0].mesh.id);
    const uint32_t b_model = sonar::handle_index(b->models[0].model.id);
    CHECK(a_mesh != b_mesh);
    CHECK(a_model != b_model);

    // A write over the vertices drops both. Released with no frame in flight, their handles' slots are freed at
    // once, in drop order, and taken again first in, first out: the next compile takes the first compiled's.
    cache.mark_written(reinterpret_cast<uintptr_t>(&verts[0]), reinterpret_cast<uintptr_t>(&verts[1]));
    CHECK_EQ(cache.size(), 0u);
    emu64::Program* c = cache.find(other.data(), false);
    REQUIRE(c != nullptr);
    emu64::Program* d = cache.find(other.data(), true);
    REQUIRE(d != nullptr);
    REQUIRE_EQ(c->models.size(), 1u);
    REQUIRE_EQ(d->models.size(), 1u);
    CHECK_EQ(sonar::handle_index(c->models[0].mesh.id), a_mesh);
    CHECK_EQ(sonar::handle_index(c->models[0].model.id), a_model);
    CHECK_EQ(sonar::handle_index(d->models[0].mesh.id), b_mesh);
    CHECK_EQ(sonar::handle_index(d->models[0].model.id), b_model);
}
