// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's entry points on the kit on the null sink, each frame begun and submitted by the test: compiles kept over
// tasks and again after a write, a refresh or under validation, static ranges, forgotten owners, the counted cases and
// NULL arguments; the marks queued for the next task, texture matrices among what they cover, and strays; the anchor
// marker and the copy clear as a view of the whole display; the port's memory for the GX lists' copies; static texels'
// hashes, kept until a write over them or a refresh; and the views' ids, by kind and order, and the lights' snap. Each
// expected value is worked by hand from emu64.c in the Animal Crossing decompilation (dl_G_VTX, set_position,
// emu64_init and emu64_taskstart) and the kit's rules (emu64/emu64.h), never taken from a run.
#include <sonar/dev/render.h>
#include <sonar/kit/emu64/emu64.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int sl_test_emu64_c(void);

namespace {

using Gfx = sl_emu64_gfx;

// sl_init and the null sink's render module for one test case, with max_views views and max_snaps snaps a frame;
// sl_shutdown at its end.
class Library {
  public:
    explicit Library(uint32_t max_views = 0, uint32_t max_snaps = 0) {
        sl_init_desc init{};
        init.app_name = "kit-emu64-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.max_views = max_views;
        desc.max_snaps = max_snaps;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// An emu64, destroyed before the library stops.
class Emu {
  public:
    explicit Emu(uint32_t flags = 0) : emu(create(flags)) { REQUIRE(emu != nullptr); }
    static sl_emu64* create(uint32_t flags) {
        const sl_emu64_desc desc{.flags = flags};
        return sl_emu64_create(&desc);
    }
    ~Emu() { sl_emu64_destroy(emu); }
    Emu(const Emu&) = delete;
    Emu& operator=(const Emu&) = delete;

    sl_emu64* emu;
};

// gbi.h's Vtx as the port lays it out: ob[3], flag, tc[2], then cn[4].
struct Vtx {
    int16_t ob[3];
    uint16_t flag;
    int16_t tc[2];
    uint8_t cn[4];
};
static_assert(sizeof(Vtx) == 16, "a Vtx is 16 bytes");

// The N64's Mtx as the game writes it: 16 words of s15.16, 8 of integer parts, then 8 of fractions, each word two
// elements, the first in its high 16 bits; element (r, c) of the DOL matrix is element 4c + r.
struct N64Mtx {
    uint32_t words[16];
};

N64Mtx n64(const float (&m)[4][4]) {
    N64Mtx out{};
    for (int r = 0; r < 4; ++r) {
        for (int c = 0; c < 4; ++c) {
            const float whole = std::floor(m[r][c]);
            const int k = 4 * c + r;
            const int shift = k % 2 == 0 ? 16 : 0;
            out.words[k / 2] |= uint32_t{static_cast<uint16_t>(static_cast<int16_t>(whole))} << shift;
            out.words[8 + k / 2] |= uint32_t{static_cast<uint16_t>((m[r][c] - whole) * 65536.0f)} << shift;
        }
    }
    return out;
}

constexpr uint32_t cmd(uint32_t byte) { return byte << 24; }
Gfx gfx(uint32_t w0, uintptr_t w1 = 0) { return Gfx{w0, w1}; }
uintptr_t addr(const void* p) { return reinterpret_cast<uintptr_t>(p); }

// gsSPVertex: n in bits 12-19 and vn = (v0 + n) << 1 in bits 0-7.
Gfx vtx(uint32_t v0, uint32_t n, const Vtx* at) { return gfx(cmd(0x01) | n << 12 | (v0 + n) << 1, addr(at)); }
Gfx tri1(uint32_t a, uint32_t b, uint32_t c) { return gfx(cmd(0x05) | a * 2 << 16 | b * 2 << 8 | c * 2); }
// G_MTX's type byte: G_MTX_NOPUSH 1, G_MTX_LOAD 2, G_MTX_PROJECTION 4.
Gfx mtx(uint32_t type, const N64Mtx& m) { return gfx(cmd(0xDA) | type, addr(&m)); }
constexpr uint32_t mv_load = 0x03, proj_load = 0x06, proj_mul = 0x04;
Gfx call(const std::vector<Gfx>& to) { return gfx(cmd(0xDE), addr(to.data())); }
// An owner marker: a G_NOOP of tag SL_EMU64_TAG_OWNER, the owner in w1, 0 closing.
Gfx owner(uintptr_t id) { return gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16, id); }
// A part marker: a G_NOOP of tag SL_EMU64_TAG_PART, the part in w1; an owner marker of 0 closes it.
Gfx part(uintptr_t id) { return gfx(cmd(0x00) | SL_EMU64_TAG_PART << 16, id); }
Gfx prim(uint32_t color) { return gfx(cmd(0xFA), color); } // G_SETPRIMCOLOR
// G_MOVEWORD's G_MW_NUMLIGHT: the count times 24.
Gfx numlight(uint32_t n) { return gfx(cmd(0xDB) | 0x02 << 16, n * 24); }
// G_MOVEMEM's G_MV_LIGHT (10) for light n: offset (n + 1) * 3, so idx = n and the slot (idx - 1) & 7 = n - 1.
Gfx light(uint32_t n, const uint8_t* at) { return gfx(cmd(0xDC) | (n + 1) * 3 << 8 | 10, addr(at)); }
// A directional light, as record_test.cpp has it: color (0x40, 0x80, 0xC0), kc 0, its direction (0, 64, -32).
const uint8_t dir_light[16] = {0x40, 0x80, 0xC0, 0, 0x40, 0x80, 0xC0, 0, 0, 64, 0xE0, 0, 0, 0, 0, 0};
// gsDPFillRectangle(ulx, uly, lrx, lry): the lower right in w0, the upper left in w1.
Gfx fill(uint32_t ulx, uint32_t uly, uint32_t lrx, uint32_t lry) {
    return gfx(cmd(0xF6) | lrx << 14 | lry << 2, ulx << 14 | uly << 2);
}
const Gfx end_dl = gfx(cmd(0xDF));
const Gfx abort_cmd = gfx(cmd(0x20)); // a command byte outside emu64's table

Vtx vertex(int16_t x, int16_t y, int16_t z) { return Vtx{{x, y, z}, 0, {0, 0}, {0, 0, 127, 0xFF}}; }

// A perspective projection, and V: 2x a rotation about z with (10, 20, 30), as record_test.cpp has them.
const float pp_rows[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -3, -4}, {0, 0, -1, 0}};
const float v_rows[4][4] = {{0, -2, 0, 10}, {2, 0, 0, 20}, {0, 0, 2, 30}, {0, 0, 0, 1}};
// Two joints' model-views: a translation by (1, 2, 3) and one by (5, 6, 7).
const float a_rows[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 2}, {0, 0, 1, 3}, {0, 0, 0, 1}};
const float b_rows[4][4] = {{1, 0, 0, 5}, {0, 1, 0, 6}, {0, 0, 1, 7}, {0, 0, 0, 1}};

