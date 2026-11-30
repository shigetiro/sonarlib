// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's morphs (sl_ninja_morph_create, sl_ninja_chunk_desc.morph) on the null sink, read back through frame
// captures: a draw of a morph at its keys' weights against a draw of a compile of the records those weights blend, as
// a game that writes the weighted sum of its models' records into a model's own draws them; on a node's own vertices,
// on weighted vertices drawn by core's terms, and in a CPU section; the counts of what a morph does not move as a key's
// compile would; and the refusals.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

// A morph the test owns.
class Morph {
  public:
    Morph(const sl_ninja_model* base, std::initializer_list<const sl_ninja_model*> keys, uint32_t flags = 0,
          const uint32_t* moved_nodes = nullptr) {
        const std::vector<const sl_ninja_model*> list(keys);
        sl_ninja_morph_desc d{};
        d.base = base;
        d.keys = list.data();
        d.key_count = static_cast<uint32_t>(list.size());
        d.flags = flags;
        d.moved_nodes = moved_nodes;
        result = sl_ninja_morph_create(&d, &morph);
    }
    ~Morph() { sl_ninja_morph_destroy(morph); }
    Morph(const Morph&) = delete;
    Morph& operator=(const Morph&) = delete;
    sl_ninja_morph_counts counts() const {
        sl_ninja_morph_counts c{};
        CHECK_EQ(sl_ninja_morph_get_counts(morph, &c), SL_OK);
        return c;
    }

    sl_ninja_morph* morph = nullptr;
    sl_result result = SL_ERROR_INVALID_ARGUMENT;
};

// A desc for one draw of model: matrices for its nodes, texture 0 the one given, the game's environment matrix the
// identity, so that an environment strip's coordinates are its normal's x and y in eye space.
sl_ninja_chunk_desc chunk_desc(const sl_ninja_model* model, const sl_mat34* matrices,
                               const sl_ninja_draw_texture* texture = nullptr) {
    sl_ninja_chunk_desc d{};
    d.matrices = matrices;
    d.matrix_count = static_cast<uint32_t>(model->nodes.size());
    d.textures = texture;
    d.texture_count = texture ? 1u : 0u;
    d.ambient[0] = d.ambient[1] = d.ambient[2] = 128;
    d.ambient[3] = 255;
    for (uint8_t& m : d.start.material)
        m = 255;
    d.start.texture = 0;
    d.environment = &identity;
    return d;
}

// Two frames drawn alike: the same draws, and each triangle's vertices at the same clip positions, normals and
// first texture coordinates, within tolerance.
void check_alike(const Frame& a, const Frame& b, float tolerance) {
    REQUIRE_EQ(a.result, SL_OK);
    REQUIRE_EQ(b.result, SL_OK);
    REQUIRE_EQ(a.draws(), b.draws());
    REQUIRE_EQ(a.capture().triangle_count, b.capture().triangle_count);
    CHECK(a.capture().triangle_count > 0);
    for (uint32_t t = 0; t < a.capture().triangle_count; ++t) {
        const sl_capture_triangle& x = a.capture().triangles[t];
        const sl_capture_triangle& y = b.capture().triangles[t];
        CHECK_EQ(x.draw, y.draw);
        for (uint32_t k = 0; k < 3; ++k) {
            for (int c = 0; c < 4; ++c)
                CHECK_NEAR(x.v[k].clip[c], y.v[k].clip[c], tolerance);
            for (int c = 0; c < 3; ++c)
                CHECK_NEAR(x.v[k].normal[c], y.v[k].normal[c], tolerance);
            for (int c = 0; c < 2; ++c)
                CHECK_NEAR(x.v[k].texcoord[0][c], y.v[k].texcoord[0][c], tolerance);
        }
    }
}

P mix(const P& a, float wa, const P& b, float wb) {
    return {wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z};
}
P unit(const P& p) {
    const float l = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    return {p.x / l, p.y / l, p.z / l};
}

// A node's square: four points and their normal, in a 0x29 chunk drawn by one environment strip.
struct Square {
    P points[4];
    P normal;
};

