// emu64's recorder (step 5) on the null sink: ids kept over two ticks, lighting, joints reused by their key, ids
// outside owners, the counted cases, views, rectangles, an instance's textures section by section and the draws'
// labels, step 9b's parts and texture matrices' ids, and step 16k's instance after a bigger one in the same task.
// Each expected value is worked by hand from emu64.c in the Animal Crossing decompilation (dl_G_MTX, N64Mtx_to_DOLMtx,
// dl_G_MOVEMEM, dl_G_MOVEWORD, dirty_check, emu64_init, C_MTXOrtho, draw_rectangle and fill_rectangle) and the step's
// rules; the frame hash is the one value taken from a run. The matrices hold small integers and halves, so each
// product is exact.
#include <sonar/emu64/emu64.h>
#include <sonar/emu64/gfx.h>
#include <sonar/emu64/material.h>
#include <sonar/emu64/texture.h>
#include <sonar/render_capture.h>
#include <sonar/sonar.h>

#include "compile.hpp"
#include "record.hpp"
#include "replay.hpp"

#include "sl_test.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

namespace emu64 = sonar::emu64;
using Gfx = sl_emu64_gfx;

class Library {
  public:
    explicit Library(uint32_t render_flags = 0) {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "kit-emu64-record-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_HASH_FRAMES | render_flags;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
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

// The N64's Mtx as the game writes it: 16 words of s15.16, 8 of integer parts, then 8 of fractions, each word two
// elements, the first in its high 16 bits; element (r, c) of the DOL matrix is element 4c + r.
struct N64Mtx {
    uint32_t words[16];
};
static_assert(sizeof(N64Mtx) == 64, "an Mtx is 64 bytes");

// Vp: vscale[4], then vtrans[4].
struct Vp {
    int16_t vscale[4];
    int16_t vtrans[4];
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
// An anchor marker: a G_NOOP of tag SL_EMU64_TAG_ANCHOR, the mark in w1.
Gfx anchor(uintptr_t to) { return gfx(cmd(0x00) | SL_EMU64_TAG_ANCHOR << 16, to); }
// gsSPCullDisplayList(first, last): each index doubled.
Gfx cull_dl(uint32_t first, uint32_t last) { return gfx(cmd(0x03) | first * 2, last * 2); }
// G_MOVEWORD's G_MW_NUMLIGHT: the count times 24.
Gfx numlight(uint32_t n) { return gfx(cmd(0xDB) | 0x02 << 16, n * 24); }
// G_MOVEMEM's G_MV_LIGHT (10) for light n: offset (n + 1) * 3, so at = offset * 8 = (n + 1) * 24, idx = n and the
// slot (idx - 1) & 7 = n - 1.
Gfx light(uint32_t n, const uint8_t* at) { return gfx(cmd(0xDC) | (n + 1) * 3 << 8 | 10, addr(at)); }
Gfx prim(uint32_t color) { return gfx(cmd(0xFA), color); } // G_SETPRIMCOLOR
// G_RDPSETOTHERMODE: othermode high w0 & 0xFFFFFF, othermode low w1.
Gfx othermode(uint32_t high) { return gfx(cmd(0xEF) | high); }
// G_SETSCISSOR (x0, y0) to (x1, y1), the integer parts in bits 14-23 and 2-11.
Gfx scissor(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1) {
    return gfx(cmd(0xED) | x0 << 14 | y0 << 2, x1 << 14 | y1 << 2);
}
// gsDPFillRectangle(ulx, uly, lrx, lry): the lower right in w0, the upper left in w1, as Gfillrect2 has them.
Gfx fill(uint32_t ulx, uint32_t uly, uint32_t lrx, uint32_t lry) {
    return gfx(cmd(0xF6) | lrx << 14 | lry << 2, ulx << 14 | uly << 2);
}

constexpr uint32_t G_CYC_COPY = 2u << 20, G_CYC_FILL = 3u << 20, G_TF_BILERP = 0x2000;
const Gfx end_dl = gfx(cmd(0xDF));

Vtx vertex(int16_t x, int16_t y, int16_t z, int8_t nx, int8_t ny, int8_t nz) {
    return Vtx{{x, y, z},
               0,
               {static_cast<int16_t>(x * 4), static_cast<int16_t>(-y)},
               {static_cast<uint8_t>(nx), static_cast<uint8_t>(ny), static_cast<uint8_t>(nz), 0xC8}};
}

const Vtx S[3] = {vertex(1, 2, 3, 8, 0, 0), vertex(4, 5, 6, 0, 8, 0), vertex(7, 8, 9, 0, 0, 8)};

// Perspective: element 15's integer part is 0. m22 = -3 and m23 = -4: near = -4 * ((-2 / -4) - 1) / 2 = 1,
// far = 1 * ((-4 / -2) + 1) = 3, so emu64 keeps m22 = 1 / (1 - 3) = -1/2 and m23 = 3 / (1 - 3) = -3/2.
const float pp_rows[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -3, -4}, {0, 0, -1, 0}};
// The view converted: row 2 plus row 3 gives m22 = -1/2 - 1 = -3/2, m23 = -3/2 + 0, m32 -1.
const float pp_view[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -1.5f, -1.5f}, {0, 0, -1, 0}};
// A menu's orthographic projection: element 15's integer part is 1. near = (0 + 1) / -1 = -1, far = (0 - 1) / -1 = 1,
// so m22 = 1 / (-1 - 1) = -1/2 and m23 = 1 / (-1 - 1) = -1/2; converted, m23 = -1/2 + 1 = 1/2.
const float po_rows[4][4] = {{0.5f, 0, 0, -1}, {0, -0.5f, 0, 1}, {0, 0, -1, 0}, {0, 0, 0, 1}};
const float po_view[4][4] = {{0.5f, 0, 0, -1}, {0, -0.5f, 0, 1}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}};
// ortho_mtx, C_MTXOrtho(1, -1, -1, 1, -1, 1): m00 = 2 / 2, m03 = -(0) / 2, m11 = 1, m13 = -0, m22 = -1 / 2,
// m23 = -1 / 2, m33 = 1; converted, m23 = -1/2 + 1 = 1/2.
const float ndc_view[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}};

// V, the camera a G_MTX_MUL projection copies into position_mtx: 2x a rotation about z with (10, 20, 30). Its
// inverse is {{0, 1/2, 0, -10}, {-1/2, 0, 0, 5}, {0, 0, 1/2, -15}}, and V3's {{0, 1/2, 0}, {-1/2, 0, 0}, {0, 0, 1/2}}.
const float v_rows[4][4] = {{0, -2, 0, 10}, {2, 0, 0, 20}, {0, 0, 2, 30}, {0, 0, 0, 1}};
// A joint's model-view, W: 3x a rotation about y with (1, 2, 3). Its rows have length 3, so model_view_mtx is
// normrows(W3) = {{0, 0, 1}, {0, 1, 0}, {-1, 0, 0}}.
const float a_rows[4][4] = {{0, 0, 3, 1}, {0, 3, 0, 2}, {-3, 0, 0, 3}, {0, 0, 0, 1}};
// W moved at the second tick: (1, 2, 4).
const float a2_rows[4][4] = {{0, 0, 3, 1}, {0, 3, 0, 2}, {-3, 0, 0, 4}, {0, 0, 0, 1}};
// Another joint's: a translation by (5, 6, 7).
const float b_rows[4][4] = {{1, 0, 0, 5}, {0, 1, 0, 6}, {0, 0, 1, 7}, {0, 0, 0, 1}};

// A directional light: color (0x40, 0x80, 0xC0), byte 3 (kc) 0, its direction (0, 64, -32) as int8 at byte 8, so
// L = dir * 10000 = (0, 640000, -320000).
const uint8_t dir_light[16] = {0x40, 0x80, 0xC0, 0, 0x40, 0x80, 0xC0, 0, 0, 64, 0xE0, 0, 0, 0, 0, 0};
// A point light: color (10, 20, 30), kc byte 8, kl byte 64, kq byte (14) 128, its position (100, 200, -300) as
// int16 at byte 8, laid out in the host's order as the port reads it.
struct PointLight {
    uint8_t bytes[16];
    PointLight() : bytes{10, 20, 30, 8, 10, 20, 30, 64} {
        const int16_t pos[3] = {100, 200, -300};
        std::memcpy(bytes + 8, pos, sizeof pos);
        bytes[14] = 128;
    }
};

// The materials, textures, static ranges, program cache and replay, and a frame recorded from a list.
class Fixture {
  public:
    explicit Fixture(uint32_t render_flags = 0)
        : library(render_flags), textures(sl_emu64_textures_create()), materials(sl_emu64_materials_create(textures)),
          cache(ranges), replay(materials, textures, cache) {
        REQUIRE(textures != nullptr);
        REQUIRE(materials != nullptr);
    }
    ~Fixture() {
        sl_emu64_materials_destroy(materials);
        sl_emu64_textures_destroy(textures);
    }
    Fixture(const Fixture&) = delete;
    Fixture& operator=(const Fixture&) = delete;

    template <class T>
    void add_static(const T* first, size_t count) {
        const auto begin = addr(first);
        REQUIRE(begin >= 0x10000000u); // seg2k0 takes host pointers as they are
        REQUIRE(ranges.add(begin, begin + count * sizeof(T)));
    }
    template <class T>
    void add_static(const std::vector<T>& v) {
        add_static(v.data(), v.size());
    }

    // emu64_init, a task recorded into a frame, submitted and presented into r: at alpha 1, the frame as recorded.
    // widening is the display's, which the kit takes from sl_render_widening: 1 on the null sink.
    emu64::RecordCounts record(const Gfx* list, sl_resolved_frame& r, float alpha = 1.0f, float widening = 1.0f) {
        sl_emu64_materials_reset(materials);
        sl_emu64_textures_reset(textures);
        replay.reset();
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        emu64::Recorder recorder(frame, textures);
        recorder.set_widening(widening);
        recorder.set_memory(memory, memory_user);
        REQUIRE(replay.run(list, recorder));
        recorder.finish();
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(alpha, &r), SL_OK);
        return recorder.counts();
    }

    Library library;
    sl_emu64_textures* textures;
    sl_emu64_materials* materials;
    emu64::StaticRanges ranges;
    emu64::ProgramCache cache;
    emu64::Replay replay;
    // The port's memory, for the GX lists' copies (sl_emu64_set_memory): none, refusing every list, until a case
    // sets it.
    const void* (*memory)(void* user, uint32_t address, size_t size) = nullptr;
    void* memory_user = nullptr;
};

// A captured draw by what it draws: its triangles' vertices, combiner parameters, color and textures' content.
struct Drawn {
    std::vector<sl_capture_vertex> vertices;
    sl_combiner_params params;
    sl_vec4 color;
    std::vector<uint64_t> textures;
};

std::vector<Drawn> drawn() {
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    std::vector<Drawn> out(capture->draw_count);
    for (uint32_t d = 0; d < capture->draw_count; ++d) {
        const sl_capture_draw& draw = capture->draws[d];
        out[d].params = draw.params;
        out[d].color = draw.color;
        for (uint32_t t = 0; t < draw.texture_count; ++t)
            out[d].textures.push_back(draw.textures[t].hash);
    }
    for (uint32_t t = 0; t < capture->triangle_count; ++t) {
        const sl_capture_triangle& tri = capture->triangles[t];
        REQUIRE(tri.draw < out.size());
        for (uint32_t v = 0; v < tri.vertex_count; ++v)
            out[tri.draw].vertices.push_back(tri.v[v]);
    }
    sl_capture_free(capture);
    return out;
}

