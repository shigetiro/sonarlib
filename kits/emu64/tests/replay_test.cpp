// emu64's replay (step 4b): compiled vertices through their joints, NONSHARED and model_view_mtx after G_POPMTX,
// section materials, CPU draws, calls, returns, jumps and segments, G_CULLDL, the counted cases, transient lists, GX
// lists and view changes, step 5's owner markers and joints' G_MTX addresses, step 6j's G_SETCOMBINE as emu64's
// rewrite of it, step 9b's part markers, step 16k's instance after a bigger one, and step 16q's kept transient list
// drawing a new color. Each expected value is worked by hand from emu64.c in the Animal Crossing decompilation
// (dl_G_MTX, N64Mtx_to_DOLMtx, dl_G_POPMTX, dl_G_VTX, set_position, setup_1tri_2tri_1quad, dl_G_CULLDL,
// guMtxXFM1F_dol2, dl_G_DL, dl_G_BRANCH_Z, dl_G_ENDDL, dl_G_MOVEWORD, dl_G_MOVEMEM, dl_G_SETSCISSOR, dl_G_NOOP,
// dl_G_SETCOMBINE, replace_combine_to_tev, seg2k0 and emu64_taskstart_r), never taken from a run.
// The matrices hold small integers, so each product is exact.
#include <sonar/emu64/gfx.h>
#include <sonar/emu64/material.h>
#include <sonar/emu64/texture.h>
#include <sonar/sonar.h>

#include "compile.hpp"
#include "replay.hpp"

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace {

namespace emu64 = sonar::emu64;
using Gfx = sl_emu64_gfx;

class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.api_version = SL_API_VERSION;
        init.app_name = "kit-emu64-replay-test";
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

// gsSPVertex: n in bits 12-19 and vn = (v0 + n) << 1 in bits 0-7, so dl_G_VTX's v0 = (vn >> 1) - n.
Gfx vtx_at(uint32_t v0, uint32_t n, uintptr_t at) { return gfx(cmd(0x01) | n << 12 | (v0 + n) << 1, at); }
Gfx vtx(uint32_t v0, uint32_t n, const Vtx* at) { return vtx_at(v0, n, addr(at)); }
Gfx tri1(uint32_t a, uint32_t b, uint32_t c) { return gfx(cmd(0x05) | a * 2 << 16 | b * 2 << 8 | c * 2); }
Gfx quad(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
    return gfx(cmd(0x07) | a * 2 << 16 | b * 2 << 8 | c * 2, d * 2);
}
// G_MTX's type byte: G_MTX_NOPUSH 1, G_MTX_LOAD 2, G_MTX_PROJECTION 4.
Gfx mtx(uint32_t type, const N64Mtx& m) { return gfx(cmd(0xDA) | type, addr(&m)); }
constexpr uint32_t mv_load = 0x03, mv_mul_push = 0x00, proj_load = 0x06, proj_mul = 0x04;
Gfx pop_mtx(uint32_t n) { return gfx(cmd(0xD8), n << 6); }
// G_DL: G_DL_PUSH 0, G_DL_NOPUSH 1, else a GX list of length len.
Gfx call(uintptr_t to) { return gfx(cmd(0xDE), to); }
Gfx jump(uintptr_t to) { return gfx(cmd(0xDE) | 1u << 16, to); }
Gfx gx_list(uintptr_t at, uint32_t len) { return gfx(cmd(0xDE) | 2u << 16 | len, at); }
// G_MOVEWORD's G_MW_SEGMENT: offset = segment * 4.
Gfx segment(uint32_t seg, uintptr_t base) { return gfx(cmd(0xDB) | 6u << 16 | seg * 4, base); }
Gfx cull_dl(uint32_t first, uint32_t last) { return gfx(cmd(0x03) | first * 2, last * 2); }
// An owner marker: a G_NOOP of tag SL_EMU64_TAG_OWNER, the owner in w1, 0 closing.
Gfx owner(uintptr_t id) { return gfx(cmd(0x00) | SL_EMU64_TAG_OWNER << 16, id); }
// A part marker: a G_NOOP of tag SL_EMU64_TAG_PART, the part in w1.
Gfx part(uintptr_t id) { return gfx(cmd(0x00) | SL_EMU64_TAG_PART << 16, id); }

const Gfx end_dl = gfx(cmd(0xDF));
const Gfx fill_rect = gfx(cmd(0xF6));
const Gfx texgen_on = gfx(cmd(0xD9) | 0xFFFFFF, 0x40000); // set G_TEXTURE_GEN, keep the rest

Vtx vertex(int16_t x, int16_t y, int16_t z, int8_t nx, int8_t ny, int8_t nz, uint16_t flag = 0) {
    return Vtx{{x, y, z},
               flag,
               {static_cast<int16_t>(x * 4), static_cast<int16_t>(-y)},
               {static_cast<uint8_t>(nx), static_cast<uint8_t>(ny), static_cast<uint8_t>(nz), 0xC8}};
}

// M1, 2x a rotation about z with (10, 20, 30): p -> (-2y + 10, 2x + 20, 2z + 30). Its normalized 3x3, N, takes
// n -> (-ny, nx, nz).
const float m1_rows[4][4] = {{0, -2, 0, 10}, {2, 0, 0, 20}, {0, 0, 2, 30}, {0, 0, 0, 1}};
// M2, a translation by (1, 2, 3): M1 . M2 = {{0, -2, 0, 6}, {2, 0, 0, 22}, {0, 0, 2, 36}}, N as M1's.
const float m2_rows[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 2}, {0, 0, 1, 3}, {0, 0, 0, 1}};
// M3, a rotation about z with (1, 2, 3): M1 . M3 = {{-2, 0, 0, 6}, {0, -2, 0, 22}, {0, 0, 2, 36}}, whose normalized
// 3x3, N2, takes n -> (-nx, -ny, nz).
const float m3_rows[4][4] = {{0, -1, 0, 1}, {1, 0, 0, 2}, {0, 0, 1, 3}, {0, 0, 0, 1}};

// The shared S0 to S2 and the nonshared T0 to T2 several tests load.
const Vtx S[3] = {vertex(1, 2, 3, 8, 0, 0), vertex(4, 5, 6, 0, 8, 0), vertex(7, 8, 9, 0, 0, 8)};
const Vtx T[3] = {vertex(1, 0, 0, 8, 0, 0, 1), vertex(0, 1, 0, 0, 8, 0, 1), vertex(0, 0, 1, 0, 0, 8, 1)};

// A vertex as GX receives it: its position and normal after GX's matrix.
struct Out {
    float p[3];
    float n[3];
};

struct Instance {
    const emu64::Program* program;
    uint32_t model;
    std::vector<emu64::JointMatrices> joints;
    std::vector<sl_emu64_draw_material> sections;
    std::vector<emu64::MeshVertex> vertices;
    std::vector<uint32_t> indices;
};
struct CpuDraw {
    std::vector<emu64::CpuVertex> vertices;
    sl_emu64_draw_material material;
};
struct Rect {
    const Gfx* commands;
    uint32_t count;
    sl_emu64_draw_material material;
};
struct View {
    sl_emu64_projection projection;
    sl_mat34 position;
    emu64::Viewport viewport;
    emu64::Scissor scissor;
};