// A tree of two nodes, each with its square; the child's object at (0, 1, 0).
uint32_t square_tree(Image& im, const Square& root_square, const Square& child_square) {
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x6, 0, 1, 0);
    const Square* squares[2] = {&root_square, &child_square};
    const uint32_t nodes[2] = {root, child};
    for (int i = 0; i < 2; ++i) {
        const Square& s = *squares[i];
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        vertices_29(im, 0, {s.points[0], s.points[1], s.points[2], s.points[3]}, s.normal);
        vertices_end(im);
        const uint32_t p = im.at();
        strips(im, 0x40, 0x40, {{0, 1, 2, 3}});
        polygons_end(im);
        set_lists(im, m, v, p);
        set_model(im, nodes[i], m);
    }
    set_child(im, root, child);
    return root;
}

Square moved(const Square& s, const P& by, const P& normal) {
    Square out = s;
    for (P& p : out.points)
        p = {p.x + by.x, p.y + by.y, p.z + by.z};
    out.normal = normal;
    return out;
}

// What a 0x2C chunk writes: each point's slot and weight.
struct Weighted {
    P points[3];
    int16_t weights[3];
};

// A tree of two nodes, the child's object at (0, 1, 0): the root writes its three slots by weight, the child adds to
// them by weight and draws them with one strip, by core's terms; or, scrambled, after a colour chunk that has the
// child's writes read the plain matrix as a paired one, summed on the CPU.
uint32_t weighted_tree(Image& im, const Weighted& root_writes, const Weighted& child_writes, bool scrambled = false) {
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x6, 0, 1, 0);
    const Weighted* writes[2] = {&root_writes, &child_writes};
    const uint32_t nodes[2] = {root, child};
    for (uint32_t i = 0; i < 2; ++i) {
        const Weighted& w = *writes[i];
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        if (scrambled && i == 1)
            vertices_23(im, 8, {{0, 0, 0}}, 0xFFFFFFFFu);
        vertices_2c(im, i == 0 ? 0 : 2, 0,
                    {{w.points[0], w.weights[0], 0}, {w.points[1], w.weights[1], 1}, {w.points[2], w.weights[2], 2}});
        vertices_end(im);
        uint32_t p = 0;
        if (i == 1) {
            p = im.at();
            strips(im, 0x40, 0x01, {{0, 1, 2}});
            polygons_end(im);
        }
        set_lists(im, m, v, p);
        set_model(im, nodes[i], m);
    }
    set_child(im, root, child);
    return root;
}

Weighted shifted(const Weighted& w, const P& by, int16_t weight = 0) {
    Weighted out = w;
    for (uint32_t i = 0; i < 3; ++i) {
        out.points[i] = {w.points[i].x + by.x, w.points[i].y + by.y, w.points[i].z + by.z};
        if (weight)
            out.weights[i] = weight;
    }
    return out;
}

// The root's and the child's writes at half weight each, which meet at rest: (0, 0, 0), (1, 0, 0) and (0, 1, 0).
const Weighted root_half = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}}, {128, 128, 128}};
const Weighted child_half = {{{0, -1, 0}, {1, -1, 0}, {0, 0, 0}}, {128, 128, 128}};

} // namespace