bool same(const Drawn& a, const Drawn& b) {
    return a.vertices.size() == b.vertices.size() &&
           std::memcmp(a.vertices.data(), b.vertices.data(), a.vertices.size() * sizeof(sl_capture_vertex)) == 0 &&
           std::memcmp(&a.params, &b.params, sizeof a.params) == 0 &&
           std::memcmp(&a.color, &b.color, sizeof a.color) == 0 && a.textures == b.textures;
}

uint64_t problems() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.problems + s.frames_invalid + s.overflows;
}

void check_counts(const emu64::RecordCounts& c, uint32_t stray_closes = 0, uint32_t open_owners = 0,
                  uint32_t empty_tiles = 0, uint32_t stray_parts = 0) {
    CHECK_EQ(c.views_over, 0u);
    CHECK_EQ(c.stray_closes, stray_closes);
    CHECK_EQ(c.stray_parts, stray_parts);
    CHECK_EQ(c.stray_anchors, 0u);
    CHECK_EQ(c.open_owners, open_owners);
    CHECK_EQ(c.singular_views, 0u);
    CHECK_EQ(c.empty_tiles, empty_tiles);
    CHECK_EQ(c.refused, 0u);
}

// a · b, with b's column 3 a point's.
sl_mat34 concat(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j)
            r.m[i][j] =
                a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j] + (j == 3 ? a.m[i][3] : 0);
    return r;
}

void check_mat34(const sl_mat34& m, const float (&e)[3][4]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(m.m[r][c], e[r][c]);
}
void check_mat34(const sl_mat34& m, const float (&e)[4][4]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(m.m[r][c], e[r][c]);
}
void check_mat44(const sl_mat44& m, const float (&e)[4][4]) {
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(m.m[r][c], e[r][c]);
}

// draw_rectangle's and fill_rectangle's NDC.
float ndc_x(float v) { return v * (1.0f / 320.0f) - 1.0f; }
float ndc_y(float v) { return v * -(1.0f / 240.0f) - -1.0f; }

// A scene: the projection and V, two lights, then two owners: the first with a joint's instance, a lit CPU draw
// from a transient list and a fill rectangle, the second with another joint's instance. marked holds the owner
// markers; unmarked is the same list with each marker a G_NOOP of another tag.
class Scene {
  public:
    explicit Scene(Fixture& f)
        : pp(n64(pp_rows)), v(n64(v_rows)), a(n64(a_rows)), b(n64(b_rows)), model{vtx(0, 3, S), tri1(0, 1, 2), end_dl},
          transient{vtx(0, 3, S), tri1(0, 1, 2), end_dl} {
        for (const bool marked_list : {true, false}) {
            const auto mark = [&](uintptr_t id) { return marked_list ? owner(id) : gfx(cmd(0x00) | 0x52 << 16, id); };
            std::vector<Gfx>& l = marked_list ? marked : unmarked;
            l = {
                mtx(proj_load, pp), // the projection; position_mtx = the identity
                mtx(proj_mul, v),   // position_mtx = V
                numlight(2),
                light(1, dir_light),   // slot 0
                light(2, point.bytes), // slot 1
                prim(0x10203040),      // 5
                mark(1),               //
                mtx(mv_load, a),       // position_mtx_stack[0] = V . W, model_view_mtx = normrows(W3)
                call(model),           // instance SL_ID(1, 0), joint SL_ID(1, 0), lights SL_ID(1, 1) and (1, 2)
                call(transient),       // a CPU draw: frame mesh SL_ID(1, 0)
                fill(20, 10, 100, 60), // frame mesh SL_ID(1, 1)
                mark(0),               //
                mark(2),               //
                mtx(mv_load, b),       //
                call(model),           // instance SL_ID(2, 0), joint SL_ID(2, 0), lights SL_ID(2, 1) and (2, 2)
                mark(0),               //
                end_dl,
            };
            f.add_static(l);
        }
        f.add_static(model);
        f.add_static(S, 3);
    }
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    // The second tick: W moved, and another primitive color, which blends an instance's matched draws.
    void tick2() {
        a = n64(a2_rows);
        marked[5] = unmarked[5] = prim(0x11213141);
    }

    N64Mtx pp, v, a, b;
    PointLight point;
    std::vector<Gfx> model, transient, marked, unmarked;
};

// The frame hash of the scene's marked list: the one value taken from a run. A change to the scene, the recorder or
// the null render sink's encoding (rendering.md, Null render sink) changes it on purpose: update it in the same
// commit.
constexpr uint64_t final_frame = 0x2f0c46b923eedebeull;

} // namespace