// gsDPSetCombineLERP(TEXEL0, 0, SHADE, 0, 0, 0, 0, TEXEL0) in both cycles: each stage reads tile 0's texel.
const Gfx modulate =
    gfx(cmd(0xFC) | 1 << 20 | 4 << 15 | 7 << 12 | 7 << 9 | 1 << 5 | 4,
        15u << 28 | 15u << 24 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 1u << 9 | 7u << 6 | 7u << 3 | 1u);
// A Dolphin I8 image 16 x 4 (ht 0, wd 15), 64 bytes, set up in tile 0 for the triangles after it.
constexpr size_t i8_bytes = 64;
std::vector<Gfx> dolphin_i8(const uint8_t* image) {
    return {gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 0 << 10 | 15, addr(image)), gfx(cmd(0xD2)),
            gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32)};
}

// The matrices the lists below load, and a triangle's vertices.
struct Scene {
    N64Mtx pp = n64(pp_rows), v = n64(v_rows), a = n64(a_rows), b = n64(b_rows);
    std::vector<Vtx> verts = {vertex(1, 2, 3), vertex(4, 5, 6), vertex(7, 8, 9)};

    // One program: the projection, V and a joint, then the triangle, a compiled draw when the list and the vertices
    // are static.
    std::vector<Gfx> triangle() const {
        return {mtx(proj_load, pp), mtx(proj_mul, v), mtx(mv_load, a), vtx(0, 3, verts.data()), tri1(0, 1, 2), end_dl};
    }
    // The triangle textured with image first, then, when given, again with image second: two draws.
    std::vector<Gfx> textured(const uint8_t* first, const uint8_t* second = nullptr) const {
        std::vector<Gfx> list = {modulate, gfx(cmd(0xD7) | 1)}; // G_TEXTURE on, tile 0
        for (const Gfx& g : dolphin_i8(first))
            list.push_back(g);
        for (const Gfx& g :
             {mtx(proj_load, pp), mtx(proj_mul, v), mtx(mv_load, a), vtx(0, 3, verts.data()), tri1(0, 1, 2)})
            list.push_back(g);
        if (second) {
            for (const Gfx& g : dolphin_i8(second))
                list.push_back(g);
            list.push_back(tri1(0, 1, 2));
        }
        list.push_back(end_dl);
        return list;
    }
};

template <class T>
void add_static(sl_emu64* emu, const std::vector<T>& v) {
    REQUIRE(addr(v.data()) >= 0x10000000u); // seg2k0 takes host pointers as they are
    sl_emu64_static_range(emu, v.data(), v.data() + v.size());
}

// A task recorded into a frame begun and submitted here, then presented into r at alpha.
void task(sl_emu64* emu, const Gfx* list, sl_resolved_frame& r, float alpha = 1.0f) {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_emu64_task(emu, frame, list);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present_resolved(alpha, &r), SL_OK);
}

// The texture each draw binds in slot 0, 0 for none.
std::vector<uint32_t> bound(const sl_resolved_frame& r) {
    std::vector<uint32_t> ids;
    for (uint32_t d = 0; d < r.draw_count; ++d)
        ids.push_back(r.draws[d].desc.texture_count ? r.draws[d].desc.textures[0].texture.id : 0u);
    return ids;
}

sl_emu64_stats stats(const sl_emu64* emu) {
    sl_emu64_stats s;
    std::memset(static_cast<void*>(&s), 0xFF, sizeof s); // every count is written
    s.struct_size = sizeof s;
    CHECK_EQ(sl_emu64_get_stats(emu, &s), emu ? SL_OK : SL_ERROR_INVALID_ARGUMENT);
    return s;
}

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid + s.overflows;
}

} // namespace

TEST_CASE("kit emu64: the entry points' header compiles as C") {
    Library library;
    CHECK_EQ(sl_test_emu64_c(), 0);
}

