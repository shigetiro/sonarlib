// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's chunk compile: object trees walked as the console's draw walks them, vertex lists written into the
// vertex cache's slots, polygon lists' strips reading them, and each read made a vertex of its writers' parts, checked
// against the console's sum in eye space (sl_ninja_model_check_skin), or left to the CPU, from bytes in the console's
// order and the host's.
#include <sonar/fmt/gx/display_list.h>
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <vector>

using namespace sonar::ninja;

using namespace ninja_test;

namespace {

// sl_ninja_model_check_skin of model under a view that turns and moves the world: at rest, and with every node turned
// its own way. Checks each GPU vertex is the console's sum within 1e-4, and returns the turned pose's check.
sl_ninja_skin_check check_exact(const sl_ninja_model* model) {
    const sl_mat34 view = {{{0, 0, 1, 3}, {0, 1, 0, -7}, {-1, 0, 0, 11}}};
    const sl_ninja_model_node* nodes = nullptr;
    const uint32_t n = sl_ninja_model_nodes(model, &nodes);
    std::vector<sl_ninja_node> turned(n);
    for (uint32_t i = 0; i < n; ++i) {
        turned[i] = nodes[i].node;
        turned[i].flags &= ~SL_NINJA_EVAL_UNIT_ANG;
        for (uint32_t a = 0; a < 3; ++a)
            turned[i].angles[a] = static_cast<int32_t>(0x0700 * (1 + a + 2 * i)); // steps of 1/37 of a turn or so
    }
    sl_ninja_skin_check check{};
    std::vector<sl_mat34> matrices(n);
    for (const bool turn : {false, true}) {
        REQUIRE_EQ(sl_ninja_pose(model, turn ? turned.data() : nullptr, &view, matrices.data(), n), n);
        check = sl_ninja_skin_check{};
        check.struct_size = sizeof check;
        REQUIRE_EQ(sl_ninja_model_check_skin(model, matrices.data(), n, &view, 1e-4f, &check), SL_OK);
        CHECK_EQ(check.over, 0u);
        CHECK(check.position < 1e-4f);
        CHECK(check.normal < 1e-4f);
    }
    return check;
}

} // namespace

TEST_CASE("kit ninja: a bare chunk model compiles into one section of its strip's triangles") {
    Built b;
    const uint32_t m = square_model(b.image);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.nodes, 1u);
    CHECK_EQ(n.vertices, 4u);
    CHECK_EQ(n.triangles, 2u);
    CHECK_EQ(n.sections, 1u);
    CHECK_EQ(n.cpu_vertices, 0u);
    CHECK_EQ(n.unreadable, 0u);
    CHECK_EQ(n.unwritten_reads, 0u);

    const sl_ninja_model_node* nodes = nullptr;
    REQUIRE_EQ(sl_ninja_model_nodes(c.model, &nodes), 1u);
    CHECK_EQ(nodes[0].model, m);
    CHECK_EQ(nodes[0].parent, -1);
    CHECK_EQ(nodes[0].flags, SL_NINJA_MODEL_NODE_DRAWN);
    const uint32_t* textures = reinterpret_cast<const uint32_t*>(&b);
    CHECK_EQ(sl_ninja_model_textures(c.model, &textures), 0u); // no texture chunk
    CHECK(textures == nullptr);

    const sl_ninja_model& model = *c.model;
    REQUIRE_EQ(model.sections.size(), size_t{1});
    const Section& s = model.sections[0];
    CHECK(s.path == Path::plain);
    CHECK_EQ(s.vertex_count, 4u);
    CHECK_EQ(s.index_count, 6u);
    // The strip's triangles as GX draws them: sl_gx_triangulate's order.
    uint32_t expect[6] = {};
    REQUIRE_EQ(sl_gx_triangulate(SL_GX_TRIANGLE_STRIP, 4, 0, expect, 6), 6u);
    for (uint32_t i = 0; i < 6; ++i)
        CHECK_EQ(model.indices[s.first_index + i], expect[i]);
    // Each vertex one part: the record's position in its node's space, by the node's joint, of weight 1.
    const Vertex& v1 = model.vertices[s.first_vertex + 1];
    REQUIRE_EQ(v1.part_count, 1u);
    CHECK(rigid(model.parts.data(), v1));
    const Part& p1 = model.parts[v1.first_part];
    CHECK_EQ(p1.joint, 0u);
    CHECK_EQ(p1.weight, 1.0f);
    CHECK_EQ(p1.position[0], 1.0f);
    CHECK_EQ(p1.normal[1], 1.0f); // the first strip is lit: its normals are drawn
    CHECK_EQ(model.parts.size(), size_t{4});
    CHECK_EQ(n.term_vertices, 0u);
    CHECK_EQ(model.joint_count, 1u);
    CHECK_EQ(model.view_joint, none);
    CHECK_EQ(check_exact(c.model).vertices, 4u);
    // Render is not running here: no core mesh or model.
    CHECK_EQ(model.mesh_count, 0u);
    CHECK_EQ(model.model.id, 0u);
}