TEST_CASE("kit emu64 record: a scene inside owner markers keeps every id over two ticks and snaps nothing") {
    Fixture f;
    Scene scene(f);
    sl_resolved_frame r;
    check_counts(f.record(scene.marked.data(), r));
    REQUIRE_EQ(r.xform_count, 6u);

    scene.tick2();
    check_counts(f.record(scene.marked.data(), r));
    // Transforms in recording order: joint (1, 0), the lights' (1, 1) and (1, 2), joint (2, 0), the lights' (2, 1)
    // and (2, 2), as each owner records the lights anew. At alpha 1, V^-1 . V . W at the second tick: W2 itself.
    REQUIRE_EQ(r.xform_count, 6u);
    REQUIRE_EQ(r.light_count, 4u);
    check_mat34(r.xforms[0], a2_rows);
    check_mat34(r.xforms[3], b_rows);

    // Halfway: each transform matched, the moved joint and the lights included.
    REQUIRE_EQ(sl_render_present(0.5f, &r), SL_OK);
    CHECK_EQ(r.previous_serial, 1u);
    REQUIRE_EQ(r.xform_count, 6u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 6u);
    for (uint32_t cause = SL_SNAP_UNMATCHED; cause < SL_SNAP_CAUSE_COUNT; ++cause)
        CHECK_EQ(r.snap_counts[cause], 0u);
    // Frame meshes (1, 0) and (1, 1): both matched, so each blends from the first tick's.
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    for (uint32_t i = 0; i < 2; ++i) {
        CHECK_EQ(r.frame_mesh_snaps[i], uint8_t{SL_SNAP_NONE});
        CHECK_EQ(r.previous_frame_meshes[i].vertex_count, r.frame_meshes[i].vertex_count);
    }
    // Draws: instance (1, 0), the CPU draw, the rectangle, instance (2, 0). An instance's draw blends its new
    // primitive color only when its id matched; a frame mesh's draw has no transform to match by.
    REQUIRE_EQ(r.draw_count, 4u);
    REQUIRE(r.draw_blends != nullptr);
    const uint8_t blends[4] = {1, 0, 0, 1};
    for (uint32_t d = 0; d < 4; ++d)
        CHECK_EQ(r.draw_blends[d], blends[d]);
    CHECK_EQ(r.draws[0].desc.xforms[0].id, 1u);
    CHECK_EQ(r.draws[3].desc.xforms[0].id, 4u);
    REQUIRE_EQ(r.draws[3].desc.light_count, 2u);
    CHECK_EQ(r.draws[3].desc.lights[0].id, 3u);
    CHECK_EQ(r.draws[3].desc.lights[1].id, 4u);
    CHECK_EQ(r.draws[1].desc.xform_count, 0u);
    CHECK_EQ(r.draws[2].desc.xform_count, 0u);
    // A frame mesh's draw: no transform, class unknown, no flags, color (1, 1, 1, 1); lit for the CPU draw only.
    for (uint32_t d = 1; d < 3; ++d) {
        CHECK_EQ(static_cast<int>(r.draws[d].desc.cls), static_cast<int>(SL_DRAW_CLASS_UNKNOWN));
        CHECK_EQ(r.draws[d].desc.flags, 0u);
        CHECK_EQ(r.draws[d].desc.color.x, 1.0f);
        CHECK_EQ(r.draws[d].desc.color.w, 1.0f);
    }
    CHECK_EQ(r.draws[1].desc.light_count, 2u);
    CHECK_EQ(r.draws[2].desc.light_count, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: normals and lights reach core's view space as GX's") {
    Fixture f;
    Scene scene(f);
    sl_resolved_frame r;
    check_counts(f.record(scene.marked.data(), r));
    REQUIRE_EQ(r.draw_count, 4u);
    REQUIRE(r.normal_xforms != nullptr);
    const sl_view_desc& view = r.views[r.draws[0].view.id - 1];
    check_mat34(view.camera.view, v_rows);
    check_mat44(view.camera.projection, pp_view);
    sl_mat34 v3 = view.camera.view;
    for (auto& row : v3.m)
        row[3] = 0.0f;

    // The joint's normal matrix is V3^-1 . normrows(W3) = {{0, 1/2, 0}, {0, 0, -1/2}, {-1/2, 0, 0}}, and V3 times it
    // times n = (1, 2, 3) is (0, 1/2, 0) . n = 1, then -3/2 and -1/2, by V3: (3, 2, -1) = normrows(W3) . n.
    const float normal[3][4] = {{0, 0.5f, 0, 0}, {0, 0, -0.5f, 0}, {-0.5f, 0, 0, 0}};
    check_mat34(r.normal_xforms[r.draws[0].desc.xforms[0].id - 1], normal);
    const sl_mat34 eye = concat(v3, r.normal_xforms[r.draws[0].desc.xforms[0].id - 1]);
    const float n[3] = {1, 2, 3}, gx[3] = {3, 2, -1};
    for (int i = 0; i < 3; ++i)
        CHECK_EQ(eye.m[i][0] * n[0] + eye.m[i][1] * n[1] + eye.m[i][2] * n[2], gx[i]);

    // The section's lights, slots 0 and 1; the second owner's are its own, 3 and 4.
    REQUIRE_EQ(r.light_count, 4u);
    REQUIRE_EQ(r.draws[0].desc.light_count, 2u);
    CHECK_EQ(r.draws[0].desc.lights[0].id, 1u);
    CHECK_EQ(r.draws[0].desc.lights[1].id, 2u);
    const sl_light_desc& d = r.lights[0];
    const sl_light_desc& p = r.lights[1];
    const uint8_t dir_color[4] = {0x40, 0x80, 0xC0, 0}, point_color[4] = {10, 20, 30, 0};
    CHECK_EQ(std::memcmp(d.color, dir_color, 4), 0);
    CHECK_EQ(std::memcmp(p.color, point_color, 4), 0);
    // dirty_check's coefficients: without kc, angle (1, 2, 3) and distance (4, 5, 6); with it, angle 0 and
    // distance kc = 8 / 256 * 16 + 0.5 = 1, k1 = 64 / 256 * 0.5 = 1/8, kq = 128 / 256 * 0.000488.
    const float dir_angle[3] = {1, 2, 3}, dir_distance[3] = {4, 5, 6};
    const float point_distance[3] = {1.0f, 0.125f, 128.0f / 256.0f * 0.000488f};
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(d.angle_attenuation[i], dir_angle[i]);
        CHECK_EQ(d.distance_attenuation[i], dir_distance[i]);
        CHECK_EQ(p.angle_attenuation[i], 0.0f);
        CHECK_EQ(p.distance_attenuation[i], point_distance[i]);
    }
    // The directional light's transform: translation V^-1 . (0, 640000, -320000) = (319990, 5, -160015), column 2
    // V3^-1 . 0. The point light's: V^-1 . (100, 200, -300) = (90, -45, -165), column 2 V3^-1 . (1, 0, 0) =
    // (0, -1/2, 0).
    const float dir_xform[3][4] = {{0, 0, 0, 319990}, {0, 0, 0, 5}, {0, 0, 0, -160015}};
    const float point_xform[3][4] = {{0, 0, 0, 90}, {0, 0, -0.5f, -45}, {0, 0, 0, -165}};
    check_mat34(r.xforms[d.xform.id - 1], dir_xform);
    check_mat34(r.xforms[p.xform.id - 1], point_xform);
    // V times them gives L in column 3 and D in column 2: (0, 0, 0) and (1, 0, 0).
    const float dir_eye[3][4] = {{0, 0, 0, 0}, {0, 0, 0, 640000}, {0, 0, 0, -320000}};
    const float point_eye[3][4] = {{0, 0, 1, 100}, {0, 0, 0, 200}, {0, 0, 0, -300}};
    check_mat34(concat(view.camera.view, r.xforms[d.xform.id - 1]), dir_eye);
    check_mat34(concat(view.camera.view, r.xforms[p.xform.id - 1]), point_eye);

    // The CPU draw's vertex 0: GX's (V . W) . (1, 2, 3) = (-6, 40, 30) by V^-1 is (10, 8, 0); its normal
    // normrows(W3) . (8, 0, 0) = (0, 0, -8) by V3^-1 is (0, 0, -4), which V3 gives back.
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    const sl_mesh_desc& cpu = r.frame_meshes[0];
    REQUIRE_EQ(cpu.vertex_count, 3u);
    REQUIRE_EQ(cpu.vertex_stride, sizeof(emu64::CpuVertex));
    CHECK_EQ(cpu.attribute_count, 4u);
    const auto* cv = static_cast<const emu64::CpuVertex*>(cpu.vertices);
    const float position[3] = {10, 8, 0}, cpu_normal[3] = {0, 0, -4};
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(cv[0].position[i], position[i]);
        CHECK_EQ(cv[0].normal[i], cpu_normal[i]);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a joint's key is recorded once; ids outside owners are 0; strays and open owners") {
    Fixture f;
    Scene scene(f);
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        owner(7),
        mtx(mv_load, scene.a),
        call(scene.model), // joint (7, 0)
        call(scene.model), // the same key: the same transform
        owner(0),
        owner(0), // a stray close, ignored
        owner(9),
        call(scene.model), // a new owner: joint (9, 0) for the same key
        end_dl,            // owner 9 left open
    };
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r), 1, 1);
    REQUIRE_EQ(r.draw_count, 3u);
    CHECK_EQ(r.xform_count, 2u);
    CHECK_EQ(r.draws[0].desc.xforms[0].id, 1u);
    CHECK_EQ(r.draws[1].desc.xforms[0].id, 1u);
    CHECK_EQ(r.draws[2].desc.xforms[0].id, 2u);
    CHECK_EQ(problems(), 0u); // the owners core saw were balanced

    // Without markers every id is 0: at the second tick nothing matches, and no instance's draw blends.
    check_counts(f.record(scene.unmarked.data(), r));
    scene.tick2();
    check_counts(f.record(scene.unmarked.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 4u);
    CHECK_EQ(r.snap_counts[SL_SNAP_UNMATCHED], 4u);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    CHECK_EQ(r.frame_mesh_snaps[0], uint8_t{SL_SNAP_UNMATCHED});
    CHECK_EQ(r.frame_mesh_snaps[1], uint8_t{SL_SNAP_UNMATCHED});
    CHECK(r.draw_blends == nullptr);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE(
    "kit emu64 record: a part's ids are SL_ID(sl_emu64_part(owner, part), n), and forgetting the owner keeps them") {
    Fixture f;
    Scene scene(f);
    const uint64_t p3 = sl_emu64_part(7, 3);
    // Joints (7, 0), then part 3's (p3, 0) and (p3, 1), counted apart from its owner's, then (7, 1).
    const std::vector<Gfx> parts = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        owner(7),
        mtx(mv_load, scene.b),
        call(scene.model), // (7, 0)
        part(3),
        mtx(mv_load, scene.a),
        call(scene.model), // (p3, 0)
        mtx(mv_load, scene.b),
        call(scene.model), // (p3, 1): the part's own joints, so b anew
        owner(0),
        mtx(mv_load, scene.a),
        call(scene.model), // (7, 1)
        owner(0),
        end_dl,
    };
    // The same joints with the part's owner opened directly: (7, 0), (7, 1), then (owner, 0) and (owner, 1).
    const auto direct = [&](uint64_t part_owner) {
        return std::vector<Gfx>{
            mtx(proj_load, scene.pp),
            mtx(proj_mul, scene.v),
            owner(7),
            mtx(mv_load, scene.b),
            call(scene.model),
            mtx(mv_load, scene.a),
            call(scene.model),
            owner(0),
            owner(static_cast<uintptr_t>(part_owner)),
            mtx(mv_load, scene.a),
            call(scene.model),
            mtx(mv_load, scene.b),
            call(scene.model),
            owner(0),
            end_dl,
        };
    };
    const std::vector<Gfx> same = direct(p3), other = direct(sl_emu64_part(7, 4));
    f.add_static(parts);
    f.add_static(same);
    f.add_static(other);
    sl_resolved_frame r;

    // The part's ids are those of owner sl_emu64_part(7, 3): every transform matches.
    check_counts(f.record(parts.data(), r));
    check_counts(f.record(same.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 4u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 4u);
    // Part 4's are not: owner 7's two match, the other two are new.
    check_counts(f.record(parts.data(), r));
    check_counts(f.record(other.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 4u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 2u);
    CHECK_EQ(r.snap_counts[SL_SNAP_UNMATCHED], 2u);
    CHECK_EQ(r.snaps[2], uint8_t{SL_SNAP_UNMATCHED});
    CHECK_EQ(r.snaps[3], uint8_t{SL_SNAP_UNMATCHED});

    // Forgetting owner 7 forgets its own transforms, 0 and 3, and not its part's; forgetting the part forgets 1 and 2.
    check_counts(f.record(parts.data(), r));
    REQUIRE_EQ(sl_xform_forget(7), SL_OK);
    check_counts(f.record(parts.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 4u);
    const uint8_t owner_forgot[4] = {SL_SNAP_FORGET, SL_SNAP_NONE, SL_SNAP_NONE, SL_SNAP_FORGET};
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(r.snaps[i], owner_forgot[i]);
    REQUIRE_EQ(sl_xform_forget(p3), SL_OK);
    check_counts(f.record(parts.data(), r, 0.5f));
    const uint8_t part_forgot[4] = {SL_SNAP_NONE, SL_SNAP_FORGET, SL_SNAP_FORGET, SL_SNAP_NONE};
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(r.snaps[i], part_forgot[i]);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: lights recorded in a part take its owner's ids, and a part marker records none again") {
    Fixture f;
    Scene scene(f);
    // The lit CPU draw inside part 1 of owner 9: its frame mesh is the part's (sl_emu64_part(9, 1), 0), and the
    // lights it records owner 9's (9, 0) and (9, 1).
    const std::vector<Gfx> head = {
        mtx(proj_load, scene.pp), mtx(proj_mul, scene.v), numlight(2), light(1, dir_light), light(2, scene.point.bytes),
    };
    std::vector<Gfx> in_part = head, in_owner = head, twice = head;
    in_part.insert(in_part.end(), {owner(9), part(1), call(scene.transient), owner(0), owner(0), end_dl});
    // The same draw in owner 9 itself: lights (9, 0) and (9, 1), frame mesh (9, 0).
    in_owner.insert(in_owner.end(), {owner(9), call(scene.transient), owner(0), end_dl});
    // The draw in owner 9, then again in its part 1: the lights are recorded once, for both.
    twice.insert(twice.end(),
                 {owner(9), call(scene.transient), part(1), call(scene.transient), owner(0), owner(0), end_dl});
    f.add_static(in_part);
    f.add_static(in_owner);
    f.add_static(twice);
    sl_resolved_frame r;

    check_counts(f.record(in_part.data(), r));
    check_counts(f.record(in_owner.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 2u);
    REQUIRE_EQ(r.light_count, 2u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 2u); // the lights matched
    REQUIRE_EQ(r.frame_mesh_count, 1u);
    CHECK_EQ(r.frame_mesh_snaps[0], uint8_t{SL_SNAP_UNMATCHED}); // the frame mesh was the part's

    check_counts(f.record(twice.data(), r));
    REQUIRE_EQ(r.light_count, 2u);
    REQUIRE_EQ(r.xform_count, 2u);
    REQUIRE_EQ(r.draw_count, 2u);
    for (uint32_t d = 0; d < 2; ++d) {
        REQUIRE_EQ(r.draws[d].desc.light_count, 2u);
        CHECK_EQ(r.draws[d].desc.lights[0].id, 1u);
        CHECK_EQ(r.draws[d].desc.lights[1].id, 2u);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: stray, out-of-range and open parts and a stray close keep the enclosing ids") {
    Fixture f;
    Scene scene(f);
    const uint64_t p2 = sl_emu64_part(8, 2);
    const std::vector<Gfx> strays = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        part(5), // outside every owner: a stray part
        mtx(mv_load, scene.b),
        call(scene.model), // no id
        owner(0),          // the stray part's close, which closes nothing
        owner(7),
        part(1u << 24), // out of range: a stray part
        mtx(mv_load, scene.a),
        call(scene.model), // (7, 0)
        owner(0),          // its close, which closes nothing
        mtx(mv_load, scene.b),
        call(scene.model), // (7, 1)
        owner(0),
        owner(0), // a stray close
        owner(8),
        part(2),
        mtx(mv_load, scene.a),
        call(scene.model), // (p2, 0)
        end_dl,            // part 2 and owner 8 left open
    };
    // The same draws without the strays.
    const std::vector<Gfx> clean = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        mtx(mv_load, scene.b),
        call(scene.model),
        owner(7),
        mtx(mv_load, scene.a),
        call(scene.model),
        mtx(mv_load, scene.b),
        call(scene.model),
        owner(0),
        owner(static_cast<uintptr_t>(p2)),
        mtx(mv_load, scene.a),
        call(scene.model),
        owner(0),
        end_dl,
    };
    f.add_static(strays);
    f.add_static(clean);
    sl_resolved_frame r;
    check_counts(f.record(strays.data(), r), 1, 2, 0, 2);
    CHECK_EQ(problems(), 0u); // the owners core saw were balanced
    check_counts(f.record(clean.data(), r, 0.5f));
    REQUIRE_EQ(r.xform_count, 4u);
    const uint8_t snaps[4] = {SL_SNAP_UNMATCHED, SL_SNAP_NONE, SL_SNAP_NONE, SL_SNAP_NONE};
    for (uint32_t i = 0; i < 4; ++i)
        CHECK_EQ(r.snaps[i], snaps[i]);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a joint scaled to 0 records its transform without a normal matrix, refusing nothing") {
    Fixture f;
    Scene scene(f);
    // Scaled to 0 along z: guMtxNormalize divides row 2 by its length, 0, so model_view_mtx is not finite.
    const float zero_rows[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 2}, {0, 0, 0, 3}, {0, 0, 0, 1}};
    const N64Mtx zero = n64(zero_rows);
    const std::vector<Gfx> list = {
        mtx(proj_load, scene.pp),
        mtx(proj_mul, scene.v),
        owner(7),
        mtx(mv_load, zero),
        call(scene.model), // joint (7, 0): its transform, and no normal matrix
        owner(0),
        end_dl,
    };
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    REQUIRE_EQ(r.xform_count, 1u);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(r.draws[0].desc.xforms[0].id, 1u);
    check_mat34(r.xforms[0], zero_rows);
    CHECK(r.normal_xforms == nullptr);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a menu's orthographic projection is its own view, a rectangle's the NDC view") {
    Fixture f;
    const N64Mtx pp = n64(pp_rows), po = n64(po_rows), v = n64(v_rows), a = n64(a_rows);
    // G_MV_VIEWPORT: width vscale[0] / 2 = -300, left (vtrans[0] - vscale[0]) / 2 = (640 + 600) / 2 = 620, height
    // 400 / 2 = 200, top (480 - 400) / 2 = 40, near (1023 - 1023) * 2 / 1023 = 0, far 1023 * 2 / 1023 = 2.
    const Vp flipped = {{-600, 400, 1023, 0}, {640, 480, 1023, 0}};
    const std::vector<Gfx> model = {vtx(0, 3, S), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> list = {
        mtx(proj_load, pp),
        mtx(proj_mul, v),
        scissor(0, 0, 640, 480),
        scissor(0, 0, 640, 480), // changes nothing draws under make no view
        mtx(mv_load, a),
        call(model),        // view 1: the perspective, camera V
        mtx(proj_load, po), // position_mtx = the identity
        call(model),        // view 2: the menu's, camera the identity
        fill(0, 0, 10, 10), // view 3: NDC
        fill(0, 0, 10, 10), // view 3 still
        call(model),        // view 4: the menu's again, after an NDC view
        scissor(10, 20, 300, 200),
        fill(0, 0, 10, 10),                 // view 5: NDC, GXSetScissor(10, 20, 300, 200)
        gfx(cmd(0xDC) | 8, addr(&flipped)), // G_MOVEMEM G_MV_VIEWPORT
        fill(0, 0, 10, 10),                 // view 6: turned upright
        end_dl,
    };
    f.add_static(list);
    f.add_static(model);
    f.add_static(S, 3);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    REQUIRE_EQ(r.view_count, 6u);
    REQUIRE_EQ(r.draw_count, 7u);
    const uint32_t views[7] = {1, 2, 3, 3, 4, 5, 6};
    for (uint32_t d = 0; d < 7; ++d)
        CHECK_EQ(r.draws[d].view.id, views[d]);

    check_mat34(r.views[0].camera.view, v_rows);
    check_mat44(r.views[0].camera.projection, pp_view);
    const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    for (uint32_t i = 1; i < 6; ++i)
        check_mat34(r.views[i].camera.view, identity);
    check_mat44(r.views[1].camera.projection, po_view);
    check_mat44(r.views[2].camera.projection, ndc_view);
    check_mat44(r.views[3].camera.projection, po_view);
    check_mat44(r.views[4].camera.projection, ndc_view);
    // emu64_init2's viewport, (0, 0, 640, 480) with depths 0 to 1, and its scissor until G_SETSCISSOR.
    for (uint32_t i = 0; i < 5; ++i) {
        const sl_view_desc& vd = r.views[i];
        CHECK_EQ(vd.target, uint32_t{SL_TARGET_MAIN});
        CHECK_EQ(vd.viewport.x, 0.0f);
        CHECK_EQ(vd.viewport.width, 640.0f);
        CHECK_EQ(vd.viewport.height, 480.0f);
        CHECK_EQ(vd.viewport.min_depth, 0.0f);
        CHECK_EQ(vd.viewport.max_depth, 1.0f);
    }
    // Ids by kind and order (emu64.h): the scene's, then five 2D views of one kind, orthographic and centered, the
    // menu's and the NDC views alike, 0 to 4 in their order under one owner part.
    CHECK(r.views[0].id != 0u);
    CHECK(r.views[0].id >> 24 != r.views[1].id >> 24);
    for (uint32_t i = 1; i < 6; ++i) {
        CHECK_EQ(r.views[i].id >> 24, r.views[1].id >> 24);
        CHECK_EQ(r.views[i].id & 0xFFFFFFu, uint64_t{i - 1});
    }
    CHECK_EQ(r.views[3].scissor.width, 640u);
    CHECK_EQ(r.views[4].scissor.x, 10);
    CHECK_EQ(r.views[4].scissor.y, 20);
    CHECK_EQ(r.views[4].scissor.width, 300u);
    CHECK_EQ(r.views[4].scissor.height, 200u);
    // Width -300 at 620: x 620 - 300 = 320, width 300, and ortho_mtx's row 0 negated.
    const sl_view_desc& up = r.views[5];
    CHECK_EQ(up.viewport.x, 320.0f);
    CHECK_EQ(up.viewport.y, 40.0f);
    CHECK_EQ(up.viewport.width, 300.0f);
    CHECK_EQ(up.viewport.height, 200.0f);
    CHECK_EQ(up.viewport.max_depth, 2.0f);
    const float negated[4][4] = {{-1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -0.5f, 0.5f}, {0, 0, 0, 1}};
    check_mat44(up.camera.projection, negated);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a view's anchor is its shape's") {
    Fixture f;
    const N64Mtx pp = n64(pp_rows), po = n64(po_rows), v = n64(v_rows), a = n64(a_rows);
    // G_MV_VIEWPORT: width vscale[0] / 2 = 256, left (vtrans[0] - vscale[0]) / 2 = (896 - 512) / 2 = 192, height
    // 512 / 2 = 256, top (736 - 512) / 2 = 112: a menu's box for a model.
    const Vp box = {{512, 512, 1023, 0}, {896, 736, 1023, 0}};
    const std::vector<Gfx> model = {vtx(0, 3, S), tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> list = {
        mtx(proj_load, pp),
        mtx(proj_mul, v),
        mtx(mv_load, a),
        call(model),                    // view 1: a perspective at the task's first viewport, the whole frame
        mtx(proj_load, po),             //
        call(model),                    // view 2: an orthographic projection of the whole frame
        fill(0, 0, 10, 10),             // view 3: a rectangle's
        gfx(cmd(0xDC) | 8, addr(&box)), // G_MOVEMEM G_MV_VIEWPORT
        mtx(proj_load, pp),             //
        mtx(proj_mul, v),               //
        call(model),                    // view 4: a perspective in the box
        end_dl,
    };
    f.add_static(list);
    f.add_static(model);
    f.add_static(S, 3);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    REQUIRE_EQ(r.view_count, 4u);
    REQUIRE_EQ(r.draw_count, 4u);
    for (uint32_t d = 0; d < 4; ++d) {
        CHECK_EQ(r.draws[d].view.id, d + 1);
        CHECK_EQ(static_cast<int>(r.draws[d].desc.anchor), static_cast<int>(SL_ANCHOR_CENTER)); // no marker
    }
    // A camera's view of a scene shows more of it on a wider display, and is no 2D. The others are laid out against
    // the frame: the game's 2D, centered under no marker.
    CHECK_EQ(static_cast<int>(r.views[0].anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(r.views[0].flags & SL_VIEW_2D, 0u);
    for (uint32_t i = 1; i < 4; ++i) {
        CHECK_EQ(static_cast<int>(r.views[i].anchor), static_cast<int>(SL_ANCHOR_CENTER));
        CHECK_EQ(r.views[i].flags & SL_VIEW_2D, SL_VIEW_2D);
    }
    CHECK_EQ(r.views[3].viewport.x, 192.0f);
    CHECK_EQ(r.views[3].viewport.y, 112.0f);
    CHECK_EQ(r.views[3].viewport.width, 256.0f);
    CHECK_EQ(r.views[3].viewport.height, 256.0f);
    check_mat44(r.views[3].camera.projection, pp_view);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: an anchor marker places the 2D views after it") {
    Fixture f;
    const N64Mtx pp = n64(pp_rows), po = n64(po_rows), v = n64(v_rows), a = n64(a_rows);
    const std::vector<Gfx> model = {vtx(0, 3, S), tri1(0, 1, 2), end_dl};
    const int center = SL_ANCHOR_CENTER, stretch = SL_ANCHOR_STRETCH;
    const int right_bottom = SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM, left_top = SL_ANCHOR_LEFT | SL_ANCHOR_TOP;
    const int left_bottom = SL_ANCHOR_LEFT | SL_ANCHOR_BOTTOM;
    // Under an orthographic projection each mark's draws are in a view of their own, which takes the mark's anchor.
    const std::vector<Gfx> flat = {
        mtx(proj_load, po),
        mtx(mv_load, a),
        call(model),                   // draw 0, view 1: no marker, the center
        call(model),                   // draw 1: view 1 still
        anchor(right_bottom),          //
        call(model),                   // draw 2, view 2
        anchor(right_bottom),          // the same word starts no view
        call(model),                   // draw 3: view 2 still
        anchor(SL_EMU64_ANCHOR_FRAME), //
        call(model),                   // draw 4, view 3: centered, and no 2D
        anchor(stretch),               //
        call(model),                   // draw 5, view 4: stretched, with its draw
        anchor(center),                //
        call(model),                   // draw 6, view 5
        anchor(left_top),              //
        fill(20, 10, 100, 60),         // draw 7, view 6: the rectangles'
        end_dl,
    };
    // Under a perspective of the whole frame they are the scene's, in its one view, which no mark touches.
    const std::vector<Gfx> scene = {
        mtx(proj_load, pp),
        mtx(proj_mul, v),
        mtx(mv_load, a),
        call(model),                   // draw 0: no marker
        anchor(left_bottom),           //
        call(model),                   // draw 1: left and bottom
        anchor(SL_EMU64_ANCHOR_FRAME), //
        call(model),                   // draw 2: centered, as no draw carries the kit's bit
        anchor(center),                //
        call(model),                   // draw 3
        end_dl,
    };
    f.add_static(flat);
    f.add_static(scene);
    f.add_static(model);
    f.add_static(S, 3);

    sl_resolved_frame r;
    check_counts(f.record(flat.data(), r));
    REQUIRE_EQ(r.view_count, 6u);
    REQUIRE_EQ(r.draw_count, 8u);
    struct View {
        int anchor;
        uint32_t flag;
    };
    const View views[6] = {{center, SL_VIEW_2D},  {right_bottom, SL_VIEW_2D}, {center, 0},
                           {stretch, SL_VIEW_2D}, {center, SL_VIEW_2D},       {left_top, SL_VIEW_2D}};
    for (uint32_t i = 0; i < 6; ++i) {
        CHECK_EQ(static_cast<int>(r.views[i].anchor), views[i].anchor);
        CHECK_EQ(r.views[i].flags & SL_VIEW_2D, views[i].flag);
        check_mat44(r.views[i].camera.projection, i < 5 ? po_view : ndc_view);
    }
    const uint32_t in[8] = {1, 1, 2, 2, 3, 4, 5, 6};
    for (uint32_t d = 0; d < 8; ++d) {
        CHECK_EQ(r.draws[d].view.id, in[d]);
        CHECK_EQ(static_cast<int>(r.draws[d].desc.anchor), views[in[d] - 1].anchor);
    }

    check_counts(f.record(scene.data(), r));
    REQUIRE_EQ(r.view_count, 1u);
    REQUIRE_EQ(r.draw_count, 4u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), stretch);
    CHECK_EQ(r.views[0].flags & SL_VIEW_2D, 0u);
    const int carried[4] = {center, left_bottom, center, center};
    for (uint32_t d = 0; d < 4; ++d) {
        CHECK_EQ(r.draws[d].view.id, 1u);
        CHECK_EQ(static_cast<int>(r.draws[d].desc.anchor), carried[d]);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a rectangle that fills the frame fills the display") {
    Fixture f;
    uint8_t texels[256] = {}; // I8, 32 x 8, as the rectangles' case below sets it up
    const Gfx settimg = gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 1 << 10 | 31, addr(texels));
    const Gfx settilesize = gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32);
    // gsSPTextureRectangle of the whole frame: xl 640 (2560 in 10.2) and yl 480 (1920), from 0, 0.
    const std::vector<Gfx> texrect = {gfx(cmd(0xE4) | 2560 << 12 | 1920, 0), gfx(cmd(0xE1), 0),
                                      gfx(cmd(0xF1), 1024u << 16 | 1024)};
    // G_MV_VIEWPORT: a menu's box, 256 x 256 at 192, 112, and the whole frame again.
    const Vp box = {{512, 512, 1023, 0}, {896, 736, 1023, 0}}, whole = {{1280, 960, 1023, 0}, {1280, 960, 1023, 0}};
    const int right_bottom = SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM;
    std::vector<Gfx> list = {
        settimg,
        gfx(cmd(0xD2)),
        settilesize,
        othermode(G_TF_BILERP),
        fill(0, 0, 640, 480), // draw 0, view 1: a fade's, the frame in one-cycle mode
        othermode(G_CYC_FILL),
        fill(0, 0, 639, 479), // draw 1: a clear's, the frame in fill mode, where the corner is one more
        othermode(G_TF_BILERP),
        fill(0, 0, 640, 479), // draw 2, view 2: a row short
        fill(0, 0, 639, 480), // draw 3: a column short
        fill(0, 0, 639, 479), // draw 4: a row and a column short in one-cycle mode
        fill(2, 0, 640, 480), // draw 5: two columns short
    };
    list.insert(list.end(), texrect.begin(), texrect.end()); // draw 6: a texture's, which is a picture of the frame
    const std::vector<Gfx> rest = {
        scissor(10, 20, 300, 200),        //
        fill(0, 0, 640, 480),             // draw 7, view 3: cut by a scissor of part of the columns
        scissor(0, 0, 640, 480),          //
        gfx(cmd(0xDC) | 8, addr(&box)),   //
        fill(0, 0, 640, 480),             // draw 8, view 4: in a box
        gfx(cmd(0xDC) | 8, addr(&whole)), //
        anchor(right_bottom),             //
        fill(0, 0, 640, 480),             // draw 9, view 5: stretched whatever the mark
        fill(20, 10, 100, 60),            // draw 10, view 6: the mark's again
        end_dl,
    };
    list.insert(list.end(), rest.begin(), rest.end());
    f.add_static(list);

    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    REQUIRE_EQ(r.view_count, 6u);
    REQUIRE_EQ(r.draw_count, 11u);
    const int center = SL_ANCHOR_CENTER, stretch = SL_ANCHOR_STRETCH;
    const int anchors[6] = {stretch, center, center, center, stretch, right_bottom};
    for (uint32_t i = 0; i < 6; ++i) {
        CHECK_EQ(static_cast<int>(r.views[i].anchor), anchors[i]);
        CHECK_EQ(r.views[i].flags & SL_VIEW_2D, SL_VIEW_2D);
        check_mat44(r.views[i].camera.projection, ndc_view);
    }
    CHECK_EQ(r.views[2].scissor.x, 10);
    CHECK_EQ(r.views[3].viewport.x, 192.0f);
    CHECK_EQ(r.views[3].viewport.width, 256.0f);
    CHECK_EQ(r.views[4].viewport.x, 0.0f);
    CHECK_EQ(r.views[4].viewport.width, 640.0f);
    const uint32_t in[11] = {1, 1, 2, 2, 2, 2, 2, 3, 4, 5, 6};
    for (uint32_t d = 0; d < 11; ++d) {
        CHECK_EQ(r.draws[d].view.id, in[d]);
        CHECK_EQ(static_cast<int>(r.draws[d].desc.anchor), anchors[in[d] - 1]);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: G_CULLDL takes the widening in a stretched view") {
    Fixture f;
    // A perspective with m00 1 and pp_rows' depth, near 1 and far 3: a point at depth 2 has clip x over w = x / 2 and
    // clip z -1.5 / 2 + 0.5 = -0.25, inside. So x 3 is at 1.5, past the 4:3 frame's side and inside a display 1.75
    // times as wide, and x 4 is at 2, past both.
    const float wide_rows[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, -3, -4}, {0, 0, -1, 0}};
    // Orthographic, as G_CULLDL's test in replay_test: x' = x / 2, z' = z / 2 - 1 / 2. At depth 0, x 3 is at 1.5 and
    // x 2 at 1, the side itself, which is inside.
    const float flat_rows[4][4] = {{0.5f, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    const N64Mtx wide = n64(wide_rows), flat = n64(flat_rows);
    const Vtx near_side[1] = {vertex(3, 0, -2, 0, 0, 0)}, past[1] = {vertex(4, 0, -2, 0, 0, 0)};
    const Vtx flat_side[1] = {vertex(3, 0, 0, 0, 0, 0)}, flat_in[1] = {vertex(2, 0, 0, 0, 0, 0)};
    const Vp box = {{512, 512, 1023, 0}, {896, 736, 1023, 0}}; // 256 x 256, as in "a view's anchor is its shape's"
    const std::vector<Gfx> model = {vtx(0, 3, S), tri1(0, 1, 2), end_dl};
    // Each loads its volume's one corner, which starts with no cull flag, tests it, and draws the model.
    const auto culled = [&](const Vtx* corner) {
        return std::vector<Gfx>{vtx(0, 1, corner), cull_dl(0, 0), call(model), end_dl};
    };
    const std::vector<Gfx> side_list = culled(near_side), past_list = culled(past), flat_list = culled(flat_side),
                           in_list = culled(flat_in);
    const std::vector<Gfx> list = {
        mtx(proj_load, wide),           //
        call(side_list),                // a perspective of the whole frame: drawn on the wider display alone
        call(past_list),                // past the wider display's side too: never
        anchor(SL_ANCHOR_STRETCH),      //
        call(side_list),                // under a marker of another column, core places the draw as the game drew it
        anchor(SL_ANCHOR_BOTTOM),       //
        call(side_list),                // under a marker of a row alone, the center's column: as under none
        anchor(SL_ANCHOR_CENTER),       //
        mtx(proj_load, flat),           //
        call(in_list),                  // an orthographic view, inside: always
        call(flat_list),                // an orthographic view, past the frame's side: never
        gfx(cmd(0xDC) | 8, addr(&box)), // G_MOVEMEM G_MV_VIEWPORT
        mtx(proj_load, wide),           //
        call(side_list),                // a perspective in a box: never
        end_dl,
    };
    f.add_static(list);
    for (const std::vector<Gfx>* l : {&model, &side_list, &past_list, &flat_list, &in_list})
        f.add_static(*l);
    f.add_static(S, 3);

    sl_resolved_frame r;
    check_counts(f.record(list.data(), r)); // a widening of 1: emu64's test
    REQUIRE_EQ(r.view_count, 1u);
    REQUIRE_EQ(r.draw_count, 1u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), static_cast<int>(SL_ANCHOR_CENTER)); // the orthographic one

    check_counts(f.record(list.data(), r, 1.0f, 1.75f));
    REQUIRE_EQ(r.view_count, 2u);
    REQUIRE_EQ(r.draw_count, 3u);
    CHECK_EQ(static_cast<int>(r.views[0].anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(r.draws[0].view.id, 1u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), static_cast<int>(SL_ANCHOR_CENTER));
    CHECK_EQ(r.draws[1].view.id, 1u);
    CHECK_EQ(static_cast<int>(r.draws[1].desc.anchor), static_cast<int>(SL_ANCHOR_BOTTOM));
    CHECK_EQ(static_cast<int>(r.views[1].anchor), static_cast<int>(SL_ANCHOR_CENTER));
    CHECK_EQ(r.draws[2].view.id, 2u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: texture and fill rectangles' corners and coordinates, in copy mode and not") {
    Fixture f;
    uint8_t texels[256] = {}; // I8, 32 x 8
    // G_SETTIMG of a Dolphin image: fmt 4 (I), siz 1 (8b), bit 18, ht 1 and wd 31, so G_SETTILE_DOLPHIN gives tile
    // 0 width wd + 1 = 32 and height (ht + 1) * 4 = 8.
    const Gfx settimg = gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 1 << 10 | 31, addr(texels));
    // G_SETTILESIZE, N64's form: sl 8 and tl 4 in 10.2, so settilesize_dolphin_cmds' sl = 32 and tl = 16, a corner
    // of (2, 1) texels.
    const Gfx settilesize = gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32);
    // gsSPTextureRectangle: xh 40 (160 in 10.2), yh 32 (128), xl 72 (288), yl 40 (160); s 2 (64 in s10.5), t 0;
    // dsdx and dtdy 1 (1024 in s5.10).
    const auto texrect = [](uint32_t tile) {
        return std::vector<Gfx>{gfx(cmd(0xE4) | 288 << 12 | 160, tile << 24 | 160 << 12 | 128),
                                gfx(cmd(0xE1), 64u << 16 | 0), gfx(cmd(0xF1), 1024u << 16 | 1024)};
    };
    const std::vector<Gfx> t0 = texrect(0), t3 = texrect(3);
    std::vector<Gfx> list = {settimg, gfx(cmd(0xD2)), settilesize, othermode(G_TF_BILERP)};
    list.insert(list.end(), t0.begin(), t0.end());
    list.push_back(fill(20, 10, 100, 60));
    list.push_back(othermode(G_CYC_COPY | G_TF_BILERP));
    list.insert(list.end(), t0.begin(), t0.end());
    list.push_back(fill(20, 10, 100, 60));
    list.push_back(othermode(G_TF_BILERP));
    list.push_back(gfx(cmd(0xD5) | 2 << 16 | 1)); // G_SPECIAL_1's TA mode: G_TA_DOLPHIN
    list.insert(list.end(), t0.begin(), t0.end());
    list.insert(list.end(), t3.begin(), t3.end()); // tile 3 has no size: counted, not drawn
    list.push_back(end_dl);
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r), 0, 0, 1);
    REQUIRE_EQ(r.frame_mesh_count, 5u);
    REQUIRE_EQ(r.draw_count, 5u);
    REQUIRE_EQ(r.view_count, 1u);
    check_mat44(r.views[0].camera.projection, ndc_view);

    struct Corner {
        float x, y, s, t;
    };
    // GX's quad (v0, v1, v2, v3) as (v0, v1, v2) and (v0, v2, v3).
    const auto check_texrect = [&](uint32_t mesh, const Corner(&c)[4]) {
        const sl_mesh_desc& m = r.frame_meshes[mesh];
        REQUIRE_EQ(m.vertex_count, 6u);
        REQUIRE_EQ(m.vertex_stride, 20u);
        CHECK_EQ(m.attribute_count, 2u);
        CHECK_EQ(static_cast<int>(m.primitive), static_cast<int>(SL_PRIMITIVE_TRIANGLES));
        const auto* v = static_cast<const float*>(m.vertices);
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; ++i) {
            const Corner& e = c[order[i]];
            CHECK_EQ(v[i * 5 + 0], e.x);
            CHECK_EQ(v[i * 5 + 1], e.y);
            CHECK_EQ(v[i * 5 + 2], 0.0f);
            CHECK_EQ(v[i * 5 + 3], e.s);
            CHECK_EQ(v[i * 5 + 4], e.t);
        }
    };
    const auto check_fill = [&](uint32_t mesh, float x0, float y0, float x1, float y1) {
        const sl_mesh_desc& m = r.frame_meshes[mesh];
        REQUIRE_EQ(m.vertex_count, 6u);
        REQUIRE_EQ(m.vertex_stride, 12u);
        CHECK_EQ(m.attribute_count, 1u);
        const auto* v = static_cast<const float*>(m.vertices);
        const float c[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
        const int order[6] = {0, 1, 2, 0, 2, 3};
        for (int i = 0; i < 6; ++i) {
            CHECK_EQ(v[i * 3 + 0], c[order[i]][0]);
            CHECK_EQ(v[i * 3 + 1], c[order[i]][1]);
            CHECK_EQ(v[i * 3 + 2], 0.0f);
        }
    };

    // Not copy, bilerp, G_TA_N64: center 1/2. s_end = 2 + 1 * (72 - 40) = 34, t_end = 0 + 1 * (40 - 32) = 8;
    // s0 = (1/2 + 2 - 2) / 32, t0 = (1/2 + 0 - 1) / 8, s1 = (1/2 + 34 - 2) / 32, t1 = (1/2 + 8 - 1) / 8.
    {
        const float x0 = ndc_x(40), y0 = ndc_y(32), x1 = ndc_x(72), y1 = ndc_y(40);
        const float s0 = 0.5f / 32, t0c = -0.5f / 8, s1 = 32.5f / 32, t1 = 7.5f / 8;
        const Corner c[4] = {{x0, y0, s0, t0c}, {x1, y0, s1, t0c}, {x1, y1, s1, t1}, {x0, y1, s0, t1}};
        check_texrect(0, c);
    }
    // fill_rectangle(20, 10, 100, 60), not copy.
    check_fill(1, ndc_x(20), ndc_y(10), ndc_x(100), ndc_y(60));
    // Copy: xl 73 and yl 41, center 0. s_end = 2 + 33 = 35, t_end = 0 + 9 = 9; s0 = 0 / 32, t0 = -1 / 8,
    // s1 = 33 / 32, t1 = 8 / 8.
    {
        const float x0 = ndc_x(40), y0 = ndc_y(32), x1 = ndc_x(73), y1 = ndc_y(41);
        const float s0 = 0.0f, t0c = -0.125f, s1 = 33.0f / 32, t1 = 1.0f;
        const Corner c[4] = {{x0, y0, s0, t0c}, {x1, y0, s1, t0c}, {x1, y1, s1, t1}, {x0, y1, s0, t1}};
        check_texrect(2, c);
    }
    // Copy: the lower right corner one more, (101, 61).
    check_fill(3, ndc_x(20), ndc_y(10), ndc_x(101), ndc_y(61));
    // Not copy, bilerp, G_TA_DOLPHIN: center 0. s0 = 0, t0 = -1 / 8, s1 = 32 / 32, t1 = 7 / 8.
    {
        const float x0 = ndc_x(40), y0 = ndc_y(32), x1 = ndc_x(72), y1 = ndc_y(40);
        const float s0 = 0.0f, t0c = -0.125f, s1 = 1.0f, t1 = 7.0f / 8;
        const Corner c[4] = {{x0, y0, s0, t0c}, {x1, y0, s1, t0c}, {x1, y1, s1, t1}, {x0, y1, s0, t1}};
        check_texrect(4, c);
    }
    for (uint32_t d = 0; d < 5; ++d) {
        CHECK_EQ(r.draws[d].view.id, 1u);
        CHECK_EQ(r.draws[d].desc.xform_count, 0u);
        CHECK_EQ(r.draws[d].desc.light_count, 0u);
    }
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: each section of an instance draws with the textures loaded for it") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    // Two Dolphin images: I8, 32 x 8 (ht 1, wd 31) and 16 x 4 (ht 0, wd 15), as in the rectangles' case above.
    static const uint8_t wide[256] = {}, narrow[64] = {1};
    const Gfx settilesize = gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32);
    // gsDPSetCombineLERP(TEXEL0, 0, SHADE, 0, 0, 0, 0, TEXEL0) in both cycles: each stage reads tile 0's texel.
    const Gfx modulate =
        gfx(cmd(0xFC) | 1 << 20 | 4 << 15 | 7 << 12 | 7 << 9 | 1 << 5 | 4,
            15u << 28 | 15u << 24 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 1u << 9 | 7u << 6 | 7u << 3 | 1u);
    // A model whose second triangle follows another image's load: two sections.
    const std::vector<Gfx> model = {
        modulate,
        gfx(cmd(0xD7) | 1), // G_TEXTURE on, tile 0
        gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 1 << 10 | 31, addr(wide)),
        gfx(cmd(0xD2)),
        settilesize,
        vtx(0, 3, S),
        tri1(0, 1, 2),
        gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 0 << 10 | 15, addr(narrow)),
        gfx(cmd(0xD2)),
        settilesize,
        tri1(0, 1, 2),
        end_dl,
    };
    const N64Mtx pp = n64(pp_rows), b = n64(b_rows);
    const std::vector<Gfx> list = {mtx(proj_load, pp), mtx(mv_load, b), call(model), end_dl};
    f.add_static(model);
    f.add_static(S, 3);
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    // One instance, no frame mesh: its two sections are two draws.
    CHECK_EQ(r.frame_mesh_count, 0u);
    REQUIRE_EQ(r.draw_count, 2u);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    REQUIRE_EQ(capture->draw_count, 2u);
    const uint32_t widths[2] = {32, 16}, heights[2] = {8, 4};
    for (uint32_t d = 0; d < 2; ++d) {
        const sl_capture_draw& draw = capture->draws[d];
        REQUIRE(draw.texture_count >= 1u);
        CHECK_EQ(draw.textures[0].width, widths[d]);
        CHECK_EQ(draw.textures[0].height, heights[d]);
    }
    CHECK(capture->draws[0].textures[0].hash != capture->draws[1].textures[0].hash);
    sl_capture_free(capture);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: an instance's sections and frame draws carry their materials' order-independent mark") {
    Fixture f;
    // G_RDPSETOTHERMODE with othermode low Z_CMP | Z_UPD: opaque, testing depth LESS and writing it, as the kit marks;
    // then with 0: no depth.
    const Gfx depth = gfx(cmd(0xEF), 0x10 | 0x20), no_depth = gfx(cmd(0xEF), 0);
    // A model of two sections, one in each mode, and a CPU draw of each.
    const std::vector<Gfx> model = {depth, vtx(0, 3, S), tri1(0, 1, 2), no_depth, tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> transient = {depth, vtx(0, 3, S), tri1(0, 1, 2), no_depth, tri1(0, 1, 2), end_dl};
    const N64Mtx pp = n64(pp_rows), b = n64(b_rows);
    const std::vector<Gfx> list = {mtx(proj_load, pp), mtx(mv_load, b), call(model), call(transient), end_dl};
    f.add_static(model);
    f.add_static(S, 3);
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    // The instance's two sections, then two frame meshes' draws.
    CHECK_EQ(r.frame_mesh_count, 2u);
    REQUIRE_EQ(r.draw_count, 4u);
    const uint32_t marks[4] = {SL_DRAW_ORDER_INDEPENDENT, 0, SL_DRAW_ORDER_INDEPENDENT, 0};
    for (uint32_t d = 0; d < 4; ++d)
        CHECK_EQ(r.draws[d].desc.flags & SL_DRAW_ORDER_INDEPENDENT, marks[d]);
    CHECK_EQ(r.draws[0].desc.xform_count, 1u);
    CHECK_EQ(r.draws[2].desc.xform_count, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: instances' and frame meshes' texture matrices take ids apart, in their owner's prefix") {
    Fixture f;
    // The textured model of the case above: two sections, each reading generator 0 through its texture matrix.
    static const uint8_t wide[256] = {}, narrow[64] = {1};
    const Gfx settilesize = gfx(cmd(0xF2) | 8 << 12 | 4, 0u << 24 | 132 << 12 | 32);
    const Gfx modulate =
        gfx(cmd(0xFC) | 1 << 20 | 4 << 15 | 7 << 12 | 7 << 9 | 1 << 5 | 4,
            15u << 28 | 15u << 24 | 7u << 21 | 7u << 18 | 7u << 15 | 7u << 12 | 1u << 9 | 7u << 6 | 7u << 3 | 1u);
    const std::vector<Gfx> model = {
        modulate,
        gfx(cmd(0xD7) | 1), // G_TEXTURE on, tile 0
        gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 1 << 10 | 31, addr(wide)),
        gfx(cmd(0xD2)),
        settilesize,
        vtx(0, 3, S),
        tri1(0, 1, 2),
        gfx(cmd(0xFD) | 4 << 21 | 1 << 19 | 1 << 18 | 0 << 10 | 15, addr(narrow)),
        gfx(cmd(0xD2)),
        settilesize,
        tri1(0, 1, 2),
        end_dl,
    };
    // A transient list: a CPU draw, textured by the image the model loaded last.
    const std::vector<Gfx> transient = {vtx(0, 3, S), tri1(0, 1, 2), end_dl};
    const N64Mtx pp = n64(pp_rows), b = n64(b_rows);
    // Frame meshes at the same ordinals in owner 7 as its instances.
    const std::vector<Gfx> list = {
        mtx(proj_load, pp), //
        mtx(mv_load, b),    //
        owner(7),           //
        call(model),        // instance (7, 0), two sections
        call(model),        // instance (7, 1), two sections
        call(transient),    // frame mesh (7, 0)
        call(transient),    // frame mesh (7, 1)
        owner(0),           //
        owner(8),           //
        call(model),        // instance (8, 0)
        owner(0),           //
        end_dl,
    };
    f.add_static(model);
    f.add_static(S, 3);
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    check_counts(f.record(list.data(), r, 0.5f));
    // Draws: instance (7, 0)'s two sections, (7, 1)'s two, the two CPU draws, then (8, 0)'s two. Transforms: owner
    // 7's joint and its six texture matrices, then owner 8's joint and two; none shares an id.
    REQUIRE_EQ(r.draw_count, 8u);
    REQUIRE_EQ(r.frame_mesh_count, 2u);
    REQUIRE_EQ(r.xform_count, 10u);
    for (uint32_t d = 0; d < 8; ++d) {
        REQUIRE_EQ(r.draws[d].desc.texture_xform_count, 1u);
        CHECK(r.draws[d].desc.texture_xforms[0].id != 0u);
    }
    CHECK_EQ(r.snap_counts[SL_SNAP_DUPLICATE], 0u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 10u);
    CHECK_EQ(r.frame_mesh_snaps[0], uint8_t{SL_SNAP_NONE});
    CHECK_EQ(r.frame_mesh_snaps[1], uint8_t{SL_SNAP_NONE});

    // Forgetting owner 7 forgets its texture matrices, the frame meshes' with the instances', and not owner 8's.
    REQUIRE_EQ(sl_xform_forget(7), SL_OK);
    check_counts(f.record(list.data(), r, 0.5f));
    REQUIRE_EQ(r.draw_count, 8u);
    for (uint32_t d = 0; d < 8; ++d) {
        REQUIRE_EQ(r.draws[d].desc.texture_xform_count, 1u);
        CHECK_EQ(r.snaps[r.draws[d].desc.texture_xforms[0].id - 1],
                 static_cast<uint8_t>(d < 6 ? SL_SNAP_FORGET : SL_SNAP_NONE));
    }
    CHECK_EQ(r.snap_counts[SL_SNAP_FORGET], 7u);
    CHECK_EQ(r.snap_counts[SL_SNAP_NONE], 3u);
    CHECK_EQ(problems(), 0u);
}

// This tests emu64::take and emu64::ordinal_id at their ranges' ends. Every recording path takes its ordinals and ids
// through them: the joints and lights below 2^23, the instances' texture matrices to 2^23 + 2^22, the frame meshes'
// to 2^24, and the instances and frame meshes themselves below 2^24 (record.cpp). So the paths are not each driven
// to 2^22, 2^23 and 2^24 here.
TEST_CASE("kit emu64 record: an instance after a bigger one in the same task draws as it does alone") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    const N64Mtx pp = n64(pp_rows), a = n64(a_rows), b = n64(b_rows), a2 = n64(a2_rows);
    const Gfx env = gfx(cmd(0xFB), 0x55667788), blend = gfx(cmd(0xF9), 0x99AABBCC);
    // Big: two joints, the captures of the loads under A and under B, and three sections. Small: one of each. Each
    // sets every color it draws with before its first draw, so neither takes the other's.
    const std::vector<Gfx> big = {
        mtx(mv_load, a),
        vtx(0, 3, S),
        mtx(mv_load, b),
        vtx(3, 3, S),
        prim(0x10203040),
        env,
        blend,
        tri1(0, 1, 2),              // section 0, joint 0
        gfx(cmd(0xFB), 0x01020304), // G_SETENVCOLOR
        tri1(3, 4, 5),              // section 1, joint 1
        gfx(cmd(0xF9), 0x05060708), // G_SETBLENDCOLOR
        tri1(0, 4, 2),              // section 2, both joints
        end_dl,
    };
    const std::vector<Gfx> small = {mtx(mv_load, a2), vtx(0, 3, S), prim(0x10203040), env, blend,
                                    tri1(0, 1, 2),    end_dl};
    const std::vector<Gfx> big_alone = {mtx(proj_load, pp), call(big), end_dl};
    const std::vector<Gfx> small_alone = {mtx(proj_load, pp), call(small), end_dl};
    const std::vector<Gfx> mixed = {mtx(proj_load, pp), call(big), call(small), call(big), end_dl};
    for (const std::vector<Gfx>* l : {&big, &small, &big_alone, &small_alone, &mixed})
        f.add_static(*l);
    f.add_static(S, 3);
    sl_resolved_frame r;

    check_counts(f.record(big_alone.data(), r));
    const std::vector<Drawn> big_draws = drawn();
    check_counts(f.record(small_alone.data(), r));
    const std::vector<Drawn> small_draws = drawn();
    REQUIRE_EQ(big_draws.size(), 3u);
    REQUIRE_EQ(small_draws.size(), 1u);
    CHECK(!same(big_draws[0], small_draws[0]));

    // In one task, the recorder's joints, sections and texture transforms left from the big instance: the small one
    // and the big one after it draw as each did alone.
    const emu64::RecordCounts counts = f.record(mixed.data(), r);
    check_counts(counts);
    CHECK_EQ(counts.instances, 3u);
    const std::vector<Drawn> mixed_draws = drawn();
    REQUIRE_EQ(mixed_draws.size(), 7u);
    for (uint32_t d = 0; d < 3; ++d) {
        CHECK(same(mixed_draws[d], big_draws[d]));
        CHECK(same(mixed_draws[4 + d], big_draws[d]));
    }
    CHECK(same(mixed_draws[3], small_draws[0]));
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: an ordinal past its range takes no id, refused, and a scope's count stops at its end") {
    // A count takes ordinals up to its range's end and stays there, so it never wraps back into the range.
    uint32_t count = (1u << 24) - 2;
    CHECK_EQ(emu64::take(count, 1u << 24), (1u << 24) - 2);
    CHECK_EQ(emu64::take(count, 1u << 24), (1u << 24) - 1);
    CHECK_EQ(emu64::take(count, 1u << 24), 1u << 24);
    CHECK_EQ(emu64::take(count, 1u << 24), 1u << 24);
    CHECK_EQ(count, 1u << 24);
    // Inside an owner an ordinal below its range's end takes SL_ID(owner, ordinal), and one from it none, refused:
    // never an id of 0, for which core would take the owner's next ordinal. 2^24 would be SL_ID(owner, 0), sl_id_make
    // keeping an ordinal's low 24 bits.
    uint32_t refused = 0;
    uint64_t id = 1;
    CHECK(emu64::ordinal_id(true, 7, (1u << 23) - 1, 1u << 23, id, refused));
    CHECK_EQ(id, SL_ID(7, (1u << 23) - 1));
    CHECK(!emu64::ordinal_id(true, 7, 1u << 23, 1u << 23, id, refused));
    CHECK_EQ(id, 0u);
    CHECK(!emu64::ordinal_id(true, 7, 1u << 24, 1u << 24, id, refused));
    CHECK_EQ(id, 0u);
    CHECK_EQ(refused, 2u);
    // Outside every owner nothing has an id, and nothing is refused.
    id = 1;
    CHECK(emu64::ordinal_id(false, 0, 1u << 24, 1u << 24, id, refused));
    CHECK_EQ(id, 0u);
    CHECK_EQ(refused, 2u);
}