class Recorder : public emu64::Visitor {
  public:
    void instance(const emu64::Replay&, const emu64::Instance& in) override {
        const emu64::Model& m = in.program->models[in.model];
        Instance r{in.program,
                   in.model,
                   {in.joints, in.joints + in.joint_count},
                   {in.sections, in.sections + in.section_count},
                   {m.vertices.begin(), m.vertices.end()},
                   {m.indices.begin(), m.indices.end()}};
        instances.push_back(r);
        events.push_back('i');
    }
    void cpu_draw(const emu64::Replay&, const emu64::CpuDraw& d) override {
        draws.push_back(CpuDraw{{d.vertices, d.vertices + d.count}, *d.material});
        events.push_back('c');
    }
    void rect(const emu64::Replay&, const emu64::Rect& r) override {
        rects.push_back(Rect{r.commands, r.count, *r.material});
        events.push_back('r');
    }
    void gx_list(const emu64::Replay&, const emu64::GxList& l) override {
        lists.push_back(l);
        events.push_back('g');
    }
    void view(const emu64::Replay& replay) override {
        views.push_back(View{replay.projection(), replay.position_mtx(), replay.viewport(), replay.scissor()});
        events.push_back('v');
    }
    void owner(const emu64::Replay&, uint64_t id) override {
        owners.push_back(id);
        events.push_back('o');
    }
    void part(const emu64::Replay&, uint32_t id) override {
        parts.push_back(id);
        events.push_back('p');
    }

    std::vector<Instance> instances;
    std::vector<CpuDraw> draws;
    std::vector<Rect> rects;
    std::vector<emu64::GxList> lists;
    std::vector<View> views;
    std::vector<uint64_t> owners;
    std::vector<uint32_t> parts;
    std::vector<char> events;
};

// The materials, textures, static ranges, program cache and replay of one test case.
class Fixture {
  public:
    Fixture()
        : textures(sl_emu64_textures_create()), materials(sl_emu64_materials_create(textures)), cache(ranges),
          replay(materials, textures, cache) {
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
        // Host pointers, which seg2k0 takes as they are: none lies below 0x10000000.
        REQUIRE(begin >= 0x10000000u);
        REQUIRE(ranges.add(begin, begin + count * sizeof(T)));
    }
    template <class T>
    void add_static(const std::vector<T>& v) {
        add_static(v.data(), v.size());
    }

    // emu64_init for the replay, the materials and the textures, then a task.
    Recorder run(const Gfx* list) {
        sl_emu64_materials_reset(materials);
        sl_emu64_textures_reset(textures);
        replay.reset();
        Recorder r;
        REQUIRE(replay.run(list, r));
        return r;
    }

    Library library;
    sl_emu64_textures* textures;
    sl_emu64_materials* materials;
    emu64::StaticRanges ranges;
    emu64::ProgramCache cache;
    emu64::Replay replay;
};

// Model vertex index of an instance through its joint, against what GX receives.
void check_model(const Instance& in, uint32_t index, const Out& e, const Vtx& from) {
    REQUIRE(index < in.indices.size());
    const emu64::MeshVertex& v = in.vertices[in.indices[index]];
    REQUIRE(v.joints[0] < in.joints.size());
    const emu64::JointMatrices& j = in.joints[v.joints[0]];
    for (int r = 0; r < 3; ++r) {
        const float* p = j.position.m[r];
        const float* n = j.normal.m[r];
        CHECK_EQ(p[0] * v.position[0] + p[1] * v.position[1] + p[2] * v.position[2] + p[3], e.p[r]);
        CHECK_EQ(n[0] * v.normal[0] + n[1] * v.normal[1] + n[2] * v.normal[2] + n[3], e.n[r]);
    }
    for (int i = 0; i < 4; ++i)
        CHECK_EQ(v.color[i], from.cn[i]);
    CHECK_EQ(v.texcoord[0], static_cast<float>(from.tc[0]));
    CHECK_EQ(v.texcoord[1], static_cast<float>(from.tc[1]));
}

void check_cpu(const emu64::CpuVertex& v, const Out& e, const Vtx& from) {
    for (int r = 0; r < 3; ++r) {
        CHECK_EQ(v.position[r], e.p[r]);
        CHECK_EQ(v.normal[r], e.n[r]);
    }
    for (int i = 0; i < 4; ++i)
        CHECK_EQ(v.color[i], from.cn[i]);
    CHECK_EQ(v.texcoord[0], static_cast<float>(from.tc[0]));
    CHECK_EQ(v.texcoord[1], static_cast<float>(from.tc[1]));
}

// The joint model vertex index of an instance reads.
const emu64::JointMatrices& joint(const Instance& in, uint32_t index) {
    REQUIRE(index < in.indices.size());
    const emu64::MeshVertex& v = in.vertices[in.indices[index]];
    REQUIRE(v.joints[0] < in.joints.size());
    return in.joints[v.joints[0]];
}

void check_mat34(const sl_mat34& m, const float (&e)[3][4]) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            CHECK_EQ(m.m[r][c], e[r][c]);
}

bool same(const sl_emu64_draw_material& a, const sl_emu64_draw_material& b) {
    return a.material.id == b.material.id && std::memcmp(&a.params, &b.params, sizeof a.params) == 0 &&
           a.textures == b.textures && a.cull_all == b.cull_all && a.combine_path == b.combine_path &&
           a.texture_matrices == b.texture_matrices && a.normal_matrices == b.normal_matrices &&
           std::memcmp(a.texture_mtx, b.texture_mtx, sizeof a.texture_mtx) == 0;
}

sl_emu64_draw_material material(sl_emu64_materials* m, uint32_t kind) {
    sl_emu64_draw_material out{};
    REQUIRE_EQ(sl_emu64_material(m, kind, 0, &out), 1);
    return out;
}

} // namespace