TEST_CASE("kit ninja: a morph draws each node's records at the keys' weights as a compile of the blended records") {
    Library lib;
    Draw draw;
    Texture rgba;
    // The base: a square at z 0 on the root and one at z 5 on the child, normals up. Key 0 moves the root's by
    // (1, 0, 0) and turns its normal; key 1 moves the child's by (0, 2, 0) and turns its normal.
    const Square root_base = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, up};
    const Square child_base = {{{0, 0, 5}, {1, 0, 5}, {0, 1, 5}, {1, 1, 5}}, up};
    const Square root_key = moved(root_base, {1, 0, 0}, {0.6f, 0.8f, 0});
    const Square child_key = moved(child_base, {0, 2, 0}, {0, 0.8f, 0.6f});
    const float w0 = 0.25f, w1 = 0.75f;
    for (const bool normalize : {false, true}) {
        // The records the weights blend, as the game writes them: each key's at its weight, the normal made unit
        // length under normalize.
        const auto blend = [&](const Square& key0, const Square& key1) {
            Square out;
            for (int i = 0; i < 4; ++i)
                out.points[i] = mix(key0.points[i], w0, key1.points[i], w1);
            out.normal = mix(key0.normal, w0, key1.normal, w1);
            if (normalize)
                out.normal = unit(out.normal);
            return out;
        };
        Built b;
        const uint32_t base = square_tree(b.image, root_base, child_base);
        const uint32_t key0 = square_tree(b.image, root_key, child_base);
        const uint32_t key1 = square_tree(b.image, root_base, child_key);
        const uint32_t blended = square_tree(b.image, blend(root_key, root_base), blend(child_base, child_key));
        Compiled cb(b.src(), base, 0), c0(b.src(), key0, 0), c1(b.src(), key1, 0), cx(b.src(), blended, 0);
        REQUIRE_EQ(cb.result, SL_OK);
        REQUIRE_EQ(c0.result, SL_OK);
        REQUIRE_EQ(c1.result, SL_OK);
        REQUIRE_EQ(cx.result, SL_OK);
        Morph morph(cb.model, {c0.model, c1.model}, normalize ? SL_NINJA_MORPH_NORMALIZE : 0u);
        REQUIRE_EQ(morph.result, SL_OK);
        const sl_ninja_morph_counts counts = morph.counts();
        CHECK_EQ(counts.keys, 2u);
        CHECK_EQ(counts.vertices, 8u);
        CHECK_EQ(counts.cpu_vertices, 0u);
        CHECK_EQ(counts.unmatched_nodes, 0u);
        CHECK_EQ(counts.spread_vertices, 0u);
        CHECK_EQ(counts.weight_changes, 0u);

        sl_mat34 view = rotate_y90;
        view.m[1][3] = 2.0f;
        const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
        const float weights[2] = {w0, w1};
        sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices, &rgba.entry);
        d.view = &view;
        d.morph = morph.morph;
        d.morph_weights = weights;
        d.morph_weight_count = 2;
        const Frame drawn(draw.get(), cb.model, d);
        sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices, &rgba.entry);
        dx.view = &view;
        const Frame expected(draw.get(), cx.model, dx);
        check_alike(drawn, expected, 1e-5f);

        // Weight 1 of a key draws that key's compile; no weights, the base's.
        const float one[1] = {1.0f};
        d.morph_weights = one;
        d.morph_weight_count = 1;
        const Frame first(draw.get(), cb.model, d);
        sl_ninja_chunk_desc d0 = chunk_desc(c0.model, matrices, &rgba.entry);
        d0.view = &view;
        const Frame key(draw.get(), c0.model, d0);
        check_alike(first, key, 1e-5f);

        // A morph of the child alone leaves the root's records as the base's.
        const uint32_t child_only = 1u << 1;
        Morph child_morph(cb.model, {c0.model, c1.model}, normalize ? SL_NINJA_MORPH_NORMALIZE : 0u, &child_only);
        REQUIRE_EQ(child_morph.result, SL_OK);
        CHECK_EQ(child_morph.counts().vertices, 4u);
        CHECK_EQ(child_morph.counts().unmatched_nodes, 0u);
        const uint32_t child_blended = square_tree(b.image, root_base, blend(child_base, child_key));
        Compiled cc(b.src(), child_blended, 0);
        REQUIRE_EQ(cc.result, SL_OK);
        sl_ninja_chunk_desc dm = d;
        dm.morph = child_morph.morph;
        dm.morph_weights = weights;
        dm.morph_weight_count = 2;
        const Frame child_drawn(draw.get(), cb.model, dm);
        sl_ninja_chunk_desc dc = chunk_desc(cc.model, matrices, &rgba.entry);
        dc.view = &view;
        const Frame child_expected(draw.get(), cc.model, dc);
        check_alike(child_drawn, child_expected, 1e-5f);

        d.morph_weights = nullptr;
        d.morph_weight_count = 0;
        const Frame unweighted(draw.get(), cb.model, d);
        sl_ninja_chunk_desc db = chunk_desc(cb.model, matrices, &rgba.entry);
        db.view = &view;
        const Frame as_compiled(draw.get(), cb.model, db);
        check_alike(unweighted, as_compiled, 0.0f);
    }
}

