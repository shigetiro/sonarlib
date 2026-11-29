// SPDX-License-Identifier: GPL-3.0-or-later
// The ids of a frame's views by their kind (frame.h, sl_view_ids): each kind counted on its own, the same ids from
// frame to frame, every part of a kind telling kinds apart, the cap of kinds, and the ids emu64's recorder gave its
// views before the scheme moved into core, which its tests pin. Needs no render module.
#include <sonar/render.h>

#include "sl_test.hpp"

#include <cstdint>
#include <vector>

namespace {

// emu64's owner, "emu64vw" in its bytes, and its key as kits/emu64/src/record.cpp built it before the move.
constexpr uint64_t emu64_owner = 0x656d7536347677ull;

uint32_t emu64_key(uint32_t view_class, bool orthographic, bool two_d, sl_anchor anchor, uint32_t target) {
    return view_class | (orthographic ? 4u : 0u) | (two_d ? 8u : 0u) | (static_cast<uint32_t>(anchor) & 0xFFu) << 8 |
           (target & 0xFFu) << 16;
}

sl_view_desc perspective(sl_anchor anchor = SL_ANCHOR_STRETCH) {
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.projection.m[0][0] = 1.0f;
    d.camera.projection.m[1][1] = 1.0f;
    d.camera.projection.m[2][2] = -1.0f;
    d.camera.projection.m[3][2] = -1.0f;
    d.anchor = anchor;
    return d;
}

sl_view_desc orthographic(uint32_t flags = 0, sl_anchor anchor = SL_ANCHOR_CENTER) {
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.projection.m[0][0] = 1.0f;
    d.camera.projection.m[1][1] = 1.0f;
    d.camera.projection.m[2][2] = 1.0f;
    d.camera.projection.m[3][3] = 1.0f;
    d.flags = flags;
    d.anchor = anchor;
    return d;
}

// Frees the counts at the end of a case.
struct Ids {
    Ids() : ids(sl_view_ids_create()) { REQUIRE(ids != nullptr); }
    ~Ids() { sl_view_ids_destroy(ids); }
    Ids(const Ids&) = delete;
    Ids& operator=(const Ids&) = delete;
    sl_view_ids* ids;
};

} // namespace

TEST_CASE("view ids: each kind counts on its own, and a frame begun again gives the same ids") {
    const Ids ids;
    const sl_view_desc scene = perspective(), two_d = orthographic(SL_VIEW_2D);
    std::vector<uint64_t> first;
    sl_view_ids_begin(ids.ids, 0x1234);
    first.push_back(sl_view_ids_next(ids.ids, &scene, 0));
    first.push_back(sl_view_ids_next(ids.ids, &two_d, 0));
    first.push_back(sl_view_ids_next(ids.ids, &scene, 0));
    first.push_back(sl_view_ids_next(ids.ids, &two_d, 0));
    for (const uint64_t id : first)
        CHECK(id != 0u);
    CHECK(first[0] != first[2]);
    CHECK(first[1] != first[3]);
    CHECK(first[0] != first[1]);

    // The next frame: the same views give the same ids.
    sl_view_ids_begin(ids.ids, 0x1234);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), first[0]);
    CHECK_EQ(sl_view_ids_next(ids.ids, &two_d, 0), first[1]);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), first[2]);
    CHECK_EQ(sl_view_ids_next(ids.ids, &two_d, 0), first[3]);

    // A frame that drops the first 2D view and adds one of another kind keeps the scene's ids.
    const sl_view_desc other = orthographic(0);
    sl_view_ids_begin(ids.ids, 0x1234);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), first[0]);
    (void)sl_view_ids_next(ids.ids, &other, 0);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), first[2]);
    CHECK_EQ(sl_view_ids_next(ids.ids, &two_d, 0), first[1]);
}