TEST_CASE("kit emu64 replay: compiled vertices through their joints are what dl_G_VTX and set_position give GX") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows), m2 = n64(m2_rows);
    const Vtx ns = vertex(2, 0, 0, 8, 0, 0, 1);
    const Vtx loads[7] = {S[0], S[1], S[2], T[0], T[1], T[2], ns};
    const std::vector<Gfx> list = {
        mtx(mv_load, m1),                 // 0: mv[0] = M1, position_mtx_stack[0] = M1, model_view_mtx = N = NONSHARED's
        vtx(0, 3, loads),                 // 1: shared, moved now by M1 and N
        vtx(3, 4, loads + 3),             // 2: nonshared, kept
        tri1(0, 1, 2),                    // 3: a shared group: GX's PNMTX0, the identity
        tri1(3, 4, 5),                    // 4: a nonshared group: GX's NONSHARED, (M1, N)
        gfx(cmd(0xDA) | 0x01, addr(&m2)), // 5: G_MTX multiply, no push: mv[0] = M1 . M2
        tri1(0, 1, 6),                    // 6: entry 6 nonshared in a shared group: moved by M1 . M2 and N
        end_dl,
    };
    f.add_static(list);
    f.add_static(loads, 7);
    const Recorder r = f.run(list.data());

    REQUIRE_EQ(r.instances.size(), size_t{1});
    CHECK(r.draws.empty());
    const Instance& in = r.instances[0];
    CHECK(in.program->list == list.data());
    CHECK_EQ(in.program->models[in.model].first_op, 3u);
    CHECK_EQ(in.program->models[in.model].end_op, 7u);
    CHECK_EQ(in.joints.size(), size_t{3}); // the load's current capture, the NONSHARED capture, op 6's current one
    REQUIRE_EQ(in.indices.size(), size_t{9});
    check_model(in, 0, Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_model(in, 1, Out{{0, 28, 42}, {-8, 0, 0}}, S[1]);
    check_model(in, 2, Out{{-6, 34, 48}, {0, 0, 8}}, S[2]);
    check_model(in, 3, Out{{10, 22, 30}, {0, 8, 0}}, T[0]);
    check_model(in, 4, Out{{8, 20, 30}, {-8, 0, 0}}, T[1]);
    check_model(in, 5, Out{{10, 20, 32}, {0, 0, 8}}, T[2]);
    check_model(in, 6, Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_model(in, 7, Out{{0, 28, 42}, {-8, 0, 0}}, S[1]);
    check_model(in, 8, Out{{6, 26, 36}, {0, 8, 0}}, ns); // M1 . M2 . (2, 0, 0)
    CHECK_EQ(f.replay.counts().low_addresses, 0u);
}

TEST_CASE("kit emu64 replay: G_POPMTX leaves NONSHARED and model_view_mtx stale, and a vertex under two matrices") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows), m3 = n64(m3_rows);
    const Vtx loads[6] = {S[0], S[1], S[2], T[0], T[1], T[2]};
    const std::vector<Gfx> list = {
        mtx(mv_load, m1),     // 0: mv[0] = M1, position_mtx_stack[0] = M1
        mtx(mv_mul_push, m3), // 1: top 1, mv[1] = M1 . M3; model_view_mtx = N2 = NONSHARED's normal matrix
        pop_mtx(1),           // 2: top 0; model_view_mtx stays N2, NONSHARED stays (M1 . M3, N2)
        vtx(0, 3, loads),     // 3: shared: M1, and N2 for normals
        vtx(3, 3, loads + 3), // 4
        tri1(0, 1, 2),        // 5
        tri1(3, 4, 5),        // 6: a nonshared group: (M1 . M3, N2)
        tri1(0, 1, 3),        // 7: entry 3 again, in a shared group: moved by M1 and N2
        end_dl,
    };
    f.add_static(list);
    f.add_static(loads, 6);
    const Recorder r = f.run(list.data());

    REQUIRE_EQ(r.instances.size(), size_t{1});
    const Instance& in = r.instances[0];
    CHECK_EQ(in.joints.size(), size_t{2}); // the current capture of span 3, and NONSHARED's
    REQUIRE_EQ(in.indices.size(), size_t{9});
    check_model(in, 0, Out{{6, 22, 36}, {-8, 0, 0}}, S[0]);
    check_model(in, 1, Out{{0, 28, 42}, {0, -8, 0}}, S[1]);
    check_model(in, 2, Out{{-6, 34, 48}, {0, 0, 8}}, S[2]);
    check_model(in, 3, Out{{4, 22, 36}, {-8, 0, 0}}, T[0]); // M1 . M3 . (1, 0, 0)
    check_model(in, 4, Out{{6, 20, 36}, {0, -8, 0}}, T[1]);
    check_model(in, 5, Out{{6, 22, 38}, {0, 0, 8}}, T[2]);
    check_model(in, 6, Out{{6, 22, 36}, {-8, 0, 0}}, S[0]);
    check_model(in, 7, Out{{0, 28, 42}, {0, -8, 0}}, S[1]);
    check_model(in, 8, Out{{10, 22, 30}, {-8, 0, 0}}, T[0]); // the same entry under M1
    CHECK_EQ(f.replay.counts().pops_below, 0u);

    // A current capture's address is the G_MTX that set its level: op 0's after the pop; NONSHARED's is the last
    // G_MTX's, op 1's.
    CHECK_EQ(joint(in, 0).address, addr(&m1));
    CHECK_EQ(joint(in, 3).address, addr(&m3));
    CHECK_EQ(joint(in, 8).address, addr(&m1));
}

TEST_CASE("kit emu64 replay: section materials are the materials object's for the same commands one by one") {
    Fixture f;
    const Vtx loads[4] = {S[0], S[1], S[2], vertex(3, 3, 3, 0, 8, 0)};
    const std::vector<Gfx> a = {
        vtx(0, 4, loads),
        gfx(cmd(0xFA) | 0x80, 0x11223344), // G_SETPRIMCOLOR, LOD fraction 0x80
        tri1(0, 1, 2),                     // section 0
        gfx(cmd(0xFB), 0x55667788),        // G_SETENVCOLOR
        quad(0, 1, 2, 3),                  // no dirty_check: section 0, as GX was left
        tri1(0, 2, 3),                     // section 1
        gfx(cmd(0xF9), 0x99AABBCC),        // G_SETBLENDCOLOR
        tri1(1, 2, 3),                     // section 2
        end_dl,
    };
    const std::vector<Gfx> b = {
        vtx(0, 4, loads),
        fill_rect,        // a rectangle's material, GX's last
        quad(0, 1, 2, 3), // a model's first draw, a G_QUAD: section 0, the rectangle's material
        tri1(0, 1, 2),    // the first dirty_check: section 1
        end_dl,
    };
    f.add_static(a);
    f.add_static(b);
    f.add_static(loads, 4);

    const Recorder ra = f.run(a.data());
    sl_emu64_materials_reset(f.materials);
    sl_emu64_textures_reset(f.textures);
    sl_emu64_set_prim_color(f.materials, 0x11223344, 0x80);
    const sl_emu64_draw_material a0 = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    sl_emu64_set_env_color(f.materials, 0x55667788);
    const sl_emu64_draw_material a1 = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    sl_emu64_set_blend_color(f.materials, 0x99AABBCC);
    const sl_emu64_draw_material a2 = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    REQUIRE_EQ(ra.instances.size(), size_t{1});
    const Instance& ia = ra.instances[0];
    REQUIRE_EQ(ia.sections.size(), size_t{3});
    const emu64::Model& ma = ia.program->models[ia.model];
    CHECK_EQ(ma.sections[0].count, 9u); // the triangle and the quad
    CHECK(same(ia.sections[0], a0));
    CHECK(same(ia.sections[1], a1));
    CHECK(same(ia.sections[2], a2));
    CHECK(std::memcmp(&a0.params, &a1.params, sizeof a0.params) != 0); // the environment color reached section 1

    const Recorder rb = f.run(b.data());
    sl_emu64_materials_reset(f.materials);
    sl_emu64_textures_reset(f.textures);
    const sl_emu64_draw_material b0 = material(f.materials, SL_EMU64_DRAW_FILL_RECTANGLE);
    const sl_emu64_draw_material b1 = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    REQUIRE_EQ(rb.rects.size(), size_t{1});
    CHECK(same(rb.rects[0].material, b0));
    CHECK(rb.rects[0].commands == b.data() + 1);
    CHECK_EQ(rb.rects[0].count, 1u);
    REQUIRE_EQ(rb.instances.size(), size_t{1});
    REQUIRE_EQ(rb.instances[0].sections.size(), size_t{2});
    CHECK(same(rb.instances[0].sections[0], b0));
    CHECK(same(rb.instances[0].sections[1], b1));
    CHECK(rb.events == std::vector<char>({'r', 'i'}));
}

