// SPDX-License-Identifier: GPL-3.0-or-later
// kits/ninja's shape motions (sl_ninja_shape_create, sl_ninja_shape_weights) on the null sink, read back through frame
// captures: the weights at a frame as Ninja's key search finds them, past the last key too; a draw of the shape's
// morph at a frame's weights against a draw of a compile of the records Ninja's shape draw writes at that frame, the
// keys' records 3 floats a record, the normal channel's of the records with normals; a node with
// SL_NINJA_EVAL_SHAPE_SKIP taking no row; and the refusals.
#include <sonar/kit/ninja/ninja.h>

#include "chunk_lists.hpp"
#include "compile.hpp"
#include "frames.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

using namespace sonar::ninja;
using namespace ninja_test;

namespace {

// A shape the test owns.
class Shape {
  public:
    Shape(const sl_ninja_model* base, const std::vector<sl_ninja_shape_row>& rows, uint32_t flags = 0) {
        sl_ninja_shape_desc d{};
        d.base = base;
        d.rows = rows.data();
        d.row_count = static_cast<uint32_t>(rows.size());
        d.flags = flags;
        result = sl_ninja_shape_create(&d, &shape);
    }
    ~Shape() { sl_ninja_shape_destroy(shape); }
    Shape(const Shape&) = delete;
    Shape& operator=(const Shape&) = delete;
    std::vector<float> weights(float frame) const {
        std::vector<float> w(sl_ninja_shape_weights(shape, frame, nullptr, 0));
        CHECK_EQ(sl_ninja_shape_weights(shape, frame, w.data(), static_cast<uint32_t>(w.size())), w.size());
        return w;
    }

    sl_ninja_shape* shape = nullptr;
    sl_result result = SL_ERROR_INVALID_ARGUMENT;
};

sl_ninja_chunk_desc chunk_desc(const sl_ninja_model* model, const sl_mat34* matrices,
                               const sl_ninja_draw_texture* texture) {
    sl_ninja_chunk_desc d{};
    d.matrices = matrices;
    d.matrix_count = static_cast<uint32_t>(model->nodes.size());
    d.textures = texture;
    d.texture_count = 1;
    d.ambient[0] = d.ambient[1] = d.ambient[2] = 128;
    d.ambient[3] = 255;
    for (uint8_t& m : d.start.material)
        m = 255;
    d.start.texture = 0;
    d.environment = &identity;
    return d;
}

// Two frames drawn alike: the same draws, and each triangle's vertices at the same clip positions and normals, within
// tolerance.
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
        }
    }
}

// A node's records: a square's four points and their normal, in a 0x29 chunk drawn by one environment strip, and
// with a colour point, a 0x23 chunk of one record at slot 8 before them, which no strip reads.
struct Records {
    P points[4];
    P normal;
    P colour_point;
};

Records blend(const Records& a, float wa, const Records& b, float wb) {
    const auto mix = [&](const P& x, const P& y) {
        return P{x.x * wa + y.x * wb, x.y * wa + y.y * wb, x.z * wa + y.z * wb};
    };
    Records out;
    for (int i = 0; i < 4; ++i)
        out.points[i] = mix(a.points[i], b.points[i]);
    out.normal = mix(a.normal, b.normal);
    out.colour_point = mix(a.colour_point, b.colour_point);
    return out;
}

Records shifted(const Records& r, const P& by, const P& normal) {
    Records out = r;
    for (P& p : out.points)
        p = {p.x + by.x, p.y + by.y, p.z + by.z};
    out.normal = normal;
    out.colour_point = {r.colour_point.x - by.x, r.colour_point.y, r.colour_point.z + by.z};
    return out;
}