TEST_CASE("kit emu64: a static list compiles once over two tasks, and again after a write over its commands") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> list = scene.triangle();
    const std::vector<Gfx> elsewhere = {end_dl, end_dl};
    add_static(e.emu, list);
    add_static(e.emu, scene.verts);
    add_static(e.emu, elsewhere);
    sl_resolved_frame r;

    // One list, one program, its triangle one model: an instance in each task.
    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r);
    sl_emu64_stats s = stats(e.emu);
    CHECK_EQ(s.compiles, 1u);
    CHECK_EQ(s.recompiles, 0u);
    CHECK_EQ(s.programs, 1u);
    CHECK_EQ(s.list_holes, 0u);
    CHECK_EQ(s.vertex_holes, 0u);
    CHECK_EQ(s.cpu_draws, 0u);
    CHECK_EQ(s.instances, 1u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(r.draw_count, 1u);

    // A write over memory no program read drops nothing.
    sl_emu64_written(e.emu, elsewhere.data(), elsewhere.data() + elsewhere.size());
    task(e.emu, list.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.compiles, 1u);
    CHECK_EQ(s.recompiles, 0u);
    CHECK_EQ(s.programs, 1u);

    // A write over its second command drops its program, which the next task compiles again.
    sl_emu64_written(e.emu, &list[1], &list[2]);
    CHECK_EQ(stats(e.emu).programs, 0u);
    task(e.emu, list.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.compiles, 2u);
    CHECK_EQ(s.recompiles, 1u);
    CHECK_EQ(s.programs, 1u);
    CHECK_EQ(s.instances, 1u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a changed static vertex draws stale until a refresh, and compiles again under validation") {
    for (const uint32_t flags : {0u, SL_EMU64_VALIDATE}) {
        Library library;
        Emu e(flags);
        Scene scene;
        const std::vector<Gfx> list = scene.triangle();
        add_static(e.emu, list);
        add_static(e.emu, scene.verts);
        sl_resolved_frame r;
        task(e.emu, list.data(), r);
        REQUIRE_EQ(r.draw_count, 1u);
        const uint32_t first = r.draws[0].desc.mesh.id;
        CHECK(first != 0u);

        // An unchanged list compiles once, under validation too, whose hash is the same.
        task(e.emu, list.data(), r);
        CHECK_EQ(stats(e.emu).compiles, 1u);

        scene.verts[1].ob[0] = 40;
        task(e.emu, list.data(), r);
        REQUIRE_EQ(r.draw_count, 1u);
        sl_emu64_stats s = stats(e.emu);
        if (flags == 0) {
            // Drawn stale: the model compiled before the change.
            CHECK_EQ(s.compiles, 1u);
            CHECK_EQ(s.recompiles, 0u);
            CHECK_EQ(r.draws[0].desc.mesh.id, first);
            sl_emu64_refresh(e.emu);
            task(e.emu, list.data(), r);
            REQUIRE_EQ(r.draw_count, 1u);
            s = stats(e.emu);
        }
        // Its hash changed: dropped and compiled again, with a new model.
        CHECK_EQ(s.compiles, 2u);
        CHECK_EQ(s.recompiles, 1u);
        CHECK_EQ(s.programs, 1u);
        CHECK(r.draws[0].desc.mesh.id != first);
        CHECK_EQ(problems(), 0u);
    }
}

TEST_CASE("kit emu64: static texels keep their hash until a write over them or a refresh, and not under validation") {
    for (const uint32_t flags : {0u, SL_EMU64_VALIDATE}) {
        Library library;
        Emu e(flags);
        Scene scene;
        // Two images in one static range, a then b.
        std::vector<uint8_t> images(2 * i8_bytes);
        std::memset(images.data(), 0x10, i8_bytes);
        std::memset(images.data() + i8_bytes, 0x20, i8_bytes);
        const uint8_t* a = images.data();
        const uint8_t* b = images.data() + i8_bytes;
        const std::vector<Gfx> list = scene.textured(a, b);
        add_static(e.emu, list);
        add_static(e.emu, scene.verts);
        add_static(e.emu, images);
        sl_resolved_frame r;
        task(e.emu, list.data(), r);
        REQUIRE_EQ(r.draw_count, 2u);
        const std::vector<uint32_t> first = bound(r);
        REQUIRE(first[0] != 0u);
        REQUIRE(first[1] != 0u);
        CHECK(first[0] != first[1]);
        task(e.emu, list.data(), r);
        CHECK(bound(r) == first);

        // a changed in place.
        images[0] = 0x11;
        task(e.emu, list.data(), r);
        std::vector<uint32_t> now = bound(r);
        if (flags == 0) {
            // Stale until a write over it is reported; then a's texture is made again and b's kept.
            CHECK(now == first);
            sl_emu64_written(e.emu, a, a + 1);
            task(e.emu, list.data(), r);
            now = bound(r);
        }
        CHECK(now[0] != 0u);
        CHECK(now[0] != first[0]);
        CHECK(now[0] != first[1]);
        CHECK_EQ(now[1], first[1]);
        const uint32_t changed = now[0];

        // a and b changed again in place; a write reported over a alone.
        images[0] = 0x12;
        images[i8_bytes] = 0x21;
        sl_emu64_written(e.emu, a, a + i8_bytes);
        task(e.emu, list.data(), r);
        now = bound(r);
        CHECK(now[0] != changed);
        if (flags == 0) {
            // b's hash is kept over a write beside it: stale until a refresh drops every static texels' hash.
            CHECK_EQ(now[1], first[1]);
            sl_emu64_refresh(e.emu);
            task(e.emu, list.data(), r);
            now = bound(r);
        }
        CHECK(now[1] != 0u);
        CHECK(now[1] != first[1]);
        CHECK_EQ(problems(), 0u);
    }
}

TEST_CASE("kit emu64: texels outside every range are read again at each task") {
    Library library;
    Emu e;
    Scene scene;
    std::vector<uint8_t> loose(i8_bytes, 0x30);
    const std::vector<Gfx> list = scene.textured(loose.data());
    add_static(e.emu, list);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    task(e.emu, list.data(), r);
    REQUIRE_EQ(r.draw_count, 1u);
    const uint32_t first = bound(r)[0];
    REQUIRE(first != 0u);
    loose[0] = 0x31;
    task(e.emu, list.data(), r);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK(bound(r)[0] != 0u);
    CHECK(bound(r)[0] != first);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a list outside every range compiles transiently, and with models once a range holds it") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> list = scene.triangle();
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;

    // Transient at each task: its G_VTX a vertex hole and its triangle a CPU draw, a frame mesh, and no program kept
    // but the transient one, compiled once and found again by its commands.
    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r);
    sl_emu64_stats s = stats(e.emu);
    CHECK_EQ(s.compiles, 1u);
    CHECK_EQ(s.list_holes, 2u);
    CHECK_EQ(s.programs, 0u);
    CHECK_EQ(s.vertex_holes, 2u);
    CHECK_EQ(s.cpu_draws, 2u);
    CHECK_EQ(s.instances, 0u);
    CHECK_EQ(r.frame_mesh_count, 1u);

    // Its range added: static at its next compile, kept after it.
    add_static(e.emu, list);
    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.compiles, 2u);
    CHECK_EQ(s.recompiles, 0u);
    CHECK_EQ(s.list_holes, 2u);
    CHECK_EQ(s.programs, 1u);
    CHECK_EQ(s.vertex_holes, 2u);
    CHECK_EQ(s.cpu_draws, 2u);
    CHECK_EQ(s.instances, 1u);
    CHECK_EQ(r.frame_mesh_count, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a forgotten owner's instance does not match in the frame after, and the other's does") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        prim(0x10203040), // 2
        owner(1),
        mtx(mv_load, scene.a),
        call(model), // instance SL_ID(1, 0), transform 1
        owner(0),
        owner(2),
        mtx(mv_load, scene.b),
        call(model), // instance SL_ID(2, 0), transform 2
        owner(0),
        end_dl,
    };
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;

    // The second frame: both instances match the first's, and nothing changed blends.
    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r, 0.5f);
    REQUIRE_EQ(r.xform_count, 2u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 2u);
    CHECK(r.draw_blends == nullptr);

    // The third, after owner 1 is forgotten, with another primitive color, which blends a matched instance's draw.
    list[2] = prim(0x11213141);
    sl_emu64_written(e.emu, &list[2], &list[3]);
    sl_emu64_forget(e.emu, 1);
    task(e.emu, list.data(), r, 0.5f);
    REQUIRE_EQ(r.xform_count, 2u);
    CHECK_EQ(r.snaps[0], uint8_t{SL_SNAP_FORGET});
    CHECK_EQ(r.snaps[1], uint8_t{SL_SNAP_NONE});
    REQUIRE_EQ(r.draw_count, 2u);
    REQUIRE(r.draw_blends != nullptr);
    CHECK_EQ(r.draw_blends[0], 0u);
    CHECK_EQ(r.draw_blends[1], 1u);
    const sl_emu64_stats s = stats(e.emu);
    CHECK_EQ(s.instances, 2u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: texture matrices snap with their owner after sl_emu64_forget, sl_emu64_snap and snap_all") {
    Library library;
    Emu e;
    Scene scene;
    // A model reading generator 0 through its texture matrix: gsDPSetCombineLERP(TEXEL0, 0, SHADE, 0, 0, 0, 0,
    // TEXEL0) in both cycles, G_TEXTURE on for tile 0, and an I8 image of 16 x 4 loaded into it.
    static const uint8_t image[64] = {1};
    const std::vector<Gfx> model = {
        gfx(cmd(0xFC) | 1 << 20 | 4 << 15 | 7 << 12 | 7 << 9 | 1 << 5 | 4,
            15u << 28 | 15u << 24 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 1u << 9 | 7u << 6 | 7u << 3 | 1u),
        gfx(cmd(0xD7) | 1),
        gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 0 << 10 | 15, addr(image)),
        gfx(cmd(0xD2)),
        gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32),
        vtx(0, 3, scene.verts.data()),
        tri1(0, 1, 2),
        end_dl,
    };
    // A list outside every range: a CPU draw, through the same texture matrix.
    const std::vector<Gfx> transient = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    // Owner 1: its joint, then the instance's texture matrix and the frame mesh's; owner 2: its joint and the
    // instance's. Transforms 0 to 2 are owner 1's, 3 and 4 owner 2's.
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        owner(1),
        mtx(mv_load, scene.a),
        call(model),
        call(transient),
        owner(0),
        owner(2),
        mtx(mv_load, scene.b),
        call(model),
        owner(0),
        end_dl,
    };
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    const auto check = [&](uint8_t first) {
        REQUIRE_EQ(r.xform_count, 5u);
        REQUIRE_EQ(r.draw_count, 3u);
        for (uint32_t d = 0; d < 3; ++d) {
            REQUIRE_EQ(r.draws[d].desc.texture_xform_count, 1u);
            CHECK_EQ(r.draws[d].desc.texture_xforms[0].id, d + (d == 2 ? 3u : 2u)); // 2, 3 and 5: handles
        }
        for (uint32_t i = 0; i < 5; ++i)
            CHECK_EQ(r.snaps[i], i < 3 ? first : uint8_t{SL_SNAP_NONE});
        REQUIRE_EQ(r.frame_mesh_count, 1u);
        CHECK_EQ(r.frame_mesh_snaps[0], first);
    };

    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_NONE);
    sl_emu64_forget(e.emu, 1);
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_FORGET);
    sl_emu64_snap(e.emu, 1);
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_EXPLICIT);
    // A mark is for the next task alone.
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_NONE);
    sl_emu64_snap_all(e.emu);
    task(e.emu, list.data(), r, 0.5f);
    REQUIRE_EQ(r.xform_count, 5u);
    CHECK_EQ(r.snap_counts[SL_SNAP_ALL], 5u);
    CHECK_EQ(r.frame_mesh_snaps[0], uint8_t{SL_SNAP_ALL});
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_NONE);
    CHECK_EQ(stats(e.emu).refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: sl_emu64_snap_lights snaps the next task's lights and nothing else") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    // Owner 1: its joint, transform 0, then its light's, transform 1, as the instance records the lights.
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        numlight(1),
        light(1, dir_light),
        owner(1),
        mtx(mv_load, scene.a),
        call(model),
        owner(0),
        end_dl,
    };
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    const auto check = [&](uint8_t light) {
        REQUIRE_EQ(r.xform_count, 2u);
        REQUIRE_EQ(r.light_count, 1u);
        CHECK_EQ(r.lights[0].xform.id, 2u);
        CHECK_EQ(r.snaps[0], uint8_t{SL_SNAP_NONE});
        CHECK_EQ(r.snaps[1], light);
    };
    task(e.emu, list.data(), r);
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_NONE);
    sl_emu64_snap_lights(e.emu);
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_EXPLICIT);
    // For the next task alone.
    task(e.emu, list.data(), r, 0.5f);
    check(SL_SNAP_NONE);
    CHECK_EQ(stats(e.emu).refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a view keeps its id when a task adds a 2D view before it, and its camera blends") {
    Library library;
    Emu e;
    Scene scene;
    // V moved by 2 along x by the second task.
    const float v2_rows[4][4] = {{0, -2, 0, 12}, {2, 0, 0, 20}, {0, 0, 2, 30}, {0, 0, 0, 1}};
    const N64Mtx v2 = n64(v2_rows);
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    // The scene's view, then the rectangles' 2D view.
    const std::vector<Gfx> first = {
        mtx(proj_load, scene.pp), mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),    call(model),
        fill(20, 10, 100, 60),    end_dl,
    };
    // A 2D view before the scene's, then the scene's and a second 2D view.
    const std::vector<Gfx> second = {
        fill(20, 10, 100, 60),
        mtx(proj_load, scene.pp),
        mtx(proj_mul, v2),
        mtx(mv_load, scene.a),
        call(model),
        fill(20, 10, 100, 60),
        end_dl,
    };
    add_static(e.emu, first);
    add_static(e.emu, second);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    task(e.emu, first.data(), r);
    REQUIRE_EQ(r.view_count, 2u);
    const uint64_t scene_id = r.views[0].id, flat_id = r.views[1].id;
    CHECK_EQ(r.views[0].anchor, SL_ANCHOR_STRETCH);
    CHECK_EQ(r.views[1].flags & SL_VIEW_2D, SL_VIEW_2D);
    CHECK(scene_id != 0u);
    CHECK(flat_id != 0u);
    CHECK(scene_id != flat_id);

    // The scene's view at place 1 keeps its id and blends its camera halfway, with history; the first 2D view keeps
    // the 2D view's id, and the second, of a new order, has its own and no previous.
    task(e.emu, second.data(), r, 0.5f);
    REQUIRE_EQ(r.view_count, 3u);
    CHECK_EQ(r.views[0].id, flat_id);
    CHECK_EQ(r.views[1].id, scene_id);
    CHECK(r.views[2].id != 0u);
    CHECK(r.views[2].id != flat_id);
    CHECK(r.views[2].id != scene_id);
    CHECK_NEAR(r.views[1].camera.view.m[0][3], 11.0f, 1e-5f);
    CHECK_EQ(r.view_history[0], 1u);
    CHECK_EQ(r.view_history[1], 1u);
    CHECK_EQ(r.view_history[2], 0u);
    CHECK_EQ(r.previous_cameras[1].view.m[0][3], 10.0f);

    // Again, the same: each view keeps its id at its place.
    const uint64_t second_ids[3] = {r.views[0].id, r.views[1].id, r.views[2].id};
    task(e.emu, second.data(), r, 0.5f);
    REQUIRE_EQ(r.view_count, 3u);
    for (uint32_t v = 0; v < 3; ++v) {
        CHECK_EQ(r.views[v].id, second_ids[v]);
        CHECK_EQ(r.view_history[v], 1u);
    }
    CHECK_EQ(stats(e.emu).refused, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: the marks apply to the next task in the order queued, a refusal counted in refused") {
    Library library(0, 2);
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    // Owners 1 to 4, each one joint: transform i is owner i + 1's.
    std::vector<Gfx> list = {mtx(proj_load, scene.pp), mtx(proj_mul, scene.v), mtx(mv_load, scene.a)};
    for (uintptr_t o = 1; o <= 4; ++o)
        list.insert(list.end(), {owner(o), call(model), owner(0)});
    list.push_back(end_dl);
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    const auto check = [&](const uint8_t (&causes)[4]) {
        REQUIRE_EQ(r.xform_count, 4u);
        for (uint32_t i = 0; i < 4; ++i)
            CHECK_EQ(r.snaps[i], causes[i]);
    };
    task(e.emu, list.data(), r);

    // max_snaps 2: the first two snaps queued are taken, the third refused.
    sl_emu64_snap(e.emu, 3);
    sl_emu64_snap(e.emu, 1);
    sl_emu64_snap(e.emu, 2);
    task(e.emu, list.data(), r, 0.5f);
    check({SL_SNAP_EXPLICIT, SL_SNAP_NONE, SL_SNAP_EXPLICIT, SL_SNAP_NONE});
    CHECK_EQ(stats(e.emu).refused, 1u);
    CHECK_EQ(problems(), 1u); // core's overflow

    // The forgets go first, within their own max_snaps, and leave the snaps theirs; the snap-all last.
    sl_emu64_forget(e.emu, 4);
    sl_emu64_forget(e.emu, 2);
    sl_emu64_snap(e.emu, 1);
    sl_emu64_snap(e.emu, 3);
    task(e.emu, list.data(), r, 0.5f);
    check({SL_SNAP_EXPLICIT, SL_SNAP_FORGET, SL_SNAP_EXPLICIT, SL_SNAP_FORGET});
    sl_emu64_snap(e.emu, 1);
    sl_emu64_snap_all(e.emu);
    task(e.emu, list.data(), r, 0.5f);
    check({SL_SNAP_ALL, SL_SNAP_ALL, SL_SNAP_ALL, SL_SNAP_ALL});
    task(e.emu, list.data(), r, 0.5f);
    check({SL_SNAP_NONE, SL_SNAP_NONE, SL_SNAP_NONE, SL_SNAP_NONE});
    CHECK_EQ(stats(e.emu).refused, 1u);
    CHECK_EQ(problems(), 1u);
}