TEST_CASE("kit emu64 replay: each CPU draw is set_position's, a vertex moved again included") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows);
    const Vtx u[3] = {T[0], T[1], T[2]};
    const Vtx loads[5] = {S[0], S[1], S[2], T[0], T[1]};
    const std::vector<Gfx> list = {
        mtx(mv_load, m1), // 0
        vtx(0, 5, loads), // 1: entries 0 to 2 shared, 3 and 4 nonshared
        tri1(0, 1, 3),    // 2: compiled; entry 3 moves by M1 and N
        tri1(0, 3, 1),    // 3: CPU: entry 3 moves again
        tri1(0, 4, 4),    // 4: CPU: entry 4 twice in one draw, moved at each
        vtx(5, 3, u),     // 5: nonshared, outside G_TEXTURE_GEN
        texgen_on,        // 6
        tri1(5, 6, 7),    // 7: CPU: a nonshared group under G_TEXTURE_GEN: normals by N, then NONSHARED's N
        end_dl,
    };
    f.add_static(list);
    f.add_static(loads, 5);
    f.add_static(u, 3);
    const Recorder r = f.run(list.data());

    CHECK(r.events == std::vector<char>({'i', 'c', 'c', 'c'}));
    REQUIRE_EQ(r.draws.size(), size_t{3});
    REQUIRE_EQ(r.instances.size(), size_t{1});
    check_model(r.instances[0], 2, Out{{10, 22, 30}, {0, 8, 0}}, T[0]);

    const std::vector<emu64::CpuVertex>& d0 = r.draws[0].vertices;
    REQUIRE_EQ(d0.size(), size_t{3});
    check_cpu(d0[0], Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_cpu(d0[1], Out{{-34, 40, 90}, {-8, 0, 0}}, T[0]); // M1 . (10, 22, 30), N . (0, 8, 0)
    check_cpu(d0[2], Out{{0, 28, 42}, {-8, 0, 0}}, S[1]);

    const std::vector<emu64::CpuVertex>& d1 = r.draws[1].vertices;
    REQUIRE_EQ(d1.size(), size_t{3});
    check_cpu(d1[0], Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_cpu(d1[1], Out{{8, 20, 30}, {-8, 0, 0}}, T[1]);   // M1 . (0, 1, 0)
    check_cpu(d1[2], Out{{-30, 36, 90}, {0, -8, 0}}, T[1]); // M1 . (8, 20, 30)

    const std::vector<emu64::CpuVertex>& d2 = r.draws[2].vertices;
    REQUIRE_EQ(d2.size(), size_t{3});
    check_cpu(d2[0], Out{{10, 22, 30}, {-8, 0, 0}}, T[0]); // NONSHARED's M1; N . N . (8, 0, 0)
    check_cpu(d2[1], Out{{8, 20, 30}, {0, -8, 0}}, T[1]);
    check_cpu(d2[2], Out{{10, 20, 32}, {0, 0, 8}}, T[2]);
}

TEST_CASE("kit emu64 replay: a transient list's draws are CPU draws, and a G_QUAD's material is the last given") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows);
    // Not static: the list compiles at each find, its G_VTX are holes and its draws CPU draws.
    const std::vector<Gfx> list = {
        mtx(mv_load, m1),
        vtx(0, 3, S),               // 1: holes, shared: moved by M1 and N
        vtx(3, 3, T),               // 2: holes, nonshared
        tri1(0, 1, 2),              // 3: GX's identity
        tri1(3, 4, 5),              // 4: GX's NONSHARED, (M1, N)
        gfx(cmd(0xFA), 0x11223344), // 5
        quad(0, 1, 2, 0),           // 6: no dirty_check: op 4's material
        tri1(0, 1, 2),              // 7: dirty_check: the primitive color's
        end_dl,
    };
    const Recorder r = f.run(list.data());

    CHECK(r.instances.empty());
    REQUIRE_EQ(r.draws.size(), size_t{4});
    const std::vector<emu64::CpuVertex>& d0 = r.draws[0].vertices;
    REQUIRE_EQ(d0.size(), size_t{3});
    check_cpu(d0[0], Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_cpu(d0[1], Out{{0, 28, 42}, {-8, 0, 0}}, S[1]);
    check_cpu(d0[2], Out{{-6, 34, 48}, {0, 0, 8}}, S[2]);
    const std::vector<emu64::CpuVertex>& d1 = r.draws[1].vertices;
    REQUIRE_EQ(d1.size(), size_t{3});
    check_cpu(d1[0], Out{{10, 22, 30}, {0, 8, 0}}, T[0]);
    check_cpu(d1[1], Out{{8, 20, 30}, {-8, 0, 0}}, T[1]);
    check_cpu(d1[2], Out{{10, 20, 32}, {0, 0, 8}}, T[2]);
    const std::vector<emu64::CpuVertex>& d2 = r.draws[2].vertices;
    REQUIRE_EQ(d2.size(), size_t{6}); // (0, 1, 2) and (0, 2, 0)
    check_cpu(d2[0], Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    check_cpu(d2[2], Out{{-6, 34, 48}, {0, 0, 8}}, S[2]);
    check_cpu(d2[4], Out{{-6, 34, 48}, {0, 0, 8}}, S[2]);
    check_cpu(d2[5], Out{{6, 22, 36}, {0, 8, 0}}, S[0]);
    CHECK(same(r.draws[2].material, r.draws[1].material));
    CHECK(std::memcmp(&r.draws[3].material.params, &r.draws[1].material.params, sizeof(sl_combiner_params)) != 0);
    CHECK_EQ(f.cache.size(), size_t{0}); // a transient program is not kept by its key
}

TEST_CASE("kit emu64 replay: calls, returns under the callee's G_TEXTURE_GEN, jumps, G_BRANCH_Z and segments") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows);
    const Vtx w[4] = {vertex(1, 2, 3, 64, 0, 0), vertex(4, 5, 6, 0, 32, 0), vertex(7, 8, 9, 0, 0, 16),
                      vertex(1, 1, 1, -64, 0, 0)};
    const std::vector<Gfx> callee = {texgen_on, end_dl};
    const std::vector<Gfx> h = {
        vtx_at(0, 3, 0x07000010), // seg2k0: segment 7 + 0x10, w[1] to w[3]: a hole, read under G_TEXTURE_GEN
        tri1(0, 1, 2),            // a CPU draw
        end_dl,                   // at level 0: the task ends
    };
    const std::vector<Gfx> g = {gfx(cmd(0xE1), addr(h.data())), gfx(cmd(0x04))}; // G_RDPHALF_1, G_BRANCH_Z
    const std::vector<Gfx> list = {
        mtx(mv_load, m1),     segment(6, addr(callee.data())), segment(7, addr(w)),
        call(0x06000000), // 3: pushes list + 4; the callee sets G_TEXTURE_GEN and returns
        vtx(0, 3, w),     // 4: a program of its own, compiled under G_TEXTURE_GEN: normals normalized, all shared
        tri1(0, 1, 2),    // 5
        jump(addr(g.data())),
    };
    f.add_static(list);
    f.add_static(callee);
    f.add_static(g);
    f.add_static(h);
    f.add_static(w, 4);
    const Recorder r = f.run(list.data());

    CHECK(r.events == std::vector<char>({'i', 'c'}));
    REQUIRE_EQ(r.instances.size(), size_t{1});
    const Instance& in = r.instances[0];
    CHECK(in.program->list == list.data() + 4);
    CHECK(in.program->texture_gen);
    REQUIRE_EQ(in.indices.size(), size_t{3});
    check_model(in, 0, Out{{6, 22, 36}, {0, 1, 0}}, w[0]);
    check_model(in, 1, Out{{0, 28, 42}, {-1, 0, 0}}, w[1]);
    check_model(in, 2, Out{{-6, 34, 48}, {0, 0, 1}}, w[2]);
    REQUIRE_EQ(r.draws.size(), size_t{1});
    const std::vector<emu64::CpuVertex>& d = r.draws[0].vertices;
    REQUIRE_EQ(d.size(), size_t{3});
    check_cpu(d[0], Out{{0, 28, 42}, {-1, 0, 0}}, w[1]);
    check_cpu(d[1], Out{{-6, 34, 48}, {0, 0, 1}}, w[2]);
    check_cpu(d[2], Out{{8, 22, 32}, {0, -1, 0}}, w[3]);
    // The list, the callee, the list from op 4 under G_TEXTURE_GEN, g and h.
    CHECK_EQ(f.cache.compiled(), 5u);
    CHECK_EQ(f.replay.counts().low_addresses, 0u);
    CHECK_EQ(f.replay.counts().list_overflows, 0u);
}