TEST_CASE("kit emu64 record: the frame hash with integer owners is the same over two recordings, and pinned") {
    Fixture f;
    Scene scene(f);
    sl_resolved_frame r;
    check_counts(f.record(scene.marked.data(), r));
    const uint64_t first = sl_render_frame_hash();
    check_counts(f.record(scene.marked.data(), r));
    CHECK_EQ(sl_render_frame_hash(), first);
    CHECK_EQ(first, final_frame);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: each draw is labeled with its command's address, and labels leave the frame hash") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    Scene scene(f);
    sl_resolved_frame r;
    check_counts(f.record(scene.marked.data(), r));
    // The hash pinned above, which the same scene gives without captures.
    CHECK_EQ(sl_render_frame_hash(), final_frame);
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    CHECK_EQ(capture->skipped, 0u);
    // An instance's model starts at its first draw, the model's G_TRI1; the CPU draw's operation is the transient
    // list's G_TRI1; the rectangle's command is the G_FILLRECT.
    const uint64_t expected[4] = {addr(&scene.model[1]), addr(&scene.transient[1]), addr(&scene.marked[10]),
                                  addr(&scene.model[1])};
    REQUIRE_EQ(capture->draw_count, 4u);
    for (uint32_t d = 0; d < 4; ++d)
        CHECK_EQ(capture->draws[d].label, expected[d]);
    sl_capture_free(capture);
    CHECK_EQ(problems(), 0u);
}

