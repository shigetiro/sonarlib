// SPDX-License-Identifier: GPL-3.0-or-later
// The still world's baked ambient occlusion as the game thread keeps it (render/world_occlusion.hpp): a floor and a
// box on it, the box moving away, after which the floor bakes again without it and fades over from what it showed,
// and the box coming to rest elsewhere, where it stays out; the floor baked once, which a resize, a second visit and
// the next run read and never bake again; another floor seen after it, which the box does not occlude; the box as a
// cut-out, which occludes where its alpha passes; and characters by the box, which take less of their ambient light.
#include "render/world_occlusion.hpp"

#include "fs_test_util.hpp"
#include "sl_test.hpp"

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <thread>
#include <utility>
#include <vector>

namespace {

using sonar::render::CutoutRecord;
using sonar::render::DrawClass;
using sonar::render::Frame;
using sonar::render::Mesh;
using sonar::render::OcclusionCut;
using sonar::render::OcclusionDraw;
using sonar::render::RayCover;
using sonar::render::Resources;
using sonar::render::WorldOcclusion;
using sonar::render::XformRecord;

constexpr uint32_t grid = 17; // the floor's vertices a side: 4 m by 4 m, a quarter of a meter apart, at y = 0
constexpr float step = 0.25f;

// A wait on the worker ends when its bake lands or a minute on: a gate on a loaded machine runs the worker, and the
// pack's synced write, many times slower than the milliseconds they take alone.
using Clock = std::chrono::steady_clock;
Clock::time_point worker_deadline() { return Clock::now() + std::chrono::minutes(1); }

// The floor's vertex at x, z.
uint32_t floor_vertex(float x, float z) {
    return static_cast<uint32_t>((z + 2.0f) / step + 0.5f) * grid + static_cast<uint32_t>((x + 2.0f) / step + 0.5f);
}

void put(std::vector<uint8_t>& data, const void* p, size_t size) {
    const auto* bytes = static_cast<const uint8_t*>(p);
    data.insert(data.end(), bytes, bytes + size);
}

uint32_t floor_mesh(Resources& r) {
    std::vector<uint8_t> data;
    for (uint32_t j = 0; j < grid; ++j)
        for (uint32_t i = 0; i < grid; ++i) {
            const float v[6] = {
                -2.0f + step * static_cast<float>(i), 0.0f, -2.0f + step * static_cast<float>(j), 0.0f, 1.0f, 0.0f};
            put(data, v, sizeof v);
        }
    uint32_t count = 0;
    for (uint32_t j = 0; j + 1 < grid; ++j)
        for (uint32_t i = 0; i + 1 < grid; ++i) {
            const uint16_t a = static_cast<uint16_t>(j * grid + i), b = static_cast<uint16_t>(a + 1),
                           c = static_cast<uint16_t>(a + grid + 1), d = static_cast<uint16_t>(a + grid);
            const uint16_t t[6] = {a, d, c, a, c, b}; // counter-clockwise seen from above
            put(data, t, sizeof t);
            count += 6;
        }
    const uint32_t id = r.meshes.create();
    Mesh& m = *r.meshes.get(id);
    m.vertex_count = grid * grid;
    m.vertex_stride = 24;
    m.index_count = count;
    m.index_format = SL_INDEX_U16;
    m.attribute_count = 2;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    m.attributes[1] = {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12};
    REQUIRE(m.data.assign(data.data(), data.size()));
    return id;
}

// A box a meter a side standing on its transform's origin, positions alone.
uint32_t box_mesh(Resources& r) {
    std::vector<uint8_t> data;
    for (int k = 0; k < 8; ++k) {
        const float v[3] = {k & 1 ? 0.5f : -0.5f, k & 2 ? 1.0f : 0.0f, k & 4 ? 0.5f : -0.5f};
        put(data, v, sizeof v);
    }
    const uint16_t faces[36] = {0, 1, 3, 0, 3, 2, 4, 6, 7, 4, 7, 5, 0, 4, 5, 0, 5, 1,
                                2, 3, 7, 2, 7, 6, 0, 2, 6, 0, 6, 4, 1, 5, 7, 1, 7, 3};
    put(data, faces, sizeof faces);
    const uint32_t id = r.meshes.create();
    Mesh& m = *r.meshes.get(id);
    m.vertex_count = 8;
    m.vertex_stride = 12;
    m.index_count = 36;
    m.index_format = SL_INDEX_U16;
    m.attribute_count = 1;
    m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    REQUIRE(m.data.assign(data.data(), data.size()));
    return id;
}

sl_mat34 at(float x, float y, float z) {
    sl_mat34 m{};
    m.m[0][0] = m.m[1][1] = m.m[2][2] = 1.0f;
    m.m[0][3] = x;
    m.m[1][3] = y;
    m.m[2][3] = z;
    return m;
}

struct World {
    Resources resources;
    Frame frame;
    sl_xform floor_xform{1}, box_xform{2};
    OcclusionDraw draws[2] = {{sonar::render::occlusion_receives | sonar::render::occlusion_solid, 0},
                              {sonar::render::occlusion_solid, 0}};
    uint32_t words[2] = {};
    WorldOcclusion occlusion;
    WorldOcclusion::CutFn cut = nullptr;
    void* cut_user = nullptr;