TEST_CASE("kit emu64 replay: G_CULLDL culls and does not, at the bottom and nested, with flags kept on entries") {
    Fixture f;
    // Orthographic: (*mtx)[1][3]'s u16, element 15's integer part, is 1. near = (0 + 1) / 1 = 1, far = (0 - 1) / 1 =
    // -1, so m22 = 1 / 2 and m23 = -1 / 2: x' = x + m03, y' = y, z' = z / 2 - 1 / 2.
    const float p0_rows[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    const float p1_rows[4][4] = {{1, 0, 0, -5}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    const N64Mtx p0 = n64(p0_rows), p1 = n64(p1_rows);
    const Vtx cv[3] = {vertex(5, 0, 0, 0, 0, 0), vertex(-5, 0, 0, 0, 0, 0), vertex(5, 0, 0, 0, 0, 0)};
    const std::vector<Gfx> k = {cull_dl(0, 0), fill_rect, end_dl};
    const std::vector<Gfx> k1 = {cull_dl(2, 2), fill_rect, end_dl};
    const std::vector<Gfx> list = {
        mtx(proj_load, p0),    // 0
        vtx(0, 3, cv),         // 1
        cull_dl(0, 1),         // 2: entry 0 x' 5 (0x200), entry 1 x' -5 (0x100): 0x3F00 & 0x200 & 0x100 = 0
        fill_rect,             // 3: drawn
        call(addr(k.data())),  // 4: entry 0, 0x200: culled at level 1, returns
        fill_rect,             // 5: drawn
        mtx(proj_load, p1),    // 6: x' = x - 5
        call(addr(k.data())),  // 7: entry 0 now at x' 0, but keeps 0x200: culled again, returns
        fill_rect,             // 8: drawn
        call(addr(k1.data())), // 9: entry 2 at x' 0: not culled; k1's rectangle drawn
        fill_rect,             // 10: drawn
        cull_dl(0, 0),         // 11: entry 0's 0x200 kept: culled at the bottom, the task ends
        fill_rect,             // 12
        end_dl,
    };
    f.add_static(list);
    f.add_static(k);
    f.add_static(k1);
    const Recorder r = f.run(list.data());

    REQUIRE_EQ(r.rects.size(), size_t{5});
    CHECK(r.rects[0].commands == list.data() + 3);
    CHECK(r.rects[1].commands == list.data() + 5);
    CHECK(r.rects[2].commands == list.data() + 8);
    CHECK(r.rects[3].commands == k1.data() + 1);
    CHECK(r.rects[4].commands == list.data() + 10);
    CHECK_EQ(r.views.size(), size_t{2});

    const sl_emu64_projection p = f.replay.projection();
    const float expect[4][4] = {{1, 0, 0, -5}, {0, 1, 0, 0}, {0, 0, 0.5f, -0.5f}, {0, 0, 0, 0}};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            CHECK_EQ(p.mtx[i][j], expect[i][j]);
    CHECK_EQ(p.nearz, 1.0f);
    CHECK_EQ(p.farz, -1.0f);
    CHECK_EQ(p.type, uint8_t{1});
}

TEST_CASE("kit emu64 replay: a list stack overflow, a pop below 0, an abort and the bound are counted") {
    Fixture f;
    // chain[k] calls chain[k + 1], then draws and ends. The calls from chain[0] to chain[17] push; chain[18]'s, at
    // level 18, jumps without one, so chain[19]'s end returns to chain[17]'s rectangle, and chain[18]'s is not drawn.
    Gfx chain[20][3];
    for (int k = 0; k < 19; ++k) {
        chain[k][0] = call(addr(chain[k + 1]));
        chain[k][1] = fill_rect;
        chain[k][2] = end_dl;
    }
    chain[19][0] = fill_rect;
    chain[19][1] = end_dl;
    chain[19][2] = end_dl;
    f.add_static(&chain[0][0], 60);
    const Recorder rc = f.run(chain[0]);
    CHECK_EQ(f.replay.counts().list_overflows, 1u);
    REQUIRE_EQ(rc.rects.size(), size_t{19});
    CHECK(rc.rects[0].commands == &chain[19][0]);
    for (int i = 1; i < 19; ++i)
        CHECK(rc.rects[static_cast<size_t>(i)].commands == &chain[18 - i][1]);

    // A pop below 0 stops at 0: the load is under position_mtx_stack[0], M1, and the stale N2.
    const N64Mtx m1 = n64(m1_rows), m3 = n64(m3_rows);
    const std::vector<Gfx> pop = {mtx(mv_load, m1), mtx(mv_mul_push, m3), pop_mtx(5),
                                  vtx(0, 3, S),     tri1(0, 1, 2),        end_dl};
    f.add_static(pop);
    f.add_static(S, 3);
    const Recorder rp = f.run(pop.data());
    CHECK_EQ(f.replay.counts().pops_below, 1u);
    REQUIRE_EQ(rp.instances.size(), size_t{1});
    check_model(rp.instances[0], 0, Out{{6, 22, 36}, {-8, 0, 0}}, S[0]);
    check_model(rp.instances[0], 1, Out{{0, 28, 42}, {0, -8, 0}}, S[1]);

    // A byte outside dl_func_tbl, 0x20 - 0xCE = 0x52 >= 64, ends the task.
    const std::vector<Gfx> abort = {fill_rect, gfx(cmd(0x20)), fill_rect, end_dl};
    f.add_static(abort);
    const Recorder ra = f.run(abort.data());
    CHECK_EQ(f.replay.counts().aborts, 1u);
    CHECK_EQ(ra.rects.size(), size_t{1});

    // A list that jumps to itself runs until the bound.
    std::vector<Gfx> loop = {gfx(0)};
    loop[0] = jump(addr(loop.data()));
    f.add_static(loop);
    const Recorder rl = f.run(loop.data());
    CHECK_EQ(f.replay.counts().bounds, 1u);
    CHECK_EQ(f.replay.counts().aborts, 0u);
    CHECK(rl.events.empty());
}

TEST_CASE("kit emu64 replay: GX lists reach the visitor, through segments and below 0x03000000") {
    Fixture f;
    const uint8_t blob[0x40] = {};
    const std::vector<Gfx> list = {
        segment(5, addr(blob)),
        gx_list(addr(blob), 0x40),
        gx_list(0x05000020, 0x80), // segment 5 + 0x20
        gx_list(0x100, 0x10),      // below 0x03000000: as it is, counted
        end_dl,
    };
    f.add_static(list);
    const Recorder r = f.run(list.data());
    REQUIRE_EQ(r.lists.size(), size_t{3});
    CHECK(r.lists[0].address == blob);
    CHECK_EQ(r.lists[0].length, 0x40u);
    CHECK(r.lists[1].address == blob + 0x20);
    CHECK_EQ(r.lists[1].length, 0x80u);
    CHECK_EQ(addr(r.lists[2].address), uintptr_t{0x100});
    CHECK_EQ(r.lists[2].length, 0x10u);
    CHECK_EQ(f.replay.counts().gx_lists, 3u);
    CHECK_EQ(f.replay.counts().low_addresses, 1u);
}

TEST_CASE("kit emu64 replay: the view changes at a projection G_MTX, G_MV_VIEWPORT and G_SETSCISSOR") {
    Fixture f;
    // Perspective: element 15's integer part is 0. m22 = -3 and m23 = -4: near = -4 * ((-2 / -4) - 1) / 2 = 1,
    // far = 1 * ((-4 / -2) + 1) = 3, so m22 = 1 / (1 - 3) = -1/2 and m23 = 3 / (1 - 3) = -3/2.
    const float pp_rows[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -3, -4}, {0, 0, -1, 0}};
    const float pm_rows[4][4] = {{1, 0, 0, 5}, {0, 1, 0, 6}, {0, 0, 1, 7}, {0, 0, 0, 1}};
    const N64Mtx pp = n64(pp_rows), pm = n64(pm_rows), m1 = n64(m1_rows);
    const Vp vp = {{600, 400, 1023, 0}, {640, 480, 1023, 0}};
    const std::vector<Gfx> list = {
        mtx(proj_mul, pm),                                         // position_mtx = Pm
        mtx(mv_load, m1),                                          // not the view
        mtx(proj_load, pp),                                        // the projection; position_mtx = the identity
        gfx(cmd(0xDC) | 8, addr(&vp)),                             // G_MOVEMEM G_MV_VIEWPORT
        gfx(cmd(0xED) | 10 << 14 | 20 << 2, 300 << 14 | 200 << 2), // G_SETSCISSOR (10, 20) to (300, 200)
        end_dl,
    };
    f.add_static(list);
    const Recorder r = f.run(list.data());
    REQUIRE_EQ(r.views.size(), size_t{4});

    // emu64_init's projection: PSMTXIdentity's three rows, row 3 zero, near and far 0, GX_PERSPECTIVE.
    const float reset[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 0}};
    const float projection[4][4] = {{2, 0, 0, 0}, {0, 2, 0, 0}, {0, 0, -0.5f, -1.5f}, {0, 0, 0, 0}};
    const float identity[3][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float pm34[3][4] = {{1, 0, 0, 5}, {0, 1, 0, 6}, {0, 0, 1, 7}};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            CHECK_EQ(r.views[0].projection.mtx[i][j], reset[i][j]);
            CHECK_EQ(r.views[1].projection.mtx[i][j], projection[i][j]);
        }
    }
    CHECK_EQ(r.views[0].projection.nearz, 0.0f);
    CHECK_EQ(r.views[1].projection.nearz, 1.0f);
    CHECK_EQ(r.views[1].projection.farz, 3.0f);
    CHECK_EQ(r.views[1].projection.type, uint8_t{0});
    check_mat34(r.views[0].position, pm34);
    check_mat34(r.views[1].position, identity);

    // emu64_init2's viewport and scissor until their commands.
    CHECK_EQ(r.views[1].viewport.width, 640.0f);
    CHECK_EQ(r.views[1].viewport.farz, 1.0f);
    CHECK_EQ(r.views[2].scissor.width, 640u);
    const emu64::Viewport& v = r.views[2].viewport;
    CHECK_EQ(v.left, 20.0f); // (640 - 600) / 2
    CHECK_EQ(v.top, 40.0f);
    CHECK_EQ(v.width, 300.0f);
    CHECK_EQ(v.height, 200.0f);
    CHECK_EQ(v.nearz, 0.0f); // (1023 - 1023) * 2 / 1023
    CHECK_EQ(v.farz, 2.0f);  // 1023 * 2 / 1023
    const emu64::Scissor& s = r.views[3].scissor;
    CHECK_EQ(s.left, 10u);
    CHECK_EQ(s.top, 20u);
    CHECK_EQ(s.width, 300u);
    CHECK_EQ(s.height, 200u);
    CHECK_EQ(r.views[3].viewport.left, 20.0f);
}