TEST_CASE("kit ninja: the compile refuses bad arguments and a root it cannot read") {
    Built b;
    const uint32_t m = square_model(b.image);
    sl_ninja_model* out = reinterpret_cast<sl_ninja_model*>(&b);
    CHECK_EQ(sl_ninja_compile_chunk(nullptr, m, 0, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK(out == nullptr);
    CHECK_EQ(sl_ninja_compile_chunk(b.src(), m, 0, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_compile_chunk(b.src(), 0, 0, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_compile_chunk(b.src(), m, 0x10, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_compile_chunk(b.src(), 0x90000, SL_NINJA_COMPILE_MODEL, &out), SL_ERROR_NOT_FOUND);
    CHECK_EQ(sl_ninja_compile_chunk(b.src(), 0x90000, 0, &out), SL_ERROR_NOT_FOUND);
    CHECK(out == nullptr);
    sl_ninja_source sized = *b.src();
    sized.struct_size = 4;
    CHECK_EQ(sl_ninja_compile_chunk(&sized, m, SL_NINJA_COMPILE_MODEL, &out), SL_ERROR_INVALID_ARGUMENT);

    // The model's queries take NULL.
    CHECK_EQ(sl_ninja_model_key(nullptr), 0u);
    const sl_ninja_model_node* nodes = reinterpret_cast<const sl_ninja_model_node*>(&b);
    CHECK_EQ(sl_ninja_model_nodes(nullptr, &nodes), 0u);
    CHECK(nodes == nullptr);
    const uint32_t* textures = reinterpret_cast<const uint32_t*>(&b);
    CHECK_EQ(sl_ninja_model_textures(nullptr, &textures), 0u);
    CHECK(textures == nullptr);
    CHECK_EQ(sl_ninja_model_textures(nullptr, nullptr), 0u);
    sl_ninja_model_counts counts{};
    CHECK_EQ(sl_ninja_model_get_counts(nullptr, &counts), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_pose(nullptr, nullptr, nullptr, nullptr, 0), 0u);
    sl_ninja_model_release(nullptr);
}

TEST_CASE("kit ninja: a tree walks child first, a vertex drawn by a later node stays in its writer's space") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 5, 0, 0);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 2, 0);
    const uint32_t sibling = object(im, 0x7);
    set_child(im, root, child);
    set_sibling(im, child, sibling);
    // The root writes the slots; its child draws them; the child's sibling draws nothing.
    const uint32_t writes = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    vertices_end(im);
    set_lists(im, writes, v, 0);
    const uint32_t draws = model(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, draws, 0, p);
    set_model(im, root, writes);
    set_model(im, child, draws);

    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_node* nodes = nullptr;
    REQUIRE_EQ(sl_ninja_model_nodes(c.model, &nodes), 3u);
    CHECK_EQ(nodes[0].address, root);
    CHECK_EQ(nodes[1].address, child);
    CHECK_EQ(nodes[1].parent, 0);
    CHECK_EQ(nodes[2].address, sibling);
    CHECK_EQ(nodes[2].parent, 0);
    CHECK_EQ(nodes[2].flags, 0u); // no model
    CHECK_EQ(nodes[0].flags, SL_NINJA_MODEL_NODE_DRAWN);

    const sl_ninja_model& model = *c.model;
    REQUIRE_EQ(model.sections.size(), size_t{1});
    CHECK_EQ(model.sections[0].node, 1u);
    for (uint32_t i = 0; i < 3; ++i) {
        const Vertex& vx = model.vertices[i];
        REQUIRE_EQ(vx.part_count, 1u);
        CHECK_EQ(model.parts[vx.first_part].joint, 0u); // the root's joint: it wrote them
    }
    CHECK_EQ(model.parts[model.vertices[1].first_part].position[0], 1.0f);

    // The pose: each node's matrix from its parent's.
    sl_mat34 pose[3];
    REQUIRE_EQ(sl_ninja_pose(c.model, nullptr, nullptr, pose, 3), 3u);
    CHECK_EQ(pose[0].m[0][3], 5.0f);
    CHECK_EQ(pose[1].m[0][3], 5.0f);
    CHECK_EQ(pose[1].m[1][3], 2.0f);
    CHECK_EQ(pose[2].m[0][3], 5.0f);
    CHECK_EQ(pose[2].m[1][3], 0.0f);
    CHECK_EQ(sl_ninja_pose(c.model, nullptr, nullptr, nullptr, 0), 3u);
    // A root matrix moves every node; a capacity short of the nodes writes only the first.
    sl_mat34 root_matrix = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 10}}};
    sl_mat34 one[1];
    REQUIRE_EQ(sl_ninja_pose(c.model, nullptr, &root_matrix, one, 1), 3u);
    CHECK_EQ(one[0].m[2][3], 10.0f);
    CHECK_EQ(one[0].m[0][3], 5.0f);
    // Given nodes replace the tree's.
    sl_ninja_node moved[3];
    for (uint32_t i = 0; i < 3; ++i)
        moved[i] = nodes[i].node;
    moved[0].position[0] = -1.0f;
    REQUIRE_EQ(sl_ninja_pose(c.model, moved, nullptr, pose, 3), 3u);
    CHECK_EQ(pose[1].m[0][3], -1.0f);
}

TEST_CASE("kit ninja: the static walk skips a broken node's children, and a hidden node's model") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7 | SL_NINJA_EVAL_BREAK | SL_NINJA_EVAL_HIDE);
    const uint32_t child = object(im, 0x7);
    set_child(im, root, child);
    set_model(im, root, square_model(im));
    {
        Compiled c(b.src(), root, 0);
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(sl_ninja_model_nodes(c.model, nullptr), 1u);
        CHECK_EQ(c.counts().sections, 0u);
        CHECK_EQ(c.model->model.id, 0u);
    }
    {
        // The motion walks visit every child.
        Compiled c(b.src(), root, SL_NINJA_COMPILE_MOTION);
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(sl_ninja_model_nodes(c.model, nullptr), 2u);
    }
}