// A tree of two nodes, the child's object at (0, 1, 0), each with its records: the root's with the colour point
// first when colour is set.
uint32_t records_tree(Image& im, uint32_t root_flags, uint32_t child_flags, const Records& root_records,
                      const Records& child_records, bool colour) {
    const uint32_t root = object(im, root_flags);
    const uint32_t child = object(im, child_flags, 0, 1, 0);
    const Records* records[2] = {&root_records, &child_records};
    const uint32_t nodes[2] = {root, child};
    for (int i = 0; i < 2; ++i) {
        const Records& r = *records[i];
        const uint32_t m = model(im);
        const uint32_t v = im.at();
        if (colour && i == 0)
            vertices_23(im, 8, {r.colour_point}, 0xFFFFFFFFu);
        vertices_29(im, 0, {r.points[0], r.points[1], r.points[2], r.points[3]}, r.normal);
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

// A key's values of records, as a shape motion holds them: positions of every record in the list's order, normals of
// those with normals.
std::vector<float> positions(const Records& r, bool colour) {
    std::vector<float> out;
    if (colour)
        out.insert(out.end(), {r.colour_point.x, r.colour_point.y, r.colour_point.z});
    for (const P& p : r.points)
        out.insert(out.end(), {p.x, p.y, p.z});
    return out;
}
std::vector<float> normals(const Records& r) {
    std::vector<float> out;
    for (int i = 0; i < 4; ++i)
        out.insert(out.end(), {r.normal.x, r.normal.y, r.normal.z});
    return out;
}

const Records root_rest = {{{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}}, up, {3, 3, 3}};
const Records child_rest = {{{0, 0, 5}, {1, 0, 5}, {0, 1, 5}, {1, 1, 5}}, up, {0, 0, 0}};

} // namespace

TEST_CASE("kit ninja: a shape's weights are the two keys around the frame, as Ninja's key search finds them") {
    Library lib;
    Built b;
    const uint32_t root = records_tree(b.image, 0x7, 0x6, root_rest, child_rest, false);
    Compiled cb(b.src(), root, SL_NINJA_COMPILE_MOTION);
    REQUIRE_EQ(cb.result, SL_OK);
    const std::vector<float> values = positions(root_rest, false);
    const sl_ninja_shape_key three[3] = {{0, values.data()}, {10, values.data()}, {20, values.data()}};
    const sl_ninja_shape_key one[1] = {{5, values.data()}};
    const auto check_weights = [](const std::vector<float>& w, std::initializer_list<float> expected) {
        REQUIRE_EQ(w.size(), expected.size());
        uint32_t i = 0;
        for (const float e : expected)
            CHECK_NEAR(w[i++], e, 1e-6f);
    };

    // Two rows of the same frames share their targets.
    Shape shared(cb.model, {{three, 3, nullptr, 0}, {three, 3, nullptr, 0}});
    REQUIRE_EQ(shared.result, SL_OK);
    sl_ninja_morph_counts counts{};
    REQUIRE_EQ(sl_ninja_morph_get_counts(sl_ninja_shape_morph(shared.shape), &counts), SL_OK);
    CHECK_EQ(counts.keys, 3u);
    check_weights(shared.weights(0.0f), {1, 0, 0});
    check_weights(shared.weights(5.0f), {0.5f, 0.5f, 0});
    check_weights(shared.weights(10.0f), {0, 1, 0});
    check_weights(shared.weights(17.5f), {0, 0.25f, 0.75f});
    // Past the last key the next is the first, at the frames past the last: Ninja's own extrapolation.
    check_weights(shared.weights(20.0f), {0, 0, 1});
    check_weights(shared.weights(21.5f), {1.5f, 0, -0.5f});
    // A frame below 0, or not finite, is 0.
    check_weights(shared.weights(-3.0f), {1, 0, 0});
    check_weights(shared.weights(std::numeric_limits<float>::quiet_NaN()), {1, 0, 0});
    // A capacity below the targets writes that many.
    float two[2] = {9, 9};
    CHECK_EQ(sl_ninja_shape_weights(shared.shape, 5.0f, two, 2), 3u);
    CHECK_NEAR(two[0], 0.5f, 1e-6f);
    CHECK_NEAR(two[1], 0.5f, 1e-6f);

    // Channels of other frames take targets of their own, in the rows' order; one key weighs 1 at any frame.
    Shape apart(cb.model, {{three, 3, nullptr, 0}, {one, 1, nullptr, 0}});
    REQUIRE_EQ(apart.result, SL_OK);
    check_weights(apart.weights(7.5f), {0.25f, 0.75f, 0, 1});
}

TEST_CASE("kit ninja: a shape draws each record at Ninja's blend of its row's keys around the frame") {
    Library lib;
    Draw draw;
    Texture rgba;
    // The root's keys at frames 0, 10 and 20 move its square and colour point and turn its normal; the child's, at
    // frames 0 and 30, move its square alone.
    const Records root_keys[3] = {root_rest, shifted(root_rest, {1, 0, 0}, {0.6f, 0.8f, 0}),
                                  shifted(root_rest, {0, 0, 2}, {0, 0.8f, 0.6f})};
    const Records child_keys[2] = {shifted(child_rest, {0, 1, 0}, up), shifted(child_rest, {0, 3, 0}, up)};
    for (const bool colour : {false, true}) {
        Built b;
        const uint32_t base = records_tree(b.image, 0x7, 0x6, root_rest, child_rest, colour);
        Compiled cb(b.src(), base, SL_NINJA_COMPILE_MOTION);
        REQUIRE_EQ(cb.result, SL_OK);
        std::vector<std::vector<float>> values;
        for (const Records& r : root_keys) {
            values.push_back(positions(r, colour));
            values.push_back(normals(r));
        }
        for (const Records& r : child_keys)
            values.push_back(positions(r, false));
        const sl_ninja_shape_key root_positions[3] = {
            {0, values[0].data()}, {10, values[2].data()}, {20, values[4].data()}};
        const sl_ninja_shape_key root_normals[3] = {
            {0, values[1].data()}, {10, values[3].data()}, {20, values[5].data()}};
        const sl_ninja_shape_key child_positions[2] = {{0, values[6].data()}, {30, values[7].data()}};
        Shape shape(cb.model, {{root_positions, 3, root_normals, 3}, {child_positions, 2, nullptr, 0}});
        REQUIRE_EQ(shape.result, SL_OK);
        sl_ninja_morph_counts counts{};
        REQUIRE_EQ(sl_ninja_morph_get_counts(sl_ninja_shape_morph(shape.shape), &counts), SL_OK);
        CHECK_EQ(counts.keys, 5u);
        CHECK_EQ(counts.unmatched_nodes, 0u);

        sl_mat34 view = rotate_y90;
        view.m[1][3] = 2.0f;
        const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
        for (const float frame : {0.0f, 4.0f, 15.0f, 24.0f}) {
            // What Ninja's shape draw writes: each row's two keys around the frame, at 1 less the rate and the rate.
            const auto at = [&](const Records* keys, const uint32_t* frames, uint32_t count) {
                uint32_t a = 0;
                for (uint32_t k = 1; k < count; ++k)
                    if (frame >= static_cast<float>(frames[k]))
                        a = k;
                const uint32_t next = a + 1 < count ? a + 1 : 0;
                const auto span = static_cast<int32_t>(frames[next] - frames[a]);
                const float rate = span > 0 ? (frame - static_cast<float>(frames[a])) / static_cast<float>(span)
                                            : frame - static_cast<float>(frames[a]);
                return blend(keys[a], 1.0f - rate, keys[next], rate);
            };
            const uint32_t root_frames[3] = {0, 10, 20};
            const uint32_t child_frames[2] = {0, 30};
            const uint32_t written =
                records_tree(b.image, 0x7, 0x6, at(root_keys, root_frames, 3), at(child_keys, child_frames, 2), colour);
            Compiled cx(b.src(), written, SL_NINJA_COMPILE_MOTION);
            REQUIRE_EQ(cx.result, SL_OK);

            const std::vector<float> weights = shape.weights(frame);
            sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices, &rgba.entry);
            d.view = &view;
            d.morph = sl_ninja_shape_morph(shape.shape);
            d.morph_weights = weights.data();
            d.morph_weight_count = static_cast<uint32_t>(weights.size());
            const Frame drawn(draw.get(), cb.model, d);
            sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices, &rgba.entry);
            dx.view = &view;
            const Frame expected(draw.get(), cx.model, dx);
            check_alike(drawn, expected, 1e-5f);
        }
    }
}