TEST_CASE("kit emu64: a stray part, an out-of-range part, a stray close and a part left open count in strays") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),
        part(1), // outside every owner: 1
        owner(0),
        owner(5),
        part(1u << 24), // out of range: 2
        call(model),
        owner(0),
        owner(0),
        owner(0), // a stray close: 3
        owner(6),
        part(1),
        call(model),
        end_dl, // part 1 and owner 6 left open: 5
    };
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    task(e.emu, list.data(), r);
    sl_emu64_stats s = stats(e.emu);
    CHECK_EQ(s.strays, 5u);
    CHECK_EQ(s.refused, 0u);
    task(e.emu, list.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.strays, 10u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a vertex hole, a CPU draw, an abort and a view past max_views each count once") {
    Library library(1);
    Emu e;
    Scene scene;
    const std::vector<Vtx> moving = scene.verts; // not static: read at replay
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> counted = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),
        call(model),              // an instance, in view 1
        vtx(0, 3, moving.data()), // a vertex hole
        tri1(0, 1, 2),            // a CPU draw, in view 1
        fill(20, 10, 100, 60),    // the NDC view, past max_views 1
        abort_cmd,                // ends the task
        end_dl,
    };
    const std::vector<Gfx> two = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),
        call(model),
        mtx(mv_load, scene.b),
        call(model),
        end_dl,
    };
    add_static(e.emu, counted);
    add_static(e.emu, two);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;

    task(e.emu, counted.data(), r);
    CHECK_EQ(r.draw_count, 2u);
    sl_emu64_stats s = stats(e.emu);
    CHECK_EQ(s.vertex_holes, 1u);
    CHECK_EQ(s.cpu_draws, 1u);
    CHECK_EQ(s.refused, 1u);
    CHECK_EQ(s.view_overflows, 1u);
    CHECK_EQ(s.list_holes, 0u);
    CHECK_EQ(s.instances, 1u);

    // Two instances and nothing counted; the counts stay, and instances is this task's.
    task(e.emu, two.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.instances, 2u);
    CHECK_EQ(s.vertex_holes, 1u);
    CHECK_EQ(s.cpu_draws, 1u);
    CHECK_EQ(s.refused, 1u);
    CHECK_EQ(s.view_overflows, 1u);

    // Again: each counted twice from create on, and the last task's one instance alone.
    task(e.emu, counted.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.instances, 1u);
    CHECK_EQ(s.vertex_holes, 2u);
    CHECK_EQ(s.cpu_draws, 2u);
    CHECK_EQ(s.refused, 2u);
    CHECK_EQ(s.view_overflows, 2u);
}

