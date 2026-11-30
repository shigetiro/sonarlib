// SPDX-License-Identifier: GPL-3.0-or-later
// kit_ninja_store: the chunk, Ginja and import tests again, each model they compile written by sl_ninja_model_write
// and read by sl_ninja_model_read, the test then running on the model read. Each compile is made under both walks and
// with SL_NINJA_COMPILE_ALL_NODES, and every model read is checked against its compile's: the same key, counts and
// nodes, the same bytes written again, the same derived mesh layout, and, when the render module runs, the same
// frame of each draw the kit makes of it, compared by capture with no tolerance.
#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "ginja.hpp"

#include <sonar/render/device.h>

#include <cstdio>
#include <cstring>
#include <vector>

namespace ninja_test {
namespace {

uint32_t roundtrips = 0; // the models written and read
uint32_t compared = 0;   // of them, the ones whose draws were compared by capture

// How many, for the log.
struct Report {
    ~Report() {
        std::fprintf(stderr, "kit_ninja_store: %u models written and read back, %u of them drawn and compared\n",
                     roundtrips, compared);
    }
} report;

std::vector<uint8_t> written(const sl_ninja_model* model) {
    const size_t size = sl_ninja_model_write(model, nullptr, 0);
    std::vector<uint8_t> bytes(size);
    CHECK(size >= 32);
    CHECK_EQ(sl_ninja_model_write(model, bytes.data(), bytes.size()), size);
    return bytes;
}

// What the read made again from what it read: the meshes and each section's place in them, the Ginja node ids, and
// the core resources.
void check_derived(const sl_ninja_model& a, const sl_ninja_model& b) {
    CHECK_EQ(a.model.id != 0, b.model.id != 0);
    if (a.ginja) {
        REQUIRE(b.ginja);
        CHECK_EQ(a.ginja->mesh_count, b.ginja->mesh_count);
        CHECK_EQ(a.ginja->model.id != 0, b.ginja->model.id != 0);
        CHECK(a.ginja->node_ids.size() == b.ginja->node_ids.size() &&
              std::memcmp(a.ginja->node_ids.data(), b.ginja->node_ids.data(),
                          a.ginja->node_ids.size() * sizeof(uint32_t)) == 0);
        return;
    }
    CHECK(!b.ginja);
    REQUIRE_EQ(a.mesh_count, b.mesh_count);
    for (uint32_t i = 0; i < a.mesh_count; ++i)
        CHECK_EQ(a.meshes[i].id != 0, b.meshes[i].id != 0);
    REQUIRE_EQ(a.sections.size(), b.sections.size());
    for (size_t i = 0; i < a.sections.size(); ++i) {
        CHECK_EQ(a.sections[i].mesh, b.sections[i].mesh);
        CHECK_EQ(a.sections[i].mesh_first, b.sections[i].mesh_first);
    }
}

// One frame of each draw the kit makes of model: a chunk draw, or a Ginja draw of both lists and one of the shadow,
// at the rest pose, every texture index the same 2 x 2 texture; its capture, and the draws' results.
struct Drawn {
    sl_capture* capture = nullptr;
    sl_ninja_chunk_result chunk{};
    sl_ninja_ginja_result ginja[2]{};
    ~Drawn() { sl_capture_destroy(capture); }
};

bool draw_frame(const sl_ninja_model* model, const std::vector<sl_ninja_draw_texture>& textures, Drawn& out) {
    const auto nodes = static_cast<uint32_t>(model->nodes.size());
    std::vector<sl_mat34> matrices(nodes);
    CHECK_EQ(sl_ninja_pose(model, nullptr, nullptr, matrices.data(), nodes), nodes);
    sl_frame* f = sl_frame_begin();
    if (!f) // a test's own frame is open
        return false;
    Draw draw; // the kit's caches its own
    sl_view_desc vd{};
    vd.camera.view = identity;
    vd.camera.projection = sonar::Mat44{};
    vd.viewport = {0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    const sl_view view = sl_frame_view(f, &vd);
    if (model->ginja) {
        for (uint32_t i = 0; i < 2; ++i) {
            sl_ninja_ginja_desc d{};
            d.matrices = matrices.data();
            d.matrix_count = nodes;
            d.textures = textures.data();
            d.texture_count = static_cast<uint32_t>(textures.size());
            for (auto& a : d.ambient) {
                a[0] = a[1] = a[2] = 128;
                a[3] = 255;
            }
            d.alpha_reference = 0x30;
            d.lists = i == 0 ? SL_NINJA_LISTS_PRIMARY | SL_NINJA_LISTS_SECONDARY : SL_NINJA_LISTS_PRIMARY;
            d.ginja_flags = i == 0 ? 0u : SL_NINJA_GINJA_SHADOW;
            sl_ninja_ginja_state_default(&d.start);
            CHECK_EQ(sl_ninja_draw_ginja(draw.get(), f, view, model, &d, &out.ginja[i]), SL_OK);
        }
    } else {
        sl_ninja_chunk_desc d{};
        d.matrices = matrices.data();
        d.matrix_count = nodes;
        d.textures = textures.data();
        d.texture_count = static_cast<uint32_t>(textures.size());
        d.ambient[0] = d.ambient[1] = d.ambient[2] = 128;
        d.ambient[3] = 255;
        d.alpha_reference = 0x30;
        d.start.material[0] = d.start.material[1] = d.start.material[2] = d.start.material[3] = 255;
        d.start.texture = 0;
        CHECK_EQ(sl_ninja_draw_chunk(draw.get(), f, view, model, &d, &out.chunk), SL_OK);
    }
    CHECK_EQ(sl_frame_submit(f), SL_OK);
    out.capture = sl_capture_take();
    REQUIRE(out.capture);
    return true;
}

void check_draws(const sl_ninja_model* a, const sl_ninja_model* b) {
    const bool made = a->ginja ? a->ginja->model.id != 0 : a->model.id != 0;
    if (!sl_render_is_initialized() || !made)
        return;
    Texture texture;
    const std::vector<sl_ninja_draw_texture> textures(0x2000, texture.entry); // every index a chunk or word names
    Drawn da, db;
    if (!draw_frame(a, textures, da) || !draw_frame(b, textures, db))
        return;
    sl_capture_tolerance exact{};
    sl_capture_difference difference{};
    CHECK_EQ(sl_capture_compare(da.capture, db.capture, &exact, &difference), 1);
    CHECK_EQ(da.capture->draw_count, db.capture->draw_count);
    CHECK_EQ(da.capture->skipped, db.capture->skipped);
    CHECK_EQ(std::memcmp(&da.chunk, &db.chunk, sizeof da.chunk), 0);
    CHECK_EQ(std::memcmp(da.ginja, db.ginja, sizeof da.ginja), 0);
    // A list with only the model's textures and the start's (the chunk draw's texture 0) draws the same.
    std::vector<sl_ninja_draw_texture> used(textures.size());
    const uint32_t* indices = nullptr;
    const uint32_t count = sl_ninja_model_textures(a, &indices);
    for (uint32_t i = 0; i < count; ++i) {
        REQUIRE(indices[i] < used.size());
        used[indices[i]] = texture.entry;
    }
    if (!a->ginja)
        used[0] = texture.entry;
    Drawn du;
    if (!draw_frame(a, used, du))
        return;
    CHECK_EQ(sl_capture_compare(da.capture, du.capture, &exact, &difference), 1);
    CHECK_EQ(std::memcmp(&da.chunk, &du.chunk, sizeof da.chunk), 0);
    CHECK_EQ(std::memcmp(da.ginja, du.ginja, sizeof da.ginja), 0);
    ++compared;
}

// The model read from a's bytes, checked against a.
sl_ninja_model* read_back(const sl_ninja_model* a) {
    const std::vector<uint8_t> bytes = written(a);
    CHECK(bytes == written(a)); // two writes, the same bytes
    sl_ninja_model* b = nullptr;
    REQUIRE_EQ(sl_ninja_model_read(bytes.data(), bytes.size(), &b), SL_OK);
    REQUIRE(b);
    CHECK_EQ(sl_ninja_model_key(b), sl_ninja_model_key(a));
    sl_ninja_model_counts ca{}, cb{};
    CHECK_EQ(sl_ninja_model_get_counts(a, &ca), SL_OK);
    CHECK_EQ(sl_ninja_model_get_counts(b, &cb), SL_OK);
    CHECK_EQ(std::memcmp(&ca, &cb, sizeof ca), 0);
    const sl_ninja_model_node* na = nullptr;
    const sl_ninja_model_node* nb = nullptr;
    const uint32_t n = sl_ninja_model_nodes(a, &na);
    REQUIRE_EQ(sl_ninja_model_nodes(b, &nb), n);
    CHECK_EQ(std::memcmp(na, nb, n * sizeof *na), 0);
    const uint32_t* ta = nullptr;
    const uint32_t* tb = nullptr;
    const uint32_t t = sl_ninja_model_textures(a, &ta);
    REQUIRE_EQ(sl_ninja_model_textures(b, &tb), t);
    CHECK((t == 0 ? ta == nullptr && tb == nullptr : std::memcmp(ta, tb, t * sizeof *ta) == 0));
    for (uint32_t i = 1; i < t; ++i)
        CHECK(ta[i - 1] < ta[i]); // ascending, each once
    CHECK(written(b) == bytes);   // every field written read back as it was
    check_derived(*a, *b);
    check_draws(a, b);
    return b;
}

} // namespace

void roundtrip(const sl_ninja_source* source, uint32_t address, uint32_t flags, CompileFn compile,
               sl_ninja_model** model) {
    sl_ninja_model* read = read_back(*model);
    ++roundtrips;
    // The other walk, and every node's lists, of the same source.
    for (const uint32_t other : {flags ^ SL_NINJA_COMPILE_MOTION, flags | SL_NINJA_COMPILE_ALL_NODES,
                                 (flags ^ SL_NINJA_COMPILE_MOTION) | SL_NINJA_COMPILE_ALL_NODES}) {
        if (other == flags)
            continue;
        sl_ninja_model* a = nullptr;
        if (compile(source, address, other, &a) == SL_OK) {
            sl_ninja_model_release(read_back(a));
            ++roundtrips;
        }
        sl_ninja_model_release(a);
    }
    sl_ninja_model_release(*model);
    *model = read;
}

} // namespace ninja_test