TEST_CASE("kit ninja: a node of SL_NINJA_EVAL_SHAPE_SKIP takes no row, and keeps its records") {
    Library lib;
    Draw draw;
    Texture rgba;
    const Records child_key = shifted(child_rest, {0, 2, 0}, {0, 0.6f, 0.8f});
    Built b;
    const uint32_t base = records_tree(b.image, 0x7 | SL_NINJA_EVAL_SHAPE_SKIP, 0x6, root_rest, child_rest, false);
    Compiled cb(b.src(), base, SL_NINJA_COMPILE_MOTION);
    REQUIRE_EQ(cb.result, SL_OK);
    const std::vector<float> rest = positions(child_rest, false), moved = positions(child_key, false);
    const std::vector<float> rest_normals = normals(child_rest), moved_normals = normals(child_key);
    const sl_ninja_shape_key keys[2] = {{0, rest.data()}, {8, moved.data()}};
    const sl_ninja_shape_key normal_keys[2] = {{0, rest_normals.data()}, {8, moved_normals.data()}};
    // The one row is the child's; the root, skipped, takes none.
    Shape shape(cb.model, {{keys, 2, normal_keys, 2}});
    REQUIRE_EQ(shape.result, SL_OK);
    sl_ninja_morph_counts counts{};
    REQUIRE_EQ(sl_ninja_morph_get_counts(sl_ninja_shape_morph(shape.shape), &counts), SL_OK);
    CHECK_EQ(counts.keys, 2u);
    CHECK_EQ(counts.vertices, 4u);

    const uint32_t written = records_tree(b.image, 0x7 | SL_NINJA_EVAL_SHAPE_SKIP, 0x6, root_rest,
                                          blend(child_rest, 0.75f, child_key, 0.25f), false);
    Compiled cx(b.src(), written, SL_NINJA_COMPILE_MOTION);
    REQUIRE_EQ(cx.result, SL_OK);
    const sl_mat34 matrices[2] = {translate(2, 3, 4), rotate_z90};
    const std::vector<float> weights = shape.weights(2.0f);
    sl_ninja_chunk_desc d = chunk_desc(cb.model, matrices, &rgba.entry);
    d.view = &rotate_y90;
    d.morph = sl_ninja_shape_morph(shape.shape);
    d.morph_weights = weights.data();
    d.morph_weight_count = static_cast<uint32_t>(weights.size());
    const Frame drawn(draw.get(), cb.model, d);
    sl_ninja_chunk_desc dx = chunk_desc(cx.model, matrices, &rgba.entry);
    dx.view = &rotate_y90;
    const Frame expected(draw.get(), cx.model, dx);
    check_alike(drawn, expected, 1e-5f);
}