// The console's word at address.
uint32_t word_at(const Image& im, uint32_t address) {
    const uint8_t* p = im.b.data() + (address - im.base);
    return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3];
}

TEST_CASE("kit ninja: a morph pairs its keys' nodes with the base's in the walk's order, whatever their counts") {
    Library lib;
    Draw draw;
    Texture rgba;
    // The keys move both squares. Key 0's tree has a third node, a sibling of the child with no model, after the base's
    // last; key 1's has the root alone, so the base's child pairs with none.
    const Square root_base = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, up};
    const Square child_base = {{{0, 0, 5}, {1, 0, 5}, {0, 1, 5}, {1, 1, 5}}, up};
    const Square root_key = moved(root_base, {1, 0, 0}, up);
    const Square child_key = moved(child_base, {0, 2, 0}, up);
    Built b;
    const uint32_t base = square_tree(b.image, root_base, child_base);
    const uint32_t longer = square_tree(b.image, root_key, child_key);
    set_sibling(b.image, word_at(b.image, longer + 0x2C), object(b.image, 0x7, 0, 0, 1));
    const uint32_t shorter = square_tree(b.image, root_key, child_base);
    b.image.set32(shorter + 0x2C, 0);
    const uint32_t root_moved = square_tree(b.image, root_key, child_base);
    Compiled cb(b.src(), base, 0), cl(b.src(), longer, 0), cs(b.src(), shorter, 0), cr(b.src(), root_moved, 0);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(cl.result, SL_OK);
    REQUIRE_EQ(cs.result, SL_OK);
    REQUIRE_EQ(cr.result, SL_OK);
    CHECK_EQ(sl_ninja_model_nodes(cl.model, nullptr), 3u);
    CHECK_EQ(sl_ninja_model_nodes(cs.model, nullptr), 1u);

    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
    const float one[1] = {1.0f};
    const auto drawn_at_one = [&](const Morph& morph) {
        sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices, &rgba.entry);
        d.morph = morph.morph;
        d.morph_weights = one;
        d.morph_weight_count = 1;
        return Frame(draw.get(), cb.model, d);
    };
    const Morph by_longer(cb.model, {cl.model});
    REQUIRE_EQ(by_longer.result, SL_OK);
    CHECK_EQ(by_longer.counts().unmatched_nodes, 0u);
    CHECK_EQ(by_longer.counts().vertices, 8u);
    const sl_mat34 three[3] = {matrices[0], matrices[1], translate(0, 0, 1)};
    const Frame longer_drawn(draw.get(), cl.model, chunk_desc(cl.model, three, &rgba.entry));
    check_alike(drawn_at_one(by_longer), longer_drawn, 1e-5f);

    const Morph by_shorter(cb.model, {cs.model});
    REQUIRE_EQ(by_shorter.result, SL_OK);
    CHECK_EQ(by_shorter.counts().unmatched_nodes, 1u);
    CHECK_EQ(by_shorter.counts().vertices, 4u);
    const Frame root_drawn(draw.get(), cr.model, chunk_desc(cr.model, matrices, &rgba.entry));
    check_alike(drawn_at_one(by_shorter), root_drawn, 1e-5f);
}