TEST_CASE("kit emu64 replay: owner markers reach the visitor in order and end models; addresses after a reset") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows);
    const std::vector<Gfx> list = {
        vtx(0, 3, S),  // 0: no G_MTX since the reset: address 0
        tri1(0, 1, 2), // 1
        owner(0x1234), // 2: ends the model
        mtx(mv_load, m1),
        vtx(0, 3, S),                      // 4: the load's capture: op 3's G_MTX
        tri1(0, 1, 2),                     // 5
        owner(0),                          // 6: a close, which ends the model too
        tri1(0, 1, 2),                     // 7
        gfx(cmd(0x00) | 0x52 << 16, 0x99), // 8: another tag: nothing
        end_dl,
    };
    f.add_static(list);
    f.add_static(S, 3);
    const Recorder r = f.run(list.data());
    CHECK_EQ(std::string(r.events.begin(), r.events.end()), std::string("ioioi"));
    REQUIRE_EQ(r.owners.size(), size_t{2});
    CHECK_EQ(r.owners[0], uint64_t{0x1234});
    CHECK_EQ(r.owners[1], uint64_t{0});
    REQUIRE_EQ(r.instances.size(), size_t{3});
    CHECK_EQ(joint(r.instances[0], 0).address, uintptr_t{0});
    CHECK_EQ(joint(r.instances[1], 0).address, addr(&m1));
    CHECK_EQ(joint(r.instances[2], 0).address, addr(&m1));
}