// The view's clear flags, colour and depth.
bool clears(const sl_view_desc& v) {
    return (v.flags & (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH)) == (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH);
}
bool clears_nothing(const sl_view_desc& v) { return (v.flags & (SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH)) == 0; }

// The clear view: the whole display, with no viewport and no scissor, under the identity camera and projection.
void check_clear_view(const sl_view_desc& v) {
    CHECK(clears(v));
    CHECK_EQ(v.target, uint32_t{SL_TARGET_MAIN});
    CHECK_EQ(static_cast<int>(v.anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(v.viewport.width, 0.0f);
    CHECK_EQ(v.viewport.height, 0.0f);
    CHECK_EQ(v.scissor.width, 0u);
    CHECK_EQ(v.scissor.height, 0u);
    const sl_mat34 camera = sl_mat34_identity();
    const sl_mat44 projection = sl_mat44_identity();
    CHECK_EQ(std::memcmp(&v.camera.view, &camera, sizeof camera), 0);
    CHECK_EQ(std::memcmp(&v.camera.projection, &projection, sizeof projection), 0);
}

TEST_CASE("kit emu64: the copy clear is a view of the whole display") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    // Two views: V's for the instance, then the NDC view for the rectangle.
    const std::vector<Gfx> two = {
        mtx(proj_load, scene.pp), mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),    call(model),
        fill(20, 10, 100, 60),    end_dl,
    };
    // A task that draws nothing: it adds no view, so no clear view either.
    const std::vector<Gfx> empty = {mtx(proj_load, scene.pp), mtx(proj_mul, scene.v), end_dl};
    add_static(e.emu, two);
    add_static(e.emu, empty);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;

    // Before any sl_emu64_set_clear, no view clears, and there is no clear view.
    task(e.emu, two.data(), r);
    REQUIRE_EQ(r.view_count, 2u);
    CHECK(clears_nothing(r.views[0]));
    CHECK(clears_nothing(r.views[1]));

    // R 0xFF, G 0, B 0, A 0x80, and far depth: the clear view comes first and clears to them, and the task's own
    // two views after it clear nothing.
    sl_emu64_set_clear(e.emu, 0xFF000080u, 0xFFFFFFu);
    for (int round = 0; round < 2; ++round) { // and again in the task after, with no new call
        task(e.emu, two.data(), r);
        REQUIRE_EQ(r.view_count, 3u);
        check_clear_view(r.views[0]);
        CHECK_EQ(r.views[0].clear_color.x, 1.0f);
        CHECK_EQ(r.views[0].clear_color.y, 0.0f);
        CHECK_EQ(r.views[0].clear_color.z, 0.0f);
        CHECK_EQ(r.views[0].clear_color.w, 128.0f / 255.0f);
        CHECK_EQ(r.views[0].clear_depth, 1.0f);
        CHECK(clears_nothing(r.views[1]));
        CHECK(clears_nothing(r.views[2]));
        // The task's views keep their own viewport, and no draw is in the clear view.
        CHECK_EQ(r.views[1].viewport.width, 640.0f);
        REQUIRE_EQ(r.draw_count, 2u);
        CHECK_EQ(r.draws[0].view.id, 2u);
        CHECK_EQ(r.draws[1].view.id, 3u);
    }

    // A task with no draw adds no view.
    task(e.emu, empty.data(), r);
    CHECK_EQ(r.view_count, 0u);
    CHECK_EQ(r.draw_count, 0u);

    // A z above 0xFFFFFF clears to 1, as 0xFFFFFF does; a z of 0 to the near plane.
    sl_emu64_set_clear(e.emu, 0x00FF00FFu, 0x1000000u);
    task(e.emu, two.data(), r);
    REQUIRE_EQ(r.view_count, 3u);
    check_clear_view(r.views[0]);
    CHECK_EQ(r.views[0].clear_color.x, 0.0f);
    CHECK_EQ(r.views[0].clear_color.y, 1.0f);
    CHECK_EQ(r.views[0].clear_color.w, 1.0f);
    CHECK_EQ(r.views[0].clear_depth, 1.0f);
    sl_emu64_set_clear(e.emu, 0, 0);
    task(e.emu, two.data(), r);
    REQUIRE_EQ(r.view_count, 3u);
    check_clear_view(r.views[0]);
    CHECK_EQ(r.views[0].clear_depth, 0.0f);

    // A NULL emu is ignored.
    sl_emu64_set_clear(nullptr, 0xFFFFFFFFu, 0);
    CHECK_EQ(stats(e.emu).refused, 0u);
    CHECK_EQ(stats(e.emu).view_overflows, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: a clear view core refuses counts in view_overflows, and the view after tries again") {
    Library library(1); // one view a frame
    Emu e;
    Scene scene;
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> two = {
        mtx(proj_load, scene.pp), mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),    call(model),
        fill(20, 10, 100, 60),    end_dl,
    };
    add_static(e.emu, two);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    sl_resolved_frame r;
    // The clear view takes the frame's one view, and each of the task's two is refused.
    sl_emu64_set_clear(e.emu, 0xFF000080u, 0xFFFFFFu);
    task(e.emu, two.data(), r);
    REQUIRE_EQ(r.view_count, 1u);
    check_clear_view(r.views[0]);
    CHECK_EQ(r.draw_count, 0u);
    CHECK_EQ(stats(e.emu).view_overflows, 2u);

    // With the frame's view taken before the task, the clear view is refused at each of the task's two views.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_view_desc other{};
    other.target = SL_TARGET_MAIN;
    other.camera.view = sl_mat34_identity();
    other.camera.projection = sl_mat44_identity();
    REQUIRE(sl_frame_view(frame, &other).id != 0);
    sl_emu64_task(e.emu, frame, two.data());
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present_resolved(1.0f, &r), SL_OK);
    REQUIRE_EQ(r.view_count, 1u);
    CHECK(clears_nothing(r.views[0]));
    CHECK_EQ(stats(e.emu).view_overflows, 4u);
}