namespace {

// Step 14b's GX lists. LOAD_BP_REG's word for a BP write.
uint32_t bp(uint32_t reg, uint32_t value) { return reg << 24 | value; }

// The list Animal Crossing's copy_efb_to_texture builds (m_play.c), as formats/gx's copy test writes it:
// GXSetCopyFilter's sample pattern and vertical filter, then GXCopyTex(prbuf, GX_FALSE)'s writes of
// GXSetTexCopySrc(0, 0, 640, 480) and GXSetTexCopyDst(640, 480, GX_TF_RGB565, GX_FALSE) after GXInit's clamps: 11
// writes, 55 bytes.
const std::vector<uint32_t> efb_to_texture = {bp(0x01, 0x666666), bp(0x02, 0x666666), bp(0x03, 0x666666),
                                              bp(0x04, 0x666666), bp(0x53, 0x595000), bp(0x54, 0x000015),
                                              bp(0x49, 0x000000), bp(0x4A, 0x077E7F), bp(0x4D, 0x0000A0),
                                              bp(0x4B, 0x3B3529), bp(0x52, 0x010043)};

// efb_to_texture with each of writes in place of its register's.
std::vector<uint32_t> efb_with(std::initializer_list<uint32_t> writes) {
    std::vector<uint32_t> out = efb_to_texture;
    for (uint32_t value : writes)
        for (uint32_t& w : out)
            if (w >> 24 == value >> 24)
                w = value;
    return out;
}

// A GX list's bytes: the commands in before, then each write's LOAD_BP_REG, big-endian, then GXFlush's zeros, which
// are NOPs, to the next 32 bytes. efb_to_texture's list is 64, as the port's FIFO save now counts it.
std::vector<uint8_t> gx_bytes(const std::vector<uint32_t>& writes, std::initializer_list<uint8_t> before = {}) {
    std::vector<uint8_t> bytes(before);
    for (uint32_t value : writes) {
        bytes.push_back(0x61);
        for (int shift = 24; shift >= 0; shift -= 8)
            bytes.push_back(static_cast<uint8_t>(value >> shift));
    }
    bytes.resize((bytes.size() + 31) / 32 * 32, 0);
    return bytes;
}

// G_DL with another parameter, which emu64 hands GXCallDisplayList: the list at its host address, len bytes.
Gfx gx_list(const std::vector<uint8_t>& bytes, uint32_t len) {
    return gfx(cmd(0xDE) | 2u << 16 | len, addr(bytes.data()));
}

// The port's memory for a case: prbuf, 640 x 480 of RGB565 at the GameCube address BP 0x4B holds (0x3B3529 times
// 32), and nothing else in reach. With refuse, no read is.
struct CopyMemory {
    static constexpr uint32_t prbuf_address = 0x0766A520;
    std::vector<uint8_t> prbuf = std::vector<uint8_t>(614400, 0x5A);
    bool refuse = false;