TEST_CASE("kit emu64 replay: part markers reach the visitor with their w1 and end models") {
    Fixture f;
    const std::vector<Gfx> list = {
        vtx(0, 3, S),             // 0
        tri1(0, 1, 2),            // 1
        part(3),                  // 2: ends the model
        tri1(0, 1, 2),            // 3
        part(0),                  // 4: part 0, not a close
        tri1(0, 1, 2),            // 5
        part(uintptr_t{1} << 24), // 6: out of range, but still a part marker
        end_dl,
    };
    f.add_static(list);
    f.add_static(S, 3);
    const Recorder r = f.run(list.data());
    CHECK_EQ(std::string(r.events.begin(), r.events.end()), std::string("ipipip"));
    CHECK((r.parts == std::vector<uint32_t>{3, 0, 1u << 24}));
    CHECK(r.owners.empty());
    // A w1 past 2^32 - 1 reaches it as 2^32 - 1, so it stays out of range.
    if constexpr (sizeof(uintptr_t) > 4) {
        const std::vector<Gfx> wide = {part(static_cast<uintptr_t>(uint64_t{1} << 32)), end_dl};
        f.add_static(wide);
        const Recorder w = f.run(wide.data());
        REQUIRE_EQ(w.parts.size(), size_t{1});
        CHECK_EQ(w.parts[0], UINT32_MAX);
    }
}

// G_SETCOMBINE's words for two modes, as gbi.h's gsDPSetCombineLERP lays them out. modulate: (TEXEL0 - 0) * SHADE + 0,
// alpha the same, then COMBINED; replace_combine_to_tev rewrites it into modulate_tev, color (ZERO, TEXC, RASC, ZERO)
// and alpha (ZERO, TEXA, RASA, ZERO), its second cycle passing PREV on. split: (TEXEL0 - PRIMITIVE) * SHADE +
// ENVIRONMENT, alpha SHADE, whose b is neither zero nor d, so it is left as G_SETCOMBINE_NOTEV.
namespace {

const Gfx modulate = gfx(0xFC1219FFu, 0xFFFFFE38u);
const Gfx modulate_tev = gfx(0xD0F2FFF8u, 0xF8AFFFF0u);
const Gfx split = gfx(0xFC127FFFu, 0x3FFEF838u);

// The material of a triangle after emu64_init and one combine mode.
sl_emu64_draw_material combined(sl_emu64_materials* m, sl_emu64_textures* t, const Gfx& mode) {
    sl_emu64_materials_reset(m);
    sl_emu64_textures_reset(t);
    sl_emu64_set_combine(m, mode.w0, static_cast<uint32_t>(mode.w1));
    return material(m, SL_EMU64_DRAW_TRIANGLES);
}

} // namespace

TEST_CASE("kit emu64 replay: a static G_SETCOMBINE runs as emu64's rewrite of it once it has run, by its address") {
    Fixture f;
    const Vtx loads[3] = {S[0], S[1], S[2]};
    const std::vector<Gfx> list = {
        vtx(0, 3, loads),
        modulate,      // 1
        tri1(0, 1, 2), // section 0
        split,         // 3
        tri1(0, 1, 2), // section 1
        end_dl,
    };
    f.add_static(list);
    f.add_static(loads, 3);
    const sl_emu64_draw_material plain = combined(f.materials, f.textures, modulate);
    const sl_emu64_draw_material tev = combined(f.materials, f.textures, modulate_tev);
    const sl_emu64_draw_material other = combined(f.materials, f.textures, split);
    CHECK(plain.combine_path != SL_EMU64_COMBINE_TEV);
    CHECK_EQ(tev.combine_path, SL_EMU64_COMBINE_TEV);
    CHECK(other.combine_path != SL_EMU64_COMBINE_TEV);
    const auto sections = [](const Recorder& r) {
        REQUIRE_EQ(r.instances.size(), size_t{1});
        REQUIRE_EQ(r.instances[0].sections.size(), size_t{2});
        return r.instances[0].sections;
    };
    const auto one = [](const Recorder& r) {
        REQUIRE_EQ(r.instances.size(), size_t{1});
        REQUIRE_EQ(r.instances[0].sections.size(), size_t{1});
        return r.instances[0].sections[0];
    };

    // The first task runs both as they are and remembers them; emu64_init's resets before the second keep that, and
    // the second runs modulate as its rewrite and split, which replace_combine_to_tev leaves, as it is.
    std::vector<sl_emu64_draw_material> s = sections(f.run(list.data()));
    CHECK(same(s[0], plain));
    CHECK(same(s[1], other));
    CHECK_EQ(f.cache.remembered_count(), size_t{2});
    for (int task = 0; task < 2; ++task) {
        s = sections(f.run(list.data()));
        CHECK(same(s[0], tev));
        CHECK(same(s[1], other));
    }
    CHECK_EQ(f.cache.compiled(), 1u);
    CHECK(list[1].w0 == modulate.w0 && list[1].w1 == modulate.w1); // the list is not written

    // A write over memory its program read but that holds neither command forgets neither; one over modulate forgets
    // it alone, and it runs as it is once more.
    f.cache.mark_written(addr(&list[2]), addr(&list[3]));
    CHECK_EQ(f.cache.remembered_count(), size_t{2});
    f.cache.mark_written(addr(&list[1]), addr(&list[2]));
    CHECK_EQ(f.cache.remembered_count(), size_t{1});
    s = sections(f.run(list.data()));
    CHECK(same(s[0], plain));
    CHECK_EQ(f.cache.recompiled(), 1u); // its program, dropped by the first write
    s = sections(f.run(list.data()));
    CHECK(same(s[0], tev));

    // A changed hash forgets the commands in what its program read.
    Vtx moved[3] = {S[0], S[1], S[2]};
    const std::vector<Gfx> moving = {vtx(0, 3, moved), modulate, tri1(0, 1, 2), end_dl};
    f.add_static(moving);
    f.add_static(moved, 3);
    CHECK(same(one(f.run(moving.data())), plain));
    CHECK(same(one(f.run(moving.data())), tev));
    moved[0].ob[0] = 100;
    f.cache.rehash();
    CHECK(same(one(f.run(moving.data())), plain));
    CHECK_EQ(f.cache.changed(), 1u);
    CHECK(same(one(f.run(moving.data())), tev));
}