TEST_CASE("kit ninja: a morph moves each node's part of a weighted vertex by that node's writes' moves") {
    Library lib;
    Draw draw;
    Built b;
    // Key 0 moves both nodes' writes by (0, 0, 1); the half key by (0, 0, 0.5). Key 1 moves the root's by (0, 0, 1)
    // and the child's by (0, 0, -1), which a vertex's terms draw apart. Key 2 weighs the writes otherwise; key 3 writes
    // the root's slots by a 0x29 chunk.
    const uint32_t base = weighted_tree(b.image, root_half, child_half);
    const uint32_t key0 = weighted_tree(b.image, shifted(root_half, {0, 0, 1}), shifted(child_half, {0, 0, 1}));
    const uint32_t half = weighted_tree(b.image, shifted(root_half, {0, 0, 0.5f}), shifted(child_half, {0, 0, 0.5f}));
    const uint32_t key1 = weighted_tree(b.image, shifted(root_half, {0, 0, 1}), shifted(child_half, {0, 0, -1}));
    const uint32_t key2 =
        weighted_tree(b.image, shifted(root_half, {0, 0, 0}, 64), shifted(child_half, {0, 0, 0}, 192));
    Compiled cb(b.src(), base, 0), c0(b.src(), key0, 0), ch(b.src(), half, 0), c1(b.src(), key1, 0),
        c2(b.src(), key2, 0);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(c1.result, SL_OK);
    REQUIRE_EQ(cb.model->sections.size(), size_t{1});
    REQUIRE((cb.model->sections[0].bits & strip_cpu) == 0);
    REQUIRE_EQ(cb.counts().term_vertices, 3u);
    Morph morph(cb.model, {c0.model, c1.model, c2.model});
    REQUIRE_EQ(morph.result, SL_OK);
    const sl_ninja_morph_counts counts = morph.counts();
    CHECK_EQ(counts.keys, 3u);
    CHECK_EQ(counts.vertices, 3u);
    CHECK_EQ(counts.unmatched_nodes, 0u);
    CHECK_EQ(counts.spread_vertices, 0u);
    CHECK_EQ(counts.weight_changes, 6u); // key 2's

    // Posed, the root and the child apart: key 0 at half weight draws the half key's compile, and key 1 its own.
    const sl_mat34 matrices[2] = {translate(0, 0, -6), translate(1, 2, -6)};
    sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices);
    d.morph = morph.morph;
    const float halfway[1] = {0.5f};
    d.morph_weights = halfway;
    d.morph_weight_count = 1;
    const Frame drawn(draw.get(), cb.model, d);
    const Frame expected(draw.get(), ch.model, chunk_desc(ch.model, matrices));
    check_alike(drawn, expected, 1e-5f);
    const float second[2] = {0.0f, 1.0f};
    d.morph_weights = second;
    d.morph_weight_count = 2;
    const Frame parted(draw.get(), cb.model, d);
    const Frame key1_drawn(draw.get(), c1.model, chunk_desc(c1.model, matrices));
    check_alike(parted, key1_drawn, 1e-5f);

    // A key whose root writes its slots by another chunk: the root's node is not matched, and only the child's
    // writes move.
    Built other;
    Image& im = other.image;
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x6, 0, 1, 0);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_29(im, 0, {{0, 0, 9}, {1, 0, 9}, {0, 1, 9}});
    vertices_end(im);
    set_lists(im, m0, v0, 0);
    set_model(im, root, m0);
    const Weighted moved_child = shifted(child_half, {0, 0, 1});
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    vertices_2c(im, 2, 0,
                {{moved_child.points[0], 128, 0}, {moved_child.points[1], 128, 1}, {moved_child.points[2], 128, 2}});
    vertices_end(im);
    const uint32_t p1 = im.at();
    strips(im, 0x40, 0x01, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, child, m1);
    set_child(im, root, child);
    Compiled c3(other.src(), root, 0);
    REQUIRE_EQ(c3.result, SL_OK);
    Morph partial(cb.model, {c3.model});
    REQUIRE_EQ(partial.result, SL_OK);
    CHECK_EQ(partial.counts().unmatched_nodes, 1u);
    CHECK_EQ(partial.counts().vertices, 3u);
}

// A tree of two nodes, the child's object at (0, 1, 0): the root writes its three slots at weight 1, and the child
// adds to each twice at one point, by weights +1/2 and -1/2, which the compile leaves out as a part of weight 0.
uint32_t cancelling_tree(Image& im, const P& first, const P& second) {
    const uint32_t root = object(im, 0x7);
    const uint32_t child = object(im, 0x6, 0, 1, 0);
    const uint32_t m0 = model(im);
    const uint32_t v0 = im.at();
    vertices_2c(im, 0, 0, {{{0, 0, 0}, 256, 0}, {{1, 0, 0}, 256, 1}, {{0, 1, 0}, 256, 2}});
    vertices_end(im);
    set_lists(im, m0, v0, 0);
    set_model(im, root, m0);
    const uint32_t m1 = model(im);
    const uint32_t v1 = im.at();
    vertices_2c(im, 2, 0, {{first, 128, 0}, {first, 128, 1}, {first, 128, 2}});
    vertices_2c(im, 2, 0, {{second, -128, 0}, {second, -128, 1}, {second, -128, 2}});
    vertices_end(im);
    const uint32_t p1 = im.at();
    strips(im, 0x40, 0x01, {{0, 1, 2}});
    polygons_end(im);
    set_lists(im, m1, v1, p1);
    set_model(im, child, m1);
    set_child(im, root, child);
    return root;
}