// An anchor marker: a G_NOOP of tag SL_EMU64_TAG_ANCHOR, the mark in w1.
Gfx anchor(uintptr_t to) { return gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, to); }

TEST_CASE("kit emu64: an anchor marker sets the anchor of the draws after it") {
    Library library;
    Emu e;
    Scene scene;
    const std::vector<Vtx> moving = scene.verts; // not static: read at replay, so its triangle is a CPU draw
    const std::vector<Gfx> model = {vtx(0, 3, scene.verts.data()), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        mtx(mv_load, scene.a),
        call(model),               // draw 0, an instance: centered, as a task starts
        vtx(0, 3, moving.data()),  //
        tri1(0, 1, 2),             // draw 1, a CPU draw: centered
        fill(20, 10, 100, 60),     // draw 2, a rectangle: centered
        anchor(SL_ANCHOR_STRETCH), //
        call(model),               // draw 3: stretched
        vtx(0, 3, moving.data()),  //
        tri1(0, 1, 2),             // draw 4: stretched
        fill(20, 10, 100, 60),     // draw 5: stretched
        // No anchor, each a stray that sets nothing: column 4, both rows, and a bit beside the rows and the kit's.
        anchor(4),
        anchor(SL_ANCHOR_LEFT | SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM),
        anchor(SL_ANCHOR_LEFT | 0x40),
        anchor(SL_ANCHOR_LEFT | 0x200),
        call(model),              // draw 6: stretched still
        anchor(SL_ANCHOR_CENTER), //
        call(model),              // draw 7: centered
        vtx(0, 3, moving.data()), //
        tri1(0, 1, 2),            // draw 8: centered
        fill(20, 10, 100, 60),    // draw 9: centered
        anchor(SL_ANCHOR_RIGHT),  //
        call(model),              // draw 10: right, to the task's end
        end_dl,
    };
    add_static(e.emu, list);
    add_static(e.emu, model);
    add_static(e.emu, scene.verts);
    const sl_anchor expected[11] = {
        SL_ANCHOR_CENTER,  SL_ANCHOR_CENTER, SL_ANCHOR_CENTER, SL_ANCHOR_STRETCH, SL_ANCHOR_STRETCH, SL_ANCHOR_STRETCH,
        SL_ANCHOR_STRETCH, SL_ANCHOR_CENTER, SL_ANCHOR_CENTER, SL_ANCHOR_CENTER,  SL_ANCHOR_RIGHT,
    };
    sl_resolved_frame r;
    for (uint64_t round = 1; round <= 2; ++round) { // the task after starts centered, whatever the last one left
        task(e.emu, list.data(), r);
        REQUIRE_EQ(r.draw_count, 11u);
        for (uint32_t d = 0; d < 11; ++d)
            CHECK_EQ(static_cast<int>(r.draws[d].desc.anchor), static_cast<int>(expected[d]));
        const sl_emu64_stats s = stats(e.emu);
        CHECK_EQ(s.strays, 4 * round);
        CHECK_EQ(s.refused, 0u);
        CHECK_EQ(s.cpu_draws, 3 * round);
        CHECK_EQ(s.instances, 5u);
    }
    // The marker moves no view of the scene, which its shape stretches. The rectangles' view is 2D, and takes the
    // anchor of the marker it is drawn under.
    for (uint32_t d = 0; d < 11; ++d) {
        const bool rectangle = d == 2 || d == 5 || d == 9;
        const sl_view_desc& v = r.views[r.draws[d].view.id - 1];
        CHECK_EQ(static_cast<int>(v.anchor), static_cast<int>(rectangle ? expected[d] : SL_ANCHOR_STRETCH));
        CHECK_EQ(v.flags & SL_VIEW_2D, rectangle ? SL_VIEW_2D : 0u);
    }

    // Every anchor is a mark, each column with no row and with either, with the kit's bit and without: no stray,
    // and the draw after it carries the anchor without the bit.
    std::vector<Gfx> marks = {mtx(proj_load, scene.pp), mtx(proj_mul, scene.v), mtx(mv_load, scene.a)};
    std::vector<uint32_t> anchors;
    for (uint32_t column = SL_ANCHOR_CENTER; column <= SL_ANCHOR_STRETCH; ++column) {
        for (const uint32_t row : {0u, uint32_t{SL_ANCHOR_TOP}, uint32_t{SL_ANCHOR_BOTTOM}}) {
            for (const uint32_t bit : {0u, SL_EMU64_ANCHOR_FRAME}) {
                marks.push_back(anchor(column | row | bit));
                marks.push_back(call(model));
                anchors.push_back(column | row);
            }
        }
    }
    marks.push_back(end_dl);
    add_static(e.emu, marks);
    task(e.emu, marks.data(), r);
    REQUIRE_EQ(r.draw_count, 24u);
    for (uint32_t d = 0; d < 24; ++d)
        CHECK_EQ(static_cast<uint32_t>(r.draws[d].desc.anchor), anchors[d]);
    CHECK_EQ(stats(e.emu).strays, 8u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64: NULL arguments and empty ranges do nothing") {
    Library library;
    Scene scene;
    const std::vector<Gfx> list = scene.triangle();
    sl_emu64_stats s = stats(nullptr); // zeroed
    const sl_emu64_stats zero{};
    CHECK_EQ(std::memcmp(&s, &zero, sizeof s), 0);

    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    sl_emu64_destroy(nullptr);
    sl_emu64_static_range(nullptr, list.data(), list.data() + list.size());
    sl_emu64_written(nullptr, list.data(), list.data() + list.size());
    sl_emu64_task(nullptr, frame, list.data());
    sl_emu64_forget(nullptr, 1);
    sl_emu64_snap(nullptr, 1);
    sl_emu64_snap_all(nullptr);
    sl_emu64_refresh(nullptr);
    sl_emu64_set_clear(nullptr, 0xFF000080u, 0xFFFFFFu);
    sl_emu64_set_memory(nullptr, nullptr, nullptr);
    CHECK_EQ(sl_emu64_get_stats(nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);

    Emu e;
    CHECK_EQ(sl_emu64_get_stats(e.emu, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_emu64_stats unsized{};
    unsized.struct_size = 0;
    CHECK_EQ(sl_emu64_get_stats(e.emu, &unsized), SL_ERROR_INVALID_ARGUMENT);
    sl_emu64_task(e.emu, nullptr, list.data());
    sl_emu64_task(e.emu, frame, nullptr);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    s = stats(e.emu);
    CHECK_EQ(std::memcmp(&s, &zero, sizeof s), 0);

    // None of these ranges is added: the list compiles transiently.
    sl_emu64_static_range(e.emu, nullptr, list.data() + list.size());
    sl_emu64_static_range(e.emu, list.data(), nullptr);
    sl_emu64_static_range(e.emu, list.data(), list.data());
    sl_emu64_static_range(e.emu, list.data() + list.size(), list.data());
    sl_emu64_written(e.emu, nullptr, list.data());
    sl_emu64_forget(e.emu, 0);
    sl_resolved_frame r;
    task(e.emu, list.data(), r);
    s = stats(e.emu);
    CHECK_EQ(s.compiles, 1u);
    CHECK_EQ(s.list_holes, 1u);
    CHECK_EQ(s.refused, 0u);
    CHECK_EQ(problems(), 0u);
}

namespace {

// The port's memory for a copy: prbuf, 640 x 480 of RGB565, at the GameCube address copy_efb_to_texture's list
// copies to, and nothing else in reach.
struct CopyMemory {
    std::vector<uint8_t> prbuf = std::vector<uint8_t>(614400);
    static const void* read(void* user, uint32_t address, size_t size) {
        auto& m = *static_cast<CopyMemory*>(user);
        return address == 0x0766A520u && size <= m.prbuf.size() ? m.prbuf.data() : nullptr;
    }
};

// copy_efb_to_texture's list (m_play.c), as record_test writes it: 11 BP writes, then GXFlush's zeros to 64 bytes.
std::vector<uint8_t> efb_to_texture_list() {
    const uint32_t writes[] = {0x01666666, 0x02666666, 0x03666666, 0x04666666, 0x53595000, 0x54000015,
                               0x49000000, 0x4A077E7F, 0x4D0000A0, 0x4B3B3529, 0x52010043};
    std::vector<uint8_t> bytes;
    for (uint32_t value : writes) {
        bytes.push_back(0x61);
        for (int shift = 24; shift >= 0; shift -= 8)
            bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
    bytes.resize(64, 0);
    return bytes;
}

} // namespace

TEST_CASE("kit emu64: a GX list's copy is recorded once the port's memory is set, and refused until then") {
    Library library;
    Emu e;
    CopyMemory memory;
    const std::vector<uint8_t> bytes = efb_to_texture_list();
    const std::vector<Gfx> list = {gfx(cmd(0xDE) | 2u << 16 | 64, addr(bytes.data())), end_dl};
    add_static(e.emu, list);
    sl_resolved_frame r;

    // No memory: the list is refused, and a NULL emu's memory changes nothing.
    task(e.emu, list.data(), r);
    CHECK_EQ(r.copy_count, 0u);
    CHECK_EQ(stats(e.emu).refused, 1u);
    sl_emu64_set_memory(nullptr, CopyMemory::read, &memory);
    task(e.emu, list.data(), r);
    CHECK_EQ(r.copy_count, 0u);
    CHECK_EQ(stats(e.emu).refused, 2u);

    // With it, the copy, in each task after.
    sl_emu64_set_memory(e.emu, CopyMemory::read, &memory);
    for (int round = 0; round < 2; ++round) {
        task(e.emu, list.data(), r);
        CHECK_EQ(r.copy_count, 1u);
        CHECK_EQ(r.view_count, 1u);
        CHECK_EQ(stats(e.emu).refused, 2u);
    }

    // Set to NULL again, refused again.
    sl_emu64_set_memory(e.emu, nullptr, nullptr);
    task(e.emu, list.data(), r);
    CHECK_EQ(r.copy_count, 0u);
    CHECK_EQ(stats(e.emu).refused, 3u);
    CHECK_EQ(problems(), 0u);
}
