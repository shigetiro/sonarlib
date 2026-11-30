// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's chunk compile: object trees walked as the console's draw walks them, vertex lists written into the
// vertex cache's slots, polygon lists' strips reading them, and each read made a vertex in its writers' space or left
// to the CPU, from bytes in the console's order and the host's.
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
    // Each vertex the record's position in its node's space, drawn by the node.
    const Vertex& v1 = model.vertices[s.first_vertex + 1];
    CHECK(v1.place == Place::node);
    CHECK_EQ(v1.position[0], 1.0f);
    CHECK_EQ(v1.normal[1], 1.0f); // the first strip is lit: its normals are drawn
    CHECK_EQ(v1.joints[0], 0u);
    CHECK_EQ(v1.weights[0], 1.0f);
    CHECK_EQ(model.joint_count, 1u);
    CHECK_EQ(model.view_joint, none);
    // Render is not running here: no core mesh or model.
    CHECK_EQ(model.mesh.id, 0u);
    CHECK_EQ(model.vertex_size, 40u);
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
        CHECK(vx.place == Place::node);
        CHECK_EQ(vx.joints[0], 0u); // the root's joint: it wrote them
    }
    CHECK_EQ(model.vertices[1].position[0], 1.0f);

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

TEST_CASE("kit ninja: weighted vertices of two nodes that meet at rest blend by the nodes' rest joints") {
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
    // The child's records in its own space: one to the left of the root's, the same points at rest.
    vertices_2c(im, 2, 0, {{{1, 0, 0}, 128, 0}, {{1, 1, 0}, 192, 1}});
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
    REQUIRE_EQ(model.sections.size(), size_t{1});
    // Two nodes and their two rest joints.
    CHECK_EQ(model.joint_count, 4u);
    CHECK_EQ(model.rest_joints.size(), size_t{2});
    const Vertex& a = model.vertices[0];
    CHECK(a.place == Place::rest);
    CHECK_EQ(a.joint_count, 2u);
    CHECK_EQ(a.position[0], 2.0f);
    CHECK_EQ(a.weights[0] + a.weights[1], 1.0f);
    const Vertex& b1 = model.vertices[1];
    CHECK(b1.place == Place::rest);
    CHECK_EQ(b1.weights[0], 0.25f);
    CHECK_EQ(b1.weights[1], 0.75f);
    // Slot 2, one root write of weight 1: in the root's space.
    const Vertex& c2 = model.vertices[2];
    CHECK(c2.place == Place::node);
    CHECK_EQ(c2.joints[0], 0u);
    CHECK_EQ(model.vertex_size, 56u);

    // The cache's sums at rest are the vertices' positions.
    sl_mat34 rest[2];
    REQUIRE_EQ(sl_ninja_pose(c.model, nullptr, nullptr, rest, 2), 2u);
    float pos[3], nrm[3];
    REQUIRE(evaluate(model, model.vertices[1].value, rest, pos, nrm));
    CHECK(std::fabs(pos[0] - 2.0f) < 1e-6f);
    CHECK(std::fabs(pos[1] - 1.0f) < 1e-6f);
    CHECK(std::fabs(nrm[1] - 1.0f) < 1e-6f);
    CHECK(!evaluate(model, static_cast<uint32_t>(model.values.size()), rest, pos, nrm));
}