TEST_CASE("kit ninja: a morph counts the vertices whose parts cannot take its keys' moves") {
    Library lib;
    Built b;
    // The child's two writes to each slot cancel at one point, and its part is left out; a key that moves one of them
    // moves the console's sum, which the base's parts cannot follow.
    const uint32_t base = cancelling_tree(b.image, {0, 0, 2}, {0, 0, 2});
    const uint32_t key = cancelling_tree(b.image, {0, 0, 3}, {0, 0, 2});
    Compiled cb(b.src(), base, 0), ck(b.src(), key, 0);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(ck.result, SL_OK);
    REQUIRE_EQ(cb.model->sections.size(), size_t{1});
    REQUIRE((cb.model->sections[0].bits & strip_cpu) == 0);
    CHECK_EQ(cb.counts().term_vertices, 0u); // the root's part alone
    Morph morph(cb.model, {ck.model});
    REQUIRE_EQ(morph.result, SL_OK);
    CHECK_EQ(morph.counts().unmatched_nodes, 0u);
    CHECK_EQ(morph.counts().vertices, 0u);
    CHECK_EQ(morph.counts().spread_vertices, 3u);
}

TEST_CASE("kit ninja: a CPU section sums its writes moved by the morph's keys at their weights") {
    Library lib;
    Draw draw;
    Built b;
    // Summed on the CPU, as the child's writes are scrambled: the key's writes all moved by (0, 0, 2), the half key's
    // by (0, 0, 1).
    const Weighted child_apart = shifted(child_half, {0, 0, 3});
    const uint32_t base = weighted_tree(b.image, root_half, child_apart, true);
    const uint32_t key = weighted_tree(b.image, shifted(root_half, {0, 0, 2}), shifted(child_apart, {0, 0, 2}), true);
    const uint32_t half = weighted_tree(b.image, shifted(root_half, {0, 0, 1}), shifted(child_apart, {0, 0, 1}), true);
    Compiled cb(b.src(), base, 0), ck(b.src(), key, 0), ch(b.src(), half, 0);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(cb.model->sections.size(), size_t{1});
    REQUIRE((cb.model->sections[0].bits & strip_cpu) != 0);
    Morph morph(cb.model, {ck.model});
    REQUIRE_EQ(morph.result, SL_OK);
    CHECK_EQ(morph.counts().cpu_vertices, 3u);
    CHECK_EQ(morph.counts().vertices, 0u);
    const sl_mat34 matrices[2] = {translate(0, 0, -6), rotate_z90};
    sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices);
    d.morph = morph.morph;
    const float weights[1] = {0.5f};
    d.morph_weights = weights;
    d.morph_weight_count = 1;
    const Frame drawn(draw.get(), cb.model, d);
    CHECK_EQ(drawn.out.cpu_vertices, 3u);
    const Frame expected(draw.get(), ch.model, chunk_desc(ch.model, matrices));
    check_alike(drawn, expected, 1e-5f);
}