TEST_CASE("kit ninja: a shape refuses what it does not take") {
    Library lib;
    Built b;
    const uint32_t root = records_tree(b.image, 0x7, 0x6, root_rest, child_rest, false);
    // A tree whose child's list holds a 0x20 chunk the compile skips, whose record a shape's keys count too.
    const uint32_t skipping = object(b.image, 0x7);
    {
        const uint32_t m = model(b.image);
        const uint32_t v = b.image.at();
        chunk_header(b.image, 0x20, 0, 1, 3);
        b.image.f32(0), b.image.f32(0), b.image.f32(0);
        vertices_29(b.image, 0, {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0}});
        vertices_end(b.image);
        const uint32_t p = b.image.at();
        strips(b.image, 0x40, 0x40, {{0, 1, 2, 3}});
        polygons_end(b.image);
        set_lists(b.image, m, v, p);
        set_model(b.image, skipping, m);
    }
    Compiled motion(b.src(), root, SL_NINJA_COMPILE_MOTION), still(b.src(), root, 0),
        skipped(b.src(), skipping, SL_NINJA_COMPILE_MOTION);
    REQUIRE_EQ(motion.result, SL_OK);
    REQUIRE_EQ(still.result, SL_OK);
    REQUIRE_EQ(skipped.result, SL_OK);
    CHECK_EQ(skipped.counts().ignored_vertex_chunks, 1u);
    const std::vector<float> values = positions(root_rest, false);
    const sl_ninja_shape_key keys[2] = {{0, values.data()}, {10, values.data()}};
    const sl_ninja_shape_key no_values[1] = {{0, nullptr}};
    std::vector<sl_ninja_shape_key> many;
    for (uint32_t k = 0; k <= SL_MESH_MAX_MORPH_TARGETS; ++k)
        many.push_back({k, values.data()});

    sl_ninja_shape* out = nullptr;
    sl_ninja_shape_desc d{};
    d.base = motion.model;
    const sl_ninja_shape_row row = {keys, 2, nullptr, 0};
    d.rows = &row;
    d.row_count = 1;
    CHECK_EQ(sl_ninja_shape_create(nullptr, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_ninja_shape_create(&d, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ninja_shape_desc sized = d;
    sized.struct_size = sizeof sized + 4;
    CHECK_EQ(sl_ninja_shape_create(&sized, &out), SL_ERROR_INVALID_ARGUMENT);
    CHECK(out == nullptr);

    CHECK_EQ(Shape(nullptr, {row}).result, SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(Shape(still.model, {row}).result, SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(Shape(motion.model, {row}, 0x2u).result, SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(Shape(motion.model, {{nullptr, 2, nullptr, 0}}).result, SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(Shape(motion.model, {{keys, 2, nullptr, 1}}).result, SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(Shape(motion.model, {{no_values, 1, nullptr, 0}}).result, SL_ERROR_INVALID_ARGUMENT);
    d.rows = nullptr;
    CHECK_EQ(sl_ninja_shape_create(&d, &out), SL_ERROR_INVALID_ARGUMENT);

    CHECK_EQ(Shape(motion.model, {}).result, SL_ERROR_UNSUPPORTED);
    CHECK_EQ(Shape(motion.model, {{nullptr, 0, nullptr, 0}}).result, SL_ERROR_UNSUPPORTED);
    CHECK_EQ(Shape(motion.model, {{many.data(), static_cast<uint32_t>(many.size()), nullptr, 0}}).result,
             SL_ERROR_UNSUPPORTED);
    CHECK_EQ(Shape(motion.model, {{many.data(), SL_MESH_MAX_MORPH_TARGETS, nullptr, 0}}).result, SL_OK);
    CHECK_EQ(Shape(skipped.model, {row}).result, SL_ERROR_UNSUPPORTED);
    // Rows past the nodes are not read.
    CHECK_EQ(Shape(motion.model, {row, row, {nullptr, 5, nullptr, 0}}).result, SL_OK);

    CHECK(sl_ninja_shape_morph(nullptr) == nullptr);
    float w[1] = {7};
    CHECK_EQ(sl_ninja_shape_weights(nullptr, 0.0f, w, 1), 0u);
    CHECK_EQ(w[0], 7.0f);
    sl_ninja_shape_destroy(nullptr);
}
