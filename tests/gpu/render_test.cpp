// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU sink through the C API (render.h), headless: frames drawn into a 64 x 64 main target
// and read back. Clears, winding and culling, depth, blending, alpha cutoff, viewports and scissors, vertex formats,
// textures, interpolation at alpha, draws' colors and combiner constants blended, motion vectors, multisampling,
// order-independent draws as instances, frame meshes and their vertices blended, a kit's 2D's colors with them while
// smooth motion is on, frame hashes equal to the null sink's,
// the pipeline list, a combiner's pipeline included and written while the sink runs, the render scale, at init and
// changed while running, and a display wider than the logical size, with views, draws and copies placed by their
// anchors, and a copy of the display's whole width drawn back across it. A frame whose copy no present shows, drawn
// unpresented so that the copy holds its picture. Meshes with joints read back as their vertices drawn rigidly by each
// joint's transform: at alpha, with motion vectors, as instances, lit, through a generator and by their anchors.
// Meshes with weights read back as rigid draws by their joints' transforms blended: at alpha, with motion vectors,
// plain, by a combiner and specialized, their weights in the pool at entries other than their vertices'; and lit as
// their vertices and normals blended on the CPU.
// Lighting and emboss take normals through a transform's normal matrix, rigid and by joints, blended and in a lit batch
// of 40. A material's depth offset decides the depth test between equal depths. The draws, draw calls, bindings and
// uniform pushes the sink encodes, counted in sl_render_stats against counts worked by hand, retained meshes drawn from
// the buffers they share, and runs of draws drawn by indirect calls. Specialized shaders: the pictures they draw
// against the general shader's, made in the background, through a change of samples, under a game thread started
// from a list, and with their table full; made from the pipeline list before a scene asks, kept in it with the
// switch off, a list's records naming no valid specialization refused, and its keys of the mirror and the surface
// pass held. Draw scales below the render scale: the frame in the target's top-left at a fraction of a pixel a logical
// pixel, its hashes unchanged, views, scissors and clears on the drawn region's pixels, copies and motion vectors read
// from it, and dynamic resolution's clock lowering it for a target the presents miss and raising it back. Needs a GPU,
// and for dynamic resolution one whose fence queries take no lock its submits take (gpu::Caps::query_beside_submit), as
// each of SDL 3.4's do.
// A frame with HUD hidden is the frame drawn without its HUD draws, and hashes as the frame shown. Smoothed text
// changes a text draw's pixels alone, and off draws as before.
#include <sonar/dev/render.h>
#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/log.h>
#include <sonar/base/math.hpp>
#include <sonar/render.h>
#include <sonar/settings.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;
using sonar::Vec3;

constexpr uint32_t size = 64;

struct Rgba {
    int r, g, b, a;
};

class Library {
  public:
    explicit Library(sl_render_sink sink = SL_RENDER_SINK_GPU, const char* pipeline_cache = "", uint32_t scale = 0,
                     uint32_t flags = 0, uint32_t samples = 0) {
        sl_render_desc desc{};
        desc.sink = sink;
        desc.flags = flags;
        desc.pipeline_cache = pipeline_cache;
        desc.render_scale = scale;
        desc.samples = samples;
        start(desc);
    }
    // The library with a desc of the test's own, at the others' size and hashing frames as theirs do.
    explicit Library(sl_render_desc desc) { start(desc); }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

  private:
    static void start(sl_render_desc desc) {
        sl_init_desc init{};
        init.app_name = "gpu-render-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        desc.width = desc.height = size;
        desc.flags |= SL_RENDER_HASH_FRAMES;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
};

class Pixels {
  public:
    explicit Pixels(uint32_t scale = 1) : scale_(scale), data_(size_t{size} * size * scale * scale * 4) {
        REQUIRE_EQ(sl_render_read_pixels(data_.data(), data_.size(), 0), SL_OK);
    }
    // Logical pixel (x, y), from the top-left: the target's pixel at its top-left corner.
    Rgba at(uint32_t x, uint32_t y) const {
        const uint8_t* p = &data_[(size_t{y * scale_} * size * scale_ + x * scale_) * 4];
        return {p[0], p[1], p[2], p[3]};
    }

  private:
    uint32_t scale_;
    std::vector<uint8_t> data_;
};

bool near(Rgba a, Rgba b, int tolerance = 1) {
    return std::abs(a.r - b.r) <= tolerance && std::abs(a.g - b.g) <= tolerance && std::abs(a.b - b.b) <= tolerance &&
           std::abs(a.a - b.a) <= tolerance;
}
#define CHECK_PIXEL(pixels, x, y, ...) CHECK(near((pixels).at(x, y), Rgba{__VA_ARGS__}))

const Rgba black{0, 0, 0, 255};

const sl_vertex_attribute position3[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};

sl_mesh mesh(const float* vertices, uint32_t count, sl_primitive primitive = SL_PRIMITIVE_TRIANGLES) {
    sl_mesh_desc desc{};
    desc.vertex_count = count;
    desc.vertex_stride = 12;
    desc.attributes = position3;
    desc.attribute_count = 1;
    desc.primitive = primitive;
    desc.vertices = vertices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A rectangle in clip space at depth z, wound counter-clockwise: front-facing.
sl_mesh quad(float x0, float y0, float x1, float y1, float z) {
    const float v[] = {x0, y0, z, x1, y0, z, x1, y1, z, x0, y0, z, x1, y1, z, x0, y1, z};
    return mesh(v, 6);
}
sl_mesh fullscreen(float z = 0.5f) { return quad(-1.0f, -1.0f, 1.0f, 1.0f, z); }

sl_material material(sl_blend blend = SL_BLEND_OPAQUE, sl_cull cull = SL_CULL_BACK, uint32_t flags = 0,
                     float alpha_cutoff = 0.0f) {
    sl_material_desc desc{};
    desc.blend = blend;
    desc.cull = cull;
    desc.flags = flags;
    desc.alpha_cutoff = alpha_cutoff;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A view of the whole target with an identity camera, so positions are clip coordinates.
sl_view_desc view(uint32_t flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, sl_vec4 clear = {0, 0, 0, 1}) {
    sl_view_desc v{};
    v.camera.view = Mat34{};
    v.camera.projection = Mat44{};
    v.flags = flags;
    v.clear_color = clear;
    v.clear_depth = 1.0f;
    return v;
}

struct Draw {
    sl_mesh mesh;
    sl_material material;
    sl_vec4 color = {1, 1, 1, 1};
    sl_xform xform = {0};
};

void draw(sl_frame* frame, sl_view v, const Draw& d) {
    sl_draw_desc desc{};
    desc.mesh = d.mesh;
    desc.material = d.material;
    desc.color = d.color;
    desc.xforms = d.xform.id ? &d.xform : nullptr;
    desc.xform_count = d.xform.id ? 1 : 0;
    REQUIRE_EQ(sl_frame_draw(frame, v, &desc), SL_OK);
}

// One frame of one full view drawing `draws` in order, submitted and presented.
void present(const sl_view_desc& desc, std::initializer_list<Draw> draws) {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view v = sl_frame_view(frame, &desc);
    for (const Draw& d : draws)
        draw(frame, v, d);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
}

} // namespace

TEST_CASE("gpu render: the main target is black until a present, then the view's clear") {
    Library lib;
    const Pixels before;
    CHECK_PIXEL(before, 0, 0, black.r, black.g, black.b, black.a);
    CHECK_PIXEL(before, 63, 63, black.r, black.g, black.b, black.a);

    present(view(SL_VIEW_CLEAR_COLOR, {1.0f, 0.0f, 0.0f, 1.0f}), {});
    const Pixels after;
    CHECK_PIXEL(after, 0, 0, 255, 0, 0, 255);
    CHECK_PIXEL(after, 63, 63, 255, 0, 0, 255);

    // A view without clears shows the frame's own black start, not the previous frame.
    present(view(0), {});
    const Pixels unclear;
    CHECK_PIXEL(unclear, 32, 32, 0, 0, 0, 255);

    // The pixels take (height - 1) rows at row_bytes and the last row's pixels; a buffer a byte short is refused.
    std::vector<uint8_t> tight(size_t{size} * size * 4);
    CHECK_EQ(sl_render_read_pixels(nullptr, 0, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_read_pixels(tight.data(), tight.size(), size * 4 - 1), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_read_pixels(tight.data(), tight.size() - 1, 0), SL_ERROR_INVALID_ARGUMENT);
    std::vector<uint8_t> wide(size_t{size - 1} * size * 8 + size * 4);
    CHECK_EQ(sl_render_read_pixels(wide.data(), wide.size() - 1, size * 8), SL_ERROR_INVALID_ARGUMENT);
    REQUIRE_EQ(sl_render_read_pixels(tight.data(), tight.size(), 0), SL_OK);
    REQUIRE_EQ(sl_render_read_pixels(wide.data(), wide.size(), size * 8), SL_OK);
    for (uint32_t y = 0; y < size; ++y)
        CHECK_EQ(std::memcmp(wide.data() + size_t{y} * size * 8, tight.data() + size_t{y} * size * 4, size * 4), 0);
}

TEST_CASE("gpu render: counter-clockwise faces are front faces, culled as the material says") {
    Library lib;
    // The lower-left half of the target, counter-clockwise; then the same triangle clockwise.
    const float ccw[] = {-1, -1, 0.5f, 1, -1, 0.5f, -1, 1, 0.5f};
    const float cw[] = {-1, -1, 0.5f, -1, 1, 0.5f, 1, -1, 0.5f};
    const sl_mesh front = mesh(ccw, 3), back = mesh(cw, 3);
    const sl_material cull_back = material(), cull_front = material(SL_BLEND_OPAQUE, SL_CULL_FRONT),
                      cull_none = material(SL_BLEND_OPAQUE, SL_CULL_NONE);

    const auto lower_left = [](sl_mesh m, sl_material mat) {
        present(view(), {{m, mat}});
        return Pixels().at(4, 59).r;
    };
    CHECK_EQ(lower_left(front, cull_back), 255);
    CHECK_EQ(lower_left(back, cull_back), 0);
    CHECK_EQ(lower_left(front, cull_front), 0);
    CHECK_EQ(lower_left(back, cull_front), 255);
    CHECK_EQ(lower_left(back, cull_none), 255);

    // y is up: the triangle covers the bottom-left corner, never the top-right one.
    present(view(), {{front, cull_back}});
    const Pixels p;
    CHECK_PIXEL(p, 4, 59, 255, 255, 255, 255);
    CHECK_PIXEL(p, 59, 4, 0, 0, 0, 255);
}

TEST_CASE("gpu render: nearer depth wins, unless the material skips the test") {
    Library lib;
    const sl_mesh near_quad = fullscreen(0.25f), far_quad = fullscreen(0.75f);
    const sl_material opaque = material();
    const sl_material no_test = material(SL_BLEND_OPAQUE, SL_CULL_BACK, SL_MATERIAL_NO_DEPTH_TEST);
    const sl_material no_write = material(SL_BLEND_OPAQUE, SL_CULL_BACK, SL_MATERIAL_NO_DEPTH_WRITE);
    const sl_vec4 green = {0, 1, 0, 1}, red = {1, 0, 0, 1}, blue = {0, 0, 1, 1};

    present(view(), {{near_quad, opaque, green}, {far_quad, opaque, red}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 255, 0, 255);
    present(view(), {{far_quad, opaque, red}, {near_quad, opaque, green}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 255, 0, 255);
    present(view(), {{near_quad, opaque, green}, {far_quad, no_test, red}});
    CHECK_PIXEL(Pixels(), 32, 32, 255, 0, 0, 255);
    // Equal depth passes.
    present(view(), {{near_quad, opaque, green}, {near_quad, opaque, blue}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 0, 255, 255);
    // Without its write, the near quad leaves the far one free to draw over it.
    present(view(), {{near_quad, no_write, green}, {far_quad, opaque, red}});
    CHECK_PIXEL(Pixels(), 32, 32, 255, 0, 0, 255);

    // A depth clear to 0.5 hides the far quad and not the near one.
    sl_view_desc half = view();
    half.clear_depth = 0.5f;
    present(half, {{far_quad, opaque, red}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 0, 0, 255);
    present(half, {{near_quad, opaque, green}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 255, 0, 255);
}

TEST_CASE("gpu render: a material's depth compare") {
    Library lib;
    const sl_mesh near_quad = fullscreen(0.25f), far_quad = fullscreen(0.75f);
    const auto compare = [](sl_depth_compare depth_compare, uint32_t flags = 0) {
        sl_material_desc desc{};
        desc.flags = flags;
        desc.depth_compare = depth_compare;
        const sl_material m = sl_material_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    const sl_material opaque = material();
    const sl_vec4 green = {0, 1, 0, 1}, red = {1, 0, 0, 1}, blue = {0, 0, 1, 1};

    // The near quad drawn first, then one at the same depth or farther, which draws where it passes.
    const struct {
        sl_depth_compare compare;
        bool equal, farther;
    } cases[] = {
        {SL_DEPTH_LEQUAL, true, false}, {SL_DEPTH_LESS, false, false},   {SL_DEPTH_EQUAL, true, false},
        {SL_DEPTH_GEQUAL, true, true},  {SL_DEPTH_GREATER, false, true}, {SL_DEPTH_NEQUAL, false, true},
        {SL_DEPTH_NEVER, false, false},
    };
    // Bit 2n: compare n drew over the near quad at its depth; bit 2n + 1: farther. Where it did not, the near
    // quad shows.
    const Rgba green8{0, 255, 0, 255}, blue8{0, 0, 255, 255}, red8{255, 0, 0, 255};
    uint32_t drew = 0, expected = 0;
    for (const auto& c : cases) {
        const sl_material m = compare(c.compare);
        const uint32_t bit = 2u * static_cast<uint32_t>(c.compare);
        present(view(), {{near_quad, opaque, green}, {near_quad, m, blue}});
        Rgba p = Pixels().at(32, 32);
        CHECK(near(p, blue8) || near(p, green8));
        drew |= (near(p, blue8) ? 1u : 0u) << bit;
        present(view(), {{near_quad, opaque, green}, {far_quad, m, red}});
        p = Pixels().at(32, 32);
        CHECK(near(p, red8) || near(p, green8));
        drew |= (near(p, red8) ? 2u : 0u) << bit;
        expected |= ((c.equal ? 1u : 0u) | (c.farther ? 2u : 0u)) << bit;
    }
    CHECK_EQ(drew, expected);

    // The test is against what earlier draws wrote: a LESS draw over the cleared target passes, and then the
    // same quad again does not.
    const sl_material less = compare(SL_DEPTH_LESS);
    present(view(), {{near_quad, less, green}, {near_quad, less, blue}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 255, 0, 255);
    // Without the test, the compare is ignored, even one out of range.
    const sl_material no_test = compare(static_cast<sl_depth_compare>(SL_DEPTH_NEVER + 1), SL_MATERIAL_NO_DEPTH_TEST);
    present(view(), {{near_quad, opaque, green}, {far_quad, no_test, red}});
    CHECK_PIXEL(Pixels(), 32, 32, 255, 0, 0, 255);
}

TEST_CASE("gpu render: blend modes and the alpha cutoff") {
    Library lib;
    const sl_mesh quad_mesh = fullscreen();

    present(view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {1, 1, 1, 1}),
            {{quad_mesh, material(SL_BLEND_ALPHA), {0, 0, 0, 0.5f}}});
    CHECK_PIXEL(Pixels(), 32, 32, 128, 128, 128, 255);

    present(view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.25f, 0, 0, 1}),
            {{quad_mesh, material(SL_BLEND_ADD), {0.5f, 0, 0, 1}}});
    CHECK_PIXEL(Pixels(), 32, 32, 191, 0, 0, 255);

    present(view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {1, 0.5f, 1, 1}),
            {{quad_mesh, material(SL_BLEND_MULTIPLY), {0.5f, 0.5f, 0.5f, 1}}});
    CHECK_PIXEL(Pixels(), 32, 32, 128, 64, 128, 255);

    const sl_material cutoff = material(SL_BLEND_OPAQUE, SL_CULL_BACK, 0, 0.5f);
    present(view(), {{quad_mesh, cutoff, {1, 1, 1, 0.25f}}});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 0, 0, 255);
    present(view(), {{quad_mesh, cutoff, {1, 1, 1, 0.75f}}});
    CHECK_PIXEL(Pixels(), 32, 32, 255, 255, 255, 191);
}

// Three views: a blue clear of the target, then the top-right quadrant by viewport cleared red with the right half
// of it drawn white, then the bottom-left quadrant by scissor cleared green. The logical size is width x height. Its
// mesh is made once, so that the frames one presents hash the same.
struct Quadrants {
    sl_mesh right_half = quad(0.0f, -1.0f, 1.0f, 1.0f, 0.5f);
    sl_material opaque = material();

    void present(uint32_t width = size, uint32_t height = size) const;
};

void Quadrants::present(uint32_t width, uint32_t height) const {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc blue = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 1, 1});
    sl_frame_view(frame, &blue);
    // The top-right quadrant: cleared red, and the right half of it drawn white.
    sl_view_desc corner = view(SL_VIEW_CLEAR_COLOR, {1, 0, 0, 1});
    const float half_w = static_cast<float>(width / 2), half_h = static_cast<float>(height / 2);
    corner.viewport = {half_w, 0, half_w, half_h, 0, 1};
    const sl_view v = sl_frame_view(frame, &corner);
    draw(frame, v, {right_half, opaque});
    // The bottom-left quadrant by scissor: cleared green.
    sl_view_desc scissored = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
    scissored.scissor = {0, static_cast<int32_t>(height / 2), width / 2, height / 2};
    sl_frame_view(frame, &scissored);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
}

void present_quadrants(uint32_t width = size, uint32_t height = size) { Quadrants().present(width, height); }

TEST_CASE("gpu render: views keep to their viewports and scissors, clears included") {
    Library lib;
    present_quadrants();
    const Pixels p;
    CHECK_PIXEL(p, 8, 8, 0, 0, 255, 255);      // top-left: the first view's clear
    CHECK_PIXEL(p, 40, 8, 255, 0, 0, 255);     // the viewport's left half: its clear
    CHECK_PIXEL(p, 56, 8, 255, 255, 255, 255); // its right half: the draw
    CHECK_PIXEL(p, 56, 40, 0, 0, 255, 255);    // below the viewport: untouched
    CHECK_PIXEL(p, 8, 48, 0, 255, 0, 255);     // the scissor
    CHECK_PIXEL(p, 40, 48, 0, 0, 255, 255);    // beside it
}

TEST_CASE("gpu render: vertex colors, indices, lines and points") {
    Library lib;
    struct Vertex {
        float x, y;
        uint8_t rgba[4];
    };
    const Vertex vertices[] = {
        {-1, -1, {255, 0, 0, 255}}, {1, -1, {255, 0, 0, 255}}, {1, 1, {0, 0, 255, 255}}, {-1, 1, {0, 0, 255, 255}}};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT2, 0},
                                              {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 8}};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(Vertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices;
    desc.indices = indices;
    const sl_mesh gradient = sl_mesh_create(&desc);
    REQUIRE(gradient.id != 0);
    const sl_material opaque = material();

    // Colors interpolate from red at the bottom to blue at the top; the draw's color multiplies them.
    present(view(), {{gradient, opaque, {1, 1, 1, 1}}});
    const Pixels p;
    CHECK(p.at(32, 63).r > 240 && p.at(32, 63).b < 15);
    CHECK(p.at(32, 0).b > 240 && p.at(32, 0).r < 15);
    CHECK(near(p.at(32, 31), {p.at(32, 31).r, 0, 255 - p.at(32, 31).r, 255}, 2));
    present(view(), {{gradient, opaque, {0, 1, 1, 1}}});
    CHECK(Pixels().at(32, 63).r == 0);
    // Half the indices: the lower-right triangle alone.
    sl_frame* frame = sl_frame_begin();
    const sl_view_desc full = view();
    const sl_view v = sl_frame_view(frame, &full);
    sl_draw_desc half{};
    half.mesh = gradient;
    half.material = opaque;
    half.range = {0, 3};
    half.color = {1, 1, 1, 1};
    REQUIRE_EQ(sl_frame_draw(frame, v, &half), SL_OK);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    const Pixels lower;
    CHECK(lower.at(59, 59).r > 0);
    CHECK_PIXEL(lower, 4, 4, 0, 0, 0, 255);

    // A point at pixel (32, 32)'s center, and a horizontal line through row 16's.
    const float point[] = {0.5f / 32.0f, -0.5f / 32.0f, 0.5f};
    const float line[] = {-1.0f, 1.0f - 16.5f / 32.0f, 0.5f, 1.0f, 1.0f - 16.5f / 32.0f, 0.5f};
    present(view(), {{mesh(point, 1, SL_PRIMITIVE_POINTS), opaque}, {mesh(line, 2, SL_PRIMITIVE_LINES), opaque}});
    const Pixels drawn;
    CHECK_PIXEL(drawn, 32, 32, 255, 255, 255, 255);
    CHECK_PIXEL(drawn, 33, 33, 0, 0, 0, 255);
    CHECK_PIXEL(drawn, 20, 16, 255, 255, 255, 255);
    CHECK_PIXEL(drawn, 20, 18, 0, 0, 0, 255);
}

TEST_CASE("gpu render: frame meshes draw what each frame gave them, beside pooled meshes") {
    Library lib;
    // Pooled meshes at handle indices 0 and 1, the frame's first mesh being {1}: a draw of it draws the frame's.
    const sl_mesh left = quad(-1.0f, -1.0f, 0.0f, 1.0f, 0.5f);
    const sl_mesh whole_target = fullscreen();
    REQUIRE_EQ(whole_target.id & 0xfffffu, 1u);
    const sl_material opaque = material();
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    // A quarter of the target, as four corners and six indices.
    auto corners = [](float x0, float y0) {
        return std::array<float, 12>{x0, y0, 0.5f, x0 + 1, y0, 0.5f, x0 + 1, y0 + 1, 0.5f, x0, y0 + 1, 0.5f};
    };
    auto frame_mesh = [&](sl_frame* frame, uint64_t id, const float* vertices, uint32_t count, const uint16_t* idx) {
        sl_mesh_desc desc{};
        desc.vertex_count = count;
        desc.vertex_stride = 12;
        desc.attributes = position3;
        desc.attribute_count = 1;
        desc.vertices = vertices;
        if (idx) {
            desc.index_count = 6;
            desc.index_format = SL_INDEX_U16;
            desc.indices = idx;
        }
        const sl_mesh m = sl_frame_mesh(frame, id, &desc);
        REQUIRE(m.id != 0);
        return m;
    };
    const sl_view_desc full = view();

    // Upper right indexed, lower right not: two meshes at their places in one buffer. Frames alternate which way
    // round, past the frame slots, so each slot's buffer has its own frame's.
    for (uint32_t i = 0; i < 8; ++i) {
        const bool flip = i % 2 != 0;
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view v = sl_frame_view(frame, &full);
        const std::array<float, 12> upper = corners(0.0f, flip ? -1.0f : 0.0f);
        const std::array<float, 12> lower = corners(0.0f, flip ? 0.0f : -1.0f);
        const float lower_list[] = {lower[0], lower[1], lower[2], lower[3], lower[4],  lower[5],
                                    lower[6], lower[7], lower[8], lower[0], lower[1],  lower[2],
                                    lower[6], lower[7], lower[8], lower[9], lower[10], lower[11]};
        const sl_mesh a = frame_mesh(frame, SL_ID(1, 0), upper.data(), 4, indices);
        const sl_mesh b = frame_mesh(frame, SL_ID(2, 0), lower_list, 6, nullptr);
        draw(frame, v, {left, opaque, {0, 1, 0, 1}});
        draw(frame, v, {a, opaque, {1, 0, 0, 1}});
        draw(frame, v, {b, opaque, {0, 0, 1, 1}});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Pixels p;
        CHECK_PIXEL(p, 16, 16, 0, 255, 0, 255);
        CHECK_PIXEL(p, 16, 48, 0, 255, 0, 255);
        CHECK_PIXEL(p, 48, flip ? 48 : 16, 255, 0, 0, 255);
        CHECK_PIXEL(p, 48, flip ? 16 : 48, 0, 0, 255, 255);
    }

    // A frame whose meshes pass 64 KiB: the slots' buffers grow.
    std::vector<float> many(6000 * 3, 0.0f); // past the quad, triangles of no area
    const std::array<float, 12> whole = {-1, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
    const uint32_t order[] = {0, 1, 2, 0, 2, 3};
    for (uint32_t k = 0; k < 6; ++k)
        for (uint32_t c = 0; c < 3; ++c)
            many[k * 3 + c] = whole[order[k] * 3 + c];
    for (uint32_t i = 0; i < 6; ++i) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view v = sl_frame_view(frame, &full);
        draw(frame, v, {frame_mesh(frame, 0, many.data(), 6000, nullptr), opaque, {1, 1, 0, 1}});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Pixels p;
        CHECK_PIXEL(p, 8, 8, 255, 255, 0, 255);
        CHECK_PIXEL(p, 56, 56, 255, 255, 0, 255);
    }
    sl_render_stats st;
    sl_render_get_stats(&st);
    CHECK_EQ(st.problems, 0u);
    CHECK_EQ(st.frames_invalid, 0u);
}

TEST_CASE("gpu render: a frame mesh that matches blends its vertices from the previous frame's") {
    for (const uint32_t flags : {0u, uint32_t{SL_RENDER_MOTION_VECTORS}}) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, flags);
        const sl_material opaque = material();
        std::vector<float> motion(size_t{size} * size * 2);
        // Motion at pixel (x, y): the last present's place less this one's.
        const auto moved = [&](uint32_t x, uint32_t y, float mx, float my) {
            REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
            const float* m = &motion[(size_t{y} * size + x) * 2];
            return std::fabs(m[0] - mx) < 0.05f && std::fabs(m[1] - my) < 0.05f;
        };
        const auto white = [](const Pixels& p, uint32_t x) { return near(p.at(x, 32), Rgba{255, 255, 255, 255}); };
        const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
        // Frame mesh 5: a strip of a quarter of the target from clip x, as four corners and six indices, or as six
        // vertices, which no longer match the four.
        const auto submit = [&](float x, bool indexed) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const float r = x + 0.5f;
            const float corners[] = {x, -1, 0.5f, r, -1, 0.5f, r, 1, 0.5f, x, 1, 0.5f};
            const float list[] = {x, -1, 0.5f, r, -1, 0.5f, r, 1, 0.5f, x, -1, 0.5f, r, 1, 0.5f, x, 1, 0.5f};
            sl_mesh_desc desc{};
            desc.vertex_count = indexed ? 4 : 6;
            desc.vertex_stride = 12;
            desc.attributes = position3;
            desc.attribute_count = 1;
            desc.vertices = indexed ? corners : list;
            if (indexed) {
                desc.index_count = 6;
                desc.index_format = SL_INDEX_U16;
                desc.indices = indices;
            }
            const sl_mesh m = sl_frame_mesh(frame, 5, &desc);
            REQUIRE(m.id != 0);
            draw(frame, v, {m, opaque});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        const bool motion_on = flags != 0;

        submit(-1.0f, true); // pixels 0 to 16
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        // To pixels 32 to 48: a quarter of the way it is at 8 to 24, from 0 to 16 at the last present.
        submit(0.0f, true);
        REQUIRE_EQ(sl_render_present(0.25f), SL_OK);
        const Pixels quarter;
        CHECK(white(quarter, 20));
        CHECK(!white(quarter, 4));
        CHECK(!white(quarter, 28));
        if (motion_on)
            CHECK(moved(20, 32, -8.0f, 0.0f));
        // The same pair again: from where the last present showed it.
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        const Pixels half;
        CHECK(white(half, 28));
        CHECK(!white(half, 12));
        CHECK(!white(half, 36));
        if (motion_on)
            CHECK(moved(28, 32, -8.0f, 0.0f));
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Pixels whole;
        CHECK(white(whole, 32));
        CHECK(white(whole, 47));
        CHECK(!white(whole, 31));
        CHECK(!white(whole, 48));
        if (motion_on)
            CHECK(moved(40, 32, -16.0f, 0.0f));
        // The next pair, from the current frame of the last: halfway to 48 to 64.
        submit(0.5f, true);
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        const Pixels next;
        CHECK(white(next, 44));
        CHECK(!white(next, 36));
        CHECK(!white(next, 60));
        if (motion_on)
            CHECK(moved(44, 32, -8.0f, 0.0f));
        // Six vertices do not match four: the current frame's, at any alpha, with no motion of its own.
        submit(-0.5f, false);
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        const Pixels unmatched;
        CHECK(white(unmatched, 20));
        CHECK(!white(unmatched, 44));
        if (motion_on)
            CHECK(moved(20, 32, 0.0f, 0.0f));
        sl_render_stats st;
        sl_render_get_stats(&st);
        CHECK_EQ(st.problems, 0u);
    }
}

TEST_CASE("gpu render: particles face the view and blend each from its own previous record") {
    for (const uint32_t flags : {0u, uint32_t{SL_RENDER_MOTION_VECTORS}}) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, flags);
        const sl_material opaque = material();
        std::vector<float> motion(size_t{size} * size * 2);
        const auto moved = [&](uint32_t x, uint32_t y, float mx, float my) {
            REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
            const float* m = &motion[(size_t{y} * size + x) * 2];
            return std::fabs(m[0] - mx) < 0.05f && std::fabs(m[1] - my) < 0.05f;
        };
        const auto lit = [](const Pixels& p, uint32_t x, uint32_t y) { return p.at(x, y).r > 128; };
        const auto particle = [](uint64_t id, float x, float y, float rotation, sl_vec2 extent, sl_vec4 color) {
            sl_particle p{};
            p.id = id;
            p.position = {x, y, 0.5f};
            p.rotation = rotation;
            p.size = extent;
            p.color = color;
            return p;
        };
        const auto submit = [&](const sl_particle* particles, uint32_t count) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const sl_mesh set = sl_frame_particles(frame, 9, particles, count);
            REQUIRE(set.id != 0);
            draw(frame, v, {set, opaque});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        const bool motion_on = flags != 0;
        constexpr float pi = 3.14159265f;
        constexpr sl_vec4 white = {1, 1, 1, 1}, magenta = {1, 0, 1, 1};
        // Particle 1, 8 pixels square, goes from pixel (8, 32) to (40, 32) and from white to magenta; particle 2
        // appears at (48, 16); particle 3, 16 by 4 pixels at (16, 48), turns three quarters of the way round, which
        // is a quarter back the shorter way.
        const sl_particle first[2] = {particle(3, -0.5f, -0.5f, 0.0f, {0.5f, 0.125f}, white),
                                      particle(1, -0.75f, 0.0f, 0.0f, {0.25f, 0.25f}, white)};
        const sl_particle second[3] = {particle(2, 0.5f, 0.5f, 0.0f, {0.25f, 0.25f}, white),
                                       particle(1, 0.25f, 0.0f, 0.0f, {0.25f, 0.25f}, magenta),
                                       particle(3, -0.5f, -0.5f, 1.5f * pi, {0.5f, 0.125f}, white)};
        submit(first, 2);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Pixels before;
        CHECK_PIXEL(before, 8, 32, 255, 255, 255, 255);
        CHECK(lit(before, 22, 48));
        CHECK(!lit(before, 16, 42));

        submit(second, 3);
        REQUIRE_EQ(sl_render_present(0.25f), SL_OK);
        const Pixels quarter;
        CHECK(near(quarter.at(16, 32), Rgba{255, 191, 255, 255}, 2));
        CHECK(!lit(quarter, 8, 32));
        CHECK(!lit(quarter, 26, 32));
        CHECK_PIXEL(quarter, 48, 16, 255, 255, 255, 255); // unmatched, as it is
        // An eighth of a turn back: its right end lower, its left end higher.
        CHECK(lit(quarter, 21, 50));
        CHECK(lit(quarter, 11, 46));
        CHECK(!lit(quarter, 21, 46));
        if (motion_on) {
            CHECK(moved(16, 32, -8.0f, 0.0f));
            CHECK(moved(48, 16, 0.0f, 0.0f));
        }

        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Pixels whole;
        CHECK_PIXEL(whole, 40, 32, 255, 0, 255, 255);
        CHECK(!lit(whole, 16, 32));
        CHECK(lit(whole, 16, 42)); // a quarter turn: tall
        CHECK(!lit(whole, 22, 48));
        if (motion_on)
            CHECK(moved(40, 32, -24.0f, 0.0f));
        sl_render_stats st;
        sl_render_get_stats(&st);
        CHECK_EQ(st.problems, 0u);
        CHECK_EQ(st.frames_invalid, 0u);
    }
}

TEST_CASE("gpu render: textures sample through texture 0, also those converted on the CPU") {
    Library lib;
    // A clip-space square with texture coordinates 0 to 1, as two triangles.
    const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                              -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = 20;
    mesh_desc.attributes = attributes;
    mesh_desc.attribute_count = 2;
    mesh_desc.vertices = vertices;
    const sl_mesh textured = sl_mesh_create(&mesh_desc);
    REQUIRE(textured.id != 0);
    const sl_mesh untextured = fullscreen();
    const sl_material opaque = material();

    const auto make = [](uint32_t w, uint32_t h, sl_texture_format format, const void* data) {
        sl_texture_desc desc{};
        desc.width = w;
        desc.height = h;
        desc.format = format;
        desc.data = data;
        const sl_texture t = sl_texture_create(&desc);
        REQUIRE(t.id != 0);
        return t;
    };
    // BC1 whose sides are not multiples of 4 goes through RGBA8 on every GPU: 2 x 2 blocks of solid red.
    uint8_t bc1[32] = {};
    for (uint32_t block = 0; block < 4; ++block) {
        bc1[block * 8 + 1] = 0xf8;
        bc1[block * 8 + 3] = 0xf8;
    }
    const uint8_t green565[8] = {0xe0, 0x07, 0xe0, 0x07, 0xe0, 0x07, 0xe0, 0x07};
    const uint8_t gray[1] = {128};
    const sl_texture red = make(6, 6, SL_TEXTURE_BC1, bc1), green = make(2, 2, SL_TEXTURE_RGB565, green565),
                     dim = make(1, 1, SL_TEXTURE_R8, gray);
    sl_render_stats stats;
    sl_render_get_stats(&stats);
    CHECK_EQ(stats.textures, 3u);

    const auto present_textured = [&](sl_mesh m, sl_texture t, sl_vec4 color) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        sl_texture_binding binding{};
        binding.texture = t;
        sl_draw_desc d{};
        d.mesh = m;
        d.material = opaque;
        d.color = color;
        d.textures = &binding;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    present_textured(textured, red, {1, 1, 1, 1});
    CHECK_PIXEL(Pixels(), 32, 32, 255, 0, 0, 255);
    present_textured(textured, green, {1, 1, 1, 1});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 255, 0, 255);
    // R8 lands in every channel, times the draw color.
    present_textured(textured, dim, {1, 0.5f, 1, 1});
    CHECK_PIXEL(Pixels(), 32, 32, 128, 64, 128, 128);
    // A mesh without texture coordinates draws untextured, whatever it binds.
    present_textured(untextured, red, {0, 0, 1, 1});
    CHECK_PIXEL(Pixels(), 32, 32, 0, 0, 255, 255);

    sl_texture_release(red);
    sl_texture_release(green);
    sl_texture_release(dim);
}

TEST_CASE("gpu render: a transform blends between frames at the present's alpha") {
    Library lib;
    const sl_mesh small = quad(-0.1f, -0.1f, 0.1f, 0.1f, 0.5f);
    const sl_material opaque = material();
    for (float x : {-0.5f, 0.5f}) {
        sl_frame* frame = sl_frame_begin();
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        const Mat34 world = Mat34::from_translation(Vec3{x, 0.0f, 0.0f});
        const sl_xform xform = sl_xform_set(frame, 7, &world, 0);
        draw(frame, v, {small, opaque, {1, 1, 1, 1}, xform});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    // x -0.5 is pixel 16, 0 is pixel 32, 0.5 is pixel 48.
    const auto lit = [](uint32_t x) { return Pixels().at(x, 32).r == 255; };
    REQUIRE_EQ(sl_render_present(0.0f), SL_OK);
    CHECK(lit(16) && !lit(32) && !lit(48));
    REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
    CHECK(!lit(16) && lit(32) && !lit(48));
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK(!lit(16) && !lit(32) && lit(48));
}

TEST_CASE("gpu render: a draw's color and combiner constants blend at the present's alpha, alone out of its batch") {
    Library lib;
    const sl_mesh small = quad(-0.1f, -0.1f, 0.1f, 0.1f, 0.5f);
    const sl_material opaque = material();
    // K0 alone.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material konst = sl_material_create(&md);
    REQUIRE(konst.id != 0);

    // Three order-independent red quads in one batch, the middle one turning blue, and a combiner quad whose K0
    // goes from black to orange.
    for (uint32_t frame_index = 0; frame_index < 2; ++frame_index) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (uint32_t i = 0; i < 4; ++i) {
            const Mat34 world = Mat34::from_translation(Vec3{-0.75f + 0.5f * static_cast<float>(i), 0.0f, 0.0f});
            const sl_xform x = sl_xform_set(frame, SL_ID(1, i), &world, 0);
            sl_draw_desc d{};
            d.mesh = small;
            d.material = opaque;
            d.xforms = &x;
            d.xform_count = 1;
            d.flags = SL_DRAW_ORDER_INDEPENDENT;
            d.color = frame_index && i == 1 ? sl_vec4{0, 0, 1, 1} : sl_vec4{1, 0, 0, 1};
            sl_combiner_params params{};
            if (i == 3) {
                d.material = konst;
                params.konst[0][0] = frame_index ? 200 : 0;
                params.konst[0][1] = frame_index ? 100 : 0;
                params.konst[0][3] = 255;
                d.combiner_params = &params;
            }
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    // x -0.75 is pixel 8, -0.25 pixel 24, 0.25 pixel 40 and 0.75 pixel 56.
    REQUIRE_EQ(sl_render_present(0.0f), SL_OK);
    {
        const Pixels p;
        CHECK_PIXEL(p, 8, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 24, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 40, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 56, 32, 0, 0, 0, 255);
    }
    REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
    {
        const Pixels p;
        CHECK_PIXEL(p, 8, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 24, 32, 128, 0, 128, 255);
        CHECK_PIXEL(p, 40, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 56, 32, 100, 50, 0, 255);
    }
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    {
        const Pixels p;
        CHECK_PIXEL(p, 8, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 24, 32, 0, 0, 255, 255);
        CHECK_PIXEL(p, 40, 32, 255, 0, 0, 255);
        CHECK_PIXEL(p, 56, 32, 200, 100, 0, 255);
    }
}

TEST_CASE("gpu render: motion vectors follow each draw's transform and camera from the last present") {
    for (const sl_render_sink sink : {SL_RENDER_SINK_NULL, SL_RENDER_SINK_GPU}) {
        Library lib(sink);
        float none[2];
        CHECK_EQ(sl_render_read_motion(none, sizeof none, 0), SL_ERROR_UNSUPPORTED);
    }
    for (const uint32_t scale : {1u, 2u}) {
        Library lib(SL_RENDER_SINK_GPU, "", scale, SL_RENDER_MOTION_VECTORS);
        const uint32_t side = size * scale;
        std::vector<float> motion(size_t{side} * side * 2);
        CHECK_EQ(sl_render_read_motion(nullptr, 0, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), side * 8 - 1),
                 SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float) - 1, 0), SL_ERROR_INVALID_ARGUMENT);
        // Motion at logical pixel (x, y), in the target's pixels.
        const auto moved = [&](uint32_t x, uint32_t y, float mx, float my) {
            const float* m = &motion[(size_t{y * scale} * side + x * scale) * 2];
            return std::fabs(m[0] - mx * static_cast<float>(scale)) < 0.05f &&
                   std::fabs(m[1] - my * static_cast<float>(scale)) < 0.05f;
        };
        const sl_mesh small = quad(-0.1f, -0.1f, 0.1f, 0.1f, 0.5f);
        const sl_material opaque = material(), blended = material(SL_BLEND_ALPHA);
        // An opaque quad and a blended one, each moving, under a camera that pans in the third frame; the fourth
        // snaps the opaque quad.
        const auto submit = [&](Vec3 at, Vec3 blended_at, float pan, bool snap) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            sl_view_desc full = view();
            full.camera.view = Mat34::from_translation(Vec3{-pan, 0.0f, 0.0f});
            const sl_view v = sl_frame_view(frame, &full);
            const Mat34 world = Mat34::from_translation(at), blended_world = Mat34::from_translation(blended_at);
            draw(frame, v, {small, opaque, {1, 1, 1, 1}, sl_xform_set(frame, 7, &world, 0)});
            draw(frame, v, {small, blended, {1, 1, 1, 0.5f}, sl_xform_set(frame, 8, &blended_world, 0)});
            if (snap)
                CHECK_EQ(sl_xform_snap(frame, 7), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        // The first present has no history: nothing moves.
        submit({-0.5f, 0.0f, 0.0f}, {0.5f, -0.5f, 0.0f}, 0.0f, false);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        CHECK(moved(16, 32, 0.0f, 0.0f));

        // Halfway to (0.5, 0.5) the quad is at pixel (32, 24), from (16, 32) at the last present. The blended quad
        // writes none, so where it is shows the clear's.
        submit({0.5f, 0.5f, 0.0f}, {-0.5f, -0.5f, 0.0f}, 0.0f, false);
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        CHECK_EQ(Pixels(scale).at(32, 24).r, 255);
        CHECK(moved(32, 24, -16.0f, 8.0f));
        CHECK(moved(32, 48, 0.0f, 0.0f));
        CHECK(moved(16, 32, 0.0f, 0.0f));
        CHECK(moved(2, 2, 0.0f, 0.0f));

        // The quad stays and the camera pans right by half the view: shown at (32, 16), from (32, 24).
        submit({0.5f, 0.5f, 0.0f}, {-0.5f, -0.5f, 0.0f}, 0.5f, false);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        CHECK_EQ(Pixels(scale).at(32, 16).r, 255);
        CHECK(moved(32, 16, 0.0f, 8.0f));

        // A snapped quad has no history, and the camera stood still.
        submit({0.0f, -0.5f, 0.0f}, {-0.5f, -0.5f, 0.0f}, 0.5f, true);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        CHECK_EQ(Pixels(scale).at(16, 48).r, 255);
        CHECK(moved(16, 48, 0.0f, 0.0f));
        CHECK(moved(32, 16, 0.0f, 0.0f));
    }
}

TEST_CASE("gpu render: frames hash as on the null sink") {
    const auto scene_hash = [](sl_render_sink sink) {
        Library lib(sink);
        const sl_mesh m = fullscreen();
        const sl_material mat = material(SL_BLEND_ALPHA);
        present(view(), {{m, mat, {0.5f, 0.25f, 1, 0.5f}}});
        return sl_render_frame_hash();
    };
    const uint64_t on_null = scene_hash(SL_RENDER_SINK_NULL);
    CHECK(on_null != 0);
    CHECK_EQ(scene_hash(SL_RENDER_SINK_GPU), on_null);
}

TEST_CASE("gpu render: the pipeline list makes last run's pipelines at init") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "pipeline_list";
    std::filesystem::remove_all(dir);
    const std::string path = (dir / "cache/pipelines.slpc").string();
    sl_render_stats stats{};
    // Three pipelines: two blends of one mesh, and a mesh of lines.
    const auto run = [&path, &stats] {
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        sl_render_get_stats(&stats);
        const uint32_t warmed = stats.pipelines_warmed;
        const float line[] = {-1, 0, 0, 1, 0, 0};
        present(view(), {{fullscreen(), material(), {0, 1, 0, 1}},
                         {fullscreen(0.25f), material(SL_BLEND_ALPHA), {1, 0, 0, 0.5f}},
                         {mesh(line, 2, SL_PRIMITIVE_LINES), material(), {0, 0, 1, 1}}});
        const Pixels p;
        CHECK_PIXEL(p, 8, 8, 128, 128, 0, 255);
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.pipelines, 3u);
        CHECK_EQ(stats.pipelines_warmed, warmed);
        return warmed;
    };

    CHECK_EQ(run(), 0u);
    REQUIRE(std::filesystem::exists(path));
    CHECK_EQ(run(), 3u);

    // A damaged list is rebuilt.
    std::ofstream(path, std::ios::binary | std::ios::trunc) << "damaged";
    CHECK_EQ(run(), 0u);
    CHECK_EQ(run(), 3u);

    // "" keeps none, and the null sink makes no pipelines.
    std::filesystem::remove_all(dir);
    {
        Library lib(SL_RENDER_SINK_GPU, "");
        present(view(), {{fullscreen(), material(), {1, 1, 1, 1}}});
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.pipelines, 1u);
        CHECK_EQ(stats.pipelines_warmed, 0u);
    }
    {
        Library lib(SL_RENDER_SINK_NULL, path.c_str());
        present(view(), {{fullscreen(), material(), {1, 1, 1, 1}}});
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.pipelines, 0u);
    }
    CHECK(!std::filesystem::exists(dir));
}

TEST_CASE("gpu render: the pipeline list is written while the sink runs, 120 frames after the last new pipeline") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "pipeline_list_running";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "pipelines.slpc").string(), copy = (dir / "copy.slpc").string();
    const auto written = [] {
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.pipeline_lists_written;
    };
    // Polls the lists written while the sink runs until they reach `count`, 10 s at most.
    const auto wait_written = [&written](uint32_t count) {
        for (int i = 0; i < 1000 && written() < count; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        return written();
    };
    // The keys a list holds, from its header: the count of its second table, at bytes 28 to 31.
    const auto records = [](const std::string& file) {
        std::ifstream in(file, std::ios::binary);
        uint8_t header[32] = {};
        in.read(reinterpret_cast<char*>(header), sizeof header);
        return in ? sl_load_le32(header + 28) : 0u;
    };
    // The pipelines a sink started from the list makes at init.
    const auto warmed = [](const std::string& file) {
        Library lib(SL_RENDER_SINK_GPU, file.c_str());
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        return stats.pipelines_warmed;
    };
    // Long enough for a write handed over too early to land, and for a write at shutdown to change the file's time.
    const auto settle = [] { std::this_thread::sleep_for(std::chrono::milliseconds(100)); };

    {
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const sl_mesh m = fullscreen();
        const sl_material opaque = material(), alpha = material(SL_BLEND_ALPHA);
        // The frame that makes the pipeline, then 119 that make none: no list yet.
        present(view(), {{m, opaque}});
        for (int frame = 1; frame < 120; ++frame)
            present(view(), {{m, opaque}});
        settle();
        CHECK_EQ(written(), 0u);
        CHECK(!std::filesystem::exists(path));
        // The 120th: written while the sink runs, naming the pipeline.
        present(view(), {{m, opaque}});
        REQUIRE_EQ(wait_written(1), 1u);
        CHECK_EQ(records(path), 1u);
        std::filesystem::copy_file(path, copy);
        // Another pipeline makes the list stale again, and shutdown writes it.
        present(view(), {{m, alpha}});
        settle();
        CHECK_EQ(written(), 1u);
    }
    CHECK_EQ(records(path), 2u);
    CHECK_EQ(warmed(copy), 1u);
    CHECK_EQ(warmed(path), 2u);

    // A list the run's write left current is not written again at shutdown.
    std::filesystem::file_time_type before;
    {
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const sl_mesh m = fullscreen();
        const sl_material opaque = material();
        const float line[] = {-1, 0, 0, 1, 0, 0};
        present(view(), {{m, opaque}, {mesh(line, 2, SL_PRIMITIVE_LINES), opaque}});
        for (int frame = 0; frame < 120; ++frame)
            present(view(), {{m, opaque}});
        REQUIRE_EQ(wait_written(1), 1u);
        before = std::filesystem::last_write_time(path);
        settle();
    }
    CHECK(std::filesystem::last_write_time(path) == before);
    CHECK_EQ(records(path), 3u);
    std::filesystem::remove_all(dir);
}

TEST_CASE("gpu render: a combiner's pipeline goes in the pipeline list, and its frames hash as on the null sink") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "combiner_pipeline_list";
    std::filesystem::remove_all(dir);
    const std::string path = (dir / "pipelines.slpc").string();
    // A clip-space square with both colors and two sets of texture coordinates, which the combiner's pipeline reads.
    struct Vertex {
        float x, y, z;
        float r0, g0, b0, a0, r1, g1, b1, a1;
        float u0, v0, u1, v1;
    };
    const Vertex vertices[] = {
        {-1, -1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 0, 1}, {1, -1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 1},
        {1, 1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 1, 0, 1, 0},   {-1, -1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 0, 1, 0, 1},
        {1, 1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 1, 0, 1, 0},   {-1, 1, 0.5f, 1, 1, 1, 1, 0, 0, 1, 1, 0, 0, 0, 0}};
    const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},   {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
        {SL_VERTEX_COLOR1, SL_VERTEX_FLOAT4, 28},    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 44},
        {SL_VERTEX_TEXCOORD1, SL_VERTEX_FLOAT2, 52},
    };
    // One stage: K0 plus color 1, which is blue, and K0's alpha.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_RASC, SL_CC_ONE, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR1A1;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_params params{};
    params.konst[0][0] = 10;
    params.konst[0][1] = 20;
    params.konst[0][2] = 30;
    params.konst[0][3] = 40;

    // Draws the square and returns how many pipelines init made from the list, and the frame's hash.
    const auto run = [&](sl_render_sink sink) {
        Library lib(sink, path.c_str());
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        const uint32_t warmed = stats.pipelines_warmed;
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = sizeof(Vertex);
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = 5;
        mesh_desc.vertices = vertices;
        const sl_mesh m = sl_mesh_create(&mesh_desc);
        sl_material_desc material_desc{};
        material_desc.combiner = &combiner;
        const sl_material mat = sl_material_create(&material_desc);
        REQUIRE((m.id != 0 && mat.id != 0));
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        sl_draw_desc d{};
        d.mesh = m;
        d.material = mat;
        d.combiner_params = &params;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        if (sink == SL_RENDER_SINK_GPU) {
            CHECK(near(Pixels().at(32, 32), Rgba{10, 20, 255, 40}, 0));
            sl_render_get_stats(&stats);
            CHECK_EQ(stats.pipelines, 1u);
        }
        return std::pair{warmed, sl_render_frame_hash()};
    };

    const auto [cold, hash] = run(SL_RENDER_SINK_GPU);
    CHECK_EQ(cold, 0u);
    REQUIRE(std::filesystem::exists(path));
    const auto [warm, warm_hash] = run(SL_RENDER_SINK_GPU);
    CHECK_EQ(warm, 1u);
    CHECK(hash != 0);
    CHECK_EQ(warm_hash, hash);
    CHECK_EQ(run(SL_RENDER_SINK_NULL).second, hash);
    std::filesystem::remove_all(dir);
}

TEST_CASE("gpu render: the render scale multiplies the main target, viewports and scissors, not the frame's hash") {
    const auto quadrants = [](uint32_t scale, std::vector<uint8_t>& pixels) {
        Library lib(SL_RENDER_SINK_GPU, "", scale);
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        CHECK_EQ(w, size * scale);
        CHECK_EQ(h, size * scale);
        present_quadrants();
        pixels.resize(size_t{w} * h * 4);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        CHECK_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), w * 4 - 1), SL_ERROR_INVALID_ARGUMENT);
        return sl_render_frame_hash();
    };
    std::vector<uint8_t> one, three;
    const uint64_t hash = quadrants(1, one);
    CHECK_EQ(quadrants(3, three), hash);
    // Every edge is on a logical pixel's, so each logical pixel becomes 3 x 3 of the same color.
    uint32_t differing = 0;
    for (uint32_t y = 0; y < size * 3; ++y)
        for (uint32_t x = 0; x < size * 3; ++x)
            differing +=
                std::memcmp(&three[(size_t{y} * size * 3 + x) * 4], &one[(size_t{y / 3} * size + x / 3) * 4], 4) != 0;
    CHECK_EQ(differing, 0u);

    // The scaled target's side is limited, not the logical one's.
    sl_init_desc init{};
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = 8193;
    desc.render_scale = 2;
    CHECK_EQ(sl_render_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    sl_shutdown();
}

TEST_CASE("gpu render: a new render scale applies at the next present, copy targets resampled with the target") {
    Library lib;
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                              -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = 20;
    mesh_desc.attributes = attributes;
    mesh_desc.attribute_count = 2;
    mesh_desc.vertices = vertices;
    const sl_mesh textured = sl_mesh_create(&mesh_desc);
    REQUIRE(textured.id != 0);
    const sl_material opaque = material();
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = size;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copied = sl_texture_create(&texture_desc);
    REQUIRE(copied.id != 0);

    const auto read = [](uint32_t scale) {
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        CHECK_EQ(w, size * scale);
        CHECK_EQ(h, size * scale);
        std::vector<uint8_t> pixels(size_t{w} * h * 4);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        return pixels;
    };
    // The copy target drawn over the whole target, a texel to a logical pixel.
    const auto present_copied = [&](sl_texture texture) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        sl_texture_binding binding{};
        binding.texture = texture;
        sl_draw_desc d{};
        d.mesh = textured;
        d.material = opaque;
        d.color = {1, 1, 1, 1};
        d.textures = &binding;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return sl_render_frame_hash();
    };
    // Each scaled pixel the color of the logical pixel it is in.
    const auto differing = [](const std::vector<uint8_t>& scaled, uint32_t scale, const std::vector<uint8_t>& one) {
        uint32_t n = 0;
        for (uint32_t y = 0; y < size * scale; ++y)
            for (uint32_t x = 0; x < size * scale; ++x)
                n += std::memcmp(&scaled[(size_t{y} * size * scale + x) * 4],
                                 &one[(size_t{y / scale} * size + x / scale) * 4], 4) != 0;
        return n;
    };

    // The quadrants, copied into a copy target after the last view.
    const sl_mesh right_half = quad(0.0f, -1.0f, 1.0f, 1.0f, 0.5f);
    const auto present_quadrants_copied = [&](sl_texture texture) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc blue = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 1, 1});
        sl_frame_view(frame, &blue);
        sl_view_desc corner = view(SL_VIEW_CLEAR_COLOR, {1, 0, 0, 1});
        corner.viewport = {32, 0, 32, 32, 0, 1};
        draw(frame, sl_frame_view(frame, &corner), {right_half, opaque});
        sl_view_desc scissored = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
        scissored.scissor = {0, 32, 32, 32};
        sl_copy_desc copy{};
        copy.view = sl_frame_view(frame, &scissored);
        copy.texture = texture;
        copy.format = SL_COPY_RGBA8;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    present_quadrants_copied(copied);
    const std::vector<uint8_t> one = read(1);
    const uint64_t hash = present_copied(copied);
    CHECK_EQ(differing(read(1), 1, one), 0u);

    // The scale changes at the next present, not before; a bad one is refused and leaves the pending one.
    CHECK_EQ(sl_render_set_scale(3), SL_OK);
    CHECK_EQ(sl_render_set_scale(2), SL_OK);
    CHECK_EQ(sl_render_set_scale(0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_set_scale(17), SL_ERROR_INVALID_ARGUMENT);
    uint32_t w = 0, h = 0;
    REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
    CHECK_EQ(w, size);
    CHECK_EQ(h, size);
    // What the copy target held, resampled; then a copy at the new scale, which fits it only once it is resampled.
    CHECK_EQ(present_copied(copied), hash);
    CHECK_EQ(differing(read(2), 2, one), 0u);
    present_quadrants_copied(copied);
    CHECK_EQ(present_copied(copied), hash);
    CHECK_EQ(differing(read(2), 2, one), 0u);

    // Back to 1: a copy target made at 2 takes a copy at 1, and the first is resampled down to what it was.
    const sl_texture later = sl_texture_create(&texture_desc);
    REQUIRE(later.id != 0);
    CHECK_EQ(sl_render_set_scale(1), SL_OK);
    present_quadrants_copied(later);
    present_copied(later);
    CHECK_EQ(differing(read(1), 1, one), 0u);
    CHECK_EQ(present_copied(copied), hash);
    CHECK_EQ(differing(read(1), 1, one), 0u);
    sl_texture_release(later);
    sl_texture_release(copied);
    present(view(), {});
}

TEST_CASE("gpu render: the render scale is the GPU sink's, and only while running") {
    CHECK_EQ(sl_render_set_scale(2), SL_ERROR_NOT_INITIALIZED);
    Library lib(SL_RENDER_SINK_NULL);
    CHECK_EQ(sl_render_set_scale(2), SL_ERROR_UNSUPPORTED);
}

namespace {

// The main target as read back, at whatever size it has.
class Target {
  public:
    Target() {
        REQUIRE_EQ(sl_render_get_target_size(&width_, &height_), SL_OK);
        data_.resize(size_t{width_} * height_ * 4);
        REQUIRE_EQ(sl_render_read_pixels(data_.data(), data_.size(), 0), SL_OK);
    }
    uint32_t width() const { return width_; }
    uint32_t height() const { return height_; }
    const std::vector<uint8_t>& bytes() const { return data_; }
    Rgba at(uint32_t x, uint32_t y) const {
        const uint8_t* p = &data_[(size_t{y} * width_ + x) * 4];
        return {p[0], p[1], p[2], p[3]};
    }

  private:
    uint32_t width_ = 0, height_ = 0;
    std::vector<uint8_t> data_;
};

sl_view_desc anchored(sl_anchor anchor, sl_viewport viewport, sl_vec4 clear) {
    sl_view_desc v = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, clear);
    v.anchor = anchor;
    v.viewport = viewport;
    return v;
}

} // namespace

TEST_CASE("gpu render: a frame with HUD hidden is the same frame drawn without its HUD draws, and hashes as shown") {
    Library lib;
    // At z -1 under a perspective projection whose w is -z, clip coordinates are the positions; the world view's
    // projection must be one, as an orthographic projection's draws are HUD.
    const sl_mesh world = quad(-0.75f, -0.75f, 0.25f, 0.25f, -1.0f);
    const sl_mesh hud = quad(-0.25f, -0.25f, 0.75f, 0.75f, 0.5f);
    const sl_material opaque = material();
    const sl_mesh cover = fullscreen();
    const sl_material blended = material(SL_BLEND_ALPHA);
    // A view of the world, then the game's 2D over it: its draws are HUD (SL_VIEW_2D).
    const auto present_scene = [&](bool with_hud) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc world_desc = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 0.5f, 1});
        world_desc.camera.projection.m[2][2] = 0.0f;
        world_desc.camera.projection.m[2][3] = 0.5f;
        world_desc.camera.projection.m[3][2] = -1.0f;
        world_desc.camera.projection.m[3][3] = 0.0f;
        const sl_view_desc hud_desc = view(SL_VIEW_2D | SL_VIEW_CLEAR_DEPTH);
        const sl_view w = sl_frame_view(frame, &world_desc);
        const sl_view h = sl_frame_view(frame, &hud_desc);
        draw(frame, w, {world, opaque, {1, 0, 0, 1}});
        if (with_hud) {
            draw(frame, h, {hud, opaque, {0, 1, 0, 1}});
            draw(frame, h, {cover, blended, {1, 1, 1, 0.5f}});
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return sl_render_frame_hash();
    };

    const uint64_t shown_hash = present_scene(true);
    const Target shown;
    const uint64_t without_hash = present_scene(false);
    const Target without;
    CHECK(shown.bytes() != without.bytes());
    CHECK(shown_hash != without_hash);

    sl_render_set_hidden_classes(1u << SL_DRAW_CLASS_HUD);
    CHECK_EQ(present_scene(true), shown_hash);
    const Target hidden;
    CHECK(hidden.bytes() == without.bytes());
    CHECK_PIXEL(hidden, 16, 48, 255, 0, 0, 255); // the world's quad, alone
    CHECK_PIXEL(hidden, 56, 8, 0, 0, 128, 255);  // the world view's clear

    // Shown again from the next frame.
    sl_render_set_hidden_classes(0);
    CHECK_EQ(present_scene(true), shown_hash);
    const Target again;
    CHECK(again.bytes() == shown.bytes());
}

TEST_CASE("gpu render: on a wider display each view takes its anchor's place, at its size") {
    Library lib;
    const auto present_anchored = [] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc views[] = {anchored(SL_ANCHOR_CENTER, {}, {1, 0, 0, 1}),
                                      anchored(SL_ANCHOR_LEFT, {0, 0, 16, 16, 0, 1}, {0, 1, 0, 1}),
                                      anchored(SL_ANCHOR_RIGHT, {48, 48, 16, 16, 0, 1}, {0, 0, 1, 1})};
        for (const sl_view_desc& v : views)
            sl_frame_view(frame, &v);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return sl_render_frame_hash();
    };
    const uint64_t hash = present_anchored();
    {
        // As wide as the logical size, every anchor is the same place.
        const Target t;
        CHECK_EQ(t.width(), size);
        CHECK_PIXEL(t, 8, 8, 0, 255, 0, 255);
        CHECK_PIXEL(t, 32, 32, 255, 0, 0, 255);
        CHECK_PIXEL(t, 56, 56, 0, 0, 255, 255);
    }

    // 2 : 1 at 64 x 64 is 64 more columns, 32 on each side, from the next present.
    CHECK_EQ(sl_render_set_aspect(2, 1), SL_OK);
    uint32_t w = 0, h = 0;
    REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
    CHECK_EQ(w, size);
    CHECK_EQ(present_anchored(), hash);
    const Target t;
    CHECK_EQ(t.width(), 2 * size);
    CHECK_PIXEL(t, 8, 8, 0, 255, 0, 255); // left, at the left edge
    CHECK_PIXEL(t, 20, 8, 0, 0, 0, 255);  // past it: the display's own black
    CHECK_PIXEL(t, 31, 32, 0, 0, 0, 255); // the centered view's columns are 32 to 95
    CHECK_PIXEL(t, 32, 32, 255, 0, 0, 255);
    CHECK_PIXEL(t, 95, 32, 255, 0, 0, 255);
    CHECK_PIXEL(t, 96, 32, 0, 0, 0, 255);
    CHECK_PIXEL(t, 120, 56, 0, 0, 255, 255); // right, at the right edge
    CHECK_PIXEL(t, 108, 56, 0, 0, 0, 255);
}

TEST_CASE("gpu render: a stretched view widens, and its draws keep their shapes where their anchors put them") {
    Library lib;
    CHECK_EQ(sl_render_set_aspect(2, 1), SL_OK);
    const sl_material opaque = material();
    // A band of rows each: the left quarter of the logical width, centered and then left; the right quarter, right;
    // the left quarter again, stretched.
    const struct {
        sl_anchor anchor;
        sl_mesh mesh;
        sl_vec4 color;
    } bands[] = {{SL_ANCHOR_CENTER, quad(-1.0f, 0.5f, -0.5f, 1.0f, 0.5f), {1, 0, 0, 1}},
                 {SL_ANCHOR_LEFT, quad(-1.0f, 0.0f, -0.5f, 0.5f, 0.5f), {0, 1, 0, 1}},
                 {SL_ANCHOR_RIGHT, quad(0.5f, -0.5f, 1.0f, 0.0f, 0.5f), {0, 0, 1, 1}},
                 {SL_ANCHOR_STRETCH, quad(-1.0f, -1.0f, -0.5f, -0.5f, 0.5f), {1, 1, 1, 1}}};
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc stretched = anchored(SL_ANCHOR_STRETCH, {}, {0.5f, 0.5f, 0.5f, 1});
    const sl_view v = sl_frame_view(frame, &stretched);
    for (const auto& band : bands) {
        sl_draw_desc d{};
        d.mesh = band.mesh;
        d.material = opaque;
        d.color = band.color;
        d.anchor = band.anchor;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
    }
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

    const Target t;
    REQUIRE_EQ(t.width(), 2 * size);
    const Rgba gray{128, 128, 128, 255};
    CHECK(near(t.at(0, 8), gray)); // the clear covers the whole display
    CHECK(near(t.at(127, 8), gray));
    CHECK_PIXEL(t, 31, 8, 128, 128, 128, 255); // centered: logical columns 0 to 15 at 32 to 47
    CHECK_PIXEL(t, 32, 8, 255, 0, 0, 255);
    CHECK_PIXEL(t, 47, 8, 255, 0, 0, 255);
    CHECK_PIXEL(t, 48, 8, 128, 128, 128, 255);
    CHECK_PIXEL(t, 0, 24, 0, 255, 0, 255); // left: at 0 to 15
    CHECK_PIXEL(t, 15, 24, 0, 255, 0, 255);
    CHECK_PIXEL(t, 16, 24, 128, 128, 128, 255);
    CHECK_PIXEL(t, 111, 40, 128, 128, 128, 255); // right: logical 48 to 63 at 112 to 127
    CHECK_PIXEL(t, 112, 40, 0, 0, 255, 255);
    CHECK_PIXEL(t, 127, 40, 0, 0, 255, 255);
    CHECK_PIXEL(t, 0, 56, 255, 255, 255, 255); // stretched: twice as wide, 0 to 31
    CHECK_PIXEL(t, 31, 56, 255, 255, 255, 255);
    CHECK_PIXEL(t, 32, 56, 128, 128, 128, 255);
}

TEST_CASE("gpu render: order-independent draws, drawn as instances, look and move as when drawn in order") {
    // 120 overlapping quads, each at its own depth, in two colors: batches of 80 and 40, more than one push of
    // transforms holds. Every anchor in a stretched view. The first two draws' anchors are unknown, so each batch
    // begins with a draw that is skipped, and every seventeenth draw's too, in a third color whose whole batch is.
    // Two frames, the second presented halfway, so each quad moves.
    const auto run = [](uint32_t flags, std::vector<uint8_t>& pixels, std::vector<float>& motion) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS);
        REQUIRE_EQ(sl_render_set_aspect(2, 1), SL_OK);
        const sl_mesh cell = quad(0.0f, 0.0f, 0.3f, 0.3f, 0.0f);
        const sl_material opaque = material();
        for (uint32_t frame_index = 0; frame_index < 2; ++frame_index) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc stretched = anchored(SL_ANCHOR_STRETCH, {}, {0, 0, 0, 1});
            const sl_view v = sl_frame_view(frame, &stretched);
            for (uint32_t i = 0; i < 120; ++i) {
                const float step = 0.05f * static_cast<float>(frame_index);
                const Mat34 world = Mat34::from_translation(Vec3{-1.0f + 0.2f * static_cast<float>(i % 10) + step,
                                                                 -1.0f + 0.16f * static_cast<float>(i / 10) - step,
                                                                 0.1f + 0.007f * static_cast<float>(i)});
                const sl_xform x = sl_xform_set(frame, SL_ID(1, i), &world, 0);
                sl_draw_desc d{};
                d.mesh = cell;
                d.material = opaque;
                d.xforms = &x;
                d.xform_count = 1;
                const bool skipped = i % 17 == 16;
                d.color = skipped ? sl_vec4{0, 0, 1, 1} : i % 3 == 0 ? sl_vec4{1, 0, 0, 1} : sl_vec4{0, 1, 0, 1};
                d.flags = flags;
                const uint32_t anchor = skipped || i < 2 ? 9u : i % 4;
                std::memcpy(&d.anchor, &anchor, sizeof anchor);
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(frame_index ? 0.5f : 1.0f), SL_OK);
        }
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        REQUIRE_EQ(w, 2 * size);
        pixels.resize(size_t{w} * h * 4);
        motion.resize(size_t{w} * h * 2);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
    };
    std::vector<uint8_t> in_order, batched;
    std::vector<float> in_order_motion, batched_motion;
    run(0, in_order, in_order_motion);
    run(SL_DRAW_ORDER_INDEPENDENT, batched, batched_motion);
    CHECK(in_order == batched);
    CHECK(in_order_motion == batched_motion);
    // Both colors are drawn, and they move; the third is not.
    size_t red = 0, green = 0, blue = 0, moving = 0;
    for (size_t p = 0; p < in_order.size(); p += 4) {
        red += in_order[p] == 255 && in_order[p + 1] == 0;
        green += in_order[p] == 0 && in_order[p + 1] == 255;
        blue += in_order[p + 2] != 0;
    }
    for (size_t m = 0; m < in_order_motion.size(); m += 2)
        moving += in_order_motion[m] != 0.0f;
    CHECK(red > 100);
    CHECK(green > 100);
    CHECK_EQ(blue, 0u);
    CHECK(moving > 200);
}

namespace {

// A vertex of a mesh with joints (SL_VERTEX_JOINTS): its position and its joints, of which x names its transform.
struct SkinVertex {
    float x, y, z;
    uint8_t joints[4];
};

// quad()'s rectangle, its vertices with `joints`, appended to `out`.
void skin_quad(std::vector<SkinVertex>& out, float x0, float y0, float x1, float y1, float z,
               std::array<uint8_t, 4> joints) {
    const float corners[6][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y0}, {x1, y1}, {x0, y1}};
    for (const auto& c : corners)
        out.push_back({c[0], c[1], z, {joints[0], joints[1], joints[2], joints[3]}});
}

sl_mesh skin_mesh(const std::vector<SkinVertex>& vertices) {
    static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                     {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12}};
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(SkinVertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.vertices = vertices.data();
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// The main target's every pixel, at whatever size it has.
std::vector<uint8_t> target_pixels() {
    uint32_t w = 0, h = 0;
    REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
    std::vector<uint8_t> data(size_t{w} * h * 4);
    REQUIRE_EQ(sl_render_read_pixels(data.data(), data.size(), 0), SL_OK);
    return data;
}

// A combiner of one stage, of identity swap tables, whose konst inputs read K0.
sl_combiner_desc one_stage() {
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].konst_color = SL_KCSEL_K0;
    combiner.stages[0].konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    return combiner;
}

} // namespace

TEST_CASE("gpu render: with smooth motion on, a frame mesh a draw marks as 2D blends its vertex colors too") {
    // A full-target frame mesh, red at one tick and blue at the next, drawn by the raster color through a combiner:
    // halfway between the ticks, purple where the draw marks it SL_DRAW_SMOOTH_2D and smooth motion is on; blue,
    // the current frame's, where either is off, or for a draw without a combiner, whose shader blends positions
    // alone.
    struct Vertex {
        float x, y, z;
        uint8_t rgba[4];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 12}};
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_VERTEX, 0, SL_DIFFUSE_NONE, SL_ATTENUATION_NONE};
    combiner.lighting[2] = combiner.lighting[0];
    // The middle pixel halfway from red to blue, or blue.
    const auto shown = [&](bool smooth, uint32_t flags, bool by_combiner) {
        Library lib;
        REQUIRE_EQ(sl_render_set_smooth_motion(smooth ? 1 : 0), SL_OK);
        sl_material_desc md{};
        md.combiner = by_combiner ? &combiner : nullptr;
        const sl_material m = sl_material_create(&md);
        REQUIRE(m.id != 0);
        const auto submit = [&](uint8_t red, uint8_t blue) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            std::vector<Vertex> vertices;
            for (const auto& c : {std::array<float, 2>{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}})
                vertices.push_back({c[0], c[1], 0.5f, {red, 0, blue, 255}});
            sl_mesh_desc desc{};
            desc.vertex_count = static_cast<uint32_t>(vertices.size());
            desc.vertex_stride = sizeof(Vertex);
            desc.attributes = attributes;
            desc.attribute_count = 2;
            desc.vertices = vertices.data();
            sl_draw_desc d{};
            d.mesh = sl_frame_mesh(frame, 7, &desc);
            REQUIRE(d.mesh.id != 0);
            d.material = m;
            d.color = {1, 1, 1, 1};
            d.flags = flags;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        submit(255, 0);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        submit(0, 255);
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        const Rgba half = Pixels().at(32, 32);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_PIXEL(Pixels(), 32, 32, 0, 0, 255, 255);
        sl_render_stats st;
        sl_render_get_stats(&st);
        CHECK_EQ(st.problems, 0u);
        return half;
    };
    CHECK(near(shown(true, SL_DRAW_SMOOTH_2D, true), {128, 0, 128, 255}, 2));
    CHECK(near(shown(false, SL_DRAW_SMOOTH_2D, true), {0, 0, 255, 255}));
    CHECK(near(shown(true, 0, true), {0, 0, 255, 255}));
    CHECK(near(shown(true, SL_DRAW_SMOOTH_2D, false), {0, 0, 255, 255}));
}

TEST_CASE("gpu render: with smooth motion on, a 2D frame mesh paired by place blends its texture coordinates") {
    // A full-target frame mesh that shows a texture red on its left half and blue on its right, nearest: at one tick
    // the left half across the whole target, at the next the whole texture, as a window that opens shows more of its
    // picture. Its id changes with its coordinates, as a kit's does; marked SL_DRAW_SMOOTH_2D it pairs by place.
    // Halfway, its coordinates run from 0 to 0.75 across, so pixel 38 (0.6 across) is still red where they blend;
    // blue, the current frame's, where smooth motion is off or the draw is not marked. Pixels 8 and 56 are red and
    // blue either way.
    struct Vertex {
        float x, y, z;
        uint8_t rgba[4];
        float s, t;
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 12},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 16}};
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = 0;
    s.texcoord = 0;
    s.channel = SL_COLOR_ZERO;
    const auto shown = [&](bool smooth, uint32_t flags) {
        Library lib;
        REQUIRE_EQ(sl_render_set_smooth_motion(smooth ? 1 : 0), SL_OK);
        std::vector<uint8_t> texels;
        for (int y = 0; y < 4; ++y)
            for (int x = 0; x < 4; ++x)
                texels.insert(texels.end(),
                              {static_cast<uint8_t>(x < 2 ? 255 : 0), 0, static_cast<uint8_t>(x < 2 ? 0 : 255), 255});
        sl_texture_desc texture_desc{};
        texture_desc.width = texture_desc.height = 4;
        texture_desc.format = SL_TEXTURE_RGBA8;
        texture_desc.data = texels.data();
        sl_texture_binding halves{};
        halves.texture = sl_texture_create(&texture_desc);
        REQUIRE(halves.texture.id != 0);
        halves.sampler.wrap_u = halves.sampler.wrap_v = SL_WRAP_CLAMP;
        halves.sampler.min_filter = halves.sampler.mag_filter = halves.sampler.mip_filter = SL_FILTER_NEAREST;
        sl_material_desc md{};
        md.combiner = &combiner;
        const sl_material m = sl_material_create(&md);
        REQUIRE(m.id != 0);
        const auto submit = [&](uint64_t id, float right) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            std::vector<Vertex> vertices;
            for (const auto& c : {std::array<float, 2>{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}})
                vertices.push_back(
                    {c[0], c[1], 0.5f, {255, 255, 255, 255}, c[0] > 0 ? right : 0.0f, c[1] > 0 ? 0.0f : 1.0f});
            sl_mesh_desc desc{};
            desc.vertex_count = static_cast<uint32_t>(vertices.size());
            desc.vertex_stride = sizeof(Vertex);
            desc.attributes = attributes;
            desc.attribute_count = 3;
            desc.vertices = vertices.data();
            sl_draw_desc d{};
            d.mesh = sl_frame_mesh(frame, id, &desc);
            REQUIRE(d.mesh.id != 0);
            d.material = m;
            d.color = {1, 1, 1, 1};
            d.textures = &halves;
            d.texture_count = 1;
            d.flags = flags;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        submit(7, 0.5f);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        submit(8, 1.0f);
        REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
        const Pixels half;
        CHECK_PIXEL(half, 8, 32, 255, 0, 0, 255);
        CHECK_PIXEL(half, 56, 32, 0, 0, 255, 255);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_PIXEL(Pixels(), 38, 32, 0, 0, 255, 255);
        sl_render_stats st;
        sl_render_get_stats(&st);
        CHECK_EQ(st.problems, 0u);
        return half.at(38, 32);
    };
    CHECK(near(shown(true, SL_DRAW_SMOOTH_2D), {255, 0, 0, 255}));
    CHECK(near(shown(false, SL_DRAW_SMOOTH_2D), {0, 0, 255, 255}));
    CHECK(near(shown(true, 0), {0, 0, 255, 255}));
}

TEST_CASE("gpu render: a mesh with joints draws each vertex by its joint's transform, as rigid draws by each, at "
          "alpha and with motion vectors") {
    // A square by joint 0 and a wider quad by joint 1, as one mesh with joints and as two rigid meshes drawn by the
    // same transforms, over two ticks: the square goes from -0.5, 0 to 0, 0, the wide quad from 0.5, 0.5 to 0.5,
    // -0.5. Each vertex's joints y to w name the other joint, which nothing reads. Every edge, at each tick and
    // halfway, is on a pixel's edge, between pixel centers.
    struct Shown {
        std::vector<uint8_t> pixels;
        std::vector<float> motion;
    };
    const auto run = [](bool skinned) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS);
        const sl_material opaque = material();
        std::vector<SkinVertex> vertices;
        skin_quad(vertices, -0.125f, -0.125f, 0.125f, 0.125f, 0.5f, {0, 1, 1, 1});
        skin_quad(vertices, -0.25f, -0.125f, 0.25f, 0.125f, 0.5f, {1, 0, 0, 0});
        const sl_mesh both = skinned ? skin_mesh(vertices) : sl_mesh{0};
        const sl_mesh square = skinned ? sl_mesh{0} : quad(-0.125f, -0.125f, 0.125f, 0.125f, 0.5f);
        const sl_mesh wide = skinned ? sl_mesh{0} : quad(-0.25f, -0.125f, 0.25f, 0.125f, 0.5f);
        const auto submit = [&](float square_x, float wide_y) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const Mat34 square_world = Mat34::from_translation(Vec3{square_x, 0.0f, 0.0f}),
                        wide_world = Mat34::from_translation(Vec3{0.5f, wide_y, 0.0f});
            const sl_xform joints[2] = {sl_xform_set(frame, 7, &square_world, 0),
                                        sl_xform_set(frame, 8, &wide_world, 0)};
            if (skinned) {
                sl_draw_desc d{};
                d.mesh = both;
                d.material = opaque;
                d.color = {1, 1, 1, 1};
                d.xforms = joints;
                d.xform_count = 2;
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            } else {
                draw(frame, v, {square, opaque, {1, 1, 1, 1}, joints[0]});
                draw(frame, v, {wide, opaque, {1, 1, 1, 1}, joints[1]});
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        submit(-0.5f, 0.5f);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        submit(0.0f, -0.5f);
        std::vector<Shown> shown;
        for (const float alpha : {0.0f, 0.5f, 1.0f}) {
            REQUIRE_EQ(sl_render_present(alpha), SL_OK);
            Shown s{std::vector<uint8_t>(size_t{size} * size * 4), std::vector<float>(size_t{size} * size * 2)};
            REQUIRE_EQ(sl_render_read_pixels(s.pixels.data(), s.pixels.size(), 0), SL_OK);
            REQUIRE_EQ(sl_render_read_motion(s.motion.data(), s.motion.size() * sizeof(float), 0), SL_OK);
            shown.push_back(std::move(s));
        }
        return shown;
    };
    const std::vector<Shown> rigid = run(false), skinned = run(true);
    REQUIRE_EQ(rigid.size(), 3u);
    REQUIRE_EQ(skinned.size(), 3u);
    for (size_t p = 0; p < 3; ++p) {
        CHECK(skinned[p].pixels == rigid[p].pixels);
        CHECK(skinned[p].motion == rigid[p].motion);
    }

    // Where the quads are, by hand: x -0.5 is pixel 16, -0.25 pixel 24, 0 pixel 32 and 0.5 pixel 48; y 0.5 is row
    // 16, 0 row 32 and -0.5 row 48. Motion is the last present's place less this one's, in pixels.
    const auto lit = [&](size_t p, uint32_t x, uint32_t y) {
        return skinned[p].pixels[(size_t{y} * size + x) * 4] == 255;
    };
    const auto moved = [&](size_t p, uint32_t x, uint32_t y, float mx, float my) {
        const float* m = &skinned[p].motion[(size_t{y} * size + x) * 2];
        return std::fabs(m[0] - mx) < 0.05f && std::fabs(m[1] - my) < 0.05f;
    };
    // At alpha 0, the places of the frame before, which the last present showed.
    CHECK(lit(0, 16, 32) && lit(0, 48, 16) && !lit(0, 32, 32));
    CHECK(moved(0, 16, 32, 0.0f, 0.0f) && moved(0, 48, 16, 0.0f, 0.0f));
    // Halfway, the square at 24, 32, its edges at 20 and 28, from 16, 32; the wide quad at 48, 32 from 48, 16.
    CHECK(lit(1, 20, 32) && lit(1, 27, 32) && !lit(1, 19, 32) && !lit(1, 28, 32));
    CHECK(lit(1, 48, 32) && !lit(1, 48, 16));
    CHECK(moved(1, 24, 32, -8.0f, 0.0f) && moved(1, 48, 32, 0.0f, -16.0f));
    // At alpha 1, the square at 32, 32 from 24, 32; the wide quad at 48, 48 from 48, 32.
    CHECK(lit(2, 32, 32) && lit(2, 48, 48) && !lit(2, 24, 32));
    CHECK(moved(2, 32, 32, -8.0f, 0.0f) && moved(2, 48, 48, 0.0f, -16.0f));
}

namespace {

// A vertex of a mesh with weights (SL_VERTEX_WEIGHTS): its position, its joints and their weights.
struct WeightVertex {
    float x, y, z;
    uint8_t joints[4];
    float weights[4];
};

// A mesh of `vertices` by their first `attributes` attributes: 1, their positions alone; 2, with their joints; 3,
// with their weights too. Drawn by `indices` where there are any.
sl_mesh weight_mesh(const std::vector<WeightVertex>& vertices, uint32_t attributes,
                    const std::vector<uint16_t>& indices = {}) {
    static const sl_vertex_attribute all[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12},
                                              {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, 16}};
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(WeightVertex);
    desc.attributes = all;
    desc.attribute_count = attributes;
    desc.vertices = vertices.data();
    if (!indices.empty()) {
        desc.index_format = SL_INDEX_U16;
        desc.index_count = static_cast<uint32_t>(indices.size());
        desc.indices = indices.data();
    }
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A combiner of one stage whose color is K0, its alpha K0's.
sl_material konst_material() {
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR_ZERO;
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material m = sl_material_create(&md);
    REQUIRE(m.id != 0);
    return m;
}

// Turns on specialized shaders, each made before the submit that asks for it returns.
void specialize() {
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
}

// Every draw so far was drawn by a specialized pipeline.
void check_all_specialized() {
    sl_render_stats stats{};
    sl_render_get_stats(&stats);
    CHECK(stats.draws > 0);
    CHECK_EQ(stats.draws_specialized, stats.draws);
    CHECK_EQ(stats.draws_unspecialized, 0u);
}

} // namespace

TEST_CASE("gpu render: a mesh with weights draws each vertex by its joints' transforms blended, as a rigid draw by "
          "the blended transform, at alpha and with motion vectors, plain, by a combiner and specialized") {
    // Two squares 0.125 a side: A drawn by indices, its joints 0 and 1 at weights 0.5 and 0.5, and B without, its
    // joints 1 and 0 at 1.5 and -0.5. Each vertex's joints z and w are 200 and 9, at weight 0, which nothing reads:
    // the draw has two transforms. Over two ticks joint 0 goes from -0.25, 0 to 0, 0 and joint 1 from 0.5, 0.5 to
    // 0.5, -0.5, so A goes from 0.125, 0.25 to 0.25, -0.25 and B from 0.875, 0.75 to 0.75, -0.75: as rigid squares
    // drawn by those moves, at each tick and halfway. Every sum is exact and every edge is on a pixel's edge. Ahead
    // of A the pool holds a mesh of the same stride without weights and one with, and ahead of B one without, so each
    // square's weights begin at an entry other than its first vertex's, by a different amount for each.
    enum Kind { plain, combiner, specialized };
    struct Shown {
        std::vector<uint8_t> pixels;
        std::vector<float> motion;
    };
    const auto run = [](Kind kind, bool weighted) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS);
        if (kind == specialized)
            specialize();
        const sl_material m = kind == plain ? material() : konst_material();
        sl_combiner_params params{};
        params.konst[0][0] = 200;
        params.konst[0][1] = 100;
        params.konst[0][2] = 50;
        params.konst[0][3] = 255;
        constexpr float h = 0.0625f;
        std::vector<WeightVertex> a, b;
        for (const auto& c : {std::array<float, 2>{-h, -h}, {h, -h}, {h, h}, {-h, h}})
            a.push_back({c[0], c[1], 0.5f, {0, 1, 200, 9}, {0.5f, 0.5f, 0.0f, 0.0f}});
        for (const auto& c : {std::array<float, 2>{-h, -h}, {h, -h}, {h, h}, {-h, -h}, {h, h}, {-h, h}})
            b.push_back({c[0], c[1], 0.5f, {1, 0, 9, 200}, {1.5f, -0.5f, 0.0f, 0.0f}});
        const std::vector<uint16_t> a_indices = {0, 1, 2, 0, 2, 3};
        sl_mesh mesh_a{}, mesh_b{};
        if (weighted) {
            const std::vector<WeightVertex> pad(6, a[0]);
            weight_mesh(pad, 2);
            weight_mesh(std::vector<WeightVertex>(pad.begin(), pad.begin() + 3), 3);
            mesh_a = weight_mesh(a, 3, a_indices);
            weight_mesh(std::vector<WeightVertex>(pad.begin(), pad.begin() + 3), 2);
            mesh_b = weight_mesh(b, 3);
        } else {
            mesh_a = weight_mesh(a, 1, a_indices);
            mesh_b = weight_mesh(b, 1);
        }
        const auto submit = [&](bool second) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const Mat34 joint0 = Mat34::from_translation(Vec3{second ? 0.0f : -0.25f, 0.0f, 0.0f}),
                        joint1 = Mat34::from_translation(Vec3{0.5f, second ? -0.5f : 0.5f, 0.0f}),
                        blend_a =
                            Mat34::from_translation(second ? Vec3{0.25f, -0.25f, 0.0f} : Vec3{0.125f, 0.25f, 0.0f}),
                        blend_b =
                            Mat34::from_translation(second ? Vec3{0.75f, -0.75f, 0.0f} : Vec3{0.875f, 0.75f, 0.0f});
            sl_draw_desc d{};
            d.material = m;
            d.color = {1, 1, 1, 1};
            d.combiner_params = kind == plain ? nullptr : &params;
            if (weighted) {
                const sl_xform joints[2] = {sl_xform_set(frame, 7, &joint0, 0), sl_xform_set(frame, 8, &joint1, 0)};
                d.xforms = joints;
                d.xform_count = 2;
                for (const sl_mesh mesh : {mesh_a, mesh_b}) {
                    d.mesh = mesh;
                    REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
                }
            } else {
                const sl_xform blends[2] = {sl_xform_set(frame, 9, &blend_a, 0), sl_xform_set(frame, 10, &blend_b, 0)};
                d.xform_count = 1;
                for (uint32_t i = 0; i < 2; ++i) {
                    d.mesh = i ? mesh_b : mesh_a;
                    d.xforms = &blends[i];
                    REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
                }
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        submit(false);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        submit(true);
        std::vector<Shown> shown;
        for (const float alpha : {0.0f, 0.5f, 1.0f}) {
            REQUIRE_EQ(sl_render_present(alpha), SL_OK);
            Shown s{std::vector<uint8_t>(size_t{size} * size * 4), std::vector<float>(size_t{size} * size * 2)};
            REQUIRE_EQ(sl_render_read_pixels(s.pixels.data(), s.pixels.size(), 0), SL_OK);
            REQUIRE_EQ(sl_render_read_motion(s.motion.data(), s.motion.size() * sizeof(float), 0), SL_OK);
            shown.push_back(std::move(s));
        }
        if (kind == specialized)
            check_all_specialized();
        return shown;
    };
    for (const Kind kind : {plain, combiner, specialized}) {
        const std::vector<Shown> rigid = run(kind, false), weighted = run(kind, true);
        REQUIRE_EQ(rigid.size(), 3u);
        REQUIRE_EQ(weighted.size(), 3u);
        for (size_t p = 0; p < 3; ++p) {
            CHECK(weighted[p].pixels == rigid[p].pixels);
            CHECK(weighted[p].motion == rigid[p].motion);
        }

        // By hand: x is pixel 32 + 32x, y row 32 - 32y, and each square 4 pixels a side. Motion is the last present's
        // place less this one's, in pixels.
        const auto lit = [&](size_t p, uint32_t x, uint32_t y) {
            return weighted[p].pixels[(size_t{y} * size + x) * 4] == (kind == plain ? 255 : 200);
        };
        const auto moved = [&](size_t p, uint32_t x, uint32_t y, float mx, float my) {
            const float* at = &weighted[p].motion[(size_t{y} * size + x) * 2];
            return std::fabs(at[0] - mx) < 0.05f && std::fabs(at[1] - my) < 0.05f;
        };
        // At alpha 0, the first tick's places, which the last present showed: A at 36, 24 and B at 60, 8.
        CHECK((lit(0, 36, 24) && lit(0, 60, 8) && !lit(0, 40, 40) && !lit(0, 56, 56)));
        CHECK((moved(0, 36, 24, 0.0f, 0.0f) && moved(0, 60, 8, 0.0f, 0.0f)));
        // Halfway, A at 38, 32, its edges at 36 and 40, and B at 58, 32.
        CHECK((lit(1, 36, 32) && lit(1, 39, 32) && !lit(1, 35, 32) && !lit(1, 40, 32) && lit(1, 58, 32)));
        CHECK((moved(1, 38, 32, -2.0f, -8.0f) && moved(1, 58, 32, 2.0f, -24.0f)));
        // At alpha 1, A at 40, 40 and B at 56, 56.
        CHECK((lit(2, 40, 40) && lit(2, 56, 56) && !lit(2, 38, 32) && !lit(2, 58, 32)));
        CHECK((moved(2, 40, 40, -2.0f, -8.0f) && moved(2, 56, 56, 2.0f, -24.0f)));
    }
}

TEST_CASE("gpu render: a mesh's morph targets draw at each draw's weights as its vertices moved on the CPU, rigid and "
          "by weights, frame after frame") {
    // A square 0.125 a side about the origin, drawn by indices, with two targets: target 0 moves every vertex by
    // (0.25, 0, 0) and target 1 its top two by (0, 0.25, 0). And the same square by joints 0 and 1 at weights 0.5 and
    // 0.5, whose one target moves every vertex by (0, -0.25, 0). Each frame draws the rigid square four times, twice
    // at the same weights and once without, and the weighted one once; the reference draws meshes of the vertices so
    // moved, made on the CPU. Every sum is exact and every edge is on a pixel's edge.
    constexpr float h = 0.0625f;
    const std::vector<uint16_t> indices = {0, 1, 2, 0, 2, 3};
    std::vector<WeightVertex> square;
    for (const auto& c : {std::array<float, 2>{-h, -h}, {h, -h}, {h, h}, {-h, h}})
        square.push_back({c[0], c[1], 0.5f, {0, 1, 0, 0}, {0.5f, 0.5f, 0.0f, 0.0f}});
    const float rigid_deltas[2 * 4 * 3] = {0.25f, 0, 0, 0.25f, 0, 0, 0.25f, 0,     0, 0.25f, 0,     0,
                                           0,     0, 0, 0,     0, 0, 0,     0.25f, 0, 0,     0.25f, 0};
    const float weighted_deltas[4 * 3] = {0, -0.25f, 0, 0, -0.25f, 0, 0, -0.25f, 0, 0, -0.25f, 0};
    // Per frame, the rigid square's two sets of weights and the weighted square's weight.
    struct Weights {
        float rigid[2][2];
        float weighted;
    };
    const Weights frames[2] = {{{{1.0f, 0.0f}, {0.5f, 1.0f}}, 1.0f}, {{{0.0f, 1.0f}, {1.0f, 1.0f}}, 0.5f}};
    const auto make = [&](const std::vector<WeightVertex>& v, uint32_t attributes, const float* deltas,
                          uint32_t targets) {
        static const sl_vertex_attribute all[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12},
                                                  {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, 16}};
        sl_mesh_desc desc{};
        desc.vertex_count = static_cast<uint32_t>(v.size());
        desc.vertex_stride = sizeof(WeightVertex);
        desc.attributes = all;
        desc.attribute_count = attributes;
        desc.vertices = v.data();
        desc.index_format = SL_INDEX_U16;
        desc.index_count = static_cast<uint32_t>(indices.size());
        desc.indices = indices.data();
        desc.morph_positions = deltas;
        desc.morph_target_count = targets;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    // The square's vertices moved by `deltas` of `targets` targets at `weights`.
    const auto moved = [&](const float* deltas, uint32_t targets, const float* weights) {
        std::vector<WeightVertex> v = square;
        for (uint32_t t = 0; t < targets; ++t)
            for (size_t i = 0; i < v.size(); ++i) {
                const float* d = deltas + (t * v.size() + i) * 3;
                v[i].x += weights[t] * d[0];
                v[i].y += weights[t] * d[1];
                v[i].z += weights[t] * d[2];
            }
        return v;
    };
    const auto run = [&](bool morphed) {
        Library lib;
        REQUIRE((sl_render_get_features() & SL_RENDER_FEATURE_MORPH) != 0);
        const sl_material m = material();
        const sl_mesh rigid = make(square, 1, rigid_deltas, 2), weighted = make(square, 3, weighted_deltas, 1);
        std::vector<std::vector<uint8_t>> shown;
        for (const Weights& w : frames) {
            sl_mesh made[3] = {rigid, rigid, weighted};
            if (!morphed) {
                made[0] = make(moved(rigid_deltas, 2, w.rigid[0]), 1, nullptr, 0);
                made[1] = make(moved(rigid_deltas, 2, w.rigid[1]), 1, nullptr, 0);
                made[2] = make(moved(weighted_deltas, 1, &w.weighted), 3, nullptr, 0);
            }
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            sl_draw_desc d{};
            d.material = m;
            d.color = {1, 1, 1, 1};
            d.xform_count = 1;
            const auto at = [&](float x, float y) {
                const Mat34 place = Mat34::from_translation(Vec3{x, y, 0.0f});
                return sl_xform_set(frame, 0, &place, 0);
            };
            // At (-0.5, 0.5) and (-0.5, -0.5) the first weights, at (0, 0.5) the second, and at (0, -0.5) none.
            const struct {
                float x, y;
                uint32_t mesh;
                const float* weights;
            } rigid_draws[4] = {{-0.5f, 0.5f, 0, w.rigid[0]},
                                {0.0f, 0.5f, 1, w.rigid[1]},
                                {-0.5f, -0.5f, 0, w.rigid[0]},
                                {0.0f, -0.5f, 3, nullptr}};
            for (const auto& r : rigid_draws) {
                const sl_xform x = at(r.x, r.y);
                d.xforms = &x;
                d.mesh = r.mesh == 3 ? rigid : made[r.mesh];
                d.morph_weights = morphed ? r.weights : nullptr;
                d.morph_weight_count = morphed && r.weights ? 2 : 0;
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            // The weighted square by joints at (0.25, 0) and (0.75, 0): at (0.5, 0).
            const sl_xform joints[2] = {at(0.25f, 0.0f), at(0.75f, 0.0f)};
            d.xforms = joints;
            d.xform_count = 2;
            d.mesh = made[2];
            d.morph_weights = morphed ? &w.weighted : nullptr;
            d.morph_weight_count = morphed ? 1 : 0;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            std::vector<uint8_t> pixels(size_t{size} * size * 4);
            REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
            shown.push_back(std::move(pixels));
            if (!morphed)
                for (const sl_mesh mesh : made)
                    sl_mesh_release(mesh);
        }
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.problems, 0u);
        return shown;
    };
    const std::vector<std::vector<uint8_t>> morphed = run(true), reference = run(false);
    REQUIRE_EQ(morphed.size(), 2u);
    REQUIRE_EQ(reference.size(), 2u);
    for (size_t f = 0; f < 2; ++f)
        CHECK(morphed[f] == reference[f]);
    // By hand, x at pixel 32 + 32x and y at row 32 - 32y: in the first frame the square at (-0.5, 0.5) moved right
    // by 0.25, from pixels 14 to 17 to pixels 22 to 25, and the weighted one at (0.5, 0) down by 0.25, from rows 30
    // to 33 to rows 38 to 41.
    const auto lit = [&](uint32_t x, uint32_t y) { return morphed[0][(size_t{y} * size + x) * 4] == 255; };
    CHECK((lit(22, 16) && lit(25, 16) && !lit(21, 16) && !lit(26, 16) && !lit(15, 16)));
    CHECK((lit(48, 38) && lit(48, 41) && !lit(48, 33) && !lit(48, 42)));
}

TEST_CASE("gpu render: a lit mesh with weights is lit as a rigid mesh of its vertices and normals blended on the CPU, "
          "general and specialized") {
    // A square 0.5 a side around the origin, its normals 0, -0.5, 0.75, between joint 0, a quarter turn about z, and
    // joint 1, a move of 0.25 along x, both moved to depth 0.5. Corner i takes the joints at 1 - i / 4 and i / 4, so
    // the square becomes a skewed quad whose normals turn across it. Their normal matrices are their 3x3s. The rigid
    // mesh has the blend's results, worked on the CPU in the shaders' order, drawn by an identity transform; every
    // product and sum is exact, so both frames are the same. Lit by the light of the cases above.
    struct Vertex {
        float position[3];
        float normal[3];
        uint8_t joints[4];
        float weights[4];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                              {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 24},
                                              {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, 28}};
    const sl_mat34 joint0 = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 joint1 = {{{1, 0, 0, 0.25f}, {0, 1, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    const float corners[4][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f}, {-0.25f, 0.25f}};
    Vertex weighted[4], blended[4];
    for (uint32_t i = 0; i < 4; ++i) {
        const float w = 0.25f * static_cast<float>(i);
        weighted[i] = {{corners[i][0], corners[i][1], 0.0f}, {0.0f, -0.5f, 0.75f}, {0, 1, 0, 0}, {1.0f - w, w, 0, 0}};
        // Σ w·(M·v), summed from 0 as mesh.hlsli's blend_point and blend_vector sum it.
        blended[i] = {{0, 0, 0}, {0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}};
        for (uint32_t j = 0; j < 2; ++j) {
            const sl_mat34& t = j ? joint1 : joint0;
            const float weight = weighted[i].weights[j];
            for (int row = 0; row < 3; ++row) {
                const float* p = weighted[i].position;
                const float* n = weighted[i].normal;
                const float point = t.m[row][0] * p[0] + t.m[row][1] * p[1] + t.m[row][2] * p[2] + t.m[row][3];
                const float vector = t.m[row][0] * n[0] + t.m[row][1] * n[1] + t.m[row][2] * n[2];
                blended[i].position[row] += point * weight;
                blended[i].normal[row] += vector * weight;
            }
        }
    }
    // The quad by hand: corner 1 at 0.3125, 0.125, between the turn's 0.25, 0.25 and the move's 0.5, -0.25.
    CHECK_EQ(blended[1].position[0], 0.3125f);
    CHECK_EQ(blended[1].position[1], 0.125f);
    CHECK_EQ(blended[1].position[2], 0.5f);
    CHECK_EQ(blended[1].normal[0], 0.375f);
    CHECK_EQ(blended[1].normal[1], -0.125f);
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const auto square = [&](const Vertex* vertices, uint32_t attribute_count) {
        sl_mesh_desc desc{};
        desc.vertex_count = 4;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = attribute_count;
        desc.vertices = vertices;
        desc.index_format = SL_INDEX_U16;
        desc.index_count = 6;
        desc.indices = indices;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 10;
        params.material[0][k] = 255;
    }

    for (const bool specialized : {false, true}) {
        std::vector<uint8_t> frames[2];
        for (const bool by_weights : {false, true}) {
            Library lib;
            if (specialized)
                specialize();
            sl_material_desc md{};
            md.combiner = &combiner;
            const sl_material lit = sl_material_create(&md);
            REQUIRE(lit.id != 0);
            const sl_mesh mesh = by_weights ? square(weighted, 4) : square(blended, 2);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const sl_xform joints[2] = {sl_xform_set(frame, 0, &joint0, 0), sl_xform_set(frame, 0, &joint1, 0)};
            const sl_xform still = sl_xform_set(frame, 0, &identity, 0);
            constexpr float far = 100000.0f;
            const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
            sl_light_desc ld{};
            ld.xform = sl_xform_set(frame, 0, &light_at, 0);
            ld.color[0] = 201;
            ld.color[1] = 101;
            ld.color[2] = 51;
            ld.color[3] = 255;
            const sl_light light = sl_frame_light(frame, &ld);
            REQUIRE(light.id != 0);
            sl_draw_desc d{};
            d.mesh = mesh;
            d.material = lit;
            d.color = {1, 1, 1, 1};
            d.xforms = by_weights ? joints : &still;
            d.xform_count = by_weights ? 2 : 1;
            d.combiner_params = &params;
            d.lights = &light;
            d.light_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            frames[by_weights] = target_pixels();
            if (specialized)
                check_all_specialized();
        }
        CHECK(frames[1] == frames[0]);
        // Lit inside the quad, black past its corners 0.3125 and -0.0625 across: pixels 42 and 30.
        const auto at = [&](uint32_t x, uint32_t y) { return frames[1][(size_t{y} * size + x) * 4]; };
        CHECK(at(37, 30) > 100);
        CHECK(at(36, 34) > 100);
        CHECK_EQ(at(28, 30), 0);
        CHECK_EQ(at(44, 30), 0);
    }
}

namespace {

// A mesh of positions alone whose vertices are the sums of terms (sl_mesh_desc::terms), vertex v's terms[v]; its
// own positions all (100, 100, 100), which no draw reads. Drawn by `indices` where there are any.
sl_mesh term_mesh(const std::vector<std::vector<sl_mesh_term>>& terms, const std::vector<uint16_t>& indices = {}) {
    static const sl_vertex_attribute position = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    const std::vector<float> positions(terms.size() * 3, 100.0f);
    std::vector<uint32_t> starts(1, 0);
    std::vector<sl_mesh_term> all;
    for (const std::vector<sl_mesh_term>& vertex : terms) {
        all.insert(all.end(), vertex.begin(), vertex.end());
        starts.push_back(static_cast<uint32_t>(all.size()));
    }
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(terms.size());
    desc.vertex_stride = 12;
    desc.attributes = &position;
    desc.attribute_count = 1;
    desc.vertices = positions.data();
    desc.term_starts = starts.data();
    desc.terms = all.data();
    desc.term_count = static_cast<uint32_t>(all.size());
    if (!indices.empty()) {
        desc.index_format = SL_INDEX_U16;
        desc.index_count = static_cast<uint32_t>(indices.size());
        desc.indices = indices.data();
    }
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

} // namespace

TEST_CASE("gpu render: a mesh with terms draws each vertex as the sum of its terms' joints' transforms of their own "
          "points, as a rigid draw by the blended transform, at alpha and with motion vectors, plain, by a combiner "
          "and specialized") {
    // The squares and moves of the case above, by terms. A's corners c: c by joint 0 at 0.5, then joint 200 at 0,
    // which nothing reads, then c by joint 1 at 0.5. B's: c + (0.0625, 0, 0) by joint 1 at 1.5 and c + (0.1875, 0, 0)
    // by joint 0 at -0.5, which sum to c moved by 1.5 of joint 1 less 0.5 of joint 0, as B's weights do: each joint
    // takes its own point. Every sum is exact. Ahead of A the pool holds a mesh with terms and one with weights, and
    // ahead of B one with terms, so each square's rows begin past other meshes' rows of both kinds.
    enum Kind { plain, combiner, specialized };
    struct Shown {
        std::vector<uint8_t> pixels;
        std::vector<float> motion;
    };
    const auto run = [](Kind kind, bool termed) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS);
        if (kind == specialized)
            specialize();
        const sl_material m = kind == plain ? material() : konst_material();
        sl_combiner_params params{};
        params.konst[0][0] = 200;
        params.konst[0][1] = 100;
        params.konst[0][2] = 50;
        params.konst[0][3] = 255;
        constexpr float h = 0.0625f;
        std::vector<WeightVertex> a, b;
        std::vector<std::vector<sl_mesh_term>> a_terms, b_terms;
        for (const auto& c : {std::array<float, 2>{-h, -h}, {h, -h}, {h, h}, {-h, h}}) {
            a.push_back({c[0], c[1], 0.5f, {0, 0, 0, 0}, {1, 0, 0, 0}});
            a_terms.push_back({{0, 0.5f, {c[0], c[1], 0.5f}, {0, 0, 1}},
                               {200, 0.0f, {9, 9, 9}, {0, 0, 1}},
                               {1, 0.5f, {c[0], c[1], 0.5f}, {0, 0, 1}}});
        }
        for (const auto& c : {std::array<float, 2>{-h, -h}, {h, -h}, {h, h}, {-h, -h}, {h, h}, {-h, h}}) {
            b.push_back({c[0], c[1], 0.5f, {0, 0, 0, 0}, {1, 0, 0, 0}});
            b_terms.push_back(
                {{1, 1.5f, {c[0] + h, c[1], 0.5f}, {0, 0, 1}}, {0, -0.5f, {c[0] + 3 * h, c[1], 0.5f}, {0, 0, 1}}});
        }
        const std::vector<uint16_t> a_indices = {0, 1, 2, 0, 2, 3};
        sl_mesh mesh_a{}, mesh_b{};
        if (termed) {
            const std::vector<std::vector<sl_mesh_term>> pad(5, b_terms[0]);
            term_mesh(pad);
            weight_mesh(std::vector<WeightVertex>(3, {0, 0, 0, {0, 1, 0, 0}, {0.5f, 0.5f, 0, 0}}), 3);
            mesh_a = term_mesh(a_terms, a_indices);
            term_mesh(std::vector<std::vector<sl_mesh_term>>(pad.begin(), pad.begin() + 3));
            mesh_b = term_mesh(b_terms);
        } else {
            mesh_a = weight_mesh(a, 1, a_indices);
            mesh_b = weight_mesh(b, 1);
        }
        const auto submit = [&](bool second) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const Mat34 joint0 = Mat34::from_translation(Vec3{second ? 0.0f : -0.25f, 0.0f, 0.0f}),
                        joint1 = Mat34::from_translation(Vec3{0.5f, second ? -0.5f : 0.5f, 0.0f}),
                        blend_a =
                            Mat34::from_translation(second ? Vec3{0.25f, -0.25f, 0.0f} : Vec3{0.125f, 0.25f, 0.0f}),
                        blend_b =
                            Mat34::from_translation(second ? Vec3{0.75f, -0.75f, 0.0f} : Vec3{0.875f, 0.75f, 0.0f});
            sl_draw_desc d{};
            d.material = m;
            d.color = {1, 1, 1, 1};
            d.combiner_params = kind == plain ? nullptr : &params;
            if (termed) {
                const sl_xform joints[2] = {sl_xform_set(frame, 7, &joint0, 0), sl_xform_set(frame, 8, &joint1, 0)};
                d.xforms = joints;
                d.xform_count = 2;
                for (const sl_mesh mesh : {mesh_a, mesh_b}) {
                    d.mesh = mesh;
                    REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
                }
            } else {
                const sl_xform blends[2] = {sl_xform_set(frame, 9, &blend_a, 0), sl_xform_set(frame, 10, &blend_b, 0)};
                d.xform_count = 1;
                for (uint32_t i = 0; i < 2; ++i) {
                    d.mesh = i ? mesh_b : mesh_a;
                    d.xforms = &blends[i];
                    REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
                }
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        submit(false);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        submit(true);
        std::vector<Shown> shown;
        for (const float alpha : {0.0f, 0.5f, 1.0f}) {
            REQUIRE_EQ(sl_render_present(alpha), SL_OK);
            Shown s{std::vector<uint8_t>(size_t{size} * size * 4), std::vector<float>(size_t{size} * size * 2)};
            REQUIRE_EQ(sl_render_read_pixels(s.pixels.data(), s.pixels.size(), 0), SL_OK);
            REQUIRE_EQ(sl_render_read_motion(s.motion.data(), s.motion.size() * sizeof(float), 0), SL_OK);
            shown.push_back(std::move(s));
        }
        if (kind == specialized)
            check_all_specialized();
        return shown;
    };
    for (const Kind kind : {plain, combiner, specialized}) {
        const std::vector<Shown> rigid = run(kind, false), termed = run(kind, true);
        REQUIRE_EQ(rigid.size(), 3u);
        REQUIRE_EQ(termed.size(), 3u);
        for (size_t p = 0; p < 3; ++p) {
            CHECK(termed[p].pixels == rigid[p].pixels);
            CHECK(termed[p].motion == rigid[p].motion);
        }
        // By hand, as above: A at 36, 24 and B at 60, 8, then A at 40, 40 and B at 56, 56.
        const auto lit = [&](size_t p, uint32_t x, uint32_t y) {
            return termed[p].pixels[(size_t{y} * size + x) * 4] == (kind == plain ? 255 : 200);
        };
        const auto moved = [&](size_t p, uint32_t x, uint32_t y, float mx, float my) {
            const float* at = &termed[p].motion[(size_t{y} * size + x) * 2];
            return std::fabs(at[0] - mx) < 0.05f && std::fabs(at[1] - my) < 0.05f;
        };
        CHECK((lit(0, 36, 24) && lit(0, 60, 8) && !lit(0, 40, 40) && !lit(0, 56, 56)));
        CHECK((moved(0, 36, 24, 0.0f, 0.0f) && moved(0, 60, 8, 0.0f, 0.0f)));
        CHECK((lit(1, 36, 32) && lit(1, 39, 32) && !lit(1, 35, 32) && !lit(1, 40, 32) && lit(1, 58, 32)));
        CHECK((moved(1, 38, 32, -2.0f, -8.0f) && moved(1, 58, 32, 2.0f, -24.0f)));
        CHECK((lit(2, 40, 40) && lit(2, 56, 56) && !lit(2, 38, 32) && !lit(2, 58, 32)));
        CHECK((moved(2, 40, 40, -2.0f, -8.0f) && moved(2, 56, 56, 2.0f, -24.0f)));
    }
}

TEST_CASE("gpu render: a lit mesh with terms is lit as a rigid mesh of its terms' points and normals summed on the "
          "CPU, general and specialized") {
    // The lit square of the case above, by terms: corner i is joint 0's turn of its corner and normal at 1 - i / 4,
    // then joint 1's move of the corner moved by (0.125, 0, 0), its normal (0, 0.5, 0.75), at i / 4, then the move of
    // (0.5, 0.5, 0.5) at 0, which adds nothing. Each joint takes its own point and normal. The rigid mesh has the
    // sums, worked on the CPU in the shaders' order, drawn by an identity transform.
    struct Vertex {
        float position[3];
        float normal[3];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    const sl_mat34 joint0 = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 joint1 = {{{1, 0, 0, 0.25f}, {0, 1, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
    const float corners[4][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f}, {-0.25f, 0.25f}};
    std::vector<uint32_t> starts(1, 0);
    std::vector<sl_mesh_term> terms;
    Vertex own[4], summed[4];
    for (uint32_t i = 0; i < 4; ++i) {
        const float w = 0.25f * static_cast<float>(i);
        const float x = corners[i][0], y = corners[i][1];
        terms.push_back({0, 1.0f - w, {x, y, 0}, {0, -0.5f, 0.75f}});
        terms.push_back({1, w, {x + 0.125f, y, 0}, {0, 0.5f, 0.75f}});
        terms.push_back({1, 0.0f, {0.5f, 0.5f, 0.5f}, {1, 0, 0}});
        starts.push_back(static_cast<uint32_t>(terms.size()));
        own[i] = {{100, 100, 100}, {1, 0, 0}};
        // Σ w·(M·v), summed from 0 in order as mesh.hlsli's terms_point and terms_vector sum it, weight 0 left out.
        summed[i] = {{0, 0, 0}, {0, 0, 0}};
        for (uint32_t t = starts[i]; t < starts[i + 1]; ++t) {
            const sl_mesh_term& term = terms[t];
            if (term.weight == 0.0f)
                continue;
            const sl_mat34& m = term.joint ? joint1 : joint0;
            for (int row = 0; row < 3; ++row) {
                const float* p = term.position;
                const float* n = term.normal;
                const float point = m.m[row][0] * p[0] + m.m[row][1] * p[1] + m.m[row][2] * p[2] + m.m[row][3];
                const float vector = m.m[row][0] * n[0] + m.m[row][1] * n[1] + m.m[row][2] * n[2];
                summed[i].position[row] += point * term.weight;
                summed[i].normal[row] += vector * term.weight;
            }
        }
    }
    // Corner 1 by hand: 0.75 of the turn's 0.25, 0.25 and 0.25 of the move's 0.625, -0.25, at 0.34375, 0.125; its
    // normal 0.75 (0.5, 0, 0.75) + 0.25 (0, 0.5, 0.75).
    CHECK_EQ(summed[1].position[0], 0.34375f);
    CHECK_EQ(summed[1].position[1], 0.125f);
    CHECK_EQ(summed[1].position[2], 0.5f);
    CHECK_EQ(summed[1].normal[0], 0.375f);
    CHECK_EQ(summed[1].normal[1], 0.125f);
    CHECK_EQ(summed[1].normal[2], 0.75f);
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const auto square = [&](const Vertex* vertices, bool termed) {
        sl_mesh_desc desc{};
        desc.vertex_count = 4;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = vertices;
        desc.index_format = SL_INDEX_U16;
        desc.index_count = 6;
        desc.indices = indices;
        if (termed) {
            desc.term_starts = starts.data();
            desc.terms = terms.data();
            desc.term_count = static_cast<uint32_t>(terms.size());
        }
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 10;
        params.material[0][k] = 255;
    }

    for (const bool specialized : {false, true}) {
        std::vector<uint8_t> frames[2];
        for (const bool by_terms : {false, true}) {
            Library lib;
            if (specialized)
                specialize();
            sl_material_desc md{};
            md.combiner = &combiner;
            const sl_material lit = sl_material_create(&md);
            REQUIRE(lit.id != 0);
            const sl_mesh mesh = by_terms ? square(own, true) : square(summed, false);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const sl_xform joints[2] = {sl_xform_set(frame, 0, &joint0, 0), sl_xform_set(frame, 0, &joint1, 0)};
            const sl_xform still = sl_xform_set(frame, 0, &identity, 0);
            constexpr float far = 100000.0f;
            const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
            sl_light_desc ld{};
            ld.xform = sl_xform_set(frame, 0, &light_at, 0);
            ld.color[0] = 201;
            ld.color[1] = 101;
            ld.color[2] = 51;
            ld.color[3] = 255;
            const sl_light light = sl_frame_light(frame, &ld);
            REQUIRE(light.id != 0);
            sl_draw_desc d{};
            d.mesh = mesh;
            d.material = lit;
            d.color = {1, 1, 1, 1};
            d.xforms = by_terms ? joints : &still;
            d.xform_count = by_terms ? 2 : 1;
            d.combiner_params = &params;
            d.lights = &light;
            d.light_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            frames[by_terms] = target_pixels();
            if (specialized)
                check_all_specialized();
        }
        CHECK(frames[1] == frames[0]);
        // Lit inside the quad, whose corners are at x 0.25, 0.34375, 0.1875 and 0.03125: pixel 37 across row 30 and
        // 39 across row 36; black past its corners, pixels 28 and 46 across row 30.
        const auto at = [&](uint32_t x, uint32_t y) { return frames[1][(size_t{y} * size + x) * 4]; };
        CHECK(at(37, 30) > 100);
        CHECK(at(39, 36) > 100);
        CHECK_EQ(at(28, 30), 0);
        CHECK_EQ(at(46, 30), 0);
    }
}

TEST_CASE("gpu render: a lit mesh with terms and morph targets draws at a draw's weights as its terms' points and "
          "normals moved on the CPU, frame after frame") {
    // The lit square by terms of the case above, with two targets: target 0 moves every term's point by (0.125, 0, 0)
    // and its normal by (0, 0.25, 0), target 1 the points of joint 1's terms by (0, 0.0625, 0). Each frame draws it at
    // its weights after a mesh with terms and a target of its own, out of view at weight 1, so the square's rows are
    // not the first the frame morphs. The reference draws meshes of the square's terms so moved, made on the CPU, by
    // the same joints. Every sum is exact.
    struct Vertex {
        float position[3];
        float normal[3];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    const sl_mat34 joint0 = {{{0, -1, 0, 0}, {1, 0, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 joint1 = {{{1, 0, 0, 0.25f}, {0, 1, 0, 0}, {0, 0, 1, 0.5f}}};
    const float corners[4][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f}, {-0.25f, 0.25f}};
    std::vector<uint32_t> starts(1, 0);
    std::vector<sl_mesh_term> terms;
    for (uint32_t i = 0; i < 4; ++i) {
        const float w = 0.25f * static_cast<float>(i);
        const float x = corners[i][0], y = corners[i][1];
        terms.push_back({0, 1.0f - w, {x, y, 0}, {0, -0.5f, 0.75f}});
        terms.push_back({1, w, {x + 0.125f, y, 0}, {0, 0.5f, 0.75f}});
        terms.push_back({1, 0.0f, {0.5f, 0.5f, 0.5f}, {1, 0, 0}});
        starts.push_back(static_cast<uint32_t>(terms.size()));
    }
    const size_t count = terms.size();
    std::vector<float> positions(2 * count * 3, 0.0f), normals(2 * count * 3, 0.0f);
    for (size_t t = 0; t < count; ++t) {
        positions[t * 3] = 0.125f;
        normals[t * 3 + 1] = 0.25f;
        if (terms[t].joint == 1)
            positions[(count + t) * 3 + 1] = 0.0625f;
    }
    // The square's terms moved by the targets at `weights`, target by target.
    const auto moved = [&](const float* weights) {
        std::vector<sl_mesh_term> out = terms;
        for (uint32_t target = 0; target < 2; ++target)
            for (size_t t = 0; t < count; ++t)
                for (int k = 0; k < 3; ++k) {
                    out[t].position[k] += weights[target] * positions[(target * count + t) * 3 + k];
                    out[t].normal[k] += weights[target] * normals[(target * count + t) * 3 + k];
                }
        return out;
    };
    const Vertex own[4] = {{{100, 100, 100}, {1, 0, 0}},
                           {{100, 100, 100}, {1, 0, 0}},
                           {{100, 100, 100}, {1, 0, 0}},
                           {{100, 100, 100}, {1, 0, 0}}};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const auto square = [&](const std::vector<sl_mesh_term>& by, bool targets) {
        sl_mesh_desc desc{};
        desc.vertex_count = 4;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = own;
        desc.index_format = SL_INDEX_U16;
        desc.index_count = 6;
        desc.indices = indices;
        desc.term_starts = starts.data();
        desc.terms = by.data();
        desc.term_count = static_cast<uint32_t>(by.size());
        if (targets) {
            desc.morph_positions = positions.data();
            desc.morph_normals = normals.data();
            desc.morph_target_count = 2;
        }
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    // The mesh out of view: a triangle of one term each, by joint 1 at (50, 50, 0), its target moving them along x.
    const auto out_of_view = [&]() {
        const uint32_t pad_starts[4] = {0, 1, 2, 3};
        const sl_mesh_term pad[3] = {
            {1, 1.0f, {50, 50, 0}, {0, 0, 1}}, {1, 1.0f, {51, 50, 0}, {0, 0, 1}}, {1, 1.0f, {50, 51, 0}, {0, 0, 1}}};
        const float pad_deltas[9] = {1, 0, 0, 1, 0, 0, 1, 0, 0};
        sl_mesh_desc desc{};
        desc.vertex_count = 3;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = own;
        desc.term_starts = pad_starts;
        desc.terms = pad;
        desc.term_count = 3;
        desc.morph_positions = pad_deltas;
        desc.morph_target_count = 1;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 10;
        params.material[0][k] = 255;
    }
    const float frames_weights[2][2] = {{1.0f, 0.5f}, {0.5f, 1.0f}};
    const auto run = [&](bool morphed) {
        Library lib;
        REQUIRE((sl_render_get_features() & SL_RENDER_FEATURE_MORPH) != 0);
        sl_material_desc md{};
        md.combiner = &combiner;
        const sl_material lit = sl_material_create(&md);
        REQUIRE(lit.id != 0);
        const sl_mesh targets = square(terms, true), pad = out_of_view();
        std::vector<std::vector<uint8_t>> shown;
        for (const auto& weights : frames_weights) {
            const sl_mesh drawn = morphed ? targets : square(moved(weights), false);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const sl_view v = sl_frame_view(frame, &full);
            const sl_xform joints[2] = {sl_xform_set(frame, 0, &joint0, 0), sl_xform_set(frame, 0, &joint1, 0)};
            constexpr float far = 100000.0f;
            const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
            sl_light_desc ld{};
            ld.xform = sl_xform_set(frame, 0, &light_at, 0);
            ld.color[0] = 201;
            ld.color[1] = 101;
            ld.color[2] = 51;
            ld.color[3] = 255;
            const sl_light light = sl_frame_light(frame, &ld);
            REQUIRE(light.id != 0);
            sl_draw_desc d{};
            d.material = lit;
            d.color = {1, 1, 1, 1};
            d.xforms = joints;
            d.xform_count = 2;
            d.combiner_params = &params;
            d.lights = &light;
            d.light_count = 1;
            const float one = 1.0f;
            d.mesh = pad;
            d.morph_weights = &one;
            d.morph_weight_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            d.mesh = drawn;
            d.morph_weights = morphed ? weights : nullptr;
            d.morph_weight_count = morphed ? 2 : 0;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            shown.push_back(target_pixels());
            if (!morphed)
                sl_mesh_release(drawn);
        }
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        CHECK_EQ(stats.problems, 0u);
        return shown;
    };
    const std::vector<std::vector<uint8_t>> morphed = run(true), reference = run(false);
    REQUIRE_EQ(morphed.size(), 2u);
    REQUIRE_EQ(reference.size(), 2u);
    for (size_t f = 0; f < 2; ++f)
        CHECK(morphed[f] == reference[f]);
    // The frames differ by their weights, and each shows the lit square: some 60 to 75 of the 64 by 64 pixels, each
    // of them lit past 100.
    CHECK(morphed[0] != morphed[1]);
    for (const std::vector<uint8_t>& pixels : morphed) {
        uint32_t covered = 0, lit = 0;
        for (size_t i = 0; i < pixels.size(); i += 4) {
            covered += pixels[i] > 0 ? 1u : 0u;
            lit += pixels[i] > 100 ? 1u : 0u;
        }
        CHECK(covered > 40u);
        CHECK_EQ(lit, covered);
    }
}

TEST_CASE("gpu render: order-independent draws by joints, drawn as instances, look and move as when drawn in order") {
    // 120 overlapping cells, each two halves by its own two joints, at their own depths, in two colors: batches of 80
    // and 40, more than one push of draws by joints holds, with motion vectors and without. Every anchor in a
    // stretched view. The first two draws, and every seventeenth in a third color whose whole batch is skipped, have
    // one transform where their joints need two, so each batch begins with a draw that is skipped. Two frames, the
    // second presented halfway, so each cell moves.
    const auto run = [](uint32_t render_flags, uint32_t flags, std::vector<uint8_t>& pixels,
                        std::vector<float>& motion) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, render_flags);
        REQUIRE_EQ(sl_render_set_aspect(2, 1), SL_OK);
        std::vector<SkinVertex> vertices;
        skin_quad(vertices, 0.0f, 0.0f, 0.15f, 0.3f, 0.0f, {0, 0, 0, 0});
        skin_quad(vertices, 0.0f, 0.0f, 0.15f, 0.3f, 0.0f, {1, 1, 1, 1});
        const sl_mesh cell = skin_mesh(vertices);
        const sl_material opaque = material();
        for (uint32_t frame_index = 0; frame_index < 2; ++frame_index) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc stretched = anchored(SL_ANCHOR_STRETCH, {}, {0, 0, 0, 1});
            const sl_view v = sl_frame_view(frame, &stretched);
            for (uint32_t i = 0; i < 120; ++i) {
                const float step = 0.05f * static_cast<float>(frame_index);
                const float x = -1.0f + 0.2f * static_cast<float>(i % 10) + step;
                const float y = -1.0f + 0.16f * static_cast<float>(i / 10) - step;
                const float z = 0.1f + 0.007f * static_cast<float>(i);
                const Mat34 left = Mat34::from_translation(Vec3{x, y, z}),
                            right = Mat34::from_translation(Vec3{x + 0.15f, y, z});
                const sl_xform joints[2] = {sl_xform_set(frame, SL_ID(1, 2 * i), &left, 0),
                                            sl_xform_set(frame, SL_ID(1, 2 * i + 1), &right, 0)};
                const bool skipped = i % 17 == 16;
                sl_draw_desc d{};
                d.mesh = cell;
                d.material = opaque;
                d.xforms = joints;
                d.xform_count = skipped || i < 2 ? 1 : 2;
                d.color = skipped ? sl_vec4{0, 0, 1, 1} : i % 3 == 0 ? sl_vec4{1, 0, 0, 1} : sl_vec4{0, 1, 0, 1};
                d.flags = flags;
                d.anchor = static_cast<sl_anchor>(i % 4);
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(frame_index ? 0.5f : 1.0f), SL_OK);
        }
        pixels = target_pixels();
        if (render_flags & SL_RENDER_MOTION_VECTORS) {
            motion.resize(pixels.size() / 2);
            REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        }
    };
    for (const uint32_t render_flags : {0u, SL_RENDER_MOTION_VECTORS}) {
        std::vector<uint8_t> in_order, batched;
        std::vector<float> in_order_motion, batched_motion;
        run(render_flags, 0, in_order, in_order_motion);
        run(render_flags, SL_DRAW_ORDER_INDEPENDENT, batched, batched_motion);
        CHECK(in_order == batched);
        CHECK(in_order_motion == batched_motion);
        // Both colors are drawn, and with motion vectors they move; the third is not drawn.
        size_t red = 0, green = 0, blue = 0, moving = 0;
        for (size_t p = 0; p < in_order.size(); p += 4) {
            red += in_order[p] == 255 && in_order[p + 1] == 0;
            green += in_order[p] == 0 && in_order[p + 1] == 255;
            blue += in_order[p + 2] != 0;
        }
        for (size_t m = 0; m < in_order_motion.size(); m += 2)
            moving += in_order_motion[m] != 0.0f;
        CHECK(red > 100);
        CHECK(green > 100);
        CHECK_EQ(blue, 0u);
        CHECK(render_flags == 0 || moving > 200);
    }
}

TEST_CASE("gpu render: a lit draw by a turned joint is lit as the rigid draw by its transform") {
    Library lib;
    // A square 0.5 a side around the origin, its normal 0, -0.6, 0.8, turned half a turn about z and moved to the
    // view's middle at depth 0.5 by its transform, which turns the normal to 0, 0.6, 0.8. A light of 201, 101, 51 far
    // along 0, 0.28, 0.96 lights it at the cosine 0.936, clamped, plus the ambient 10s, the material 255s:
    // 198, 103, 56 (the combiner_lighting scene's turned cell), and alpha 0 unlit, the material's 255. The mesh with
    // joints names joint 1, the turn, after a transform that would move it out of the view.
    struct Vertex {
        float position[3];
        float normal[3];
        uint8_t joints[4];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                              {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 24}};
    const float corners[6][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f},
                                 {-0.25f, -0.25f}, {0.25f, 0.25f},  {-0.25f, 0.25f}};
    Vertex vertices[6];
    for (uint32_t i = 0; i < 6; ++i)
        vertices[i] = {{corners[i][0], corners[i][1], 0.0f}, {0.0f, -0.6f, 0.8f}, {1, 0, 0, 0}};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = sizeof(Vertex);
    mesh_desc.attributes = attributes;
    mesh_desc.attribute_count = 2;
    mesh_desc.vertices = vertices;
    const sl_mesh rigid = sl_mesh_create(&mesh_desc);
    mesh_desc.attribute_count = 3;
    const sl_mesh skinned = sl_mesh_create(&mesh_desc);
    REQUIRE((rigid.id != 0 && skinned.id != 0));
    // Rasterized color 0 from one channel lit by light 0, its alpha unlit.
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material lit = sl_material_create(&md);
    REQUIRE(lit.id != 0);
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 10;
        params.material[0][k] = 255;
    }

    const auto shown = [&](bool by_joint) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        constexpr float far = 100000.0f;
        const sl_mat34 away = {{{1, 0, 0, 4}, {0, 1, 0, 4}, {0, 0, 1, 0}}};
        const sl_mat34 turn = {{{-1, 0, 0, 0}, {0, -1, 0, 0}, {0, 0, 1, 0.5f}}};
        const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
        const sl_xform joints[2] = {sl_xform_set(frame, 0, &away, 0), sl_xform_set(frame, 0, &turn, 0)};
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &light_at, 0);
        ld.color[0] = 201;
        ld.color[1] = 101;
        ld.color[2] = 51;
        ld.color[3] = 255;
        const sl_light light = sl_frame_light(frame, &ld);
        REQUIRE(light.id != 0);
        sl_draw_desc d{};
        d.mesh = by_joint ? skinned : rigid;
        d.material = lit;
        d.color = {1, 1, 1, 1};
        d.xforms = by_joint ? joints : joints + 1;
        d.xform_count = by_joint ? 2 : 1;
        d.combiner_params = &params;
        d.lights = &light;
        d.light_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return Pixels();
    };
    const Pixels by_transform = shown(false), by_joint = shown(true);
    // The square covers pixels 24 to 39 across and down.
    for (const uint32_t at : {24u, 31u, 39u}) {
        CHECK(near(by_transform.at(at, at), Rgba{198, 103, 56, 255}, 2));
        CHECK(near(by_joint.at(at, at), by_transform.at(at, at), 2));
        CHECK(near(by_joint.at(63 - at, at), by_transform.at(63 - at, at), 2));
    }
    CHECK_PIXEL(by_joint, 23, 32, 0, 0, 0, 255);
    CHECK_PIXEL(by_joint, 40, 32, 0, 0, 0, 255);
}

TEST_CASE("gpu render: a lit draw takes its normals through its transform's normal matrix, rigid, by joints, blended "
          "and in a batch of 40") {
    Library lib;
    // The case above's square, normal and light, seen by a camera turned half a turn about z, which turns the light
    // and the normals alike. The turn's normal matrix N, which differs from its 3x3, takes the normal instead, so
    // the square is lit as lit_through(N) works it out on the CPU, as mesh.hlsli lights it.
    struct Vertex {
        float position[3];
        float normal[3];
        uint8_t joints[4];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                              {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 24}};
    const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
    // A square `half` from the origin each way, rigid or by joint 1.
    const auto square = [&](float half, bool with_joints) {
        Vertex vertices[6];
        for (uint32_t i = 0; i < 6; ++i)
            vertices[i] = {{half * corners[i][0], half * corners[i][1], 0.0f}, {0.0f, -0.6f, 0.8f}, {1, 0, 0, 0}};
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = sizeof(Vertex);
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = with_joints ? 3 : 2;
        mesh_desc.vertices = vertices;
        const sl_mesh m = sl_mesh_create(&mesh_desc);
        REQUIRE(m.id != 0);
        return m;
    };
    const sl_mesh rigid = square(0.25f, false), skinned = square(0.25f, true), cell = square(0.1f, false);
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material lit = sl_material_create(&md);
    REQUIRE(lit.id != 0);
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 10;
        params.material[0][k] = 255;
    }
    // The normal 0, -0.6, 0.8 through n's 3x3 at unit length, lit by the light along 0, 0.28, 0.96 at its clamped
    // cosine plus the ambient 10s, truncated, then the material's 255s scaled by that in 256ths.
    const auto lit_through = [](const sl_mat34& n) {
        float eye[3];
        for (int row = 0; row < 3; ++row)
            eye[row] = n.m[row][1] * -0.6f + n.m[row][2] * 0.8f;
        const float cosine = std::max(0.0f, (0.28f * eye[1] + 0.96f * eye[2]) /
                                                std::sqrt(eye[0] * eye[0] + eye[1] * eye[1] + eye[2] * eye[2]));
        const float color[3] = {201, 101, 51};
        int out[3];
        for (int k = 0; k < 3; ++k) {
            const int l = static_cast<int>(std::min(255.0f, 10.0f + color[k] * cosine));
            out[k] = (255 * (l + (l >> 7))) >> 8;
        }
        return Rgba{out[0], out[1], out[2], 255};
    };
    const sl_mat34 turn = {{{-1, 0, 0, 0}, {0, -1, 0, 0}, {0, 0, 1, 0.5f}}};
    sl_view_desc turned = view();
    turned.camera.view = {{{-1, 0, 0, 0}, {0, -1, 0, 0}, {0, 0, 1, 0}}};
    // Records the light, far along 0, 0.28, 0.96 from the square's middle.
    const auto light = [](sl_frame* frame) {
        constexpr float far = 100000.0f;
        const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &light_at, 0);
        ld.color[0] = 201;
        ld.color[1] = 101;
        ld.color[2] = 51;
        ld.color[3] = 255;
        const sl_light l = sl_frame_light(frame, &ld);
        REQUIRE(l.id != 0);
        return l;
    };

    // Presents the square with the turn's normal matrix `first` (NULL: none) at alpha 1, then `second` at alpha.
    const auto shown = [&](bool by_joint, const sl_mat34* first, const sl_mat34* second, float alpha) {
        const auto submit = [&](const sl_mat34* normal) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view v = sl_frame_view(frame, &turned);
            const sl_mat34 away = {{{1, 0, 0, 4}, {0, 1, 0, 4}, {0, 0, 1, 0}}};
            const sl_xform joints[2] = {sl_xform_set(frame, SL_ID(1, 0), &away, 0),
                                        sl_xform_set(frame, SL_ID(1, 1), &turn, 0)};
            if (normal)
                REQUIRE_EQ(sl_xform_set_normal(frame, joints[1], normal), SL_OK);
            const sl_light l = light(frame);
            sl_draw_desc d{};
            d.mesh = by_joint ? skinned : rigid;
            d.material = lit;
            d.color = {1, 1, 1, 1};
            d.xforms = by_joint ? joints : joints + 1;
            d.xform_count = by_joint ? 2 : 1;
            d.combiner_params = &params;
            d.lights = &l;
            d.light_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        };
        if (first) {
            submit(first);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        submit(second);
        REQUIRE_EQ(sl_render_present(alpha), SL_OK);
        return Pixels();
    };
    // z doubled, which the turn's 3x3 does not, with a translation, which is ignored; then y and z halved.
    const sl_mat34 doubled = {{{-1, 0, 0, 5}, {0, 1, 0, -3}, {0, 0, 2, 9}}};
    const sl_mat34 halved = {{{-1, 0, 0, 0}, {0, 0.5f, 0, 0}, {0, 0, 0.5f, 0}}};
    sl_mat34 mid;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col)
            mid.m[row][col] = 0.5f * (doubled.m[row][col] + halved.m[row][col]);
    const Rgba own = lit_through(turn), through = lit_through(doubled), blended = lit_through(mid);
    CHECK(near(own, Rgba{198, 103, 56, 255}, 0)); // the case above's
    CHECK(!near(through, own, 4));
    CHECK(!near(blended, through, 4));
    CHECK(!near(blended, lit_through(halved), 4));
    for (const bool by_joint : {false, true}) {
        const Pixels plain = shown(by_joint, nullptr, nullptr, 1.0f), set = shown(by_joint, nullptr, &doubled, 1.0f),
                     halfway = shown(by_joint, &doubled, &halved, 0.5f);
        // The square covers pixels 24 to 39 across and down.
        for (const uint32_t at : {24u, 31u, 39u}) {
            CHECK(near(plain.at(at, at), own, 2));
            CHECK(near(set.at(at, at), through, 2));
            CHECK(near(set.at(63 - at, at), through, 2));
            CHECK(near(halfway.at(at, at), blended, 2));
        }
        CHECK_PIXEL(set, 23, 32, 0, 0, 0, 255);
        CHECK_PIXEL(set, 40, 32, 0, 0, 0, 255);
    }

    // 40 order-independent lit draws of one state, so one batch, past the 32 a lit batch pushes at a time: each a
    // square 0.2 a side turned by its own transform into its cell of 8 by 8 pixels, 8 to a row from the top left,
    // its normal matrix scaling z by its own amount.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view v = sl_frame_view(frame, &turned);
    const sl_light l = light(frame);
    sl_mat34 normals[40];
    for (uint32_t i = 0; i < 40; ++i) {
        // The camera's half turn negates x and y.
        const float x = -1.0f + 0.25f * static_cast<float>(i % 8) + 0.125f,
                    y = 1.0f - 0.25f * static_cast<float>(i / 8) - 0.125f;
        const sl_mat34 world = {{{-1, 0, 0, -x}, {0, -1, 0, -y}, {0, 0, 1, 0.5f}}};
        normals[i] = {{{-1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0.25f + 0.1f * static_cast<float>(i), 0}}};
        const sl_xform xform = sl_xform_set(frame, SL_ID(2, i), &world, 0);
        REQUIRE_EQ(sl_xform_set_normal(frame, xform, &normals[i]), SL_OK);
        sl_draw_desc d{};
        d.mesh = cell;
        d.material = lit;
        d.color = {1, 1, 1, 1};
        d.xforms = &xform;
        d.xform_count = 1;
        d.combiner_params = &params;
        d.lights = &l;
        d.light_count = 1;
        d.flags = SL_DRAW_ORDER_INDEPENDENT;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
    }
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    const Pixels batch;
    uint32_t wrong = 0;
    for (uint32_t i = 0; i < 40; ++i)
        wrong += !near(batch.at(i % 8 * 8 + 4, i / 8 * 8 + 4), lit_through(normals[i]), 2);
    CHECK_EQ(wrong, 0u);
    CHECK(!near(lit_through(normals[0]), lit_through(normals[39]), 4));
    CHECK_PIXEL(batch, 4, 44, 0, 0, 0, 255); // below the last row
}

TEST_CASE("gpu render: a generator reads a mesh with joints in world space, as a rigid draw by the joint reads it "
          "through its matrix times the joint") {
    Library lib;
    // A matrix generator from the position, through the texture matrix M, s = 0.5 x + 0.5 and t = 0.5 - 0.5 y, picks
    // texel (x / 8, y / 8) of an 8 by 8 texture, nearest, for a world-space position at logical pixel (x, y), every
    // pixel's middle a sixteenth of a texel or more from a texel's edge; texel (x, y) is x * 32 + 16, y * 32 + 16,
    // 100, 255. A square 0.5 a side around the origin, turned a quarter turn about z and moved by 0.25, -0.25 and to
    // depth 0.5 by its joint J, covers pixels 32 to 47 across and down. The rigid draw's matrix is M J: s = 0.625 -
    // 0.5 y and t = 0.625 - 0.5 x of the square's own position.
    std::vector<uint8_t> texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            texels.insert(texels.end(),
                          {static_cast<uint8_t>(x * 32 + 16), static_cast<uint8_t>(y * 32 + 16), 100, 255});
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = 8;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.data = texels.data();
    sl_texture_binding grid{};
    grid.texture = sl_texture_create(&texture_desc);
    REQUIRE(grid.texture.id != 0);
    grid.sampler.wrap_u = grid.sampler.wrap_v = SL_WRAP_CLAMP;
    grid.sampler.min_filter = grid.sampler.mag_filter = grid.sampler.mip_filter = SL_FILTER_NEAREST;
    // Texture 0 at generator 0's coordinates.
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = 0;
    s.texcoord = 0;
    s.channel = SL_COLOR_ZERO;
    combiner.texgen_count = 1;
    combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_POSITION, 0, 1, 0, 0};
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material generated = sl_material_create(&md);
    REQUIRE(generated.id != 0);
    std::vector<SkinVertex> vertices;
    skin_quad(vertices, -0.25f, -0.25f, 0.25f, 0.25f, 0.0f, {0, 0, 0, 0});
    const sl_mesh skinned = skin_mesh(vertices), rigid = quad(-0.25f, -0.25f, 0.25f, 0.25f, 0.0f);

    const auto shown = [&](bool by_joint) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        const sl_mat34 joint = {{{0, -1, 0, 0.25f}, {1, 0, 0, -0.25f}, {0, 0, 1, 0.5f}}};
        const sl_mat34 m = {{{0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 1, 0}}};
        const sl_mat34 m_joint = {{{0, -0.5f, 0, 0.625f}, {-0.5f, 0, 0, 0.625f}, {0, 0, 1, 0.5f}}};
        const sl_xform j = sl_xform_set(frame, 0, &joint, 0);
        const sl_xform matrix = sl_xform_set(frame, 0, by_joint ? &m : &m_joint, SL_XFORM_LERP);
        sl_draw_desc d{};
        d.mesh = by_joint ? skinned : rigid;
        d.material = generated;
        d.color = {1, 1, 1, 1};
        d.xforms = &j;
        d.xform_count = 1;
        d.textures = &grid;
        d.texture_count = 1;
        d.texture_xforms = &matrix;
        d.texture_xform_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return Pixels();
    };
    const Pixels by_transform = shown(false), by_joint = shown(true);
    uint32_t differ = 0, wrong = 0;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x) {
            const bool inside = x >= 32 && x < 48 && y >= 32 && y < 48;
            const Rgba want =
                inside ? Rgba{static_cast<int>(x / 8 * 32 + 16), static_cast<int>(y / 8 * 32 + 16), 100, 255} : black;
            differ += !near(by_joint.at(x, y), by_transform.at(x, y), 0);
            wrong += !near(by_joint.at(x, y), want, 0);
        }
    CHECK_EQ(differ, 0u);
    CHECK_EQ(wrong, 0u);
    sl_texture_release(grid.texture);
}

TEST_CASE("gpu render: an emboss generator reads the tangent and binormal through the normal matrix, rigid and by "
          "joints") {
    Library lib;
    // The case above's 8 by 8 texture, nearest, read at an emboss generator's coordinates: coordinates 0 of 2.5 and
    // 5.5 texels at every vertex, moved along the direction to a light far ahead, 0, 0, 1, by its dot products with
    // the tangent 0, 0, 0.25 and the binormal 0, 0, -0.125 in view space. A square 0.5 a side moved to depth 0.5 by
    // its transform, whose 3x3 is the identity, covers pixels 24 to 39 across and down. Its normal matrix doubles z,
    // so the coordinates move 4 texels and -2, to texel 6, 3, as embossed() works out on the CPU, where the
    // transform's own matrix moves them 2 and -1, to texel 4, 4.
    std::vector<uint8_t> texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            texels.insert(texels.end(),
                          {static_cast<uint8_t>(x * 32 + 16), static_cast<uint8_t>(y * 32 + 16), 100, 255});
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = 8;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.data = texels.data();
    sl_texture_binding grid{};
    grid.texture = sl_texture_create(&texture_desc);
    REQUIRE(grid.texture.id != 0);
    grid.sampler.wrap_u = grid.sampler.wrap_v = SL_WRAP_CLAMP;
    grid.sampler.min_filter = grid.sampler.mag_filter = grid.sampler.mip_filter = SL_FILTER_NEAREST;
    // Texture 0 at generator 1's coordinates: generator 0's, coordinates 0 as they are, embossed toward light 0.
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = 0;
    s.texcoord = 1;
    s.channel = SL_COLOR_ZERO;
    combiner.texgen_count = 2;
    combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 1, 0, 0};
    combiner.texgens[1] = {SL_TEXGEN_EMBOSS, 0, 0, 0, 0, 0};
    sl_material_desc md{};
    md.combiner = &combiner;
    const sl_material embossed_material = sl_material_create(&md);
    REQUIRE(embossed_material.id != 0);
    struct Vertex {
        float position[3];
        float tangent[3];
        float binormal[3];
        float uv[2];
        uint8_t joints[4];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 12},
                                              {SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 24},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 36},
                                              {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 44}};
    const float corners[6][2] = {{-0.25f, -0.25f}, {0.25f, -0.25f}, {0.25f, 0.25f},
                                 {-0.25f, -0.25f}, {0.25f, 0.25f},  {-0.25f, 0.25f}};
    Vertex vertices[6];
    for (uint32_t i = 0; i < 6; ++i)
        vertices[i] = {{corners[i][0], corners[i][1], 0.0f},
                       {0.0f, 0.0f, 0.25f},
                       {0.0f, 0.0f, -0.125f},
                       {2.5f / 8.0f, 5.5f / 8.0f},
                       {0, 0, 0, 0}};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = sizeof(Vertex);
    mesh_desc.attributes = attributes;
    mesh_desc.attribute_count = 4;
    mesh_desc.vertices = vertices;
    const sl_mesh rigid = sl_mesh_create(&mesh_desc);
    mesh_desc.attribute_count = 5;
    const sl_mesh skinned = sl_mesh_create(&mesh_desc);
    REQUIRE((rigid.id != 0 && skinned.id != 0));
    // The texel the coordinates land on with the tangent and binormal through n's 3x3, the light along 0, 0, 1.
    const auto embossed = [](const sl_mat34& n) {
        const float s_moved = 2.5f / 8.0f + n.m[2][2] * 0.25f, t_moved = 5.5f / 8.0f + n.m[2][2] * -0.125f;
        const int x = static_cast<int>(std::floor(s_moved * 8.0f)), y = static_cast<int>(std::floor(t_moved * 8.0f));
        return Rgba{x * 32 + 16, y * 32 + 16, 100, 255};
    };

    const sl_mat34 world = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0.5f}}};
    const sl_mat34 doubled = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 2, 0}}};
    const auto shown = [&](bool by_joint, const sl_mat34* normal) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        const sl_xform x = sl_xform_set(frame, 0, &world, 0);
        if (normal)
            REQUIRE_EQ(sl_xform_set_normal(frame, x, normal), SL_OK);
        constexpr float far = 100000.0f;
        const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0.5f + far}}};
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &light_at, 0);
        const sl_light light = sl_frame_light(frame, &ld);
        REQUIRE(light.id != 0);
        sl_draw_desc d{};
        d.mesh = by_joint ? skinned : rigid;
        d.material = embossed_material;
        d.color = {1, 1, 1, 1};
        d.xforms = &x;
        d.xform_count = 1;
        d.textures = &grid;
        d.texture_count = 1;
        d.lights = &light;
        d.light_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return Pixels();
    };
    CHECK(near(embossed(world), Rgba{144, 144, 100, 255}, 0));
    CHECK(near(embossed(doubled), Rgba{208, 112, 100, 255}, 0));
    for (const bool by_joint : {false, true}) {
        const Pixels plain = shown(by_joint, nullptr), through = shown(by_joint, &doubled);
        for (const uint32_t at : {24u, 31u, 39u}) {
            CHECK(near(plain.at(at, at), embossed(world), 0));
            CHECK(near(through.at(at, at), embossed(doubled), 0));
            CHECK(near(through.at(63 - at, at), embossed(doubled), 0));
        }
        CHECK_PIXEL(through, 23, 32, 0, 0, 0, 255);
    }
    sl_texture_release(grid.texture);
}

TEST_CASE("gpu render: in a stretched view a draw by joints keeps its shape where its anchor puts it, as a rigid "
          "draw") {
    // The stretched view's bands of the case above, each a square 0.5 a side around the origin moved to its band by
    // its transform, as a mesh with joints and as a rigid mesh.
    const auto run = [](bool skinned) {
        Library lib;
        CHECK_EQ(sl_render_set_aspect(2, 1), SL_OK);
        const sl_material opaque = material();
        std::vector<SkinVertex> vertices;
        skin_quad(vertices, -0.25f, -0.25f, 0.25f, 0.25f, 0.5f, {0, 0, 0, 0});
        const sl_mesh square = skinned ? skin_mesh(vertices) : quad(-0.25f, -0.25f, 0.25f, 0.25f, 0.5f);
        const struct {
            sl_anchor anchor;
            float x, y;
            sl_vec4 color;
        } bands[] = {{SL_ANCHOR_CENTER, -0.75f, 0.75f, {1, 0, 0, 1}},
                     {SL_ANCHOR_LEFT, -0.75f, 0.25f, {0, 1, 0, 1}},
                     {SL_ANCHOR_RIGHT, 0.75f, -0.25f, {0, 0, 1, 1}},
                     {SL_ANCHOR_STRETCH, -0.75f, -0.75f, {1, 1, 1, 1}}};
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc stretched = anchored(SL_ANCHOR_STRETCH, {}, {0.5f, 0.5f, 0.5f, 1});
        const sl_view v = sl_frame_view(frame, &stretched);
        for (const auto& band : bands) {
            const Mat34 world = Mat34::from_translation(Vec3{band.x, band.y, 0.0f});
            const sl_xform x = sl_xform_set(frame, 0, &world, 0);
            sl_draw_desc d{};
            d.mesh = square;
            d.material = opaque;
            d.color = band.color;
            d.xforms = &x;
            d.xform_count = 1;
            d.anchor = band.anchor;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

        const Target t;
        REQUIRE_EQ(t.width(), 2 * size);
        CHECK_PIXEL(t, 31, 8, 128, 128, 128, 255); // centered: logical columns 0 to 15 at 32 to 47
        CHECK_PIXEL(t, 32, 8, 255, 0, 0, 255);
        CHECK_PIXEL(t, 47, 8, 255, 0, 0, 255);
        CHECK_PIXEL(t, 48, 8, 128, 128, 128, 255);
        CHECK_PIXEL(t, 0, 24, 0, 255, 0, 255); // left: at 0 to 15
        CHECK_PIXEL(t, 15, 24, 0, 255, 0, 255);
        CHECK_PIXEL(t, 16, 24, 128, 128, 128, 255);
        CHECK_PIXEL(t, 111, 40, 128, 128, 128, 255); // right: logical 48 to 63 at 112 to 127
        CHECK_PIXEL(t, 112, 40, 0, 0, 255, 255);
        CHECK_PIXEL(t, 127, 40, 0, 0, 255, 255);
        CHECK_PIXEL(t, 0, 56, 255, 255, 255, 255); // stretched: twice as wide, 0 to 31
        CHECK_PIXEL(t, 31, 56, 255, 255, 255, 255);
        CHECK_PIXEL(t, 32, 56, 128, 128, 128, 255);
        return target_pixels();
    };
    CHECK(run(true) == run(false));
}

TEST_CASE("gpu render: a material's depth offset decides the depth test between equal depths, for rigid, skinned and "
          "frame mesh draws") {
    // A green quad, then a blue one at its depth, 0.5 with w 1, under SL_DEPTH_LESS: the blue draws over it only
    // when its offset brings it nearer, to 0.4999; at 0.5 and 0.5001 the green shows. Either is many of a depth
    // target's steps from 0.5.
    Library lib;
    const sl_mesh whole_target = fullscreen();
    const sl_material opaque = material();
    std::vector<SkinVertex> vertices;
    skin_quad(vertices, -1.0f, -1.0f, 1.0f, 1.0f, 0.5f, {0, 0, 0, 0});
    const sl_mesh by_joint = skin_mesh(vertices);
    const float corners[] = {-1, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, -1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
    const sl_view_desc full = view();
    enum class Kind { rigid, skinned, frame_mesh };
    const struct {
        float offset;
        bool drawn;
    } cases[] = {{-0.0001f, true}, {0.0f, false}, {0.0001f, false}};
    for (const Kind kind : {Kind::rigid, Kind::skinned, Kind::frame_mesh})
        for (const auto& c : cases) {
            sl_material_desc desc{};
            desc.depth_compare = SL_DEPTH_LESS;
            desc.depth_offset = c.offset;
            const sl_material less = sl_material_create(&desc);
            REQUIRE(less.id != 0);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view v = sl_frame_view(frame, &full);
            draw(frame, v, {whole_target, opaque, {0, 1, 0, 1}});
            sl_draw_desc d{};
            d.mesh = whole_target;
            d.material = less;
            d.color = {0, 0, 1, 1};
            sl_xform joint = {0};
            if (kind == Kind::skinned) {
                const Mat34 identity;
                joint = sl_xform_set(frame, 7, &identity, 0);
                d.mesh = by_joint;
                d.xforms = &joint;
                d.xform_count = 1;
            } else if (kind == Kind::frame_mesh) {
                sl_mesh_desc m{};
                m.vertex_count = 6;
                m.vertex_stride = 12;
                m.attributes = position3;
                m.attribute_count = 1;
                m.vertices = corners;
                d.mesh = sl_frame_mesh(frame, SL_ID(1, 0), &m);
                REQUIRE(d.mesh.id != 0);
            }
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            const Pixels p;
            if (c.drawn)
                CHECK_PIXEL(p, 32, 32, 0, 0, 255, 255);
            else
                CHECK_PIXEL(p, 32, 32, 0, 255, 0, 255);
            sl_material_release(less);
        }
    sl_render_stats st;
    sl_render_get_stats(&st);
    CHECK_EQ(st.problems, 0u);
}

TEST_CASE("gpu render: on a wider display a copy reads its view's place") {
    Library lib;
    CHECK_EQ(sl_render_set_aspect(2, 1), SL_OK);
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                              -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = 20;
    mesh_desc.attributes = attributes;
    mesh_desc.attribute_count = 2;
    mesh_desc.vertices = vertices;
    const sl_mesh textured = sl_mesh_create(&mesh_desc);
    REQUIRE(textured.id != 0);
    const sl_material opaque = material();
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = size;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copied = sl_texture_create(&texture_desc);
    REQUIRE(copied.id != 0);

    // Green across the display, the centered view's left half red, then that view's whole logical size copied:
    // columns 32 to 95, red then green.
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc wide = anchored(SL_ANCHOR_STRETCH, {}, {0, 1, 0, 1});
    sl_frame_view(frame, &wide);
    sl_view_desc half = anchored(SL_ANCHOR_CENTER, {}, {1, 0, 0, 1});
    half.scissor = {0, 0, 32, 64};
    sl_copy_desc copy{};
    copy.view = sl_frame_view(frame, &half);
    copy.texture = copied;
    copy.format = SL_COPY_RGBA8;
    REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

    // Drawn over a left-anchored view: columns 0 to 63.
    frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc left = anchored(SL_ANCHOR_LEFT, {}, {0, 0, 0, 1});
    const sl_view v = sl_frame_view(frame, &left);
    sl_texture_binding binding{};
    binding.texture = copied;
    sl_draw_desc d{};
    d.mesh = textured;
    d.material = opaque;
    d.color = {1, 1, 1, 1};
    d.textures = &binding;
    d.texture_count = 1;
    REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    const Target t;
    CHECK_PIXEL(t, 0, 32, 255, 0, 0, 255);
    CHECK_PIXEL(t, 31, 32, 255, 0, 0, 255);
    CHECK_PIXEL(t, 32, 32, 0, 255, 0, 255);
    CHECK_PIXEL(t, 63, 32, 0, 255, 0, 255);
    CHECK_PIXEL(t, 64, 32, 0, 0, 0, 255);
    sl_texture_release(copied);
    present(view(), {});
}

namespace {

// sl_init and sl_render_init at 640 x 480, a GameCube frame, for the cases that name its columns.
class Library640 {
  public:
    explicit Library640(sl_render_sink sink = SL_RENDER_SINK_GPU) {
        sl_init_desc init{};
        init.app_name = "gpu-render-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = sink;
        desc.width = 640;
        desc.height = 480;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library640() { sl_shutdown(); }
    Library640(const Library640&) = delete;
    Library640& operator=(const Library640&) = delete;
};

} // namespace

TEST_CASE("gpu render: a clear view clears a wider display to its edges") {
    Library640 lib;
    // The frame's clear as a recorder adds it, a view of the whole display with no draws, then a centered view of
    // the whole frame that clears to another colour.
    const auto present_cleared = [] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc clear = anchored(SL_ANCHOR_STRETCH, {}, {1, 0, 0, 1});
        REQUIRE(sl_frame_view(frame, &clear).id != 0);
        const sl_view_desc middle = anchored(SL_ANCHOR_CENTER, {}, {0, 0, 1, 1});
        REQUIRE(sl_frame_view(frame, &middle).id != 0);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    // The pixels of columns [x0, x1) that are not `color`, over every row.
    const auto others = [](const Target& t, uint32_t x0, uint32_t x1, Rgba color) {
        uint32_t count = 0;
        for (uint32_t y = 0; y < 480; ++y)
            for (uint32_t x = x0; x < x1; ++x)
                count += near(t.at(x, y), color, 0) ? 0 : 1;
        return count;
    };
    const Rgba first{255, 0, 0, 255}, second{0, 0, 255, 255};

    // At the logical ratio the centered view covers the clear.
    present_cleared();
    {
        const Target t;
        REQUIRE_EQ(t.width(), 640u);
        CHECK_EQ(others(t, 0, 640, second), 0u);
    }
    // 16 : 9 over 640 x 480 is 854 columns, 107 on each side: the clear reaches both edges, at every row.
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    present_cleared();
    {
        const Target t;
        REQUIRE_EQ(t.width(), 854u);
        CHECK_EQ(others(t, 0, 107, first), 0u);
        CHECK_EQ(others(t, 107, 747, second), 0u);
        CHECK_EQ(others(t, 747, 854, first), 0u);
    }
    // Back at the logical ratio.
    REQUIRE_EQ(sl_render_set_aspect(0, 0), SL_OK);
    present_cleared();
    const Target t;
    REQUIRE_EQ(t.width(), 640u);
    CHECK_EQ(others(t, 0, 640, second), 0u);
}

TEST_CASE("gpu render: a copy of a wider display's whole width, drawn back across it, is the frame it copied") {
    Library640 lib;
    // A gradient across the whole display, its corners apart, under a square in the frame's middle.
    struct Vertex {
        float x, y;
        uint8_t rgba[4];
    };
    const Vertex corners[] = {
        {-1, -1, {255, 255, 255, 255}}, {1, -1, {0, 0, 255, 255}}, {1, 1, {0, 255, 0, 255}}, {-1, 1, {255, 0, 0, 255}}};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute colored[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT2, 0},
                                           {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 8}};
    sl_mesh_desc gradient_desc{};
    gradient_desc.vertex_count = 4;
    gradient_desc.vertex_stride = sizeof(Vertex);
    gradient_desc.attributes = colored;
    gradient_desc.attribute_count = 2;
    gradient_desc.index_count = 6;
    gradient_desc.index_format = SL_INDEX_U16;
    gradient_desc.vertices = corners;
    gradient_desc.indices = indices;
    const sl_mesh gradient = sl_mesh_create(&gradient_desc);
    REQUIRE(gradient.id != 0);
    const sl_mesh square = quad(-0.25f, -0.25f, 0.25f, 0.25f, 0.0f);
    // The whole frame, its texture's top row at the top.
    const sl_vertex_attribute textured_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                       {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const float rect[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                          -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc rect_desc{};
    rect_desc.vertex_count = 6;
    rect_desc.vertex_stride = 20;
    rect_desc.attributes = textured_attributes;
    rect_desc.attribute_count = 2;
    rect_desc.vertices = rect;
    const sl_mesh whole = sl_mesh_create(&rect_desc);
    REQUIRE(whole.id != 0);
    const sl_material opaque = material();

    // A frame copied as RGBA8 from source into a target of the display's columns, then that target drawn in the next
    // frame by a whole-frame rectangle stretched across the display, point sampled: the second frame is the first.
    const auto round_trip = [&](uint32_t columns, sl_rect source) {
        sl_texture_desc texture_desc{};
        texture_desc.width = columns;
        texture_desc.height = 480;
        texture_desc.format = SL_TEXTURE_RGBA8;
        texture_desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture copied = sl_texture_create(&texture_desc);
        REQUIRE(copied.id != 0);

        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc wide = anchored(SL_ANCHOR_STRETCH, {}, {0, 0, 0, 1});
        const sl_view across = sl_frame_view(frame, &wide);
        sl_draw_desc d{};
        d.mesh = gradient;
        d.material = opaque;
        d.color = {1, 1, 1, 1};
        d.anchor = SL_ANCHOR_STRETCH;
        REQUIRE_EQ(sl_frame_draw(frame, across, &d), SL_OK);
        const sl_view_desc middle = view(0);
        const sl_view frame_view = sl_frame_view(frame, &middle);
        draw(frame, frame_view, {square, opaque, {1, 1, 0, 1}});
        sl_copy_desc copy{};
        copy.view = frame_view;
        copy.source = source;
        copy.texture = copied;
        copy.format = SL_COPY_RGBA8;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Target first;
        REQUIRE_EQ(first.width(), columns);
        // The gradient's corners at the display's, the square in the middle.
        CHECK(near(first.at(0, 0), {255, 0, 0, 255}, 8));
        CHECK(near(first.at(columns - 1, 0), {0, 255, 0, 255}, 8));
        CHECK(near(first.at(columns - 1, 479), {0, 0, 255, 255}, 8));
        CHECK_PIXEL(first, columns / 2, 240, 255, 255, 0, 255);

        frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view back = sl_frame_view(frame, &wide);
        sl_texture_binding binding{};
        binding.texture = copied;
        binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
        sl_draw_desc r{};
        r.mesh = whole;
        r.material = opaque;
        r.color = {1, 1, 1, 1};
        r.textures = &binding;
        r.texture_count = 1;
        r.anchor = SL_ANCHOR_STRETCH;
        REQUIRE_EQ(sl_frame_draw(frame, back, &r), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Target second;
        REQUIRE_EQ(second.width(), columns);
        CHECK(first.bytes() == second.bytes());
        sl_texture_release(copied);
    };

    // 16 : 9, 854 columns: the frame's view stands at 107, and the copy reads from 107 columns left of it to the
    // display's right edge.
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    round_trip(854, {-107, 0, 854, 480});
    // 4 : 3, the logical size: the frame's own columns.
    REQUIRE_EQ(sl_render_set_aspect(4, 3), SL_OK);
    round_trip(640, {0, 0, 640, 480});
    sl_render_stats st;
    sl_render_get_stats(&st);
    CHECK_EQ(st.problems, 0u);
}

TEST_CASE("gpu render: a frame whose copy no present shows is drawn unpresented, and its copy reads its picture") {
    // Frame X draws a red square and a green triangle in its lower-left corner over blue, and copies its view into a
    // copy target. Frame Y draws that target across the whole frame, point sampled, and copies nothing. Each run, in a
    // fresh library at the render scale `scale` asks for its first present, submits X, then each Y, presenting at
    // alpha 1 where `presented` says, and the last frame always.
    struct Run {
        std::vector<uint8_t> picture;
        uint64_t drawn_unpresented;
        uint64_t problems;
    };
    const auto run = [](std::initializer_list<bool> presented, uint32_t scale) {
        Library lib;
        if (scale != 1)
            REQUIRE_EQ(sl_render_set_scale(scale), SL_OK);
        const sl_mesh square = quad(-0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
        const float corner[] = {-1, -1, 0.25f, -0.25f, -1, 0.25f, -1, -0.25f, 0.25f};
        const sl_mesh triangle = mesh(corner, 3);
        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        // The whole frame, its texture's top row at the top.
        const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                                  -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = 20;
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = 2;
        mesh_desc.vertices = vertices;
        const sl_mesh whole = sl_mesh_create(&mesh_desc);
        REQUIRE(whole.id != 0);
        const sl_material opaque = material();
        sl_texture_desc texture_desc{};
        texture_desc.width = texture_desc.height = size;
        texture_desc.format = SL_TEXTURE_RGBA8;
        texture_desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture copied = sl_texture_create(&texture_desc);
        REQUIRE(copied.id != 0);

        bool first = true;
        for (const bool shown : presented) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc desc = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 1, 1});
            const sl_view v = sl_frame_view(frame, &desc);
            if (first) {
                draw(frame, v, {square, opaque, {1, 0, 0, 1}});
                draw(frame, v, {triangle, opaque, {0, 1, 0, 1}});
                sl_copy_desc copy{};
                copy.view = v;
                copy.texture = copied;
                copy.format = SL_COPY_RGBA8;
                REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
            } else {
                sl_texture_binding binding{};
                binding.texture = copied;
                binding.sampler.min_filter = binding.sampler.mag_filter = SL_FILTER_NEAREST;
                sl_draw_desc d{};
                d.mesh = whole;
                d.material = opaque;
                d.color = {1, 1, 1, 1};
                d.textures = &binding;
                d.texture_count = 1;
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            if (shown)
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            first = false;
        }
        const Target t;
        sl_render_stats st;
        sl_render_get_stats(&st);
        sl_texture_release(copied);
        return Run{t.bytes(), st.frames_drawn_unpresented, st.problems};
    };
    // The picture, as X drew it at the scale: no part of it black.
    const auto is_x = [](const std::vector<uint8_t>& bytes, uint32_t scale) {
        const uint32_t width = size * scale;
        const auto at = [&](uint32_t x, uint32_t y) {
            const uint8_t* p = &bytes[(size_t{y} * scale * width + size_t{x} * scale) * 4];
            return Rgba{p[0], p[1], p[2], p[3]};
        };
        return bytes.size() == size_t{width} * width * 4 && near(at(32, 32), {255, 0, 0, 255}) &&
               near(at(2, 61), {0, 255, 0, 255}) && near(at(61, 2), {0, 0, 255, 255}) &&
               near(at(2, 2), {0, 0, 255, 255}) && near(at(61, 61), {0, 0, 255, 255});
    };

    const Run both = run({true, true}, 1);
    CHECK(is_x(both.picture, 1));
    CHECK_EQ(both.drawn_unpresented, 0u);
    CHECK_EQ(both.problems, 0u);

    // X is replaced unpresented: the present that blends from it draws it first.
    const Run replaced = run({false, true}, 1);
    CHECK(replaced.picture == both.picture);
    CHECK_EQ(replaced.drawn_unpresented, 1u);
    CHECK_EQ(replaced.problems, 0u);

    // X is replaced at the third submit, which draws it.
    const Run at_submit = run({false, false, true}, 1);
    CHECK(at_submit.picture == both.picture);
    CHECK_EQ(at_submit.drawn_unpresented, 1u);
    CHECK_EQ(at_submit.problems, 0u);

    // At a scale the first present makes the target at, the present that blends from X makes it before it draws X,
    // so X's copy holds the picture X's own present would have drawn, its triangle's edge at the scale's pixels.
    const Run scaled = run({true, true}, 2);
    CHECK(is_x(scaled.picture, 2));
    CHECK_EQ(scaled.drawn_unpresented, 0u);
    CHECK_EQ(scaled.problems, 0u);
    const Run scaled_replaced = run({false, true}, 2);
    CHECK(scaled_replaced.picture == scaled.picture);
    CHECK_EQ(scaled_replaced.drawn_unpresented, 1u);
    CHECK_EQ(scaled_replaced.problems, 0u);
}

TEST_CASE("gpu render: a dither's pattern starts at the logical frame") {
    Library640 lib;
    // A clip-space square in one constant colour whose three channels each fall between two of RGBA6's steps, so
    // the dither's 2 x 2 pattern shows in every pixel.
    const float corners[] = {-1, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, -1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
    const sl_vertex_attribute attribute{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
    sl_mesh_desc mesh_desc{};
    mesh_desc.vertex_count = 6;
    mesh_desc.vertex_stride = 12;
    mesh_desc.attributes = &attribute;
    mesh_desc.attribute_count = 1;
    mesh_desc.vertices = corners;
    const sl_mesh square = sl_mesh_create(&mesh_desc);
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR_ZERO;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    combiner.output = SL_COMBINER_OUTPUT_RGBA6_DITHER;
    sl_material_desc material_desc{};
    material_desc.combiner = &combiner;
    const sl_material dithered = sl_material_create(&material_desc);
    REQUIRE((square.id != 0 && dithered.id != 0));
    sl_combiner_params params{};
    params.konst[0][0] = 201;
    params.konst[0][1] = 102;
    params.konst[0][2] = 51;
    params.konst[0][3] = 255;
    // The square, at an anchor of its own, in one view of the whole frame at an anchor, as the main target reads back.
    const auto drawn = [&](sl_anchor anchor, sl_anchor draw_anchor) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = anchored(anchor, {}, {0, 0, 0, 1});
        const sl_view v = sl_frame_view(frame, &desc);
        REQUIRE(v.id != 0);
        sl_draw_desc d{};
        d.mesh = square;
        d.material = dithered;
        d.combiner_params = &params;
        d.anchor = draw_anchor;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return Target();
    };

    // At the logical ratio the pattern is Dolphin's, from the frame's first pixel: 0 and 2 added along the first row
    // and 3 and 1 along the second, so each pixel differs from the next one along its row and from the one below it.
    const Rgba even{199, 101, 48, 255}, odd{203, 101, 52, 255};
    const Target logical = drawn(SL_ANCHOR_CENTER, SL_ANCHOR_CENTER);
    REQUIRE_EQ(logical.width(), 640u);
    CHECK(near(logical.at(0, 0), even, 0));
    CHECK(near(logical.at(1, 0), odd, 0));
    CHECK(near(logical.at(0, 1), Rgba{203, 105, 52, 255}, 0));
    CHECK(near(logical.at(1, 1), Rgba{199, 101, 52, 255}, 0));
    uint32_t flat = 0;
    for (uint32_t y = 0; y + 1 < 480; ++y)
        for (uint32_t x = 0; x + 1 < 640; ++x)
            flat += near(logical.at(x, y), logical.at(x + 1, y), 0) || near(logical.at(x, y), logical.at(x, y + 1), 0);
    CHECK_EQ(flat, 0u);

    // 16 : 9 over 640 x 480 puts the frame 107 columns in, an odd count. The frame's pixels are still the logical
    // ratio's: in a centered view; in a stretched one, where the square keeps its shape in the middle; and in a
    // stretched one with the square stretched to the display's edges, the pattern running on from the frame's.
    const auto moved = [&](const Target& wide) {
        uint32_t count = 0;
        for (uint32_t y = 0; y < 480; ++y)
            for (uint32_t x = 0; x < 640; ++x)
                count += near(wide.at(107 + x, y), logical.at(x, y), 0) ? 0 : 1;
        return count;
    };
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    const sl_anchor cases[][2] = {{SL_ANCHOR_CENTER, SL_ANCHOR_CENTER},
                                  {SL_ANCHOR_STRETCH, SL_ANCHOR_CENTER},
                                  {SL_ANCHOR_STRETCH, SL_ANCHOR_STRETCH}};
    for (const auto& c : cases) {
        const Target wide = drawn(c[0], c[1]);
        REQUIRE_EQ(wide.width(), 854u);
        CHECK_EQ(moved(wide), 0u);
        const bool edges = c[1] == SL_ANCHOR_STRETCH;
        CHECK(near(wide.at(106, 0), edges ? odd : black, 0));
        CHECK(near(wide.at(0, 0), edges ? odd : black, 0));
        CHECK(near(wide.at(747, 0), edges ? even : black, 0));
        CHECK(near(wide.at(853, 0), edges ? even : black, 0));
    }
    REQUIRE_EQ(sl_render_set_aspect(0, 0), SL_OK);
}

TEST_CASE("gpu render: the main target's layout") {
    sl_target_layout layout{};
    CHECK_EQ(sl_render_get_target_layout(&layout), SL_ERROR_NOT_INITIALIZED);
    {
        Library640 lib(SL_RENDER_SINK_NULL);
        CHECK_EQ(sl_render_get_target_layout(&layout), SL_ERROR_UNSUPPORTED);
    }
    Library640 lib;
    CHECK_EQ(sl_render_get_target_layout(nullptr), SL_ERROR_INVALID_ARGUMENT);
    // The layout, and the target's size its product.
    const auto check = [](uint32_t added_columns, uint32_t scale) {
        sl_target_layout l{};
        REQUIRE_EQ(sl_render_get_target_layout(&l), SL_OK);
        CHECK_EQ(l.width, 640u);
        CHECK_EQ(l.height, 480u);
        CHECK_EQ(l.added_columns, added_columns);
        CHECK_EQ(l.scale, scale);
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        CHECK_EQ(w, (l.width + l.added_columns) * l.scale);
        CHECK_EQ(h, l.height * l.scale);
    };
    const auto present_once = [] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc v = view();
        sl_frame_view(frame, &v);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    check(0, 1); // init's, before the first present
    present_once();
    check(0, 1);
    // A ratio and a scale are the next present's, not before it.
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    check(0, 1);
    present_once();
    check(214, 1);
    REQUIRE_EQ(sl_render_set_aspect(21, 9), SL_OK);
    check(214, 1);
    present_once();
    check(480, 1);
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK);
    check(480, 1);
    present_once();
    check(480, 2);
    REQUIRE_EQ(sl_render_set_aspect(0, 0), SL_OK);
    present_once();
    check(0, 2);
}

namespace {

// sl_init and sl_render_init on the GPU sink at width x height and a render scale, hashing frames, for the draw
// scale's cases that name a GameCube frame's pixels.
class LibraryAt {
  public:
    LibraryAt(uint32_t width, uint32_t height, uint32_t scale) {
        sl_init_desc init{};
        init.app_name = "gpu-render-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = width;
        desc.height = height;
        desc.flags = SL_RENDER_HASH_FRAMES;
        desc.render_scale = scale;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~LibraryAt() { sl_shutdown(); }
    LibraryAt(const LibraryAt&) = delete;
    LibraryAt& operator=(const LibraryAt&) = delete;
};

// The draw scale the latest present drew at, in the layout and the stats, and the region it drew at the top-left.
void check_drawn(uint32_t draw_scale, uint32_t width, uint32_t height) {
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.draw_scale, draw_scale);
    CHECK_EQ(layout.drawn_width, width);
    CHECK_EQ(layout.drawn_height, height);
    sl_render_stats stats{};
    sl_render_get_stats(&stats);
    CHECK_EQ(stats.draw_scale, draw_scale);
}

// The pixels of a target in [x0, x1) x [y0, y1) that are exactly `color`.
uint32_t exactly(const Target& t, uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, Rgba color) {
    uint32_t n = 0;
    for (uint32_t y = y0; y < y1; ++y)
        for (uint32_t x = x0; x < x1; ++x)
            n += near(t.at(x, y), color, 0) ? 1 : 0;
    return n;
}

// A full-target mesh with texture coordinates, the texture's top row at the top.
sl_mesh textured_mesh() {
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                              -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    sl_mesh_desc desc{};
    desc.vertex_count = 6;
    desc.vertex_stride = 20;
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.vertices = vertices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

const Rgba blue8{0, 0, 255, 255}, green8{0, 255, 0, 255}, red8{255, 0, 0, 255}, white8{255, 255, 255, 255};

} // namespace

TEST_CASE("gpu render: below the render scale the frame is drawn in the target's top-left, and hashes the same") {
    LibraryAt lib(640, 480, 2);
    const Quadrants quadrants;
    quadrants.present(640, 480);
    check_drawn(32, 1280, 960);
    const uint64_t hash = sl_render_frame_hash();
    const Target ceiling;
    // A draw scale is the next present's.
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    check_drawn(32, 1280, 960);
    quadrants.present(640, 480);
    CHECK_EQ(sl_render_frame_hash(), hash);
    check_drawn(24, 960, 720);
    {
        // 1.5 pixels a logical pixel in the top-left 960 x 720 of the 1280 x 960 target: the corner's viewport is
        // columns [480, 960) and rows [0, 360), its right half drawn white from column 720; the scissor columns
        // [0, 480) and rows [360, 720).
        const Target t;
        REQUIRE_EQ(t.width(), 1280u);
        CHECK_PIXEL(t, 479, 0, 0, 0, 255, 255);
        CHECK_PIXEL(t, 480, 0, 255, 0, 0, 255);
        CHECK_PIXEL(t, 719, 0, 255, 0, 0, 255);
        CHECK_PIXEL(t, 720, 0, 255, 255, 255, 255);
        CHECK_PIXEL(t, 959, 359, 255, 255, 255, 255);
        CHECK_PIXEL(t, 959, 360, 0, 0, 255, 255);
        CHECK_PIXEL(t, 479, 360, 0, 255, 0, 255);
        CHECK_PIXEL(t, 480, 360, 0, 0, 255, 255);
        CHECK_PIXEL(t, 0, 719, 0, 255, 0, 255);
        CHECK_PIXEL(t, 0, 359, 0, 0, 255, 255);
        CHECK_PIXEL(t, 960, 0, 0, 0, 0, 255);
        CHECK_PIXEL(t, 0, 720, 0, 0, 0, 255);
        CHECK_PIXEL(t, 1279, 959, 0, 0, 0, 255);
        // Every pixel of the region is one of the four, in the areas above, and every one past it black.
        CHECK_EQ(exactly(t, 0, 0, 960, 720, red8), 240u * 360u);
        CHECK_EQ(exactly(t, 0, 0, 960, 720, white8), 240u * 360u);
        CHECK_EQ(exactly(t, 0, 0, 960, 720, green8), 480u * 360u);
        CHECK_EQ(exactly(t, 0, 0, 960, 720, blue8), 960u * 720u - 4u * 240u * 360u);
        CHECK_EQ(exactly(t, 0, 0, 1280, 960, black), 1280u * 960u - 960u * 720u);
    }

    // Held to the render scale's at each present: above it the ceiling, and a render scale set later moves it.
    REQUIRE_EQ(sl_render_set_draw_scale(40), SL_OK);
    quadrants.present(640, 480);
    check_drawn(32, 1280, 960);
    CHECK(Target().bytes() == ceiling.bytes());
    REQUIRE_EQ(sl_render_set_scale(3), SL_OK);
    quadrants.present(640, 480);
    check_drawn(40, 1600, 1200);
    CHECK_EQ(sl_render_frame_hash(), hash);
    {
        // 2.5 pixels a logical pixel in the top-left 1600 x 1200 of 1920 x 1440.
        const Target t;
        REQUIRE_EQ(t.width(), 1920u);
        CHECK_PIXEL(t, 799, 0, 0, 0, 255, 255);
        CHECK_PIXEL(t, 800, 0, 255, 0, 0, 255);
        CHECK_PIXEL(t, 1200, 599, 255, 255, 255, 255);
        CHECK_PIXEL(t, 1200, 600, 0, 0, 255, 255);
        CHECK_PIXEL(t, 1600, 0, 0, 0, 0, 255);
        CHECK_PIXEL(t, 0, 1200, 0, 0, 0, 255);
    }
    REQUIRE_EQ(sl_render_set_scale(1), SL_OK);
    quadrants.present(640, 480);
    check_drawn(16, 640, 480);
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK);
    REQUIRE_EQ(sl_render_set_draw_scale(0), SL_OK);
    quadrants.present(640, 480);
    check_drawn(32, 1280, 960);
    CHECK(Target().bytes() == ceiling.bytes());
}

TEST_CASE("gpu render: below the render scale views, scissors and clears land on the drawn region's pixels") {
    LibraryAt lib(640, 480, 2);
    const sl_material opaque = material();
    REQUIRE_EQ(sl_render_set_draw_scale(20), SL_OK);
    {
        // 1.25 pixels a logical pixel. A scissor's edges go outward to whole pixels: logical [3, 5) is
        // [3.75, 6.25), so pixels [3, 7) cleared green. A viewport's edges are where they fall, and its draw covers
        // the pixels whose centers it covers: [4, 6) white.
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc blue = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 1, 1});
        sl_frame_view(frame, &blue);
        sl_view_desc scissored = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
        scissored.scissor = {3, 3, 2, 2};
        sl_frame_view(frame, &scissored);
        sl_view_desc small = view(0);
        small.viewport = {3, 3, 2, 2, 0, 1};
        draw(frame, sl_frame_view(frame, &small), {fullscreen(), opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    check_drawn(20, 800, 600);
    {
        const Target t;
        const Rgba from_2[] = {blue8, green8, white8, white8, green8, blue8};
        for (uint32_t i = 0; i < 6; ++i) {
            CHECK(near(t.at(2 + i, 4), from_2[i], 0));
            CHECK(near(t.at(4, 2 + i), from_2[i], 0));
        }
        CHECK_PIXEL(t, 799, 599, 0, 0, 255, 255);
        CHECK_PIXEL(t, 800, 0, 0, 0, 0, 255);
        CHECK_PIXEL(t, 0, 600, 0, 0, 0, 255);
    }

    // At 16 : 9 the display is 854 columns, drawn in 1067.5 pixels to the nearest, 1068: 534 for each 427. The
    // centered frame begins at column 107, pixel 133.81, and ends at 747, 934.19, so its clear covers pixels
    // [134, 934) and its draw over the left half [134, 534). A stretched view's scissor at logical column 320 is
    // display columns [427, 428.33), pixels [534, 535.67) outward to [534, 536), and rows [400, 480) are [500, 600).
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc wide = anchored(SL_ANCHOR_STRETCH, {}, {0, 0, 1, 1});
        sl_frame_view(frame, &wide);
        const sl_view_desc middle = anchored(SL_ANCHOR_CENTER, {}, {1, 0, 0, 1});
        draw(frame, sl_frame_view(frame, &middle), {quad(-1.0f, -1.0f, 0.0f, 1.0f, 0.5f), opaque});
        sl_view_desc strip = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
        strip.anchor = SL_ANCHOR_STRETCH;
        strip.scissor = {320, 400, 1, 80};
        sl_frame_view(frame, &strip);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    check_drawn(20, 1068, 600);
    const Target t;
    REQUIRE_EQ(t.width(), 1708u);
    const struct {
        uint32_t x, y;
        Rgba color;
    } expected[] = {
        {0, 100, blue8},    {133, 100, blue8},  {134, 100, white8}, {533, 100, white8}, {534, 100, red8},
        {933, 100, red8},   {934, 100, blue8},  {1067, 100, blue8}, {1068, 100, black}, {533, 550, white8},
        {534, 550, green8}, {535, 550, green8}, {536, 550, red8},   {534, 499, red8},   {534, 500, green8},
        {134, 599, white8}, {134, 600, black},  {1707, 959, black},
    };
    for (const auto& e : expected) {
        const Rgba p = t.at(e.x, e.y);
        if (!near(p, e.color, 0))
            std::fprintf(stderr, "(%u, %u) is (%d, %d, %d, %d)\n", e.x, e.y, p.r, p.g, p.b, p.a);
        CHECK(near(p, e.color, 0));
    }
}

TEST_CASE("gpu render: copies below the render scale read the drawn region, at their own size") {
    Library lib(SL_RENDER_SINK_GPU, "", 2);
    const sl_material opaque = material();
    const sl_mesh textured = textured_mesh();
    const auto copy_target = [](uint32_t side) {
        sl_texture_desc desc{};
        desc.width = desc.height = side;
        desc.format = SL_TEXTURE_RGBA8;
        desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture t = sl_texture_create(&desc);
        REQUIRE(t.id != 0);
        return t;
    };
    const sl_texture whole = copy_target(size), half = copy_target(size / 2), corner = copy_target(size / 2),
                     depth = copy_target(size);
    // The texture drawn over the whole target, and the target read back.
    const auto shown = [&](sl_texture texture) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        sl_texture_binding binding{};
        binding.texture = texture;
        sl_draw_desc d{};
        d.mesh = textured;
        d.material = opaque;
        d.color = {1, 1, 1, 1};
        d.textures = &binding;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, sl_frame_view(frame, &full), &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return Target();
    };
    // A red view, then its right half by viewport cleared green, copied whole after it.
    const auto present_split = [&] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc red = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {1, 0, 0, 1});
        sl_frame_view(frame, &red);
        sl_view_desc right = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
        right.viewport = {32, 0, 32, 64, 0, 1};
        sl_copy_desc copy{};
        copy.view = sl_frame_view(frame, &right);
        copy.texture = whole;
        copy.format = SL_COPY_RGBA8;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    // A view cleared green at depth 0.75, copied whole, halved, from its bottom-right quarter and of its depth.
    const auto copy_flat = [&] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc green = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 1, 0, 1});
        green.clear_depth = 0.75f;
        sl_copy_desc copy{};
        copy.view = sl_frame_view(frame, &green);
        copy.format = SL_COPY_RGBA8;
        copy.texture = whole;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        copy.texture = half;
        copy.flags = SL_COPY_FLAG_HALF;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        copy.texture = corner;
        copy.flags = 0;
        copy.source = {32, 32, 32, 32};
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        copy.texture = depth;
        copy.flags = SL_COPY_FLAG_DEPTH;
        copy.source = {};
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };

    // At the ceiling, by default or asked, or asked above it, the same target and the same copy.
    present_split();
    check_drawn(32, 128, 128);
    const Target split;
    const Target split_shown = shown(whole);
    for (const uint32_t n : {32u, 256u}) {
        REQUIRE_EQ(sl_render_set_draw_scale(n), SL_OK);
        present_split();
        check_drawn(32, 128, 128);
        CHECK(Target().bytes() == split.bytes());
        CHECK(shown(whole).bytes() == split_shown.bytes());
    }
    REQUIRE_EQ(sl_render_set_draw_scale(0), SL_OK);

    const sl_texture flat[] = {whole, half, corner, depth};
    copy_flat();
    std::vector<Target> at_ceiling;
    for (const sl_texture t : flat)
        at_ceiling.push_back(shown(t));
    CHECK_PIXEL(at_ceiling[0], 64, 64, 0, 255, 0, 255);
    CHECK_PIXEL(at_ceiling[2], 127, 127, 0, 255, 0, 255);
    CHECK_PIXEL(at_ceiling[3], 0, 0, 191, 255, 255, 255); // 0.75 is 0xBFFFFF of 24 bits
    CHECK_PIXEL(at_ceiling[3], 127, 127, 191, 255, 255, 255);
    // At 20 sixteenths the region is the top-left 80 x 80 of the 128 x 128 target and black past it. Each copy reads
    // the region alone, so holds what it held at the ceiling, color and depth.
    REQUIRE_EQ(sl_render_set_draw_scale(20), SL_OK);
    copy_flat();
    check_drawn(20, 80, 80);
    REQUIRE_EQ(sl_render_set_draw_scale(0), SL_OK);
    for (size_t i = 0; i < std::size(flat); ++i)
        CHECK(shown(flat[i]).bytes() == at_ceiling[i].bytes());

    // At 24, 0.75 of a drawn pixel a texel: the split at drawn column 48 reads as a linear blend in the texels whose
    // samples straddle it. Texel 63 samples drawn column 47.625, an eighth of the way into column 48's green, and
    // texel 64 48.375, seven eighths; the copy's own texels are shown a target pixel each.
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    present_split();
    check_drawn(24, 96, 96);
    REQUIRE_EQ(sl_render_set_draw_scale(0), SL_OK);
    const Target blended = shown(whole);
    for (const uint32_t y : {0u, 64u, 127u}) {
        CHECK_PIXEL(blended, 0, y, 255, 0, 0, 255);
        CHECK_PIXEL(blended, 62, y, 255, 0, 0, 255);
        CHECK(near(blended.at(63, y), {223, 32, 0, 255}, 2));
        CHECK(near(blended.at(64, y), {32, 223, 0, 255}, 2));
        CHECK_PIXEL(blended, 65, y, 0, 255, 0, 255);
        CHECK_PIXEL(blended, 127, y, 0, 255, 0, 255);
    }
    for (const sl_texture t : flat)
        sl_texture_release(t);
    present(view(), {});
}

TEST_CASE("gpu render: motion vectors below the render scale are in the drawn region's pixels") {
    Library lib(SL_RENDER_SINK_GPU, "", 2, SL_RENDER_MOTION_VECTORS);
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    const sl_mesh small = quad(-0.1f, -0.1f, 0.1f, 0.1f, 0.5f);
    const sl_material opaque = material();
    for (const Vec3 at : {Vec3{-0.5f, 0.0f, 0.0f}, Vec3{0.5f, 0.5f, 0.0f}}) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const Mat34 world = Mat34::from_translation(at);
        draw(frame, sl_frame_view(frame, &full), {small, opaque, {1, 1, 1, 1}, sl_xform_set(frame, 7, &world, 0)});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    check_drawn(24, 96, 96);
    // From logical (16, 32) to (48, 16), at 1.5 pixels a logical pixel drawn (24, 48) to (72, 24).
    const uint32_t side = size * 2;
    std::vector<float> motion(size_t{side} * side * 2);
    REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
    const auto moved = [&](uint32_t x, uint32_t y, float mx, float my) {
        const float* m = &motion[(size_t{y} * side + x) * 2];
        return std::fabs(m[0] - mx) < 0.05f && std::fabs(m[1] - my) < 0.05f;
    };
    CHECK_PIXEL(Target(), 72, 24, 255, 255, 255, 255);
    CHECK(moved(72, 24, -48.0f, 24.0f));
    CHECK(moved(10, 10, 0.0f, 0.0f));
    CHECK(moved(100, 100, 0.0f, 0.0f)); // past the region
}

TEST_CASE("gpu render: the draw scale and dynamic resolution are checked") {
    Library lib(SL_RENDER_SINK_GPU, "", 2);
    for (const uint32_t n : {1u, 15u, 257u})
        CHECK_EQ(sl_render_set_draw_scale(n), SL_ERROR_INVALID_ARGUMENT);
    for (const uint32_t n : {16u, 256u, 0u})
        CHECK_EQ(sl_render_set_draw_scale(n), SL_OK);
    CHECK_EQ(sl_render_set_dynamic_resolution(10'000'000'001), SL_ERROR_INVALID_ARGUMENT);
    // Each of SDL 3.4's backends queries fences without a lock its submits take.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(10'000'000'000), SL_OK);
    // While it is on the draw scale is its own.
    CHECK_EQ(sl_render_set_draw_scale(24), SL_ERROR_BUSY);
    CHECK_EQ(sl_render_set_draw_scale(0), SL_ERROR_BUSY);
    REQUIRE_EQ(sl_render_set_dynamic_resolution(0), SL_OK);
    CHECK_EQ(sl_render_set_draw_scale(24), SL_OK);
    present_quadrants();
    check_drawn(24, 96, 96);
}

TEST_CASE("gpu render: dynamic resolution lowers the draw scale while presents take longer than the target") {
    Library lib(SL_RENDER_SINK_GPU, "", 2);
    const Quadrants quadrants;
    quadrants.present();
    const Target off;
    const uint64_t hash = sl_render_frame_hash();
    const auto stats = [] {
        sl_render_stats s{};
        sl_render_get_stats(&s);
        return s;
    };
    // Presents until `done`, at most `most` times, a millisecond apart so that the clock finds its fences; how
    // many it took, past `most` when never.
    const auto present_until = [&stats, &quadrants](uint32_t most, bool (*done)(const sl_render_stats&)) {
        for (uint32_t i = 1; i <= most; ++i) {
            quadrants.present();
            if (done(stats()))
                return i;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return most + 1;
    };

    // A target of 10 s: every present is under L, and the draw scale stays at the ceiling.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(10'000'000'000), SL_OK);
    CHECK(present_until(100, [](const sl_render_stats& st) { return st.presents_timed > 0; }) <= 100u);
    sl_render_stats s = stats();
    CHECK_EQ(s.presents_over, 0u);
    CHECK_EQ(s.resolution_target_ns, uint64_t{10'000'000'000});
    CHECK_EQ(s.draw_scale, 32u);
    CHECK_EQ(s.draw_scale_changes, 0u);
    CHECK(Target().bytes() == off.bytes());
    CHECK_EQ(sl_render_frame_hash(), hash);

    // 1 ns: every present is over H, 0, and two in a row lower it to the floor, 1x, drawn in the top-left 64 x 64.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(1), SL_OK);
    CHECK(present_until(30, [](const sl_render_stats& st) { return st.draw_scale == 16; }) <= 30u);
    s = stats();
    CHECK(s.draw_scale_changes >= 1u);
    CHECK(s.presents_over > 0u);
    CHECK_EQ(s.resolution_target_ns, uint64_t{1});
    check_drawn(16, 64, 64);
    CHECK_EQ(sl_render_frame_hash(), hash);
    {
        const Target t;
        CHECK_PIXEL(t, 8, 8, 0, 0, 255, 255);
        CHECK_PIXEL(t, 40, 8, 255, 0, 0, 255);
        CHECK_PIXEL(t, 56, 8, 255, 255, 255, 255);
        CHECK_PIXEL(t, 8, 48, 0, 255, 0, 255);
        CHECK_PIXEL(t, 64, 0, 0, 0, 0, 255);
        CHECK_PIXEL(t, 127, 127, 0, 0, 0, 255);
    }

    // Back to 10 s: 32 reports in a row under L raise it to the ceiling in one step.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(10'000'000'000), SL_OK);
    const uint64_t changes = stats().draw_scale_changes;
    CHECK(present_until(40, [](const sl_render_stats& st) { return st.draw_scale == 32; }) <= 40u);
    CHECK_EQ(stats().draw_scale_changes, changes + 1);
    CHECK(Target().bytes() == off.bytes());

    // Off: the ceiling, and once the reports in flight are taken nothing more is timed.
    REQUIRE_EQ(sl_render_set_dynamic_resolution(0), SL_OK);
    quadrants.present();
    s = stats();
    CHECK_EQ(s.resolution_target_ns, uint64_t{0});
    CHECK_EQ(s.draw_scale, 32u);
    quadrants.present();
    quadrants.present();
    CHECK_EQ(stats().presents_timed, s.presents_timed);
    CHECK(Target().bytes() == off.bytes());
}

TEST_CASE("gpu render: 2D views stand at the display's edges and scale about their anchors") {
    Library640 lib;
    REQUIRE_EQ(sl_render_set_aspect(21, 9), SL_OK); // 1120 columns
    const sl_material opaque = material();
    // Rectangles of 80 columns by 60 rows of a view's frame.
    const sl_mesh bottom_left = quad(-1.0f, -1.0f, -0.75f, -0.75f, 0.5f);   // columns 0 to 80, rows 420 to 480
    const sl_mesh top_right = quad(0.75f, 0.75f, 1.0f, 1.0f, 0.5f);         // columns 560 to 640, rows 0 to 60
    const sl_mesh middle = quad(-0.125f, -0.125f, 0.125f, 0.125f, 0.5f);    // columns 280 to 360, rows 210 to 270
    const sl_mesh bottom_right = quad(0.75f, -1.0f, 1.0f, -0.75f, 0.5f);    // columns 560 to 640, rows 420 to 480
    const sl_mesh middle_left = quad(-1.0f, -0.125f, -0.75f, 0.125f, 0.5f); // columns 0 to 80, rows 210 to 270
    const uint32_t left_bottom = SL_ANCHOR_LEFT | SL_ANCHOR_BOTTOM, right_top = SL_ANCHOR_RIGHT | SL_ANCHOR_TOP;
    const Rgba green{0, 255, 0, 255}, blue{0, 0, 255, 255}, red{255, 0, 0, 255}, yellow{255, 255, 0, 255};
    const Rgba white{255, 255, 255, 255};

    const auto present_views = [&] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        // A view of the world, stretched, which clears the display, with HUD drawn in it: white.
        const sl_view_desc world = anchored(SL_ANCHOR_STRETCH, {}, {0.5f, 0.5f, 0.5f, 1});
        const sl_view w = sl_frame_view(frame, &world);
        sl_draw_desc hud{};
        hud.mesh = middle_left;
        hud.material = opaque;
        hud.color = {1, 1, 1, 1};
        hud.anchor = static_cast<sl_anchor>(left_bottom);
        REQUIRE_EQ(sl_frame_draw(frame, w, &hud), SL_OK);
        // Three views of the 2D, green, blue and red, and a right view that is not: yellow.
        const struct {
            uint32_t anchor, flags;
            sl_mesh mesh;
            sl_vec4 color;
        } views[] = {{left_bottom, SL_VIEW_2D, bottom_left, {0, 1, 0, 1}},
                     {right_top, SL_VIEW_2D, top_right, {0, 0, 1, 1}},
                     {SL_ANCHOR_CENTER, SL_VIEW_2D, middle, {1, 0, 0, 1}},
                     {SL_ANCHOR_RIGHT, 0, bottom_right, {1, 1, 0, 1}}};
        for (const auto& v : views) {
            sl_view_desc desc = view(v.flags);
            desc.anchor = static_cast<sl_anchor>(v.anchor);
            const sl_view id = sl_frame_view(frame, &desc);
            REQUIRE(id.id != 0);
            draw(frame, id, {v.mesh, opaque, v.color});
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    struct Box {
        uint32_t x0, y0, x1, y1;
    };
    // The target's pixels that are `color` outside the box, or are not inside it.
    const auto misplaced = [](const Target& t, Rgba color, Box box) {
        uint32_t count = 0;
        for (uint32_t y = 0; y < 480; ++y)
            for (uint32_t x = 0; x < t.width(); ++x) {
                const bool inside = x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1;
                count += near(t.at(x, y), color, 0) != inside;
            }
        return count;
    };
    // What the latest present drew, each colour in its box and nowhere else, and the layout it left.
    const auto check = [&](Box green_at, Box blue_at, Box red_at, Box white_at, uint32_t scale) {
        const Target t;
        REQUIRE_EQ(t.width(), 1120u);
        CHECK_EQ(misplaced(t, green, green_at), 0u);
        CHECK_EQ(misplaced(t, blue, blue_at), 0u);
        CHECK_EQ(misplaced(t, red, red_at), 0u);
        CHECK_EQ(misplaced(t, white, white_at), 0u);
        CHECK_EQ(misplaced(t, yellow, {1040, 420, 1120, 480}), 0u); // not 2D: against the display's edge, always
        sl_target_layout layout{};
        REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
        CHECK_EQ(layout.added_columns, 480u);
        CHECK_EQ(layout.ui_scale, scale);
    };

    // At 100 every view and the draw stand at the display's edges, as a view that is not 2D does, and the
    // centered 2D in its middle.
    present_views();
    check({0, 420, 80, 480}, {1040, 0, 1120, 60}, {520, 210, 600, 270}, {0, 210, 80, 270}, 100);

    // At half size, from the next present, each is drawn toward what its anchor holds: the display's bottom left
    // corner, its top right, its middle, and for the draw the display's left edge and the view's bottom row.
    REQUIRE_EQ(sl_render_set_ui_scale(50), SL_OK);
    check({0, 420, 80, 480}, {1040, 0, 1120, 60}, {520, 210, 600, 270}, {0, 210, 80, 270}, 100);
    present_views();
    check({0, 450, 40, 480}, {1080, 0, 1120, 30}, {540, 225, 580, 255}, {0, 345, 40, 375}, 50);

    // Refused, with nothing changed: a scale outside 50 to 150.
    CHECK_EQ(sl_render_set_ui_scale(49), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_set_ui_scale(151), SL_ERROR_INVALID_ARGUMENT);
    present_views();
    check({0, 450, 40, 480}, {1080, 0, 1120, 30}, {540, 225, 580, 255}, {0, 345, 40, 375}, 50);

    // At 150 the corners grow about the display's corners, the views' and the draw's, while the centered 2D stays
    // at the game's size.
    REQUIRE_EQ(sl_render_set_ui_scale(150), SL_OK);
    present_views();
    check({0, 390, 120, 480}, {1000, 0, 1120, 90}, {520, 210, 600, 270}, {0, 75, 120, 165}, 150);

    // 100 is the game's size again.
    REQUIRE_EQ(sl_render_set_ui_scale(100), SL_OK);
    present_views();
    check({0, 420, 80, 480}, {1040, 0, 1120, 60}, {520, 210, 600, 270}, {0, 210, 80, 270}, 100);
}

TEST_CASE("gpu render: an edges view's rule reaches the display's edges, and the rest is the plain 2D view's") {
    // A centered view of the game's 2D on a 21:9 display, with SL_VIEW_EDGES or without, over a stretched view that
    // clears grey: a rule the frame's width, 640 columns by rows 96 to 98, and a quad at columns 270 to 370 by rows 200
    // to 280, each drawn by a combiner of its constant color, red and blue, through specialized shaders.
    const auto run = [](bool edges, uint32_t scale) {
        Library640 lib;
        REQUIRE_EQ(sl_render_set_aspect(21, 9), SL_OK); // 1120 columns
        specialize();
        REQUIRE_EQ(sl_render_set_ui_scale(scale), SL_OK);
        const sl_material konst = konst_material();
        const sl_mesh rule = quad(-1.0f, 1.0f - 98.0f / 240.0f, 1.0f, 1.0f - 96.0f / 240.0f, 0.5f);
        const sl_mesh box = quad(270.0f / 320.0f - 1.0f, -1.0f / 6.0f, 370.0f / 320.0f - 1.0f, 1.0f / 6.0f, 0.5f);
        sl_combiner_params red{}, blue{};
        red.konst[0][0] = 255;
        red.konst[0][3] = 255;
        blue.konst[0][2] = 255;
        blue.konst[0][3] = 255;
        for (uint32_t pass = 0; pass < 2; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc world = anchored(SL_ANCHOR_STRETCH, {}, {0.5f, 0.5f, 0.5f, 1});
            (void)sl_frame_view(frame, &world);
            sl_view_desc desc = view(SL_VIEW_2D | (edges ? SL_VIEW_EDGES : 0u));
            desc.anchor = SL_ANCHOR_CENTER;
            const sl_view v = sl_frame_view(frame, &desc);
            REQUIRE(v.id != 0);
            for (const auto& [mesh, params] : {std::pair{rule, &red}, std::pair{box, &blue}}) {
                sl_draw_desc d{};
                d.mesh = mesh;
                d.material = konst;
                d.combiner_params = params;
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        check_all_specialized();
        return Target();
    };
    const Rgba red{255, 0, 0, 255}, blue{0, 0, 255, 255};
    for (const uint32_t scale : {100u, 75u}) {
        const Target plain = run(false, scale), edged = run(true, scale);
        REQUIRE_EQ(plain.width(), 1120u);
        REQUIRE_EQ(edged.width(), 1120u);
        REQUIRE_EQ(edged.height(), plain.height());
        // The plain view's rule rows: 96 and 97 at 100, and at 75 the rows it shrinks to about the middle.
        std::vector<uint32_t> rows;
        uint32_t plain_blue = 0, edged_blue = 0;
        for (uint32_t y = 0; y < plain.height(); ++y) {
            bool rule = false;
            for (uint32_t x = 0; x < plain.width(); ++x) {
                rule = rule || near(plain.at(x, y), red, 0);
                plain_blue += near(plain.at(x, y), blue, 0) ? 1u : 0u;
                edged_blue += near(edged.at(x, y), blue, 0) ? 1u : 0u;
            }
            if (rule)
                rows.push_back(y);
        }
        std::printf("  at %u: the rule on %zu rows from %u, the quad %u pixels\n", scale, rows.size(),
                    rows.empty() ? 0u : rows.front(), plain_blue);
        if (scale == 100)
            CHECK((rows == std::vector<uint32_t>{96, 97}));
        CHECK(!rows.empty());
        CHECK(plain_blue > 0u);
        CHECK_EQ(edged_blue, plain_blue);
        // With the flag the rule covers every column of the display in its rows, and every other row is the plain
        // view's, byte for byte.
        uint32_t uncovered = 0, differing = 0;
        for (uint32_t y = 0; y < plain.height(); ++y) {
            const bool rule = std::find(rows.begin(), rows.end(), y) != rows.end();
            for (uint32_t x = 0; x < plain.width(); ++x) {
                if (rule)
                    uncovered += near(edged.at(x, y), red, 0) ? 0u : 1u;
                else
                    differing += std::memcmp(&edged.bytes()[(size_t{y} * plain.width() + x) * 4],
                                             &plain.bytes()[(size_t{y} * plain.width() + x) * 4], 4) != 0;
            }
        }
        CHECK_EQ(uncovered, 0u);
        CHECK_EQ(differing, 0u);
    }
}

TEST_CASE("gpu render: at 150 a corner's 2D grows about its corner inside a 2x frame") {
    Library640 lib;
    REQUIRE_EQ(sl_render_set_scale(2), SL_OK); // 1280 x 960, at 4:3
    const sl_material opaque = material();
    // A quarter of a view's frame, its top-left: columns 0 to 320, rows 0 to 240. The whole frame.
    const sl_mesh quarter = quad(-1.0f, 0.0f, 0.0f, 1.0f, 0.5f);
    const sl_mesh whole = quad(-1.0f, -1.0f, 1.0f, 1.0f, 0.5f);
    const Rgba green{0, 255, 0, 255}, blue{0, 0, 255, 255}, red{255, 0, 0, 255};
    // A stretched view of the world that clears grey, then a 2D view of an anchor with one rectangle.
    const auto present_view = [&](uint32_t anchor, sl_mesh mesh, sl_vec4 color) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc world = anchored(SL_ANCHOR_STRETCH, {}, {0.5f, 0.5f, 0.5f, 1});
        (void)sl_frame_view(frame, &world);
        sl_view_desc desc = view(SL_VIEW_2D);
        desc.anchor = static_cast<sl_anchor>(anchor);
        const sl_view id = sl_frame_view(frame, &desc);
        REQUIRE(id.id != 0);
        draw(frame, id, {mesh, opaque, color});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    struct Box {
        uint32_t x0, y0, x1, y1;
    };
    // The target's pixels that are `color` outside the box, or are not inside it.
    const auto misplaced = [](Rgba color, Box box) {
        const Target t;
        REQUIRE_EQ(t.width(), 1280u);
        REQUIRE_EQ(t.height(), 960u);
        uint32_t count = 0;
        for (uint32_t y = 0; y < t.height(); ++y)
            for (uint32_t x = 0; x < t.width(); ++x) {
                const bool inside = x >= box.x0 && x < box.x1 && y >= box.y0 && y < box.y1;
                count += near(t.at(x, y), color, 0) != inside;
            }
        return count;
    };

    // At 100 the quarter is the frame's top-left quarter, 640 x 480 pixels.
    present_view(SL_ANCHOR_LEFT | SL_ANCHOR_TOP, quarter, {0, 1, 0, 1});
    CHECK_EQ(misplaced(green, {0, 0, 640, 480}), 0u);

    // At 150, about the top-left corner: columns 0 to 960 and rows 0 to 720 of the 2x frame.
    REQUIRE_EQ(sl_render_set_ui_scale(150), SL_OK);
    present_view(SL_ANCHOR_LEFT | SL_ANCHOR_TOP, quarter, {0, 1, 0, 1});
    CHECK_EQ(misplaced(green, {0, 0, 960, 720}), 0u);
    sl_target_layout layout{};
    REQUIRE_EQ(sl_render_get_target_layout(&layout), SL_OK);
    CHECK_EQ(layout.ui_scale, 150u);
    // About the bottom-right corner the frame begins 320 columns and 240 rows before the display's: its viewport
    // and scissor reach past the target's top-left, and the scissor is held inside it. The quarter is drawn in the
    // target's top-left 320 x 240 pixels, the whole frame over all of it.
    present_view(SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM, quarter, {0, 0, 1, 1});
    CHECK_EQ(misplaced(blue, {0, 0, 320, 240}), 0u);
    present_view(SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM, whole, {1, 0, 0, 1});
    CHECK_EQ(misplaced(red, {0, 0, 1280, 960}), 0u);
    // Centered, the quarter stays at the game's size.
    present_view(SL_ANCHOR_CENTER, quarter, {0, 1, 0, 1});
    CHECK_EQ(misplaced(green, {0, 0, 640, 480}), 0u);
}

TEST_CASE("gpu render: the display's aspect ratio is checked, and set at init too") {
    CHECK_EQ(sl_render_set_aspect(16, 9), SL_ERROR_NOT_INITIALIZED);
    {
        Library lib;
        CHECK_EQ(sl_render_set_aspect(1, 0), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_render_set_aspect(0, 1), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_render_set_aspect(1024, 1), SL_ERROR_INVALID_ARGUMENT); // 65536 columns
        // A scale and a ratio that fit apart but not together: the second is refused.
        CHECK_EQ(sl_render_set_aspect(128, 1), SL_OK); // 8192 columns
        CHECK_EQ(sl_render_set_scale(2), SL_OK);
        CHECK_EQ(sl_render_set_scale(3), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_render_set_aspect(16, 9), SL_OK); // 64 + 2 * 25 = 114 columns
        present(view(), {});
        uint32_t w = 0, h = 0;
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        CHECK_EQ(w, 114u * 2);
        CHECK_EQ(h, size * 2);
        // Narrower than the logical size, or 0 : 0: the logical size.
        CHECK_EQ(sl_render_set_aspect(1, 2), SL_OK);
        present(view(), {});
        REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
        CHECK_EQ(w, size * 2);
        CHECK_EQ(sl_render_set_aspect(0, 0), SL_OK);
    }
    {
        Library lib(SL_RENDER_SINK_NULL);
        CHECK_EQ(sl_render_set_aspect(16, 9), SL_ERROR_UNSUPPORTED);
    }

    sl_init_desc init{};
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = desc.height = size;
    desc.aspect_width = 2;
    CHECK_EQ(sl_render_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.aspect_height = 1;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    uint32_t w = 0, h = 0;
    REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
    CHECK_EQ(w, 2 * size);
    CHECK_EQ(h, size);
    sl_shutdown();
}

TEST_CASE("gpu render: the widening follows the aspect asked") {
    Library640 lib;
    CHECK_EQ(sl_render_get_widening(), 1.0f);
    // From the call, before any present: the display the frames recorded now will show on.
    REQUIRE_EQ(sl_render_set_aspect(16, 9), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 854.0f / 640.0f);
    REQUIRE_EQ(sl_render_set_aspect(21, 9), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 1120.0f / 640.0f);
    REQUIRE_EQ(sl_render_set_aspect(4, 3), SL_OK);
    CHECK_EQ(sl_render_get_widening(), 1.0f);
    REQUIRE_EQ(sl_render_set_aspect(1, 1), SL_OK); // narrower than the logical size: never below 1
    CHECK_EQ(sl_render_get_widening(), 1.0f);
}

TEST_CASE("gpu render: the reach outside the view is the added lights' from the next frame") {
    sl_init_desc init{};
    init.app_name = "gpu-render-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = 640;
    desc.height = 480;
    desc.world_meter = 10.0f;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    const auto frame = [] {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    };
    frame();
    CHECK_EQ(sl_render_get_reach(1.0f), 0.0f);
    REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_ADDED), SL_OK);
    frame();
    CHECK_EQ(sl_render_get_reach(1.0f), 0.0f); // only native shaders draw added lights
    specialize();
    CHECK_EQ(sl_render_get_reach(1.0f), 0.0f); // the frame recording keeps its own
    frame();
    CHECK_EQ(sl_render_get_reach(1.0f), 110.0f); // a fixed light's 11 m
    // Shadows with no key light yet throw none, and leave the lights' reach.
    REQUIRE_EQ(sl_render_set_shadows(SL_SHADOWS_LOW), SL_OK);
    frame();
    CHECK_EQ(sl_render_get_reach(1.0f), 110.0f);
    float way[3] = {1.0f, 1.0f, 1.0f};
    CHECK_EQ(sl_render_get_shadow_throw(way), 0.0f);
    CHECK_EQ(way[1], 0.0f);
    REQUIRE_EQ(sl_render_set_lighting(0), SL_OK);
    frame();
    CHECK_EQ(sl_render_get_reach(1.0f), 0.0f);
    sl_shutdown();
}

TEST_CASE("gpu render: the post chain is checked, and set at init too") {
    sl_post_desc post{};
    CHECK_EQ(sl_render_set_post(&post), SL_ERROR_NOT_INITIALIZED);
    {
        Library lib;
        CHECK_EQ(sl_render_set_post(nullptr), SL_OK);
        post.upscale = SL_UPSCALE_FSR1;
        post.sharpen = SL_SHARPEN_RCAS;
        post.sharpness = 1.0f;
        CHECK_EQ(sl_render_set_post(&post), SL_OK);
        post.sharpness = 0.0f;
        CHECK_EQ(sl_render_set_post(&post), SL_OK);
        for (const float sharpness : {-0.1f, 1.5f, std::numeric_limits<float>::quiet_NaN()}) {
            post.sharpness = sharpness;
            CHECK_EQ(sl_render_set_post(&post), SL_ERROR_INVALID_ARGUMENT);
        }
        post.sharpness = 0.0f;
        uint32_t bad = 6;
        std::memcpy(&post.upscale, &bad, sizeof bad);
        CHECK_EQ(sl_render_set_post(&post), SL_ERROR_INVALID_ARGUMENT);
        post.upscale = SL_UPSCALE_POINT;
        bad = 2;
        std::memcpy(&post.sharpen, &bad, sizeof bad);
        CHECK_EQ(sl_render_set_post(&post), SL_ERROR_INVALID_ARGUMENT);
        post.sharpen = SL_SHARPEN_NONE;
        bad = 3;
        std::memcpy(&post.antialias, &bad, sizeof bad);
        CHECK_EQ(sl_render_set_post(&post), SL_ERROR_INVALID_ARGUMENT);
        post.antialias = SL_ANTIALIAS_SMAA_ULTRA;
        CHECK_EQ(sl_render_set_post(&post), SL_OK);
        post.antialias = SL_ANTIALIAS_SMAA;
        CHECK_EQ(sl_render_set_post(&post), SL_OK);
        // It changes only what windows show: the main target's hash stays.
        present(view(), {});
        const uint64_t hash = sl_render_frame_hash();
        CHECK_EQ(sl_render_set_post(&post), SL_OK);
        present(view(), {});
        CHECK_EQ(sl_render_frame_hash(), hash);
    }
    {
        Library lib(SL_RENDER_SINK_NULL);
        CHECK_EQ(sl_render_set_post(&post), SL_ERROR_UNSUPPORTED);
        post.sharpness = 2.0f;
        CHECK_EQ(sl_render_set_post(&post), SL_ERROR_INVALID_ARGUMENT);
        post.sharpness = 0.0f;
    }

    sl_init_desc init{};
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_post_desc chain{};
    chain.sharpness = 2.0f;
    sl_render_desc desc{};
    desc.width = desc.height = size;
    desc.post = &chain;
    CHECK_EQ(sl_render_init(&desc), SL_ERROR_INVALID_ARGUMENT); // for any sink
    desc.sink = SL_RENDER_SINK_GPU;
    CHECK_EQ(sl_render_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    chain.sharpness = 0.5f;
    chain.upscale = SL_UPSCALE_BICUBIC;
    chain.sharpen = SL_SHARPEN_RCAS;
    chain.antialias = SL_ANTIALIAS_SMAA;
    CHECK_EQ(sl_render_init(&desc), SL_OK);
    sl_shutdown();
}

TEST_CASE("gpu render: a multisampled target smooths edges, and copies, depth copies, clears and motion vectors work "
          "on it") {
    CHECK_EQ(sl_render_get_samples(nullptr), SL_ERROR_NOT_INITIALIZED);
    // The lower-left half, cut by the diagonal: pixels it cuts are between black and white only when multisampled.
    const auto edge_pixels = [](uint32_t samples) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
        uint32_t got = 0;
        REQUIRE_EQ(sl_render_get_samples(&got), SL_OK);
        CHECK_EQ(got, samples ? samples : 1);
        CHECK_PIXEL(Pixels(), 32, 32, black.r, black.g, black.b, black.a);
        const float v[] = {-1, -1, 0.5f, 1, -1, 0.5f, -1, 1, 0.5f};
        present(view(), {{mesh(v, 3), material()}});
        const Pixels p;
        uint32_t between = 0;
        for (uint32_t y = 0; y < size; ++y)
            for (uint32_t x = 0; x < size; ++x)
                between += p.at(x, y).r != 0 && p.at(x, y).r != 255;
        CHECK_PIXEL(p, 4, 59, 255, 255, 255, 255);
        CHECK_PIXEL(p, 59, 4, black.r, black.g, black.b, black.a);
        return between;
    };
    CHECK_EQ(edge_pixels(0), 0u);
    CHECK(edge_pixels(4) > 0u);

    // Edges on pixel boundaries resolve to what one sample draws: the quadrants, a copy that clears what it read
    // and a draw after it, then the copy shown, at the render scale and after it changes.
    const auto scene = [](uint32_t samples) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
        const sl_material opaque = material();
        sl_texture_desc texture_desc{};
        texture_desc.width = texture_desc.height = size;
        texture_desc.format = SL_TEXTURE_RGBA8;
        texture_desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture copied = sl_texture_create(&texture_desc);
        REQUIRE(copied.id != 0);
        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                                  -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = 20;
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = 2;
        mesh_desc.vertices = vertices;
        const sl_mesh textured = sl_mesh_create(&mesh_desc);
        REQUIRE(textured.id != 0);
        const sl_mesh right_half = quad(0.0f, -1.0f, 1.0f, 1.0f, 0.5f), middle = quad(-0.5f, -0.5f, 0.5f, 0.5f, 0.25f);
        std::vector<uint8_t> out;
        const auto read = [&out] {
            uint32_t w = 0, h = 0;
            REQUIRE_EQ(sl_render_get_target_size(&w, &h), SL_OK);
            const size_t at = out.size();
            out.resize(at + size_t{w} * h * 4);
            REQUIRE_EQ(sl_render_read_pixels(out.data() + at, out.size() - at, 0), SL_OK);
        };
        for (const uint32_t scale : {1u, 2u}) {
            REQUIRE_EQ(sl_render_set_scale(scale), SL_OK);
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc blue = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0, 0, 1, 1});
            sl_frame_view(frame, &blue);
            sl_view_desc corner = view(SL_VIEW_CLEAR_COLOR, {1, 0, 0, 1});
            corner.viewport = {32, 0, 32, 32, 0, 1};
            draw(frame, sl_frame_view(frame, &corner), {right_half, opaque});
            sl_view_desc scissored = view(SL_VIEW_CLEAR_COLOR, {0, 1, 0, 1});
            scissored.scissor = {0, 32, 32, 32};
            sl_copy_desc copy{};
            copy.view = sl_frame_view(frame, &scissored);
            copy.texture = copied;
            copy.format = SL_COPY_RGBA8;
            copy.flags = SL_COPY_FLAG_CLEAR_COLOR;
            copy.source = {0, 32, 32, 32};
            copy.clear_color = {1, 1, 0, 1};
            REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
            const sl_view_desc after = view(0);
            draw(frame, sl_frame_view(frame, &after), {middle, opaque, {1, 0, 1, 1}});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            read();

            frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            sl_texture_binding binding{};
            binding.texture = copied;
            sl_draw_desc d{};
            d.mesh = textured;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.textures = &binding;
            d.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, sl_frame_view(frame, &full), &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            read();
        }
        sl_texture_release(copied);
        return out;
    };
    const std::vector<uint8_t> one = scene(0), four = scene(4);
    REQUIRE_EQ(one.size(), four.size());
    CHECK(one == four);

    // Depth copies read the depth each sample wrote, resolved through a color where multisampled: a near quad over
    // a cleared depth, beside a quad that writes none, then cleared by the copy, and copied again.
    for (const uint32_t samples : {0u, 4u}) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
        const sl_material opaque = material(),
                          no_write = material(SL_BLEND_OPAQUE, SL_CULL_BACK, SL_MATERIAL_NO_DEPTH_WRITE);
        sl_texture_desc texture_desc{};
        texture_desc.width = texture_desc.height = size;
        texture_desc.format = SL_TEXTURE_RGBA8;
        texture_desc.flags = SL_TEXTURE_COPY_TARGET;
        const sl_texture first = sl_texture_create(&texture_desc), second = sl_texture_create(&texture_desc);
        REQUIRE(first.id != 0);
        REQUIRE(second.id != 0);
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc cleared = view();
        cleared.clear_depth = 0.75f;
        const sl_view depths = sl_frame_view(frame, &cleared);
        draw(frame, depths, {quad(-0.5f, -0.5f, 0.5f, 0.5f, 0.25f), opaque});
        draw(frame, depths, {quad(-1.0f, 0.75f, -0.75f, 1.0f, 0.1f), no_write});
        sl_copy_desc copy{};
        copy.view = depths;
        copy.texture = first;
        copy.format = SL_COPY_RGBA8;
        copy.flags = SL_COPY_FLAG_DEPTH | SL_COPY_FLAG_CLEAR_DEPTH;
        copy.clear_depth = 0.5f;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        const sl_view_desc plain = view(0);
        copy.view = sl_frame_view(frame, &plain);
        copy.texture = second;
        copy.flags = SL_COPY_FLAG_DEPTH;
        REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        const float vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                                  -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = 20;
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = 2;
        mesh_desc.vertices = vertices;
        const sl_mesh textured = sl_mesh_create(&mesh_desc);
        REQUIRE(textured.id != 0);
        const auto shown = [&](sl_texture texture) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            const sl_view_desc full = view();
            sl_texture_binding binding{};
            binding.texture = texture;
            sl_draw_desc d{};
            d.mesh = textured;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.textures = &binding;
            d.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, sl_frame_view(f, &full), &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            return Pixels();
        };
        // 0.25 is 0x400000 of 24 bits, 0.75 0xBFFFFF and 0.5 0x800000.
        const Pixels near_copy = shown(first);
        CHECK_PIXEL(near_copy, 32, 32, 64, 0, 0, 255);
        CHECK_PIXEL(near_copy, 60, 60, 191, 255, 255, 255);
        CHECK_PIXEL(near_copy, 2, 2, 191, 255, 255, 255);
        const Pixels cleared_copy = shown(second);
        CHECK_PIXEL(cleared_copy, 32, 32, 128, 0, 0, 255);
        CHECK_PIXEL(cleared_copy, 2, 2, 128, 0, 0, 255);
        sl_texture_release(first);
        sl_texture_release(second);
    }

    // Motion vectors are resolved like color: a quad moved whole reads its motion inside.
    Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS, 4);
    std::vector<float> motion(size_t{size} * size * 2);
    const sl_mesh small = quad(-0.25f, -0.25f, 0.25f, 0.25f, 0.5f);
    const sl_material opaque = material();
    for (const float x : {-0.5f, 0.0f}) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const Mat34 world = Mat34::from_translation(Vec3{x, 0.0f, 0.0f});
        draw(frame, sl_frame_view(frame, &full), {small, opaque, {1, 1, 1, 1}, sl_xform_set(frame, 7, &world, 0)});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
    const float* m = &motion[(size_t{32} * size + 32) * 2];
    CHECK(std::fabs(m[0] + 16.0f) < 0.05f);
    CHECK(std::fabs(m[1]) < 0.05f);
}

TEST_CASE("gpu render: on a multisampled target an alpha cutoff smooths the edge it cuts, keeping the alpha written") {
    // White, its alpha rising from 0 at the left edge to 1 at the right: pixel x's is (x + 0.5) / 64. The cutoff is a
    // quarter pixel past column 31's right edge, so column 32 keeps one sample and 3 of 4 at 4 samples.
    const auto row = [](uint32_t samples) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
        struct Vertex {
            float x, y, z, r, g, b, a;
        };
        const Vertex vertices[] = {{-1, -1, 0.5f, 1, 1, 1, 0}, {1, -1, 0.5f, 1, 1, 1, 1}, {1, 1, 0.5f, 1, 1, 1, 1},
                                   {-1, -1, 0.5f, 1, 1, 1, 0}, {1, 1, 0.5f, 1, 1, 1, 1},  {-1, 1, 0.5f, 1, 1, 1, 0}};
        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12}};
        sl_mesh_desc desc{};
        desc.vertex_count = 6;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = vertices;
        const sl_mesh ramp = sl_mesh_create(&desc);
        REQUIRE(ramp.id != 0);
        present(view(), {{ramp, material(SL_BLEND_OPAQUE, SL_CULL_BACK, 0, 0.5f + 0.25f / size)}});
        const Pixels p;
        // Rows alike, though the samples covered turn with the pixel.
        CHECK_EQ(p.at(32, 11).r, p.at(32, 10).r);
        CHECK_PIXEL(p, 31, 10, black.r, black.g, black.b, black.a);
        CHECK_PIXEL(p, 33, 10, 255, 255, 255, 133);
        CHECK_PIXEL(p, 40, 10, 255, 255, 255, 161);
        return p.at(32, 10);
    };
    const Rgba one = row(0), four = row(4);
    CHECK(near(one, Rgba{255, 255, 255, 129}));
    CHECK(near(four, Rgba{191, 191, 191, 161}));
}

namespace {

// What the cases of a change of the main target's samples draw, made in the library that runs.
class SampledScene {
  public:
    SampledScene() : opaque_(material()), cut_(material(SL_BLEND_OPAQUE, SL_CULL_BACK, 0, 0.5f + 0.25f / size)) {
        // The lower left, under an edge that falls 41.6 pixels across the target's 64: no count's samples line up
        // with it, as two a pixel do with the diagonal.
        const float under[] = {-1, -1, 0.5f, 1, -1, 0.5f, -1, 0.3f, 0.5f};
        edge_ = mesh(under, 3);
        // The top quarter, nearer, its alpha rising from 0 at the left edge to 1 at the right.
        struct Vertex {
            float x, y, z, r, g, b, a;
        };
        const Vertex band[] = {{-1, 0.5f, 0.25f, 1, 0, 0, 0}, {1, 0.5f, 0.25f, 1, 0, 0, 1}, {1, 1, 0.25f, 1, 0, 0, 1},
                               {-1, 0.5f, 0.25f, 1, 0, 0, 0}, {1, 1, 0.25f, 1, 0, 0, 1},    {-1, 1, 0.25f, 1, 0, 0, 0}};
        const sl_vertex_attribute colored[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12}};
        sl_mesh_desc desc{};
        desc.vertex_count = 6;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = colored;
        desc.attribute_count = 2;
        desc.vertices = band;
        ramp_ = sl_mesh_create(&desc);
        REQUIRE(ramp_.id != 0);
        const sl_vertex_attribute mapped[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        const float whole[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                               -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
        desc.vertex_stride = 20;
        desc.attributes = mapped;
        desc.vertices = whole;
        textured_ = sl_mesh_create(&desc);
        REQUIRE(textured_.id != 0);
        sl_texture_desc texture{};
        texture.width = texture.height = size;
        texture.format = SL_TEXTURE_RGBA8;
        texture.flags = SL_TEXTURE_COPY_TARGET;
        copied_ = sl_texture_create(&texture);
        REQUIRE(copied_.id != 0);
    }

    // The first frame: the edge, the ramp cut by its material's alpha cutoff, and the depth of both copied.
    sl_result first() const {
        sl_frame* frame = sl_frame_begin();
        if (!frame)
            return SL_ERROR_BUSY;
        picture(frame);
        return sl_frame_submit(frame);
    }
    // The first frame with one more draw, off the target, by a material no frame has drawn with.
    sl_result first_with(sl_material state) const {
        sl_frame* frame = sl_frame_begin();
        if (!frame)
            return SL_ERROR_BUSY;
        sl_draw_desc d{};
        d.mesh = edge_;
        d.material = state;
        d.color = {1, 1, 1, 1};
        sl_view_desc beside = view(0);
        beside.camera.view = Mat34::from_translation(Vec3{4.0f, 0.0f, 0.0f});
        const sl_view v = picture(frame);
        (void)v;
        const sl_result drawn = sl_frame_draw(frame, sl_frame_view(frame, &beside), &d);
        const sl_result submitted = sl_frame_submit(frame);
        return drawn != SL_OK ? drawn : submitted;
    }
    // The second frame: the copy, over the whole target.
    sl_result second() const {
        sl_frame* frame = sl_frame_begin();
        if (!frame)
            return SL_ERROR_BUSY;
        const sl_view_desc full = view();
        sl_texture_binding binding{};
        binding.texture = copied_;
        sl_draw_desc d{};
        d.mesh = textured_;
        d.material = opaque_;
        d.color = {1, 1, 1, 1};
        d.textures = &binding;
        d.texture_count = 1;
        const sl_result drawn = sl_frame_draw(frame, sl_frame_view(frame, &full), &d);
        const sl_result submitted = sl_frame_submit(frame);
        return drawn != SL_OK ? drawn : submitted;
    }

  private:
    sl_view picture(sl_frame* frame) const {
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        sl_draw_desc d{};
        d.mesh = edge_;
        d.material = opaque_;
        d.color = {1, 1, 1, 1};
        (void)sl_frame_draw(frame, v, &d);
        d.mesh = ramp_;
        d.material = cut_;
        (void)sl_frame_draw(frame, v, &d);
        sl_copy_desc copy{};
        copy.view = v;
        copy.texture = copied_;
        copy.format = SL_COPY_RGBA8;
        copy.flags = SL_COPY_FLAG_DEPTH;
        (void)sl_frame_copy(frame, &copy);
        return v;
    }

    sl_material opaque_, cut_;
    sl_mesh edge_{}, ramp_{}, textured_{};
    sl_texture copied_{};
};

uint32_t samples_now() {
    uint32_t samples = 0;
    REQUIRE_EQ(sl_render_get_samples(&samples), SL_OK);
    return samples;
}

uint32_t pipelines_made() {
    sl_render_stats stats{};
    sl_render_get_stats(&stats);
    return stats.pipelines;
}

// What a library started at a count draws of the scene's two frames, and the count it got.
struct Sampled {
    uint32_t made = 0;
    std::vector<uint8_t> first, second;
};

Sampled started_at(uint32_t samples) {
    Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
    const SampledScene scene;
    Sampled out;
    out.made = samples_now();
    REQUIRE_EQ(scene.first(), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    out.first = target_pixels();
    REQUIRE_EQ(scene.second(), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    out.second = target_pixels();
    return out;
}

} // namespace

TEST_CASE("gpu render: the samples change at a present, to what a library started at the count draws") {
    const Sampled one = started_at(1);
    CHECK_EQ(one.made, 1u);
    CHECK(one.first != one.second);
    for (const uint32_t count : {2u, 4u, 8u}) {
        const Sampled at = started_at(count);
        CHECK(at.made <= count);
        if (at.made != 1) { // the edge, the cut and the copy of both are smoothed
            CHECK(at.first != one.first);
            CHECK(at.second != one.second);
        }

        Library lib;
        const SampledScene scene;
        REQUIRE_EQ(scene.first(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK(target_pixels() == one.first);
        const uint32_t pipelines = pipelines_made();

        // Asked, the count is the next present's: of the same frame, none being submitted between.
        REQUIRE_EQ(sl_render_set_samples(count), SL_OK);
        CHECK_EQ(samples_now(), 1u);
        CHECK(target_pixels() == one.first);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_EQ(samples_now(), at.made);
        CHECK(target_pixels() == at.first);
        CHECK_EQ(pipelines_made(), pipelines);

        // Frames submitted after it are that library's: the copy too, by the path the count has.
        REQUIRE_EQ(scene.first(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK(target_pixels() == at.first);
        CHECK_EQ(pipelines_made(), pipelines);
        REQUIRE_EQ(scene.second(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK(target_pixels() == at.second);

        // And back at one sample.
        REQUIRE_EQ(sl_render_set_samples(1), SL_OK);
        CHECK_EQ(samples_now(), at.made);
        REQUIRE_EQ(scene.first(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_EQ(samples_now(), 1u);
        CHECK(target_pixels() == one.first);
        REQUIRE_EQ(scene.second(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK(target_pixels() == one.second);

        // A number that is no count changes nothing.
        CHECK_EQ(sl_render_set_samples(3), SL_ERROR_INVALID_ARGUMENT);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK_EQ(samples_now(), 1u);
    }

    // Motion vectors are resolved from the present that made the count: a quad moved whole reads its motion inside,
    // as on a library started at 4.
    const auto motion = [](uint32_t started, uint32_t asked) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS, started);
        std::vector<float> out(size_t{size} * size * 2);
        const sl_mesh small = quad(-0.25f, -0.25f, 0.25f, 0.25f, 0.5f);
        const sl_material opaque = material();
        for (const float x : {-0.5f, 0.0f}) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc full = view();
            const Mat34 world = Mat34::from_translation(Vec3{x, 0.0f, 0.0f});
            draw(frame, sl_frame_view(frame, &full), {small, opaque, {1, 1, 1, 1}, sl_xform_set(frame, 7, &world, 0)});
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            if (asked && x < 0.0f)
                REQUIRE_EQ(sl_render_set_samples(asked), SL_OK);
        }
        REQUIRE_EQ(sl_render_read_motion(out.data(), out.size() * sizeof(float), 0), SL_OK);
        return out;
    };
    const std::vector<float> changed = motion(0, 4), four = motion(4, 0);
    const float* m = &changed[(size_t{32} * size + 32) * 2];
    CHECK(std::fabs(m[0] + 16.0f) < 0.05f);
    CHECK(std::fabs(m[1]) < 0.05f);
    CHECK_EQ(std::memcmp(changed.data(), four.data(), changed.size() * sizeof(float)), 0);
}

TEST_CASE("gpu render: the samples change under a game thread") {
    // The picture a library started at each count draws, by the count it got: a GPU without one draws the most below.
    const uint32_t counts[] = {2, 4, 8, 1};
    uint32_t made[4] = {};
    std::vector<uint8_t> pictures[9];
    for (uint32_t i = 0; i < 4; ++i) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, counts[i]);
        const SampledScene scene;
        made[i] = samples_now();
        REQUIRE(made[i] <= 8);
        REQUIRE_EQ(scene.first(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        pictures[made[i]] = target_pixels();
    }
    for (uint32_t i = 0; i < 3; ++i)
        CHECK((made[i] == 1 || pictures[made[i]] != pictures[1]));

    Library lib;
    const SampledScene scene;
    // A material state for each ask, none of them the picture's: 4 blends, 3 culls and 7 depth compares.
    constexpr uint32_t presents = 120, asks = presents / 3 - 1;
    std::vector<sl_material> states;
    for (uint32_t n = 1; n <= asks; ++n) {
        sl_material_desc desc{};
        desc.blend = static_cast<sl_blend>(n % 4);
        desc.cull = static_cast<sl_cull>(n / 4 % 3);
        desc.depth_compare = static_cast<sl_depth_compare>(n / 12 % 7);
        states.push_back(sl_material_create(&desc));
        REQUIRE(states.back().id != 0);
    }

    // The game thread submits the picture without pause. Its next frame after each ask draws, off the target, with a
    // state no frame had: a pipeline is claimed and made while the main thread changes the count.
    std::atomic<uint32_t> asked{0};
    std::atomic<bool> begun{false}, done{false};
    uint32_t drawn = 0; // the game thread's, read once it has stopped
    bool submitted = true;
    std::thread game([&] {
        while (!done.load() || drawn < asked.load()) {
            sl_result result = SL_OK;
            if (drawn < asked.load())
                result = scene.first_with(states[drawn++]);
            else
                result = scene.first();
            submitted = submitted && result == SL_OK;
            begun.store(true);
        }
    });
    while (!begun.load())
        std::this_thread::yield();
    const uint32_t pipelines = pipelines_made();

    uint32_t expected = 1, wrong_counts = 0, wrong_pictures = 0;
    for (uint32_t present = 1; present <= presents; ++present) {
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const uint32_t samples = samples_now();
        wrong_counts += samples != expected;
        wrong_pictures += samples > 8 || target_pixels() != pictures[samples];
        if (present % 3 == 0 && present != presents) {
            const uint32_t ask = present / 3 - 1;
            REQUIRE_EQ(sl_render_set_samples(counts[ask % 4]), SL_OK);
            expected = made[ask % 4];
            asked.store(ask + 1);
        }
    }
    done.store(true);
    game.join();
    CHECK(submitted);
    CHECK_EQ(wrong_counts, 0u);
    CHECK_EQ(wrong_pictures, 0u);
    // One pipeline for each of the game's draws, and none for a change.
    CHECK_EQ(drawn, asks);
    CHECK_EQ(pipelines_made(), pipelines + asks);
}

namespace {

// sl_render_stats' counts of what the GPU sink encoded for the frames' draws: draws, draw calls, then pipeline,
// buffer, texture and storage buffer bindings, and uniform pushes.
using DrawCounts = std::array<uint64_t, 7>;
DrawCounts draw_counts() {
    sl_render_stats s;
    sl_render_get_stats(&s);
    return {s.draws,         s.draw_calls,    s.pipeline_binds, s.buffer_binds,
            s.texture_binds, s.storage_binds, s.uniform_pushes};
}

// Whether one sl_render_present of the frame submitted last adds `want` to them, printing what it adds when not.
bool present_adds(const DrawCounts& want) {
    const DrawCounts before = draw_counts();
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    DrawCounts added = draw_counts();
    for (size_t i = 0; i < added.size(); ++i)
        added[i] -= before[i];
    if (added == want)
        return true;
    std::printf("  a present added");
    for (const uint64_t n : added)
        std::printf(" %llu", static_cast<unsigned long long>(n));
    std::printf("\n");
    return false;
}

} // namespace

TEST_CASE("gpu render: draw counts in sl_render_stats") {
    // Counts worked by hand from GpuSink::write_view and draw_view: one view unless
    // given, draws in recorded order unless given, pooled quads of positions only, an opaque material and no
    // transforms. Each view binds its records to both stages at its first call, and nothing is pushed. Neighbors that
    // bind nothing new are one indirect call.
    Library lib;
    const sl_material opaque = material();
    // One frame drawing `m` `count` times in one view, with `flags`, submitted.
    const auto submit = [](sl_mesh m, sl_material mat, uint32_t count, uint32_t flags) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (uint32_t i = 0; i < count; ++i) {
            sl_draw_desc d{};
            d.mesh = m;
            d.material = mat;
            d.color = {1, 1, 1, 1};
            d.flags = flags;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    };

    // (a) Four draws in one indirect call, the mesh's buffer and the table bound once.
    const sl_mesh whole_target = fullscreen();
    submit(whole_target, opaque, 4, 0);
    CHECK(present_adds({4, 1, 1, 1, 0, 2, 0}));
    // (h) The same frame presented again.
    CHECK(present_adds({4, 1, 1, 1, 0, 2, 0}));
    // (b) Order-independent: one batch, one call.
    submit(whole_target, opaque, 4, SL_DRAW_ORDER_INDEPENDENT);
    CHECK(present_adds({4, 1, 1, 1, 0, 2, 0}));
    // (c) 65 order-independent: still one call, past the 64 instances a push held.
    submit(whole_target, opaque, 65, SL_DRAW_ORDER_INDEPENDENT);
    CHECK(present_adds({65, 1, 1, 1, 0, 2, 0}));

    // (d) Indexed meshes A, B, A: one vertex and one index binding, the meshes sharing their buffers, so
    // one call.
    const float corners[] = {-1, -1, 0.5f, 1, -1, 0.5f, 1, 1, 0.5f, -1, 1, 0.5f};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc indexed_desc{};
    indexed_desc.vertex_count = 4;
    indexed_desc.vertex_stride = 12;
    indexed_desc.attributes = position3;
    indexed_desc.attribute_count = 1;
    indexed_desc.index_count = 6;
    indexed_desc.index_format = SL_INDEX_U16;
    indexed_desc.vertices = corners;
    indexed_desc.indices = indices;
    const sl_mesh indexed_a = sl_mesh_create(&indexed_desc), indexed_b = sl_mesh_create(&indexed_desc);
    REQUIRE((indexed_a.id != 0 && indexed_b.id != 0));
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (const sl_mesh m : {indexed_a, indexed_b, indexed_a})
            draw(frame, v, {m, opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({3, 1, 1, 2, 0, 2, 0}));

    // (e) Textures T1, T1, T2: a sampler set at each change of texture, T1's two draws in one call.
    const float textured_vertices[] = {-1, -1, 0.5f, 0, 1, 1, -1, 0.5f, 1, 1, 1,  1, 0.5f, 1, 0,
                                       -1, -1, 0.5f, 0, 1, 1, 1,  0.5f, 1, 0, -1, 1, 0.5f, 0, 0};
    const sl_vertex_attribute textured_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                       {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    sl_mesh_desc textured_desc{};
    textured_desc.vertex_count = 6;
    textured_desc.vertex_stride = 20;
    textured_desc.attributes = textured_attributes;
    textured_desc.attribute_count = 2;
    textured_desc.vertices = textured_vertices;
    const sl_mesh textured = sl_mesh_create(&textured_desc);
    REQUIRE(textured.id != 0);
    const uint8_t white[4] = {255, 255, 255, 255};
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = 1;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.data = white;
    const sl_texture t1 = sl_texture_create(&texture_desc), t2 = sl_texture_create(&texture_desc);
    REQUIRE((t1.id != 0 && t2.id != 0));
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (const sl_texture t : {t1, t1, t2}) {
            sl_texture_binding binding{};
            binding.texture = t;
            sl_draw_desc d{};
            d.mesh = textured;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.textures = &binding;
            d.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({3, 2, 1, 1, 2, 2, 0}));

    // (f) A mesh by one joint, two draws in one view, in one call, and one in a second: the pipeline, mesh and storage
    // buffers again in the second.
    std::vector<SkinVertex> skin_vertices;
    skin_quad(skin_vertices, -1.0f, -1.0f, 1.0f, 1.0f, 0.5f, {0, 0, 0, 0});
    const sl_mesh by_joint = skin_mesh(skin_vertices);
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view first = sl_frame_view(frame, &full), second = sl_frame_view(frame, &full);
        const Mat34 identity;
        const sl_xform joint = sl_xform_set(frame, 7, &identity, 0);
        for (const sl_view v : {first, first, second}) {
            sl_draw_desc d{};
            d.mesh = by_joint;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.xforms = &joint;
            d.xform_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({3, 2, 2, 2, 0, 4, 0}));

    // (g) A combiner writing a constant alpha under alpha blending, in two passes: a call in each, the pipeline
    // bound for each.
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR_ZERO;
    combiner.constant_alpha = 1;
    combiner.constant_alpha_value = 128;
    sl_material_desc md{};
    md.blend = SL_BLEND_ALPHA;
    md.combiner = &combiner;
    const sl_material constant = sl_material_create(&md);
    REQUIRE(constant.id != 0);
    submit(whole_target, constant, 1, 0);
    CHECK(present_adds({1, 2, 2, 1, 1, 2, 0}));

    // (i) A 2D layer view with a draw: with no window, nothing draws it.
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        sl_view_desc layer = view();
        layer.target = SL_TARGET_LAYER;
        const sl_view v = sl_frame_view(frame, &layer);
        REQUIRE(v.id != 0);
        draw(frame, v, {whole_target, opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({0, 0, 0, 0, 0, 0, 0}));

    // (c) again, the renderer started again with motion vectors: one call, past the 31 instances a push held.
    sl_render_shutdown();
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = desc.height = size;
    desc.flags = SL_RENDER_HASH_FRAMES | SL_RENDER_MOTION_VECTORS;
    desc.pipeline_cache = "";
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    submit(fullscreen(), material(), 65, SL_DRAW_ORDER_INDEPENDENT);
    CHECK(present_adds({65, 1, 1, 1, 0, 2, 0}));
}

TEST_CASE("gpu render: a batch past one push's instance limits is one call, each instance by its own values") {
    // Order-independent draws of one pooled mesh, each a square on a grid by its own transform, past the instances
    // one push would hold: 64, 31 with motion vectors, 32 lit, 28 by joints. Counts as the draw counts case works
    // them. Squares are whole pixels, their edges between pixel centers.
    // Clip space's place of logical pixel edge (x, y) at depth z.
    const auto clip_at = [](float x, float y, float z) { return Vec3{-1.0f + x / 32.0f, 1.0f - y / 32.0f, z}; };
    constexpr float pixel = 1.0f / 32.0f;
    const auto as_float = [](uint32_t n) { return static_cast<float>(n); };
    // One frame of one view, `count` draws by `fill`, submitted: draw i white with `flags` and by transform x,
    // which `fill` sets.
    const auto submit = [](const sl_view_desc& desc, uint32_t count, uint32_t flags,
                           const std::function<void(sl_frame*, uint32_t, sl_draw_desc&, sl_xform&)>& fill) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view v = sl_frame_view(frame, &desc);
        for (uint32_t i = 0; i < count; ++i) {
            sl_xform x{};
            sl_draw_desc d{};
            d.color = {1, 1, 1, 1};
            d.flags = flags;
            d.xforms = &x;
            d.xform_count = 1;
            fill(frame, i, d, x);
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    };
    const Rgba white{255, 255, 255, 255};

    {
        Library lib;
        // (a) 200 squares 2 pixels a side on a 20 x 10 grid of 3-pixel cells: one call.
        const sl_mesh square = quad(0.0f, -2.0f * pixel, 2.0f * pixel, 0.0f, 0.5f);
        const sl_material opaque = material();
        submit(view(), 200, SL_DRAW_ORDER_INDEPENDENT, [&](sl_frame* frame, uint32_t i, sl_draw_desc& d, sl_xform& x) {
            const Mat34 world =
                Mat34::from_translation(clip_at(2.0f + 3.0f * as_float(i % 20), 2.0f + 3.0f * as_float(i / 20), 0));
            x = sl_xform_set(frame, 0, &world, 0);
            d.mesh = square;
            d.material = opaque;
        });
        CHECK(present_adds({200, 1, 1, 1, 0, 2, 0}));
        {
            const Pixels p;
            for (uint32_t i = 0; i < 200; ++i) {
                const uint32_t x = 2 + 3 * (i % 20), y = 2 + 3 * (i / 20);
                CHECK(near(p.at(x, y), white));
                CHECK(near(p.at(x + 1, y + 1), white));
                CHECK(near(p.at(x + 2, y), black));
                CHECK(near(p.at(x, y + 2), black));
            }
        }

        // (c) 40 lit combiner squares 4 pixels a side on an 8 x 5 grid of 8-pixel cells, each tilted about x by its
        // own angle, under one light far along 0, 0.28, 0.96: one call, each square's eye rows in its record and one
        // light block, drawn as the same draws in recorded order, one call each.
        struct Vertex {
            float position[3];
            float normal[3];
        };
        const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
        const float corners[6][2] = {{-2, -2}, {2, -2}, {2, 2}, {-2, -2}, {2, 2}, {-2, 2}};
        Vertex vertices[6];
        for (uint32_t i = 0; i < 6; ++i)
            vertices[i] = {{corners[i][0] * pixel, corners[i][1] * pixel, 0.0f}, {0.0f, 0.0f, 1.0f}};
        sl_mesh_desc mesh_desc{};
        mesh_desc.vertex_count = 6;
        mesh_desc.vertex_stride = sizeof(Vertex);
        mesh_desc.attributes = attributes;
        mesh_desc.attribute_count = 2;
        mesh_desc.vertices = vertices;
        const sl_mesh lit_square = sl_mesh_create(&mesh_desc);
        REQUIRE(lit_square.id != 0);
        sl_combiner_desc combiner = one_stage();
        sl_combiner_stage& s = combiner.stages[0];
        s.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.texture = SL_COMBINER_NO_TEXTURE;
        s.channel = SL_COLOR0A0;
        combiner.channel_count = 1;
        combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
        combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
        sl_material_desc md{};
        md.combiner = &combiner;
        const sl_material lit = sl_material_create(&md);
        REQUIRE(lit.id != 0);
        sl_combiner_params params{};
        for (uint32_t k = 0; k < 4; ++k) {
            params.ambient[0][k] = 10;
            params.material[0][k] = 255;
        }
        const auto lit_frame = [&](uint32_t flags) {
            sl_light light{};
            submit(view(), 40, flags, [&](sl_frame* frame, uint32_t i, sl_draw_desc& d, sl_xform& x) {
                if (i == 0) {
                    constexpr float far = 100000.0f;
                    const sl_mat34 light_at = {{{1, 0, 0, 0}, {0, 1, 0, 0.28f * far}, {0, 0, 1, 0.5f + 0.96f * far}}};
                    sl_light_desc ld{};
                    ld.xform = sl_xform_set(frame, 0, &light_at, 0);
                    ld.color[0] = 201;
                    ld.color[1] = 101;
                    ld.color[2] = 51;
                    ld.color[3] = 255;
                    light = sl_frame_light(frame, &ld);
                    REQUIRE(light.id != 0);
                }
                Mat34 world = Mat34::from_axis_angle(Vec3{1.0f, 0.0f, 0.0f}, 0.025f * static_cast<float>(i));
                const Vec3 center = clip_at(4.0f + 8.0f * as_float(i % 8), 4.0f + 8.0f * as_float(i / 8), 0.5f);
                world.m[0][3] = center.x;
                world.m[1][3] = center.y;
                world.m[2][3] = center.z;
                x = sl_xform_set(frame, 0, &world, 0);
                d.mesh = lit_square;
                d.material = lit;
                d.combiner_params = &params;
                d.lights = &light;
                d.light_count = 1;
            });
        };
        lit_frame(0);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const std::vector<uint8_t> in_order = target_pixels();
        lit_frame(SL_DRAW_ORDER_INDEPENDENT);
        CHECK(present_adds({40, 1, 1, 1, 1, 2, 0}));
        CHECK(target_pixels() == in_order);
        {
            // Lit, and each by its own angle: the first square's center is lit most, the last's least.
            const Pixels p;
            const Rgba first = p.at(4, 4), last = p.at(4 + 8 * 7, 4 + 8 * 4);
            CHECK(first.r > 150);
            CHECK(last.r > 20);
            CHECK(first.r > last.r + 10);
            CHECK(near(p.at(0, 0), black));
        }

        // (e) 70 squares on a 10 x 7 grid of 6-pixel cells, opaque gray of a combiner writing a constant alpha of
        // 128 under alpha blending, over a clear of red: two passes, so 64 and then 6 a call, each call's first pass
        // and then its second.
        sl_combiner_desc constant_combiner = one_stage();
        sl_combiner_stage& k = constant_combiner.stages[0];
        k.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        k.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        k.texture = SL_COMBINER_NO_TEXTURE;
        k.channel = SL_COLOR_ZERO;
        constant_combiner.constant_alpha = 1;
        constant_combiner.constant_alpha_value = 128;
        sl_material_desc cd{};
        cd.blend = SL_BLEND_ALPHA;
        cd.combiner = &constant_combiner;
        const sl_material constant = sl_material_create(&cd);
        REQUIRE(constant.id != 0);
        sl_combiner_params gray{};
        for (uint32_t c = 0; c < 3; ++c)
            gray.konst[0][c] = 128;
        gray.konst[0][3] = 255;
        submit(view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {1, 0, 0, 1}), 70, SL_DRAW_ORDER_INDEPENDENT,
               [&](sl_frame* frame, uint32_t i, sl_draw_desc& d, sl_xform& x) {
                   const Mat34 world = Mat34::from_translation(
                       clip_at(2.0f + 6.0f * as_float(i % 10), 2.0f + 6.0f * as_float(i / 10), 0));
                   x = sl_xform_set(frame, 0, &world, 0);
                   d.mesh = square;
                   d.material = constant;
                   d.combiner_params = &gray;
               });
        CHECK(present_adds({70, 4, 4, 1, 1, 2, 0}));
        {
            const Pixels p;
            for (uint32_t i = 0; i < 70; ++i) {
                const uint32_t x = 2 + 6 * (i % 10), y = 2 + 6 * (i / 10);
                CHECK(near(p.at(x, y), Rgba{128, 128, 128, 128}));
                CHECK(near(p.at(x + 2, y), Rgba{255, 0, 0, 255}));
            }
        }
    }

    {
        Library lib(SL_RENDER_SINK_GPU, "", 0, SL_RENDER_MOTION_VECTORS);
        // (b) (a) with motion vectors, presented twice, the grid one square right in the second: one call.
        const sl_mesh square = quad(0.0f, -2.0f * pixel, 2.0f * pixel, 0.0f, 0.5f);
        const sl_material opaque = material();
        const auto grid = [&](float shift) {
            submit(view(), 200, SL_DRAW_ORDER_INDEPENDENT,
                   [&](sl_frame* frame, uint32_t i, sl_draw_desc& d, sl_xform& x) {
                       const Mat34 world = Mat34::from_translation(
                           clip_at(2.0f + 3.0f * as_float(i % 20) + shift, 2.0f + 3.0f * as_float(i / 20), 0));
                       x = sl_xform_set(frame, SL_ID(1, i), &world, 0);
                       d.mesh = square;
                       d.material = opaque;
                   });
        };
        grid(0.0f);
        CHECK(present_adds({200, 1, 1, 1, 0, 2, 0}));
        grid(3.0f);
        CHECK(present_adds({200, 1, 1, 1, 0, 2, 0}));
        std::vector<float> motion(size_t{size} * size * 2);
        REQUIRE_EQ(sl_render_read_motion(motion.data(), motion.size() * sizeof(float), 0), SL_OK);
        {
            const Pixels p;
            for (uint32_t i = 0; i < 200; ++i) {
                const uint32_t x = 5 + 3 * (i % 20), y = 2 + 3 * (i / 20);
                CHECK(near(p.at(x, y), white));
                CHECK(near(p.at(x + 2, y), black));
                const float* m = &motion[(size_t{y} * size + x) * 2];
                CHECK(std::fabs(m[0] + 3.0f) < 0.05f);
                CHECK(std::fabs(m[1]) < 0.05f);
            }
        }

        // (d) 70 squares by one joint each on a 10 x 7 grid of 6-pixel cells, with motion vectors: one call, each
        // record naming where its joints' handles start.
        std::vector<SkinVertex> skin_vertices;
        skin_quad(skin_vertices, 0.0f, -2.0f * pixel, 2.0f * pixel, 0.0f, 0.5f, {0, 0, 0, 0});
        const sl_mesh by_joint = skin_mesh(skin_vertices);
        submit(view(), 70, SL_DRAW_ORDER_INDEPENDENT, [&](sl_frame* frame, uint32_t i, sl_draw_desc& d, sl_xform& x) {
            const Mat34 world =
                Mat34::from_translation(clip_at(2.0f + 6.0f * as_float(i % 10), 2.0f + 6.0f * as_float(i / 10), 0));
            x = sl_xform_set(frame, SL_ID(2, i), &world, 0);
            d.mesh = by_joint;
            d.material = opaque;
        });
        CHECK(present_adds({70, 1, 1, 1, 0, 2, 0}));
        {
            const Pixels p;
            for (uint32_t i = 0; i < 70; ++i) {
                const uint32_t x = 2 + 6 * (i % 10), y = 2 + 6 * (i / 10);
                CHECK(near(p.at(x, y), white));
                CHECK(near(p.at(x + 1, y + 1), white));
                CHECK(near(p.at(x + 2, y), black));
            }
        }
    }
}

namespace {

// A mesh of squares in clip space, each from x0 to x1 and y -0.5 to 0.5, of positions and, past them, stride - 12
// bytes more: 4 vertices a square with 6 indices of index_format, or 6 vertices with SL_INDEX_NONE. Its vertex count
// is at least min_vertices, those past the squares' at 0.
sl_mesh squares(std::initializer_list<std::pair<float, float>> xs, uint32_t stride = 12,
                sl_index_format index_format = SL_INDEX_U16, uint32_t min_vertices = 0) {
    const bool indexed = index_format != SL_INDEX_NONE;
    const uint32_t per_square = indexed ? 4 : 6;
    const uint32_t count = std::max(static_cast<uint32_t>(xs.size()) * per_square, min_vertices);
    std::vector<uint8_t> vertices(size_t{count} * stride);
    std::vector<uint32_t> indices;
    uint32_t v = 0;
    for (const auto& [x0, x1] : xs) {
        const float corners[4][2] = {{x0, -0.5f}, {x1, -0.5f}, {x1, 0.5f}, {x0, 0.5f}};
        const uint32_t base = v;
        for (const uint32_t c : indexed ? std::initializer_list<uint32_t>{0, 1, 2, 3}
                                        : std::initializer_list<uint32_t>{0, 1, 2, 0, 2, 3}) {
            const float position[3] = {corners[c][0], corners[c][1], 0.5f};
            std::memcpy(&vertices[size_t{v++} * stride], position, sizeof position);
        }
        if (indexed)
            for (const uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u})
                indices.push_back(base + i);
    }
    std::vector<uint16_t> indices16(indices.begin(), indices.end());
    sl_mesh_desc desc{};
    desc.vertex_count = count;
    desc.vertex_stride = stride;
    desc.attributes = position3;
    desc.attribute_count = 1;
    desc.vertices = vertices.data();
    if (indexed) {
        desc.index_count = static_cast<uint32_t>(indices.size());
        desc.index_format = index_format;
        desc.indices = index_format == SL_INDEX_U16 ? static_cast<const void*>(indices16.data()) : indices.data();
    }
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// The squares' places: left, middle and right, and the gaps between them.
constexpr std::pair<float, float> left{-0.9f, -0.5f}, middle{-0.2f, 0.2f}, right{0.5f, 0.9f};
constexpr uint32_t left_x = 9, middle_x = 32, right_x = 54, gap_xs[2] = {20, 43}, square_y = 32;

struct Ranged {
    sl_mesh mesh;
    sl_range range = {0, 0};
};

// One frame of one full view drawing each in order, opaque and white, submitted.
void submit_ranges(sl_material opaque, std::initializer_list<Ranged> draws) {
    sl_frame* frame = sl_frame_begin();
    REQUIRE(frame != nullptr);
    const sl_view_desc full = view();
    const sl_view v = sl_frame_view(frame, &full);
    for (const Ranged& d : draws) {
        sl_draw_desc desc{};
        desc.mesh = d.mesh;
        desc.range = d.range;
        desc.material = opaque;
        desc.color = {1, 1, 1, 1};
        REQUIRE_EQ(sl_frame_draw(frame, v, &desc), SL_OK);
    }
    REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
}

} // namespace

TEST_CASE("gpu render: shared mesh buffers") {
    // Retained meshes of one stride and index size share buffers, each drawn from its first vertex and index.
    // Counts worked by hand from GpuSink::write_view and draw_view, as in the draw counts case.
    Library lib;
    const sl_material opaque = material();
    const Rgba white{255, 255, 255, 255};

    // (a) A, B and C, one square each: one vertex and one index binding for the three, and one call.
    const sl_mesh a = squares({left}), b = squares({middle}), c = squares({right});
    submit_ranges(opaque, {{a}, {b}, {c}});
    CHECK(present_adds({3, 1, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        for (const uint32_t x : {left_x, middle_x, right_x})
            CHECK(near(px.at(x, square_y), white));
        for (const uint32_t x : gap_xs)
            CHECK(near(px.at(x, square_y), black));
    }

    // (b) D, two squares, drawn from its seventh index: only the right square.
    const sl_mesh d = squares({left, right});
    submit_ranges(opaque, {{d, {6, 6}}});
    CHECK(present_adds({1, 1, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(right_x, square_y), white));
        CHECK(near(px.at(left_x, square_y), black));
    }

    // (c) Unindexed E and F: one vertex binding and one call.
    const sl_mesh e = squares({left}, 12, SL_INDEX_NONE), f = squares({right}, 12, SL_INDEX_NONE);
    submit_ranges(opaque, {{e}, {f}});
    CHECK(present_adds({2, 1, 1, 1, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), white));
        CHECK(near(px.at(right_x, square_y), white));
        CHECK(near(px.at(middle_x, square_y), black));
    }

    // (d) G of stride 12, H of stride 16, then G: a vertex and a pipeline binding at each change of stride, which is
    // in the pipeline's key, and one index binding.
    const sl_mesh g = squares({left}), h = squares({right}, 16);
    submit_ranges(opaque, {{g}, {h}, {g}});
    CHECK(present_adds({3, 3, 3, 4, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), white));
        CHECK(near(px.at(right_x, square_y), white));
    }

    // (e) I with 16-bit indices, J with 32-bit, then I: an index binding at each change of index size.
    const sl_mesh i = squares({left}), j = squares({right}, 12, SL_INDEX_U32);
    submit_ranges(opaque, {{i}, {j}, {i}});
    CHECK(present_adds({3, 3, 1, 4, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), white));
        CHECK(near(px.at(right_x, square_y), white));
    }

    // (f) K, of 100,000 vertices, past the first vertex buffer of its stride: A, K, A bind two vertex buffers.
    const sl_mesh k = squares({right}, 12, SL_INDEX_U16, 100000);
    submit_ranges(opaque, {{a}, {k}, {a}});
    CHECK(present_adds({3, 3, 1, 4, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), white));
        CHECK(near(px.at(right_x, square_y), white));
        CHECK(near(px.at(middle_x, square_y), black));
    }

    // (g) 100 rounds of a mesh made, drawn, read back and released: the ranges given back are used again, and each
    // round shows only its own square.
    const std::pair<float, float> places[3] = {left, middle, right};
    const uint32_t xs[3] = {left_x, middle_x, right_x};
    for (uint32_t n = 0; n < 100; ++n) {
        const sl_mesh l = squares({places[n % 3]});
        submit_ranges(opaque, {{l}});
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        Pixels px;
        for (uint32_t x = 0; x < 3; ++x)
            CHECK(near(px.at(xs[x], square_y), x == n % 3 ? white : black));
        sl_mesh_release(l);
    }
}

TEST_CASE("gpu render: indirect draws") {
    // Runs of calls that bind nothing new, each drawn by one indirect call, its draws in their order. Counts worked
    // by hand from GpuSink::write_view and draw_view, as in the draw counts case. Squares as in the shared mesh
    // buffers case, at equal depth, so each draws over those before it.
    Library lib;
    const sl_material opaque = material();
    const Rgba white{255, 255, 255, 255}, red{255, 0, 0, 255}, green{0, 255, 0, 255}, blue{0, 0, 255, 255},
        yellow{255, 255, 0, 255};
    const sl_vec4 red4 = {1, 0, 0, 1}, green4 = {0, 1, 0, 1}, blue4 = {0, 0, 1, 1};
    // One frame of one full view drawing each in order, submitted.
    const auto submit = [](std::initializer_list<Draw> draws) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (const Draw& d : draws)
            draw(frame, v, d);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    };

    // (a) P, Q and R: one call of three commands, each drawing its own record.
    const sl_mesh p = squares({left, middle, right}), q = squares({middle, right}), r = squares({right});
    submit({{p, opaque, red4}, {q, opaque, green4}, {r, opaque, blue4}});
    CHECK(present_adds({3, 1, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), red));
        CHECK(near(px.at(middle_x, square_y), green));
        CHECK(near(px.at(right_x, square_y), blue));
        for (const uint32_t x : gap_xs)
            CHECK(near(px.at(x, square_y), black));
    }

    // (b) P, P, Q blended additively, R, R: the blended draw's pipeline ends the run before it, and its blend is in
    // order between the runs.
    const sl_material add = material(SL_BLEND_ADD);
    submit({{p, opaque, red4}, {p, opaque, red4}, {q, add, green4}, {r, opaque, blue4}, {r, opaque, blue4}});
    CHECK(present_adds({5, 3, 3, 2, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), red));
        CHECK(near(px.at(middle_x, square_y), yellow));
        CHECK(near(px.at(right_x, square_y), blue));
    }

    // (c) Indexed A, unindexed E, indexed B: indexed and unindexed calls never share one.
    const sl_mesh a = squares({left}), e = squares({middle}, 12, SL_INDEX_NONE), b = squares({right});
    submit({{a, opaque}, {e, opaque}, {b, opaque}});
    CHECK(present_adds({3, 3, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        for (const uint32_t x : {left_x, middle_x, right_x})
            CHECK(near(px.at(x, square_y), white));
    }

    // (d) A particle set of one particle drawn twice: particle draws push their rows and are never in a run.
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        sl_particle particle{};
        particle.id = 1;
        particle.position = {0.0f, 0.0f, 0.5f};
        particle.size = {0.25f, 0.25f};
        particle.color = {1, 1, 1, 1};
        const sl_mesh set = sl_frame_particles(frame, 9, &particle, 1);
        REQUIRE(set.id != 0);
        draw(frame, v, {set, opaque});
        draw(frame, v, {set, opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({2, 2, 1, 1, 0, 2, 2}));
    {
        Pixels px;
        CHECK(near(px.at(middle_x, square_y), white));
        CHECK(near(px.at(left_x, square_y), black));
    }

    // (e) Unindexed frame meshes F, F, G: F's two draws in one run, G, which binds its own previous vertices, in its
    // own.
    const auto frame_square = [](sl_frame* frame, uint64_t id, std::pair<float, float> place) {
        const auto [x0, x1] = place;
        const float vertices[] = {x0, -0.5f, 0.5f, x1, -0.5f, 0.5f, x1, 0.5f, 0.5f,
                                  x0, -0.5f, 0.5f, x1, 0.5f,  0.5f, x0, 0.5f, 0.5f};
        sl_mesh_desc desc{};
        desc.vertex_count = 6;
        desc.vertex_stride = 12;
        desc.attributes = position3;
        desc.attribute_count = 1;
        desc.vertices = vertices;
        const sl_mesh m = sl_frame_mesh(frame, id, &desc);
        REQUIRE(m.id != 0);
        return m;
    };
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        const sl_mesh f = frame_square(frame, 1, left), g = frame_square(frame, 2, right);
        for (const sl_mesh m : {f, f, g})
            draw(frame, v, {m, opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({3, 2, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        CHECK(near(px.at(left_x, square_y), white));
        CHECK(near(px.at(right_x, square_y), white));
        CHECK(near(px.at(middle_x, square_y), black));
    }

    // (f) Order-independent and unindexed: a square at the left three times, by transforms to the left, middle and
    // right, and one at the top left twice, to the left and right. The two batches, of 3 and 2 instances, are one call
    // of two commands.
    const sl_mesh low = squares({left}, 12, SL_INDEX_NONE), top = quad(-0.9f, 0.6f, -0.5f, 0.9f, 0.5f);
    constexpr uint32_t top_y = 8;
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        uint64_t id = 1;
        const auto moved = [&](sl_mesh m, float x) {
            const Mat34 world = Mat34::from_translation(Vec3{x, 0.0f, 0.0f});
            const sl_xform xform = sl_xform_set(frame, id++, &world, 0);
            REQUIRE(xform.id != 0);
            sl_draw_desc d{};
            d.mesh = m;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.flags = SL_DRAW_ORDER_INDEPENDENT;
            d.xforms = &xform;
            d.xform_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        };
        for (const float x : {0.0f, 0.7f, 1.4f})
            moved(low, x);
        for (const float x : {0.0f, 1.4f})
            moved(top, x);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({5, 1, 1, 1, 0, 2, 0}));
    {
        Pixels px;
        for (const uint32_t x : {left_x, middle_x, right_x})
            CHECK(near(px.at(x, square_y), white));
        CHECK(near(px.at(left_x, top_y), white));
        CHECK(near(px.at(right_x, top_y), white));
        CHECK(near(px.at(middle_x, top_y), black));
    }

    // (g) The renderer started again for 65,537 draws: A 65,535 times, then B and C. A run ends at 65,535 calls, and
    // the next run's commands follow them.
    sl_render_shutdown();
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = desc.height = size;
    desc.flags = SL_RENDER_HASH_FRAMES;
    desc.pipeline_cache = "";
    desc.max_draws = 65537;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    const sl_material plain = material();
    const sl_mesh first = squares({left}), second = squares({middle}), third = squares({right});
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc full = view();
        const sl_view v = sl_frame_view(frame, &full);
        for (uint32_t n = 0; n < 65535; ++n)
            draw(frame, v, {first, plain});
        draw(frame, v, {second, plain});
        draw(frame, v, {third, plain});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    CHECK(present_adds({65537, 2, 1, 2, 0, 2, 0}));
    {
        Pixels px;
        for (const uint32_t x : {left_x, middle_x, right_x})
            CHECK(near(px.at(x, square_y), white));
    }
}

TEST_CASE("gpu render: at most three presents in flight, and waiting for the GPU") {
    // Render scale 8, so the 16 blended quads over the whole target are heavy for the GPU.
    Library lib(SL_RENDER_SINK_GPU, "", 8);
    const auto waits = [] {
        sl_render_stats s{};
        sl_render_get_stats(&s);
        return std::pair{s.gpu_waits, s.gpu_wait_ns};
    };
    uint64_t gpu_ns = 1;
    CHECK_EQ(sl_render_wait_gpu(&gpu_ns), SL_OK);
    CHECK_EQ(gpu_ns, 0u); // before any present
    CHECK_EQ(sl_render_wait_gpu(nullptr), SL_OK);

    present(view(SL_VIEW_CLEAR_COLOR, {0.0f, 0.0f, 1.0f, 1.0f}), {});
    CHECK_EQ(sl_render_wait_gpu(&gpu_ns), SL_OK);
    CHECK_PIXEL(Pixels(8), 32, 32, 0, 0, 255, 255);

    // With every present finished, the next three find the third before each finished.
    auto before = waits();
    for (int n = 0; n < 3; ++n)
        present(view(), {});
    CHECK(waits() == before);

    // 30 presents back to back, the last green, the others red: past the first three, each may wait for the third
    // before it.
    const sl_mesh m = fullscreen();
    const sl_material add = material(SL_BLEND_ADD);
    REQUIRE_EQ(sl_render_wait_gpu(nullptr), SL_OK);
    before = waits();
    for (int n = 1; n <= 30; ++n) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        for (int d = 0; d < 16; ++d)
            draw(frame, v, {m, add, n == 30 ? sl_vec4{0, 1, 0, 1} : sl_vec4{1, 0, 0, 1}});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    const auto after = waits();
    const uint64_t waited = after.first - before.first, waited_ns = after.second - before.second;
    CHECK(waited <= 27);
    CHECK((waited > 0 || waited_ns == 0));
    std::printf("  30 presents: %llu waited for the GPU, %.3f ms\n", static_cast<unsigned long long>(waited),
                static_cast<double>(waited_ns) / 1e6);
    CHECK_EQ(sl_render_wait_gpu(&gpu_ns), SL_OK);
    CHECK(gpu_ns > 0);
    CHECK_PIXEL(Pixels(8), 32, 32, 0, 255, 0, 255);
}

TEST_CASE("gpu render: new textures and meshes are copied to the GPU by the next present") {
    // Each one made since the last present is staged, and that present's command buffer copies them all before its
    // draws.
    Library lib;
    const sl_material opaque = material();
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    // Strip s of eight across the target, with texture coordinates 0 to 1: pixels 8s to 8s + 7, its center at 8s + 4.
    const auto strip = [&](uint32_t s) {
        const float x0 = -1.0f + 0.25f * static_cast<float>(s), x1 = x0 + 0.25f;
        const float vertices[] = {x0, -0.5f, 0.5f, 0, 1, x1, -0.5f, 0.5f, 1, 1, x1, 0.5f, 0.5f, 1, 0,
                                  x0, -0.5f, 0.5f, 0, 1, x1, 0.5f,  0.5f, 1, 0, x0, 0.5f, 0.5f, 0, 0};
        sl_mesh_desc desc{};
        desc.vertex_count = 6;
        desc.vertex_stride = 20;
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = vertices;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    // An RGBA8 texture of side x side texels of one color, or none.
    const auto make_solid = [](uint32_t side, Rgba c) {
        std::vector<uint8_t> texels(size_t{side} * side * 4);
        const uint8_t texel[4] = {static_cast<uint8_t>(c.r), static_cast<uint8_t>(c.g), static_cast<uint8_t>(c.b),
                                  static_cast<uint8_t>(c.a)};
        for (size_t i = 0; i < texels.size(); i += 4)
            std::memcpy(&texels[i], texel, 4);
        sl_texture_desc desc{};
        desc.width = desc.height = side;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels.data();
        return sl_texture_create(&desc);
    };
    const auto solid = [&](uint32_t side, Rgba c) {
        const sl_texture t = make_solid(side, c);
        REQUIRE(t.id != 0);
        return t;
    };
    const auto present_strips = [&](const std::vector<std::pair<sl_mesh, sl_texture>>& draws) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        for (const auto& [m, t] : draws) {
            sl_texture_binding binding{};
            binding.texture = t;
            sl_draw_desc d{};
            d.mesh = m;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.textures = &binding;
            d.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    const Rgba colors[8] = {{255, 0, 0, 255},   {0, 255, 0, 255},   {0, 0, 255, 255},     {255, 255, 0, 255},
                            {255, 0, 255, 255}, {0, 255, 255, 255}, {255, 255, 255, 255}, {128, 128, 128, 255}};

    // (a) Eight strips and eight textures made in turn, a texture and a mesh made and released between the fourth and
    // the fifth: one present copies them all, each strip reading its texture's color.
    std::vector<std::pair<sl_mesh, sl_texture>> draws;
    for (uint32_t s = 0; s < 8; ++s) {
        if (s == 4) {
            sl_texture_release(solid(2, {255, 128, 0, 255}));
            sl_mesh_release(strip(0));
        }
        const sl_mesh m = strip(s);
        draws.emplace_back(m, solid(2, colors[s]));
    }
    present_strips(draws);
    {
        Pixels px;
        for (uint32_t s = 0; s < 8; ++s)
            CHECK(near(px.at(8 * s + 4, 32), colors[s]));
        CHECK(near(px.at(32, 8), black));
    }

    // (b) Strips 0 and 1 get new textures, 1024 x 1024 texels, 4 MiB, past the transfer buffer the sink keeps, and
    // 2 x 2; strips 2 to 7 keep theirs.
    sl_texture_release(draws[0].second);
    sl_texture_release(draws[1].second);
    draws[0].second = solid(1024, colors[7]);
    draws[1].second = solid(2, colors[6]);
    present_strips(draws);
    {
        Pixels px;
        CHECK(near(px.at(4, 32), colors[7]));
        CHECK(near(px.at(12, 32), colors[6]));
        for (uint32_t s = 2; s < 8; ++s)
            CHECK(near(px.at(8 * s + 4, 32), colors[s]));
    }

    // (c) 100 rounds of a texture made, drawn by strip 0, read back and released: each round reads its own color.
    for (uint32_t n = 0; n < 100; ++n) {
        sl_texture_release(draws[0].second);
        draws[0].second = solid(2, colors[n % 8]);
        present_strips({draws[0]});
        CHECK(near(Pixels().at(4, 32), colors[n % 8]));
    }

    // (d) A thread makes 400 textures of 2, 3 and 4 texels a side, keeping the last of each color, while presents
    // run: those staged while a present records wait for the next. Then one present draws the eight kept.
    sl_texture kept[8] = {};
    bool made = true;
    std::atomic<bool> done{false};
    std::thread game([&] {
        for (uint32_t n = 0; n < 400; ++n) {
            sl_texture_release(kept[n % 8]);
            kept[n % 8] = make_solid(2 + n % 3, colors[n % 8]);
            made = made && kept[n % 8].id != 0;
        }
        done.store(true);
    });
    while (!done.load())
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    game.join();
    REQUIRE(made);
    for (uint32_t s = 0; s < 8; ++s) {
        sl_texture_release(draws[s].second);
        draws[s].second = kept[s];
    }
    present_strips(draws);
    {
        Pixels px;
        for (uint32_t s = 0; s < 8; ++s)
            CHECK(near(px.at(8 * s + 4, 32), colors[s]));
    }

    for (const auto& [m, t] : draws) {
        sl_mesh_release(m);
        sl_texture_release(t);
    }
}

namespace {

// A stage's unit that gives one input alone: d, with a, b and c zero.
sl_combiner_unit color_of(uint8_t d) {
    return {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, d, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
}
sl_combiner_unit alpha_of(uint8_t d) {
    return {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, d, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
}

// A combiner of one stage that samples no texture and gives those inputs.
sl_combiner_desc stage_of(uint8_t color, uint8_t alpha) {
    sl_combiner_desc combiner = one_stage();
    combiner.stages[0].color = color_of(color);
    combiner.stages[0].alpha = alpha_of(alpha);
    combiner.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    combiner.stages[0].channel = SL_COLOR0A0;
    return combiner;
}

sl_material classic(const sl_combiner_desc& combiner, sl_blend blend = SL_BLEND_OPAQUE, float alpha_cutoff = 0.0f) {
    sl_material_desc desc{};
    desc.blend = blend;
    desc.alpha_cutoff = alpha_cutoff;
    desc.combiner = &combiner;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// What the specialized shader cases draw: eleven quads, each with something a specialized
// shader fixes, 16 pixels a side and in a cell of its own but the third, and a triangle. Every vertex is 204, 102, 51
// with an alpha that rises from 0 at its quad's left edge to 1 at its right, and its coordinates cover a texture once.
// Texel (x, y) of texture 0's 8 by 8 is x * 32 + 16, y * 32 + 16, 100, 255, and of texture 1's 0, 0, y * 32 + 16,
// x * 32 + 16, which an indirect lookup reads as t and s. K0 is 200, 100, 50, 255; the fog's color is 0, 255, 128
// and its distance the depth. The view clears to 64, 64, 128, 255.
class SpecialScene {
  public:
    // A frame's draws, and the specialized pipelines they take: one for each quad, but none for the two that differ
    // from another only in what a draw's parameters hold, the alpha test's references and the constant alpha's value,
    // and two for the constant alpha's, which is drawn in two passes. The triangle is drawn by the third quad's.
    static constexpr uint32_t draws = 12, keys = 10;

    SpecialScene() {
        std::vector<uint8_t> grid, bump;
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                const uint8_t s = static_cast<uint8_t>(x * 32 + 16), t = static_cast<uint8_t>(y * 32 + 16);
                grid.insert(grid.end(), {s, t, 100, 255});
                bump.insert(bump.end(), {0, 0, t, s});
            }
        bindings_[0] = texture(grid);
        bindings_[1] = texture(bump);
        const int16_t k0[4] = {200, 100, 50, 255};
        std::memcpy(params_.konst[0], k0, sizeof k0);
        params_.fog_a = 1.0f;
        params_.fog_color[1] = 255;
        params_.fog_color[2] = 128;
        params_.ind_matrix[0][0][0] = 64;
        params_.ind_matrix[0][1][1] = 64;

        uint32_t n = 0;
        const auto add = [&](uint32_t x0, uint32_t y0, uint32_t x1, float z, sl_material m) {
            meshes_[n] = cell(x0, y0, x1, y0 + 16, z, 6);
            materials_[n++] = m;
        };
        // An early depth test: the left half, which the alpha test discards, has written its depth, nearer than
        // the third quad's.
        sl_combiner_desc early = stage_of(SL_CC_RASC, SL_CA_RASA);
        early.alpha_test = 1;
        early.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
        early.alpha_ref[0] = 128;
        early.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
        early.alpha_op = SL_AOP_AND;
        early.early_depth = 1;
        add(0, 0, 16, 0.25f, classic(early));
        // A depth texture: texture 0's red, green and blue as the depth, from 1/16 at the left to 15/16 at the
        // right, which the fog reads too. Its right half is behind the third quad.
        sl_combiner_desc deep = stage_of(SL_CC_KONST, SL_CA_KONST);
        deep.stages[0].texture = 0;
        deep.depth_texture = SL_COMBINER_DEPTH_TEXTURE_REPLACE;
        deep.depth_format = SL_COMBINER_DEPTH_Z24X8;
        deep.fog = SL_FOG_LINEAR | SL_FOG_ORTHO;
        add(16, 0, 32, 0.9f, classic(deep));
        // One stage, K0, at depth 0.5 across the first three cells: drawn after the two it lies behind in places.
        const sl_combiner_desc konst = stage_of(SL_CC_KONST, SL_CA_KONST);
        add(0, 0, 48, 0.5f, classic(konst));
        // Two stages with a texture: texture 0, then toward K0 by the rasterized alpha.
        sl_combiner_desc two = stage_of(SL_CC_TEXC, SL_CA_TEXA);
        two.stages[0].texture = 0;
        two.stage_count = 2;
        two.stages[1] = two.stages[0];
        two.stages[1].color = {SL_CC_CPREV, SL_CC_KONST,   SL_CC_RASA, SL_CC_ZERO, SL_TEV_ADD,
                               SL_TB_ZERO,  SL_CS_SCALE_1, 1,          SL_TEVPREV};
        two.stages[1].alpha = alpha_of(SL_CA_APREV);
        two.stages[1].texture = SL_COMBINER_NO_TEXTURE;
        add(48, 0, 64, 0.5f, classic(two));
        // An alpha test with two references, which keeps columns 4 to 11, and the same with others, 6 to 9.
        sl_combiner_desc tested = stage_of(SL_CC_RASC, SL_CA_RASA);
        tested.alpha_test = 1;
        tested.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
        tested.alpha_ref[0] = 64;
        tested.alpha_comp[1] = SL_ALPHA_COMPARE_LESS;
        tested.alpha_ref[1] = 192;
        tested.alpha_op = SL_AOP_AND;
        add(0, 16, 16, 0.5f, classic(tested));
        tested.alpha_ref[0] = 100;
        tested.alpha_ref[1] = 160;
        add(16, 16, 32, 0.5f, classic(tested));
        // The material's alpha cutoff, which keeps the right half.
        add(32, 16, 48, 0.5f, classic(stage_of(SL_CC_RASC, SL_CA_RASA), SL_BLEND_OPAQUE, 0.5f));
        // Fog, halfway to its color at depth 0.5.
        sl_combiner_desc fogged = konst;
        fogged.fog = SL_FOG_LINEAR | SL_FOG_ORTHO;
        add(48, 16, 64, 0.5f, classic(fogged));
        // A constant alpha under a blend by the source's alpha, drawn in two passes, and the same with another
        // value.
        sl_combiner_desc constant = stage_of(SL_CC_RASC, SL_CA_RASA);
        constant.constant_alpha = 1;
        constant.constant_alpha_value = 128;
        add(0, 32, 16, 0.5f, classic(constant, SL_BLEND_ALPHA));
        constant.constant_alpha_value = 32;
        add(16, 32, 32, 0.5f, classic(constant, SL_BLEND_ALPHA));
        // An indirect lookup: texture 0 at coordinates texture 1 moves.
        sl_combiner_desc indirect = stage_of(SL_CC_TEXC, SL_CA_TEXA);
        indirect.stages[0].texture = 0;
        indirect.indirect_count = 1;
        indirect.indirects[0] = {1, 0, 0, 0};
        indirect.stages[0].indirect = {0, SL_ITF_8, SL_ITB_ST, SL_ITBA_OFF, SL_ITM_0, SL_ITW_OFF, SL_ITW_OFF, 0};
        add(32, 32, 48, 0.5f, classic(indirect));
        // A triangle by the third quad's material, the lower right of the last cell from its second row down: no
        // pixel's center is on its slanted edge, which more samples smooth, so each count has a picture of its own.
        meshes_[n] = cell(48, 33, 64, 48, 0.5f, 3);
        materials_[n++] = materials_[2];
        REQUIRE_EQ(n, draws);
    }

    // The frame: every quad in one view, or none without `quads`. With `extra` and `another`, one more draw by
    // each, off the target. It checks nothing itself, so a game thread can call it.
    sl_result submit(sl_material extra = {0}, sl_material another = {0}, bool quads = true) const {
        sl_frame* frame = sl_frame_begin();
        if (!frame)
            return SL_ERROR_BUSY;
        const sl_view_desc full = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.25f, 0.25f, 0.5f, 1.0f});
        const sl_view v = sl_frame_view(frame, &full);
        sl_draw_desc d{};
        d.color = {1, 1, 1, 1};
        d.textures = bindings_;
        d.texture_count = 2;
        d.combiner_params = &params_;
        sl_result result = SL_OK;
        for (uint32_t i = 0; quads && i < draws; ++i) {
            d.mesh = meshes_[i];
            d.material = materials_[i];
            const sl_result drawn = sl_frame_draw(frame, v, &d);
            result = result != SL_OK ? result : drawn;
        }
        for (const sl_material m : {extra, another}) {
            if (!m.id)
                continue;
            sl_view_desc beside = view(0);
            beside.camera.view = Mat34::from_translation(Vec3{4.0f, 0.0f, 0.0f});
            d.mesh = meshes_[2];
            d.material = m;
            const sl_result drawn = sl_frame_draw(frame, sl_frame_view(frame, &beside), &d);
            result = result != SL_OK ? result : drawn;
        }
        const sl_result submitted = sl_frame_submit(frame);
        return result != SL_OK ? result : submitted;
    }

    // A material of one stage that no quad has and no other n below 2048 gives: its konst selections and one
    // operand by n.
    static sl_material another(uint32_t n) {
        sl_combiner_desc combiner = stage_of(SL_CC_KONST, SL_CA_KONST);
        combiner.stages[0].color.a = static_cast<uint8_t>(n < 1024 ? SL_CC_ZERO : SL_CC_ONE);
        combiner.stages[0].color.b = SL_CC_HALF;
        combiner.stages[0].konst_color = static_cast<uint8_t>(n % 32);
        combiner.stages[0].konst_alpha = static_cast<uint8_t>(n / 32 % 32);
        return classic(combiner);
    }

  private:
    struct Vertex {
        float x, y, z, r, g, b, a, u, v;
    };
    // The target's pixels x0 to x1 and y0 to y1, from its top-left corner, at depth z: with six vertices the quad,
    // with three its lower right half.
    static sl_mesh cell(uint32_t x0, uint32_t y0, uint32_t x1, uint32_t y1, float z, uint32_t count) {
        const float l = static_cast<float>(x0) / 32.0f - 1.0f, r = static_cast<float>(x1) / 32.0f - 1.0f;
        const float t = 1.0f - static_cast<float>(y0) / 32.0f, b = 1.0f - static_cast<float>(y1) / 32.0f;
        const Vertex vertices[] = {{l, b, z, 0.8f, 0.4f, 0.2f, 0, 0, 1}, {r, b, z, 0.8f, 0.4f, 0.2f, 1, 1, 1},
                                   {r, t, z, 0.8f, 0.4f, 0.2f, 1, 1, 0}, {l, b, z, 0.8f, 0.4f, 0.2f, 0, 0, 1},
                                   {r, t, z, 0.8f, 0.4f, 0.2f, 1, 1, 0}, {l, t, z, 0.8f, 0.4f, 0.2f, 0, 0, 0}};
        static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                         {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
                                                         {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 28}};
        sl_mesh_desc desc{};
        desc.vertex_count = count;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 3;
        desc.vertices = vertices;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    }
    static sl_texture_binding texture(const std::vector<uint8_t>& texels) {
        sl_texture_desc desc{};
        desc.width = desc.height = 8;
        desc.format = SL_TEXTURE_RGBA8;
        desc.data = texels.data();
        sl_texture_binding binding{};
        binding.texture = sl_texture_create(&desc);
        REQUIRE(binding.texture.id != 0);
        binding.sampler.wrap_u = binding.sampler.wrap_v = SL_WRAP_CLAMP;
        binding.sampler.min_filter = binding.sampler.mag_filter = binding.sampler.mip_filter = SL_FILTER_NEAREST;
        return binding;
    }

    sl_mesh meshes_[draws] = {};
    sl_material materials_[draws] = {};
    sl_texture_binding bindings_[2] = {};
    sl_combiner_params params_{};
};

// sl_render_stats' counts of the specialized pipelines, of them those the list named, beside its draws and
// pipelines.
struct Special {
    uint32_t made, making, listed, pipelines, warmed;
    uint64_t drawn, unspecialized, draws;
};
Special special() {
    sl_render_stats s{};
    sl_render_get_stats(&s);
    return {s.pipelines_specialized, s.pipelines_specializing, s.pipelines_specialized_warmed, s.pipelines,
            s.pipelines_warmed,      s.draws_specialized,      s.draws_unspecialized,          s.draws};
}

// The scene's picture at one sample, where its materials' own math gives it: what both shaders must draw.
void check_special_picture() {
    const Pixels p;
    // Early depth: the left half is discarded and has written its depth, so the third quad behind it is not drawn;
    // the right half is the vertex color with the alpha of column 12, 12.5 / 16.
    CHECK_PIXEL(p, 2, 8, 64, 64, 128, 255);
    CHECK_PIXEL(p, 12, 8, 204, 102, 51, 199);
    // The depth texture: texel (0, 0) is a depth of 16/256, in front of the third quad and fogged by 16/256; texel
    // (6, 4) is behind it.
    CHECK_PIXEL(p, 17, 1, 187, 109, 54, 255);
    CHECK_PIXEL(p, 28, 8, 200, 100, 50, 255);
    // One stage: K0.
    CHECK_PIXEL(p, 40, 8, 200, 100, 50, 255);
    // Two stages: texel (4, 4), 144, 144, 100, toward K0 by column 8's alpha, 135.
    CHECK_PIXEL(p, 56, 8, 174, 121, 73, 255);
    // The alpha test keeps alphas above 64 and under 192, columns 4 to 11; with the other references, 6 to 9.
    CHECK_PIXEL(p, 2, 24, 64, 64, 128, 255);
    CHECK_PIXEL(p, 8, 24, 204, 102, 51, 135);
    CHECK_PIXEL(p, 13, 24, 64, 64, 128, 255);
    CHECK_PIXEL(p, 21, 24, 64, 64, 128, 255);
    CHECK_PIXEL(p, 23, 24, 204, 102, 51, 120);
    CHECK_PIXEL(p, 26, 24, 64, 64, 128, 255);
    // The cutoff keeps the right half.
    CHECK_PIXEL(p, 39, 24, 64, 64, 128, 255);
    CHECK_PIXEL(p, 40, 24, 204, 102, 51, 135);
    // Fog at depth 0.5: half K0, half the fog's color.
    CHECK_PIXEL(p, 56, 24, 100, 177, 89, 255);
    // The constant alpha: the vertex color over the clear by column 8's alpha, and then the value written.
    CHECK_PIXEL(p, 8, 40, 138, 84, 87, 128);
    CHECK_PIXEL(p, 24, 40, 138, 84, 87, 32);
    // The indirect lookup: texel (4, 4) of texture 1 moves the coordinates one texel each way, to (5, 5).
    CHECK_PIXEL(p, 40, 40, 176, 176, 100, 255);
    // The triangle, and the clear above its edge and below the cells.
    CHECK_PIXEL(p, 60, 46, 200, 100, 50, 255);
    CHECK_PIXEL(p, 50, 36, 64, 64, 128, 255);
    CHECK_PIXEL(p, 8, 56, 64, 64, 128, 255);
}

} // namespace

TEST_CASE("gpu render: specialized shaders draw what the general shader draws") {
    for (const uint32_t flags : {uint32_t{0}, uint32_t{SL_RENDER_MOTION_VECTORS}})
        for (const uint32_t samples : {1u, 4u}) {
            Library lib(SL_RENDER_SINK_GPU, "", 0, flags, samples);
            const SpecialScene scene;

            // Off, as a sink starts: the general shader draws every draw.
            REQUIRE_EQ(scene.submit(), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            const std::vector<uint8_t> general = target_pixels();
            const Special off = special();
            CHECK_EQ(off.made, 0u);
            CHECK_EQ(off.making, 0u);
            CHECK_EQ(off.drawn, 0u);
            CHECK_EQ(off.unspecialized, 0u);
            CHECK_EQ(off.draws, SpecialScene::draws);
            if (samples_now() == 1)
                check_special_picture();

            // On, each made before the submit that asks for it returns: the same frame again is the same picture,
            // every draw by a specialized pipeline, and no pipeline of the others is made for it.
            REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
            REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
            REQUIRE_EQ(scene.submit(), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            CHECK(target_pixels() == general);
            const Special on = special();
            CHECK_EQ(on.made, SpecialScene::keys);
            CHECK_EQ(on.making, 0u);
            CHECK_EQ(on.drawn, SpecialScene::draws);
            CHECK_EQ(on.unspecialized, 0u);
            CHECK_EQ(on.listed, 0u);
            CHECK_EQ(on.draws, 2 * SpecialScene::draws);
            CHECK_EQ(on.pipelines, off.pipelines);

            // Off again: the same picture by the general shader, and the specialized pipelines stay made.
            REQUIRE_EQ(sl_render_set_specialized_shaders(0), SL_OK);
            REQUIRE_EQ(scene.submit(), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            CHECK(target_pixels() == general);
            const Special again = special();
            CHECK_EQ(again.made, SpecialScene::keys);
            CHECK_EQ(again.drawn, on.drawn);
            CHECK_EQ(again.unspecialized, 0u);
            CHECK_EQ(again.draws, 3 * SpecialScene::draws);
            CHECK_EQ(again.pipelines, off.pipelines);
        }
}

TEST_CASE("gpu render: specialized shaders are made in the background") {
    Library lib;
    const SpecialScene scene;
    REQUIRE_EQ(scene.submit(), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    const std::vector<uint8_t> general = target_pixels();

    // On, with no wait: the submit asks for the frame's pipelines and returns, and the general shader draws what
    // has none yet.
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(scene.submit(), SL_OK);
    const Special asked = special();
    CHECK_EQ(asked.made + asked.making, SpecialScene::keys);
    CHECK_EQ(asked.unspecialized, 0u);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK(target_pixels() == general);
    // Its classic draws that no specialized pipeline drew are counted.
    const Special first = special();
    CHECK_EQ(first.drawn + first.unspecialized, SpecialScene::draws);

    // Presents go on, a frame before each, until every pipeline is made and a frame has been submitted since: a
    // frame takes the pipelines made when it is prepared. Each draw is drawn specialized or counted as not.
    const auto start = std::chrono::steady_clock::now();
    uint32_t wrong = 0, uncounted = 0;
    for (bool all_made = false, done = false; !done;) {
        REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::seconds(60));
        done = all_made;
        const Special before = special();
        all_made = before.making == 0;
        REQUIRE_EQ(scene.submit(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        wrong += target_pixels() != general;
        const Special after = special();
        uncounted += after.drawn - before.drawn + (after.unspecialized - before.unspecialized) != SpecialScene::draws;
    }
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(uncounted, 0u);
    CHECK_EQ(special().made, SpecialScene::keys);

    // From then every draw is a specialized pipeline's, of a new frame and of the same one again.
    for (uint32_t present = 0; present < 3; ++present) {
        if (present < 2)
            REQUIRE_EQ(scene.submit(), SL_OK);
        const Special before = special();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Special after = special();
        CHECK_EQ(after.drawn - before.drawn, SpecialScene::draws);
        CHECK_EQ(after.unspecialized, before.unspecialized);
        CHECK_EQ(after.draws - before.draws, SpecialScene::draws);
        CHECK(target_pixels() == general);
    }
}

TEST_CASE("gpu render: specialized shaders through a change of samples") {
    // The general shader's picture in a library started at each count.
    const auto general_at = [](uint32_t samples) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, samples);
        const SpecialScene scene;
        REQUIRE_EQ(scene.submit(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return std::pair<uint32_t, std::vector<uint8_t>>(samples_now(), target_pixels());
    };
    const auto [one_made, one] = general_at(1);
    const auto [four_made, four] = general_at(4);
    CHECK_EQ(one_made, 1u);
    CHECK((four_made == 1 || four != one));

    Library lib;
    const SpecialScene scene;
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(scene.submit(), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK(target_pixels() == one);
    CHECK_EQ(special().made, SpecialScene::keys);

    // The count changes at the next present, of the same frame: its specialized pipelines are made again for the
    // count, and counted once.
    REQUIRE_EQ(sl_render_set_samples(4), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK_EQ(samples_now(), four_made);
    CHECK(target_pixels() == four);
    CHECK_EQ(special().made, SpecialScene::keys);
    CHECK_EQ(special().making, 0u);

    // A frame submitted after it draws every draw with them.
    const auto all_specialized = [&](const std::vector<uint8_t>& picture) {
        REQUIRE_EQ(scene.submit(), SL_OK);
        const Special before = special();
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Special after = special();
        CHECK_EQ(after.drawn - before.drawn, SpecialScene::draws);
        CHECK_EQ(after.made, SpecialScene::keys);
        CHECK_EQ(after.making, 0u);
        CHECK(target_pixels() == picture);
    };
    all_specialized(four);

    // And back at one sample.
    REQUIRE_EQ(sl_render_set_samples(1), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    CHECK_EQ(samples_now(), 1u);
    CHECK(target_pixels() == one);
    all_specialized(one);
}

TEST_CASE("gpu render: specialized shaders under a game thread") {
    // A list naming the specialized pipelines of the scene's frame, which the library below starts from and holds.
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_game_thread";
    std::filesystem::remove_all(dir);
    const std::string path = (dir / "pipelines.slpc").string();
    {
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const SpecialScene scene;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(scene.submit(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        REQUIRE_EQ(special().made, SpecialScene::keys);
    }

    // The general shader's picture at each count, by the count a library started at it got.
    const uint32_t counts[] = {4, 1};
    uint32_t made[2] = {};
    std::vector<uint8_t> pictures[9];
    for (uint32_t i = 0; i < 2; ++i) {
        Library lib(SL_RENDER_SINK_GPU, "", 0, 0, counts[i]);
        const SpecialScene scene;
        made[i] = samples_now();
        REQUIRE(made[i] <= 8);
        REQUIRE_EQ(scene.submit(), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        pictures[made[i]] = target_pixels();
    }

    Library lib(SL_RENDER_SINK_GPU, path.c_str());
    const SpecialScene scene;
    REQUIRE_EQ(special().making, SpecialScene::keys);
    // Materials no quad has, made before the game thread starts: it draws with the next, off the target, in each
    // twentieth frame while any is left, so specialized pipelines are claimed and made all the while.
    constexpr uint32_t presents = 120, pool = 64;
    std::vector<sl_material> states;
    for (uint32_t n = 0; n < pool; ++n)
        states.push_back(SpecialScene::another(n));

    std::atomic<bool> begun{false}, done{false};
    uint32_t frames = 0, used = 0; // the game thread's, read once it has stopped
    bool submitted = true;
    std::thread game([&] {
        while (!done.load()) {
            const bool fresh = ++frames % 20 == 0 && used < pool;
            const sl_result result = scene.submit(fresh ? states[used++] : sl_material{0});
            submitted = submitted && result == SL_OK;
            begun.store(true);
        }
    });
    while (!begun.load())
        std::this_thread::yield();
    // The switch's first turn on, while the game thread submits, queues the held pipelines.
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);

    // The main thread presents, asks for the other count after every fifth present and turns the switch off or on,
    // in turn, after every seventh.
    uint32_t expected = 1, wrong_counts = 0, wrong_pictures = 0;
    bool on = true;
    for (uint32_t present = 1; present <= presents; ++present) {
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const uint32_t samples = samples_now();
        wrong_counts += samples != expected;
        wrong_pictures += samples > 8 || target_pixels() != pictures[samples];
        if (present == presents)
            break;
        if (present % 5 == 0) {
            const uint32_t ask = present / 5 - 1;
            REQUIRE_EQ(sl_render_set_samples(counts[ask % 2]), SL_OK);
            expected = made[ask % 2];
        }
        if (present % 7 == 0) {
            on = !on;
            REQUIRE_EQ(sl_render_set_specialized_shaders(on), SL_OK);
        }
    }
    done.store(true);
    game.join();
    CHECK(submitted);
    CHECK_EQ(wrong_counts, 0u);
    CHECK_EQ(wrong_pictures, 0u);
    CHECK(frames >= 20);
    CHECK(used >= 1);

    // With the game thread stopped, the switch on and each pipeline waited for, one more frame is drawn by the
    // specialized shaders alone.
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(scene.submit(), SL_OK);
    const Special before = special();
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    const Special after = special();
    CHECK_EQ(after.drawn - before.drawn, SpecialScene::draws);
    CHECK_EQ(after.making, 0u);
    CHECK_EQ(after.listed, SpecialScene::keys);
    const uint32_t samples = samples_now();
    REQUIRE(samples <= 8);
    CHECK(target_pixels() == pictures[samples]);
}

namespace {

// Counts the render module's warnings that hold each of two texts, with the console quiet meanwhile.
class SpecialWarnings {
  public:
    SpecialWarnings(const char* first, const char* second) : filter_{{first, second}, {0, 0}} {
        REQUIRE_EQ(sl_log_add_sink(on_record, &filter_, &sink_), SL_OK);
        sl_log_set_console(0);
    }
    ~SpecialWarnings() {
        sl_log_set_console(1);
        sl_log_remove_sink(sink_);
    }
    SpecialWarnings(const SpecialWarnings&) = delete;
    SpecialWarnings& operator=(const SpecialWarnings&) = delete;
    int count(uint32_t text) const { return filter_.counts[text]; }

  private:
    struct Filter {
        const char* texts[2];
        int counts[2];
    };
    static void on_record(void* user, const sl_log_record* record) {
        Filter& filter = *static_cast<Filter*>(user);
        if (record->level != SL_LOG_WARN || std::strcmp(record->module, "render") != 0)
            return;
        for (uint32_t t = 0; t < 2; ++t)
            if (std::strstr(record->message, filter.texts[t]))
                ++filter.counts[t];
    }
    Filter filter_;
    sl_log_sink sink_{};
};

} // namespace

TEST_CASE("gpu render: a full specialization table") {
    // 1100 materials of one stage, each with other konst selections or another operand, each drawing a quad of one
    // pixel by two: more than the sink's 1024 specializations, and more specialized pipelines than a table of 1024
    // pipelines makes room for beside the others.
    static constexpr uint32_t count = 1100;
    struct Shown {
        std::vector<uint8_t> pixels;
        int full, refused;
        Special stats;
    };
    const auto run = [](bool on) {
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.max_pipelines = 1024;
        Library lib(desc);
        sl_log_set_level("render", SL_LOG_WARN);
        const SpecialWarnings warnings("specialized shaders: materials needing another",
                                       "draws needing another specialized one");
        if (on)
            REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        std::vector<Draw> quads;
        for (uint32_t n = 0; n < count; ++n) {
            const float x = static_cast<float>(n % size) / 32.0f - 1.0f;
            const float y = 1.0f - static_cast<float>(n / size) / 16.0f;
            quads.push_back({quad(x, y - 1.0f / 16.0f, x + 1.0f / 32.0f, y, 0.5f), SpecialScene::another(n)});
        }
        // The frame twice: the second finds no room again, and the sink has said so.
        const sl_view_desc full = view();
        for (uint32_t pass = 0; pass < 2; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view v = sl_frame_view(frame, &full);
            for (const Draw& q : quads)
                draw(frame, v, q);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            const Special before = special();
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            CHECK_EQ(special().draws - before.draws, count); // every draw is drawn
        }
        return Shown{target_pixels(), warnings.count(0), warnings.count(1), special()};
    };

    // Off: a material's specialization is found when it is made, so the full table is said once, and nothing is
    // claimed.
    const Shown off = run(false);
    CHECK_EQ(off.full, 1);
    CHECK_EQ(off.refused, 0);
    CHECK_EQ(off.stats.made + off.stats.making, 0u);
    CHECK_EQ(off.stats.drawn, 0u);
    // The picture is the materials': the first row's first quads are 255, 223 and 191, konst selections of 1, 7/8
    // and 3/4.
    CHECK_EQ(off.pixels[0], 255);
    CHECK_EQ(off.pixels[4], 223);
    CHECK_EQ(off.pixels[8], 191);

    // On, with no wait: each warning once, and the same picture, by the general shader wherever the sink has no
    // specialized pipeline, for want of room or of time.
    const Shown on = run(true);
    CHECK_EQ(on.full, 1);
    CHECK_EQ(on.refused, 1);
    CHECK(on.stats.made + on.stats.making > 0);
    CHECK(on.stats.made + on.stats.making < 1024);
    CHECK(on.pixels == off.pixels);
}

TEST_CASE("gpu render: a port sizes the sink's pipeline and sampler tables") {
    // Three thirds of the target, each drawn white on black by a material of another blend, so by another pipeline;
    // then three textured frames, each sampling with another wrap mode, so by another sampler. Returns the thirds
    // drawn, whether the last textured frame was drawn, and the warnings naming each table's field.
    struct Shown {
        int thirds, sampled, pipelines_full, samplers_full;
    };
    const auto run = [](uint32_t max_pipelines, uint32_t max_samplers) {
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.max_pipelines = max_pipelines;
        desc.max_samplers = max_samplers;
        Library lib(desc);
        sl_log_set_level("render", SL_LOG_WARN);
        const SpecialWarnings warnings("sl_render_desc.max_pipelines", "sl_render_desc.max_samplers");
        const sl_blend blends[] = {SL_BLEND_OPAQUE, SL_BLEND_ALPHA, SL_BLEND_ADD};
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc whole = view();
        const sl_view v = sl_frame_view(frame, &whole);
        for (uint32_t t = 0; t < 3; ++t) {
            const float x = -1.0f + 2.0f * static_cast<float>(t) / 3.0f;
            draw(frame, v, {quad(x, -1.0f, x + 2.0f / 3.0f, 1.0f, 0.5f), material(blends[t])});
        }
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        Shown shown{};
        const Pixels drawn;
        for (uint32_t t = 0; t < 3; ++t)
            shown.thirds += near(drawn.at(t * size / 3 + size / 6, size / 2), {255, 255, 255, 255}) ? 1 : 0;

        const sl_mesh textured = textured_mesh();
        const sl_material opaque = material();
        const uint8_t green[4] = {0, 255, 0, 255};
        sl_texture_desc texture{};
        texture.width = texture.height = 1;
        texture.format = SL_TEXTURE_RGBA8;
        texture.data = green;
        const sl_texture t = sl_texture_create(&texture);
        REQUIRE(t.id != 0);
        const sl_wrap wraps[] = {SL_WRAP_REPEAT, SL_WRAP_CLAMP, SL_WRAP_MIRROR};
        for (const sl_wrap wrap : wraps) {
            frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view back = sl_frame_view(frame, &whole);
            sl_texture_binding binding{};
            binding.texture = t;
            binding.sampler.wrap_u = binding.sampler.wrap_v = wrap;
            sl_draw_desc d{};
            d.mesh = textured;
            d.material = opaque;
            d.color = {1, 1, 1, 1};
            d.textures = &binding;
            d.texture_count = 1;
            REQUIRE_EQ(sl_frame_draw(frame, back, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        shown.sampled = near(Pixels().at(size / 2, size / 2), {0, 255, 0, 255}) ? 1 : 0;
        sl_texture_release(t);
        shown.pipelines_full = warnings.count(0);
        shown.samplers_full = warnings.count(1);
        return shown;
    };

    // The default tables hold them all.
    const Shown roomy = run(0, 0);
    CHECK_EQ(roomy.thirds, 3);
    CHECK_EQ(roomy.sampled, 1);
    CHECK_EQ(roomy.pipelines_full, 0);
    CHECK_EQ(roomy.samplers_full, 0);
    // A pipeline table of one: a third at most, and its being full said once.
    const Shown pipelines = run(1, 0);
    CHECK(pipelines.thirds <= 1);
    CHECK_EQ(pipelines.pipelines_full, 1);
    CHECK_EQ(pipelines.samplers_full, 0);
    // A sampler table of one: every third, the last sampler's frame skipped, and the table's being full said once.
    const Shown samplers = run(0, 1);
    CHECK_EQ(samplers.thirds, 3);
    CHECK_EQ(samplers.sampled, 0);
    CHECK_EQ(samplers.pipelines_full, 0);
    CHECK_EQ(samplers.samplers_full, 1);
}

namespace {

// A pipeline list's file as its format lays it out: "SLPL", the format, the key version
// and the table count, each table's record size and count, the tables' records, and sl_hash_xxh3 of all before, seeded
// "SLPL". The GPU sink's tables: 0, the specializations, 91 words each: 76 constants, the generator count, the
// projected bits, the channel count, 8 generators' words and 4 channels'; 1, the keys, a key of 60 bytes, whose byte
// 7 is its combiner shader, and the specialization it names at 60, from 1, or 0.
struct ListFile {
    static constexpr uint64_t seed = 0x534c504c;
    static constexpr uint32_t texgen_count = 76, projected = 77, channel_count = 78, texgens = 79, channels = 87;
    uint32_t format = 0, key_version = 0;
    std::vector<uint32_t> sizes;
    std::vector<std::vector<uint8_t>> tables;

    explicit ListFile(const std::string& path) {
        std::ifstream in(path, std::ios::binary);
        const std::vector<uint8_t> bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        REQUIRE(bytes.size() >= 24);
        REQUIRE(std::memcmp(bytes.data(), "SLPL", 4) == 0);
        const size_t end = bytes.size() - 8;
        REQUIRE(sl_load_le64(bytes.data() + end) == sl_hash_xxh3(bytes.data(), end, seed));
        format = sl_load_le32(bytes.data() + 4);
        key_version = sl_load_le32(bytes.data() + 8);
        const uint32_t count = sl_load_le32(bytes.data() + 12);
        REQUIRE(16 + size_t{8} * count <= end);
        size_t at = 16 + size_t{8} * count;
        for (uint32_t t = 0; t < count; ++t) {
            const uint32_t record_size = sl_load_le32(bytes.data() + 16 + 8 * t);
            const size_t length = size_t{record_size} * sl_load_le32(bytes.data() + 20 + 8 * t);
            REQUIRE(record_size != 0);
            REQUIRE(at + length <= end);
            sizes.push_back(record_size);
            tables.emplace_back(bytes.begin() + static_cast<std::ptrdiff_t>(at),
                                bytes.begin() + static_cast<std::ptrdiff_t>(at + length));
            at += length;
        }
        REQUIRE_EQ(at, end);
    }

    uint32_t count(uint32_t table) const { return static_cast<uint32_t>(tables[table].size() / sizes[table]); }
    uint8_t* record(uint32_t table, uint32_t n) { return tables[table].data() + size_t{n} * sizes[table]; }
    // Word w of specialization record n, from 0.
    uint32_t word(uint32_t n, uint32_t w) { return sl_load_le32(record(0, n) + 4 * w); }
    void set_word(uint32_t n, uint32_t w, uint32_t value) { sl_store_le32(record(0, n) + 4 * w, value); }
    // The specialization key n names, from 1, or 0.
    uint16_t named(uint32_t n) { return sl_load_le16(record(1, n) + 62); }
    void name(uint32_t n, uint16_t special) { sl_store_le16(record(1, n) + 62, special); }
    // Key n's level of shadows.
    void set_shadows(uint32_t n, uint8_t level) { record(1, n)[60] = level; }
    uint32_t naming(uint16_t special) {
        uint32_t keys = 0;
        for (uint32_t n = 0; n < count(1); ++n)
            keys += named(n) == special;
        return keys;
    }
    // The specialization record with generators, from 0: the generating material's.
    uint32_t generating() {
        uint32_t n = 0;
        while (n < count(0) && word(n, texgen_count) == 0)
            ++n;
        REQUIRE(n < count(0));
        return n;
    }

    void write(const std::string& path) const {
        std::vector<uint8_t> bytes(16 + 8 * sizes.size());
        std::memcpy(bytes.data(), "SLPL", 4);
        sl_store_le32(bytes.data() + 4, format);
        sl_store_le32(bytes.data() + 8, key_version);
        sl_store_le32(bytes.data() + 12, static_cast<uint32_t>(sizes.size()));
        for (size_t t = 0; t < sizes.size(); ++t) {
            sl_store_le32(bytes.data() + 16 + 8 * t, sizes[t]);
            sl_store_le32(bytes.data() + 20 + 8 * t, static_cast<uint32_t>(tables[t].size() / sizes[t]));
            bytes.insert(bytes.end(), tables[t].begin(), tables[t].end());
        }
        uint8_t hash[8];
        sl_store_le64(hash, sl_hash_xxh3(bytes.data(), bytes.size(), seed));
        bytes.insert(bytes.end(), hash, hash + 8);
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        REQUIRE(out.good());
    }
};

std::vector<uint8_t> file_bytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

// The list cases' generating material: a matrix generator from texture coordinates 0, projected and normalized, an
// emboss generator from it toward light 2, and COLOR0 lit from the vertex's color by lights 0 and 2, clamped and by
// spot, so that its record's generator and channel words are not 0. Its words as the record keeps them follow.
sl_material generating() {
    sl_combiner_desc c = stage_of(SL_CC_RASC, SL_CA_RASA);
    c.texgen_count = 2;
    c.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 1, 0, 1, 0};
    c.texgens[1] = {SL_TEXGEN_EMBOSS, 0, 0, 0, 0, 2};
    c.channel_count = 1;
    c.lighting[0] = {1, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER, 0x05, SL_DIFFUSE_CLAMP, SL_ATTENUATION_SPOT};
    return classic(c);
}
constexpr uint32_t generating_texgens[2] = {SL_TEXGEN_FROM_TEXCOORD0 << 2 | 1u << 6 | 1u << 8,
                                            SL_TEXGEN_EMBOSS | 2u << 9};
constexpr uint32_t generating_channel =
    1u | SL_CHANNEL_FROM_VERTEX << 1 | SL_DIFFUSE_CLAMP << 3 | SL_ATTENUATION_SPOT << 5 | 0x05u << 8;

// The list cases' first library, A: from no list, in a directory made new, the scene's frame and beside it, off the
// target, a plain material's draw and the generating material's, drawn by the specialized shaders, each waited for.
// Its counts and its picture; its shutdown writes the list.
constexpr uint32_t listed_keys = SpecialScene::keys + 1, listed_draws = SpecialScene::draws + 1;
struct Listed {
    Special stats;
    std::vector<uint8_t> picture;
};
Listed list_scene(const std::string& path) {
    std::filesystem::remove_all(std::filesystem::path(path).parent_path());
    Library lib(SL_RENDER_SINK_GPU, path.c_str());
    const SpecialScene scene;
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(scene.submit(material(), generating()), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    Listed listed{special(), target_pixels()};
    REQUIRE_EQ(listed.stats.made, listed_keys);
    REQUIRE_EQ(listed.stats.drawn, listed_draws);
    return listed;
}

} // namespace

TEST_CASE("gpu render: specialized pipelines are made from the list before a scene asks") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list";
    const std::string path = (dir / "pipelines.slpc").string();
    const Listed a = list_scene(path);
    const std::vector<uint8_t> file = file_bytes(path);
    REQUIRE(!file.empty());
    {
        // The generating material's record keeps its generators and channels; the others' are 0.
        ListFile list(path);
        const uint32_t g = list.generating();
        for (uint32_t n = 0; n < list.count(0); ++n) {
            const bool gen = n == g;
            CHECK_EQ(list.word(n, ListFile::texgen_count), gen ? 2u : 0u);
            CHECK_EQ(list.word(n, ListFile::projected), gen ? 3u : 0u);
            CHECK_EQ(list.word(n, ListFile::channel_count), gen ? 1u : 0u);
            for (uint32_t t = 0; t < SL_COMBINER_MAX_TEXGENS; ++t)
                CHECK_EQ(list.word(n, ListFile::texgens + t), gen && t < 2 ? generating_texgens[t] : 0u);
            for (uint32_t c = 0; c < SL_COMBINER_LIGHTING_CHANNELS; ++c)
                CHECK_EQ(list.word(n, ListFile::channels + c), gen && c == 0 ? generating_channel : 0u);
        }
    }
    {
        // At init the general pipelines are made, and the specialized ones held for specialized shaders.
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const Special init = special();
        CHECK_EQ(init.warmed, a.stats.pipelines);
        CHECK_EQ(init.making, a.stats.made);
        CHECK_EQ(init.made, 0u);
        const SpecialScene scene;

        // Off: the general shader draws the frame, and they stay held.
        REQUIRE_EQ(scene.submit(material(), generating()), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Special off = special();
        CHECK_EQ(off.drawn, 0u);
        CHECK_EQ(off.unspecialized, 0u);
        CHECK_EQ(off.making, a.stats.made);
        CHECK_EQ(off.made, 0u);
        CHECK_EQ(off.pipelines, a.stats.pipelines);

        // On, with no wait and no frame since: they are made in the background.
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        const auto start = std::chrono::steady_clock::now();
        while (special().making != 0) {
            REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::seconds(60));
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const Special made = special();
        CHECK_EQ(made.made, a.stats.made);
        CHECK_EQ(made.listed, a.stats.made);

        // The frame then drawn: every classic draw by a specialized pipeline, none made at its submit, and A's
        // picture.
        REQUIRE_EQ(scene.submit(material(), generating()), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Special drawn = special();
        CHECK_EQ(drawn.drawn, listed_draws);
        CHECK_EQ(drawn.unspecialized, 0u);
        CHECK_EQ(drawn.made, a.stats.made);
        CHECK_EQ(drawn.making, 0u);
        CHECK_EQ(drawn.pipelines, a.stats.pipelines);
        CHECK(target_pixels() == a.picture);
    }
    // The list was current: the shutdown left A's.
    CHECK(file_bytes(path) == file);
    std::filesystem::remove_all(dir);
}

namespace {

// A list's keys without the specialization each names, whose number is the list's own: bytes 0 to 61, and whether it
// names one.
std::vector<std::vector<uint8_t>> list_keys(ListFile& list, uint32_t first, uint32_t count) {
    std::vector<std::vector<uint8_t>> keys;
    for (uint32_t n = first; n < first + count; ++n) {
        std::vector<uint8_t> key(list.record(1, n), list.record(1, n) + 62);
        key.push_back(list.named(n) != 0);
        keys.push_back(std::move(key));
    }
    std::sort(keys.begin(), keys.end());
    return keys;
}

// A run from `path`'s list in a sink of `max_pipelines`, drawing only the extra draws, by the specialized shaders, each
// waited for: a plain material's and the generating material's, the one classic. Its counts at start and after its
// frame, and the warnings that draws found no room.
struct ExtrasRun {
    Special init, drawn;
    int refused;
};
ExtrasRun draw_extras(const std::string& path, uint32_t max_pipelines) {
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.pipeline_cache = path.c_str();
    desc.max_pipelines = max_pipelines;
    Library lib(desc);
    sl_log_set_level("render", SL_LOG_WARN);
    const SpecialWarnings warnings("draws needing another specialized one", "sl_render_desc.max_pipelines");
    ExtrasRun run{special(), {}, 0};
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    const auto start = std::chrono::steady_clock::now();
    while (special().making != 0) {
        REQUIRE(std::chrono::steady_clock::now() - start < std::chrono::seconds(60));
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    const SpecialScene scene;
    REQUIRE_EQ(scene.submit(material(), generating(), false), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    run.drawn = special();
    run.refused = warnings.count(0) + warnings.count(1);
    return run;
}

} // namespace

TEST_CASE("gpu render: a list past half the pipeline table leaves room for the run's draws, and keeps them first") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list_budget";
    const std::string path = (dir / "pipelines.slpc").string();
    const std::string only = (dir.parent_path() / "special_list_budget_extras" / "pipelines.slpc").string();
    const Listed a = list_scene(path);
    const uint32_t listed = a.stats.pipelines + a.stats.made;

    // D: the extra draws alone, from no list: the keys they draw by.
    std::filesystem::remove_all(std::filesystem::path(only).parent_path());
    draw_extras(only, 0);
    ListFile d(only);
    const uint32_t needed = d.count(1);
    const std::vector<std::vector<uint8_t>> needed_keys = list_keys(d, 0, needed);
    std::filesystem::remove_all(std::filesystem::path(only).parent_path());

    // A table whose half holds fewer than A's list and at least the draws' keys.
    const uint32_t table = std::bit_floor(listed);
    const uint32_t half = table / 2;
    REQUIRE(half < listed);
    REQUIRE(half >= needed);

    // B: the list fills at most half the table, so the draws find room: the generating material's by a specialized
    // pipeline, no warning.
    const ExtrasRun b = draw_extras(path, table);
    CHECK(b.init.warmed + b.init.making <= half);
    CHECK_EQ(b.drawn.drawn, 1u);
    CHECK_EQ(b.drawn.unspecialized, 0u);
    CHECK_EQ(b.refused, 0);
    // Its shutdown rewrote the list: the keys it drew first, then others while under the half.
    {
        ListFile rewritten(path);
        CHECK(rewritten.count(1) <= std::max(needed, half));
        CHECK(rewritten.count(1) >= needed);
        CHECK(list_keys(rewritten, 0, needed) == needed_keys);
    }

    // C: from B's list, every pipeline it draws is made from the list, none at its submit.
    const ExtrasRun c = draw_extras(path, table);
    CHECK_EQ(c.drawn.drawn, 1u);
    CHECK_EQ(c.drawn.unspecialized, 0u);
    CHECK_EQ(c.refused, 0);
    CHECK_EQ(c.drawn.made, c.drawn.listed);
    CHECK_EQ(c.drawn.pipelines, c.init.warmed);
    std::filesystem::remove_all(dir);
}

TEST_CASE("gpu render: a list of key version 12 is not read, and the run writes version 13") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list_version";
    const std::string path = (dir / "pipelines.slpc").string();
    const Listed a = list_scene(path);
    ListFile list(path);
    REQUIRE_EQ(list.key_version, 15u);
    list.key_version = 12;
    list.write(path);
    {
        // Nothing is read: the frame's pipelines are made at its submit, and draw A's picture.
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const Special init = special();
        CHECK_EQ(init.warmed, 0u);
        CHECK_EQ(init.making, 0u);
        const SpecialScene scene;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(scene.submit(material(), generating()), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        CHECK(target_pixels() == a.picture);
        const Special drawn = special();
        CHECK_EQ(drawn.made, a.stats.made);
        CHECK_EQ(drawn.listed, 0u);
        CHECK_EQ(drawn.drawn, listed_draws);
    }
    // Its shutdown wrote version 13 with every key.
    const ListFile rewritten(path);
    CHECK_EQ(rewritten.key_version, 15u);
    CHECK_EQ(rewritten.count(1), a.stats.pipelines + a.stats.made);
    std::filesystem::remove_all(dir);
}

TEST_CASE("gpu render: the list keeps specialized pipelines with the switch off") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list_off";
    const std::string path = (dir / "pipelines.slpc").string();
    const Listed a = list_scene(path);
    {
        // C: the switch never on, and a material A had not, whose pipeline makes the list stale.
        Library lib(SL_RENDER_SINK_GPU, path.c_str());
        const SpecialScene scene;
        REQUIRE_EQ(scene.submit(material(SL_BLEND_ADD)), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        const Special c = special();
        CHECK_EQ(c.pipelines, a.stats.pipelines + 1);
        CHECK_EQ(c.making, a.stats.made);
        CHECK_EQ(c.made, 0u);
        CHECK_EQ(c.drawn, 0u);
    }
    // C's shutdown wrote the held keys beside the new material's.
    ListFile list(path);
    CHECK_EQ(list.count(1), a.stats.pipelines + 1 + a.stats.made);
    Library lib(SL_RENDER_SINK_GPU, path.c_str());
    const Special d = special();
    CHECK_EQ(d.warmed, a.stats.pipelines + 1);
    CHECK_EQ(d.making, a.stats.made);
}

TEST_CASE("gpu render: a record naming no valid specialization is refused") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list_refused";
    const std::string path = (dir / "pipelines.slpc").string(), altered = (dir / "altered.slpc").string();
    const Listed a = list_scene(path);
    const ListFile list(path);
    REQUIRE_EQ(list.format, 2u);
    REQUIRE_EQ(list.key_version, 15u);
    REQUIRE_EQ(list.sizes.size(), size_t{2});
    REQUIRE_EQ(list.sizes[0], 364u);
    REQUIRE_EQ(list.sizes[1], 64u);
    REQUIRE_EQ(list.count(1), a.stats.pipelines + a.stats.made);

    // Each way a file is altered, and the specialized keys and the general ones it has the sink refuse.
    struct Refused {
        uint32_t specialized, general;
    };
    struct Alteration {
        const char* what;
        std::function<Refused(ListFile&)> alter;
    };
    // The first key of `combiner`'s shader that names a specialization, or that names none.
    const auto key_of = [](ListFile& l, uint8_t combiner, bool specialized) {
        uint32_t n = 0;
        while (n < l.count(1) && (l.record(1, n)[7] != combiner || (l.named(n) != 0) != specialized))
            ++n;
        REQUIRE(n < l.count(1));
        return n;
    };
    const std::vector<Alteration> alterations = {
        {"a key naming a record past table 0",
         [&](ListFile& l) {
             l.name(key_of(l, 1, true), static_cast<uint16_t>(l.count(0) + 1));
             return Refused{1, 0};
         }},
        {"a stage's alpha input of 8",
         [](ListFile& l) {
             l.set_word(0, 13, (l.word(0, 13) & ~15u) | 8u);
             return Refused{l.naming(1), 0};
         }},
        {"bit 3 of the flags",
         [](ListFile& l) {
             l.set_word(0, 0, l.word(0, 0) | 8u);
             return Refused{l.naming(1), 0};
         }},
        {"a nonzero inputs word",
         [](ListFile& l) {
             l.set_word(0, 2, 1);
             return Refused{l.naming(1), 0};
         }},
        {"a generator's word past the count",
         [](ListFile& l) {
             l.set_word(0, ListFile::texgens + 7, 1);
             return Refused{l.naming(1), 0};
         }},
        {"a channel's attenuation of 3",
         [](ListFile& l) {
             l.set_word(0, ListFile::channels + 3, l.word(0, ListFile::channels + 3) | 3u << 5);
             return Refused{l.naming(1), 0};
         }},
        {"an emboss generator 0, which has no earlier one",
         [](ListFile& l) {
             const uint32_t g = l.generating();
             l.set_word(g, ListFile::texgens, (l.word(g, ListFile::texgens) & ~3u) | SL_TEXGEN_EMBOSS);
             return Refused{l.naming(static_cast<uint16_t>(g + 1)), 0};
         }},
        {"a specialized number on a key without a combiner",
         [&](ListFile& l) {
             l.name(key_of(l, 0, false), 1);
             return Refused{0, 1};
         }},
        {"the gradients bit on a key that names no specialization",
         [&](ListFile& l) {
             l.record(1, key_of(l, 1, false))[7] |= 0x80;
             return Refused{0, 1};
         }},
        {"a shadows level on a key without a combiner",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 0, false), 1);
             return Refused{0, 1};
         }},
        {"a shadows level on a key that names no specialization",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 1, false), 1);
             return Refused{0, 1};
         }},
        {"a shadows level past rays",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 1, true), 5);
             return Refused{1, 0};
         }},
        {"a shadows level, not lit at each pixel, for a specialization that lights a channel",
         [](ListFile& l) {
             const auto g = static_cast<uint16_t>(l.generating() + 1);
             uint32_t n = 0;
             while (n < l.count(1) && (l.record(1, n)[7] != 1 || l.named(n) != g))
                 ++n;
             REQUIRE(n < l.count(1));
             l.set_shadows(n, 1);
             return Refused{1, 0};
         }},
        {"the coverage bit on a key without a combiner",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 0, false), 8);
             return Refused{0, 1};
         }},
        {"the coverage bit on a key that names no specialization",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 1, false), 8);
             return Refused{0, 1};
         }},
        {"the coverage bit for a specialization whose alpha has no edge to smooth",
         [](ListFile& l) {
             const auto g = static_cast<uint16_t>(l.generating() + 1);
             uint32_t n = 0;
             while (n < l.count(1) && (l.record(1, n)[7] != 1 || l.named(n) != g))
                 ++n;
             REQUIRE(n < l.count(1));
             l.set_shadows(n, 8);
             return Refused{1, 0};
         }},
        {"a reflect roughness without a blend of the mirror",
         [&](ListFile& l) {
             l.set_shadows(key_of(l, 1, true), 0x40);
             return Refused{1, 0};
         }},
        {"a depth-writing shader for a specialization with no depth texture",
         [](ListFile& l) {
             uint32_t n = 0;
             while (n < l.count(1) && (l.record(1, n)[7] != 1 || l.named(n) == 0 || (l.word(l.named(n) - 1u, 7) & 3u)))
                 ++n;
             REQUIRE(n < l.count(1));
             l.record(1, n)[7] = 3;
             return Refused{1, 0};
         }},
    };

    sl_log_set_level("render", SL_LOG_WARN);
    for (const Alteration& alteration : alterations) {
        const int failures = ::sonar::test::case_failures();
        ListFile changed = list;
        const Refused refused = alteration.alter(changed);
        REQUIRE(refused.specialized + refused.general > 0);
        changed.write(altered);
        {
            // It starts holding the keys not refused, and says so once.
            const SpecialWarnings warnings("records the GPU sink refuses", "could not be written");
            Library lib(SL_RENDER_SINK_GPU, altered.c_str());
            const Special init = special();
            CHECK_EQ(init.making, a.stats.made - refused.specialized);
            CHECK_EQ(init.warmed, a.stats.pipelines - refused.general);
            CHECK_EQ(warnings.count(0), 1);
            // A's frame with the wait and the switch on: A's picture, by the specialized shaders.
            const SpecialScene scene;
            REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
            REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
            REQUIRE_EQ(scene.submit(material(), generating()), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            CHECK(target_pixels() == a.picture);
            const Special drawn = special();
            CHECK_EQ(drawn.drawn, listed_draws);
            CHECK_EQ(drawn.made, a.stats.made);
            CHECK_EQ(drawn.listed, a.stats.made - refused.specialized);
            CHECK_EQ(drawn.pipelines, a.stats.pipelines);
            CHECK_EQ(warnings.count(1), 0);
        }
        {
            // Its shutdown rewrote the list: read with every key held and nothing refused.
            const SpecialWarnings warnings("records the GPU sink refuses", "could not be written");
            Library lib(SL_RENDER_SINK_GPU, altered.c_str());
            const Special init = special();
            CHECK_EQ(init.making, a.stats.made);
            CHECK_EQ(init.warmed, a.stats.pipelines);
            CHECK_EQ(warnings.count(0), 0);
        }
        if (::sonar::test::case_failures() != failures)
            std::fprintf(stderr, "  the list altered with %s\n", alteration.what);
    }
    sl_log_set_level("render", SL_LOG_DEFAULT);
    std::filesystem::remove_all(dir);
}

TEST_CASE("gpu render: a listed key of the mirror or the surface pass is held, and the list kept") {
    const std::filesystem::path dir = std::filesystem::path(SONAR_TEST_TMP_DIR) / "special_list_reflect";
    const std::string path = (dir / "pipelines.slpc").string(), altered = (dir / "altered.slpc").string();
    const Listed a = list_scene(path);
    ListFile list(path);
    // A key of the opaque plain shader naming a specialization, unlit, its depth and writes a material's defaults.
    uint32_t plain = 0;
    while (plain < list.count(1) &&
           !(list.record(1, plain)[7] == 1 && list.named(plain) != 0 && list.record(1, plain)[4] == SL_BLEND_OPAQUE &&
             list.record(1, plain)[6] == 0 && list.record(1, plain)[46] == 0 && list.record(1, plain)[47] == 0 &&
             list.record(1, plain)[60] == 0))
        ++plain;
    REQUIRE(plain < list.count(1));
    // A key the mirror draws (target 0xFF), and one the surface pass draws (0xFE, its reflects 3 at roughness 0), as
    // the sink writes them with reflections on: each names its specialization, which the key itself holds only once
    // it is read.
    for (const auto& [target, shadows] : {std::pair<uint8_t, uint8_t>{0xFF, 0}, {0xFE, 0x30}}) {
        ListFile changed = list;
        changed.record(1, plain)[47] = target;
        changed.set_shadows(plain, shadows);
        changed.write(altered);
        const std::vector<uint8_t> bytes = file_bytes(altered);
        {
            const SpecialWarnings warnings("records the GPU sink refuses", "could not be written");
            Library lib(SL_RENDER_SINK_GPU, altered.c_str());
            const Special init = special();
            CHECK_EQ(init.making, a.stats.made);
            CHECK_EQ(init.warmed, a.stats.pipelines);
            CHECK_EQ(warnings.count(0), 0);
        }
        // Nothing refused: the shutdown kept the list.
        CHECK(file_bytes(altered) == bytes);
    }
    std::filesystem::remove_all(dir);
}

namespace {

// GX's perspective projection as emu64 makes it: a 90-degree view from 1 to 50, depth 0 at the near plane.
sl_mat44 effects_projection() {
    const float n = 1.0f, f = 50.0f;
    sl_mat44 p{};
    p.m[0][0] = p.m[1][1] = 1.0f;
    p.m[2][2] = -f / (f - n);
    p.m[2][3] = -(f * n) / (f - n);
    p.m[3][2] = -1.0f;
    return p;
}

// A scene for the effects, in the view's own space: a floor, a wall behind it and a white card standing on the floor,
// floor and wall at a grey `shade`; with `standing`, that mesh drawn white in place of the card; with `pane`'s
// material, a pane after them, nearer, across the card's foot and the wall's, which covers pixels 24 to 39 across and
// 36 to 44 down; then, with `overlay`, a 2D view drawing a white quad at the top left.
class EffectScene {
  public:
    EffectScene()
        : floor_(floor_mesh()), wall_(quad(-4.0f, -1.0f, 4.0f, 3.0f, -6.0f)),
          card_(quad(-0.5f, -1.0f, 0.5f, 0.0f, -4.0f)), pane_(quad(-0.5f, -0.8f, 0.5f, -0.2f, -2.0f)),
          corner_(quad(-1.0f, 0.5f, -0.5f, 1.0f, 0.5f)), opaque_(material(SL_BLEND_OPAQUE, SL_CULL_NONE)) {}

    // The scene view from the next present on: one of its own, which goes on from no previous present, and seen
    // through `eye`.
    void cut() const { ++id_; }
    void look(const sl_mat34& eye) const { eye_ = eye; }

    // Records the scene's views into `frame`; a copy of the scene view's pixels into `copy` when it is a texture.
    void record(sl_frame* frame, float shade, bool card, bool overlay, sl_texture copy = {0}, sl_material pane = {0},
                sl_mesh standing = {0}) const {
        sl_view_desc scene = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.05f, 0.05f, 0.1f, 1.0f});
        scene.camera.view = eye_;
        scene.camera.projection = effects_projection();
        scene.id = id_;
        const sl_view v = sl_frame_view(frame, &scene);
        const sl_vec4 grey{shade, shade, shade, 1.0f};
        draw(frame, v, {floor_, opaque_, grey});
        draw(frame, v, {wall_, opaque_, grey});
        if (standing.id)
            draw(frame, v, {standing, opaque_});
        else if (card)
            draw(frame, v, {card_, opaque_});
        if (pane.id)
            draw(frame, v, {pane_, pane});
        if (copy.id) {
            sl_copy_desc c{};
            c.view = v;
            c.texture = copy;
            c.format = SL_COPY_RGBA8;
            REQUIRE_EQ(sl_frame_copy(frame, &c), SL_OK);
        }
        if (overlay) {
            const sl_view_desc ui = view(SL_VIEW_2D);
            draw(frame, sl_frame_view(frame, &ui), {corner_, opaque_});
        }
    }
    void present(float shade, bool card, bool overlay, sl_texture copy = {0}, sl_material pane = {0},
                 sl_mesh standing = {0}) const {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        record(frame, shade, card, overlay, copy, pane, standing);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }

  private:
    // y -1 from z -1.2 to -12, wound counter-clockwise as seen from above.
    static sl_mesh floor_mesh() {
        const float v[] = {-4, -1, -1.2f, 4, -1, -1.2f, 4, -1, -12, -4, -1, -1.2f, 4, -1, -12, -4, -1, -12};
        return mesh(v, 6);
    }
    sl_mesh floor_, wall_, card_, pane_, corner_;
    sl_material opaque_;
    mutable uint64_t id_ = 0; // 0: the frame's first view, which goes on from the last present's first
    mutable sl_mat34 eye_ = Mat34{};
};

sl_render_stats effect_stats() {
    sl_render_stats stats{};
    sl_render_get_stats(&stats);
    return stats;
}

// Whether every color byte of `a` is at least `b`'s (most) or at most it (!most), every alpha the same, and some
// color byte differs.
bool every_byte(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, bool most) {
    if (a.size() != b.size())
        return false;
    bool differs = false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (i % 4 == 3) {
            if (a[i] != b[i])
                return false;
            continue;
        }
        if (most ? a[i] < b[i] : a[i] > b[i])
            return false;
        differs = differs || a[i] != b[i];
    }
    return differs;
}

} // namespace

TEST_CASE("gpu render: an effect turned on and then off draws the picture of the effects never on") {
    Library lib;
    // An occlusion's reach the 64-pixel target shows: at the default the creases there are under a texel.
    sl_effects_tuning reach{};
    reach.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&reach), SL_OK);
    const EffectScene scene;
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> off = target_pixels();
    const uint64_t hash = sl_render_frame_hash();
    CHECK_EQ(effect_stats().bloom_presents, 0u);

    // Bloom adds to every pixel, and ambient occlusion darkens; neither changes the alpha or the frame's hash.
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> bloom = target_pixels();
    CHECK(every_byte(bloom, off, true));
    CHECK_EQ(sl_render_frame_hash(), hash);
    // Faint adds less.
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_FAINT), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> faint = target_pixels();
    CHECK(every_byte(faint, off, true));
    CHECK(every_byte(faint, bloom, false));
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_OFF), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> occlusion = target_pixels();
    CHECK(every_byte(occlusion, off, false));
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_SUBTLE), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> both = target_pixels();
    CHECK(both != off);
    CHECK(both != bloom);
    CHECK(both != occlusion);
    sl_render_stats stats = effect_stats();
    CHECK_EQ(stats.bloom_presents, 3u);
    CHECK_EQ(stats.occlusion_presents, 2u);
    CHECK_EQ(stats.effects_unplaced, 0u);

    // Off again: the picture of the first present, at once and after the textures are released.
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_OFF), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(0), SL_OK);
    for (int i = 0; i < 2; ++i) {
        scene.present(0.3f, true, false);
        CHECK(target_pixels() == off);
        CHECK_EQ(sl_render_frame_hash(), hash);
    }
    stats = effect_stats();
    CHECK_EQ(stats.bloom_presents, 3u);
    CHECK_EQ(stats.occlusion_presents, 2u);

    // A tuning out of range is refused; one in range is taken, also with the effects off.
    sl_effects_tuning tuning{};
    tuning.bloom_threshold = 1.5f;
    CHECK_EQ(sl_render_set_effects_tuning(&tuning), SL_ERROR_INVALID_ARGUMENT);
    tuning.bloom_threshold = 0.9f;
    tuning.occlusion_radius = 0.1f;
    CHECK_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    CHECK_EQ(sl_render_set_effects_tuning(nullptr), SL_OK);
}

TEST_CASE("gpu render: the game's 2D after the effect point takes no effect") {
    Library lib;
    const EffectScene scene;
    // A scene too dark to glow, and a white 2D quad over it: bloom on draws the picture of bloom off, the quad not
    // glowing.
    scene.present(0.2f, false, true);
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    scene.present(0.2f, false, true);
    CHECK(target_pixels() == off);
    CHECK_EQ(effect_stats().bloom_presents, 1u);
    // Ambient occlusion darkens the scene, but not the quad drawn over it.
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.2f, false, true);
    const Pixels on;
    for (uint32_t y = 0; y < size / 4; ++y)
        for (uint32_t x = 0; x < size / 4; ++x)
            CHECK_PIXEL(on, x, y, 255, 255, 255, 255);
    CHECK_EQ(effect_stats().occlusion_presents, 1u);
}

TEST_CASE("gpu render: bloom takes only what a pixel has over the threshold") {
    Library lib;
    const EffectScene scene;
    // A floor and a wall at 0.7, light but under the default threshold of 0.8, and no card: nothing glows at any
    // strength, so bloom on draws the picture of bloom off.
    scene.present(0.7f, false, false);
    const std::vector<uint8_t> light = target_pixels();
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    scene.present(0.7f, false, false);
    CHECK(target_pixels() == light);
    // Under a threshold below that grey, it glows.
    sl_effects_tuning low{};
    low.bloom_threshold = 0.5f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&low), SL_OK);
    scene.present(0.7f, false, false);
    CHECK(every_byte(target_pixels(), light, true));
    REQUIRE_EQ(sl_render_set_effects_tuning(nullptr), SL_OK);

    // The white card is 0.2 over the threshold, so it gives 0.2 * 0.2 / (0.2 + 0.1) of white, 2/15. Strong adds 4
    // times a blur of that: some pixels gain, and none more than 4 * 2/15 of white, 136 of 255, and a step of
    // rounding.
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_OFF), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> on = target_pixels();
    REQUIRE(every_byte(on, off, true));
    int most = 0;
    for (size_t i = 0; i < on.size(); ++i)
        most = std::max(most, on[i] - off[i]);
    CHECK(most <= 137);
    CHECK_EQ(effect_stats().bloom_presents, 3u);
}

namespace {

// Whether `a` and `b` hold the same pixels from (x0, y0) to (x1, y1), the far edges out.
bool same_box(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t x0, uint32_t y0, uint32_t x1,
              uint32_t y1) {
    for (uint32_t y = y0; y < y1; ++y)
        for (uint32_t x = x0; x < x1; ++x)
            for (uint32_t c = 0; c < 4; ++c)
                if (a[(size_t{y} * size + x) * 4 + c] != b[(size_t{y} * size + x) * 4 + c])
                    return false;
    return true;
}

// The most any color byte of the box differs by between `a` and `b`.
int box_apart(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t x0, uint32_t y0, uint32_t x1,
              uint32_t y1) {
    int most = 0;
    for (uint32_t y = y0; y < y1; ++y)
        for (uint32_t x = x0; x < x1; ++x)
            for (uint32_t c = 0; c < 3; ++c) {
                const size_t i = (size_t{y} * size + x) * 4 + c;
                most = std::max(most, std::abs(int{a[i]} - int{b[i]}));
            }
    return most;
}

} // namespace

TEST_CASE("gpu render: a see-through draw hides the occlusion behind it by its share, from the first present on") {
    Library lib;
    // A native see-through pane, a grey of 3/4 at alpha 1 and written by no depth: it hides all of what is behind it,
    // which the occlusion reads, so the occlusion leaves it alone.
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    sl_combiner_desc grey = stage_of(SL_CC_KONST, SL_CA_KONST);
    grey.stages[0].konst_color = SL_KCSEL_3_4;
    grey.stages[0].konst_alpha = SL_KCSEL_1;
    sl_material_desc desc{};
    desc.blend = SL_BLEND_ALPHA;
    desc.cull = SL_CULL_NONE;
    desc.flags = SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_UNLIT;
    desc.combiner = &grey;
    const sl_material pane = sl_material_create(&desc);
    REQUIRE(pane.id != 0);
    // A reach the 64-pixel target shows: at the default the creases there are under a texel.
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    const EffectScene scene;
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> plain_off = target_pixels();
    scene.present(0.3f, true, false, {0}, pane);
    const std::vector<uint8_t> pane_off = target_pixels();

    // The present that turns it on draws the pane as the others do: inside its edges the picture of it off, and
    // darker past them. Without the pane, the creases there are darkened.
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.3f, true, false, {0}, pane);
    const std::vector<uint8_t> pane_on = target_pixels();
    CHECK(same_box(pane_on, pane_off, 25, 37, 39, 44));
    CHECK(every_byte(pane_on, pane_off, false));
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> plain_on = target_pixels();
    CHECK(!same_box(plain_on, plain_off, 25, 37, 39, 44));
    CHECK(every_byte(plain_on, plain_off, false));
    const sl_render_stats stats = effect_stats();
    CHECK_EQ(stats.occlusion_presents, 2u);
    CHECK_EQ(stats.draws_unspecialized, 0u);
}

TEST_CASE("gpu render: the occlusion leaves open ground alone at any angle it is seen at") {
    Library lib;
    // The floor below the wall's crease is open out to the near plane, seen from 14 to 39 degrees down; within the
    // reach of the crease it darkens, and nowhere past it.
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    const EffectScene scene;
    scene.present(0.3f, false, false);
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.3f, false, false);
    const std::vector<uint8_t> on = target_pixels();
    CHECK(!same_box(on, off, 0, 28, 64, 39));
    CHECK(same_box(on, off, 0, 40, 64, 64));
    CHECK(every_byte(on, off, false));
}

TEST_CASE("gpu render: the occlusion darkens ground and a wall seen at a steep slant evenly from pixel to pixel") {
    Library lib;
    // Seen from beside the wall, half from it and 1 above the floor, along it: the wall stands at x 0.5 in the view
    // and the floor at y -1, so their crease runs through column 32 + (row - 32) / 2, the wall right of it out to the
    // near plane at column 48 and the floor left of it and below. Near the crease either's w changes by more than
    // 1/20 from one pixel to the next, as that of ground seen at a grazing angle does. Away from the crease the
    // darkening falls down the floor's columns and along the wall's rows, no pixel lighter than the next one out:
    // matched to its texels by w alone, every other row or column lay behind its own surface's texels and lost their
    // darkening.
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    const EffectScene scene;
    // From (3.5, 0, -5.5), looking down -x.
    scene.look(Mat34{0.0f, 0.0f, -1.0f, -5.5f, 0.0f, 1.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, -3.5f});
    scene.present(0.3f, false, false);
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.3f, false, false);
    const std::vector<uint8_t> on = target_pixels();
    const auto dark = [&](uint32_t x, uint32_t y) {
        const size_t i = (size_t{y} * size + x) * 4;
        return int{off[i]} - int{on[i]};
    };
    // From 3 past the crease, which the texels astride it blur: the floor's columns 36 to 40 for 7 rows, and the
    // wall's rows 40 to 56 out to column 46, short of the near plane; by a step of rounding at most.
    uint32_t rises = 0;
    for (uint32_t x = 36; x <= 40; ++x) {
        const uint32_t crease = 32 + 2 * (x - 32);
        for (uint32_t y = crease + 4; y < crease + 10; ++y)
            rises += dark(x, y) > dark(x, y - 1) + 1 ? 1u : 0u;
    }
    for (uint32_t y = 40; y <= 56; ++y) {
        const uint32_t crease = 32 + (y - 32) / 2;
        for (uint32_t x = crease + 4; x < 47; ++x)
            rises += dark(x, y) > dark(x - 1, y) + 1 ? 1u : 0u;
    }
    CHECK_EQ(rises, 0u);
    CHECK(dark(36, 43) >= 8);
    CHECK(dark(44, 50) >= 4);
    CHECK(every_byte(on, off, false));
}

TEST_CASE("gpu render: a cut-out moved by part of an occlusion texel darkens the ground in front of it as before") {
    Library lib;
    // A fence standing on the floor where the card stands, 4 from the eye: 8 slats a pixel wide and a pixel apart, as
    // a cut-out's leaves with holes finer than the occlusion's texels, 2 pixels on a side at the 64-pixel target. At w
    // 4 a pixel is 1/8 across, so the slats cover every other column from 24 + shift to 39 + shift, and rows 32 to 39.
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    const auto fence = [](int shift) {
        std::vector<float> v;
        for (int k = 0; k < 8; ++k) {
            const float x0 = static_cast<float>(2 * k + shift - 8) / 8.0f, x1 = x0 + 0.125f;
            const float slat[] = {x0, -1, -4, x1, -1, -4, x1, 0, -4, x0, -1, -4, x1, 0, -4, x0, 0, -4};
            v.insert(v.end(), std::begin(slat), std::end(slat));
        }
        return mesh(v.data(), static_cast<uint32_t>(v.size() / 3));
    };
    const sl_mesh at[2] = {fence(0), fence(1)};
    const EffectScene scene;
    scene.present(0.3f, false, false, {0}, {0}, at[0]);
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    // Each a view of its own, so each present shows its estimate alone, not blended with the last.
    std::vector<uint8_t> on[2];
    for (int shift = 0; shift < 2; ++shift) {
        scene.cut();
        scene.present(0.3f, false, false, {0}, {0}, at[shift]);
        on[shift] = target_pixels();
    }
    // The floor in front of the fence's foot, rows 40 to 47, from 2 columns left of it to 2 right: the fence darkens
    // it, and moved by half a texel, by as much within a level.
    CHECK(!same_box(on[0], off, 22, 40, 42, 48));
    CHECK(every_byte(on[0], off, false));
    CHECK_NEAR(box_apart(on[0], on[1], 22, 40, 42, 48), 0, 1);
}

TEST_CASE("gpu render: leaves filling part of each occlusion texel darken by part as much, and as much moved") {
    Library lib;
    // A bar 4 from the eye, rows 10 to 12, in front of leaves 5 from it against the clear background, the wall's top 6
    // from it below them: at w 5 a pixel is 5/32 across. The leaves fill rows 8 to 15 and columns 20 to 43, or are a
    // pixel in each 2 by 2, a quarter of each occlusion texel, as at a canopy's edge, and that pixel moved by a column.
    // The strongest occlusion, at a reach the 64-pixel target shows.
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    tuning.occlusion_strength = 4.0f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    const auto leaves = [](bool sparse, int shift) {
        std::vector<float> v;
        const auto rect = [&v](float x0, float y0, float x1, float y1, float z) {
            const float r[] = {x0, y0, z, x1, y0, z, x1, y1, z, x0, y0, z, x1, y1, z, x0, y1, z};
            v.insert(v.end(), std::begin(r), std::end(r));
        };
        constexpr float s = 5.0f / 32.0f;
        rect(-1.0f, 2.4f, 1.0f, 2.8f, -4.0f);
        if (!sparse)
            rect(-12.0f * s, 16.0f * s, 12.0f * s, 24.0f * s, -5.0f);
        for (int r = 8; sparse && r < 16; r += 2)
            for (int c = 20 + shift; c < 44; c += 2) {
                const float x = static_cast<float>(c - 32), y = static_cast<float>(31 - r);
                rect((x + 0.25f) * s, (y + 0.25f) * s, (x + 0.75f) * s, (y + 0.75f) * s, -5.0f);
            }
        return mesh(v.data(), static_cast<uint32_t>(v.size() / 3));
    };
    const sl_mesh at[3] = {leaves(false, 0), leaves(true, 0), leaves(true, 1)};
    const EffectScene scene;
    std::vector<uint8_t> off[3], on[3];
    for (int k = 0; k < 3; ++k) {
        scene.present(0.3f, false, false, {0}, {0}, at[k]);
        off[k] = target_pixels();
    }
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    for (int k = 0; k < 3; ++k) {
        scene.cut(); // its estimate alone
        scene.present(0.3f, false, false, {0}, {0}, at[k]);
        on[k] = target_pixels();
    }
    // The darkening summed over the leaves' pixels in row r from column 24 + shift to 38 + shift.
    const auto darkening = [&](int k, int shift, int r) {
        int sum = 0;
        for (int c = 24 + shift; c < 40; c += 2) {
            const size_t i = (static_cast<size_t>(r) * size + static_cast<size_t>(c)) * 4;
            sum += int{off[k][i]} - int{on[k][i]};
        }
        return sum;
    };
    // Row 14, below the bar: the leaves filling it darken, those filling a quarter of each texel by part of that, where
    // a texel taking its nearest w darkened them as much; moved by a column, by as much. Row 16, the wall's top below
    // the leaves: they darken it by part of what filling it does, and as much moved.
    for (const int r : {14, 16}) {
        const int filled = darkening(0, 0, r), quarter = darkening(1, 0, r), moved = darkening(2, 1, r);
        CHECK(filled > 300);
        CHECK(quarter > 0);
        CHECK(quarter * 3 < filled);
        CHECK_NEAR(moved, quarter, filled / 16);
    }
}

TEST_CASE("gpu render: the occlusion of a view that goes on keeps part of the last present's, and a cut none") {
    Library lib;
    sl_effects_tuning tuning{};
    tuning.occlusion_radius = 0.25f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    const EffectScene scene;
    // The scene alone, each a view of its own: from the eye, and from 1/20 to its right, under half a pixel at the
    // card.
    const sl_mat34 still = Mat34{}, moved = Mat34::from_translation(Vec3{-0.05f, 0.0f, 0.0f});
    scene.cut();
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> still_alone = target_pixels();
    scene.look(moved);
    scene.cut();
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> moved_alone = target_pixels();

    // A view that goes on with its camera still: the picture alone, present after present, within a level of
    // rounding.
    scene.look(still);
    scene.cut();
    scene.present(0.3f, true, false);
    for (int i = 0; i < 3; ++i) {
        scene.present(0.3f, true, false);
        CHECK(box_apart(target_pixels(), still_alone, 0, 0, size, size) <= 1);
    }
    // Its camera moved: the kept occlusion blends in, so not the picture alone, but near it.
    scene.look(moved);
    scene.present(0.3f, true, false);
    const std::vector<uint8_t> moved_on = target_pixels();
    CHECK(moved_on != moved_alone);
    const int apart = box_apart(moved_on, moved_alone, 0, 0, size, size);
    CHECK(apart <= 12); // 9 on the host GPU
    // A cut: the picture alone, byte for byte.
    scene.cut();
    scene.present(0.3f, true, false);
    CHECK(target_pixels() == moved_alone);
    CHECK_EQ(effect_stats().occlusion_presents, 8u);
}

TEST_CASE("gpu render: a frame with no scene view draws no effect, and counts it") {
    Library lib;
    const sl_mesh white = quad(-0.5f, -0.5f, 0.5f, 0.5f, 0.5f);
    const sl_material opaque = material();
    // An orthographic view, as the identity camera is, then a 2D one: no view of the scene.
    const auto present_flat = [&] {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc flat = view();
        draw(frame, sl_frame_view(frame, &flat), {white, opaque});
        const sl_view_desc ui = view(SL_VIEW_2D);
        draw(frame, sl_frame_view(frame, &ui), {quad(-1.0f, 0.5f, -0.5f, 1.0f, 0.5f), opaque});
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    };
    present_flat();
    const std::vector<uint8_t> off = target_pixels();
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    present_flat();
    CHECK(target_pixels() == off);
    const sl_render_stats stats = effect_stats();
    CHECK_EQ(stats.effects_unplaced, 1u);
    CHECK_EQ(stats.bloom_presents, 0u);
    CHECK_EQ(stats.occlusion_presents, 0u);
}

TEST_CASE("gpu render: a copy before the effect point holds the picture of the effects off") {
    Library lib;
    const EffectScene scene;
    const sl_material opaque = material();
    const sl_mesh textured = textured_mesh();
    sl_texture_desc texture_desc{};
    texture_desc.width = texture_desc.height = size;
    texture_desc.format = SL_TEXTURE_RGBA8;
    texture_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copied = sl_texture_create(&texture_desc);
    REQUIRE(copied.id != 0);
    // The scene copied before its 2D, then the copy drawn over the whole target in a frame of its own.
    const auto copy_drawn = [&] {
        scene.present(0.3f, true, true, copied);
        const std::vector<uint8_t> scene_pixels = target_pixels();
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view_desc desc = view();
        const sl_view v = sl_frame_view(frame, &desc);
        sl_texture_binding binding{};
        binding.texture = copied;
        sl_draw_desc d{};
        d.mesh = textured;
        d.material = opaque;
        d.color = {1, 1, 1, 1};
        d.textures = &binding;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        return std::pair{scene_pixels, target_pixels()};
    };
    const auto [scene_off, copy_off] = copy_drawn();
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    const auto [scene_on, copy_on] = copy_drawn();
    CHECK(scene_on != scene_off); // the effects drew into the target after the copy
    CHECK(copy_on == copy_off);
    const sl_render_stats stats = effect_stats();
    CHECK_EQ(stats.bloom_presents, 1u);
    CHECK_EQ(stats.effects_unplaced, 1u); // the frame that draws the copy has no scene
}

TEST_CASE("gpu render: below the render scale the effects keep to the drawn region") {
    LibraryAt lib(640, 480, 2);
    const EffectScene scene;
    REQUIRE_EQ(sl_render_set_bloom(SL_BLOOM_STRONG), SL_OK);
    REQUIRE_EQ(sl_render_set_ambient_occlusion(1), SL_OK);
    scene.present(0.3f, true, true);
    check_drawn(32, 1280, 960);
    REQUIRE_EQ(sl_render_set_draw_scale(24), SL_OK);
    scene.present(0.3f, true, true);
    check_drawn(24, 960, 720);
    const Target t;
    REQUIRE_EQ(t.width(), 1280u);
    // Past the region black, and in it the scene.
    CHECK_EQ(exactly(t, 0, 0, 960, 720, black), 0u);
    CHECK_EQ(exactly(t, 960, 0, 1280, 960, black), 320u * 960u);
    CHECK_EQ(exactly(t, 0, 720, 960, 960, black), 960u * 240u);
    const sl_render_stats stats = effect_stats();
    CHECK_EQ(stats.bloom_presents, 2u);
    CHECK_EQ(stats.occlusion_presents, 2u);
}

TEST_CASE("gpu render: bounce lighting adds indirect light near bright surfaces and leaves black sky untouched") {
    Library lib;
    const EffectScene scene;
    // A floor meeting a bright wall, with clear black sky above: bounce off is the baseline.
    scene.present(0.45f, true, false);
    const std::vector<uint8_t> off = target_pixels();

    REQUIRE_EQ(sl_render_set_bounce_lighting(1), SL_OK);
    scene.present(0.45f, true, false);
    const std::vector<uint8_t> on = target_pixels();
    CHECK(every_byte(on, off, true));
    // Shaded geometry receives clearly perceptible indirect bounce, while black sky/void stays untouched.
    int peak = 0;
    for (size_t i = 0; i < on.size(); i += 4) {
        if (off[i] == 0 && off[i + 1] == 0 && off[i + 2] == 0) {
            CHECK_EQ(on[i], 0u);
            CHECK_EQ(on[i + 1], 0u);
            CHECK_EQ(on[i + 2], 0u);
        } else {
            for (size_t c = 0; c < 3; ++c)
                peak = std::max(peak, int{on[i + c]} - int{off[i + c]});
        }
    }
    CHECK(peak >= 4);

    // Turning bounce back off returns bit-for-bit to the baseline.
    REQUIRE_EQ(sl_render_set_bounce_lighting(0), SL_OK);
    scene.present(0.45f, true, false);
    CHECK(target_pixels() == off);
}

TEST_CASE("gpu render: the sink's features are the backend's it made, and mark the video settings they gate") {
    // Registered before the renderer starts, so its start marks them, as a window's bind does.
    Library lib;
    sl_render_shutdown();
    sl_setting_desc desc{};
    desc.key = "sonar.video.bloom";
    desc.type = SL_SETTING_INT;
    desc.apply = SL_SETTING_APPLY_NOW;
    sl_setting bloom{};
    REQUIRE_EQ(sl_settings_register(&desc, &bloom), SL_OK);
    REQUIRE_EQ(sl_settings_set_available(bloom, 0, "not yet"), SL_OK);
    // The shadows' choices, rays not chosen: the sink can still trace them later wherever the build and GPU have ray
    // queries.
    static const char* const shadow_choices[] = {"off", "low", "medium", "high", "rays"};
    desc.key = "sonar.video.shadows";
    desc.type = SL_SETTING_CHOICE;
    desc.choices = shadow_choices;
    desc.choice_count = 5;
    sl_setting shadows{};
    REQUIRE_EQ(sl_settings_register(&desc, &shadows), SL_OK);
    sl_render_desc render{};
    render.sink = SL_RENDER_SINK_GPU;
    render.width = render.height = size;
    REQUIRE_EQ(sl_render_init(&render), SL_OK);
    // SDL_GPU declares every feature; a device that takes SPIR-V makes the native shaders', and every device the
    // post chain's, the effects' and, running compute, the morph targets'; the scene of rays where the build and GPU
    // have ray queries.
    const uint32_t features = sl_render_get_features();
    CHECK_EQ(features & ~uint32_t{0x3ff}, 0u);
    CHECK((features & SL_RENDER_FEATURE_NATIVE_MATERIALS) != 0);
    CHECK((features & SL_RENDER_FEATURE_ADDED_LIGHTS) != 0);
    CHECK((features & SL_RENDER_FEATURE_POST) != 0);
    CHECK((features & SL_RENDER_FEATURE_BLOOM) != 0);
    CHECK((features & SL_RENDER_FEATURE_MORPH) != 0);
    sl_setting_info info{};
    REQUIRE_EQ(sl_settings_get_info(bloom, &info), SL_OK);
    CHECK_EQ(info.unavailable, 0);
    // Without ray queries, the rays choice says why, by the build or the GPU, and what is drawn instead; with them it
    // has no note. The others and the setting stay available.
    REQUIRE_EQ(sl_settings_get_info(shadows, &info), SL_OK);
    CHECK_EQ(info.unavailable, 0);
    for (uint32_t i = 0; i < 4; ++i)
        CHECK(sl_settings_get_choice_note(shadows, i) == nullptr);
    const char* const note = sl_settings_get_choice_note(shadows, 4);
    if (features & SL_RENDER_FEATURE_RAYS) {
        CHECK(note == nullptr);
    } else {
        REQUIRE(note != nullptr);
        CHECK((std::string_view(note).starts_with("This build has no ray queries: medium shadow maps") ||
               std::string_view(note).starts_with("This GPU has no ray queries: medium shadow maps") ||
               std::string_view(note).starts_with("This graphics backend has no ray queries: medium shadow maps")));
    }
    sl_render_shutdown();
    CHECK_EQ(sl_render_get_features(), 0u);
}

TEST_CASE("gpu render: smoothed text changes only a text draw's pixels, and off draws as before") {
    // A 4 by 4 page drawn over the whole target, then again as a glyph over its middle half, nearer; each sampled by
    // a combiner that passes the texel through, both magnified, so a cubic reads other values than the bilinear blend.
    struct Vertex {
        float x, y, z;
        float u, v;
    };
    const auto square = [](float x0, float y0, float x1, float y1, float z) {
        const Vertex v[] = {{x0, y0, z, 0, 1}, {x1, y0, z, 1, 1}, {x1, y1, z, 1, 0},
                            {x0, y0, z, 0, 1}, {x1, y1, z, 1, 0}, {x0, y1, z, 0, 0}};
        static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                         {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        sl_mesh_desc desc{};
        desc.vertex_count = 6;
        desc.vertex_stride = sizeof(Vertex);
        desc.attributes = attributes;
        desc.attribute_count = 2;
        desc.vertices = v;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = 0;
    s.texcoord = 0;
    s.channel = SL_COLOR_ZERO;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    const sl_combiner_params params{};
    uint8_t texels[4 * 4 * 4];
    for (uint32_t k = 0; k < sizeof texels; ++k)
        texels[k] = static_cast<uint8_t>((k * 97 + 31) % 256);

    // The two draws' pixels and the frame's hash: smoothed text set or not before them, or set and then unset.
    enum class Smooth { never, on, on_then_off };
    const auto run = [&](Smooth smooth) {
        Library lib;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        if (smooth != Smooth::never)
            REQUIRE_EQ(sl_render_set_smooth_text(1), SL_OK);
        if (smooth == Smooth::on_then_off)
            REQUIRE_EQ(sl_render_set_smooth_text(0), SL_OK);
        const sl_mesh page = square(-1.0f, -1.0f, 1.0f, 1.0f, 0.5f), glyph = square(-0.5f, -0.5f, 0.5f, 0.5f, 0.25f);
        sl_texture_desc td{};
        td.width = td.height = 4;
        td.format = SL_TEXTURE_RGBA8;
        td.data = texels;
        const sl_texture texture = sl_texture_create(&td);
        sl_material_desc material_desc{};
        material_desc.cull = SL_CULL_NONE;
        material_desc.combiner = &combiner;
        const sl_material mat = sl_material_create(&material_desc);
        REQUIRE((texture.id != 0 && mat.id != 0));
        sl_texture_binding binding{};
        binding.texture = texture;
        binding.sampler.wrap_u = binding.sampler.wrap_v = SL_WRAP_CLAMP;
        for (uint32_t pass = 0; pass < 2; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view_desc desc = view();
            const sl_view v = sl_frame_view(frame, &desc);
            for (const sl_mesh m : {page, glyph}) {
                sl_draw_desc d{};
                d.mesh = m;
                d.material = mat;
                d.textures = &binding;
                d.texture_count = 1;
                d.combiner_params = &params;
                d.cls = m.id == glyph.id ? SL_DRAW_CLASS_HUD : SL_DRAW_CLASS_WORLD;
                d.flags = m.id == glyph.id ? SL_DRAW_TEXT : 0u;
                REQUIRE_EQ(sl_frame_draw(frame, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(size_t{size} * size * 4);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        return std::pair{pixels, sl_render_frame_hash()};
    };
    const auto [before, before_hash] = run(Smooth::never);
    const auto [smoothed, smoothed_hash] = run(Smooth::on);
    const auto [after, after_hash] = run(Smooth::on_then_off);
    CHECK(after == before);
    CHECK_EQ(after_hash, before_hash);
    CHECK_EQ(smoothed_hash, before_hash); // the frame is the same frame
    uint32_t inside = 0, outside = 0;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x) {
            const size_t at = (size_t{y} * size + x) * 4;
            const bool differ = std::memcmp(&before[at], &smoothed[at], 4) != 0;
            const bool in_glyph = x >= size / 4 && x < size * 3 / 4 && y >= size / 4 && y < size * 3 / 4;
            (in_glyph ? inside : outside) += differ ? 1u : 0u;
        }
    std::printf("  smoothed: %u of the glyph's %u pixels changed, %u outside it\n", inside, size * size / 4, outside);
    CHECK(inside > 0);
    CHECK_EQ(outside, 0u);
}

namespace {

// Vertex with position, normal, and RGBA color for 3D shadow GPU tests.
struct ShadowTestVertex {
    float p[3];
    float n[3];
    uint8_t c[4];
};

const sl_vertex_attribute shadow_test_attrs[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                 {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                                 {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 24}};

sl_mesh shadow_test_mesh(const std::vector<ShadowTestVertex>& v) {
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(v.size());
    desc.vertex_stride = sizeof(ShadowTestVertex);
    desc.attributes = shadow_test_attrs;
    desc.attribute_count = 3;
    desc.primitive = SL_PRIMITIVE_TRIANGLES;
    desc.vertices = v.data();
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

void push_quad(std::vector<ShadowTestVertex>& out, Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n, uint8_t shade) {
    const ShadowTestVertex va{{a.x, a.y, a.z}, {n.x, n.y, n.z}, {shade, shade, shade, 255}};
    const ShadowTestVertex vb{{b.x, b.y, b.z}, {n.x, n.y, n.z}, {shade, shade, shade, 255}};
    const ShadowTestVertex vc{{c.x, c.y, c.z}, {n.x, n.y, n.z}, {shade, shade, shade, 255}};
    const ShadowTestVertex vd{{d.x, d.y, d.z}, {n.x, n.y, n.z}, {shade, shade, shade, 255}};
    out.insert(out.end(), {va, vb, vc, va, vc, vd});
}

sl_mesh shadow_test_box(Vec3 center, Vec3 half, uint8_t shade) {
    std::vector<ShadowTestVertex> v;
    const float x0 = center.x - half.x, x1 = center.x + half.x;
    const float y0 = center.y - half.y, y1 = center.y + half.y;
    const float z0 = center.z - half.z, z1 = center.z + half.z;
    push_quad(v, {x0, y1, z1}, {x1, y1, z1}, {x1, y1, z0}, {x0, y1, z0}, {0, 1, 0}, shade);  // +Y
    push_quad(v, {x0, y0, z0}, {x1, y0, z0}, {x1, y0, z1}, {x0, y0, z1}, {0, -1, 0}, shade); // -Y
    push_quad(v, {x0, y0, z1}, {x1, y0, z1}, {x1, y1, z1}, {x0, y1, z1}, {0, 0, 1}, shade);  // +Z
    push_quad(v, {x1, y0, z0}, {x0, y0, z0}, {x0, y1, z0}, {x1, y1, z0}, {0, 0, -1}, shade); // -Z
    push_quad(v, {x1, y0, z1}, {x1, y0, z0}, {x1, y1, z0}, {x1, y1, z1}, {1, 0, 0}, shade);  // +X
    push_quad(v, {x0, y0, z0}, {x0, y0, z1}, {x0, y1, z1}, {x0, y1, z0}, {-1, 0, 0}, shade); // -X
    return shadow_test_mesh(v);
}

sl_material shadow_test_material(bool lit, sl_cull cull) {
    sl_combiner_desc comb{};
    comb.stage_count = 1;
    comb.channel_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            comb.swap[t][c] = c;
    comb.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                            SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    comb.stages[0].alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                            SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    comb.stages[0].texture = SL_COMBINER_NO_TEXTURE;
    comb.stages[0].channel = SL_COLOR0A0;
    comb.stages[0].konst_color = SL_KCSEL_K0;
    comb.stages[0].konst_alpha = SL_KCSEL_K0_A;
    if (lit) {
        comb.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
    } else {
        comb.lighting[0] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,        SL_ATTENUATION_NONE};
    }
    comb.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 0, SL_DIFFUSE_NONE, SL_ATTENUATION_NONE};
    sl_material_desc md{};
    md.cull = cull;
    md.combiner = &comb;
    const sl_material m = sl_material_create(&md);
    REQUIRE(m.id != 0);
    return m;
}

sl_combiner_params shadow_test_params(uint8_t amb, uint8_t mat) {
    sl_combiner_params p{};
    for (int k = 0; k < 3; ++k) {
        p.ambient[0][k] = amb;
        p.material[0][k] = mat;
    }
    p.ambient[0][3] = p.material[0][3] = 255;
    return p;
}

sl_light shadow_test_key(sl_frame* f, Vec3 toward) {
    const float len = std::sqrt(toward.x * toward.x + toward.y * toward.y + toward.z * toward.z);
    const sl_mat34 at =
        Mat34::from_translation(Vec3{toward.x / len * 1e4f, toward.y / len * 1e4f, toward.z / len * 1e4f});
    const sl_xform xf = sl_xform_set(f, 0xD00u, &at, 0);
    REQUIRE(xf.id != 0);
    const sl_light_desc ld = {
        .xform = xf, .color = {255, 255, 255, 255}, .angle_attenuation = {1, 0, 0}, .distance_attenuation = {1, 0, 0}};
    const sl_light l = sl_frame_light(f, &ld);
    REQUIRE(l.id != 0);
    return l;
}

} // namespace

TEST_CASE("gpu render: doors and world casters avoid phantom, grazing self-shadow, and slide-flicker artifacts") {
    const auto run_recessed = [](bool with_door, sl_shadows shadow_level) {
        Library lib;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(shadow_level), SL_OK);
        const sl_material prelit = shadow_test_material(false, SL_CULL_NONE);
        const sl_material lit_back = shadow_test_material(true, SL_CULL_BACK);
        const sl_combiner_params p_prelit = shadow_test_params(0, 255);
        const sl_combiner_params p_lit = shadow_test_params(40, 220);

        std::vector<ShadowTestVertex> floor_v, wall_v;
        push_quad(floor_v, {-8, -1.5f, -1}, {8, -1.5f, -1}, {8, -1.5f, -12}, {-8, -1.5f, -12}, {0, 1, 0}, 210);
        // Solid prelit wall at z = -6 between the sun (from -Z/+Y) and the recessed lit door at z = -5.4.
        push_quad(wall_v, {-4, -1.5f, -6}, {4, -1.5f, -6}, {4, 3.0f, -6}, {-4, 3.0f, -6}, {0, 0, 1}, 180);
        const sl_mesh floor_m = shadow_test_mesh(floor_v);
        const sl_mesh wall_m = shadow_test_mesh(wall_v);
        const sl_mesh door_m = shadow_test_box({0, 0.0f, -5.4f}, {1.2f, 1.5f, 0.1f}, 220);
        const sl_mesh anchor_m = shadow_test_box({-7.0f, -1.0f, -8.0f}, {0.3f, 0.3f, 0.3f}, 200);

        for (int tick = 0; tick < 3; ++tick) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            sl_view_desc vd = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.1f, 0.1f, 0.1f, 1.0f});
            vd.camera.projection = effects_projection();
            const sl_view v = sl_frame_view(f, &vd);
            const sl_light key = shadow_test_key(f, {0.0f, 0.80f, -0.60f});
            sl_draw_desc d{};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.mesh = floor_m;
            d.material = prelit;
            d.combiner_params = &p_prelit;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            d.mesh = wall_m;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            d.mesh = anchor_m;
            d.material = lit_back;
            d.combiner_params = &p_lit;
            d.lights = &key;
            d.light_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            if (with_door) {
                d.mesh = door_m;
                REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        return Pixels().at(32, 50);
    };
    const auto check_recessed = [&](sl_shadows level) {
        const Rgba floor_no_door = run_recessed(false, level);
        const Rgba floor_with_recessed = run_recessed(true, level);
        CHECK(near(floor_with_recessed, floor_no_door, 2));
    };
    check_recessed(SL_SHADOWS_MEDIUM);
    {
        Library probe;
        if ((sl_render_get_features() & SL_RENDER_FEATURE_RAYS) != 0)
            check_recessed(SL_SHADOWS_RAYS);
    }

    // Grazing vertical double-sided lit door (both front-facing and back-viewed inverted normals, SL_CULL_NONE)
    // sliding open/closed: must stay uniformly lit with no self-shadow blotch or slide flicker.
    const auto run_grazing = [](sl_shadows shadow_level, float normal_z) {
        Library lib;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(shadow_level), SL_OK);
        const sl_material lit_none = shadow_test_material(true, SL_CULL_NONE);
        const sl_combiner_params p_lit = shadow_test_params(40, 220);

        std::vector<ShadowTestVertex> door_v;
        push_quad(door_v, {-2.0f, -1.5f, -4.0f}, {2.0f, -1.5f, -4.0f}, {2.0f, 1.5f, -4.0f}, {-2.0f, 1.5f, -4.0f},
                  {0, 0, normal_z}, 220);
        const sl_mesh door_m = shadow_test_mesh(door_v);
        std::vector<int> samples;
        const float shifts[4] = {0.0f, 0.09f, 0.18f, 0.27f};
        for (int tick = 0; tick < 6; ++tick) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            sl_view_desc vd = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.1f, 0.1f, 0.1f, 1.0f});
            vd.camera.projection = effects_projection();
            const sl_view v = sl_frame_view(f, &vd);
            const sl_light key = shadow_test_key(f, {0.0f, 0.96f, 0.28f * normal_z});
            const float sx = shifts[tick < 2 ? 0 : tick - 2];
            const sl_mat34 mat = Mat34::from_translation(Vec3{sx, 0.0f, 0.0f});
            const sl_xform xf = sl_xform_set(f, 0xD10u, &mat, 0);
            sl_draw_desc d{};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.mesh = door_m;
            d.material = lit_none;
            d.combiner_params = &p_lit;
            d.lights = &key;
            d.light_count = 1;
            d.xforms = &xf;
            d.xform_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
            if (tick >= 2)
                samples.push_back(Pixels().at(32, 32).r);
        }
        return samples;
    };
    for (const float nz : {1.0f, -1.0f}) {
        const std::vector<int> off = run_grazing(SL_SHADOWS_OFF, nz);
        const std::vector<int> med = run_grazing(SL_SHADOWS_MEDIUM, nz);
        REQUIRE_EQ(off.size(), size_t{4});
        REQUIRE_EQ(med.size(), size_t{4});
        for (size_t i = 0; i < 4; ++i)
            CHECK(std::abs(med[i] - off[i]) <= 2);
    }

    // Bevelled / tilted vertex normals on a vertical lit door directly under a tight prelit overhang with an overhead
    // moving ship along the sun ray: geometric face_normal avoids bevel self-shadowing and tight lit-receiver blocker
    // depth prevents the overhead ship from punching through the overhang onto the door.
    const auto run_bevel_overhang = [](sl_shadows shadow_level) {
        Library lib;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(shadow_level), SL_OK);
        const sl_material prelit = shadow_test_material(false, SL_CULL_NONE);
        const sl_material lit_mat = shadow_test_material(true, SL_CULL_BACK);
        const sl_material ship_mat = shadow_test_material(false, SL_CULL_BACK);
        const sl_combiner_params p_prelit = shadow_test_params(0, 255);
        const sl_combiner_params p_lit = shadow_test_params(40, 220);

        // Vertical lit door at z = -4 with tilted vertex normals (angled inward toward -Z / +Y as on bevelled doors).
        std::vector<ShadowTestVertex> door_v, roof_v;
        const float tilt = 0.70710678f;
        push_quad(door_v, {-2.0f, -1.5f, -4.0f}, {2.0f, -1.5f, -4.0f}, {2.0f, 1.5f, -4.0f}, {-2.0f, 1.5f, -4.0f},
                  {0.0f, tilt, tilt}, 220);
        // Tight prelit overhang directly above the door (y = 2.0, only 0.5 above door top) blocking the overhead ship.
        push_quad(roof_v, {-5.0f, 2.0f, -1.0f}, {5.0f, 2.0f, -1.0f}, {5.0f, 2.0f, -6.0f}, {-5.0f, 2.0f, -6.0f},
                  {0.0f, 1.0f, 0.0f}, 180);
        const sl_mesh door_m = shadow_test_mesh(door_v);
        const sl_mesh roof_m = shadow_test_mesh(roof_v);
        const sl_mesh ship_m = shadow_test_box({0.0f, 0.0f, 0.0f}, {3.0f, 0.8f, 3.0f}, 180);

        for (int tick = 0; tick < 3; ++tick) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            sl_view_desc vd = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.1f, 0.1f, 0.1f, 1.0f});
            vd.camera.projection = effects_projection();
            const sl_view v = sl_frame_view(f, &vd);
            const sl_light key = shadow_test_key(f, {0.0f, 0.80f, 0.60f});
            sl_draw_desc d{};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.mesh = roof_m;
            d.material = prelit;
            d.combiner_params = &p_prelit;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            const float sx = tick == 0 ? 1.5f : 0.0f;
            const sl_mat34 ship_mat34 = Mat34::from_translation(Vec3{sx, 8.0f, 2.0f});
            const sl_xform ship_xf = sl_xform_set(f, 0xD15u, &ship_mat34, 0);
            d.mesh = ship_m;
            d.material = ship_mat;
            d.xforms = &ship_xf;
            d.xform_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            d.mesh = door_m;
            d.material = lit_mat;
            d.combiner_params = &p_lit;
            d.lights = &key;
            d.light_count = 1;
            d.xforms = nullptr;
            d.xform_count = 0;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        return Pixels().at(32, 32).r;
    };
    const int bevel_off = run_bevel_overhang(SL_SHADOWS_OFF);
    CHECK(std::abs(run_bevel_overhang(SL_SHADOWS_HIGH) - bevel_off) <= 2);
    {
        Library probe;
        if ((sl_render_get_features() & SL_RENDER_FEATURE_RAYS) != 0)
            CHECK(std::abs(run_bevel_overhang(SL_SHADOWS_RAYS) - bevel_off) <= 2);
    }
}

TEST_CASE("gpu render: overhead moving objects cast shadows across steep angled geometry unless blocked by a roof") {
    const auto run = [](sl_shadows shadow_level, bool with_roof) {
        sl_render_desc rd{};
        rd.sink = SL_RENDER_SINK_GPU;
        rd.world_meter = 10.0f;
        Library lib(rd);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(shadow_level), SL_OK);
        const sl_material prelit = shadow_test_material(false, SL_CULL_NONE);
        const sl_material ship_mat = shadow_test_material(false, SL_CULL_BACK);
        const sl_material lit_mat = shadow_test_material(true, SL_CULL_BACK);
        const sl_combiner_params p_prelit = shadow_test_params(0, 255);
        const sl_combiner_params p_lit = shadow_test_params(40, 220);

        // Steep 60-degree prelit ramp centered at (0, 0, -5), facing (+Y, +Z) toward both camera and sun.
        std::vector<ShadowTestVertex> ramp_v, roof_v;
        push_quad(ramp_v, {-3.0f, -1.732f, -4.0f}, {3.0f, -1.732f, -4.0f}, {3.0f, 1.732f, -6.0f},
                  {-3.0f, 1.732f, -6.0f}, {0.0f, 0.5f, 0.866f}, 210);
        // Solid prelit roof hovering between the overhead ship and the ramp along the sun ray.
        push_quad(roof_v, {-8.0f, 14.25f, 4.0f}, {8.0f, 14.25f, 4.0f}, {8.0f, 14.25f, -6.0f}, {-8.0f, 14.25f, -6.0f},
                  {0, 1, 0}, 180);
        const sl_mesh ramp_m = shadow_test_mesh(ramp_v);
        const sl_mesh roof_m = shadow_test_mesh(roof_v);
        // Closed 3D ship centered at origin; placed 35 units up along the sun ray (+33.25 in Y, > 3 * world_meter).
        const sl_mesh ship_m = shadow_test_box({0, 0, 0}, {3.0f, 1.0f, 3.0f}, 180);
        const sl_mesh anchor_m = shadow_test_box({-7.0f, -1.0f, -8.0f}, {0.3f, 0.3f, 0.3f}, 200);

        for (int tick = 0; tick < 3; ++tick) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            sl_view_desc vd = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.1f, 0.1f, 0.1f, 1.0f});
            vd.camera.projection = effects_projection();
            const sl_view v = sl_frame_view(f, &vd);
            const sl_light key = shadow_test_key(f, {0.0f, 0.95f, 0.31f});
            sl_draw_desc d{};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.mesh = ramp_m;
            d.material = prelit;
            d.combiner_params = &p_prelit;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            if (with_roof) {
                d.mesh = roof_m;
                REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            }
            // Move ship laterally between tick 0 and tick 1 so it classifies as a moving world caster, landing directly
            // on the sun ray from (0, 0, -5) on ticks 1 and 2.
            const float sx = tick == 0 ? 1.5f : 0.0f;
            const sl_mat34 ship_mat34 = Mat34::from_translation(Vec3{sx, 33.25f, 5.85f});
            const sl_xform ship_xf = sl_xform_set(f, 0xD20u, &ship_mat34, 0);
            d.mesh = ship_m;
            d.material = ship_mat;
            d.xforms = &ship_xf;
            d.xform_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);

            d.mesh = anchor_m;
            d.material = lit_mat;
            d.combiner_params = &p_lit;
            d.lights = &key;
            d.light_count = 1;
            d.xforms = nullptr;
            d.xform_count = 0;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        return Pixels().at(32, 32).r;
    };
    const int ramp_off = run(SL_SHADOWS_OFF, false);
    const auto check_level = [&](sl_shadows level) {
        const int ramp_open = run(level, false);
        const int ramp_roofed = run(level, true);
        CHECK(ramp_open < ramp_off - 30);
        CHECK(std::abs(ramp_roofed - ramp_off) <= 3);
    };
    check_level(SL_SHADOWS_MEDIUM);
    {
        Library probe;
        if ((sl_render_get_features() & SL_RENDER_FEATURE_RAYS) != 0)
            check_level(SL_SHADOWS_RAYS);
    }
}

TEST_CASE("gpu render: character shadow intensity scales under roofs, with baked shade, and near local lights") {
    const auto run = [](sl_shadows shadow_level, uint8_t floor_shade, bool with_char, bool with_roof, bool with_lamp) {
        Library lib;
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(shadow_level), SL_OK);
        const sl_material prelit = shadow_test_material(false, SL_CULL_NONE);
        const sl_material lit_mat = shadow_test_material(true, SL_CULL_BACK);
        const sl_combiner_params p_prelit = shadow_test_params(0, 255);
        // Zero console ambient to prove bounce fill keeps shadows nuanced instead of crushing to pitch black.
        const sl_combiner_params p_lit = shadow_test_params(0, 220);

        std::vector<ShadowTestVertex> floor_v, roof_v;
        push_quad(floor_v, {-8, -1.5f, -1}, {8, -1.5f, -1}, {8, -1.5f, -12}, {-8, -1.5f, -12}, {0, 1, 0}, floor_shade);
        push_quad(roof_v, {-6, 4.0f, -1}, {6, 4.0f, -1}, {6, 4.0f, -14}, {-6, 4.0f, -14}, {0, 1, 0}, 180);
        const sl_mesh floor_m = shadow_test_mesh(floor_v);
        const sl_mesh roof_m = shadow_test_mesh(roof_v);
        // Character centered on the sun ray from pixel (32, 48)'s floor point (0, -1.5, -2.91).
        const sl_mesh char_m = shadow_test_box({0.0f, -0.3f, -3.81f}, {0.8f, 0.9f, 0.8f}, 220);
        const sl_mesh anchor_m = shadow_test_box({-7.0f, -1.0f, -8.0f}, {0.3f, 0.3f, 0.3f}, 200);

        for (int tick = 0; tick < 3; ++tick) {
            sl_frame* f = sl_frame_begin();
            REQUIRE(f != nullptr);
            sl_view_desc vd = view(SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH, {0.1f, 0.1f, 0.1f, 1.0f});
            vd.camera.projection = effects_projection();
            const sl_view v = sl_frame_view(f, &vd);
            const sl_light key = shadow_test_key(f, {0.0f, 0.80f, -0.60f});
            if (with_lamp) {
                sl_scene_light_desc sl{};
                sl.position = {0.0f, -0.8f, -2.91f};
                sl.radius = 4.0f;
                sl.color = {0.75f, 0.75f, 0.75f};
                REQUIRE_EQ(sl_frame_scene_light(f, v, &sl), SL_OK);
            }
            sl_draw_desc d{};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.mesh = floor_m;
            d.material = prelit;
            d.combiner_params = &p_prelit;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            if (with_roof) {
                d.mesh = roof_m;
                REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            }
            d.mesh = anchor_m;
            d.material = lit_mat;
            d.combiner_params = &p_lit;
            d.lights = &key;
            d.light_count = 1;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            if (with_char) {
                d.cls = SL_DRAW_CLASS_CHARACTER;
                d.mesh = char_m;
                REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(f), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        return Pixels().at(32, 48).r;
    };

    const auto check_intensity = [&](sl_shadows level) {
        const int lit_bright = run(level, 210, false, false, false);
        const int shadow_open = run(level, 210, true, false, false);
        const int shadow_roof = run(level, 210, true, true, false);
        const int shadow_lamp = run(level, 210, true, false, true);
        const int lit_dim = run(level, 80, false, false, false);
        const int shadow_dim = run(level, 80, true, false, false);

        // Open shadow is distinct yet keeps realistic bounce fill instead of crushing to pure black.
        CHECK(shadow_open < lit_bright - 45);
        CHECK(shadow_open > lit_bright / 3);
        // Standing under a prelit roof softens the character's shadow significantly while keeping it grounded.
        CHECK(shadow_roof > shadow_open + 15);
        CHECK(shadow_roof < lit_bright - 15);
        // Nearby local light fills in the key light's shadow naturally.
        CHECK(shadow_lamp > shadow_open + 20);
        // Already-dark baked areas soften relative key shadow darkening instead of double-crushing.
        const double ratio_open = static_cast<double>(shadow_open) / static_cast<double>(lit_bright);
        const double ratio_dim = static_cast<double>(shadow_dim) / static_cast<double>(lit_dim);
        CHECK(ratio_dim > ratio_open + 0.05);
    };
    check_intensity(SL_SHADOWS_MEDIUM);
    {
        Library probe;
        if ((sl_render_get_features() & SL_RENDER_FEATURE_RAYS) != 0)
            check_intensity(SL_SHADOWS_RAYS);
    }
}