TEST_CASE("kit ninja: a tree that loops is walked once, the loop counted unreadable") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    const uint32_t other = object(im, 0x7);
    set_child(im, root, child);
    set_child(im, child, root); // back to an ancestor
    set_sibling(im, child, other);
    set_sibling(im, other, child);  // a sibling list that loops
    set_sibling(im, root, 0x90000); // unreadable
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(sl_ninja_model_nodes(c.model, nullptr), 3u);
    CHECK_EQ(c.counts().unreadable, 3u);
}

TEST_CASE("kit ninja: weighted writes of two nodes are a part of each node's joint, and what their weights leave of 1 "
          "the view joint's") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 1, 0, 0);
    set_child(im, root, child);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_2c(im, 0, 0, {{{2, 0, 0}, 128, 0}, {{2, 1, 0}, 64, 1}, {{2, 2, 0}, 256, 2}});
    vertices_end(im);
    set_lists(im, m0, v0, 0);
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    // The child adds to slots 0 and 1, its normal its own: slot 0's weights add up to 1, slot 1's to 0.875.
    vertices_2c(im, 2, 0, {{{1, 0, 0}, 128, 0}, {{3, 1, 0}, 160, 1}}, {0, 0, 1});
    vertices_end(im);
    const uint32_t p1 = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);

    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().cpu_vertices, 0u);
    CHECK_EQ(c.counts().term_vertices, 2u);
    REQUIRE_EQ(model.sections.size(), size_t{1});
    // The two nodes' joints and the view joint, each in the section's map.
    CHECK_EQ(model.view_joint, 2u);
    CHECK_EQ(model.joint_count, 3u);
    CHECK_EQ(model.sections[0].joint_count, 3u);
    REQUIRE_EQ(model.vertices.size(), size_t{3});
    const Part* parts = model.parts.data();
    // Slot 0: half of each node's point, in its space; nothing left of 1.
    const Vertex& a = model.vertices[0];
    REQUIRE_EQ(a.part_count, 2u);
    CHECK_EQ(parts[a.first_part].joint, 0u);
    CHECK_EQ(parts[a.first_part].weight, 0.5f);
    CHECK_EQ(parts[a.first_part].position[0], 2.0f);
    CHECK_EQ(parts[a.first_part].normal[1], 1.0f);
    CHECK_EQ(parts[a.first_part + 1].joint, 1u);
    CHECK_EQ(parts[a.first_part + 1].weight, 0.5f);
    CHECK_EQ(parts[a.first_part + 1].position[0], 1.0f);
    CHECK_EQ(parts[a.first_part + 1].normal[2], 1.0f);
    // Slot 1: 0.25 and 0.625, and the 0.125 they leave the view joint's, at the eye.
    const Vertex& b1 = model.vertices[1];
    REQUIRE_EQ(b1.part_count, 3u);
    CHECK_EQ(parts[b1.first_part].weight, 0.25f);
    CHECK_EQ(parts[b1.first_part + 1].weight, 0.625f);
    CHECK_EQ(parts[b1.first_part + 1].position[0], 3.0f);
    const Part& left = parts[b1.first_part + 2];
    CHECK_EQ(left.joint, model.view_joint);
    CHECK_EQ(left.weight, 0.125f);
    CHECK_EQ(left.position[0], 0.0f);
    CHECK_EQ(left.normal[1], 0.0f);
    // Slot 2: the root's write of weight 1, rigid.
    CHECK(rigid(parts, model.vertices[2]));
    CHECK_EQ(parts[model.vertices[2].first_part].joint, 0u);

    // Core's sum is the console's in eye space, at rest and turned, under a view that moves the world.
    const sl_ninja_skin_check k = check_exact(c.model);
    CHECK_EQ(k.vertices, 3u);
    CHECK_EQ(k.partial, 1u);
    CHECK_EQ(k.most_nodes, 2u);
    float pos[3], nrm[3];
    CHECK(!evaluate(model, static_cast<uint32_t>(model.values.size()), nullptr, pos, nrm));
}

TEST_CASE("kit ninja: a vertex of five nodes' writes at points that differ is a part of each, on the GPU") {
    // A chain of five nodes, each a step from its parent, each writing the three slots at its own points.
    Built b;
    Image& im = b.image;
    const int16_t weight[5] = {64, 64, 48, 48, 30}; // 254 of 256: 2 left of 1
    uint32_t parent = 0;
    uint32_t root = 0;
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t node = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 1, 0);
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        const auto x = static_cast<float>(i);
        vertices_2c(im, i == 0 ? 0 : 2, 0,
                    {{{x, 0, 0}, weight[i], 0}, {{x, 1, 0}, weight[i], 1}, {{x, 2, 1}, weight[i], 2}});
        vertices_end(im);
        uint32_t p = 0;
        if (i == 4) {
            p = im.at();
            strips(im, 0x40, 0, {{0, 1, 2}});
            polygons_end(im);
        }
        set_lists(im, m, v, p);
        set_model(im, node, m);
        if (i == 0)
            root = node;
        else
            set_child(im, parent, node);
        parent = node;
    }
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().cpu_vertices, 0u);
    CHECK_EQ(c.counts().term_vertices, 3u);
    REQUIRE_EQ(model.sections.size(), size_t{1});
    CHECK((model.sections[0].bits & strip_cpu) == 0);
    CHECK_EQ(model.sections[0].joint_count, 6u);
    const Vertex& v = model.vertices[1];
    REQUIRE_EQ(v.part_count, 6u);
    for (uint32_t k = 0; k < 5; ++k) {
        const Part& part = model.parts[v.first_part + k];
        CHECK_EQ(part.joint, k);
        CHECK_EQ(part.weight, static_cast<float>(weight[k]) / 256.0f);
        CHECK_EQ(part.position[0], static_cast<float>(k));
        CHECK_EQ(part.position[1], 1.0f);
    }
    CHECK_EQ(model.parts[v.first_part + 5].joint, model.view_joint);
    CHECK_EQ(model.parts[v.first_part + 5].weight, 2.0f / 256.0f);

    const sl_ninja_skin_check k = check_exact(c.model);
    CHECK_EQ(k.vertices, 3u);
    CHECK_EQ(k.most_nodes, 5u);
    CHECK_EQ(k.partial, 3u);
}