TEST_CASE("kit ninja: a morph and a draw of one refuse what they do not take") {
    Library lib;
    Draw draw;
    Built b;
    const uint32_t base = weighted_tree(b.image, root_half, child_half);
    const uint32_t other = square_tree(b.image, {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, up},
                                       {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, up});
    const uint32_t lone = object(b.image, 0x7);
    set_model(b.image, lone, square_model(b.image));
    Compiled cb(b.src(), base, 0), co(b.src(), other, 0), single(b.src(), lone, 0);
    REQUIRE_EQ(cb.result, SL_OK);
    REQUIRE_EQ(co.result, SL_OK);

    sl_ninja_morph* out = nullptr;
    const sl_ninja_model* keys[SL_MESH_MAX_MORPH_TARGETS + 1] = {};
    for (const sl_ninja_model*& k : keys)
        k = cb.model;
    sl_ninja_morph_desc md{};
    md.base = cb.model;
    md.keys = keys;
    md.key_count = 1;
    const auto refused = [&](sl_ninja_morph_desc desc) {
        out = reinterpret_cast<sl_ninja_morph*>(&md);
        const sl_result r = sl_ninja_morph_create(&desc, &out);
        CHECK(out == nullptr);
        return r == SL_ERROR_INVALID_ARGUMENT;
    };
    CHECK_EQ(sl_ninja_morph_create(&md, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_morph_create(nullptr, &out), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_morph_desc bad = md;
    bad.struct_size = 4;
    CHECK(refused(bad));
    bad = md;
    bad.base = nullptr;
    CHECK(refused(bad));
    bad = md;
    bad.key_count = 0;
    CHECK(refused(bad));
    bad = md;
    bad.key_count = SL_MESH_MAX_MORPH_TARGETS + 1;
    CHECK(refused(bad));
    bad = md;
    bad.flags = 2;
    CHECK(refused(bad));
    bad = md;
    bad.keys = nullptr;
    CHECK(refused(bad));
    const sl_ninja_model* no_key[1] = {nullptr};
    bad = md;
    bad.keys = no_key;
    CHECK(refused(bad));
    // A key of another tree, of one node: its node pairs with the base's root, whose writes it does not write alike,
    // and the base's child pairs with none.
    REQUIRE_EQ(single.result, SL_OK);
    const sl_ninja_model* one_node[1] = {single.model};
    {
        sl_ninja_morph_desc other_tree = md;
        other_tree.keys = one_node;
        REQUIRE_EQ(sl_ninja_morph_create(&other_tree, &out), SL_OK);
        sl_ninja_morph_counts unmatched{};
        unmatched.struct_size = sizeof unmatched;
        CHECK_EQ(sl_ninja_morph_get_counts(out, &unmatched), SL_OK);
        CHECK_EQ(unmatched.unmatched_nodes, 2u);
        CHECK_EQ(unmatched.vertices, 0u);
        sl_ninja_morph_destroy(out);
        out = nullptr;
    }
    // The most keys, and one.
    md.key_count = SL_MESH_MAX_MORPH_TARGETS;
    REQUIRE_EQ(sl_ninja_morph_create(&md, &out), SL_OK);
    Morph one(cb.model, {cb.model});
    REQUIRE_EQ(one.result, SL_OK);
    sl_ninja_morph_counts counts{};
    CHECK_EQ(sl_ninja_morph_get_counts(out, &counts), SL_OK);
    CHECK_EQ(counts.keys, uint32_t{SL_MESH_MAX_MORPH_TARGETS});
    CHECK_EQ(counts.vertices, 0u); // every key the base
    CHECK_EQ(sl_ninja_morph_get_counts(out, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_morph_counts small{};
    small.struct_size = 4;
    CHECK_EQ(sl_ninja_morph_get_counts(out, &small), SL_ERROR_INVALID_ARGUMENT);

    // The draw: a morph of another base, weights without a morph, NULL weights with a count, more weights than keys,
    // and a weight not finite.
    const sl_mat34 matrices[2] = {identity, identity};
    const float weights[2] = {0.5f, std::numeric_limits<float>::quiet_NaN()};
    Morph of_other(co.model, {co.model});
    REQUIRE_EQ(of_other.result, SL_OK);
    const auto draws = [&](const sl_ninja_morph* m, const float* w, uint32_t count) {
        sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices);
        d.morph = m;
        d.morph_weights = w;
        d.morph_weight_count = count;
        const Frame f(draw.get(), cb.model, d);
        return f.result;
    };
    CHECK_EQ(draws(out, weights, 1), SL_OK);
    CHECK_EQ(draws(out, nullptr, 0), SL_OK);
    CHECK_EQ(draws(of_other.morph, weights, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draws(nullptr, weights, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draws(nullptr, weights, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draws(out, nullptr, 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draws(one.morph, weights, 2), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(draws(out, weights, 2), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_morph_destroy(out);
}