    World() {
        const uint32_t floor = floor_mesh(resources), box = box_mesh(resources);
        const uint32_t material = resources.materials.create();
        REQUIRE(floor && box && material);
        frame.serial = 1;
        // One view of the world, a perspective by GL's clip space.
        sl_view_desc view{};
        view.target = SL_TARGET_MAIN;
        view.camera.view = at(0.0f, -5.0f, 0.0f);
        const float n = 0.1f, f = 100.0f;
        view.camera.projection.m[0][0] = view.camera.projection.m[1][1] = 1.7f;
        view.camera.projection.m[2][2] = -(f + n) / (f - n);
        view.camera.projection.m[2][3] = -2.0f * f * n / (f - n);
        view.camera.projection.m[3][2] = -1.0f;
        REQUIRE(frame.views.push_back(view));
        frame.view_count = 1;
        REQUIRE(frame.xforms.push_back(XformRecord{at(0, 0, 0), 1, 0, 0}));
        REQUIRE(frame.xforms.push_back(XformRecord{at(0, 0, 0), 2, 0, 0}));
        frame.xform_count = 2;
        for (int i = 0; i < 2; ++i) {
            sl_resolved_draw d{};
            d.view.id = 1;
            d.desc.mesh.id = i == 0 ? floor : box;
            d.desc.material.id = material;
            d.desc.xforms = i == 0 ? &floor_xform : &box_xform;
            d.desc.xform_count = 1;
            REQUIRE(frame.draws.push_back(d));
            REQUIRE(frame.draw_ok.push_back(1));
            DrawClass c{};
            c.cls = SL_DRAW_CLASS_WORLD;
            c.flags = SL_DRAW_STATIC;
            c.occludes = 1;
            REQUIRE(frame.classes.push_back(c));
        }
        frame.draw_count = 2;
        occlusion.configure(nullptr, 1.0f);
    }

    void move_box(const sl_mat34& world) {
        frame.xforms[1].world = world;
        frame.classes[1].flags &= ~SL_DRAW_STATIC; // a draw that moved is never still again (classes.cpp)
    }
    void submit(bool wait) {
        occlusion.submit(frame, resources, draws, wait, [](void*, uint32_t) { return true; }, cut, cut_user, words);
    }
    // The floor's word for vertex v, 0 where it reads none.
    uint32_t floor_word(uint32_t v) const {
        if (words[0] == 0)
            return 0;
        struct Read {
            uint32_t at;
            uint32_t word;
        } read{(words[0] & 0xFFFFFFu) + v, 0};
        occlusion.read(
            [](void* user, const uint32_t* all, uint32_t count, uint64_t, uint64_t) {
                auto* r = static_cast<Read*>(user);
                r->word = r->at < count ? all[r->at] : 0;
            },
            &read);
        return read.word;
    }
    uint32_t fade() const { return words[0] >> 24; }
};

} // namespace