TEST_CASE("kit ninja: weighted writes of one node are one part at their weighted mean in its space where their "
          "weights share a sign, else a part each") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_2c(im, 0, 0, {{{0, 0, 0}, 64, 0}, {{1, 0, 0}, 384, 1}, {{0, 1, 0}, 128, 2}});
    vertices_2c(im, 2, 0, {{{4, 0, 0}, 192, 0}, {{2, 0, 0}, -128, 1}, {{0, 1, 0}, 128, 2}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().cpu_vertices, 0u);
    CHECK_EQ(c.counts().term_vertices, 1u);
    CHECK_EQ(model.view_joint, none); // every slot's weights add up to 1
    // Slot 0: 0 by 0.25 and 4 by 0.75, one part at 3.
    const Vertex& x = model.vertices[0];
    REQUIRE(rigid(model.parts.data(), x));
    CHECK(std::fabs(model.parts[x.first_part].position[0] - 3.0f) < 1e-6f);
    // Slot 1: 1 by 1.5 and 2 by -0.5, whose mean is no point of the node's: a part each.
    const Vertex& y = model.vertices[1];
    REQUIRE_EQ(y.part_count, 2u);
    CHECK_EQ(model.parts[y.first_part].weight, 1.5f);
    CHECK_EQ(model.parts[y.first_part].position[0], 1.0f);
    CHECK_EQ(model.parts[y.first_part + 1].weight, -0.5f);
    CHECK_EQ(model.parts[y.first_part + 1].position[0], 2.0f);
    // Slot 2: one point twice, one part of the weights' sum.
    const Vertex& z = model.vertices[2];
    REQUIRE(rigid(model.parts.data(), z));
    CHECK_EQ(model.parts[z.first_part].position[1], 1.0f);
    CHECK_EQ(check_exact(c.model).vertices, 3u);
}

TEST_CASE("kit ninja: one node's writes whose weights leave some of 1 are one part at their weighted mean of their "
          "weights' sum, and the view joint's the rest") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_2c(im, 0, 0, {{{2, 0, 0}, 64, 0}, {{1, 0, 0}, 256, 1}, {{0, 1, 0}, 256, 2}});
    vertices_2c(im, 2, 0, {{{6, 0, 0}, 64, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().term_vertices, 1u);
    REQUIRE_EQ(model.view_joint, 1u);
    // Slot 0: 2 by 0.25 and 6 by 0.25, one part at 4 by 0.5, and the view joint's 0.5.
    const Vertex& x = model.vertices[0];
    REQUIRE_EQ(x.part_count, 2u);
    const Part* parts = model.parts.data() + x.first_part;
    CHECK_EQ(parts[0].joint, 0u);
    CHECK_EQ(parts[0].weight, 0.5f);
    CHECK_EQ(parts[0].position[0], 4.0f);
    CHECK_EQ(parts[1].joint, model.view_joint);
    CHECK_EQ(parts[1].weight, 0.5f);
    CHECK(rigid(model.parts.data(), model.vertices[1]));
    CHECK_EQ(check_exact(c.model).vertices, 3u);
}

TEST_CASE("kit ninja: a colour write's normal, up in eye space, is the view joint's where its strip draws normals") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 0, 2);
    set_child(im, root, child);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_23(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 0xFFFFFFFFu);
    vertices_end(im);
    set_lists(im, m0, v0, 0);
    // The child adds a half of its points to slots 1 and 2, after the root's colour writes; its strip makes its
    // coordinates from the normals.
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    vertices_2c(im, 2, 0, {{{1, 0, 0}, 128, 1}, {{0, 1, 0}, 128, 2}}, {1, 0, 0});
    vertices_end(im);
    const uint32_t p1 = im.at();
    strips(im, 0x40, 0x40, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);
    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    REQUIRE_EQ(model.sections.size(), size_t{1});
    REQUIRE(model.sections[0].path == Path::plain_env);
    CHECK_EQ(c.counts().cpu_vertices, 0u);
    CHECK_EQ(c.counts().term_vertices, 3u);
    // Slot 0: the root's point with no normal, the view joint's up, and the view joint's -1 for the colour write.
    const Vertex& a = model.vertices[0];
    REQUIRE_EQ(a.part_count, 3u);
    const Part* parts = model.parts.data() + a.first_part;
    CHECK_EQ(parts[0].joint, 0u);
    CHECK_EQ(parts[0].normal[1], 0.0f);
    CHECK_EQ(parts[1].joint, model.view_joint);
    CHECK_EQ(parts[1].weight, 1.0f);
    CHECK_EQ(parts[1].normal[1], 1.0f);
    CHECK_EQ(parts[2].joint, model.view_joint);
    CHECK_EQ(parts[2].weight, -1.0f);
    // Slot 1: the child's half added, and -1.5 left.
    const Vertex& b1 = model.vertices[1];
    REQUIRE_EQ(b1.part_count, 4u);
    CHECK_EQ(model.parts[b1.first_part + 1].joint, 1u);
    CHECK_EQ(model.parts[b1.first_part + 1].normal[0], 1.0f);
    CHECK_EQ(model.parts[b1.first_part + 3].weight, -1.5f);
    CHECK_EQ(check_exact(c.model).vertices, 3u);

    // Drawn without normals, a colour write is its point alone.
    Built u;
    const uint32_t um = ninja_test::model(u.image);
    const uint32_t uv = u.image.at();
    vertices_23(u.image, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 0xFFFFFFFFu);
    vertices_end(u.image);
    const uint32_t up_strip = u.image.at();
    strips(u.image, 0x40, 1, {{0, 1, 2}});
    polygons_end(u.image);
    set_lists(u.image, um, uv, up_strip);
    Compiled unlit(u.src(), um, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(unlit.result, SL_OK);
    CHECK_EQ(unlit.counts().term_vertices, 0u);
    CHECK_EQ(unlit.model->view_joint, none);
}