TEST_CASE("kit ninja: under SL_NINJA_COMPILE_EXACT_BLEND a vertex of five nodes, or of writes that disagree at rest, "
          "is left to the CPU") {
    for (const bool disagree : {false, true}) {
        Built b;
        Image& im = b.image;
        const uint32_t count = disagree ? 2 : 5;
        uint32_t parent = 0;
        uint32_t root = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const uint32_t node = object(im, 0x7);
            const uint32_t m = model(im);
            const uint32_t v = im.at();
            const float x = disagree && i == 1 ? 9.0f : 0.0f;
            vertices_2c(im, i == 0 ? 0 : 2, 0, {{{x, 0, 0}, 51, 0}, {{x, 1, 0}, 51, 1}, {{x, 2, 0}, 51, 2}});
            vertices_end(im);
            uint32_t p = 0;
            if (i + 1 == count) {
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
        Compiled c(b.src(), root, SL_NINJA_COMPILE_EXACT_BLEND);
        REQUIRE_EQ(c.result, SL_OK);
        const sl_ninja_model& model = *c.model;
        CHECK_EQ(c.counts().cpu_vertices, 3u);
        CHECK_EQ(c.counts().mean_vertices, 0u);
        REQUIRE_EQ(model.sections.size(), size_t{1});
        CHECK((model.sections[0].bits & strip_cpu) != 0);
        CHECK_EQ(model.view_joint, count);
        CHECK_EQ(model.joint_count, count + 1);
        CHECK(model.vertices[0].place == Place::cpu);
        CHECK_EQ(model.vertices[0].joints[0], model.view_joint);
    }
}

TEST_CASE("kit ninja: a vertex of five nodes folds the lightest's weight into its nearest ancestor left, to four") {
    // A chain of five nodes at rest where they stand, each writing the three slots at the same points.
    Built b;
    Image& im = b.image;
    const uint8_t weight[5] = {64, 64, 48, 48, 32};
    uint32_t parent = 0;
    uint32_t root = 0;
    for (uint32_t i = 0; i < 5; ++i) {
        const uint32_t node = object(im, 0x7);
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        vertices_2c(im, i == 0 ? 0 : 2, 0,
                    {{{1, 0, 0}, weight[i], 0}, {{1, 1, 0}, weight[i], 1}, {{1, 2, 0}, weight[i], 2}});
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
    CHECK_EQ(c.counts().mean_vertices, 3u);
    REQUIRE_EQ(model.sections.size(), size_t{1});
    CHECK((model.sections[0].bits & strip_cpu) == 0);
    const Vertex& v = model.vertices[1];
    REQUIRE(v.place == Place::rest);
    REQUIRE_EQ(v.joint_count, 4u);
    // The last node, the lightest, gave its weight to its parent; the sum stays.
    const uint32_t nodes = static_cast<uint32_t>(model.nodes.size());
    const float want[4] = {0.25f, 0.25f, 0.1875f, 0.3125f};
    float sum = 0.0f;
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t r = v.joints[k] - nodes;
        REQUIRE(r < model.rest_joints.size());
        CHECK_EQ(model.rest_joints[r], k);
        CHECK_EQ(v.weights[k], want[k]);
        sum += v.weights[k];
    }
    CHECK_EQ(sum, 1.0f);
    CHECK(std::fabs(v.position[0] - 1.0f) < 1e-6f);
    CHECK(std::fabs(v.position[1] - 1.0f) < 1e-6f);

    // The console's sum at rest, and in a pose that moves every node alike.
    sl_mat34 turn = {};
    turn.m[0][1] = -1.0f, turn.m[1][0] = 1.0f, turn.m[2][2] = 1.0f;
    turn.m[0][3] = 5.0f, turn.m[1][3] = -2.0f, turn.m[2][3] = 0.5f;
    const auto apply = [](const sl_mat34& a, const float* p, float* out) {
        for (int r = 0; r < 3; ++r)
            out[r] = a.m[r][0] * p[0] + a.m[r][1] * p[1] + a.m[r][2] * p[2] + a.m[r][3];
    };
    const sl_mat34* const roots[] = {nullptr, &turn};
    for (const sl_mat34* at : roots) {
        sl_mat34 mats[5];
        REQUIRE_EQ(sl_ninja_pose(c.model, nullptr, at, mats, 5), 5u);
        float blended[3] = {};
        for (uint32_t k = 0; k < v.joint_count; ++k) {
            const uint32_t r = v.joints[k] - nodes;
            float local[3], world[3];
            apply(model.rest_inverse[r], v.position, local);
            apply(mats[model.rest_joints[r]], local, world);
            for (int i = 0; i < 3; ++i)
                blended[i] += v.weights[k] * world[i];
        }
        float pos[3], nrm[3];
        REQUIRE(evaluate(model, v.value, mats, pos, nrm));
        for (int i = 0; i < 3; ++i)
            CHECK(std::fabs(blended[i] - pos[i]) < 1e-5f);
    }

    // Under SL_NINJA_COMPILE_EXACT_BLEND the CPU sums it.
    Compiled exact(b.src(), root, SL_NINJA_COMPILE_EXACT_BLEND);
    REQUIRE_EQ(exact.result, SL_OK);
    CHECK_EQ(exact.counts().cpu_vertices, 3u);
    CHECK_EQ(exact.counts().mean_vertices, 0u);
    CHECK(sl_ninja_model_key(exact.model) != sl_ninja_model_key(c.model));
}

TEST_CASE("kit ninja: weighted writes of two nodes that do not meet at rest draw at their weighted mean there") {
    Built b;
    Image& im = b.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL, 1, 0, 0);
    set_child(im, root, child);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_2c(im, 0, 0, {{{2, 0, 0}, 128, 0}, {{2, 1, 0}, 64, 1}, {{2, 2, 0}, 128, 2}});
    vertices_end(im);
    set_lists(im, m0, v0, 0);
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    // Slot 1's child record is at (4, 1, 0) at rest, two from the root's; slots 0 and 2 meet.
    vertices_2c(im, 2, 0, {{{1, 0, 0}, 128, 0}, {{3, 1, 0}, 192, 1}, {{1, 2, 0}, 128, 2}});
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
    CHECK_EQ(c.counts().mean_vertices, 1u);
    REQUIRE_EQ(model.vertices.size(), size_t{3});
    const Vertex& v = model.vertices[1];
    REQUIRE(v.place == Place::rest);
    REQUIRE_EQ(v.joint_count, 2u);
    // The mean of (2, 1, 0) by 0.25 and (4, 1, 0) by 0.75.
    CHECK(std::fabs(v.position[0] - 3.5f) < 1e-6f);
    CHECK(std::fabs(v.position[1] - 1.0f) < 1e-6f);
    CHECK_EQ(v.weights[0], 0.25f);
    CHECK_EQ(v.weights[1], 0.75f);

    // Blended by the nodes' joints, each its matrix over its rest matrix: the console's sum at rest, and in a pose that
    // moves both nodes alike.
    sl_mat34 turn = {};
    turn.m[0][1] = -1.0f, turn.m[1][0] = 1.0f, turn.m[2][2] = 1.0f; // a quarter turn about z
    turn.m[0][3] = 5.0f, turn.m[1][3] = -2.0f, turn.m[2][3] = 0.5f;
    const auto apply = [](const sl_mat34& a, const float* p, float* out) {
        for (int r = 0; r < 3; ++r)
            out[r] = a.m[r][0] * p[0] + a.m[r][1] * p[1] + a.m[r][2] * p[2] + a.m[r][3];
    };
    const uint32_t nodes = static_cast<uint32_t>(model.nodes.size());
    const sl_mat34* const roots[] = {nullptr, &turn};
    for (const sl_mat34* at : roots) {
        sl_mat34 mats[2];
        REQUIRE_EQ(sl_ninja_pose(c.model, nullptr, at, mats, 2), 2u);
        float blended[3] = {};
        for (uint32_t k = 0; k < v.joint_count; ++k) {
            const uint32_t r = v.joints[k] - nodes;
            REQUIRE(r < model.rest_joints.size());
            float local[3], world[3];
            apply(model.rest_inverse[r], v.position, local);
            apply(mats[model.rest_joints[r]], local, world);
            for (int i = 0; i < 3; ++i)
                blended[i] += v.weights[k] * world[i];
        }
        float pos[3], nrm[3];
        REQUIRE(evaluate(model, v.value, mats, pos, nrm));
        for (int i = 0; i < 3; ++i)
            CHECK(std::fabs(blended[i] - pos[i]) < 1e-5f);
    }

    // Under SL_NINJA_COMPILE_EXACT_BLEND the CPU sums it, and the strip with it.
    Compiled exact(b.src(), root, SL_NINJA_COMPILE_EXACT_BLEND);
    REQUIRE_EQ(exact.result, SL_OK);
    CHECK_EQ(exact.counts().cpu_vertices, 3u);
    CHECK_EQ(exact.counts().mean_vertices, 0u);
    CHECK(sl_ninja_model_key(exact.model) != sl_ninja_model_key(c.model));
}