    explicit CopyMemory(Fixture& f) {
        f.memory = read;
        f.memory_user = this;
    }
    static const void* read(void* user, uint32_t address, size_t size) {
        const CopyMemory& m = *static_cast<const CopyMemory*>(user);
        return !m.refuse && address == prbuf_address && size <= m.prbuf.size() ? m.prbuf.data() : nullptr;
    }
};

// gDPSetTextureImage_Dolphin of fmt and siz, (ht + 1) * 4 rows and wd + 1 columns at, then gDPSetTile_Dolphin's tile
// 0. emu64's fmtxtbl reads I (4) at 16b (2) as RGB565 and IA (3) at 16b as IA8. Its defaults are makeBumpTexture's
// prbuf, 640 x 480.
std::vector<Gfx> tile_over(const void* at, uint32_t fmt = 4, uint32_t ht = 119, uint32_t wd = 639) {
    return {gfx(cmd(0xFD) | fmt << 21 | 2u << 19 | 1u << 18 | ht << 10 | wd, addr(at)), gfx(cmd(0xD2))};
}

// makeBumpTexture's rectangle in copy mode, point sampled: gSPTextureRectangle(0, 0, (x1 - 1) << 2, (y1 - 1) << 2,
// tile 0, s and t 0, dsdx and dtdy 1), which copy mode draws to (x1, y1). Of 640 x 480, the submenu's background.
std::vector<Gfx> copy_rect(uint32_t x1 = 640, uint32_t y1 = 480) {
    return {othermode(G_CYC_COPY), gfx(cmd(0xE4) | (x1 - 1) * 4 << 12 | (y1 - 1) * 4, 0), gfx(cmd(0xE1), 0),
            gfx(cmd(0xF1), 1024u << 16 | 1024)};
}

std::vector<Gfx> joined(std::initializer_list<std::vector<Gfx>> parts) {
    std::vector<Gfx> out;
    for (const std::vector<Gfx>& p : parts)
        out.insert(out.end(), p.begin(), p.end());
    out.push_back(end_dl);
    return out;
}

// The first texture each draw of the frame just submitted binds, by its capture.
std::vector<sl_capture_texture> bound_textures() {
    std::vector<sl_capture_texture> out;
    sl_capture* capture = sl_capture_take();
    REQUIRE(capture != nullptr);
    for (uint32_t d = 0; d < capture->draw_count; ++d) {
        REQUIRE(capture->draws[d].texture_count >= 1u);
        out.push_back(capture->draws[d].textures[0]);
    }
    sl_capture_free(capture);
    return out;
}

// Textures alive and not released.
uint32_t textures_kept() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return s.textures - s.pending_releases;
}