TEST_CASE("kit ninja: a slot read before any write is the view joint's zero, counted") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 1, {{0, 1, 7}}); // unlit: no normals needed
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().unwritten_reads, 1u);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(model.view_joint, 1u);
    CHECK_EQ(model.joint_count, 2u);
    const Vertex& z = model.vertices[2];
    REQUIRE(rigid(model.parts.data(), z));
    CHECK_EQ(model.parts[z.first_part].joint, 1u);
    CHECK_EQ(model.parts[z.first_part].position[0], 0.0f);
    CHECK_EQ(model.parts[model.vertices[0].first_part].normal[1], 0.0f); // unlit: no normal
    CHECK_EQ(c.counts().term_vertices, 0u);
    // The section's joints: the node's, then the view joint, in its own map.
    const Section& s = model.sections[0];
    REQUIRE_EQ(s.joint_count, 2u);
    CHECK_EQ(model.joint_maps[s.first_joint], 0u);
    CHECK_EQ(model.joint_maps[s.first_joint + 1], 1u);
    CHECK_EQ(check_exact(c.model).vertices, 3u);
}

TEST_CASE("kit ninja: a cache chunk keeps the rest of its list for a later draw chunk") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x7);
    set_child(im, root, child);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    vertices_end(im);
    const uint32_t p0 = im.at();
    im.u16(0x04 | 3 << 8); // cache chunk 3: the strip after it is not drawn now
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m0, v0, p0);
    const uint32_t m1 = model(im);
    const uint32_t p1 = im.at();
    im.u16(0x05 | 3 << 8);   // draw chunk 3
    im.u16(0x05 | 9 << 8);   // never cached
    im.u16(0x04 | 200 << 8); // past the console's table
    polygons_end(im);
    set_lists(im, m1, 0, p1);
    set_model(im, root, m0);
    set_model(im, child, m1);

    Compiled c(b.src(), root, 0);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.sections, 1u);
    CHECK_EQ(n.triangles, 1u);
    CHECK_EQ(n.uncached_draws, 1u);
    CHECK_EQ(n.cp_overflows, 1u);
    CHECK_EQ(c.model->sections[0].node, 1u); // drawn by the draw chunk's node
}

TEST_CASE("kit ninja: material, texture and blend chunks set the state of the strips after them") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    strips(im, 0x40, 0, {{1, 3, 2}}); // the same state: the same section
    im.u16(0x11 | 0x0500);            // a diffuse material chunk, blend bits 0x0500
    im.u16(2);
    im.u16(0x2030);                 // green 0x20, blue 0x30
    im.u16(0x8010);                 // alpha 0x80, red 0x10
    im.u16(0x08 | 0x2000 | 0x4000); // texture chunk: s clamped, t mirrored
    im.u16(0x0123);
    im.u16(0x01 | 0x1200); // blend chunk
    im.u16(0x38);          // a volume chunk, read as a material chunk
    im.u16(0);
    strips(im, 0x41, 0, {{0, 0, 0, 1, 256, 0, 2, 0, 256}}, 3);
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().volume_chunks, 1u);
    REQUIRE_EQ(model.sections.size(), size_t{2});
    CHECK_EQ(model.sections[0].strip_count, 2u);
    CHECK_EQ(model.sections[0].vertex_count, 4u); // welded across the strips
    CHECK_EQ(model.sections[0].texture, -1);
    const Section& t = model.sections[1];
    CHECK(t.path == Path::textured);
    CHECK_EQ(t.material[0], 0x10);
    CHECK_EQ(t.material[1], 0x20);
    CHECK_EQ(t.material[2], 0x30);
    CHECK_EQ(t.material[3], 0x80);
    CHECK_EQ(t.texture, 0x123);
    const uint32_t* textures = nullptr;
    REQUIRE_EQ(sl_ninja_model_textures(c.model, &textures), 1u); // the texture chunk's, the untextured strips none
    CHECK_EQ(textures[0], 0x123u);
    CHECK_EQ(sl_ninja_model_textures(c.model, nullptr), 1u);
    CHECK_EQ(t.wrap_s, 0);
    CHECK_EQ(t.wrap_t, 2);
    CHECK_EQ(t.blend, 0x0000); // the volume chunk's
    CHECK((t.bits & strip_material_set) != 0);
    const Strip& last = model.strips[2];
    CHECK((last.bits & strip_blend_dirty) != 0);
    CHECK((model.strips[0].bits & strip_first) != 0);
    CHECK((model.strips[1].bits & strip_first) == 0);
    // Coordinates in 256ths for 0x41.
    CHECK_EQ(model.vertices[t.first_vertex + 1].uv[0], 1.0f);
    CHECK_EQ(model.vertices[t.first_vertex + 2].uv[1], 1.0f);
}