TEST_CASE("a mover leaves the baked occlusion for good, and the floor fades over to open") {
    World w;
    const uint32_t near_a = floor_vertex(0.75f, 0.0f), far = floor_vertex(-2.0f, -2.0f);
    const uint32_t near_b = floor_vertex(1.5f, 0.75f);

    // A goldens run's submit bakes at once: the floor beside the box is darker than the open corner, shown in full.
    w.submit(true);
    REQUIRE(w.words[0] != 0);
    CHECK_EQ(w.fade(), 255u);
    CHECK_EQ(w.words[1], 0u); // the box reads none: it is no receiver
    const uint32_t a = w.floor_word(near_a) & 0xFFFFu;
    CHECK(a < 62000u);
    CHECK((w.floor_word(far) & 0xFFFFu) > 65000u);
    const uint32_t first_region = w.words[0] & 0xFFFFFFu;

    // The box moves off and keeps moving. The floor keeps what it showed until quiet_submits submits passed and the
    // worker baked it without the box; then it fades from that to open.
    float y = 0.0f;
    bool rebaked = false;
    for (const Clock::time_point end = worker_deadline(); !rebaked && Clock::now() < end;) {
        y += 0.5f;
        w.move_box(at(0.0f, y, 0.0f));
        w.submit(false);
        rebaked = (w.words[0] & 0xFFFFFFu) != first_region;
        if (!rebaked) {
            CHECK_EQ(w.floor_word(near_a) & 0xFFFFu, a);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }
    REQUIRE(rebaked);
    const uint32_t fresh = w.floor_word(near_a);
    CHECK_EQ(fresh >> 16, a);          // from what it showed
    CHECK_EQ(fresh & 0xFFFFu, 65535u); // to the floor alone, open
    CHECK(w.fade() < 255u);
    uint32_t last_fade = w.fade();
    for (int i = 0; i < 400 && w.fade() < 255u; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        y += 0.5f;
        w.move_box(at(0.0f, y, 0.0f));
        w.submit(false);
        CHECK(w.fade() >= last_fade);
        last_fade = w.fade();
    }
    CHECK_EQ(w.fade(), 255u);
    const uint32_t open_b = w.floor_word(near_b) & 0xFFFFu;
    CHECK_EQ(open_b, 65535u);

    // It comes to rest at B and stays out: a placement that moved occludes nothing again, so that a door or a turning
    // prop never bakes its neighbors over and over.
    const uint32_t before = w.words[0] & 0xFFFFFFu;
    w.move_box(at(1.5f, 0.0f, 1.5f));
    for (uint32_t k = 0; k < WorldOcclusion::settle_submits + 4 * WorldOcclusion::quiet_submits; ++k) {
        w.submit(true);
        CHECK_EQ(w.words[0] & 0xFFFFFFu, before);
        CHECK_EQ(w.floor_word(near_b) & 0xFFFFu, 65535u);
    }
    CHECK_EQ(w.occlusion.baked(), 2u);
    CHECK_EQ(w.occlusion.read_count(), 0u);
    w.occlusion.stop();
}

namespace {

// A run's submits, a couple of milliseconds apart, until the floor shows its values in full.
void show_floor(World& w) {
    w.submit(false);
    for (const Clock::time_point end = worker_deadline(); (w.words[0] == 0 || w.fade() < 255u) && Clock::now() < end;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
        w.submit(false);
    }
    REQUIRE(w.words[0] != 0);
    REQUIRE_EQ(w.fade(), 255u);
}

} // namespace

TEST_CASE("the floor baked once is read again: a resize, a second visit and the next run bake nothing") {
    sonar::test::TempDir dir("world_occlusion_again");
    const uint32_t near_a = floor_vertex(0.75f, 0.0f);
    uint32_t value = 0;
    {
        World w;
        w.occlusion.configure(dir.str().c_str(), 1.0f);
        show_floor(w);
        CHECK_EQ(w.occlusion.baked(), 1u);
        CHECK_EQ(w.occlusion.read_count(), 0u);
        value = w.floor_word(near_a) & 0xFFFFu;
        CHECK(value < 62000u);
        CHECK(!std::filesystem::is_empty(dir.path()));
        // A resize: a narrower view leaves the box out, a wider one draws it again, in another order. The floor keeps
        // its values and nothing bakes.
        const uint32_t region = w.words[0] & 0xFFFFFFu;
        w.frame.draw_count = 1;
        for (int k = 0; k < 200; ++k)
            w.submit(false);
        w.frame.draw_count = 2;
        std::swap(w.frame.draws[0], w.frame.draws[1]);
        std::swap(w.frame.classes[0], w.frame.classes[1]);
        std::swap(w.draws[0], w.draws[1]);
        for (int k = 0; k < 200; ++k)
            w.submit(false);
        CHECK_EQ(w.words[1] & 0xFFFFFFu, region);
        std::swap(w.frame.draws[0], w.frame.draws[1]);
        std::swap(w.frame.classes[0], w.frame.classes[1]);
        std::swap(w.draws[0], w.draws[1]);
        for (int k = 0; k < 200; ++k)
            w.submit(false);
        CHECK_EQ(w.words[0] & 0xFFFFFFu, region);
        CHECK_EQ(w.occlusion.baked(), 1u);
        CHECK_EQ(w.occlusion.read_count(), 0u);
        // A second visit: the world forgotten and seen again reads what it baked.
        w.occlusion.clear();
        show_floor(w);
        CHECK_EQ(w.occlusion.baked(), 1u);
        CHECK_EQ(w.occlusion.read_count(), 1u);
        CHECK_EQ(w.floor_word(near_a) & 0xFFFFu, value);
        w.occlusion.stop();
    }
    // The next run reads its pack.
    World w;
    w.occlusion.configure(dir.str().c_str(), 1.0f);
    show_floor(w);
    CHECK_EQ(w.occlusion.baked(), 0u);
    CHECK_EQ(w.occlusion.read_count(), 1u);
    CHECK_EQ(w.floor_word(near_a) & 0xFFFFu, value);
    w.occlusion.stop();
}

TEST_CASE("a world seen after another bakes without the other's placements") {
    World w;
    const uint32_t near_a = floor_vertex(0.75f, 0.0f);
    w.submit(true);
    CHECK((w.floor_word(near_a) & 0xFFFFu) < 62000u);
    // Another map: a floor of its own where the first stood, an eighth of a meter aside, and no box. The box, its
    // meshes still held, is no occluder of it.
    const uint32_t other = floor_mesh(w.resources);
    sl_xform other_xform{3};
    REQUIRE(w.frame.xforms.push_back(XformRecord{at(0.125f, 0, 0), 3, 0, 0}));
    w.frame.xform_count = 3;
    w.frame.draws[0].desc.mesh.id = other;
    w.frame.draws[0].desc.xforms = &other_xform;
    w.frame.draw_count = 1;
    w.submit(true);
    REQUIRE(w.words[0] != 0);
    CHECK_EQ(w.floor_word(near_a) & 0xFFFFu, 65535u);
    w.occlusion.stop();
}

namespace {

// The box as a cut-out: its cover, and a 4 by 4 mask of one alpha that passes at 128 and over.
struct Cutout {
    RayCover cover;
    uint32_t mask[4];
};

void cut_box(void* user, uint32_t draw, OcclusionCut& out) {
    const Cutout& c = *static_cast<const Cutout*>(user);
    REQUIRE_EQ(draw, 1u);
    out.cover = c.cover;
    CutoutRecord& r = out.record;
    r = {};
    r.mask = 0;
    r.size = 4u | 4u << 16;
    r.flags = 255u << 8;
    r.matrix[0][0] = r.matrix[1][1] = 1.0f;
    for (uint32_t a = 128; a < 256; ++a)
        r.pass[a >> 5] |= 1u << (a & 31);
    out.mask = c.mask;
    out.mask_words = 4;
}

// The floor's openness beside the box at rest, baked at once, with the box drawn as the draw flags say.
uint32_t beside_box(uint32_t box_flags, Cutout* cut) {
    World w;
    w.draws[1].flags = box_flags;
    if (cut) {
        w.cut = &cut_box;
        w.cut_user = cut;
    }
    w.submit(true);
    const uint32_t open = w.floor_word(floor_vertex(0.75f, 0.0f)) & 0xFFFFu;
    w.occlusion.stop();
    return open;
}

} // namespace

TEST_CASE("a cut-out box occludes the floor where its alpha passes") {
    const uint32_t solid = beside_box(sonar::render::occlusion_solid, nullptr);
    CHECK(solid < 62000u);
    // Alpha 255 everywhere: as the solid box. Alpha 0 everywhere, or a cover rays cannot follow: none.
    Cutout whole{RayCover::cutout, {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}};
    Cutout clear{RayCover::cutout, {0u, 0u, 0u, 0u}};
    Cutout unseen{RayCover::cutout_unseen, {0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu}};
    Cutout constant{RayCover::cutout_whole, {0u, 0u, 0u, 0u}};
    CHECK_EQ(beside_box(sonar::render::occlusion_cut, &whole), solid);
    CHECK_EQ(beside_box(sonar::render::occlusion_cut, &clear), 65535u);
    CHECK_EQ(beside_box(sonar::render::occlusion_cut, &unseen), 65535u);
    CHECK_EQ(beside_box(sonar::render::occlusion_cut, &constant), solid);
    // Without a CutFn a cut-out stops no ray.
    CHECK_EQ(beside_box(sonar::render::occlusion_cut, nullptr), 65535u);
}

TEST_CASE("a character near the box takes less of its ambient light, and a change fades") {
    using sonar::render::FrameContact;
    World w;
    w.submit(true);
    // Inside the box, beside it and in the open corner, each a contact of its own owner; owner 0 takes none.
    const auto contact = [](uint64_t owner, float x, float z) {
        return FrameContact{owner, {x, 0.25f, z}, {0.25f, 0.25f, 0.25f}, 1.0f};
    };
    FrameContact contacts[4] = {contact(1, 0.0f, 0.0f), contact(2, 0.6f, 0.0f), contact(3, -1.75f, -1.75f),
                                contact(0, 0.0f, 0.0f)};
    uint16_t open[4] = {};
    w.occlusion.characters(contacts, 4, true, open);
    std::printf("characters: inside %u, beside %u, open %u\n", open[0], open[1], open[2]);
    // Inside, every ray meets the box a third to two thirds of the bake's 1.5 m out: about half the light is left.
    CHECK(open[0] < 36000u);
    CHECK(open[1] > open[0]);
    CHECK(open[1] < 65000u);
    CHECK_EQ(open[2], 65535u);
    CHECK_EQ(open[3], 65535u);
    // The same place at every call: the same value.
    uint16_t again[4] = {};
    w.occlusion.characters(contacts, 4, true, again);
    CHECK(std::memcmp(open, again, sizeof open) == 0);
    // Owner 1 steps out into the open: at the next call, a moment later, it has hardly moved toward it; a goldens
    // run's call shows it at once.
    contacts[0] = contact(1, -1.75f, -1.75f);
    uint16_t moved[4] = {};
    w.occlusion.characters(contacts, 4, false, moved);
    CHECK(moved[0] >= open[0]);
    CHECK(moved[0] <= open[0] + 10923u); // at most a call's 100 ms of the fade
    w.occlusion.characters(contacts, 4, true, moved);
    CHECK_EQ(moved[0], 65535u);
    // A contact the classes fade out takes as much less of it.
    contacts[1].fade = 0.5f;
    w.occlusion.characters(contacts, 4, true, moved);
    const int half = 65535 - (65535 - static_cast<int>(open[1])) / 2;
    CHECK(std::abs(static_cast<int>(moved[1]) - half) <= 1);
    w.occlusion.stop();
}