TEST_CASE("view ids: the tag, target, projection, 2D and edges flags, anchor and owner each tell kinds apart") {
    const Ids ids;
    // Two recorders' owners, as their names' bytes, more than any key apart (sl_view_ids_begin).
    const uint64_t owner_a = 0x656d753634767700ull, owner_b = 0x6e6a73637265656eull;
    sl_view_desc base = perspective(SL_ANCHOR_STRETCH);
    sl_view_desc layer = base;
    layer.target = SL_TARGET_LAYER;
    sl_view_desc flat = orthographic(0, SL_ANCHOR_STRETCH);
    sl_view_desc two_d = base;
    two_d.flags = SL_VIEW_2D;
    sl_view_desc edges = base;
    edges.flags = SL_VIEW_2D | SL_VIEW_EDGES;
    const sl_view_desc centered = perspective(SL_ANCHOR_CENTER);
    std::vector<uint64_t> seen;
    sl_view_ids_begin(ids.ids, owner_a);
    seen.push_back(sl_view_ids_next(ids.ids, &base, 0));
    seen.push_back(sl_view_ids_next(ids.ids, &base, 1));
    seen.push_back(sl_view_ids_next(ids.ids, &base, 4)); // above emu64's two bits
    seen.push_back(sl_view_ids_next(ids.ids, &base, 0x80000000u));
    seen.push_back(sl_view_ids_next(ids.ids, &layer, 0));
    seen.push_back(sl_view_ids_next(ids.ids, &flat, 0));
    seen.push_back(sl_view_ids_next(ids.ids, &two_d, 0));
    seen.push_back(sl_view_ids_next(ids.ids, &edges, 0));
    seen.push_back(sl_view_ids_next(ids.ids, &centered, 0));
    sl_view_ids_begin(ids.ids, owner_b);
    seen.push_back(sl_view_ids_next(ids.ids, &base, 0));
    for (size_t i = 0; i < seen.size(); ++i) {
        CHECK(seen[i] != 0u);
        for (size_t k = 0; k < i; ++k)
            CHECK(seen[i] != seen[k]);
    }
    // Clears, viewports, scissors and the camera's view are not of the kind.
    sl_view_desc moved = base;
    moved.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    moved.viewport = sl_viewport{0.0f, 240.0f, 320.0f, 240.0f, 0.0f, 1.0f};
    moved.scissor = sl_rect{0, 240, 320, 240};
    moved.camera.view.m[0][3] = 5.0f;
    sl_view_ids_begin(ids.ids, owner_a);
    CHECK_EQ(sl_view_ids_next(ids.ids, &moved, 0), seen[0]);
}

TEST_CASE("view ids: past 16 kinds a view has none, and the kinds before keep counting") {
    const Ids ids;
    const sl_view_desc scene = perspective();
    sl_view_ids_begin(ids.ids, 1);
    const uint64_t first = sl_view_ids_next(ids.ids, &scene, 0);
    for (uint32_t tag = 1; tag < 16; ++tag)
        CHECK(sl_view_ids_next(ids.ids, &scene, tag) != 0u);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 16), 0u);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 17), 0u);
    const uint64_t second = sl_view_ids_next(ids.ids, &scene, 0);
    CHECK(second != 0u);
    CHECK(second != first);
    // A new frame has room again.
    sl_view_ids_begin(ids.ids, 1);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), first);
    CHECK(sl_view_ids_next(ids.ids, &scene, 16) != 0u);
}

TEST_CASE("view ids: a tag below 4 gives the ids emu64's recorder gave") {
    const Ids ids;
    const sl_view_desc clear = orthographic(SL_VIEW_CLEAR_COLOR, SL_ANCHOR_STRETCH);
    const sl_view_desc scene = perspective(SL_ANCHOR_STRETCH);
    const sl_view_desc hud = orthographic(SL_VIEW_2D, SL_ANCHOR_LEFT);
    sl_view_ids_begin(ids.ids, emu64_owner);
    CHECK_EQ(sl_view_ids_next(ids.ids, &clear, 0),
             sl_id_make(emu64_owner + emu64_key(0, true, false, SL_ANCHOR_STRETCH, SL_TARGET_MAIN), 0));
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 2),
             sl_id_make(emu64_owner + emu64_key(2, false, false, SL_ANCHOR_STRETCH, SL_TARGET_MAIN), 0));
    CHECK_EQ(sl_view_ids_next(ids.ids, &hud, 3),
             sl_id_make(emu64_owner + emu64_key(3, true, true, SL_ANCHOR_LEFT, SL_TARGET_MAIN), 0));
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 2),
             sl_id_make(emu64_owner + emu64_key(2, false, false, SL_ANCHOR_STRETCH, SL_TARGET_MAIN), 1));
}

TEST_CASE("view ids: NULL, a wrong struct_size, and a frame not begun") {
    CHECK_EQ(sl_view_ids_next(nullptr, nullptr, 0), 0u);
    sl_view_ids_begin(nullptr, 1);
    sl_view_ids_destroy(nullptr);
    const Ids ids;
    CHECK_EQ(sl_view_ids_next(ids.ids, nullptr, 0), 0u);
    sl_view_desc bad = perspective();
    bad.struct_size = 3;
    CHECK_EQ(sl_view_ids_next(ids.ids, &bad, 0), 0u);
    // Created, the counts are begun under the owner 0.
    const sl_view_desc scene = perspective();
    const uint64_t created = sl_view_ids_next(ids.ids, &scene, 0);
    sl_view_ids_begin(ids.ids, 0);
    CHECK_EQ(sl_view_ids_next(ids.ids, &scene, 0), created);
}