TEST_CASE("kit ninja: a colour list's strips take the colours and no normals") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_23(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 0x80102030u);
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x42, 0, {{0, 0, 0, 1, 4096, 0, 2, 0, 4096}}, 3);
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model& model = *c.model;
    CHECK_EQ(c.counts().cpu_vertices, 0u);
    REQUIRE_EQ(model.sections.size(), size_t{1});
    CHECK(model.sections[0].path == Path::color_textured);
    CHECK((model.sections[0].bits & strip_no_normal) != 0);
    CHECK((model.sections[0].bits & strip_lit) == 0);
    const Vertex& x = model.vertices[1];
    CHECK_EQ(x.colour[0], 0x10);
    CHECK_EQ(x.colour[1], 0x20);
    CHECK_EQ(x.colour[2], 0x30);
    CHECK_EQ(x.colour[3], 0x80);
    CHECK_EQ(x.uv[0], 1.0f); // 4096ths for 0x42
    REQUIRE(rigid(model.parts.data(), x));
    CHECK_EQ(model.parts[x.first_part].normal[1], 0.0f);
}

TEST_CASE("kit ninja: other chunks are counted, and strips cut short are kept up to their last whole run") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    chunk_header(im, 0x21, 0, 1, 1); // not a type the console's list writes
    im.u32(0);
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x43, 0, {{0, 1, 2}});    // ignored
    strips(im, 0x41, 0x40, {{0, 1, 2}}); // the environment path: one short a vertex, entry + 2
    // Two runs, the second claiming more vertices than the chunk holds.
    im.u16(0x40);
    im.u16(1 + 4 + 2);
    im.u16(2);
    im.u16(3), im.u16(0), im.u16(1), im.u16(2);
    im.u16(5), im.u16(1);
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    const sl_ninja_model_counts n = c.counts();
    CHECK_EQ(n.ignored_vertex_chunks, 1u);
    CHECK_EQ(n.ignored_strip_chunks, 1u);
    CHECK_EQ(n.env_uv_strips, 1u);
    CHECK_EQ(n.unreadable, 1u);
    const sl_ninja_model& model = *c.model;
    REQUIRE_EQ(model.sections.size(), size_t{2});
    CHECK(model.sections[0].path == Path::env_uv);
    // Entry + 2: slots 2, 3 and 4, the last never written.
    CHECK_EQ(model.parts[model.vertices[model.sections[0].first_vertex].first_part].position[1], 1.0f);
    CHECK_EQ(n.unwritten_reads, 1u);
    CHECK_EQ(model.sections[1].index_count, 3u);
}

TEST_CASE("kit ninja: triangles of two equal vertices are left out") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 0, 1, 2}});
    polygons_end(im);
    set_lists(im, m, v, p);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK_EQ(c.counts().triangles, 1u);
    CHECK_EQ(c.counts().vertices, 3u);
}

TEST_CASE("kit ninja: matrices read in the other layout are counted and left to the CPU") {
    // A position chunk after a colour chunk reads the plain matrix as a paired one; a colour float chunk before one
    // reads the paired matrix as plain rows.
    for (const bool after_colour : {true, false}) {
        Built b;
        Image& im = b.image;
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        if (after_colour) {
            vertices_23(im, 8, {{0, 0, 0}}, 0xFFFFFFFFu);
            vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
        } else {
            vertices_2a(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 255.0f);
        }
        vertices_end(im);
        const uint32_t p = im.at();
        strips(im, 0x40, 1, {{0, 1, 2}});
        polygons_end(im);
        set_lists(im, m, v, p);
        Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(c.counts().scrambled_vertices, 3u);
        CHECK_EQ(c.counts().cpu_vertices, 3u);
    }
    {
        // After a colour chunk, a colour float chunk reads its matrix right.
        Built b;
        Image& im = b.image;
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        vertices_23(im, 8, {{0, 0, 0}}, 0xFFFFFFFFu);
        vertices_2a(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, 255.0f);
        vertices_end(im);
        const uint32_t p = im.at();
        strips(im, 0x42, 0, {{0, 0, 0, 1, 0, 0, 2, 0, 0}}, 3);
        polygons_end(im);
        set_lists(im, m, v, p);
        Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(c.counts().scrambled_vertices, 0u);
        CHECK_EQ(c.counts().cpu_vertices, 0u);
        // The colour as the float's unsigned word: 255 is 0x000000FF, alpha 0.
        const Vertex& x = c.model->vertices[0];
        CHECK_EQ(x.colour[2], 0xFF);
        CHECK_EQ(x.colour[3], 0x00);
    }
}