const float identity4[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};

} // namespace

TEST_CASE("kit emu64 record: a GX list's copy is core's, in a view of its own after the draws before it") {
    Fixture f;
    CopyMemory memory(f);
    const std::vector<uint8_t> bytes = gx_bytes(efb_to_texture);
    REQUIRE_EQ(bytes.size(), size_t{64});
    const std::vector<Gfx> list = {fill(20, 10, 100, 60), gx_list(bytes, 64), fill(20, 10, 100, 60), end_dl};
    f.add_static(list);
    sl_resolved_frame r;
    check_counts(f.record(list.data(), r));
    // The fill before it in view 1, the copy's view 2, and the fill after it in a new view 3.
    REQUIRE_EQ(r.view_count, 3u);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(r.draws[0].view.id, 1u);
    CHECK_EQ(r.draws[1].view.id, 3u);
    const sl_view_desc& v = r.views[1];
    CHECK_EQ(v.target, SL_TARGET_MAIN);
    CHECK_EQ(static_cast<int>(v.anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(v.flags, 0u);
    CHECK_EQ(v.viewport.width, 0.0f);
    CHECK_EQ(v.scissor.width, 0u);
    check_mat44(v.camera.projection, identity4);
    // The decode's copy: the whole frame as RGB565, filtered by GXSetCopyFilter's vertical default with no
    // sample pattern, clamped at the top and bottom, gamma 1, alpha read from RGBA6_Z24, which emu64_init sets.
    REQUIRE_EQ(r.copy_count, 1u);
    const sl_copy_desc& c = r.copies[0];
    CHECK_EQ(c.view.id, 2u);
    CHECK(c.texture.id != 0);
    CHECK_EQ(c.source.x, 0);
    CHECK_EQ(c.source.y, 0);
    CHECK_EQ(c.source.width, 640u);
    CHECK_EQ(c.source.height, 480u);
    CHECK_EQ(static_cast<int>(c.format), static_cast<int>(SL_COPY_RGB565));
    CHECK_EQ(c.flags, SL_COPY_FILTER | SL_COPY_CLAMP_TOP | SL_COPY_CLAMP_BOTTOM);
    CHECK_EQ(unsigned{c.filter[0]}, 0u);
    CHECK_EQ(unsigned{c.filter[1]}, 64u);
    CHECK_EQ(unsigned{c.filter[2]}, 0u);
    CHECK_EQ(c.gamma, 1.0f);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a tile of a copy's memory, size and format binds its target, and others its texels") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    CopyMemory memory(f);
    const std::vector<uint8_t> bytes = gx_bytes(efb_to_texture);
    const std::vector<Gfx> copy = {gx_list(bytes, 64), end_dl};
    // The background, then the same rectangle from a tile of 476 rows over prbuf, and from one read as IA8.
    const std::vector<Gfx> draws =
        joined({tile_over(memory.prbuf.data()), copy_rect(), tile_over(memory.prbuf.data(), 4, 118), copy_rect(),
                tile_over(memory.prbuf.data(), 3), copy_rect()});
    f.add_static(copy);
    f.add_static(draws);
    sl_resolved_frame r;

    // Before any copy, each binds prbuf's texels.
    check_counts(f.record(draws.data(), r));
    std::vector<sl_capture_texture> t = bound_textures();
    REQUIRE_EQ(t.size(), size_t{3});
    for (const sl_capture_texture& e : t) {
        CHECK(e.hash != 0);
        CHECK_EQ(e.flags & SL_TEXTURE_COPY_TARGET, 0u);
    }

    // After the copy, in a task of its own, the background binds its target, 640 x 480, and the others the texels.
    check_counts(f.record(copy.data(), r));
    REQUIRE_EQ(r.copy_count, 1u);
    check_counts(f.record(draws.data(), r));
    CHECK_EQ(r.copy_count, 0u);
    t = bound_textures();
    REQUIRE_EQ(t.size(), size_t{3});
    CHECK_EQ(t[0].hash, 0u);
    CHECK_EQ(t[0].width, 640u);
    CHECK_EQ(t[0].height, 480u);
    CHECK_EQ(t[0].flags & SL_TEXTURE_COPY_TARGET, SL_TEXTURE_COPY_TARGET);
    CHECK(t[1].hash != 0);
    CHECK_EQ(t[1].height, 476u);
    CHECK(t[2].hash != 0);
    CHECK_EQ(t[2].flags & SL_TEXTURE_COPY_TARGET, 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a copy target is released after 30 frames unused, and its next copy makes it again") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    CopyMemory memory(f);
    const std::vector<uint8_t> bytes = gx_bytes(efb_to_texture);
    const std::vector<Gfx> copy = {gx_list(bytes, 64), end_dl};
    const std::vector<Gfx> background = joined({tile_over(memory.prbuf.data()), copy_rect()});
    f.add_static(copy);
    f.add_static(background);
    sl_resolved_frame r;
    const auto background_hash = [&] {
        check_counts(f.record(background.data(), r));
        const std::vector<sl_capture_texture> t = bound_textures();
        REQUIRE_EQ(t.size(), size_t{1});
        return t[0].hash;
    };

    check_counts(f.record(copy.data(), r));
    REQUIRE_EQ(r.copy_count, 1u);
    const uint32_t with_target = textures_kept();
    for (int i = 0; i < 30; ++i)
        sl_emu64_textures_frame(f.textures);
    CHECK_EQ(background_hash(), 0u); // kept, and bound again
    for (int i = 0; i < 31; ++i)
        sl_emu64_textures_frame(f.textures);
    CHECK_EQ(textures_kept(), with_target - 1);
    CHECK(background_hash() != 0); // released: the texels again
    check_counts(f.record(copy.data(), r));
    REQUIRE_EQ(r.copy_count, 1u);
    CHECK(r.copies[0].texture.id != 0);
    CHECK_EQ(background_hash(), 0u);
    CHECK_EQ(problems(), 0u);
}

TEST_CASE("kit emu64 record: a GX list that does anything but copy, or cannot copy, is refused whole") {
    Fixture f;
    CopyMemory memory(f);
    // A task of a fill, the list and a fill: true when the list records nothing, so one view and no copy, and counts
    // one refusal.
    const auto refused = [&](const std::vector<uint8_t>& bytes, uint32_t length) {
        const std::vector<Gfx> list = {fill(20, 10, 100, 60), gx_list(bytes, length), fill(20, 10, 100, 60), end_dl};
        sl_resolved_frame r;
        const emu64::RecordCounts c = f.record(list.data(), r);
        return c.refused == 1 && r.copy_count == 0 && r.view_count == 1 && r.draw_count == 2;
    };
    CHECK(refused(gx_bytes(efb_to_texture, {0x90, 0x00, 0x00}), 64));                // a draw: triangles, none
    CHECK(refused(gx_bytes(efb_to_texture, {0x08, 0x50, 0, 0, 0, 0}), 64));          // a CP write: VCD low
    CHECK(refused(gx_bytes(efb_to_texture, {0x10, 0, 0, 0x10, 0, 0, 0, 0, 0}), 64)); // an XF write at 0x1000
    CHECK(refused(gx_bytes(efb_to_texture, {0x61, 0x41, 0, 0, 0}), 64));             // BP 0x41, the blend mode
    CHECK(refused(gx_bytes(efb_to_texture, {0x61, 0xFE, 0xFF, 0xFF, 0xFF}), 64));    // BP 0xFE, the mask
    CHECK(refused(gx_bytes(efb_to_texture, {0x40, 0x07, 0x66, 0xA5, 0x20, 0, 0, 0, 0x20}), 64)); // CALL_DL
    CHECK(refused(gx_bytes(efb_to_texture, {0x50}), 64));         // an opcode GX does not define
    CHECK(refused(gx_bytes(efb_with({bp(0x52, 0x010843)})), 64)); // a copy that clears
    CHECK(refused(gx_bytes(efb_with({bp(0x52, 0x014043)})), 64)); // a copy to the XFB
    CHECK(refused(gx_bytes(efb_with({bp(0x4D, 0)})), 64));        // a stride of 0: nothing to copy
    // Cut at 32 bytes, inside the source's write, as the port's FIFO save gave it before 14b: a decode error.
    CHECK(refused(gx_bytes(efb_to_texture), 32));
    memory.refuse = true; // the memory callback refuses the texture's bytes
    CHECK(refused(gx_bytes(efb_to_texture), 64));
    memory.refuse = false;
    f.memory = nullptr; // no memory callback
    CHECK(refused(gx_bytes(efb_to_texture), 64));
    CHECK_EQ(problems(), 0u);
}

TEST_CASE(
    "kit emu64 record: on a wider display a whole copy of the frame holds the display, and is drawn back across it") {
    Fixture f(SL_RENDER_CAPTURE_FRAMES);
    CopyMemory memory(f);
    const std::vector<uint8_t> bytes = gx_bytes(efb_to_texture);
    // The copy, then the background, and a rectangle of part of the frame from the same tile.
    const std::vector<Gfx> list =
        joined({{gx_list(bytes, 64)}, tile_over(memory.prbuf.data()), copy_rect(), copy_rect(320, 240)});
    f.add_static(list);
    sl_resolved_frame r;
    const float wide = 854.0f / 640.0f; // 16:9: lround(640 x 854 / 640) = 854 columns, 107 beside the frame each side

    check_counts(f.record(list.data(), r, 1.0f, wide));
    REQUIRE_EQ(r.copy_count, 1u);
    CHECK_EQ(r.copies[0].source.x, -107);
    CHECK_EQ(r.copies[0].source.y, 0);
    CHECK_EQ(r.copies[0].source.width, 854u);
    CHECK_EQ(r.copies[0].source.height, 480u);
    std::vector<sl_capture_texture> t = bound_textures();
    REQUIRE_EQ(t.size(), size_t{2});
    CHECK_EQ(t[0].hash, 0u);
    CHECK_EQ(t[0].width, 854u);
    CHECK_EQ(t[0].height, 480u);
    // The copy's view, the background's stretched, and the part's under the task's mark, the center.
    REQUIRE_EQ(r.view_count, 3u);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(r.draws[0].view.id, 2u);
    CHECK_EQ(r.draws[1].view.id, 3u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), static_cast<int>(SL_ANCHOR_STRETCH));
    CHECK_EQ(static_cast<int>(r.draws[1].desc.anchor), static_cast<int>(SL_ANCHOR_CENTER));

    // At a widening of 1, the console's: the frame's columns, into a target made again at 640, and the background
    // under the mark.
    check_counts(f.record(list.data(), r));
    REQUIRE_EQ(r.copy_count, 1u);
    CHECK_EQ(r.copies[0].source.x, 0);
    CHECK_EQ(r.copies[0].source.width, 640u);
    t = bound_textures();
    REQUIRE_EQ(t.size(), size_t{2});
    CHECK_EQ(t[0].width, 640u);
    REQUIRE_EQ(r.draw_count, 2u);
    CHECK_EQ(static_cast<int>(r.draws[0].desc.anchor), static_cast<int>(SL_ANCHOR_CENTER));

    // A half copy and a copy of the frame's top half are not frame copies: their sources stay the frame's.
    const std::vector<uint8_t> half = gx_bytes(efb_with({bp(0x52, 0x010243)}));
    const std::vector<uint8_t> top = gx_bytes(efb_with({bp(0x4A, 0x03BE7F)})); // 640 x 240
    const std::vector<Gfx> half_list = {gx_list(half, 64), end_dl}, top_list = {gx_list(top, 64), end_dl};
    check_counts(f.record(half_list.data(), r, 1.0f, wide));
    REQUIRE_EQ(r.copy_count, 1u);
    CHECK_EQ(r.copies[0].flags & SL_COPY_HALF, SL_COPY_HALF);
    CHECK_EQ(r.copies[0].source.x, 0);
    CHECK_EQ(r.copies[0].source.width, 640u);
    check_counts(f.record(top_list.data(), r, 1.0f, wide));
    REQUIRE_EQ(r.copy_count, 1u);
    CHECK_EQ(r.copies[0].source.x, 0);
    CHECK_EQ(r.copies[0].source.width, 640u);
    CHECK_EQ(r.copies[0].source.height, 240u);
    CHECK_EQ(problems(), 0u);
}