TEST_CASE("kit ninja: weighted writes of one node at points that differ are their weighted mean in its space") {
    Built b;
    Image& im = b.image;
    const uint32_t m = model(im);
    const uint32_t v = im.at();
    vertices_2c(im, 0, 0, {{{0, 0, 0}, 64, 0}, {{1, 0, 0}, 128, 1}, {{0, 1, 0}, 256, 2}});
    vertices_2c(im, 2, 0, {{{4, 0, 0}, 192, 0}});
    vertices_end(im);
    const uint32_t p = im.at();
    strips(im, 0x40, 0, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m, v, p);
    for (const uint32_t flags : {0u, static_cast<uint32_t>(SL_NINJA_COMPILE_EXACT_BLEND)}) {
        Compiled c(b.src(), m, SL_NINJA_COMPILE_MODEL | flags);
        REQUIRE_EQ(c.result, SL_OK);
        CHECK_EQ(c.counts().cpu_vertices, 0u);
        CHECK_EQ(c.counts().mean_vertices, 0u);
        const Vertex& x = c.model->vertices[0];
        CHECK(x.place == Place::node);
        CHECK_EQ(x.weights[0], 1.0f);
        CHECK(std::fabs(x.position[0] - 3.0f) < 1e-6f); // 0 by 0.25 and 4 by 0.75
    }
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
    CHECK(z.place == Place::view);
    CHECK_EQ(z.joints[0], 1u);
    CHECK_EQ(z.position[0], 0.0f);
    CHECK_EQ(model.vertices[0].normal[1], 0.0f); // unlit: no normal
    // The section's joints: the node's, then the view joint, in its own map.
    const Section& s = model.sections[0];
    REQUIRE_EQ(s.joint_count, 2u);
    CHECK_EQ(model.joint_maps[s.first_joint], 0u);
    CHECK_EQ(model.joint_maps[s.first_joint + 1], 1u);
    CHECK_EQ(z.local_joints[0], 1u);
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
    CHECK_EQ(x.normal[1], 0.0f);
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
    CHECK_EQ(model.vertices[model.sections[0].first_vertex].position[1], 1.0f);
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