TEST_CASE("kit ninja: the key is the values read, the same in either byte order") {
    uint64_t keys[3] = {};
    for (int i = 0; i < 3; ++i) {
        Built b(i == 1);
        if (i == 2)
            b.image.base = 0x40000; // other addresses: the same key
        const uint32_t m = square_model(b.image, 0);
        Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(c.result, SL_OK);
        keys[i] = sl_ninja_model_key(c.model);
    }
    CHECK(keys[0] != 0);
    CHECK_EQ(keys[0], keys[1]);
    CHECK_EQ(keys[0], keys[2]);
    Built b;
    const uint32_t m = square_model(b.image, 1);
    Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL);
    REQUIRE_EQ(c.result, SL_OK);
    CHECK(sl_ninja_model_key(c.model) != keys[0]);
}

namespace {

// The lists of the host tree's test: the root's writes, of a weighted chunk too, and its child's strip of them.
void host_test_lists(Image& im, uint32_t& vertices, uint32_t& polygons) {
    vertices = im.at();
    vertices_29(im, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}});
    vertices_2c(im, 0, 3, {{{1, 1, 0}, 256, 0}});
    vertices_end(im);
    polygons = im.at();
    strips(im, 0x40, 0, {{0, 1, 2, 3}});
    polygons_end(im);
}

sl_ninja_host_object host_object(uint32_t flags, float x, float y) {
    sl_ninja_host_object o{};
    o.flags = flags;
    o.position[0] = x;
    o.position[1] = y;
    o.scale[0] = o.scale[1] = o.scale[2] = 1.0f;
    o.quaternion_w = 1.0f;
    return o;
}

} // namespace