TEST_CASE("kit emu64 replay: a command run by one program runs as its rewrite in another over the same list") {
    Fixture f;
    const Vtx loads[3] = {S[0], S[1], S[2]};
    const std::vector<Gfx> list = {vtx(0, 3, loads), modulate, tri1(0, 1, 2), end_dl};
    // The same list called under G_TEXTURE_GEN: the cache's second program for it.
    const std::vector<Gfx> texgen_call = {texgen_on, call(addr(list.data())), end_dl};
    f.add_static(list);
    f.add_static(texgen_call);
    f.add_static(loads, 3);

    const Recorder first = f.run(texgen_call.data());
    REQUIRE_EQ(first.instances.size(), size_t{1});
    REQUIRE_EQ(first.instances[0].sections.size(), size_t{1});
    CHECK(first.instances[0].program->texture_gen);
    CHECK(first.instances[0].sections[0].combine_path != SL_EMU64_COMBINE_TEV);

    const Recorder second = f.run(list.data());
    REQUIRE_EQ(second.instances.size(), size_t{1});
    CHECK(!second.instances[0].program->texture_gen);
    REQUIRE_EQ(second.instances[0].sections.size(), size_t{1});
    CHECK(same(second.instances[0].sections[0], combined(f.materials, f.textures, modulate_tev)));
    // texgen_call's two, before and after the call, and the list's under G_TEXTURE_GEN and not.
    CHECK_EQ(f.cache.size(), size_t{4});
    CHECK_EQ(f.cache.remembered_count(), size_t{1});
}

TEST_CASE("kit emu64 replay: a transient list's G_SETCOMBINE runs as it is each time") {
    Fixture f;
    // Not static: emu64 writes its rewrite over it, but the game writes the list again before it runs again.
    const std::vector<Gfx> list = {vtx(0, 3, S), modulate, tri1(0, 1, 2), end_dl};
    const sl_emu64_draw_material plain = combined(f.materials, f.textures, modulate);
    for (int task = 0; task < 2; ++task) {
        const Recorder r = f.run(list.data());
        REQUIRE_EQ(r.draws.size(), size_t{1});
        CHECK(same(r.draws[0].material, plain));
    }
    CHECK_EQ(f.cache.remembered_count(), size_t{0});
}

TEST_CASE("kit emu64 replay: a kept transient list found again with another color draws that color") {
    Fixture f;
    // Not static: the next task finds the program kept, as the compile did not read G_SETPRIMCOLOR's second word,
    // and its replay reads the color from the list.
    std::vector<Gfx> list = {vtx(0, 3, S), gfx(cmd(0xFA), 0x11223344), tri1(0, 1, 2), end_dl};
    const Recorder first = f.run(list.data());
    list[1].w1 = 0x55667788;
    const Recorder second = f.run(list.data());
    CHECK_EQ(f.cache.compiled(), 1u);
    CHECK_EQ(f.cache.transients(), 2u);

    sl_emu64_materials_reset(f.materials);
    sl_emu64_textures_reset(f.textures);
    sl_emu64_set_prim_color(f.materials, 0x11223344, 0);
    const sl_emu64_draw_material was = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    sl_emu64_set_prim_color(f.materials, 0x55667788, 0);
    const sl_emu64_draw_material now = material(f.materials, SL_EMU64_DRAW_TRIANGLES);
    CHECK(std::memcmp(&was.params, &now.params, sizeof was.params) != 0);
    REQUIRE_EQ(first.draws.size(), size_t{1});
    REQUIRE_EQ(second.draws.size(), size_t{1});
    CHECK(same(first.draws[0].material, was));
    CHECK(same(second.draws[0].material, now));
}

TEST_CASE("kit emu64 replay: an instance after a bigger one gives its own joints and sections, as it does alone") {
    Fixture f;
    const N64Mtx m1 = n64(m1_rows), m2 = n64(m2_rows), m3 = n64(m3_rows);
    const Vtx loads[6] = {S[0], S[1], S[2], T[0], T[1], T[2]};
    const Gfx prim = gfx(cmd(0xFA), 0x11223344), env = gfx(cmd(0xFB), 0x55667788), blend = gfx(cmd(0xF9), 0x99AABBCC);
    // Big: two joints, the current capture of span 3 and NONSHARED's, and three sections. Small: one of each. Each
    // loads its matrices and sets every color before its first draw, so neither takes the other's state.
    const std::vector<Gfx> big = {
        mtx(mv_load, m1),
        mtx(mv_mul_push, m3),
        pop_mtx(1),
        vtx(0, 3, loads),
        vtx(3, 3, loads + 3),
        prim,
        env,
        blend,
        tri1(0, 1, 2),              // section 0, the current capture
        gfx(cmd(0xFB), 0x01020304), // G_SETENVCOLOR
        tri1(3, 4, 5),              // section 1, NONSHARED's
        gfx(cmd(0xF9), 0x05060708), // G_SETBLENDCOLOR
        tri1(0, 1, 2),              // section 2
        end_dl,
    };
    const std::vector<Gfx> small = {mtx(mv_load, m2), vtx(0, 3, loads), prim, env, blend, tri1(0, 1, 2), end_dl};
    const std::vector<Gfx> mixed = {call(addr(big.data())), call(addr(small.data())), call(addr(big.data())), end_dl};
    f.add_static(big);
    f.add_static(small);
    f.add_static(mixed);
    f.add_static(loads, 6);

    const auto same_instance = [](const Instance& a, const Instance& b) {
        if (a.joints.size() != b.joints.size() || a.sections.size() != b.sections.size())
            return false;
        for (size_t j = 0; j < a.joints.size(); ++j)
            if (std::memcmp(&a.joints[j].position, &b.joints[j].position, sizeof(sl_mat34)) != 0 ||
                std::memcmp(&a.joints[j].normal, &b.joints[j].normal, sizeof(sl_mat34)) != 0 ||
                a.joints[j].address != b.joints[j].address)
                return false;
        for (size_t s = 0; s < a.sections.size(); ++s)
            if (!same(a.sections[s], b.sections[s]))
                return false;
        return true;
    };

    // Small on a fresh replay, then big, then small after it, its scratch left bigger; then all three in one task.
    const Recorder small_first = f.run(small.data());
    const Recorder big_alone = f.run(big.data());
    const Recorder small_after = f.run(small.data());
    const Recorder all = f.run(mixed.data());
    REQUIRE_EQ(small_first.instances.size(), size_t{1});
    REQUIRE_EQ(big_alone.instances.size(), size_t{1});
    REQUIRE_EQ(small_after.instances.size(), size_t{1});
    REQUIRE_EQ(all.instances.size(), size_t{3});
    const Instance& s = small_first.instances[0];
    const Instance& b = big_alone.instances[0];
    CHECK_EQ(s.joints.size(), size_t{1});
    CHECK_EQ(s.sections.size(), size_t{1});
    CHECK_EQ(b.joints.size(), size_t{2});
    CHECK_EQ(b.sections.size(), size_t{3});
    CHECK_EQ(s.joints[0].address, addr(&m2));
    CHECK(same_instance(small_after.instances[0], s));
    CHECK(same_instance(all.instances[0], b));
    CHECK(same_instance(all.instances[1], s));
    CHECK(same_instance(all.instances[2], b));
}