TEST_CASE("kit ninja: a tree in the host's memory compiles as the same tree from the console's bytes") {
    // The tree from the console's bytes: a root that writes, its child that draws, and the child's sibling.
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 5, 0, 0);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 2, 0);
    const uint32_t sibling = object(im, 0x7);
    set_child(im, root, child);
    set_sibling(im, child, sibling);
    const uint32_t writes = model(im);
    const uint32_t draws = model(im);
    uint32_t v = 0, p = 0;
    host_test_lists(im, v, p);
    set_lists(im, writes, v, 0);
    set_lists(im, draws, 0, p);
    set_model(im, root, writes);
    set_model(im, child, draws);

    // The same tree as a host build keeps it: host structures, the lists' words in the host's order.
    Image lists;
    lists.host = true;
    uint32_t hv = 0, hp = 0;
    host_test_lists(lists, hv, hp);
    const uint8_t* base = lists.b.data();
    const sl_ninja_host_chunk_model host_writes{base + (hv - lists.base), nullptr, {0, 0, 0}, 2.0f};
    const sl_ninja_host_chunk_model host_draws{nullptr, base + (hp - lists.base), {0, 0, 0}, 2.0f};
    sl_ninja_host_object host_root = host_object(SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 5, 0);
    sl_ninja_host_object host_child = host_object(SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 0, 2);
    sl_ninja_host_object host_sibling = host_object(0x7, 0, 0);
    host_root.model = &host_writes;
    host_root.child = &host_child;
    host_child.model = &host_draws;
    host_child.sibling = &host_sibling;

    for (const uint32_t flags : {0u, SL_NINJA_COMPILE_MOTION, SL_NINJA_COMPILE_ALL_NODES}) {
        Compiled c(b.src(), root, flags);
        REQUIRE_EQ(c.result, SL_OK);
        sl_ninja_model* model = nullptr;
        sl_ninja_host_node nodes[4] = {};
        REQUIRE_EQ(sl_ninja_compile_chunk_host(&host_root, flags, &model, nodes, 4), SL_OK);
        REQUIRE(model != nullptr);
        CHECK_EQ(sl_ninja_model_key(model), sl_ninja_model_key(c.model));
        const sl_ninja_model_node* want = nullptr;
        const sl_ninja_model_node* got = nullptr;
        REQUIRE_EQ(sl_ninja_model_nodes(c.model, &want), 3u);
        REQUIRE_EQ(sl_ninja_model_nodes(model, &got), 3u);
        for (uint32_t i = 0; i < 3; ++i) {
            CHECK_EQ(got[i].parent, want[i].parent);
            CHECK_EQ(got[i].flags, want[i].flags);
            CHECK(std::memcmp(&got[i].node, &want[i].node, sizeof got[i].node) == 0);
        }
        CHECK(nodes[0].object == &host_root);
        CHECK(nodes[0].model == &host_writes);
        CHECK(nodes[1].object == &host_child);
        CHECK(nodes[1].model == &host_draws);
        CHECK(nodes[2].object == &host_sibling);
        CHECK(nodes[2].model == nullptr);
        CHECK(nodes[3].object == nullptr); // past the model's nodes: untouched
        sl_ninja_model_counts got_counts{}, want_counts = c.counts();
        REQUIRE_EQ(sl_ninja_model_get_counts(model, &got_counts), SL_OK);
        CHECK_EQ(got_counts.vertices, want_counts.vertices);
        CHECK_EQ(got_counts.triangles, want_counts.triangles);
        CHECK(got_counts.triangles > 0u);
        sl_ninja_model_release(model);
    }

    // One model alone; a capacity short of the nodes writes the first only, and none writes nothing.
    {
        Compiled c(b.src(), draws, SL_NINJA_COMPILE_MODEL);
        REQUIRE_EQ(c.result, SL_OK);
        sl_ninja_model* model = nullptr;
        sl_ninja_host_node node{};
        REQUIRE_EQ(sl_ninja_compile_chunk_host(&host_draws, SL_NINJA_COMPILE_MODEL, &model, &node, 1), SL_OK);
        CHECK_EQ(sl_ninja_model_key(model), sl_ninja_model_key(c.model));
        CHECK(node.object == nullptr);
        CHECK(node.model == &host_draws);
        sl_ninja_model_release(model);
        sl_ninja_host_node short_nodes[2] = {};
        REQUIRE_EQ(sl_ninja_compile_chunk_host(&host_root, 0, &model, short_nodes, 1), SL_OK);
        CHECK(short_nodes[0].object == &host_root);
        CHECK(short_nodes[1].object == nullptr);
        sl_ninja_model_release(model);
        REQUIRE_EQ(sl_ninja_compile_chunk_host(&host_root, 0, &model, nullptr, 0), SL_OK);
        CHECK_EQ(sl_ninja_model_nodes(model, nullptr), 3u);
        sl_ninja_model_release(model);
    }

    // A tree that loops is read once, and walked as the console's bytes of it are.
    {
        Built loop;
        const uint32_t la = object(loop.image, 0x7);
        const uint32_t lc = object(loop.image, 0x7);
        const uint32_t ld = object(loop.image, 0x7);
        set_child(loop.image, la, lc);
        set_child(loop.image, lc, la);
        set_sibling(loop.image, lc, ld);
        set_sibling(loop.image, ld, lc);
        Compiled want(loop.src(), la, 0);
        REQUIRE_EQ(want.result, SL_OK);
        sl_ninja_host_object a = host_object(0x7, 0, 0), c = host_object(0x7, 0, 0), d = host_object(0x7, 0, 0);
        a.child = &c;
        c.child = &a; // back to an ancestor
        c.sibling = &d;
        d.sibling = &c; // a sibling list that loops
        sl_ninja_model* model = nullptr;
        REQUIRE_EQ(sl_ninja_compile_chunk_host(&a, 0, &model, nullptr, 0), SL_OK);
        CHECK_EQ(sl_ninja_model_nodes(model, nullptr), 3u);
        CHECK_EQ(sl_ninja_model_key(model), sl_ninja_model_key(want.model));
        sl_ninja_model_counts counts{};
        REQUIRE_EQ(sl_ninja_model_get_counts(model, &counts), SL_OK);
        CHECK_EQ(counts.unreadable, want.counts().unreadable);
        CHECK(counts.unreadable > 0u);
        sl_ninja_model_release(model);
    }

    // Bad arguments, and a list with a chunk Ninja does not define.
    sl_ninja_model* model = reinterpret_cast<sl_ninja_model*>(&host_root);
    sl_ninja_host_node node{};
    CHECK_EQ(sl_ninja_compile_chunk_host(nullptr, 0, &model, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK(model == nullptr);
    CHECK_EQ(sl_ninja_compile_chunk_host(&host_root, 0, nullptr, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_compile_chunk_host(&host_root, 0, &model, nullptr, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_compile_chunk_host(&host_root, 0x80000000u, &model, &node, 1), SL_ERROR_INVALID_ARGUMENT);
    Image bad;
    bad.host = true;
    bad.u32(0x33u | 1u << 16);
    bad.u32(0);
    bad.u32(0xFFu);
    const sl_ninja_host_chunk_model unknown{bad.b.data(), nullptr, {0, 0, 0}, 0.0f};
    CHECK_EQ(sl_ninja_compile_chunk_host(&unknown, SL_NINJA_COMPILE_MODEL, &model, nullptr, 0), SL_ERROR_UNSUPPORTED);
    CHECK(model == nullptr);
}

TEST_CASE("kit ninja: a float to an unsigned word as the console converts it") {
    CHECK_EQ(cvt_fp2unsigned(3.75f), 3u);
    CHECK_EQ(cvt_fp2unsigned(-0.0f), 0u);
    CHECK_EQ(cvt_fp2unsigned(-1.0f), 0u);
    CHECK_EQ(cvt_fp2unsigned(3.0e9f), 3000000000u);
    CHECK_EQ(cvt_fp2unsigned(5.0e9f), 0xFFFFFFFFu);
    CHECK_EQ(cvt_fp2unsigned(std::nanf("")), 0xFFFFFFFFu);
    CHECK_EQ(cvt_fp2unsigned(INFINITY), 0xFFFFFFFFu);
    CHECK_EQ(cvt_fp2unsigned(-INFINITY), 0u);
}

TEST_CASE("kit ninja: a matrix read in the other layout") {
    sl_mat34 c{};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            c.m[r][k] = static_cast<float>(4 * r + k);
    sl_mat34 out{};
    layout_matrix(c, Layout::correct, out);
    CHECK(std::memcmp(&out, &c, sizeof c) == 0);
    layout_matrix(c, Layout::p, out);
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            CHECK_EQ(out.m[r][k], static_cast<float>(3 * k + r));
    layout_matrix(c, Layout::q, out);
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k) {
            const int i = 4 * r + k;
            CHECK_EQ(out.m[r][k], static_cast<float>(4 * (i % 3) + i / 3));
        }
}
