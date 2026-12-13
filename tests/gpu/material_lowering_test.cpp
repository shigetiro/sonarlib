// SPDX-License-Identifier: GPL-3.0-or-later
// gpu_material_lowering: each classic material's native shaders against the general shader, a feature at a time. A case
// is a list of cells, each a combiner material of its own drawn in a 16-pixel square, 128 squares a page. Each page is
// drawn as two frames, the second moved and presented halfway between them, in a library whose materials draw natively,
// each shader made before its frame is drawn, and again in one whose materials keep the general shader (the sink's test
// hook, render/gpu_sink.hpp). Every frame's pixels, and its motion vectors when the case draws them, must be the same
// byte for byte. In floats, cells that fit are drawn natively in floats against GX's steps: each channel within a bound
// each case states, and the alpha test's pixels the same where the alpha is a step or more from its reference. With
// shadows, a floor under a caster: its shadowed pixels lit by the ambient alone, the rest as drawn without shadows.
// Smoothed text: a page drawn as text against the cubic worked on the CPU, each channel within 1.
// Registered again on Linux as gpu_material_lowering_lavapipe, which fails unless the device is llvmpipe.
// Needs a GPU the sdlgpu backend can use; without one every case fails rather than skips.
#include "render/classes.hpp"
#include "render/gpu_sink.hpp"
#include "render/material_lowering.hpp"
#include "render/normals.hpp"
#include "render/shadows.hpp"

#include <gpu/device.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace render = sonar::render;

namespace {

// ---- Cells ----------------------------------------------------------------------------------------------------------

constexpr uint32_t width = 256, height = 128; // the main target's logical size
constexpr uint32_t cell_size = 16, columns = width / cell_size, rows = height / cell_size;
constexpr uint32_t page_cells = columns * rows;
constexpr uint32_t texture_pool = 6, xform_pool = 24, light_pool = 8;

struct Rng {
    uint64_t state;
    uint32_t next() {
        state += 0x9E3779B97F4A7C15ull;
        uint64_t z = state;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
        return static_cast<uint32_t>((z ^ (z >> 31)) >> 32);
    }
    uint32_t below(uint32_t n) { return next() % n; }
    uint8_t byte(uint32_t n) { return static_cast<uint8_t>(below(n)); }
    bool one_in(uint32_t n) { return below(n) == 0; }
    float range(float lo, float hi) { return lo + (hi - lo) * static_cast<float>(next() >> 8) / 16777216.0f; }
};

// What a cell draws with: a retained mesh, a frame mesh (the blended variant), a mesh with joints, points, or a
// particle set.
enum class Kind : uint8_t { mesh, frame_mesh, skinned, points, particles };

// A vertex of every attribute a combiner reads. A cell's mesh has the position and the attributes its bits name.
struct Vertex {
    float position[3];
    float normal[3], binormal[3], tangent[3];
    float color[4], color1[4];
    float uv[8][2];
    uint8_t joints[4];
};
// A cell's optional attributes, as bits of Cell::attributes.
enum : uint32_t {
    has_normal = 1u << 0,
    has_binormal = 1u << 1,
    has_tangent = 1u << 2,
    has_color = 1u << 3,
    has_color1 = 1u << 4,
    has_uv0 = 1u << 5, // to has_uv0 << 7
    every_attribute = (1u << 13) - 1
};

struct Cell {
    sl_combiner_desc combiner{};
    sl_combiner_params params{};
    sl_blend blend = SL_BLEND_OPAQUE;
    float cutoff = 0.0f;
    uint32_t material_flags = 0;
    Kind kind = Kind::mesh;
    uint32_t attributes = every_attribute;
    Vertex corners[4]{}; // the square's, top left, top right, bottom right, bottom left; positions but z made later
    uint8_t textures[SL_DRAW_MAX_TEXTURES] = {};              // 1 + an index into the texture pool; 0: an empty slot
    uint8_t samplers[SL_DRAW_MAX_TEXTURES] = {};              // bit 0 linear, bits 1-2 and 3-4 wrap u and v
    uint8_t texture_xforms[2 * SL_COMBINER_MAX_TEXGENS] = {}; // 1 + an index into the pool; 0: the identity
    uint8_t texture_xform_count = 0;
    uint8_t lights[SL_COMBINER_MAX_LIGHTS] = {}; // 1 + an index into the frame's lights; 0: the zero handle
    uint8_t light_count = 0;
    bool normal_matrix = false;
    sl_mat34 normal{};
    float move[2] = {}; // the draw's transform's move from a page's first frame to its second, in clip units
};

sl_combiner_unit random_unit(Rng& rng, uint32_t inputs) {
    static const uint8_t ops[] = {SL_TEV_ADD,          SL_TEV_SUB,          SL_TEV_COMP_R8_GT,    SL_TEV_COMP_R8_EQ,
                                  SL_TEV_COMP_GR16_GT, SL_TEV_COMP_GR16_EQ, SL_TEV_COMP_BGR24_GT, SL_TEV_COMP_BGR24_EQ,
                                  SL_TEV_COMP_RGB8_GT, SL_TEV_COMP_RGB8_EQ};
    sl_combiner_unit u{};
    u.a = rng.byte(inputs);
    u.b = rng.byte(inputs);
    u.c = rng.byte(inputs);
    u.d = rng.byte(inputs);
    u.op = rng.one_in(3) ? ops[rng.below(10)] : ops[rng.below(2)];
    if (u.op <= SL_TEV_SUB) {
        u.bias = rng.byte(3);
        u.scale = rng.byte(4);
    }
    u.clamp = rng.byte(2);
    u.dest = rng.byte(4);
    return u;
}

void random_stage_indirect(Rng& rng, sl_combiner_stage_indirect& s) {
    s.lookup = rng.byte(SL_COMBINER_MAX_INDIRECTS);
    s.format = rng.byte(4);
    s.bias = rng.byte(8);
    s.bump_alpha = rng.byte(4);
    s.matrix = rng.byte(16);
    s.wrap_s = rng.byte(8);
    s.wrap_t = rng.byte(8);
    s.add_prev = rng.byte(2);
}

sl_combiner_texgen random_texgen(Rng& rng, uint32_t n) {
    sl_combiner_texgen t{};
    const uint32_t pick = rng.below(n ? 8 : 7);
    if (pick == 7) {
        t.type = SL_TEXGEN_EMBOSS;
        t.source = rng.byte(n);
        t.light = rng.byte(SL_COMBINER_MAX_LIGHTS);
        return t;
    }
    t.type = pick == 5 ? SL_TEXGEN_COLOR0 : pick == 6 ? SL_TEXGEN_COLOR1 : SL_TEXGEN_MATRIX;
    if (t.type == SL_TEXGEN_MATRIX)
        t.source = rng.byte(SL_TEXGEN_FROM_TEXCOORD0 + 8);
    t.projected = rng.byte(2);
    t.abc1 = rng.byte(2);
    t.normalize = rng.byte(4) == 0;
    return t;
}

int16_t random_register(Rng& rng) {
    return static_cast<int16_t>(rng.one_in(4) ? static_cast<int32_t>(rng.below(2048)) - 1024
                                              : static_cast<int32_t>(rng.below(256)));
}

// A cell of every feature drawn at random: valid as sl_material_create takes it, its draw's values anything a game
// could give.
Cell random_cell(Rng& rng) {
    Cell c;
    sl_combiner_desc& k = c.combiner;
    k.stage_count = static_cast<uint8_t>(rng.one_in(8) ? 1 + rng.below(SL_COMBINER_MAX_STAGES) : 1 + rng.below(4));
    k.indirect_count = rng.one_in(2) ? 0 : rng.byte(SL_COMBINER_MAX_INDIRECTS + 1);
    // Every stage, lookup and generator is valid, those past the counts too, so a case may raise a count.
    for (uint32_t i = 0; i < SL_COMBINER_MAX_STAGES; ++i) {
        sl_combiner_stage& s = k.stages[i];
        s.color = random_unit(rng, 16);
        s.alpha = random_unit(rng, 8);
        s.texture = rng.one_in(4) ? uint8_t{SL_COMBINER_NO_TEXTURE} : rng.byte(SL_DRAW_MAX_TEXTURES);
        s.texcoord = rng.byte(8);
        s.channel = static_cast<uint8_t>(SL_COLOR0A0 + rng.below(5));
        s.konst_color = rng.byte(32);
        s.konst_alpha = rng.byte(32);
        s.ras_swap = rng.byte(4);
        s.tex_swap = rng.byte(4);
        if (rng.one_in(2))
            random_stage_indirect(rng, s.indirect);
    }
    for (auto& table : k.swap)
        for (uint8_t& source : table)
            source = rng.byte(4);
    if (rng.one_in(3)) {
        k.alpha_test = 1;
        k.alpha_comp[0] = rng.byte(8);
        k.alpha_comp[1] = rng.byte(8);
        k.alpha_ref[0] = rng.byte(256);
        k.alpha_ref[1] = rng.byte(256);
        k.alpha_op = rng.byte(4);
    }
    static const uint8_t fogs[] = {SL_FOG_NONE, SL_FOG_LINEAR, SL_FOG_EXP, SL_FOG_EXP2, SL_FOG_REVEXP, SL_FOG_REVEXP2};
    if (rng.one_in(2)) {
        k.fog = static_cast<uint8_t>(fogs[rng.below(6)] | (rng.one_in(2) ? SL_FOG_ORTHO : 0));
        k.fog_range = rng.byte(2);
    }
    for (uint32_t j = 0; j < SL_COMBINER_MAX_INDIRECTS; ++j)
        k.indirects[j] = {rng.byte(SL_DRAW_MAX_TEXTURES), rng.byte(8), rng.byte(4), rng.byte(4)};
    k.output = rng.one_in(2) ? uint8_t{SL_COMBINER_OUTPUT_RGBA8} : rng.byte(3);
    k.constant_alpha = rng.one_in(4);
    k.constant_alpha_value = rng.byte(256);
    k.write = rng.one_in(6) ? rng.byte(4) : uint8_t{SL_COMBINER_WRITE_VALUE};
    k.depth_texture = rng.one_in(6) ? static_cast<uint8_t>(1 + rng.below(2)) : uint8_t{0};
    k.depth_format = rng.byte(3);
    k.early_depth = rng.one_in(5);
    k.texgen_count = rng.one_in(2) ? 0 : rng.byte(SL_COMBINER_MAX_TEXGENS + 1);
    for (uint32_t n = 0; n < SL_COMBINER_MAX_TEXGENS; ++n)
        k.texgens[n] = random_texgen(rng, n);
    k.channel_count = rng.byte(3);
    for (sl_combiner_lighting& l : k.lighting)
        l = {rng.byte(2), rng.byte(2), rng.byte(2), rng.byte(256), rng.byte(3), rng.byte(3)};

    sl_combiner_params& p = c.params;
    for (auto& r : p.registers)
        for (int16_t& v : r)
            v = random_register(rng);
    for (auto& r : p.konst)
        for (int16_t& v : r)
            v = random_register(rng);
    p.fog_a = rng.range(0.0f, 1.0f);
    p.fog_c = rng.range(-0.25f, 0.75f);
    p.fog_b_magnitude = rng.one_in(2) ? 0xFFFFFFu - rng.below(1u << 20) : rng.below(1u << 24);
    p.fog_b_shift = rng.one_in(2) ? 0 : rng.byte(12);
    for (uint16_t& entry : p.fog_range_k)
        entry = static_cast<uint16_t>(rng.below(4096));
    p.fog_range_center = static_cast<int16_t>(rng.below(width));
    for (uint8_t& v : p.fog_color)
        v = rng.byte(256);
    for (auto& matrix : p.ind_matrix)
        for (auto& row : matrix)
            for (int16_t& v : row)
                v = static_cast<int16_t>(static_cast<int32_t>(rng.below(2048)) - 1024);
    for (int8_t& e : p.ind_scale_exp)
        e = static_cast<int8_t>(rng.one_in(4) ? static_cast<int32_t>(rng.below(32)) - 17
                                              : static_cast<int32_t>(rng.below(9)) - 4);
    for (auto& size : p.texcoord_size)
        for (uint16_t& v : size)
            v = rng.one_in(3) ? 0 : static_cast<uint16_t>(1 + rng.below(128));
    p.depth_bias = rng.below(1u << 24);
    for (auto& channel : p.ambient)
        for (uint8_t& v : channel)
            v = rng.byte(256);
    for (auto& channel : p.material)
        for (uint8_t& v : channel)
            v = rng.byte(256);

    static const sl_blend blends[] = {SL_BLEND_OPAQUE, SL_BLEND_OPAQUE, SL_BLEND_ALPHA, SL_BLEND_ADD,
                                      SL_BLEND_MULTIPLY};
    c.blend = blends[rng.below(5)];
    c.cutoff = rng.one_in(4) ? rng.range(0.1f, 0.9f) : 0.0f;
    c.material_flags = rng.one_in(8) ? SL_MATERIAL_NO_DEPTH_WRITE : 0u;
    const uint32_t kind = rng.below(20);
    c.kind = kind < 12   ? Kind::mesh
             : kind < 15 ? Kind::frame_mesh
             : kind < 17 ? Kind::skinned
             : kind < 18 ? Kind::points
                         : Kind::particles;
    c.attributes = rng.one_in(4) ? every_attribute : rng.below(every_attribute + 1);
    for (Vertex& v : c.corners) {
        v.position[2] = rng.range(0.05f, 0.95f);
        for (float* vector : {v.normal, v.binormal, v.tangent})
            for (int i = 0; i < 3; ++i)
                vector[i] = rng.range(-1.0f, 1.0f);
        for (int i = 0; i < 4; ++i) {
            v.color[i] = rng.one_in(8) ? rng.range(-0.25f, 1.25f) : rng.range(0.0f, 1.0f);
            v.color1[i] = rng.range(0.0f, 1.0f);
        }
        for (auto& uv : v.uv) {
            uv[0] = rng.range(-2.0f, 2.0f);
            uv[1] = rng.range(-2.0f, 2.0f);
        }
    }
    for (uint32_t t = 0; t < SL_DRAW_MAX_TEXTURES; ++t) {
        c.textures[t] = rng.one_in(6) ? 0 : static_cast<uint8_t>(1 + rng.below(texture_pool));
        c.samplers[t] = rng.byte(32);
    }
    c.texture_xform_count = rng.byte(2 * SL_COMBINER_MAX_TEXGENS + 1);
    for (uint8_t& x : c.texture_xforms)
        x = rng.one_in(5) ? 0 : static_cast<uint8_t>(1 + rng.below(xform_pool));
    c.light_count = rng.byte(SL_COMBINER_MAX_LIGHTS + 1);
    for (uint8_t& l : c.lights)
        l = rng.one_in(6) ? 0 : static_cast<uint8_t>(1 + rng.below(light_pool));
    c.normal_matrix = rng.one_in(3);
    for (auto& row : c.normal.m)
        for (float& v : row)
            v = rng.range(-1.5f, 1.5f);
    c.move[0] = rng.range(-0.02f, 0.02f);
    c.move[1] = rng.range(-0.02f, 0.02f);
    return c;
}

// n random cells, each changed by `edit` with its index.
std::vector<Cell> cells(uint32_t n, uint64_t seed, const std::function<void(Cell&, uint32_t, Rng&)>& edit = {}) {
    Rng rng{seed};
    std::vector<Cell> out;
    out.reserve(n);
    for (uint32_t i = 0; i < n; ++i) {
        out.push_back(random_cell(rng));
        if (edit)
            edit(out.back(), i, rng);
    }
    return out;
}

// ---- Drawing --------------------------------------------------------------------------------------------------------

struct Options {
    uint32_t scale = 1;
    uint32_t samples = 0;       // the main target's, as sl_render_desc takes them
    bool motion = false;        // SL_RENDER_MOTION_VECTORS: the motion variant, its vectors compared too
    bool floats = false;        // sl_render_set_exact_materials off: the native shaders draw in floats
    uint32_t lighting = 0;      // sl_render_set_lighting's flags
    bool lighting_late = false; // the lighting set only after each page's meshes are made, 0 while they are
};

// What the hook saw: each combiner material's record in the order the materials were made, which is the cells'
// order, and each record and variant lowered, as format_native()'s text, with the time it began.
struct Hook {
    std::mutex lock;
    bool native = true;
    std::vector<render::Specialization> made;
    std::vector<std::string> lowered;
    std::vector<std::chrono::steady_clock::time_point> began;
};

bool hook_native(void* user, const render::Specialization& record) {
    auto* hook = static_cast<Hook*>(user);
    const std::lock_guard<std::mutex> guard(hook->lock);
    hook->made.push_back(record);
    return hook->native;
}

void hook_lowered(void* user, const render::Specialization& record, const render::ShaderVariant& variant) {
    auto* hook = static_cast<Hook*>(user);
    char text[render::native_text_size];
    render::format_native(record, variant, text);
    const std::lock_guard<std::mutex> guard(hook->lock);
    hook->lowered.emplace_back(text);
    hook->began.push_back(std::chrono::steady_clock::now());
}

struct Drawn {
    std::vector<uint8_t> pixels; // every page's two frames, each the main target's RGBA8 rows
    std::vector<float> motion;   // with Options::motion, each frame's vectors
    uint32_t target_width = 0, target_height = 0;
    sl_render_stats stats{};
    std::vector<render::Specialization> made;
    std::vector<std::string> lowered;
    std::vector<std::chrono::steady_clock::time_point> began; // each lowering's
    std::chrono::steady_clock::time_point first_present;      // when the first present returned
};

float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

sl_mat34 translation(float x, float y, float z = 0.0f) {
    sl_mat34 m = sl_mat34_identity();
    m.m[0][3] = x;
    m.m[1][3] = y;
    m.m[2][3] = z;
    return m;
}

// Vertex data for frame `frame` of a page: the second frame's colors, coordinates and depths changed a little, so a
// frame mesh blends between them.
Vertex at_frame(const Vertex& v, uint32_t frame) {
    Vertex out = v;
    if (frame == 1) {
        out.position[2] = std::min(out.position[2] + 0.03f, 0.97f);
        for (float& c : out.color)
            c *= 0.875f;
        for (auto& uv : out.uv)
            uv[0] += 0.125f;
    }
    return out;
}

Vertex mix(const Vertex& a, const Vertex& b, float t) {
    Vertex out = a;
    const auto lerp = [t](float x, float y) { return x + (y - x) * t; };
    for (int i = 0; i < 3; ++i) {
        out.position[i] = lerp(a.position[i], b.position[i]);
        out.normal[i] = lerp(a.normal[i], b.normal[i]);
        out.binormal[i] = lerp(a.binormal[i], b.binormal[i]);
        out.tangent[i] = lerp(a.tangent[i], b.tangent[i]);
    }
    for (int i = 0; i < 4; ++i) {
        out.color[i] = lerp(a.color[i], b.color[i]);
        out.color1[i] = lerp(a.color1[i], b.color1[i]);
    }
    for (int n = 0; n < 8; ++n)
        for (int i = 0; i < 2; ++i)
            out.uv[n][i] = lerp(a.uv[n][i], b.uv[n][i]);
    return out;
}

// The cell's vertices at its place on the page: a square of 14 pixels as four vertices, or for points a 4 x 4 grid
// across it, each mixed from the corners.
std::vector<Vertex> cell_vertices(const Cell& c, uint32_t slot, uint32_t frame) {
    const float x0 = static_cast<float>(slot % columns * cell_size + 1),
                y0 = static_cast<float>(slot / columns * cell_size + 1);
    const float size = static_cast<float>(cell_size - 2);
    std::vector<Vertex> out;
    const auto place = [&](Vertex v, float fx, float fy) {
        v.position[0] = clip_x(x0 + fx * size);
        v.position[1] = clip_y(y0 + fy * size);
        return at_frame(v, frame);
    };
    if (c.kind == Kind::points) {
        for (int j = 0; j < 4; ++j)
            for (int i = 0; i < 4; ++i) {
                const float fx = (static_cast<float>(i) + 0.5f) / 4.0f, fy = (static_cast<float>(j) + 0.5f) / 4.0f;
                out.push_back(
                    place(mix(mix(c.corners[0], c.corners[1], fx), mix(c.corners[3], c.corners[2], fx), fy), fx, fy));
            }
        return out;
    }
    const float corner_x[4] = {0, 1, 1, 0}, corner_y[4] = {0, 0, 1, 1};
    for (int i = 0; i < 4; ++i) {
        out.push_back(place(c.corners[i], corner_x[i], corner_y[i]));
        out.back().joints[0] = static_cast<uint8_t>(i >= 2); // the bottom edge follows joint 1
    }
    return out;
}

// The cell's vertex layout: the position, its attributes, and joints for a mesh with joints.
std::vector<sl_vertex_attribute> layout(const Cell& c) {
    std::vector<sl_vertex_attribute> a{{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(Vertex, position)}};
    const auto add = [&](uint32_t bit, sl_vertex_semantic semantic, sl_vertex_format format, size_t offset) {
        if (c.attributes & bit)
            a.push_back({semantic, format, static_cast<uint32_t>(offset)});
    };
    add(has_normal, SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(Vertex, normal));
    add(has_binormal, SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, offsetof(Vertex, binormal));
    add(has_tangent, SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, offsetof(Vertex, tangent));
    add(has_color, SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, offsetof(Vertex, color));
    add(has_color1, SL_VERTEX_COLOR1, SL_VERTEX_FLOAT4, offsetof(Vertex, color1));
    for (uint32_t n = 0; n < 8; ++n)
        add(has_uv0 << n, n == 0 ? SL_VERTEX_TEXCOORD : static_cast<sl_vertex_semantic>(SL_VERTEX_TEXCOORD1 + n - 1),
            SL_VERTEX_FLOAT2, offsetof(Vertex, uv) + n * sizeof(float[2]));
    if (c.kind == Kind::skinned)
        a.push_back({SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, static_cast<uint32_t>(offsetof(Vertex, joints))});
    return a;
}

sl_mesh_desc mesh_desc(const Cell& c, const std::vector<Vertex>& vertices, const std::vector<sl_vertex_attribute>& a) {
    static const uint16_t quad[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(Vertex);
    desc.attributes = a.data();
    desc.attribute_count = static_cast<uint32_t>(a.size());
    desc.vertices = vertices.data();
    if (c.kind == Kind::points) {
        desc.primitive = SL_PRIMITIVE_POINTS;
    } else {
        desc.index_count = 6;
        desc.index_format = SL_INDEX_U16;
        desc.indices = quad;
    }
    return desc;
}

sl_texture make_texture(uint32_t w, uint32_t h, Rng& rng) {
    std::vector<uint8_t> texels(size_t{w} * h * 4);
    for (uint8_t& t : texels)
        t = rng.byte(256);
    sl_texture_desc desc{};
    desc.width = w;
    desc.height = h;
    desc.format = SL_TEXTURE_RGBA8;
    desc.data = texels.data();
    const sl_texture t = sl_texture_create(&desc);
    REQUIRE(t.id != 0);
    return t;
}

// The probe drawn over each page: the bottom right quarter of every square at depth 0.5, testing but not writing
// depth, so the depth each cell wrote shows in its pixels.
sl_mesh probe_mesh() {
    struct ProbeVertex {
        float x, y, z;
        float r, g, b, a;
    };
    std::vector<ProbeVertex> vertices;
    std::vector<uint16_t> indices;
    for (uint32_t slot = 0; slot < page_cells; ++slot) {
        const float x0 = static_cast<float>(slot % columns * cell_size + 8),
                    y0 = static_cast<float>(slot / columns * cell_size + 8);
        const auto base = static_cast<uint16_t>(vertices.size());
        for (int i = 0; i < 4; ++i) {
            const float fx = (i == 1 || i == 2) ? 8.0f : 0.0f, fy = i >= 2 ? 8.0f : 0.0f;
            vertices.push_back({clip_x(x0 + fx), clip_y(y0 + fy), 0.5f, 0.25f, 0.75f, 0.5f, 1.0f});
        }
        for (const int i : {0, 1, 2, 0, 2, 3})
            indices.push_back(static_cast<uint16_t>(base + i));
    }
    static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                     {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12}};
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(ProbeVertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.index_count = static_cast<uint32_t>(indices.size());
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices.data();
    desc.indices = indices.data();
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// The library a case draws in, with the hook set before it starts; shut down and the hook cleared however the case
// ends.
struct Library {
    explicit Library(const render::NativeHook* hook) { render::set_native_hook(hook); }
    ~Library() {
        sl_shutdown();
        render::set_native_hook(nullptr);
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

// The cells drawn in a library of their own, natively or by the general shader.
Drawn draw_cells(const std::vector<Cell>& list, const Options& options, bool native) {
    Hook hook;
    hook.native = native;
    const render::NativeHook native_hook{&hook, &hook_native, &hook_lowered};
    Drawn out;
    {
        const Library library(&native_hook);
        sl_init_desc init{};
        init.app_name = "gpu-material-lowering";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = width;
        desc.height = height;
        desc.render_scale = options.scale;
        desc.samples = options.samples;
        desc.flags = options.motion ? SL_RENDER_MOTION_VECTORS : 0u;
        desc.pipeline_cache = "";
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_exact_materials(options.floats ? 0 : 1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(options.lighting_late ? 0u : options.lighting), SL_OK);
        REQUIRE_EQ(sl_render_get_target_size(&out.target_width, &out.target_height), SL_OK);

        // The cells' materials first, in their order, so the hook's records are the cells'.
        std::vector<sl_material> materials;
        for (const Cell& c : list) {
            sl_material_desc m{};
            m.blend = c.blend;
            m.cull = SL_CULL_NONE;
            m.flags = c.material_flags;
            m.alpha_cutoff = c.cutoff;
            m.combiner = &c.combiner;
            materials.push_back(sl_material_create(&m));
            REQUIRE(materials.back().id != 0);
        }
        sl_material_desc probe_material{};
        probe_material.flags = SL_MATERIAL_NO_DEPTH_WRITE;
        const sl_material probe = sl_material_create(&probe_material);
        REQUIRE(probe.id != 0);
        const sl_mesh probe_quads = probe_mesh();

        Rng rng{0x5EEDu};
        sl_texture textures[texture_pool];
        const uint32_t sizes[texture_pool][2] = {{8, 8}, {16, 16}, {4, 32}, {32, 8}, {64, 64}, {1, 1}};
        for (uint32_t t = 0; t < texture_pool; ++t)
            textures[t] = make_texture(sizes[t][0], sizes[t][1], rng);
        sl_mat34 xform_matrices[xform_pool];
        for (sl_mat34& m : xform_matrices)
            for (auto& row : m.m)
                for (float& v : row)
                    v = rng.range(-2.0f, 2.0f);
        struct Light {
            sl_mat34 world;
            sl_light_desc desc;
        } lights[light_pool];
        for (Light& l : lights) {
            const float a = rng.range(0.0f, 6.2831853f), b = rng.range(0.0f, 6.2831853f);
            const float ca = std::cos(a), sa = std::sin(a), cb = std::cos(b), sb = std::sin(b);
            l.world = {{{ca, -sa * cb, sa * sb, rng.range(-1.0f, 1.0f)},
                        {sa, ca * cb, -ca * sb, rng.range(-1.0f, 1.0f)},
                        {0.0f, sb, cb, rng.range(-0.5f, 1.5f)}}};
            l.desc = {};
            for (uint8_t& v : l.desc.color)
                v = rng.byte(256);
            for (float& v : l.desc.angle_attenuation)
                v = rng.range(-1.0f, 1.0f);
            for (float& v : l.desc.distance_attenuation)
                v = rng.range(0.0f, 2.0f);
        }

        const auto pages = static_cast<uint32_t>((list.size() + page_cells - 1) / page_cells);
        const size_t frame_bytes = size_t{out.target_width} * out.target_height * 4;
        for (uint32_t page = 0; page < pages; ++page) {
            const uint32_t first = page * page_cells;
            const uint32_t count = std::min<uint32_t>(page_cells, static_cast<uint32_t>(list.size()) - first);
            // The page's retained meshes.
            if (options.lighting_late)
                REQUIRE_EQ(sl_render_set_lighting(0), SL_OK);
            std::vector<sl_mesh> meshes(count);
            for (uint32_t i = 0; i < count; ++i) {
                const Cell& c = list[first + i];
                if (c.kind != Kind::mesh && c.kind != Kind::skinned && c.kind != Kind::points)
                    continue;
                const std::vector<Vertex> vertices = cell_vertices(c, i, 0);
                const std::vector<sl_vertex_attribute> a = layout(c);
                const sl_mesh_desc d = mesh_desc(c, vertices, a);
                meshes[i] = sl_mesh_create(&d);
                REQUIRE(meshes[i].id != 0);
            }
            if (options.lighting_late)
                REQUIRE_EQ(sl_render_set_lighting(options.lighting), SL_OK);
            for (uint32_t frame_index = 0; frame_index < 2; ++frame_index) {
                const float t = static_cast<float>(frame_index);
                sl_frame* frame = sl_frame_begin();
                REQUIRE(frame != nullptr);
                sl_view_desc vd{};
                vd.camera.view = sl_mat34_identity();
                vd.camera.projection = sl_mat44_identity();
                vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
                vd.clear_color = {0.125f, 0.25f, 0.375f, 0.5f};
                vd.clear_depth = 1.0f;
                const sl_view view = sl_frame_view(frame, &vd);
                REQUIRE(view.id != 0);
                sl_xform pool[xform_pool];
                for (uint32_t n = 0; n < xform_pool; ++n) {
                    sl_mat34 m = xform_matrices[n];
                    m.m[0][3] += 0.0625f * t;
                    pool[n] = sl_xform_set(frame, 0x600 + n, &m, SL_XFORM_LERP);
                    REQUIRE(pool[n].id != 0);
                }
                sl_light frame_lights[light_pool];
                for (uint32_t n = 0; n < light_pool; ++n) {
                    sl_mat34 m = lights[n].world;
                    m.m[1][3] += 0.125f * t;
                    sl_light_desc ld = lights[n].desc;
                    ld.xform = sl_xform_set(frame, 0x700 + n, &m, 0);
                    REQUIRE(ld.xform.id != 0);
                    frame_lights[n] = sl_frame_light(frame, &ld);
                    REQUIRE(frame_lights[n].id != 0);
                }
                for (uint32_t i = 0; i < count; ++i) {
                    const Cell& c = list[first + i];
                    const uint64_t id = 0x10000u + (uint64_t{first} + i) * 4u;
                    const sl_mat34 world = translation(c.move[0] * t, c.move[1] * t);
                    sl_xform xforms[2] = {sl_xform_set(frame, id, &world, 0), {0}};
                    REQUIRE(xforms[0].id != 0);
                    if (c.normal_matrix)
                        REQUIRE_EQ(sl_xform_set_normal(frame, xforms[0], &c.normal), SL_OK);
                    uint32_t xform_count = 1;
                    if (c.kind == Kind::skinned) {
                        const sl_mat34 joint = translation(c.move[0] * t + 0.03125f, c.move[1] * t - 0.03125f);
                        xforms[1] = sl_xform_set(frame, id + 1, &joint, 0);
                        REQUIRE(xforms[1].id != 0);
                        xform_count = 2;
                    }
                    sl_mesh mesh = meshes[i];
                    std::vector<Vertex> vertices;
                    std::vector<sl_vertex_attribute> a;
                    if (c.kind == Kind::frame_mesh) {
                        vertices = cell_vertices(c, i, frame_index);
                        a = layout(c);
                        const sl_mesh_desc d = mesh_desc(c, vertices, a);
                        mesh = sl_frame_mesh(frame, id + 2, &d);
                    } else if (c.kind == Kind::particles) {
                        // Four particles, one a quarter of the square, matched by id across the page's frames.
                        const std::vector<Vertex> corners = cell_vertices(c, i, frame_index);
                        sl_particle particles[4];
                        for (int n = 0; n < 4; ++n) {
                            const Vertex& v = corners[static_cast<size_t>(n)];
                            const Vertex& centre = mix(mix(corners[0], corners[2], 0.5f), v, 0.5f);
                            sl_particle& p = particles[n];
                            p.id = static_cast<uint64_t>(n + 1);
                            p.position = {centre.position[0], centre.position[1], centre.position[2]};
                            p.rotation = static_cast<float>(n) * 0.7f + 0.25f * t;
                            p.size = {6.0f / (static_cast<float>(width) * 0.5f),
                                      5.0f / (static_cast<float>(height) * 0.5f)};
                            p.color = {v.color[0], v.color[1], v.color[2], v.color[3]};
                        }
                        mesh = sl_frame_particles(frame, id + 2, particles, 4);
                    }
                    REQUIRE(mesh.id != 0);
                    sl_texture_binding bindings[SL_DRAW_MAX_TEXTURES]{};
                    for (uint32_t s = 0; s < SL_DRAW_MAX_TEXTURES; ++s) {
                        if (c.textures[s])
                            bindings[s].texture = textures[c.textures[s] - 1];
                        sl_sampler_desc& sampler = bindings[s].sampler;
                        sampler.min_filter = sampler.mag_filter =
                            (c.samplers[s] & 1) ? SL_FILTER_LINEAR : SL_FILTER_NEAREST;
                        sampler.mip_filter = SL_FILTER_NEAREST;
                        sampler.wrap_u = static_cast<sl_wrap>((c.samplers[s] >> 1) % 3);
                        sampler.wrap_v = static_cast<sl_wrap>((c.samplers[s] >> 3) % 3);
                    }
                    sl_xform texture_xforms[2 * SL_COMBINER_MAX_TEXGENS]{};
                    for (uint32_t n = 0; n < c.texture_xform_count; ++n)
                        if (c.texture_xforms[n])
                            texture_xforms[n] = pool[c.texture_xforms[n] - 1];
                    sl_light draw_lights[SL_COMBINER_MAX_LIGHTS]{};
                    for (uint32_t n = 0; n < c.light_count; ++n)
                        if (c.lights[n])
                            draw_lights[n] = frame_lights[c.lights[n] - 1];
                    sl_draw_desc d{};
                    d.mesh = mesh;
                    d.material = materials[first + i];
                    d.xforms = xforms;
                    d.xform_count = xform_count;
                    d.color = {1, 1, 1, 1};
                    d.textures = bindings;
                    d.texture_count = SL_DRAW_MAX_TEXTURES;
                    d.combiner_params = &c.params;
                    d.texture_xforms = texture_xforms;
                    d.texture_xform_count = c.texture_xform_count;
                    d.lights = draw_lights;
                    d.light_count = c.light_count;
                    REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
                }
                sl_draw_desc pd{};
                pd.mesh = probe_quads;
                pd.material = probe;
                pd.color = {1, 1, 1, 1};
                REQUIRE_EQ(sl_frame_draw(frame, view, &pd), SL_OK);
                REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
                REQUIRE_EQ(sl_render_present(frame_index ? 0.5f : 1.0f), SL_OK);
                if (page == 0 && frame_index == 0)
                    out.first_present = std::chrono::steady_clock::now();
                out.pixels.resize(out.pixels.size() + frame_bytes);
                REQUIRE_EQ(sl_render_read_pixels(out.pixels.data() + out.pixels.size() - frame_bytes, frame_bytes, 0),
                           SL_OK);
                if (options.motion) {
                    const size_t floats = size_t{out.target_width} * out.target_height * 2;
                    out.motion.resize(out.motion.size() + floats);
                    REQUIRE_EQ(sl_render_read_motion(out.motion.data() + out.motion.size() - floats,
                                                     floats * sizeof(float), 0),
                               SL_OK);
                }
            }
            for (const sl_mesh m : meshes)
                if (m.id)
                    sl_mesh_release(m);
        }
        sl_render_get_stats(&out.stats);
    }
    out.made = std::move(hook.made);
    out.lowered = std::move(hook.lowered);
    out.began = std::move(hook.began);
    return out;
}

void fail(const std::string& message) { ::sonar::test::fail(__FILE__, __LINE__, message.c_str()); }

// How many of the variants lowered had each of the variant's switches, and each combiner shader.
struct Variants {
    uint32_t motion = 0, depth_color = 0, particles = 0, skinned = 0, blended = 0, points = 0;
    uint32_t combiner[4] = {};
};

// The case's cells drawn natively and by the general shader: the same bytes, every draw of a combiner native in the
// one and none in the other. A difference names its page, frame, pixel and cell, and the cell's lowered record and
// variants. Returns the variants lowered.
Variants compare(const char* name, const std::vector<Cell>& list, const Options& options = {}) {
    const Drawn native = draw_cells(list, options, true);
    const Drawn general = draw_cells(list, options, false);
    REQUIRE_EQ(native.made.size(), list.size());
    CHECK(native.stats.draws_specialized > 0);
    CHECK_EQ(native.stats.draws_unspecialized, uint64_t{0});
    CHECK_EQ(general.stats.pipelines_specialized, 0u);
    CHECK_EQ(general.stats.draws_specialized, uint64_t{0});
    Variants v;
    for (const std::string& line : native.lowered) {
        render::Specialization record;
        render::ShaderVariant variant{};
        REQUIRE(render::parse_native(line.c_str(), &record, &variant));
        v.motion += variant.motion;
        v.depth_color += variant.depth_color;
        v.particles += variant.particles;
        v.skinned += variant.skinned;
        v.blended += variant.blended;
        v.points += variant.points;
        ++v.combiner[variant.combiner & 3u];
    }
    std::printf("  %s: %zu cells, %zu records and variants lowered (motion %u, depth color %u, particles %u, "
                "skinned %u, blended %u, points %u; plain %u, early depth %u, writes depth %u), %llu draws native\n",
                name, list.size(), native.lowered.size(), v.motion, v.depth_color, v.particles, v.skinned, v.blended,
                v.points, v.combiner[render::combiner_plain], v.combiner[render::combiner_early_depth],
                v.combiner[render::combiner_writes_depth],
                static_cast<unsigned long long>(native.stats.draws_specialized));

    const uint32_t w = native.target_width, h = native.target_height;
    const auto report = [&](const char* what, size_t pixel) {
        const size_t frame_pixels = size_t{w} * h;
        const size_t frame = pixel / frame_pixels, at = pixel % frame_pixels;
        const auto x = static_cast<uint32_t>(at % w), y = static_cast<uint32_t>(at / w);
        const uint32_t scale = options.scale ? options.scale : 1;
        const size_t cell = frame / 2 * page_cells + (y / scale / cell_size) * columns + x / scale / cell_size;
        std::string detail = std::string(name) + ": the native " + what + " differ from the general shader's in page " +
                             std::to_string(frame / 2) + ", frame " + std::to_string(frame % 2) + ", at (" +
                             std::to_string(x) + ", " + std::to_string(y) + "), cell " + std::to_string(cell);
        if (pixel * 4 + 3 < native.pixels.size() && std::string(what) == "pixels") {
            const uint8_t* a = &native.pixels[pixel * 4];
            const uint8_t* g = &general.pixels[pixel * 4];
            char values[96];
            std::snprintf(values, sizeof values, ": native %u %u %u %u, general %u %u %u %u", a[0], a[1], a[2], a[3],
                          g[0], g[1], g[2], g[3]);
            detail += values;
        }
        if (cell < native.made.size()) {
            char text[render::native_text_size];
            render::format_native(native.made[cell], render::ShaderVariant{}, text);
            const std::string record(text, 8 * render::record_words);
            for (const std::string& line : native.lowered)
                if (line.compare(0, record.size(), record) == 0)
                    detail += "\n    lowered: " + line;
        }
        fail(detail);
    };
    REQUIRE_EQ(native.pixels.size(), general.pixels.size());
    if (native.pixels != general.pixels) {
        size_t pixel = 0;
        while (std::memcmp(&native.pixels[pixel * 4], &general.pixels[pixel * 4], 4) == 0)
            ++pixel;
        report("pixels", pixel);
    }
    REQUIRE_EQ(native.motion.size(), general.motion.size());
    for (size_t i = 0; i < native.motion.size(); ++i)
        if (std::memcmp(&native.motion[i], &general.motion[i], sizeof(float)) != 0) {
            report("motion vectors", i / 2);
            break;
        }
    return v;
}

// The case's cells drawn natively in floats and by the general shader, GX's steps: every record lowered in floats,
// every draw of a combiner native, every channel within `bound` levels of GX's but `allowed` in a million, and the
// channels `mean` levels apart on average at most. Prints how far apart they are; channels past the bound name the
// first one's page, frame, pixel and cell.
void compare_floats(const char* name, const std::vector<Cell>& list, uint32_t bound, uint32_t allowed, double mean) {
    Options options;
    options.floats = true;
    const Drawn floats = draw_cells(list, options, true);
    const Drawn steps = draw_cells(list, Options{}, false);
    REQUIRE_EQ(floats.made.size(), list.size());
    CHECK(floats.stats.draws_specialized > 0);
    CHECK_EQ(floats.stats.draws_unspecialized, uint64_t{0});
    for (const std::string& line : floats.lowered) {
        render::Specialization record;
        render::ShaderVariant variant{};
        REQUIRE(render::parse_native(line.c_str(), &record, &variant));
        CHECK(variant.floats);
        CHECK(render::floats_fit(record));
    }
    REQUIRE_EQ(floats.pixels.size(), steps.pixels.size());
    uint64_t differ = 0, over = 0, sum = 0;
    uint32_t largest = 0;
    size_t first = floats.pixels.size();
    for (size_t i = 0; i < floats.pixels.size(); ++i) {
        const auto d = static_cast<uint32_t>(std::abs(int{floats.pixels[i]} - int{steps.pixels[i]}));
        differ += d != 0;
        sum += d;
        largest = std::max(largest, d);
        if (d > bound) {
            ++over;
            first = std::min(first, i);
        }
    }
    const double channels = static_cast<double>(floats.pixels.size());
    std::printf("  %s: %zu cells in floats, %.3f%% of channels differ, by %.3f levels on average, at most %u; %llu "
                "past %u\n",
                name, list.size(), 100.0 * static_cast<double>(differ) / channels, static_cast<double>(sum) / channels,
                largest, static_cast<unsigned long long>(over), bound);
    CHECK(static_cast<double>(sum) <= mean * channels);
    if (static_cast<double>(over) * 1e6 > static_cast<double>(allowed) * channels) {
        const uint32_t w = floats.target_width, h = floats.target_height;
        const size_t pixel = first / 4, frame = pixel / (size_t{w} * h), at = pixel % (size_t{w} * h);
        const auto x = static_cast<uint32_t>(at % w), y = static_cast<uint32_t>(at / w);
        const size_t cell = frame / 2 * page_cells + (y / cell_size) * columns + x / cell_size;
        const uint8_t* a = &floats.pixels[pixel * 4];
        const uint8_t* g = &steps.pixels[pixel * 4];
        char values[96];
        std::snprintf(values, sizeof values, ": floats %u %u %u %u, GX's steps %u %u %u %u", a[0], a[1], a[2], a[3],
                      g[0], g[1], g[2], g[3]);
        fail(std::string(name) + ": " + std::to_string(over) + " channels past " + std::to_string(bound) +
             " levels, the first in page " + std::to_string(frame / 2) + ", frame " + std::to_string(frame % 2) +
             ", at (" + std::to_string(x) + ", " + std::to_string(y) + "), cell " + std::to_string(cell) + values);
    }
}

// A cell that draws in floats (render::floats_fit): no indirect lookup, compare operation, depth texture or
// coordinate that wraps or adds, every stage clamped, its registers and konst colors 0 to 255, written as RGBA8.
void fit_floats(Cell& c, Rng& rng) {
    sl_combiner_desc& k = c.combiner;
    k.indirect_count = 0;
    k.depth_texture = 0;
    k.output = SL_COMBINER_OUTPUT_RGBA8;
    for (sl_combiner_stage& s : k.stages) {
        for (sl_combiner_unit* u : {&s.color, &s.alpha}) {
            if (u->op > SL_TEV_SUB) {
                u->op = rng.byte(2);
                u->bias = rng.byte(3);
                u->scale = rng.byte(4);
            }
            u->clamp = 1;
        }
        s.indirect = {};
    }
    for (auto* table : {&c.params.registers, &c.params.konst})
        for (auto& r : *table)
            for (int16_t& v : r)
                v = static_cast<int16_t>(rng.below(256));
}

// ---- The device -----------------------------------------------------------------------------------------------------

// gpu_material_lowering_lavapipe: the device must be the one asked for, so a missing ICD fails instead of skipping.
TEST_CASE("material lowering: the device") {
    sonar::gpu::DeviceDesc desc{};
    desc.backend = sonar::gpu::Backend::sdlgpu;
    desc.shader_formats = sonar::gpu::shader_spirv;
    desc.driver = "vulkan";
    sonar::gpu::Device* device = nullptr;
    REQUIRE_EQ(sonar::gpu::create_device(desc, &device), SL_OK);
    std::printf("  device: %s\n", device->caps().device_name);
    const char* wanted = std::getenv("SONAR_GPU_TEST_DEVICE");
    if (wanted && *wanted)
        CHECK(std::strstr(device->caps().device_name, wanted) != nullptr);
    device->destroy();
}

// ---- Units, inputs and operations -----------------------------------------------------------------------------------

TEST_CASE("material lowering: each combiner input and operation") {
    // Each color input in each of a, b, c and d, each alpha input in each, each operation of each unit, each bias,
    // scale and clamp of an add and a subtract, and each destination; a second stage reads what the first wrote.
    std::vector<Cell> list = cells(64 + 32 + 20 + 48 + 8, 0x16C01, [](Cell& c, uint32_t i, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.stage_count = static_cast<uint8_t>(std::max<uint32_t>(k.stage_count, 2));
        sl_combiner_stage& s = k.stages[0];
        k.stages[1].color.a = SL_CC_C0 + static_cast<uint8_t>(2 * rng.below(3));
        k.stages[1].alpha.b = static_cast<uint8_t>(SL_CA_A0 + rng.below(3));
        uint8_t* color[] = {&s.color.a, &s.color.b, &s.color.c, &s.color.d};
        uint8_t* alpha[] = {&s.alpha.a, &s.alpha.b, &s.alpha.c, &s.alpha.d};
        static const uint8_t ops[] = {0, 1, 8, 9, 10, 11, 12, 13, 14, 15};
        if (i < 64) {
            *color[i / 16] = static_cast<uint8_t>(i % 16);
        } else if ((i -= 64) < 32) {
            *alpha[i / 8] = static_cast<uint8_t>(i % 8);
        } else if ((i -= 32) < 20) {
            sl_combiner_unit& u = i < 10 ? s.color : s.alpha;
            u.op = ops[i % 10];
            u.bias = u.scale = 0;
        } else if ((i -= 20) < 48) {
            sl_combiner_unit& u = i % 2 ? s.alpha : s.color;
            u.op = static_cast<uint8_t>(i / 24);
            u.bias = static_cast<uint8_t>(i / 2 % 3);
            u.scale = static_cast<uint8_t>(i / 6 % 4);
            u.clamp = static_cast<uint8_t>(i / 2 % 2);
        } else {
            i -= 48;
            (i % 2 ? s.alpha : s.color).dest = static_cast<uint8_t>(i / 2);
        }
    });
    compare("inputs and operations", list);
}

TEST_CASE("material lowering: swap tables and konst") {
    // Each rasterized and texture swap table, of random tables, and each konst selection of color and of alpha.
    std::vector<Cell> list = cells(16 + 64, 0x16C02, [](Cell& c, uint32_t i, Rng&) {
        sl_combiner_stage& s = c.combiner.stages[0];
        if (i < 16) {
            s.ras_swap = static_cast<uint8_t>(i % 4);
            s.tex_swap = static_cast<uint8_t>(i / 4);
            s.color.a = SL_CC_RASC;
            s.color.b = SL_CC_TEXC;
            s.alpha.d = SL_CA_TEXA;
            s.channel = SL_COLOR0A0;
        } else {
            i -= 16;
            (i < 32 ? s.konst_color : s.konst_alpha) = static_cast<uint8_t>(i % 32);
            s.color.c = SL_CC_KONST;
            s.alpha.c = SL_CA_KONST;
        }
    });
    compare("swaps and konst", list);
}

TEST_CASE("material lowering: each indirect format and field") {
    // A stage that offsets by lookup 0 of a combiner of at least one, with each format, bias, bump alpha, matrix,
    // wrap and add_prev; and a lookup past the count.
    std::vector<Cell> list = cells(4 + 8 + 4 * 2 + 16 + 8 + 8 + 2 + 4, 0x16C03, [](Cell& c, uint32_t i, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.indirect_count = static_cast<uint8_t>(std::max<uint32_t>(k.indirect_count, 1));
        k.stage_count = static_cast<uint8_t>(std::max<uint32_t>(k.stage_count, 2));
        sl_combiner_stage& s = k.stages[1];
        random_stage_indirect(rng, s.indirect);
        s.indirect.lookup = 0;
        s.texture = 0;
        s.color.b = SL_CC_TEXC;
        sl_combiner_stage_indirect& ind = s.indirect;
        if (i < 4) {
            ind.format = static_cast<uint8_t>(i);
        } else if ((i -= 4) < 8) {
            ind.bias = static_cast<uint8_t>(i);
        } else if ((i -= 8) < 8) {
            ind.bump_alpha = static_cast<uint8_t>(i % 4);
            ind.format = static_cast<uint8_t>(rng.below(4));
            k.stages[0].indirect.bump_alpha = static_cast<uint8_t>(1 + rng.below(3));
            k.stages[0].indirect.lookup = 0;
            s.channel = static_cast<uint8_t>(i < 4 ? SL_ALPHA_BUMP : SL_ALPHA_BUMPN);
            s.color.a = SL_CC_RASC;
            s.alpha.a = SL_CA_RASA;
        } else if ((i -= 8) < 16) {
            ind.matrix = static_cast<uint8_t>(i);
        } else if ((i -= 16) < 8) {
            ind.wrap_s = static_cast<uint8_t>(i);
        } else if ((i -= 8) < 8) {
            ind.wrap_t = static_cast<uint8_t>(i);
        } else if ((i -= 8) < 2) {
            ind.add_prev = static_cast<uint8_t>(i);
        } else {
            i -= 2;
            k.indirect_count = static_cast<uint8_t>(i);
            ind.lookup = static_cast<uint8_t>(std::min<uint32_t>(i, 3));
        }
    });
    compare("indirect", list);
}

// ---- What the fragment writes ---------------------------------------------------------------------------------------

TEST_CASE("material lowering: each alpha-test fold") {
    // Every pair of comparisons under every operation, which the lowering folds where a pair decides alone.
    std::vector<Cell> list = cells(8 * 8 * 4, 0x16C04, [](Cell& c, uint32_t i, Rng&) {
        sl_combiner_desc& k = c.combiner;
        k.alpha_test = 1;
        k.alpha_comp[0] = static_cast<uint8_t>(i % 8);
        k.alpha_comp[1] = static_cast<uint8_t>(i / 8 % 8);
        k.alpha_op = static_cast<uint8_t>(i / 64);
        c.kind = Kind::mesh;
    });
    compare("alpha test", list);
}

TEST_CASE("material lowering: the cutoff, constant alpha, dither, RGBA6 and each write mode") {
    // Each output under each write mode, with and without a constant alpha and a cutoff, opaque and blended by the
    // source's alpha (which draws a constant alpha twice).
    std::vector<Cell> list = cells(3 * 4 * 2 * 2 * 2, 0x16C05, [](Cell& c, uint32_t i, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.output = static_cast<uint8_t>(i % 3);
        k.write = static_cast<uint8_t>(i / 3 % 4);
        k.constant_alpha = static_cast<uint8_t>(i / 12 % 2);
        c.cutoff = i / 24 % 2 ? rng.range(0.2f, 0.8f) : 0.0f;
        c.blend = i / 48 ? SL_BLEND_ALPHA : SL_BLEND_OPAQUE;
    });
    compare("outputs", list, Options{});
    compare("outputs at render scale 2", list, Options{2});
}

TEST_CASE("material lowering: each z texture format, early depth and fog kind") {
    // Each depth texture use and format, with the early depth test and without, under fog and not; then each fog
    // function, orthographic and not, with the range and without.
    std::vector<Cell> list = cells(2 * 3 * 2 * 2 + 6 * 2 * 2 * 2, 0x16C06, [](Cell& c, uint32_t i, Rng&) {
        sl_combiner_desc& k = c.combiner;
        static const uint8_t fogs[] = {SL_FOG_NONE, SL_FOG_LINEAR, SL_FOG_EXP,
                                       SL_FOG_EXP2, SL_FOG_REVEXP, SL_FOG_REVEXP2};
        if (i < 24) {
            k.depth_texture = static_cast<uint8_t>(1 + i % 2);
            k.depth_format = static_cast<uint8_t>(i / 2 % 3);
            k.early_depth = static_cast<uint8_t>(i / 6 % 2);
            k.fog = i / 12 ? uint8_t{SL_FOG_LINEAR} : uint8_t{SL_FOG_NONE};
            sl_combiner_stage& last = k.stages[k.stage_count - 1];
            last.texture = static_cast<uint8_t>(i % SL_DRAW_MAX_TEXTURES);
        } else {
            i -= 24;
            k.depth_texture = 0;
            k.fog = static_cast<uint8_t>(fogs[i % 6] | (i / 6 % 2 ? SL_FOG_ORTHO : 0));
            k.fog_range = static_cast<uint8_t>(i / 12 % 2);
            // Densities across the square: perspective fog of distances from a twentieth to one, orthographic fog
            // of its depth; or the case's random values.
            if (i / 24 == 0) {
                c.params.fog_a = (k.fog & SL_FOG_ORTHO) ? 1.0f : 0.05f;
                c.params.fog_c = 0.0f;
                c.params.fog_b_magnitude = 0xFFFFFFu;
                c.params.fog_b_shift = 0;
            }
        }
    });
    compare("depth textures and fog", list);
}

// ---- Coordinates and lighting ---------------------------------------------------------------------------------------

TEST_CASE("material lowering: each texgen type and emboss") {
    // A matrix generator of each source, projected or not, with abc1 or not, normalized or not; color generators;
    // emboss of an earlier generator, projected and not, toward each light; each read by a stage.
    std::vector<Cell> list = cells(13 * 8 + 2 * 2 + 16, 0x16C07, [](Cell& c, uint32_t i, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.texgen_count = static_cast<uint8_t>(std::max<uint32_t>(k.texgen_count, 2));
        sl_combiner_texgen& t = k.texgens[1];
        t = {};
        if (i < 104) {
            t.type = SL_TEXGEN_MATRIX;
            t.source = static_cast<uint8_t>(i % 13);
            t.projected = static_cast<uint8_t>(i / 13 % 2);
            t.abc1 = static_cast<uint8_t>(i / 26 % 2);
            t.normalize = static_cast<uint8_t>(i / 52 % 2);
        } else if ((i -= 104) < 4) {
            t.type = static_cast<uint8_t>(SL_TEXGEN_COLOR0 + i % 2);
            t.projected = static_cast<uint8_t>(i / 2);
            k.channel_count = static_cast<uint8_t>(rng.below(3));
        } else {
            i -= 4;
            k.texgens[0] = random_texgen(rng, 0);
            k.texgens[0].projected = static_cast<uint8_t>(i % 2);
            t.type = SL_TEXGEN_EMBOSS;
            t.source = 0;
            t.light = static_cast<uint8_t>(i / 2);
            c.light_count = static_cast<uint8_t>(i % 3 ? SL_COMBINER_MAX_LIGHTS : t.light); // present, or absent
            c.attributes |= has_normal | has_binormal | has_tangent;
        }
        k.stages[0].texture = static_cast<uint8_t>(rng.below(SL_DRAW_MAX_TEXTURES));
        k.stages[0].texcoord = 1;
        k.stages[0].color.a = SL_CC_TEXC;
        if (c.kind == Kind::particles)
            c.kind = Kind::mesh;
    });
    compare("texgens", list);
}

// One channel and two; each channel's sources, lit or not, each diffuse function and attenuation, its lights enabled
// in random mixes; with the draw's lights all present, three of them, some zero handles, and none. As points, where
// each fragment's varyings are its vertex's, with `points`.
std::vector<Cell> lighting_cells(bool points) {
    return cells(2 * 2 * 2 * 2 * 3 * 3, 0x16C08, [points](Cell& c, uint32_t i, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.channel_count = static_cast<uint8_t>(1 + i % 2);
        for (sl_combiner_lighting& l : k.lighting) {
            l.lit = static_cast<uint8_t>(i / 2 % 2);
            l.material_source = static_cast<uint8_t>(i / 4 % 2);
            l.ambient_source = static_cast<uint8_t>(i / 8 % 2);
            l.diffuse = static_cast<uint8_t>(i / 16 % 3);
            l.attenuation = static_cast<uint8_t>(i / 48 % 3);
        }
        const uint32_t lights = i % 3;
        c.light_count = lights == 0 ? uint8_t{SL_COMBINER_MAX_LIGHTS} : lights == 1 ? uint8_t{3} : uint8_t{0};
        if (lights == 0)
            for (uint32_t n = 0; n < SL_COMBINER_MAX_LIGHTS; ++n)
                c.lights[n] = static_cast<uint8_t>(1 + n);
        c.attributes |= rng.one_in(4) ? 0u : has_normal;
        sl_combiner_stage& s = k.stages[0];
        s.channel = static_cast<uint8_t>(rng.one_in(2) ? SL_COLOR0A0 : SL_COLOR1A1);
        s.color.a = SL_CC_RASC;
        s.alpha.a = SL_CA_RASA;
        if (points)
            c.kind = Kind::points;
    });
}

// The case's cells drawn natively lit at each vertex and at each pixel (sl_render_set_lighting), in GX's steps or in
// floats: every channel within `bound` levels, 0 for the same bytes, the records that light a channel lowered lit at
// each pixel and the rest not. Prints how far apart they are; channels past the bound name the first one's page,
// frame, pixel and cell.
void compare_lighting(const char* name, const std::vector<Cell>& list, bool floats, uint32_t bound) {
    Options vertices;
    vertices.floats = floats;
    Options pixels = vertices;
    pixels.lighting = SL_LIGHTING_PER_PIXEL;
    const Drawn a = draw_cells(list, vertices, true);
    const Drawn b = draw_cells(list, pixels, true);
    REQUIRE_EQ(b.made.size(), list.size());
    CHECK(b.stats.draws_specialized > 0);
    CHECK_EQ(b.stats.draws_unspecialized, uint64_t{0});
    uint32_t lit = 0;
    for (const Drawn* d : {&a, &b})
        for (const std::string& line : d->lowered) {
            render::Specialization record;
            render::ShaderVariant variant{};
            REQUIRE(render::parse_native(line.c_str(), &record, &variant));
            const bool pixel = variant.lighting == render::lighting_pixels;
            CHECK(!pixel || (d == &b && render::lights_channels(record) && !variant.particles));
            CHECK(pixel || d == &a || !render::lights_channels(record) || variant.particles);
            lit += pixel;
        }
    REQUIRE_EQ(a.pixels.size(), b.pixels.size());
    uint64_t differ = 0, over = 0;
    uint32_t largest = 0;
    size_t first = a.pixels.size();
    for (size_t i = 0; i < a.pixels.size(); ++i) {
        const auto d = static_cast<uint32_t>(std::abs(int{a.pixels[i]} - int{b.pixels[i]}));
        differ += d != 0;
        largest = std::max(largest, d);
        if (d > bound) {
            ++over;
            first = std::min(first, i);
        }
    }
    std::printf("  %s: %zu cells, %u records lit at each pixel, %llu channels differ, by at most %u\n", name,
                list.size(), lit, static_cast<unsigned long long>(differ), largest);
    CHECK(lit > 0);
    if (over != 0) {
        const uint32_t w = a.target_width, h = a.target_height;
        const size_t pixel = first / 4, frame = pixel / (size_t{w} * h), at = pixel % (size_t{w} * h);
        const auto x = static_cast<uint32_t>(at % w), y = static_cast<uint32_t>(at / w);
        const size_t cell = frame / 2 * page_cells + (y / cell_size) * columns + x / cell_size;
        const uint8_t* p = &a.pixels[pixel * 4];
        const uint8_t* q = &b.pixels[pixel * 4];
        char values[96];
        std::snprintf(values, sizeof values, ": per vertex %u %u %u %u, per pixel %u %u %u %u", p[0], p[1], p[2], p[3],
                      q[0], q[1], q[2], q[3]);
        std::string detail = std::string(name) + ": " + std::to_string(over) + " channels past " +
                             std::to_string(bound) + " levels, the first in page " + std::to_string(frame / 2) +
                             ", frame " + std::to_string(frame % 2) + ", at (" + std::to_string(x) + ", " +
                             std::to_string(y) + "), cell " + std::to_string(cell) + values;
        if (cell < b.made.size()) {
            char text[render::native_text_size];
            render::format_native(b.made[cell], render::ShaderVariant{}, text);
            const std::string record(text, 8 * render::record_words);
            for (const std::string& line : b.lowered)
                if (line.compare(0, record.size(), record) == 0)
                    detail += "\n    lowered: " + line;
        }
        fail(detail);
    }
}

TEST_CASE("material lowering: lighting, with lights present and absent") { compare("lighting", lighting_cells(false)); }

// Per pixel equals per vertex at the vertices.
TEST_CASE("material lowering: lit at each pixel, as at each vertex where they meet") {
    const std::vector<Cell> list = lighting_cells(true);
    compare_lighting("lit at each pixel, GX's steps", list, false, 0);
    compare_lighting("lit at each pixel, floats", list, true, 1);
}

// The lighting cells as retained quads with a normal stream, each vertex's normal the one make_normals makes of its
// quad turned to the side seen, and no generator reading the normal (an emboss reads it too). A cell's corners run
// clockwise on the screen, so each pixel shows its quad's back and the made normal turns there.
std::vector<Cell> made_normal_cells() {
    std::vector<Cell> list = lighting_cells(false);
    static const uint16_t quad[] = {0, 1, 2, 0, 2, 3};
    for (size_t i = 0; i < list.size(); ++i) {
        Cell& c = list[i];
        if (c.kind != Kind::skinned)
            c.kind = Kind::mesh;
        c.attributes |= has_normal;
        for (uint32_t n = 0; n < c.combiner.texgen_count; ++n) {
            sl_combiner_texgen& t = c.combiner.texgens[n];
            if (t.type == SL_TEXGEN_EMBOSS)
                t = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 0, 0};
            else if (t.type == SL_TEXGEN_MATRIX && t.source == SL_TEXGEN_FROM_NORMAL)
                t.source = SL_TEXGEN_FROM_POSITION;
        }
        const std::vector<Vertex> vertices = cell_vertices(c, static_cast<uint32_t>(i % page_cells), 0);
        render::Mesh m;
        m.vertex_count = 4;
        m.vertex_stride = sizeof(Vertex);
        m.index_count = 6;
        m.index_format = SL_INDEX_U16;
        m.attribute_count = 1;
        m.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, static_cast<uint32_t>(offsetof(Vertex, position))};
        sonar::Vector<float> normals;
        REQUIRE(render::make_normals(m, vertices.data(), quad, normals));
        for (uint32_t k = 0; k < 4; ++k)
            for (uint32_t a = 0; a < 3; ++a)
                c.corners[k].normal[a] = -normals[k * 3 + a];
    }
    return list;
}

// Channels of two drawings that differ.
uint64_t channels_differ(const Drawn& a, const Drawn& b) {
    REQUIRE_EQ(a.pixels.size(), b.pixels.size());
    uint64_t differ = 0;
    for (size_t i = 0; i < a.pixels.size(); ++i)
        differ += a.pixels[i] != b.pixels[i];
    return differ;
}

// A draw lit at each pixel whose mesh has no normal stream reads its made normals as it would the same normals in a
// stream, also where the setting was turned on only after its mesh was made: each mesh is given them as it is made.
TEST_CASE("material lowering: made normals light as the same normals in a stream") {
    const std::vector<Cell> with = made_normal_cells();
    std::vector<Cell> without = with;
    for (Cell& c : without)
        c.attributes &= ~has_normal;
    Options stream;
    stream.lighting = SL_LIGHTING_PER_PIXEL;
    Options made = stream;
    made.lighting |= SL_LIGHTING_MADE_NORMALS;
    Options late = made;
    late.lighting_late = true;
    const Drawn a = draw_cells(with, stream, true);
    const Drawn b = draw_cells(without, made, true);
    const Drawn none = draw_cells(without, stream, true);
    const Drawn c = draw_cells(without, late, true);
    REQUIRE_EQ(b.made.size(), with.size());
    uint64_t lit = 0;
    for (const render::Specialization& record : b.made)
        lit += render::lights_channels(record);
    const uint64_t changed = channels_differ(a, none);
    std::printf("  %zu cells, %llu lit; their made normals change %llu channels from none\n", with.size(),
                static_cast<unsigned long long>(lit), static_cast<unsigned long long>(changed));
    CHECK(lit > 0);
    CHECK(changed > 0);
    CHECK_EQ(channels_differ(a, b), uint64_t{0});
    // Each cell's mesh and the probe's given normals, the setting on or off as they were made, and none missing; where
    // the cells' meshes have normals of their own, the probe's alone.
    CHECK_EQ(channels_differ(c, b), uint64_t{0});
    CHECK_EQ(a.stats.normals_made, uint64_t{1});
    CHECK_EQ(b.stats.normals_made, uint64_t{with.size() + 1});
    CHECK_EQ(b.stats.normals_missing, uint64_t{0});
    CHECK_EQ(none.stats.normals_made, uint64_t{with.size() + 1});
    CHECK_EQ(none.stats.normals_missing, uint64_t{0});
    CHECK_EQ(c.stats.normals_made, uint64_t{with.size() + 1});
    CHECK_EQ(c.stats.normals_missing, uint64_t{0});
    CHECK_EQ(b.stats.draws_unspecialized, uint64_t{0});
}

// ---- Variants -------------------------------------------------------------------------------------------------------

// ---- Added lights --------------------------------------------------------------------------------------------------

// Lamps over a lit quad, drawn natively in a library of its own. The quad is lit in channel 0 by an ambient of 20 and a
// material of 255 from the registers, by none of GX's lights; each lamp is an unseen cube of side 0.5 that gives light
// by the kit's flag (lamp_light). The camera stands at the origin, looking down -z, its near plane 0.5 and its far
// 100, a quarter turn across.
constexpr uint32_t lamp_target = 64;

struct Lamp {
    float at[3];
    uint32_t color; // which of lamp_texels
};

// The lamps' textures, two texels each, and their glows: the mean of the light the texels add, each color at its
// alpha in linear light (the power 2.2 of it from 0 to 1), weighted by its luminance there, encoded again. The first's
// texels add (0.586, 0.128, 0) of luminance 0.2126 * 0.586 + 0.7152 * 0.128 = 0.2158 and (0, 0.0114, 0.0523) of
// 0.0119, so its red is (0.586 * 0.2158 / 0.2277)^(1 / 2.2) of 255, 195, and so on; the third's add a blue of
// luminance 0.0722 and a green of 0.7152, so 0.0722 / 0.7874 of blue, 86 encoded, and 0.7152 / 0.7874, 244.
constexpr uint8_t lamp_texels[3][8] = {
    {200, 100, 0, 255, 0, 100, 200, 85}, {255, 255, 255, 255, 255, 255, 255, 255}, {0, 0, 255, 255, 0, 255, 0, 255}};
constexpr float lamp_glows[3][3] = {{195, 98, 17}, {255, 255, 255}, {0, 244, 86}};

struct Quad {
    float corners[4][3];
    float normal[3];
};
// Facing the camera at z = -4, from -3 to 3 in x and y: pixel x's center is at (x + 0.5) / 8 - 4, y's at 4 - (y +
// 0.5) / 8, so pixels 8 to 55 each way are on it.
constexpr Quad facing_quad = {{{-3, -3, -4}, {3, -3, -4}, {3, 3, -4}, {-3, 3, -4}}, {0, 0, 1}};
// The floor at y = -1, from -8 to 8 in x and from -0.6 to -40 in z.
constexpr Quad floor_quad = {{{-8, -1, -0.6f}, {8, -1, -0.6f}, {8, -1, -40}, {-8, -1, -40}}, {0, 1, 0}};

// The sink's grid of one cell while it lives.
struct OneCell {
    explicit OneCell(bool on) { render::set_light_grid_one_cell(on); }
    ~OneCell() { render::set_light_grid_one_cell(false); }
    OneCell(const OneCell&) = delete;
    OneCell& operator=(const OneCell&) = delete;
};

struct LampFrames {
    std::vector<std::vector<uint8_t>> pixels; // each frame's, RGBA8 rows
    sl_render_stats stats{};
    bool lights_wanted = false; // the draws' classes wanted for the lights, once the lighting was set
};

// What draw_lamps draws besides the lamps: the quad prelit, its channel lighting nothing, of the material prelit_level
// and with or without its normals; and the lamps' class.
constexpr uint8_t prelit_level = 80;
struct LampOptions {
    bool prelit = false;
    bool own_normals = false; // a prelit quad's
    sl_draw_class lamp_class = SL_DRAW_CLASS_WORLD;
    bool wound_back = false;      // the quad's triangles wound clockwise, as GX's games wind their fronts
    uint8_t level = prelit_level; // a prelit quad's material
    uint8_t konst = 0;            // not 0: the stage's color konst color 0 of this level times the channel's, not it
    bool gx_light = false;        // a lit quad's channel also lit by a game's white light one before the quad's center
    // Not 0: the quad drawn in an owner, and each lamp given as a kit's light (sl_frame_scene_light) of its glow
    // reaching 4, after the quad, not drawn: 1 a light of all draws, 2 of the quad's owner alone (SL_SCENE_LIGHT_
    // OWNER_ONLY, in that owner begun again), 3 of another owner's alone.
    uint32_t scene_lights = 0;
    // Not SL_SHADOWS_OFF: shadows at this level, the scene of rays asked for at the start at SL_SHADOWS_RAYS, and each
    // list of lamps drawn as three frames rather than two, so the scene is readied before the pixels are kept.
    sl_shadows shadows = SL_SHADOWS_OFF;
    // A prelit wall of the world, opaque, in the plane x = 0 over the quad's height, from the quad to 2 nearer the
    // camera: seen edge on, between the quad's halves.
    bool wall = false;
};

// Each list of lamps drawn over the quad as two frames, the second's pixels kept, with sl_render_set_lighting's flags.
// Each list is a new place, its first frame a cut, so the last list's lights go at once rather than fading out.
LampFrames draw_lamps(const Quad& quad, uint32_t lighting, bool floats, bool one_cell,
                      const std::vector<std::vector<Lamp>>& frames, const LampOptions& options = {}) {
    LampFrames out;
    const OneCell grid(one_cell);
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = lamp_target;
    desc.height = lamp_target;
    desc.pipeline_cache = "";
    if (options.shadows == SL_SHADOWS_RAYS)
        desc.flags = SL_RENDER_RAY_SCENE;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(sl_render_set_exact_materials(floats ? 0 : 1), SL_OK);
    // Before the meshes and textures, so that their shapes and means are taken.
    REQUIRE_EQ(sl_render_set_lighting(lighting), SL_OK);
    out.lights_wanted = render::classes_wanted(render::classes_want_lights);
    if (options.shadows != SL_SHADOWS_OFF)
        REQUIRE_EQ(sl_render_set_shadows(options.shadows), SL_OK);

    struct SurfaceVertex {
        float position[3];
        float normal[3];
    };
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    SurfaceVertex quad_vertices[4];
    for (uint32_t v = 0; v < 4; ++v)
        for (uint32_t k = 0; k < 3; ++k) {
            quad_vertices[v].position[k] = quad.corners[v][k];
            quad_vertices[v].normal[k] = quad.normal[k];
        }
    const uint16_t quad_indices[2][6] = {{0, 1, 2, 0, 2, 3}, {0, 2, 1, 0, 3, 2}};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = sizeof(SurfaceVertex);
    md.attributes = attributes;
    md.attribute_count = options.prelit && !options.own_normals ? 1 : 2;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = quad_vertices;
    md.indices = quad_indices[options.wound_back ? 1 : 0];
    const sl_mesh surface = sl_mesh_create(&md);
    REQUIRE(surface.id != 0);
    // The lamp: a cube about its origin.
    float cube[8][3];
    for (uint32_t v = 0; v < 8; ++v) {
        const uint32_t x = (v & 1) ^ ((v >> 1) & 1), y = (v >> 1) & 1, z = (v >> 2) & 1;
        cube[v][0] = x ? 0.25f : -0.25f;
        cube[v][1] = y ? 0.25f : -0.25f;
        cube[v][2] = z ? 0.25f : -0.25f;
    }
    const uint16_t cube_indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                       3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    sl_mesh_desc cd = md;
    cd.vertex_count = 8;
    cd.vertex_stride = 12;
    cd.attribute_count = 1;
    cd.index_count = 36;
    cd.vertices = cube;
    cd.indices = cube_indices;
    const sl_mesh lamp_mesh = sl_mesh_create(&cd);
    REQUIRE(lamp_mesh.id != 0);
    const float near_z = quad.corners[0][2] + 2.0f;
    const float wall_vertices[4][3] = {{0.0f, quad.corners[0][1], quad.corners[0][2]},
                                       {0.0f, quad.corners[2][1], quad.corners[0][2]},
                                       {0.0f, quad.corners[2][1], near_z},
                                       {0.0f, quad.corners[0][1], near_z}};
    sl_mesh_desc wd = md;
    wd.vertex_stride = 12;
    wd.attribute_count = 1;
    wd.vertices = wall_vertices;
    wd.indices = quad_indices[0];
    const sl_mesh wall = options.wall ? sl_mesh_create(&wd) : sl_mesh{};
    REQUIRE((wall.id != 0) == options.wall);
    sl_texture lamp_textures[3];
    for (uint32_t t = 0; t < 3; ++t) {
        sl_texture_desc td{};
        td.width = 2;
        td.height = 1;
        td.format = SL_TEXTURE_RGBA8;
        td.data = lamp_texels[t];
        lamp_textures[t] = sl_texture_create(&td);
        REQUIRE(lamp_textures[t].id != 0);
    }

    // The quad's color rasterized from channel 0, lit, its alpha unlit.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_NONE};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    if (options.prelit)
        combiner.lighting[0] = combiner.lighting[2];
    else if (options.gx_light)
        combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
    if (options.konst != 0)
        stage.color = {SL_CC_ZERO, SL_CC_KONST,   SL_CC_RASC, SL_CC_ZERO, SL_TEV_ADD,
                       SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    sl_material_desc surface_material{};
    surface_material.cull = SL_CULL_NONE;
    surface_material.combiner = &combiner;
    const sl_material lit = sl_material_create(&surface_material);
    REQUIRE(lit.id != 0);
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 20;
        params.material[0][k] = options.prelit && k < 3 ? options.level : 255;
        params.konst[0][k] = k < 3 ? options.konst : 255;
    }
    // The wall's: its channel lighting nothing, of prelit_level.
    sl_combiner_desc wall_combiner = combiner;
    wall_combiner.lighting[0] = wall_combiner.lighting[2];
    wall_combiner.stages[0].color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                                     SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    sl_material_desc wall_material = surface_material;
    wall_material.combiner = &wall_combiner;
    const sl_material prelit_wall = options.wall ? sl_material_create(&wall_material) : sl_material{};
    REQUIRE((prelit_wall.id != 0) == options.wall);
    sl_combiner_params wall_params = params;
    for (uint32_t k = 0; k < 3; ++k)
        wall_params.material[0][k] = prelit_level;
    sl_material_desc lamp_material{};
    lamp_material.cull = SL_CULL_NONE;
    lamp_material.flags = SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_DEPTH_WRITE;
    const sl_material unseen = sl_material_create(&lamp_material);
    REQUIRE(unseen.id != 0);

    constexpr float near = 0.5f, far = 100.0f;
    sl_view_desc vd{};
    vd.camera.view = sl_mat34_identity();
    vd.camera.projection = sl_mat44_identity();
    vd.camera.projection.m[2][2] = -far / (far - near);
    vd.camera.projection.m[2][3] = -near * far / (far - near);
    vd.camera.projection.m[3][2] = -1.0f;
    vd.camera.projection.m[3][3] = 0.0f;
    vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    vd.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    vd.clear_depth = 1.0f;
    const size_t frame_bytes = size_t{lamp_target} * lamp_target * 4;
    const uint32_t passes = options.shadows != SL_SHADOWS_OFF ? 3 : 2;
    for (const std::vector<Lamp>& lamps : frames) {
        for (uint32_t pass = 0; pass < passes; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view view = sl_frame_view(frame, &vd);
            REQUIRE(view.id != 0);
            if (pass == 0)
                REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
            // Of the world, so that it receives the lights.
            const sl_mat34 still = sl_mat34_identity();
            const sl_xform surface_xf = sl_xform_set(frame, 0x8FFu, &still, 0);
            REQUIRE(surface_xf.id != 0);
            sl_draw_desc d{};
            d.mesh = surface;
            d.material = lit;
            d.xforms = &surface_xf;
            d.xform_count = 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.combiner_params = &params;
            // The game's light: white, its distance attenuation 1 / (0.25 + 0.75 d^2), full at the quad's center
            // and a sixtieth of it at its corners, so that the quad's vertices and its pixels light it apart.
            sl_light gx_light{};
            if (options.gx_light) {
                const sl_mat34 light_at = translation(0.0f, 0.0f, quad.corners[0][2] + 1.0f);
                sl_light_desc ld{};
                ld.xform = sl_xform_set(frame, 0x8FEu, &light_at, 0);
                REQUIRE(ld.xform.id != 0);
                for (uint8_t& c : ld.color)
                    c = 255;
                ld.angle_attenuation[0] = 1.0f;
                ld.distance_attenuation[0] = 0.25f;
                ld.distance_attenuation[2] = 0.75f;
                gx_light = sl_frame_light(frame, &ld);
                REQUIRE(gx_light.id != 0);
                d.lights = &gx_light;
                d.light_count = 1;
            }
            constexpr uint64_t quad_owner = 0x51u, other_owner = 0x52u;
            if (options.scene_lights != 0)
                sl_owner_begin(frame, quad_owner);
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            if (options.scene_lights != 0)
                sl_owner_end(frame);
            if (options.wall) {
                sl_draw_desc w = d;
                w.mesh = wall;
                w.material = prelit_wall;
                w.combiner_params = &wall_params;
                w.lights = nullptr;
                w.light_count = 0;
                REQUIRE_EQ(sl_frame_draw(frame, view, &w), SL_OK);
            }
            for (uint32_t n = 0; n < lamps.size() && options.scene_lights != 0; ++n) {
                sl_scene_light_desc light{};
                light.struct_size = sizeof light;
                light.position = {lamps[n].at[0], lamps[n].at[1], lamps[n].at[2]};
                light.radius = 4.0f;
                light.color = {lamp_glows[lamps[n].color][0] / 255.0f, lamp_glows[lamps[n].color][1] / 255.0f,
                               lamp_glows[lamps[n].color][2] / 255.0f};
                light.flags = options.scene_lights > 1 ? SL_SCENE_LIGHT_OWNER_ONLY : 0u;
                if (options.scene_lights > 1)
                    sl_owner_begin(frame, options.scene_lights == 2 ? quad_owner : other_owner);
                REQUIRE_EQ(sl_frame_scene_light(frame, view, &light), SL_OK);
                if (options.scene_lights > 1)
                    sl_owner_end(frame);
            }
            for (uint32_t n = 0; n < lamps.size() && options.scene_lights == 0; ++n) {
                const Lamp& lamp = lamps[n];
                const sl_mat34 at = translation(lamp.at[0], lamp.at[1], lamp.at[2]);
                const sl_xform xf = sl_xform_set(frame, 0x900u + n, &at, 0);
                REQUIRE(xf.id != 0);
                sl_texture_binding binding{};
                binding.texture = lamp_textures[lamp.color];
                sl_draw_desc ld{};
                ld.mesh = lamp_mesh;
                ld.material = unseen;
                ld.color = {1, 1, 1, 1};
                ld.xforms = &xf;
                ld.xform_count = 1;
                ld.cls = options.lamp_class;
                ld.flags = SL_DRAW_GIVES_LIGHT;
                ld.textures = &binding;
                ld.texture_count = 1;
                REQUIRE_EQ(sl_frame_draw(frame, view, &ld), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        out.pixels.push_back(std::move(pixels));
    }
    sl_render_get_stats(&out.stats);
    return out;
}

// A lamp's light, as the library makes it with no world's units: in linear light, an effect's (a light that moves)
// its glow, reaching four times its cube's side, 2; a static one of the world's (a fixed light, a map's lamp) 0.6 of
// it, reaching twenty times its side, 10, by its brightest part over 0.6, square-rooted, at least 0.4, and its color
// times its coverage: its cube's faces, 1.5 in all, over a fifth of its reach squared, at most 1.
struct LampLight {
    double color[3];
    double reach;
};

LampLight lamp_light(uint32_t color, bool fixed) {
    LampLight out{};
    double peak = 0.0;
    const double intensity = fixed ? 0.52 : 0.80;
    for (int k = 0; k < 3; ++k) {
        out.color[k] = intensity * std::pow(lamp_glows[color][k] / 255.0, 2.2);
        peak = std::max(peak, out.color[k]);
    }
    out.reach = fixed ? 10.0 * std::clamp(std::sqrt(peak / 0.52), 0.4, 1.0) : 2.0;
    const double cover = 0.2 * out.reach;
    const double area_cov = std::min(1.5 / (cover * cover), 1.0);
    const double coverage =
        fixed ? std::clamp(std::sqrt(area_cov), 0.28, 1.0) : std::clamp(std::sqrt(area_cov), 0.35, 1.0);
    for (double& c : out.color)
        c *= coverage;
    return out;
}

// A lamp's light at d^2 from it, by its reach r: w^2 / (1 + k x) where x = d^2 / r^2 and w = 1 - x, 0 past r.
double lamp_falloff(double d2, double reach, bool fixed) {
    const double x = d2 / (reach * reach);
    const double window = std::max(0.0, 1.0 - x);
    return window * window / (1.0 + (fixed ? 10.0 : 16.0) * x);
}

// The light the lamps add at the facing quad's pixel (x, y), linear: each lamp's light lamp_falloff by its reach,
// times the cosine to it, d from the pixel's point to the lamp, times the surface's diffuse energy share.
std::array<double, 3> lamps_at(double x, double y, const std::vector<Lamp>& lamps, bool fixed) {
    std::array<double, 3> added{};
    const double diff_energy = 1.0 - 0.04 * (1.0 - 0.6) * 0.65;
    for (const Lamp& lamp : lamps) {
        const LampLight light = lamp_light(lamp.color, fixed);
        const double d[3] = {lamp.at[0] - x, lamp.at[1] - y, lamp.at[2] + 4.0};
        const double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        const double falloff = lamp_falloff(d2, light.reach, fixed);
        const double diffuse = d2 > 0.0 ? std::max(0.0, d[2] / std::sqrt(d2)) : 1.0;
        for (size_t k = 0; k < 3; ++k)
            added[k] += light.color[k] * falloff * diffuse * diff_energy;
    }
    return added;
}

// The specular light the lamps add at the facing quad's pixel (x, y), linear, the eye at the origin: each lamp's light
// lamp_falloff by its reach, times GGX's distribution (times pi) at roughness 0.6, widened by a sphere 0.03 of its
// reach across seen from the point, Smith's height-correlated visibility, Schlick's Fresnel from 0.04, and the cosine
// to it.
std::array<double, 3> lamps_specular(double x, double y, const std::vector<Lamp>& lamps, bool fixed) {
    std::array<double, 3> added{};
    const double eye = std::sqrt(x * x + y * y + 16.0);
    const double v[3] = {-x / eye, -y / eye, 4.0 / eye};
    const double a = 0.6 * 0.6, a2 = a * a;
    const auto smith = [&](double c) { return std::sqrt(c * c * (1.0 - a2) + a2); };
    for (const Lamp& lamp : lamps) {
        const LampLight light = lamp_light(lamp.color, fixed);
        const double d[3] = {lamp.at[0] - x, lamp.at[1] - y, lamp.at[2] + 4.0};
        const double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
        if (!(d2 > 0.0))
            continue;
        const double length = std::sqrt(d2);
        double h[3] = {v[0] + d[0] / length, v[1] + d[1] / length, v[2] + d[2] / length};
        const double hl = std::sqrt(h[0] * h[0] + h[1] * h[1] + h[2] * h[2]);
        for (double& c : h)
            c /= hl;
        const double nl = std::clamp(d[2] / length, 0.0, 1.0), nv = std::max(v[2], 1e-4);
        const double nh = std::clamp(h[2], 0.0, 1.0),
                     vh = std::clamp(v[0] * h[0] + v[1] * h[1] + v[2] * h[2], 0.0, 1.0);
        const double sphere = std::min(a + 0.015 * light.reach / length, 1.0), sphere2 = sphere * sphere;
        const double lobe = nh * nh * (sphere2 - 1.0) + 1.0;
        const double visibility = 0.5 / std::max(nl * smith(nv) + nv * smith(nl), 1e-5);
        const double fresnel = 0.04 + 0.96 * std::pow(1.0 - vh, 5.0);
        const double specular = sphere2 / (lobe * lobe) * visibility * fresnel * nl * 0.55;
        for (size_t k = 0; k < 3; ++k)
            added[k] += light.color[k] * lamp_falloff(d2, light.reach, fixed) * specular;
    }
    return added;
}

// Display levels from 0 to 1 and linear light, by the power 2.2.
double decode(double v) { return std::pow(v, 2.2); }
double encode(double v) { return std::pow(v, 1.0 / 2.2); }

// A color part of 0 to 255 with specular light added on top in linear light, in GX's steps, rounded to at most 255;
// in floats from 0 to 1, at most 1.
int with_specular(int part, double light) {
    return light > 0.0 ? static_cast<int>(std::min(255.0, std::nearbyint(255.0 * encode(decode(part / 255.0) + light))))
                       : part;
}
double with_specular(double part, double light) {
    return light > 0.0 ? std::min(1.0, encode(decode(part) + light)) : part;
}

// The facing quad's pixel in GX's steps, lit by an effect's lamps, worked by hand: the sum of lights, the ambient,
// truncated to 0 to 255, then the material of 255 scaled by it in 256ths, 255 reading as 256, so 19; the lamps' light
// then added to that in linear light, times the material's, 1, rounded to at most 255.
std::array<int, 4> facing_by_hand(uint32_t px, uint32_t py, const std::vector<Lamp>& lamps) {
    const double x = (px + 0.5) / 8.0 - 4.0, y = 4.0 - (py + 0.5) / 8.0;
    if (std::fabs(x) > 3.0 || std::fabs(y) > 3.0)
        return {0, 0, 0, 255};
    const std::array<double, 3> added = lamps_at(x, y, lamps, false);
    const std::array<double, 3> specular = lamps_specular(x, y, lamps, false);
    const double peak = std::max({added[0], added[1], added[2]});
    const double shoulder = 1.0 / (1.0 + 1.10 * peak);
    const double spec_peak = std::max({specular[0], specular[1], specular[2]});
    const double spec_shoulder = 1.0 / (1.0 + 0.55 * spec_peak);
    std::array<int, 4> out{0, 0, 0, 255};
    for (size_t k = 0; k < 3; ++k) {
        const int lit = (255 * (20 + (20 >> 7))) >> 8;
        const double total = 255.0 * encode(decode(lit / 255.0) + added[k] * shoulder);
        out[k] = with_specular(static_cast<int>(std::min(255.0, std::nearbyint(total))), specular[k] * spec_shoulder);
    }
    return out;
}

TEST_CASE("material lowering: an added light by numbers") {
    // The facing quad with an effect's lamp over its center, over its edge and past its reach, in GX's steps; each
    // pixel within 1 of the numbers worked by hand, the last frame the same as with no lights added.
    const std::vector<std::vector<Lamp>> frames = {
        {{{0.0f, 0.0f, -3.0f}, 0}}, {{{3.0f, 0.0f, -3.0f}, 0}}, {{{0.0f, 0.0f, -1.5f}, 0}}};
    LampOptions effect{};
    effect.lamp_class = SL_DRAW_CLASS_EFFECT;
    const LampFrames added =
        draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, false, false, frames, effect);
    REQUIRE_EQ(added.pixels.size(), frames.size());
    CHECK(added.lights_wanted);
    CHECK_EQ(added.stats.lights_added, uint64_t{frames.size() * 2});
    CHECK_EQ(added.stats.lights_unshaped, uint64_t{0});
    for (size_t f = 0; f < frames.size(); ++f) {
        uint32_t off = 0, lit = 0;
        int worst = 0;
        for (uint32_t py = 0; py < lamp_target; ++py)
            for (uint32_t px = 0; px < lamp_target; ++px) {
                const uint8_t* got = &added.pixels[f][(size_t{py} * lamp_target + px) * 4];
                const std::array<int, 4> want = facing_by_hand(px, py, frames[f]);
                int differ = 0;
                for (size_t k = 0; k < 4; ++k)
                    differ = std::max(differ, std::abs(int{got[k]} - want[k]));
                lit += want[0] > 19 ? 1u : 0u;
                if (differ > 1 && off++ < 4)
                    std::printf("  frame %zu pixel (%u, %u): %u %u %u %u, by hand %d %d %d %d\n", f, px, py, got[0],
                                got[1], got[2], got[3], want[0], want[1], want[2], want[3]);
                worst = std::max(worst, differ);
            }
        std::printf("  frame %zu: %u pixels lit by hand, the worst %d from the numbers\n", f, lit, worst);
        CHECK_EQ(off, 0u);
        CHECK_EQ(lit > 0, f != 2);
    }
    // At the quad's center, under the lamp, 1 from it: 19 of 255 with the lamp's glow of (195, 98, 17) added in
    // linear light by its falloff there, 0.29.
    const uint8_t* center = &added.pixels[0][(size_t{31} * lamp_target + 31) * 4];
    std::printf("  under the lamp: %u %u %u\n", center[0], center[1], center[2]);

    // Lights added by none: the same pixels as lit at each pixel alone, and no class wanted for the lights.
    const LampFrames alone =
        draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_MADE_NORMALS, false, false, {frames[2]});
    REQUIRE_EQ(alone.pixels.size(), size_t{1});
    CHECK(!alone.lights_wanted);
    CHECK_EQ(alone.stats.lights_added, uint64_t{0});
    CHECK(alone.pixels[0] == added.pixels[2]);
}

// The facing quad's pixel prelit, lit by lamps, worked by hand: the lamps' light as facing_by_hand's, of fixed
// lamps where baked (a static lamp of the world's), added to the material in linear light, a fixed lamp's times the
// share of it the material does not hold already, half where the material's luminance in linear light is 0.3 or more
// and less below; the channel's color that, rounded to at most 255 in GX's steps. With a konst color, the stage's
// color is it times the channel's, scaled by the sum over the clamped color where the sum passed it, to at most 255.
// In floats, the same by fractions of 1, rounded.
std::array<int, 4> prelit_by_hand(uint32_t px, uint32_t py, const std::vector<Lamp>& lamps, bool baked, bool floats,
                                  const LampOptions& options) {
    const double x = (px + 0.5) / 8.0 - 4.0, y = 4.0 - (py + 0.5) / 8.0;
    if (std::fabs(x) > 3.0 || std::fabs(y) > 3.0)
        return {0, 0, 0, 255};
    const std::array<double, 3> added = lamps_at(x, y, lamps, baked);
    const std::array<double, 3> specular = lamps_specular(x, y, lamps, baked);
    const double m = options.level / 255.0;
    const double dm = decode(m);
    const double raw_vis = std::clamp(dm / 0.02, 0.0, 1.0) * (0.45 + 0.55 * std::clamp(dm / 0.25, 0.0, 1.0));
    const double visibility = baked ? raw_vis : 1.0;
    const double headroom = 1.0 / (1.0 + 1.50 * dm);
    const double baked_s = 0.60 * raw_vis * headroom;
    const double seen = baked ? baked_s : std::min(baked_s * 1.45, 0.85);
    const double peak = std::max({added[0], added[1], added[2]}) * seen;
    const double shoulder = 1.0 / (1.0 + 1.10 * peak);
    const double spec_peak = std::max({specular[0], specular[1], specular[2]}) * visibility;
    const double spec_shoulder = 1.0 / (1.0 + 0.55 * spec_peak);
    double totals[3];
    for (size_t k = 0; k < 3; ++k)
        totals[k] = encode(decode(m) + added[k] * seen * shoulder);
    const double past_peak = std::max({totals[0], totals[1], totals[2], 1.0});
    const double past_ratio = 1.0 / (1.0 + 1.6 * (past_peak - 1.0));
    std::array<int, 4> out{0, 0, 0, 255};
    for (size_t k = 0; k < 3; ++k) {
        const int konst = options.konst;
        const double total = totals[k];
        const double past = 1.0 + (std::max(total, 1.0) - 1.0) * past_ratio;
        const double shone = specular[k] * visibility * spec_shoulder;
        if (floats) {
            const double tev = konst != 0 ? konst / 255.0 * std::min(1.0, total) : std::min(1.0, total);
            const double v = konst != 0 ? std::min(tev * past, std::max(tev, 1.0)) : tev;
            out[k] = static_cast<int>(std::lround(std::min(1.0, with_specular(v, shone)) * 255.0));
            continue;
        }
        const int ras = static_cast<int>(std::min(255.0, std::nearbyint(255.0 * total)));
        if (konst == 0) {
            out[k] = with_specular(ras, shone);
            continue;
        }
        const int tev = (konst * (ras + (ras >> 7)) + 128) >> 8;
        out[k] = with_specular(std::min(static_cast<int>(std::nearbyint(tev * past)), std::max(tev, 255)), shone);
    }
    return out;
}

// Checks a prelit quad drawn by draw_lamps against prelit_by_hand: each pixel within 1, and some brighter by hand than
// with no lamp; where past, some brighter than the konst color, past the channel's clamp.
void check_prelit(const LampFrames& drawn, const std::vector<Lamp>& lamps, bool baked, bool floats,
                  const LampOptions& options, const char* label, bool past = false) {
    REQUIRE_EQ(drawn.pixels.size(), size_t{1});
    CHECK_EQ(drawn.stats.lights_added, uint64_t{2});
    uint32_t off = 0, brighter = 0, past_clamp = 0;
    int worst = 0;
    for (uint32_t py = 0; py < lamp_target; ++py)
        for (uint32_t px = 0; px < lamp_target; ++px) {
            const uint8_t* got = &drawn.pixels[0][(size_t{py} * lamp_target + px) * 4];
            const std::array<int, 4> want = prelit_by_hand(px, py, lamps, baked, floats, options);
            const std::array<int, 4> unlit = prelit_by_hand(px, py, {}, baked, floats, options);
            int differ = 0;
            for (size_t k = 0; k < 4; ++k)
                differ = std::max(differ, std::abs(int{got[k]} - want[k]));
            brighter += want[0] > unlit[0] + 1 ? 1u : 0u;
            past_clamp += options.konst != 0 && want[0] > options.konst + 1 ? 1u : 0u;
            if (differ > 1 && off++ < 4)
                std::printf("  %s, pixel (%u, %u): %u %u %u %u, by hand %d %d %d %d\n", label, px, py, got[0], got[1],
                            got[2], got[3], want[0], want[1], want[2], want[3]);
            worst = std::max(worst, differ);
        }
    const uint8_t* center = &drawn.pixels[0][(size_t{31} * lamp_target + 31) * 4];
    std::printf("  %s: %u pixels brighter by hand, %u past the clamp, the worst %d from the numbers; under the lamp %u "
                "%u %u\n",
                label, brighter, past_clamp, worst, center[0], center[1], center[2]);
    CHECK_EQ(off, 0u);
    CHECK(brighter > 0);
    if (past)
        CHECK(past_clamp > 0);
}

TEST_CASE("material lowering: the added lights alone keep the console's lighting at the vertices") {
    // The facing quad lit by a game's light one before its center, which lights its pixels there far more than its
    // corners: with the added lights alone (no per-pixel lighting, no shadows) its vertices keep the console's
    // lighting, the same pixels as with no lights added where no lamp reaches, and not those lit at each pixel; under
    // an effect's lamp, brighter. In GX's steps and in floats.
    const std::vector<std::vector<Lamp>> frames = {{}, {{{0.0f, 0.0f, -3.0f}, 0}}};
    LampOptions options{};
    options.lamp_class = SL_DRAW_CLASS_EFFECT;
    options.gx_light = true;
    for (const bool floats : {false, true}) {
        const LampFrames kept = draw_lamps(facing_quad, SL_LIGHTING_ADDED, floats, false, frames, options);
        const LampFrames vertices = draw_lamps(facing_quad, 0, floats, false, {{}}, options);
        const LampFrames pixels = draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL, floats, false, {{}}, options);
        REQUIRE_EQ(kept.pixels.size(), size_t{2});
        REQUIRE_EQ(vertices.pixels.size(), size_t{1});
        REQUIRE_EQ(pixels.pixels.size(), size_t{1});
        CHECK(kept.lights_wanted);
        CHECK(kept.pixels[0] == vertices.pixels[0]);
        CHECK(vertices.pixels[0] != pixels.pixels[0]);
        size_t brighter = 0, darker = 0;
        for (size_t i = 0; i < kept.pixels[1].size(); ++i) {
            brighter += kept.pixels[1][i] > vertices.pixels[0][i] ? 1u : 0u;
            darker += kept.pixels[1][i] < vertices.pixels[0][i] ? 1u : 0u;
        }
        const uint8_t* center = &kept.pixels[1][(size_t{31} * lamp_target + 31) * 4];
        const uint8_t* vertex_center = &vertices.pixels[0][(size_t{31} * lamp_target + 31) * 4];
        const uint8_t* pixel_center = &pixels.pixels[0][(size_t{31} * lamp_target + 31) * 4];
        std::printf(
            "  %s: center lit at the vertices %u, at each pixel %u, with the lamp %u %u %u; %zu bytes brighter\n",
            floats ? "floats" : "GX's steps", vertex_center[0], pixel_center[0], center[0], center[1], center[2],
            brighter);
        CHECK(brighter > 0);
        CHECK_EQ(darker, size_t{0});
    }
}

TEST_CASE("material lowering: a prelit surface under a map's glow and an effect's") {
    // The facing quad prelit, one lamp over its center: by made normals, by made normals of triangles wound clockwise
    // (made pointing away from the eye, turned to face it), and by its own with normals not made. A static lamp of the
    // world's, which its maker may have baked into the quad's colors, adds to them by the share they do not hold; an
    // effect's adds to them in full. In GX's steps and in floats, each pixel within 1 of the numbers worked by hand.
    const std::vector<std::vector<Lamp>> frames = {{{{0.0f, 0.0f, -3.0f}, 0}}};
    for (const int kind : {0, 1, 2})
        for (const bool floats : {false, true})
            for (const bool baked : {true, false}) {
                const bool own = kind == 2, wound_back = kind == 1;
                const uint32_t lighting =
                    SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED | (own ? 0u : uint32_t{SL_LIGHTING_MADE_NORMALS});
                const LampOptions options{true, own, baked ? SL_DRAW_CLASS_WORLD : SL_DRAW_CLASS_EFFECT, wound_back};
                const LampFrames drawn = draw_lamps(facing_quad, lighting, floats, false, frames, options);
                char label[96];
                std::snprintf(label, sizeof label, "%s normals, %s, %s",
                              own          ? "own"
                              : wound_back ? "made clockwise"
                                           : "made",
                              floats ? "floats" : "GX's steps", baked ? "baked" : "an effect's");
                check_prelit(drawn, frames[0], baked, floats, options, label);
            }
}

TEST_CASE("material lowering: a bright prelit surface lit past its channel's clamp") {
    // The facing quad prelit near white, its stage a konst color times its channel's color, one lamp over its center,
    // by made normals: the channel's color clamped at 255 (1 in floats), the stage's scaled by the sum over it, as a
    // texture times the unclamped color would be. Baked and an effect's, in GX's steps and in floats, each pixel within
    // 1 of the numbers worked by hand; under an effect's lamp, brighter than the konst color, where a static lamp of
    // the world's adds to a color this bright half its light, which takes it to near the clamp.
    const std::vector<std::vector<Lamp>> frames = {{{{0.0f, 0.0f, -3.0f}, 0}}};
    for (const bool floats : {false, true})
        for (const bool baked : {true, false}) {
            const uint32_t lighting = SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED | SL_LIGHTING_MADE_NORMALS;
            const LampOptions options{true, false, baked ? SL_DRAW_CLASS_WORLD : SL_DRAW_CLASS_EFFECT, false, 240, 100};
            const LampFrames drawn = draw_lamps(facing_quad, lighting, floats, false, frames, options);
            char label[64];
            std::snprintf(label, sizeof label, "bright, %s, %s", floats ? "floats" : "GX's steps",
                          baked ? "baked" : "an effect's");
            check_prelit(drawn, frames[0], baked, floats, options, label, !baked);
        }
}

TEST_CASE("material lowering: an actor's light lights its owner's draws alone") {
    // A kit's light over the facing quad, in the quad's owner alone, lights it as a light of all draws does, pixel for
    // pixel, in the sink's grid and in one cell; in another owner's alone, not at all, as with no lights.
    const std::vector<std::vector<Lamp>> frames = {{{{0.0f, 0.0f, -3.0f}, 0}}, {}};
    for (const bool one_cell : {false, true}) {
        LampOptions options{};
        options.scene_lights = 1;
        const LampFrames all =
            draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, true, one_cell, frames, options);
        options.scene_lights = 2;
        const LampFrames own =
            draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, true, one_cell, frames, options);
        options.scene_lights = 3;
        const LampFrames other =
            draw_lamps(facing_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, true, one_cell, frames, options);
        REQUIRE_EQ(all.pixels.size(), size_t{2});
        REQUIRE_EQ(own.pixels.size(), size_t{2});
        REQUIRE_EQ(other.pixels.size(), size_t{2});
        CHECK_EQ(all.stats.lights_added, uint64_t{2});
        CHECK_EQ(own.stats.lights_added, uint64_t{2});
        CHECK_EQ(other.stats.lights_added, uint64_t{2});
        CHECK(all.pixels[0] != all.pixels[1]);
        CHECK(own.pixels[0] == all.pixels[0]);
        CHECK(other.pixels[0] == all.pixels[1]);
        CHECK(own.pixels[1] == all.pixels[1]);
        CHECK(other.pixels[1] == all.pixels[1]);
    }
}

TEST_CASE("material lowering: a wall shadows an added light by rays") {
    // A kit's light before the facing quad's left half, 1 left of its center and half a unit off it, and the prelit
    // wall between the halves, with no key light. At SL_SHADOWS_RAYS the wall stops the light's rays to the right
    // half, which is as unlit as with no light, each pixel within 1, while the left half is as lit as at
    // SL_SHADOWS_HIGH, which shadows no added light and lights the right half too; at rays without the wall, both
    // halves are as at high.
#if !SONAR_TEST_RAYS
    // A build without ray queries draws nothing by rays: nothing to check.
#else
    const std::vector<std::vector<Lamp>> frames = {{{{-1.0f, 0.0f, -3.5f}, 1}}, {}};
    LampOptions options{};
    options.scene_lights = 1;
    options.wall = true;
    options.shadows = SL_SHADOWS_RAYS;
    const uint32_t lighting = SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED;
    const LampFrames rays = draw_lamps(facing_quad, lighting, true, false, frames, options);
    options.shadows = SL_SHADOWS_HIGH;
    const LampFrames high = draw_lamps(facing_quad, lighting, true, false, frames, options);
    options.shadows = SL_SHADOWS_RAYS;
    options.wall = false;
    const LampFrames open = draw_lamps(facing_quad, lighting, true, false, frames, options);
    REQUIRE_EQ(rays.pixels.size(), size_t{2});
    REQUIRE_EQ(high.pixels.size(), size_t{2});
    REQUIRE_EQ(open.pixels.size(), size_t{2});
    // The largest difference of a pixel's color between two frames.
    const auto apart = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b, uint32_t px, uint32_t py) {
        const size_t at = (size_t{py} * lamp_target + px) * 4;
        int most = 0;
        for (size_t k = 0; k < 3; ++k)
            most = std::max(most, std::abs(int{a[at + k]} - int{b[at + k]}));
        return most;
    };
    // The quad's pixels 8 to 55 each way; its halves' apart from the two columns about the wall, seen edge on.
    uint32_t shadowed = 0, unshadowed = 0, left_lit = 0, right_lit = 0, wrong = 0;
    for (uint32_t py = 8; py < 56; ++py)
        for (uint32_t px = 8; px < 56; ++px) {
            if (px == 31 || px == 32)
                continue;
            const bool right = px > 32;
            const bool lit_high = apart(high.pixels[0], high.pixels[1], px, py) > 2;
            (right ? right_lit : left_lit) += lit_high ? 1u : 0u;
            const int unlit = apart(rays.pixels[0], rays.pixels[1], px, py);
            const int as_high = apart(rays.pixels[0], high.pixels[0], px, py);
            const int as_open = apart(open.pixels[0], high.pixels[0], px, py);
            const bool fails = (right ? unlit > 1 : as_high > 1) || as_open > 1;
            if (fails && wrong++ < 6)
                std::printf("  pixel (%u, %u): %d from unlit at rays, %d from high, %d from high without the wall\n",
                            px, py, unlit, as_high, as_open);
            if (right && lit_high)
                shadowed += unlit <= 1 ? 1u : 0u;
            if (!right && lit_high)
                unshadowed += as_high <= 1 ? 1u : 0u;
        }
    std::printf("  lit at high: %u left, %u right; at rays %u of the right shadowed, %u of the left lit as at high; "
                "%u wrong\n",
                left_lit, right_lit, shadowed, unshadowed, wrong);
    CHECK(right_lit > 200);
    CHECK(left_lit > 200);
    CHECK_EQ(shadowed, right_lit);
    CHECK_EQ(unshadowed, left_lit);
    CHECK_EQ(wrong, 0u);
    // With no light, the levels draw the same.
    CHECK(rays.pixels[1] == high.pixels[1]);
#endif
}

TEST_CASE("material lowering: clustering the added lights changes no pixel") {
    // Lamps over the floor at every depth, in GX's steps and in floats, the sink's grid of cells against one cell, the
    // same pixel for pixel; with no lamps, the same as lit at each pixel alone.
    Rng rng{0x17E1u};
    std::vector<Lamp> lamps;
    for (uint32_t n = 0; n < 48; ++n)
        lamps.push_back({{rng.range(-6.0f, 6.0f), rng.range(-0.9f, 0.5f), rng.range(-36.0f, -1.0f)}, n % 3});
    const std::vector<std::vector<Lamp>> frames = {lamps, {}};
    for (const bool floats : {false, true}) {
        const LampFrames grid =
            draw_lamps(floor_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, floats, false, frames);
        const LampFrames one = draw_lamps(floor_quad, SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED, floats, true, frames);
        const LampFrames alone = draw_lamps(floor_quad, SL_LIGHTING_PER_PIXEL, floats, false, {{}});
        REQUIRE_EQ(grid.pixels.size(), size_t{2});
        REQUIRE_EQ(one.pixels.size(), size_t{2});
        REQUIRE_EQ(alone.pixels.size(), size_t{1});
        CHECK_EQ(grid.stats.lights_added, uint64_t{lamps.size() * 2});
        CHECK(grid.pixels[0] == one.pixels[0]);
        CHECK(grid.pixels[1] == alone.pixels[0]);
        size_t lit = 0;
        for (size_t i = 0; i < grid.pixels[0].size(); ++i)
            lit += grid.pixels[0][i] != alone.pixels[0][i] ? 1u : 0u;
        std::printf("  %s: %zu bytes lit by the lamps\n", floats ? "floats" : "GX's steps", lit);
        CHECK(lit > 0);
    }
}

// ---- A shadow by numbers --------------------------------------------------------------------------------------------

// A camera at the origin tipped 45° down, its near plane 0.5 and its far 100, a quarter turn across, over a floor lit
// at each pixel by an ambient of 20 and the key light from far away. The floor lies at
// eye depth w under the camera's forward, h = w / √2 below it, and the caster floats over the floor where the forward
// meets it, its size and height a share of w: each picture is the last one larger, its shadow in the cascade w is in.
// A prelit scene's floor is in a material that lights no channel and has no normal: its color is prelit_color, which
// the shadow darkens by the prelit share.
constexpr uint32_t shadow_target = 128;
constexpr float shadow_near = 0.5f, shadow_far = 100.0f;
constexpr double tip = 0.70710678118654752; // the cosine and sine of 45°
constexpr uint8_t key_color = 200;
constexpr uint8_t own_color = 150; // ShadowScene::own's
constexpr uint8_t prelit_color[4] = {201, 151, 90, 255};
// sl_effects_tuning::shadow_prelit's default, 0, takes the key light's share of the light of the lit draws it lights;
// the caster lights no channel, and a prelit floor has no light, so it is a half.
constexpr float prelit_default = 0.5f;

struct ShadowScene {
    sl_shadows level;
    double w;     // the floor's eye depth under the camera's forward
    bool slanted; // the key light 45° from overhead, over +x; or overhead
    bool cutout;  // the caster: the cut-out quad; or the box
    bool key;     // the key light's color key_color; or black, so the floor's frame is its shadow's
    bool second;  // a second light in the floor's draw, near it
    bool prelit;  // the floor prelit, with no light in its draw; or lit
    float share;  // a prelit floor's sl_effects_tuning::shadow_prelit; 0 for the default
    uint8_t slab; // a prelit slab of the world facing down, unseen from above: none, under the caster or over it
    // The key light 45° from overhead behind the box, over -z, and the box lit by it with normals straight up: its
    // face toward the camera is turned from the light, its normals are not. Slanted then means nothing.
    bool turned = false;
    // A rival far light 45° from overhead over -x that no draw takes, its color below the key's in the first frame
    // and a tenth above it after; and the middle frame copies an orthographic view of the main target before its
    // view of the world and is replaced unpresented, so it is drawn only up to the copy. The key stays the first's.
    bool rival = false;
    // The key light over +x rising a tenth, too little to be the key (shadows.hpp, min_key_rise): the sky stands in.
    // Slanted and turned then mean nothing.
    bool low_key = false;
    // The caster of the world, the game's lit: the box lit by the key light, its normals straight up.
    bool world = false;
    // The floor lit not by the key light, which no draw takes, but by a far light of its own 45° from overhead over -x,
    // its color own_color, below the key's; black where the key is: as a game lights each of its characters.
    bool own = false;
    // The cut-out quad's alpha test after GX's early depth: the color's depth is written before the test, and the
    // light's must not be, or the quad casts whole.
    bool early = false;
    // The caster unseen (sl_frame_unseen), as a culling hook keeps a thing outside the view for its shadow alone: it
    // casts, and the view shows what is behind it.
    bool unseen = false;
};
enum : uint8_t { slab_none, slab_under, slab_over };

// The share of its color the shadow takes from a scene's prelit floor.
float prelit_share(const ShadowScene& s) { return s.share != 0.0f ? s.share : prelit_default; }

// A scene's caster in the world: the box between lo and hi, or the quad's square at lo[1] = hi[1] with a square hole
// of half side hole about its center.
struct ShadowCaster {
    double lo[3], hi[3];
    double hole;
};

ShadowCaster shadow_caster(const ShadowScene& s) {
    const double h = s.w * tip;
    const double half = (s.cutout ? 0.15 : 0.08) * s.w, above = (s.cutout ? 0.3 : 0.2) * s.w;
    const double top = s.cutout ? 0.0 : 2.0 * half;
    return {{-half, -h + above, -h - half}, {half, -h + above + top, -h + half}, s.cutout ? half / 2.0 : 0.0};
}

// The caster's sphere as core gathers a casting character's (classes.cpp): about the center of its mesh's range, the
// unit cube's or the unit square's, half the diagonal of a cube of its largest side, 1, times the transform's largest
// scale, span's on the diagonal.
render::FrameCaster caster_sphere(const ShadowCaster& c) {
    render::FrameCaster out{};
    double scale = 0.0;
    for (int k = 0; k < 3; ++k) {
        out.center[k] = static_cast<float>(0.5 * (c.lo[k] + c.hi[k]));
        scale = std::max(scale, c.hi[k] > c.lo[k] ? static_cast<double>(static_cast<float>(c.hi[k] - c.lo[k])) : 1.0);
    }
    out.radius = static_cast<float>(0.5 * std::sqrt(3.0) * scale);
    return out;
}

void shadow_toward(const ShadowScene& s, double (&out)[3]) {
    if (s.low_key) {
        out[0] = std::sqrt(0.99);
        out[1] = 0.1;
        out[2] = 0.0;
        return;
    }
    out[0] = s.slanted && !s.turned ? tip : 0.0;
    out[1] = s.slanted || s.turned ? tip : 1.0;
    out[2] = s.turned ? -tip : 0.0;
}

// The share of its linear light (and encoded sRGB factor) a scene's horizontal prelit floor keeps in deep shadow:
// linear-space Lambertian diffuse share of the key light on the floor's normal (0, 1, 0) times its grazing fade.
double prelit_linear_keep(const ShadowScene& s) {
    double toward[3];
    shadow_toward(s, toward);
    const double cosine = toward[1];
    const double ndl = std::clamp(cosine, 0.0, 1.0);
    const double fade = std::clamp((cosine - 0.03) * 6.5, 0.0, 1.0);
    const double raw = double{prelit_share(s)};
    const double k_lin = std::pow(std::max(raw, 1e-6), 2.2);
    const double a_lin = std::pow(std::max(1.0 - raw, 1e-6), 2.2);
    const double lin_share = k_lin / std::max(k_lin + a_lin + 0.24 * k_lin, 1e-4);
    const double key_term = lin_share * ndl;
    const double dir_share = key_term / std::max((1.0 - lin_share) + key_term, 1e-4);
    return 1.0 - dir_share * fade;
}

double prelit_keep(const ShadowScene& s) {
    const double lin = prelit_linear_keep(s);
    return lin < 1.0 ? std::pow(std::max(lin, 1e-6), 1.0 / 2.2) : 1.0;
}

// The camera: its view tips the world by 45° about x, so its forward is (0, -sin 45°, -cos 45°) in the world.
sl_view_desc shadow_view() {
    sl_view_desc vd{};
    vd.camera.view = sl_mat34_identity();
    vd.camera.view.m[1][1] = static_cast<float>(tip);
    vd.camera.view.m[1][2] = static_cast<float>(-tip);
    vd.camera.view.m[2][1] = static_cast<float>(tip);
    vd.camera.view.m[2][2] = static_cast<float>(tip);
    vd.camera.projection = sl_mat44_identity();
    vd.camera.projection.m[2][2] = -shadow_far / (shadow_far - shadow_near);
    vd.camera.projection.m[2][3] = -shadow_near * shadow_far / (shadow_far - shadow_near);
    vd.camera.projection.m[3][2] = -1.0f;
    vd.camera.projection.m[3][3] = 0.0f;
    vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    vd.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    vd.clear_depth = 1.0f;
    return vd;
}

// The transform that takes the unit cube [0, 1]^3 to lo..hi, the quad's y kept at 0 when lo[1] = hi[1].
sl_mat34 span(const double (&lo)[3], const double (&hi)[3]) {
    sl_mat34 m = sl_mat34_identity();
    for (int k = 0; k < 3; ++k) {
        m.m[k][k] = hi[k] > lo[k] ? static_cast<float>(hi[k] - lo[k]) : 1.0f;
        m.m[k][3] = static_cast<float>(lo[k]);
    }
    return m;
}

struct ShadowFrames {
    std::vector<std::vector<uint8_t>> pixels; // each scene's, RGBA8 rows
    sl_render_stats stats{};
};

// Each scene drawn as three frames in one library, at its level, the last one's pixels kept: in GX's steps (exact) or
// in floats; and with a lamp, a draw that gives light beside the caster, while lights are added and normals made, so
// that a prelit floor is lit at each pixel. The scene of rays, where a scene's shadows trace them, is asked for at the
// start, or else made when they are chosen (rays_chosen).
ShadowFrames draw_shadows(const std::vector<ShadowScene>& scenes, bool exact = true, bool lamp = false,
                          bool rays_chosen = false) {
    ShadowFrames out;
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = shadow_target;
    desc.height = shadow_target;
    desc.pipeline_cache = "";
    for (const ShadowScene& s : scenes)
        if (s.level == SL_SHADOWS_RAYS && !rays_chosen)
            desc.flags = SL_RENDER_RAY_SCENE;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(sl_render_set_exact_materials(exact ? 1 : 0), SL_OK);
    // Before the meshes and textures, so that their normals, shapes and means are taken.
    REQUIRE_EQ(sl_render_set_lighting(lamp ? SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED | SL_LIGHTING_MADE_NORMALS
                                           : SL_LIGHTING_PER_PIXEL),
               SL_OK);

    // The floor, at y = 0 and wider than the view reaches.
    struct SurfaceVertex {
        float position[3];
        float normal[3];
    };
    const sl_vertex_attribute floor_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                    {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
    const SurfaceVertex floor_vertices[4] = {{{-400, 0, 10}, {0, 1, 0}},
                                             {{400, 0, 10}, {0, 1, 0}},
                                             {{400, 0, -400}, {0, 1, 0}},
                                             {{-400, 0, -400}, {0, 1, 0}}};
    const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = sizeof(SurfaceVertex);
    md.attributes = floor_attributes;
    md.attribute_count = 2;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = floor_vertices;
    md.indices = quad_indices;
    const sl_mesh floor = sl_mesh_create(&md);
    REQUIRE(floor.id != 0);
    // The box: the unit cube.
    float cube[8][3];
    for (uint32_t v = 0; v < 8; ++v) {
        cube[v][0] = static_cast<float>((v & 1) ^ ((v >> 1) & 1));
        cube[v][1] = static_cast<float>((v >> 1) & 1);
        cube[v][2] = static_cast<float>((v >> 2) & 1);
    }
    const uint16_t cube_indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                       3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    const sl_vertex_attribute position_only[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    sl_mesh_desc cd = md;
    cd.vertex_count = 8;
    cd.vertex_stride = 12;
    cd.attributes = position_only;
    cd.attribute_count = 1;
    cd.index_count = 36;
    cd.vertices = cube;
    cd.indices = cube_indices;
    const sl_mesh box = sl_mesh_create(&cd);
    REQUIRE(box.id != 0);
    // The turned box (ShadowScene::turned): the unit cube with every normal straight up.
    SurfaceVertex up_cube[8];
    for (uint32_t v = 0; v < 8; ++v)
        up_cube[v] = {{cube[v][0], cube[v][1], cube[v][2]}, {0, 1, 0}};
    sl_mesh_desc ud = cd;
    ud.vertex_stride = sizeof(SurfaceVertex);
    ud.attributes = floor_attributes;
    ud.attribute_count = 2;
    ud.vertices = up_cube;
    const sl_mesh up_box = sl_mesh_create(&ud);
    REQUIRE(up_box.id != 0);
    // The prelit floor: the floor without a normal, as a prelit mesh need have none.
    float plain_vertices[4][3];
    for (uint32_t v = 0; v < 4; ++v)
        for (uint32_t k = 0; k < 3; ++k)
            plain_vertices[v][k] = floor_vertices[v].position[k];
    sl_mesh_desc pd = md;
    pd.vertex_stride = 12;
    pd.attributes = position_only;
    pd.attribute_count = 1;
    pd.vertices = plain_vertices;
    const sl_mesh plain_floor = sl_mesh_create(&pd);
    REQUIRE(plain_floor.id != 0);
    // The slab: the unit square at y = 0 with no normal, wound to face down.
    const float slab_vertices[4][3] = {{0, 0, 0}, {1, 0, 0}, {1, 0, 1}, {0, 0, 1}};
    sl_mesh_desc sd = pd;
    sd.vertices = slab_vertices;
    const sl_mesh slab = sl_mesh_create(&sd);
    REQUIRE(slab.id != 0);
    // The cut-out quad: the unit square at y = 0, its coordinates across it, wound to face up.
    const float cut_vertices[4][5] = {{0, 0, 0, 0, 0}, {0, 0, 1, 0, 1}, {1, 0, 1, 1, 1}, {1, 0, 0, 1, 0}};
    const sl_vertex_attribute cut_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    sl_mesh_desc qd = md;
    qd.vertex_stride = sizeof(cut_vertices[0]);
    qd.attributes = cut_attributes;
    qd.vertices = cut_vertices;
    const sl_mesh cut = sl_mesh_create(&qd);
    REQUIRE(cut.id != 0);
    // Its texture: 4 x 4 texels, the middle 2 x 2 clear, so that the alpha test opens the middle half each way.
    uint8_t cut_texels[4 * 4 * 4];
    for (uint32_t t = 0; t < 16; ++t) {
        const uint32_t x = t % 4, y = t / 4;
        const bool hole = x >= 1 && x <= 2 && y >= 1 && y <= 2;
        cut_texels[t * 4 + 0] = 230;
        cut_texels[t * 4 + 1] = 230;
        cut_texels[t * 4 + 2] = 120;
        cut_texels[t * 4 + 3] = hole ? 0 : 255;
    }
    sl_texture_desc td{};
    td.width = 4;
    td.height = 4;
    td.format = SL_TEXTURE_RGBA8;
    td.data = cut_texels;
    const sl_texture cut_texture = sl_texture_create(&td);
    REQUIRE(cut_texture.id != 0);
    // The lamp's texture, whose glow is the color of its light.
    sl_texture_desc ld{};
    ld.width = 2;
    ld.height = 1;
    ld.format = SL_TEXTURE_RGBA8;
    ld.data = lamp_texels[0];
    const sl_texture lamp_texture = sl_texture_create(&ld);
    REQUIRE(lamp_texture.id != 0);
    // The rival's middle frame's copy.
    sl_texture_desc copy_desc{};
    copy_desc.width = copy_desc.height = shadow_target;
    copy_desc.format = SL_TEXTURE_RGBA8;
    copy_desc.flags = SL_TEXTURE_COPY_TARGET;
    const sl_texture copied = sl_texture_create(&copy_desc);
    REQUIRE(copied.id != 0);

    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    // The floor: channel 0 lit by the draw's lights 0 and 1, by GX's spot attenuation, its alpha unlit.
    stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            3, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    sl_material_desc material{};
    material.cull = SL_CULL_NONE;
    material.combiner = &combiner;
    const sl_material lit = sl_material_create(&material);
    REQUIRE(lit.id != 0);
    // The prelit floor: channel 0 unlit, so the color its draw gives the channel's material.
    combiner.lighting[0] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    const sl_material prelit = sl_material_create(&material);
    REQUIRE(prelit.id != 0);
    // The slab's: the prelit floor's one-sided, its back culled, so the camera above never sees it.
    material.cull = SL_CULL_BACK;
    const sl_material prelit_one_sided = sl_material_create(&material);
    REQUIRE(prelit_one_sided.id != 0);
    material.cull = SL_CULL_NONE;
    // The box: register 0's color, unlit and with no channel. A character's, so it casts, and it receives as a prelit
    // draw does: its sides in the key light's view must stay their color bit for bit.
    stage.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.channel = SL_COLOR_ZERO;
    combiner.channel_count = 0;
    combiner.lighting[0] = {};
    combiner.lighting[2] = {};
    const sl_material unlit = sl_material_create(&material);
    REQUIRE(unlit.id != 0);
    // The quad: its texture, unlit, and kept where its alpha is above 127; one-sided, its back culled, so the light's
    // passes must keep its winding.
    stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.texture = 0;
    stage.texcoord = 0;
    combiner.alpha_test = 1;
    combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    combiner.alpha_ref[0] = 127;
    combiner.alpha_op = SL_AOP_AND;
    material.cull = SL_CULL_BACK;
    const sl_material cutout = sl_material_create(&material);
    REQUIRE(cutout.id != 0);
    combiner.early_depth = 1;
    const sl_material early_cutout = sl_material_create(&material);
    REQUIRE(early_cutout.id != 0);
    combiner.early_depth = 0;
    // The lamp: seen by neither the color nor the depth.
    sl_material_desc lamp_material{};
    lamp_material.cull = SL_CULL_NONE;
    lamp_material.flags = SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_DEPTH_WRITE;
    const sl_material unseen = sl_material_create(&lamp_material);
    REQUIRE(unseen.id != 0);
    sl_combiner_params params{};
    for (uint32_t k = 0; k < 4; ++k) {
        params.ambient[0][k] = 20;
        params.material[0][k] = 255;
    }
    params.registers[1][0] = 255;
    params.registers[1][1] = 100;
    params.registers[1][2] = 60;
    params.registers[1][3] = 255;
    sl_combiner_params floor_params = params;
    for (uint32_t k = 0; k < 4; ++k)
        floor_params.material[0][k] = prelit_color[k];
    sl_texture_binding lamp_binding{};
    lamp_binding.texture = lamp_texture;
    sl_texture_binding cut_binding{};
    cut_binding.texture = cut_texture;
    cut_binding.sampler.wrap_u = cut_binding.sampler.wrap_v = SL_WRAP_CLAMP;
    cut_binding.sampler.min_filter = cut_binding.sampler.mag_filter = SL_FILTER_NEAREST;

    const sl_view_desc vd = shadow_view();
    const size_t frame_bytes = size_t{shadow_target} * shadow_target * 4;
    for (const ShadowScene& s : scenes) {
        REQUIRE_EQ(sl_render_set_shadows(s.level), SL_OK);
        sl_effects_tuning tuning{};
        tuning.shadow_prelit = s.share;
        REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
        const double h = s.w * tip;
        const ShadowCaster c = shadow_caster(s);
        double toward[3];
        shadow_toward(s, toward);
        for (uint32_t pass = 0; pass < 3; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const bool unpresented = s.rival && pass == 1;
            if (unpresented) {
                sl_view_desc flat{};
                flat.camera.view = sl_mat34_identity();
                flat.camera.projection = sl_mat44_identity();
                flat.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
                flat.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
                flat.clear_depth = 1.0f;
                sl_copy_desc copy{};
                copy.view = sl_frame_view(frame, &flat);
                copy.texture = copied;
                copy.format = SL_COPY_RGBA8;
                REQUIRE_EQ(sl_frame_copy(frame, &copy), SL_OK);
            }
            const sl_view view = sl_frame_view(frame, &vd);
            REQUIRE(view.id != 0);
            // Each scene a new place, its first frame a cut, so the last scene's lamp goes at once.
            if (pass == 0)
                REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
            const sl_mat34 floor_at = translation(0.0f, static_cast<float>(-h), 0.0f);
            const sl_xform floor_xf = sl_xform_set(frame, 0xA00u, &floor_at, 0);
            const sl_mat34 caster_at = span(c.lo, c.hi);
            const sl_xform caster_xf = sl_xform_set(frame, 0xA01u, &caster_at, 0);
            // The key light, 100,000 from the camera: a thousand times its far distance.
            const sl_mat34 key_at =
                translation(static_cast<float>(toward[0] * 1e5), static_cast<float>(toward[1] * 1e5),
                            static_cast<float>(toward[2] * 1e5));
            const sl_xform key_xf = sl_xform_set(frame, 0xA02u, &key_at, 0);
            // The second light, a twentieth of w over the middle of the caster's shadow, reaching about 0.15 w.
            const double mid[3] = {(c.lo[0] + c.hi[0]) / 2.0, (c.lo[1] + c.hi[1]) / 2.0, (c.lo[2] + c.hi[2]) / 2.0};
            const double drop = (mid[1] + h) / toward[1];
            const sl_mat34 second_at =
                translation(static_cast<float>(mid[0] - toward[0] * drop), static_cast<float>(-h + 0.05 * s.w),
                            static_cast<float>(mid[2] - toward[2] * drop));
            const sl_xform second_xf = sl_xform_set(frame, 0xA03u, &second_at, 0);
            // The lamp, the unit cube a twentieth of w over the floor, three tenths of w to the caster's right.
            const sl_mat34 lamp_at =
                translation(static_cast<float>(0.3 * s.w), static_cast<float>(-h + 0.05 * s.w), static_cast<float>(-h));
            const sl_xform lamp_xf = sl_xform_set(frame, 0xA04u, &lamp_at, 0);
            // The slab, a whole w across about the caster's middle: a tenth of w over the floor, under the caster, or
            // a tenth of w over the caster's top.
            const double slab_y = s.slab == slab_over ? c.hi[1] + 0.1 * s.w : -h + 0.1 * s.w;
            const double slab_lo[3] = {-0.5 * s.w, slab_y, -h - 0.5 * s.w},
                         slab_hi[3] = {0.5 * s.w, slab_y, -h + 0.5 * s.w};
            const sl_mat34 slab_at = span(slab_lo, slab_hi);
            const sl_xform slab_xf = sl_xform_set(frame, 0xA05u, &slab_at, 0);
            const sl_mat34 rival_at = translation(static_cast<float>(-tip * 1e5), static_cast<float>(tip * 1e5), 0.0f);
            const sl_xform rival_xf = sl_xform_set(frame, 0xA06u, &rival_at, 0);
            REQUIRE(
                (floor_xf.id && caster_xf.id && key_xf.id && second_xf.id && lamp_xf.id && slab_xf.id && rival_xf.id));
            const uint8_t k = s.key ? key_color : 0;
            const sl_light_desc key_desc = {.xform = key_xf,
                                            .color = {k, k, k, 255},
                                            .angle_attenuation = {1, 0, 0},
                                            .distance_attenuation = {1, 0, 0}};
            const float reach = static_cast<float>(0.15 * s.w);
            const sl_light_desc second_desc = {.xform = second_xf,
                                               .color = {40, 90, 160, 255},
                                               .angle_attenuation = {1, 0, 0},
                                               .distance_attenuation = {1, 0, 1.0f / (reach * reach)}};
            const sl_light lights[2] = {sl_frame_light(frame, &key_desc), sl_frame_light(frame, &second_desc)};
            REQUIRE((lights[0].id && lights[1].id));
            if (s.rival) {
                const uint8_t r = pass == 0 ? key_color - 20 : key_color + 20;
                const sl_light_desc rival_desc = {.xform = rival_xf,
                                                  .color = {r, r, r, 255},
                                                  .angle_attenuation = {1, 0, 0},
                                                  .distance_attenuation = {1, 0, 0}};
                REQUIRE(sl_frame_light(frame, &rival_desc).id != 0);
            }

            sl_draw_desc d{};
            d.mesh = s.prelit ? plain_floor : floor;
            d.material = s.prelit ? prelit : lit;
            d.xforms = &floor_xf;
            d.xform_count = 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WORLD;
            d.combiner_params = s.prelit ? &floor_params : &params;
            if (!s.prelit) {
                d.lights = lights;
                d.light_count = s.second ? 2 : 1;
            }
            sl_light own{};
            if (s.own) {
                const uint8_t o = s.key ? own_color : 0;
                const sl_light_desc own_desc = {.xform = rival_xf,
                                                .color = {o, o, o, 255},
                                                .angle_attenuation = {1, 0, 0},
                                                .distance_attenuation = {1, 0, 0}};
                own = sl_frame_light(frame, &own_desc);
                REQUIRE(own.id != 0);
                d.lights = &own;
                d.light_count = 1;
            }
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            sl_draw_desc cdraw{};
            cdraw.mesh = s.cutout ? cut : box;
            cdraw.material = s.cutout ? (s.early ? early_cutout : cutout) : unlit;
            cdraw.xforms = &caster_xf;
            cdraw.xform_count = 1;
            cdraw.color = {1, 1, 1, 1};
            // A character's: of the world, a draw in a material that lights no channel casts nothing.
            cdraw.cls = SL_DRAW_CLASS_CHARACTER;
            cdraw.combiner_params = &params;
            if (s.cutout) {
                cdraw.textures = &cut_binding;
                cdraw.texture_count = 1;
            }
            if (s.turned || s.world) {
                cdraw.mesh = up_box;
                cdraw.material = lit;
                cdraw.lights = lights;
                cdraw.light_count = 1;
            }
            if (s.world)
                cdraw.cls = SL_DRAW_CLASS_WORLD;
            sl_frame_unseen(frame, s.unseen ? 1 : 0);
            REQUIRE_EQ(sl_frame_draw(frame, view, &cdraw), SL_OK);
            sl_frame_unseen(frame, 0);
            if (s.slab != slab_none) {
                sl_draw_desc sdraw{};
                sdraw.mesh = slab;
                sdraw.material = prelit_one_sided;
                sdraw.xforms = &slab_xf;
                sdraw.xform_count = 1;
                sdraw.color = {1, 1, 1, 1};
                sdraw.cls = SL_DRAW_CLASS_WORLD;
                sdraw.combiner_params = &floor_params;
                REQUIRE_EQ(sl_frame_draw(frame, view, &sdraw), SL_OK);
            }
            if (lamp) {
                sl_draw_desc ldraw{};
                ldraw.mesh = box;
                ldraw.material = unseen;
                ldraw.xforms = &lamp_xf;
                ldraw.xform_count = 1;
                ldraw.color = {1, 1, 1, 1};
                ldraw.cls = SL_DRAW_CLASS_WORLD;
                ldraw.flags = SL_DRAW_GIVES_LIGHT;
                ldraw.textures = &lamp_binding;
                ldraw.texture_count = 1;
                REQUIRE_EQ(sl_frame_draw(frame, view, &ldraw), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            if (!unpresented)
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        out.pixels.push_back(std::move(pixels));
    }
    sl_render_get_stats(&out.stats);
    return out;
}

// Whether a ray from o along d meets the caster's solid part grown by e on every side (shrunk where e is below 0):
// the box by slabs; the quad where the ray crosses its plane, inside its square and outside its hole.
bool meets_caster(const ShadowCaster& c, const double (&o)[3], const double (&d)[3], double e) {
    if (c.hole > 0.0) {
        if (std::fabs(d[1]) < 1e-12)
            return false;
        const double t = (c.lo[1] - o[1]) / d[1];
        if (t <= 0.0)
            return false;
        const double cx = (c.lo[0] + c.hi[0]) / 2.0, cz = (c.lo[2] + c.hi[2]) / 2.0, half = (c.hi[0] - c.lo[0]) / 2.0;
        const double dx = std::fabs(o[0] + d[0] * t - cx), dz = std::fabs(o[2] + d[2] * t - cz);
        return dx <= half + e && dz <= half + e && std::max(dx, dz) >= c.hole - e;
    }
    double t0 = 0.0, t1 = 1e30;
    for (int k = 0; k < 3; ++k) {
        const double lo = c.lo[k] - e, hi = c.hi[k] + e;
        if (lo > hi)
            return false;
        if (std::fabs(d[k]) < 1e-12) {
            if (o[k] < lo || o[k] > hi)
                return false;
            continue;
        }
        double a = (lo - o[k]) / d[k], b = (hi - o[k]) / d[k];
        if (a > b)
            std::swap(a, b);
        t0 = std::max(t0, a);
        t1 = std::min(t1, b);
    }
    return t0 <= t1;
}

// Whether the ray crosses the quad's plane inside its hole shrunk by e: the floor lit through it.
bool through_hole(const ShadowCaster& c, const double (&o)[3], const double (&d)[3], double e) {
    if (c.hole <= 0.0 || std::fabs(d[1]) < 1e-12)
        return false;
    const double t = (c.lo[1] - o[1]) / d[1];
    const double cx = (c.lo[0] + c.hi[0]) / 2.0, cz = (c.lo[2] + c.hi[2]) / 2.0;
    return t > 0.0 && std::max(std::fabs(o[0] + d[0] * t - cx), std::fabs(o[2] + d[2] * t - cz)) <= c.hole - e;
}

struct ShadowCheck {
    uint32_t deep = 0, lit = 0, edge = 0, hole = 0, off = 0;
    uint32_t deep_cascades = 0; // a bit for each cascade a deep pixel's depth is in
    int brightest_deep = 0;     // the brightest red, green or blue of a deep pixel
};

// A scene's pixels against its frame without shadows (lit) and its frame with the key light black (dark), the
// pixels classed by hand. Through each pixel's center, a ray from the camera: where it surely meets the caster, or
// meets the floor, which the caster surely leaves in the key light's view, the pixel is lit's, bit for bit; where the
// caster surely stands between the floor and the key light, a deep pixel, dark's, bit for bit, and without the second
// light, dark's is the ambient's by hand within 1; between, each channel from dark's to lit's within 1. Surely: by a
// margin of 6 texels of the pixel's cascade (and of the next, over its last tenth) about the caster from the light,
// and of 2 pixels from the camera. At SL_SHADOWS_RAYS, which has no cascades, the margin is the rays' spread to the
// caster's far side and twice their lift off the floor. A prelit scene has no dark frame: a pixel's dark is its lit
// color less the prelit share, rounded to the nearest and a half to the even, its alpha kept, and a deep pixel is
// within slack of it.
ShadowCheck check_shadow(const ShadowScene& s, const std::vector<uint8_t>& got, const std::vector<uint8_t>& lit,
                         const std::vector<uint8_t>& dark, int slack = 0) {
    ShadowCheck out;
    const sl_view_desc vd = shadow_view();
    double toward[3];
    shadow_toward(s, toward);
    const bool rays = s.level == SL_SHADOWS_RAYS;
    render::CascadeFit fit;
    if (rays) {
        fit.count = 1;
        fit.splits[0] = shadow_near;
        fit.splits[1] = shadow_far;
    } else {
        REQUIRE(render::fit_cascades(vd.camera.view, vd.camera.projection, toward, render::shadow_cascades(s.level),
                                     render::shadow_map_size(s.level), true, 0.0, fit));
    }
    const ShadowCaster c = shadow_caster(s);
    // The first cascade fitted to the caster would end past the mean split's first, so the mean split holds; the
    // filter's radius is a share of the caster's at the level's maps, and a point moves along its normal by as much.
    const render::FrameCaster sphere = caster_sphere(c);
    const render::FirstSplit first = render::first_split(vd.camera.view, vd.camera.projection, &sphere, 1, {});
    if (!rays)
        CHECK(first.split >= fit.splits[1]);
    const double penumbra = render::shadow_penumbra(first.radius, false, rays ? 0u : render::shadow_map_size(s.level));
    const double lift_least = first.radius * render::ray_lift_radius;
    const double h = s.w * tip, eye_margin = s.w / 32.0;
    const int by_hand = (255 * (20 + (20 >> 7))) >> 8;
    for (uint32_t py = 0; py < shadow_target; ++py)
        for (uint32_t px = 0; px < shadow_target; ++px) {
            const double xe = (px + 0.5) * 2.0 / shadow_target - 1.0, ye = 1.0 - (py + 0.5) * 2.0 / shadow_target;
            // The eye's (xe, ye, -1) in the world, and its depth w at a distance t along it is t.
            const double ray[3] = {xe, tip * ye - tip, -tip * ye - tip};
            const double camera[3] = {0.0, 0.0, 0.0};
            enum { same, deep, between } kind = same;
            bool hole = false;
            uint32_t cascade = 0;
            if (meets_caster(c, camera, ray, eye_margin)) {
                kind = meets_caster(c, camera, ray, -eye_margin) ? same : between;
            } else if (ray[1] < 0.0 && -h / ray[1] < shadow_far) {
                const double t = -h / ray[1];
                const double at[3] = {ray[0] * t, -h, ray[2] * t};
                while (cascade + 1 < fit.count && t > fit.splits[cascade + 1])
                    ++cascade;
                const double from = fit.splits[cascade + 1] - 0.1 * (fit.splits[cascade + 1] - fit.splits[cascade]);
                const bool blends = !rays && t > from;
                double margin = 0.0;
                if (rays) {
                    const double reach = (c.hi[1] + h) / toward[1];
                    margin = 1.25 * render::ray_spread_key * reach +
                             2.0 * std::max(t * render::ray_lift_depth, lift_least) + 1e-3 * s.w;
                } else {
                    margin = 6.0 * fit.cascades[cascade].texel + 2.0 * penumbra;
                }
                if (blends && cascade + 1 < fit.count)
                    margin = std::max(margin, 6.0 * fit.cascades[cascade + 1].texel + 2.0 * penumbra);
                if (meets_caster(c, at, toward, -margin) && (rays || !(blends && cascade + 1 == fit.count)))
                    kind = deep;
                else if (meets_caster(c, at, toward, margin))
                    kind = between;
                hole = kind == same && through_hole(c, at, toward, margin);
            }
            const size_t at = (size_t{py} * shadow_target + px) * 4;
            bool ok = true;
            for (size_t k = 0; k < 4; ++k) {
                const int g = got[at + k], l = lit[at + k];
                const int d = !s.prelit ? int{dark[at + k]}
                              : k < 3   ? static_cast<int>(std::nearbyint(l * prelit_keep(s)))
                                        : l;
                if (kind == same)
                    ok = ok && g == l;
                else if (kind == deep)
                    ok = ok && std::abs(g - d) <= slack &&
                         (s.prelit || s.second || std::abs(d - (k < 3 ? by_hand : 255)) <= 1);
                else {
                    const int bound = std::max(1, slack);
                    ok = ok && g >= std::min(l, d) - bound && g <= std::max(l, d) + bound;
                }
            }
            if (kind == deep) {
                ++out.deep;
                out.deep_cascades |= 1u << cascade;
                for (size_t k = 0; k < 3; ++k)
                    out.brightest_deep = std::max(out.brightest_deep, int{got[at + k]});
            }
            out.lit += kind == same ? 1u : 0u;
            out.edge += kind == between ? 1u : 0u;
            out.hole += hole ? 1u : 0u;
            if (!ok && out.off++ < 4)
                std::printf("  pixel (%u, %u), %s: %u %u %u %u; lit %u %u %u %u; dark %u %u %u %u\n", px, py,
                            kind == same   ? "lit"
                            : kind == deep ? "deep"
                                           : "between",
                            got[at], got[at + 1], got[at + 2], got[at + 3], lit[at], lit[at + 1], lit[at + 2],
                            lit[at + 3], dark[at], dark[at + 1], dark[at + 2], dark[at + 3]);
        }
    return out;
}

// A floor depth w whose shadow is in a level's cascade: seven tenths of the way across the cascade's own part, past
// the last one's blend and not near the next.
double cascade_w(sl_shadows level, uint32_t cascade) {
    render::CascadeFit fit;
    const double up[3] = {0.0, 1.0, 0.0};
    const sl_view_desc vd = shadow_view();
    REQUIRE(render::fit_cascades(vd.camera.view, vd.camera.projection, up, render::shadow_cascades(level),
                                 render::shadow_map_size(level), true, 0.0, fit));
    REQUIRE(cascade < fit.count);
    const double from = cascade == 0 ? double{shadow_near} : fit.splits[cascade];
    const double to = fit.splits[cascade + 1] - 0.1 * (fit.splits[cascade + 1] - fit.splits[cascade]);
    return from + 0.7 * (to - from);
}

TEST_CASE("material lowering: a shadow by numbers") {
    // The box over the floor in each cascade at each level, the key light overhead and slanted 45°; the cut-out quad,
    // also after GX's early depth; and the box with a second light. Each scene drawn with shadows, without, and
    // without with the key light black.
    struct Case {
        ShadowScene scene;
        uint32_t cascade; // the cascade its shadow is in
    };
    std::vector<Case> cases;
    for (const bool slanted : {false, true})
        for (const sl_shadows level : {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH})
            for (uint32_t c = 0; c < render::shadow_cascades(level); ++c)
                cases.push_back({{level, cascade_w(level, c), slanted, false, true, false, false, 0.0f, slab_none}, c});
    {
        const double w = cascade_w(SL_SHADOWS_MEDIUM, 1);
        cases.push_back({{SL_SHADOWS_MEDIUM, w, true, true, true, false, false, 0.0f, slab_none}, 1});
        cases.push_back({{SL_SHADOWS_MEDIUM, w, true, false, true, true, false, 0.0f, slab_none}, 1});
    }
    for (const sl_shadows level : {SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH}) {
        ShadowScene early{level, cascade_w(level, 1), true, true, true, false, false, 0.0f, slab_none};
        early.early = true;
        cases.push_back({early, 1});
    }
    std::vector<ShadowScene> scenes;
    for (const Case& c : cases) {
        ShadowScene off = c.scene;
        off.level = SL_SHADOWS_OFF;
        ShadowScene black = off;
        black.key = false;
        scenes.insert(scenes.end(), {c.scene, off, black});
    }
    const ShadowFrames frames = draw_shadows(scenes);
    REQUIRE_EQ(frames.pixels.size(), scenes.size());
    std::printf("  %llu presents with shadows, %llu without a key, %llu caster batches, %llu not made\n",
                static_cast<unsigned long long>(frames.stats.shadow_presents),
                static_cast<unsigned long long>(frames.stats.shadow_keyless),
                static_cast<unsigned long long>(frames.stats.shadow_casters),
                static_cast<unsigned long long>(frames.stats.shadow_casters_unmade));
    CHECK_EQ(frames.stats.shadow_presents, uint64_t{cases.size() * 3});
    CHECK_EQ(frames.stats.shadow_keyless, uint64_t{0});
    CHECK(frames.stats.shadow_casters > 0);
    for (size_t i = 0; i < cases.size(); ++i) {
        const ShadowScene& s = cases[i].scene;
        const ShadowCheck r = check_shadow(s, frames.pixels[i * 3], frames.pixels[i * 3 + 1], frames.pixels[i * 3 + 2]);
        std::printf("  %s, level %u, cascade %u, w %.2f%s: %u deep (cascades %#x, brightest %d), %u lit, %u between, "
                    "%u through the hole, %u off\n",
                    s.slanted ? "slanted" : "overhead", unsigned{s.level}, cases[i].cascade, s.w,
                    s.early    ? ", cut out after early depth"
                    : s.cutout ? ", cut out"
                    : s.second ? ", a second light"
                               : "",
                    r.deep, r.deep_cascades, r.brightest_deep, r.lit, r.edge, r.hole, r.off);
        CHECK_EQ(r.off, 0u);
        CHECK(r.deep >= 8);
        CHECK_EQ(r.deep_cascades, 1u << cases[i].cascade);
        if (s.cutout)
            CHECK(r.hole >= 4);
        // The second light reaches into the shadow; without it, the shadow is the ambient's.
        if (s.second)
            CHECK(r.brightest_deep > 20);
        else
            CHECK(r.brightest_deep <= 20);
        // Its frame without shadows differs from it: the shadow is drawn.
        CHECK(frames.pixels[i * 3] != frames.pixels[i * 3 + 1]);
    }
}

TEST_CASE("material lowering: a shadow by rays by numbers") {
    // The box over the floor near and far, the key light overhead and slanted 45°, the cut-out quad, whose hole the
    // rays pass by its texture's alpha, and the box with a second light, at SL_SHADOWS_RAYS; each drawn with shadows,
    // without, and without with the key light black, and checked as the maps' shadows are. Then the prelit floor under
    // the box overhead and slanted and under the cut-out quad, checked as the maps' are in GX's steps: a deep pixel
    // its color less the share bit for bit. Then drawn again with no scene of rays asked for at the start: made when
    // rays are chosen, from the meshes and textures made before, the cut-out quad's alpha among them, dropped when they
    // are not and made again, each frame is the same.
#if !SONAR_TEST_RAYS
    // A build without ray queries draws nothing by rays: nothing to check.
#else
    std::vector<ShadowScene> cases;
    for (const bool slanted : {false, true})
        for (const double w : {cascade_w(SL_SHADOWS_HIGH, 0), cascade_w(SL_SHADOWS_HIGH, 2)})
            cases.push_back({SL_SHADOWS_RAYS, w, slanted, false, true, false, false, 0.0f, slab_none});
    const double mid_w = cascade_w(SL_SHADOWS_MEDIUM, 1);
    cases.push_back({SL_SHADOWS_RAYS, mid_w, true, true, true, false, false, 0.0f, slab_none});
    cases.push_back({SL_SHADOWS_RAYS, mid_w, true, false, true, true, false, 0.0f, slab_none});
    for (const bool slanted : {false, true})
        cases.push_back({SL_SHADOWS_RAYS, mid_w, slanted, false, true, false, true, 0.0f, slab_none});
    cases.push_back({SL_SHADOWS_RAYS, mid_w, true, true, true, false, true, 0.0f, slab_none});
    std::vector<ShadowScene> scenes;
    for (const ShadowScene& c : cases) {
        ShadowScene off = c;
        off.level = SL_SHADOWS_OFF;
        ShadowScene black = off;
        black.key = false;
        scenes.insert(scenes.end(), {c, off, black});
    }
    const ShadowFrames frames = draw_shadows(scenes);
    REQUIRE_EQ(frames.pixels.size(), scenes.size());
    // Shadows by rays draw no maps.
    CHECK_EQ(frames.stats.shadow_casters, uint64_t{0});
    for (size_t i = 0; i < cases.size(); ++i) {
        const ShadowScene& s = cases[i];
        // A prelit scene's dark is made from its frame without shadows.
        const ShadowCheck r =
            check_shadow(s, frames.pixels[i * 3], frames.pixels[i * 3 + 1], frames.pixels[i * 3 + (s.prelit ? 1 : 2)]);
        std::printf("  rays, %s, w %.2f%s%s: %u deep (brightest %d), %u lit, %u between, %u through the hole, "
                    "%u off\n",
                    s.slanted ? "slanted" : "overhead", s.w, s.prelit ? ", prelit" : "",
                    s.cutout   ? ", cut out"
                    : s.second ? ", a second light"
                               : "",
                    r.deep, r.brightest_deep, r.lit, r.edge, r.hole, r.off);
        CHECK_EQ(r.off, 0u);
        CHECK(r.deep >= 8);
        if (s.cutout)
            CHECK(r.hole >= 4);
        if (s.prelit)
            CHECK_EQ(r.brightest_deep, static_cast<int>(std::nearbyint(prelit_color[0] * prelit_keep(s))));
        else if (s.second)
            CHECK(r.brightest_deep > 20);
        else
            CHECK(r.brightest_deep <= 20);
        CHECK(frames.pixels[i * 3] != frames.pixels[i * 3 + 1]);
    }
    const ShadowFrames chosen = draw_shadows(scenes, true, false, true);
    REQUIRE_EQ(chosen.pixels.size(), scenes.size());
    for (size_t i = 0; i < scenes.size(); ++i)
        CHECK(chosen.pixels[i] == frames.pixels[i]);
#endif
}

TEST_CASE("material lowering: a prelit floor's shadow by numbers") {
    // The floor prelit, in a material that lights no channel and without a normal, under the box in a cascade of each
    // level, the key light overhead and slanted 45°; under the cut-out quad; and with a quarter and the whole of its
    // color taken. Each scene drawn with shadows and without. In GX's steps a deep pixel is its color less the share
    // bit for bit, in floats within 1; and in GX's steps beside a lamp, where the floor is lit at each pixel and its
    // eye position is its lighting's.
    struct Case {
        ShadowScene scene;
        uint32_t cascade;
    };
    std::vector<Case> cases;
    for (const bool slanted : {false, true}) {
        cases.push_back(
            {{SL_SHADOWS_LOW, cascade_w(SL_SHADOWS_LOW, 0), slanted, false, true, false, true, 0.0f, slab_none}, 0});
        cases.push_back(
            {{SL_SHADOWS_MEDIUM, cascade_w(SL_SHADOWS_MEDIUM, 1), slanted, false, true, false, true, 0.0f, slab_none},
             1});
        cases.push_back(
            {{SL_SHADOWS_HIGH, cascade_w(SL_SHADOWS_HIGH, 3), slanted, false, true, false, true, 0.0f, slab_none}, 3});
    }
    {
        const double w = cascade_w(SL_SHADOWS_MEDIUM, 1);
        cases.push_back({{SL_SHADOWS_MEDIUM, w, true, true, true, false, true, 0.0f, slab_none}, 1});
        cases.push_back({{SL_SHADOWS_MEDIUM, w, false, false, true, false, true, 0.25f, slab_none}, 1});
        cases.push_back({{SL_SHADOWS_MEDIUM, w, true, false, true, false, true, 1.0f, slab_none}, 1});
    }
    std::vector<ShadowScene> scenes;
    for (const Case& c : cases) {
        ShadowScene off = c.scene;
        off.level = SL_SHADOWS_OFF;
        scenes.insert(scenes.end(), {c.scene, off});
    }
    struct Run {
        const char* name;
        bool exact, lamp;
        int slack;
    };
    std::vector<uint8_t> unlamped; // the first scene's frame without shadows, in GX's steps with no lamp
    // With made normals and added lights on (lamp), the directional key light adds a specular + grazing Fresnel rim
    // highlight to the unshadowed floor that deep shadow removes completely (not scaled by 1 - share), and the bright
    // local lamp fills into the shadow in linear light, up to 8 sRGB levels.
    for (const Run& run : {Run{"GX's steps", true, false, 0}, Run{"floats", false, false, 1},
                           Run{"GX's steps, lit at each pixel beside a lamp", true, true, 8}}) {
        const ShadowFrames frames = draw_shadows(scenes, run.exact, run.lamp);
        REQUIRE_EQ(frames.pixels.size(), scenes.size());
        std::printf("  %s: %llu presents with shadows, %llu without a key, %llu caster batches, %llu lights added\n",
                    run.name, static_cast<unsigned long long>(frames.stats.shadow_presents),
                    static_cast<unsigned long long>(frames.stats.shadow_keyless),
                    static_cast<unsigned long long>(frames.stats.shadow_casters),
                    static_cast<unsigned long long>(frames.stats.lights_added));
        CHECK_EQ(frames.stats.shadow_presents, uint64_t{cases.size() * 3});
        CHECK_EQ(frames.stats.shadow_keyless, uint64_t{0});
        CHECK(frames.stats.shadow_casters > 0);
        CHECK_EQ(frames.stats.lights_added > 0, run.lamp);
        if (run.lamp) {
            // The lamp lights the floor: it is lit at each pixel.
            REQUIRE(!unlamped.empty());
            CHECK(frames.pixels[1] != unlamped);
        } else if (run.exact) {
            unlamped = frames.pixels[1];
        }
        for (size_t i = 0; i < cases.size(); ++i) {
            const ShadowScene& s = cases[i].scene;
            const ShadowCheck r =
                check_shadow(s, frames.pixels[i * 2], frames.pixels[i * 2 + 1], frames.pixels[i * 2 + 1], run.slack);
            std::printf("  %s, level %u, cascade %u, w %.2f, share %.2f%s: %u deep (cascades %#x, brightest %d), "
                        "%u lit, %u between, %u through the hole, %u off\n",
                        s.slanted ? "slanted" : "overhead", unsigned{s.level}, cases[i].cascade, s.w,
                        double{prelit_share(s)}, s.cutout ? ", cut out" : "", r.deep, r.deep_cascades, r.brightest_deep,
                        r.lit, r.edge, r.hole, r.off);
            CHECK_EQ(r.off, 0u);
            CHECK(r.deep >= 8);
            CHECK_EQ(r.deep_cascades, 1u << cases[i].cascade);
            if (s.cutout)
                CHECK(r.hole >= 4);
            // The floor's red, its brightest, scaled by its linear-light Lambertian keep; the lamp adds in linear
            // light.
            const int red = static_cast<int>(std::nearbyint(prelit_color[0] * prelit_keep(s)));
            if (run.lamp)
                CHECK(r.brightest_deep >= red);
            else
                CHECK(std::abs(r.brightest_deep - red) <= run.slack);
            CHECK(frames.pixels[i * 2] != frames.pixels[i * 2 + 1]);
        }
    }
}

TEST_CASE("material lowering: a prelit slab between the caster and the floor keeps the caster's shadow off it") {
    // The box over the lit floor and over the prelit floor in the first and the last cascade of each level and at
    // SL_SHADOWS_RAYS, overhead and slanted, with a prelit slab of the world, unseen from above, a whole w across:
    // under the caster, the slab keeps the key light from the floor already, so the caster's shadow is not drawn past
    // it and the floor is as it is without shadows; over the caster, the slab encloses the character indoors, so the
    // character still casts a softer indoor shadow rather than full open-sunlight darkness.
    struct Case {
        ShadowScene scene;
        uint32_t cascade;
    };
    std::vector<Case> cases;
    for (const bool prelit : {false, true})
        for (const bool slanted : {false, true})
            for (const sl_shadows level : {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH})
                for (const uint32_t c : {0u, render::shadow_cascades(level) - 1})
                    cases.push_back(
                        {{level, cascade_w(level, c), slanted, false, true, false, prelit, 0.0f, slab_none}, c});
    for (const bool prelit : {false, true})
        for (const bool slanted : {false, true})
            cases.push_back({{SL_SHADOWS_RAYS, cascade_w(SL_SHADOWS_MEDIUM, 1), slanted, false, true, false, prelit,
                              0.0f, slab_none},
                             0});
    // Each case under, over, with none, and without shadows.
    std::vector<ShadowScene> scenes;
    for (const Case& c : cases) {
        ShadowScene under = c.scene, over = c.scene, off = c.scene;
        under.slab = slab_under;
        over.slab = slab_over;
        off.level = SL_SHADOWS_OFF;
        scenes.insert(scenes.end(), {under, over, c.scene, off});
    }
    const ShadowFrames frames = draw_shadows(scenes);
    REQUIRE_EQ(frames.pixels.size(), scenes.size());
    const auto differing = [](const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
        uint32_t n = 0;
        for (size_t i = 0; i + 3 < a.size(); i += 4)
            n += std::memcmp(&a[i], &b[i], 4) != 0 ? 1u : 0u;
        return n;
    };
    for (size_t i = 0; i < cases.size(); ++i) {
        const ShadowScene& s = cases[i].scene;
        const std::vector<uint8_t>&under = frames.pixels[i * 4], &over = frames.pixels[i * 4 + 1],
              &none = frames.pixels[i * 4 + 2], &off = frames.pixels[i * 4 + 3];
        const uint32_t shadowed = differing(none, off), left = differing(under, off),
                       shadowed_over = differing(over, off);
        uint64_t none_sum = 0, over_sum = 0, off_sum = 0;
        for (size_t p = 0; p + 3 < none.size(); p += 4) {
            if (std::memcmp(&none[p], &off[p], 4) == 0)
                continue;
            none_sum += uint64_t{none[p]} + none[p + 1] + none[p + 2];
            over_sum += uint64_t{over[p]} + over[p + 1] + over[p + 2];
            off_sum += uint64_t{off[p]} + off[p + 1] + off[p + 2];
        }
        std::printf("  %s, %s, level %u, cascade %u, w %.2f: %u pixels shadowed, %u left under the slab, %u shadowed "
                    "under roof (luma %llu -> %llu / %llu)\n",
                    s.prelit ? "prelit" : "lit", s.slanted ? "slanted" : "overhead", unsigned{s.level},
                    cases[i].cascade, s.w, shadowed, left, shadowed_over, static_cast<unsigned long long>(none_sum),
                    static_cast<unsigned long long>(over_sum), static_cast<unsigned long long>(off_sum));
        CHECK(shadowed >= 64);
        CHECK_EQ(left, 0u);
        CHECK(shadowed_over >= 64);
        CHECK(over_sum > none_sum);
        CHECK(over_sum < off_sum);
    }
}

TEST_CASE("material lowering: a lit face turned from the key light takes no shadow where its normals face it") {
    // The turned box (ShadowScene::turned) over the lit floor in the first and the last cascade of each level: the
    // light behind it, its face toward the camera in its own shadow as the maps see it, but lit by normals that face
    // the light, as a game's may be. That face and its top are as they are without shadows, bit for bit, and its
    // shadow on the floor toward the camera is the key light's lack, as check_shadow classes each pixel.
    struct Case {
        ShadowScene scene;
        uint32_t cascade;
    };
    std::vector<Case> cases;
    for (const sl_shadows level : {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH})
        for (const uint32_t c : {0u, render::shadow_cascades(level) - 1})
            cases.push_back({{level, cascade_w(level, c), false, false, true, false, false, 0.0f, slab_none, true}, c});
    std::vector<ShadowScene> scenes;
    for (const Case& c : cases) {
        ShadowScene off = c.scene;
        off.level = SL_SHADOWS_OFF;
        ShadowScene black = off;
        black.key = false;
        scenes.insert(scenes.end(), {c.scene, off, black});
    }
    const ShadowFrames frames = draw_shadows(scenes);
    REQUIRE_EQ(frames.pixels.size(), scenes.size());
    for (size_t i = 0; i < cases.size(); ++i) {
        const ShadowScene& s = cases[i].scene;
        const ShadowCheck r = check_shadow(s, frames.pixels[i * 3], frames.pixels[i * 3 + 1], frames.pixels[i * 3 + 2]);
        // The box's pixels, surely its by 2 pixels from the camera, and those its face toward the camera shows.
        const ShadowCaster c = shadow_caster(s);
        const double margin = s.w / 32.0;
        uint32_t box = 0, front = 0;
        for (uint32_t py = 0; py < shadow_target; ++py)
            for (uint32_t px = 0; px < shadow_target; ++px) {
                const double xe = (px + 0.5) * 2.0 / shadow_target - 1.0, ye = 1.0 - (py + 0.5) * 2.0 / shadow_target;
                const double ray[3] = {xe, tip * ye - tip, -tip * ye - tip};
                const double camera[3] = {0.0, 0.0, 0.0};
                if (!meets_caster(c, camera, ray, -margin))
                    continue;
                ++box;
                // Below the top's near edge as the camera sees it: the face toward it.
                front += ray[1] * (c.hi[2] - margin) < ray[2] * (c.hi[1] - margin) ? 1u : 0u;
            }
        std::printf("  level %u, cascade %u, w %.2f: %u box pixels, %u of its face toward the camera; %u deep, "
                    "%u lit, %u between, %u off\n",
                    unsigned{s.level}, cases[i].cascade, s.w, box, front, r.deep, r.lit, r.edge, r.off);
        CHECK_EQ(r.off, 0u);
        CHECK(r.deep >= 8);
        CHECK(front >= 16);
    }
}

TEST_CASE("material lowering: under the sky's stand-in only characters cast") {
    // The key light too low (ShadowScene::low_key), so the sky stands in straight down, over the box of the world, lit
    // by it, at each level: no caster batch is drawn and the frame is as it is without shadows, bit for bit. The world
    // around a scene lit from its side or below encloses it, and its shade is the game's; its maps' shadow of that
    // world, straight down, is a dark shape over it that slides as the cascades follow the camera. The box of a
    // character keeps its shadow under the stand-in, and the box of the world casts under a key light that rises.
    struct Run {
        const char* name;
        bool low_key, world;
        bool casts; // caster batches drawn and the frame unlike the one without shadows
    };
    const Run runs[] = {{"the world under the sky", true, true, false},
                        {"a character under the sky", true, false, true},
                        {"the world under a key light", false, true, true}};
    for (const Run& run : runs) {
        std::vector<ShadowScene> scenes;
        for (const sl_shadows level : {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH}) {
            ShadowScene s{level, cascade_w(level, 0), true, false, true, false, false, 0.0f, slab_none};
            s.low_key = run.low_key;
            s.world = run.world;
            ShadowScene off = s;
            off.level = SL_SHADOWS_OFF;
            scenes.insert(scenes.end(), {s, off});
        }
        const ShadowFrames frames = draw_shadows(scenes);
        REQUIRE_EQ(frames.pixels.size(), scenes.size());
        uint32_t unlike = 0;
        for (size_t i = 0; i < scenes.size(); i += 2)
            unlike += frames.pixels[i] != frames.pixels[i + 1] ? 1u : 0u;
        std::printf("  %s: %llu presents with shadows, %llu without a key, %llu caster batches, %u of 3 frames unlike "
                    "those without shadows\n",
                    run.name, static_cast<unsigned long long>(frames.stats.shadow_presents),
                    static_cast<unsigned long long>(frames.stats.shadow_keyless),
                    static_cast<unsigned long long>(frames.stats.shadow_casters), unlike);
        CHECK_EQ(frames.stats.shadow_presents, uint64_t{9});
        CHECK_EQ(frames.stats.shadow_keyless, uint64_t{0});
        if (run.casts) {
            CHECK(frames.stats.shadow_casters > 0);
            CHECK_EQ(unlike, 3u);
        } else {
            CHECK_EQ(frames.stats.shadow_casters, uint64_t{0});
            CHECK_EQ(unlike, 0u);
        }
    }
}

TEST_CASE("material lowering: a draw lit by a far light of its own takes the key light's shadow") {
    // The box over the floor lit by a far light of its own (ShadowScene::own), the key light overhead, in the first and
    // the last cascade of each level. The light stands in for the key on a draw none of whose lights is the key, by the
    // share the key would give, the cosine of the floor's normal to it: all of it, overhead. So the shadow takes the
    // floor's light where the maps shadow the key's, as check_shadow classes each pixel, and the floor is as it is
    // without shadows elsewhere, bit for bit.
    struct Case {
        ShadowScene scene;
        uint32_t cascade;
    };
    std::vector<Case> cases;
    for (const sl_shadows level : {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH})
        for (const uint32_t c : {0u, render::shadow_cascades(level) - 1}) {
            ShadowScene s{level, cascade_w(level, c), false, false, true, false, false, 0.0f, slab_none};
            s.own = true;
            cases.push_back({s, c});
        }
    std::vector<ShadowScene> scenes;
    for (const Case& c : cases) {
        ShadowScene off = c.scene;
        off.level = SL_SHADOWS_OFF;
        ShadowScene black = off;
        black.key = false;
        scenes.insert(scenes.end(), {c.scene, off, black});
    }
    const ShadowFrames frames = draw_shadows(scenes);
    REQUIRE_EQ(frames.pixels.size(), scenes.size());
    CHECK_EQ(frames.stats.shadow_keyless, uint64_t{0});
    for (size_t i = 0; i < cases.size(); ++i) {
        const ShadowScene& s = cases[i].scene;
        const ShadowCheck r = check_shadow(s, frames.pixels[i * 3], frames.pixels[i * 3 + 1], frames.pixels[i * 3 + 2]);
        std::printf(
            "  level %u, cascade %u, w %.2f: %u deep (cascades %#x, brightest %d), %u lit, %u between, %u off\n",
            unsigned{s.level}, cases[i].cascade, s.w, r.deep, r.deep_cascades, r.brightest_deep, r.lit, r.edge, r.off);
        CHECK_EQ(r.off, 0u);
        CHECK(r.deep >= 8);
        CHECK_EQ(r.deep_cascades, 1u << cases[i].cascade);
        CHECK(r.brightest_deep <= 20);
    }
}

TEST_CASE("material lowering: an unseen caster casts its shadow and the view shows what is behind it") {
    // The box over the lit floor, the key light slanted over +x, at medium in its second cascade: seen and unseen, each
    // with shadows and without. Unseen, the box is not drawn: without shadows the frame is the floor alone; with them,
    // the floor keeps the seen box's shadow wherever the seen box hides nothing, and where it hid the floor, the floor
    // shows, in its shadow or not, never brighter than the floor alone.
    ShadowScene seen{SL_SHADOWS_MEDIUM, cascade_w(SL_SHADOWS_MEDIUM, 1), true, false, true, false, false, 0.0f,
                     slab_none};
    ShadowScene unseen = seen;
    unseen.unseen = true;
    ShadowScene seen_off = seen, unseen_off = unseen;
    seen_off.level = unseen_off.level = SL_SHADOWS_OFF;
    const ShadowFrames frames = draw_shadows({seen, unseen, seen_off, unseen_off});
    REQUIRE_EQ(frames.pixels.size(), size_t{4});
    const std::vector<uint8_t>&a = frames.pixels[0], &b = frames.pixels[1], &c = frames.pixels[2],
          &d = frames.pixels[3];
    uint32_t box = 0, shadow = 0, revealed = 0, off = 0;
    for (size_t p = 0; p < a.size(); p += 4) {
        // Where the seen box differs from the floor alone without shadows, the box is drawn.
        const bool on_box = std::memcmp(&c[p], &d[p], 4) != 0;
        bool ok = true;
        if (on_box) {
            ++box;
            for (size_t k = 0; k < 3; ++k)
                ok = ok && b[p + k] <= d[p + k];
            revealed += std::memcmp(&b[p], &d[p], 4) != 0 ? 1u : 0u;
        } else {
            ok = std::memcmp(&b[p], &a[p], 4) == 0;
            shadow += std::memcmp(&a[p], &c[p], 4) != 0 ? 1u : 0u;
        }
        if (!ok && off++ < 4)
            std::printf("  pixel %zu%s: unseen %u %u %u %u; seen %u %u %u %u; floor %u %u %u %u\n", p / 4,
                        on_box ? " on the box" : "", b[p], b[p + 1], b[p + 2], b[p + 3], a[p], a[p + 1], a[p + 2],
                        a[p + 3], d[p], d[p + 1], d[p + 2], d[p + 3]);
    }
    std::printf("  %u pixels of the box, %u of its shadow beside it, %u in its shadow where it stood, %u off\n", box,
                shadow, revealed, off);
    CHECK(box >= 64);
    CHECK(shadow >= 8);
    CHECK_EQ(off, 0u);
    CHECK(frames.stats.shadow_casters > 0);
}

TEST_CASE("material lowering: the key light stays across a frame drawn only up to a copy before its world") {
    // The box over the lit floor, the key light slanted over +x, at medium in its second cascade; and the same with a
    // rival (ShadowScene::rival), whose middle frame is drawn unpresented, only up to its copy, so it lights nothing.
    // The rival's last frame is a tenth brighter than the key, short of the 1.25 times it takes to take the key's
    // place: the key stays, and the picture is the one without the rival, bit for bit, with its shadow.
    const double w = cascade_w(SL_SHADOWS_MEDIUM, 1);
    const ShadowScene plain{SL_SHADOWS_MEDIUM, w, true, false, true, false, false, 0.0f, slab_none};
    ShadowScene rival = plain;
    rival.rival = true;
    ShadowScene off = plain;
    off.level = SL_SHADOWS_OFF;
    const ShadowFrames frames = draw_shadows({plain, rival, off});
    REQUIRE_EQ(frames.pixels.size(), size_t{3});
    std::printf("  %llu drawn unpresented, %llu presents with shadows, %llu without a key\n",
                static_cast<unsigned long long>(frames.stats.frames_drawn_unpresented),
                static_cast<unsigned long long>(frames.stats.shadow_presents),
                static_cast<unsigned long long>(frames.stats.shadow_keyless));
    CHECK_EQ(frames.stats.frames_drawn_unpresented, uint64_t{1});
    CHECK(frames.pixels[0] != frames.pixels[2]);
    CHECK(frames.pixels[1] == frames.pixels[0]);
}

// The reflections' scene (17k): the shadows' camera over a floor of water the kit states, prelit a dark grey, and a
// white box standing on it where the camera's forward meets it, both in specialized combiner materials, made under the
// first step's choice: a mesh made while reflections are off keeps no shape to find a plane by, and turning them off
// drops the shapes kept. Each step sets a choice and presents that many frames; the last one's pixels, hash and stats
// are kept. Still, the floor is drawn where it lies, with no transform. With another world, a second view from another
// eye draws over the top left corner (other_corner pixels a side) a water of its own 40 under the camera, so much
// nearer that it would be the plane chosen if its view's planes were the first view's.
constexpr uint32_t other_corner = 32;
struct ReflectStep {
    sl_reflections mode;
    uint32_t presents;
};
struct ReflectFrames {
    std::vector<std::vector<uint8_t>> pixels;
    std::vector<uint64_t> hashes;
    std::vector<sl_render_stats> stats;
};
constexpr uint8_t water_grey = 40;

ReflectFrames draw_reflections(const std::vector<ReflectStep>& steps, bool still = false, bool other_world = false) {
    ReflectFrames out;
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = shadow_target;
    desc.height = shadow_target;
    desc.pipeline_cache = "";
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    // The most of the share, so that water's Fresnel shows in 8 bits.
    sl_effects_tuning tuning{};
    tuning.reflection_strength = 2.0f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    REQUIRE(!steps.empty());
    REQUIRE_EQ(sl_render_set_reflections(steps.front().mode), SL_OK);

    // The floor, at y = 0 and wider than the view reaches; the box, the unit cube.
    const double w = 10.0, h = w * tip;
    const float fy = still ? static_cast<float>(-h) : 0.0f;
    const float floor_vertices[4][3] = {{-400, fy, 10}, {400, fy, 10}, {400, fy, -400}, {-400, fy, -400}};
    const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute position_only[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = 12;
    md.attributes = position_only;
    md.attribute_count = 1;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = floor_vertices;
    md.indices = quad_indices;
    const sl_mesh floor = sl_mesh_create(&md);
    REQUIRE(floor.id != 0);
    float cube[8][3];
    for (uint32_t v = 0; v < 8; ++v) {
        cube[v][0] = static_cast<float>((v & 1) ^ ((v >> 1) & 1));
        cube[v][1] = static_cast<float>((v >> 1) & 1);
        cube[v][2] = static_cast<float>((v >> 2) & 1);
    }
    const uint16_t cube_indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                       3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    sl_mesh_desc cd = md;
    cd.vertex_count = 8;
    cd.index_count = 36;
    cd.vertices = cube;
    cd.indices = cube_indices;
    const sl_mesh box = sl_mesh_create(&cd);
    REQUIRE(box.id != 0);

    // Both: register 0's color, with no channel.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR_ZERO;
    sl_material_desc material{};
    material.cull = SL_CULL_NONE;
    material.combiner = &combiner;
    const sl_material unlit = sl_material_create(&material);
    REQUIRE(unlit.id != 0);
    sl_combiner_params water_params{}, box_params{};
    for (uint32_t k = 0; k < 4; ++k) {
        water_params.registers[1][k] = k < 3 ? water_grey : 255;
        box_params.registers[1][k] = 255;
    }

    const sl_view_desc vd = shadow_view();
    sl_view_desc other_vd = shadow_view();
    other_vd.camera.view.m[0][3] = 3.0f;
    other_vd.viewport = {0.0f, 0.0f, float{other_corner}, float{other_corner}, 0.0f, 1.0f};
    const double lo[3] = {-0.1 * w, -h, -h - 0.1 * w}, hi[3] = {0.1 * w, -h + 0.15 * w, -h + 0.1 * w};
    const size_t frame_bytes = size_t{shadow_target} * shadow_target * 4;
    for (const ReflectStep& step : steps) {
        REQUIRE_EQ(sl_render_set_reflections(step.mode), SL_OK);
        for (uint32_t pass = 0; pass < step.presents; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view view = sl_frame_view(frame, &vd);
            REQUIRE(view.id != 0);
            const sl_mat34 floor_at = translation(0.0f, static_cast<float>(-h), 0.0f);
            const sl_xform floor_xf = sl_xform_set(frame, 0xB00u, &floor_at, 0);
            const sl_mat34 box_at = span(lo, hi);
            const sl_xform box_xf = sl_xform_set(frame, 0xB01u, &box_at, 0);
            REQUIRE((floor_xf.id && box_xf.id));
            sl_draw_desc d{};
            d.mesh = floor;
            d.material = unlit;
            d.xforms = still ? nullptr : &floor_xf;
            d.xform_count = still ? 0 : 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WATER;
            d.combiner_params = &water_params;
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            d.mesh = box;
            d.xforms = &box_xf;
            d.xform_count = 1;
            d.cls = SL_DRAW_CLASS_CHARACTER;
            d.combiner_params = &box_params;
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            if (other_world) {
                const sl_view other = sl_frame_view(frame, &other_vd);
                REQUIRE(other.id != 0);
                const sl_mat34 other_at = translation(0.0f, static_cast<float>(-h - 40.0), 195.0f);
                const sl_xform other_xf = sl_xform_set(frame, 0xB02u, &other_at, 0);
                REQUIRE(other_xf.id != 0);
                d.mesh = floor;
                d.xforms = &other_xf;
                d.xform_count = 1;
                d.cls = SL_DRAW_CLASS_WATER;
                d.combiner_params = &water_params;
                REQUIRE_EQ(sl_frame_draw(frame, other, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        out.pixels.push_back(std::move(pixels));
        out.hashes.push_back(sl_render_frame_hash());
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        out.stats.push_back(stats);
    }
    return out;
}

// The pixels of `on` that differ from `off`'s, and of them those brighter in every color byte; false if any changed
// pixel was not the water's in `off`, or changes its alpha: reflections change only the water, which blends toward
// what it reflects, the white box brighter and the black clear darker.
bool water_reflects(const std::vector<uint8_t>& on, const std::vector<uint8_t>& off, uint32_t& changed,
                    uint32_t& brighter) {
    changed = brighter = 0;
    bool only_water = true;
    for (size_t p = 0; p + 4 <= off.size(); p += 4) {
        if (std::equal(&on[p], &on[p] + 4, &off[p]))
            continue;
        ++changed;
        if (off[p] != water_grey || off[p + 1] != water_grey || off[p + 2] != water_grey || on[p + 3] != off[p + 3])
            only_water = false;
        if (on[p] > off[p] && on[p + 1] > off[p + 1] && on[p + 2] > off[p + 2])
            ++brighter;
    }
    return only_water;
}

TEST_CASE("material lowering: water reflects the box on it, from the screen and in the mirror") {
    // Off throughout: the console's picture.
    const ReflectFrames base = draw_reflections({{SL_REFLECTIONS_OFF, 3}});
    REQUIRE_EQ(base.pixels.size(), size_t{1});
    const std::vector<uint8_t>& off = base.pixels[0];
    const ReflectFrames r = draw_reflections(
        {{SL_REFLECTIONS_SCREEN, 1}, {SL_REFLECTIONS_SCREEN, 1}, {SL_REFLECTIONS_PLANAR, 3}, {SL_REFLECTIONS_OFF, 2}});
    REQUIRE_EQ(r.pixels.size(), size_t{4});
    for (uint64_t hash : r.hashes)
        CHECK_EQ(hash, base.hashes[0]);
    // The first present already has the live 6-face environment probe (no screen history yet).
    uint32_t probe = 0, probe_brighter = 0;
    CHECK(water_reflects(r.pixels[0], off, probe, probe_brighter));
    CHECK_EQ(r.stats[0].reflect_screen_presents, 0u);
    // The second reads what the first kept: the box shows in the water before it, and nowhere else changes.
    uint32_t screen = 0, screen_brighter = 0, planar = 0, planar_brighter = 0;
    CHECK(water_reflects(r.pixels[1], off, screen, screen_brighter));
    CHECK_EQ(r.stats[1].reflect_screen_presents, 1u);
    CHECK_EQ(r.stats[1].reflect_presents, 0u);
    // Planar: the water is the plane, mirrored.
    CHECK(water_reflects(r.pixels[2], off, planar, planar_brighter));
    CHECK(r.stats[2].reflect_presents >= 2u);
    // Off again: the console's picture, and no mirror or kept scene counted.
    CHECK(r.pixels[3] == off);
    CHECK_EQ(r.stats[3].reflect_presents, r.stats[2].reflect_presents);
    CHECK_EQ(r.stats[3].reflect_screen_presents, r.stats[2].reflect_screen_presents);
    std::printf("  reflections: %u pixels changed from the screen, %u brighter; %u in the mirror, %u brighter\n",
                screen, screen_brighter, planar, planar_brighter);
    CHECK(screen_brighter > 20u);
    CHECK(planar_brighter > 20u);
}

TEST_CASE("material lowering: still water with no transform reflects the box as moved water does") {
    const ReflectFrames base = draw_reflections({{SL_REFLECTIONS_OFF, 3}}, true);
    const std::vector<uint8_t>& off = base.pixels[0];
    const ReflectFrames r = draw_reflections({{SL_REFLECTIONS_SCREEN, 2}, {SL_REFLECTIONS_PLANAR, 3}}, true);
    uint32_t screen = 0, screen_brighter = 0, planar = 0, planar_brighter = 0;
    CHECK(water_reflects(r.pixels[0], off, screen, screen_brighter));
    CHECK(water_reflects(r.pixels[1], off, planar, planar_brighter));
    std::printf("  still reflections: %u pixels changed from the screen, %u brighter; %u in the mirror, %u brighter\n",
                screen, screen_brighter, planar, planar_brighter);
    CHECK(screen_brighter > 20u);
    CHECK(planar_brighter > 20u);
}

TEST_CASE("material lowering: a view from another eye neither takes the mirror nor reflects") {
    const ReflectFrames off = draw_reflections({{SL_REFLECTIONS_OFF, 3}}, false, true);
    const ReflectFrames alone = draw_reflections({{SL_REFLECTIONS_PLANAR, 3}});
    const ReflectFrames both = draw_reflections({{SL_REFLECTIONS_PLANAR, 3}, {SL_REFLECTIONS_SCREEN, 2}}, false, true);
    REQUIRE_EQ(both.pixels.size(), size_t{2});
    const auto corner = [](size_t p) {
        const size_t i = p / 4;
        return i % shadow_target < other_corner && i / shadow_target < other_corner;
    };
    // The other view draws in its corner alone, and its pixels there are the same with reflections off, planar and
    // screen: neither the mirror nor the kept scene is its eye's.
    uint32_t outside = 0, mirror_moved = 0, corner_changed = 0, corner_drawn = 0;
    const std::vector<uint8_t> lone_off = draw_reflections({{SL_REFLECTIONS_OFF, 3}}).pixels[0];
    for (size_t p = 0; p + 4 <= off.pixels[0].size(); p += 4) {
        const bool same_off = std::equal(&off.pixels[0][p], &off.pixels[0][p] + 4, &lone_off[p]);
        if (corner(p)) {
            corner_drawn += !same_off;
            for (const std::vector<uint8_t>& on : both.pixels)
                corner_changed += !std::equal(&on[p], &on[p] + 4, &off.pixels[0][p]);
        } else {
            outside += !same_off;
            // Outside it, the first view's water is mirrored about its own plane, as with no other view.
            mirror_moved += !std::equal(&both.pixels[0][p], &both.pixels[0][p] + 4, &alone.pixels[0][p]);
        }
    }
    CHECK_EQ(outside, 0u);
    CHECK(corner_drawn > 0u);
    CHECK_EQ(corner_changed, 0u);
    CHECK_EQ(mirror_moved, 0u);
    CHECK(both.stats[0].reflect_presents >= 2u);
}

#if SONAR_TEST_RAYS // a build without ray queries has no case that draws by rays
// Reflections by rays (17m.1): the camera 30° over a floor of black water, prelit, and two boxes over it, each in no
// combiner, so drawn in its texture times its vertex color times the draw's: the near box ahead where its reflection
// lies under it in view, the far one off to the side and above the view's top edge, where only a reflected ray meets
// it. Each step sets a mode and presents that many frames, the boxes colored (the texture red over blue, the vertex
// color ray_vertex) or white (a white texture and vertex color), the far box drawn or not, and its lamp: 0 none, the
// boxes in no combiner; 1 the boxes in a lighting channel that lights nothing, its material the vertex color, times
// the texture, with the added lights on; 2 that and a light by the near box's face toward the camera; 3 the light with
// the added lights off. The last frame's pixels and stats are kept. The scene of rays is asked for at the start, and
// the added lights where a step has a lamp.
constexpr uint8_t ray_vertex[4] = {204, 255, 153, 255};
constexpr double ray_tilt = 0.5, ray_tilt_cos = 0.86602540378443865; // the sine and cosine of 30°
constexpr double ray_floor = -5.0;                                   // the floor's height, the eye at 0
struct RayStep {
    sl_reflections mode;
    uint32_t presents;
    bool colored;
    bool far_box;
    uint8_t lamp;
};
struct RayFrames {
    std::vector<std::vector<uint8_t>> pixels;
    std::vector<sl_render_stats> stats;
};

RayFrames draw_ray_reflections(const std::vector<RayStep>& steps) {
    RayFrames out;
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = shadow_target;
    desc.height = shadow_target;
    desc.pipeline_cache = "";
    desc.flags = SL_RENDER_RAY_SCENE;
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    sl_effects_tuning tuning{};
    tuning.reflection_strength = 2.0f;
    REQUIRE_EQ(sl_render_set_effects_tuning(&tuning), SL_OK);
    REQUIRE(!steps.empty());
    REQUIRE_EQ(sl_render_set_reflections(steps.front().mode), SL_OK);
    // Before the meshes, so that their shapes are taken.
    const bool lamps = std::any_of(steps.begin(), steps.end(), [](const RayStep& s) { return s.lamp != 0; });
    if (lamps)
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_ADDED), SL_OK);

    // The floor at ray_floor, wider than the view reaches.
    const float fy = static_cast<float>(ray_floor);
    const float floor_vertices[4][3] = {{-400, fy, 10}, {400, fy, 10}, {400, fy, -400}, {-400, fy, -400}};
    const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute position_only[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = 12;
    md.attributes = position_only;
    md.attribute_count = 1;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = floor_vertices;
    md.indices = quad_indices;
    const sl_mesh floor = sl_mesh_create(&md);
    REQUIRE(floor.id != 0);
    // The boxes: the unit cube, its first coordinates (x, 1 - y), so each side is red over blue, the top red and the
    // bottom blue; their vertex color ray_vertex, or white.
    struct BoxVertex {
        float position[3];
        float uv[2];
        uint8_t color[4];
    };
    const sl_vertex_attribute box_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12},
                                                  {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 20}};
    BoxVertex colored_cube[8], white_cube[8];
    for (uint32_t v = 0; v < 8; ++v) {
        const float x = static_cast<float>((v & 1) ^ ((v >> 1) & 1)), y = static_cast<float>((v >> 1) & 1),
                    z = static_cast<float>((v >> 2) & 1);
        colored_cube[v] = {{x, y, z}, {x, 1.0f - y}, {ray_vertex[0], ray_vertex[1], ray_vertex[2], ray_vertex[3]}};
        white_cube[v] = {{x, y, z}, {x, 1.0f - y}, {255, 255, 255, 255}};
    }
    const uint16_t cube_indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                       3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    sl_mesh_desc cd = md;
    cd.vertex_count = 8;
    cd.vertex_stride = sizeof(BoxVertex);
    cd.attributes = box_attributes;
    cd.attribute_count = 3;
    cd.index_count = 36;
    cd.vertices = colored_cube;
    cd.indices = cube_indices;
    const sl_mesh colored_box = sl_mesh_create(&cd);
    REQUIRE(colored_box.id != 0);
    cd.vertices = white_cube;
    const sl_mesh white_box = sl_mesh_create(&cd);
    REQUIRE(white_box.id != 0);
    // The textures, 8 x 8: the top half red and the bottom blue; and white.
    uint8_t red_blue[8 * 8 * 4], white[8 * 8 * 4];
    for (uint32_t t = 0; t < 64; ++t) {
        const bool top = t / 8 < 4;
        red_blue[t * 4 + 0] = top ? 255 : 0;
        red_blue[t * 4 + 1] = 0;
        red_blue[t * 4 + 2] = top ? 0 : 255;
        red_blue[t * 4 + 3] = 255;
        for (uint32_t k = 0; k < 4; ++k)
            white[t * 4 + k] = 255;
    }
    sl_texture_desc td{};
    td.width = 8;
    td.height = 8;
    td.format = SL_TEXTURE_RGBA8;
    td.data = red_blue;
    const sl_texture red_blue_texture = sl_texture_create(&td);
    REQUIRE(red_blue_texture.id != 0);
    td.data = white;
    const sl_texture white_texture = sl_texture_create(&td);
    REQUIRE(white_texture.id != 0);
    sl_texture_binding colored_binding{}, white_binding{};
    colored_binding.texture = red_blue_texture;
    white_binding.texture = white_texture;
    for (sl_texture_binding* b : {&colored_binding, &white_binding}) {
        b->sampler.wrap_u = b->sampler.wrap_v = SL_WRAP_CLAMP;
        b->sampler.min_filter = b->sampler.mag_filter = SL_FILTER_LINEAR;
    }

    // The floor: register 0's color, black, unlit and with no channel. The boxes: no combiner.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR_ZERO;
    sl_material_desc material{};
    material.cull = SL_CULL_NONE;
    material.combiner = &combiner;
    const sl_material floor_material = sl_material_create(&material);
    REQUIRE(floor_material.id != 0);
    sl_material_desc plain{};
    plain.cull = SL_CULL_NONE;
    const sl_material box_material = sl_material_create(&plain);
    REQUIRE(box_material.id != 0);
    // The boxes in a lighting channel: the texture times the channel, which lights nothing, its material the vertex's.
    sl_combiner_desc channel_combiner = combiner;
    sl_combiner_stage& channel_stage = channel_combiner.stages[0];
    channel_stage.color = {SL_CC_ZERO, SL_CC_TEXC,    SL_CC_RASC, SL_CC_ZERO, SL_TEV_ADD,
                           SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    channel_stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                           SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    channel_stage.texture = 0;
    channel_stage.texcoord = 0;
    channel_stage.channel = SL_COLOR0A0;
    channel_combiner.channel_count = 1;
    channel_combiner.lighting[0] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER,
                                    0, SL_DIFFUSE_NONE,        SL_ATTENUATION_NONE};
    channel_combiner.lighting[2] = channel_combiner.lighting[0];
    sl_material_desc channel_desc = plain;
    channel_desc.combiner = &channel_combiner;
    const sl_material channel_material = sl_material_create(&channel_desc);
    REQUIRE(channel_material.id != 0);
    sl_combiner_params floor_params{};
    floor_params.registers[1][3] = 255;

    // The camera at the origin, looking down 30°.
    sl_view_desc vd = shadow_view();
    vd.camera.view.m[1][1] = static_cast<float>(ray_tilt_cos);
    vd.camera.view.m[1][2] = static_cast<float>(-ray_tilt);
    vd.camera.view.m[2][1] = static_cast<float>(ray_tilt);
    vd.camera.view.m[2][2] = static_cast<float>(ray_tilt_cos);
    // The near box 3 wide, its top under the eye, so the horizon above it holds only the sky; the far box 40 ahead,
    // 15 to the side and from 16 up, 21.8° over the eye where the view's top edge is 15°.
    const double near_lo[3] = {-1.5, -4.5, -17.0}, near_hi[3] = {1.5, -1.0, -14.0};
    const double far_lo[3] = {12.0, 16.0, -46.0}, far_hi[3] = {18.0, 22.0, -40.0};
    const size_t frame_bytes = size_t{shadow_target} * shadow_target * 4;
    for (const RayStep& step : steps) {
        REQUIRE_EQ(sl_render_set_reflections(step.mode), SL_OK);
        if (lamps)
            REQUIRE_EQ(sl_render_set_lighting(step.lamp == 3 ? 0u : SL_LIGHTING_ADDED), SL_OK);
        for (uint32_t pass = 0; pass < step.presents; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view view = sl_frame_view(frame, &vd);
            REQUIRE(view.id != 0);
            const sl_mat34 floor_at = sl_mat34_identity();
            const sl_xform floor_xf = sl_xform_set(frame, 0xC00u, &floor_at, 0);
            const sl_mat34 near_at = span(near_lo, near_hi), far_at = span(far_lo, far_hi);
            const sl_xform near_xf = sl_xform_set(frame, 0xC01u, &near_at, 0);
            const sl_xform far_xf = sl_xform_set(frame, 0xC02u, &far_at, 0);
            REQUIRE((floor_xf.id && near_xf.id && far_xf.id));
            sl_draw_desc d{};
            d.mesh = floor;
            d.material = floor_material;
            d.xforms = &floor_xf;
            d.xform_count = 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WATER;
            d.combiner_params = &floor_params;
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            d.mesh = step.colored ? colored_box : white_box;
            d.material = step.lamp != 0 ? channel_material : box_material;
            d.combiner_params = nullptr;
            d.textures = step.colored ? &colored_binding : &white_binding;
            d.texture_count = 1;
            d.cls = SL_DRAW_CLASS_CHARACTER;
            d.xforms = &near_xf;
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            if (step.far_box) {
                d.xforms = &far_xf;
                REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            }
            if (step.lamp >= 2) {
                // A light 1.5 before the near box's face toward the camera, at its middle, reaching 4.
                sl_scene_light_desc light{};
                light.struct_size = sizeof light;
                light.position = {0.0f, -2.75f, -12.5f};
                light.radius = 4.0f;
                light.color = {4.0f, 4.0f, 4.0f};
                REQUIRE_EQ(sl_frame_scene_light(frame, view, &light), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        out.pixels.push_back(std::move(pixels));
        sl_render_stats stats{};
        sl_render_get_stats(&stats);
        out.stats.push_back(stats);
    }
    return out;
}
#endif

TEST_CASE("material lowering: a reflection by rays by numbers") {
    // Off, then at rays colored and white, at rays without the far box, and at screen with and without it. The floor
    // is black but for what it reflects, so its pixel is what it reflects times its share: white's pixel is the share,
    // the same in both, as their shapes are. Where white's floor reflects anything, colored's is the texture's color
    // times the vertex color times that share, within 3: red over blue, so a pixel's red over the vertex color's and
    // its blue over its sum to the share, and its green is none. The far box changes the floor's pixels at rays and
    // not at screen, where the screen never held it.
#if !SONAR_TEST_RAYS
    // A build without ray queries draws nothing by rays: nothing to check.
#else
    const RayFrames r = draw_ray_reflections({{SL_REFLECTIONS_OFF, 2, true, true, 0},
                                              {SL_REFLECTIONS_RAYS, 4, true, true, 0},
                                              {SL_REFLECTIONS_RAYS, 4, false, true, 0},
                                              {SL_REFLECTIONS_RAYS, 4, true, false, 0},
                                              {SL_REFLECTIONS_SCREEN, 4, true, true, 0},
                                              {SL_REFLECTIONS_SCREEN, 4, true, false, 0}});
    REQUIRE_EQ(r.pixels.size(), size_t{6});
    const std::vector<uint8_t>&off = r.pixels[0], &colored = r.pixels[1], &white = r.pixels[2],
          &near_only = r.pixels[3], &screen = r.pixels[4], &screen_near = r.pixels[5];
    CHECK_EQ(r.stats[0].reflect_ray_presents, 0u);
    CHECK(r.stats[1].reflect_ray_presents >= 2u);
    CHECK(r.stats[3].reflect_ray_presents > r.stats[2].reflect_ray_presents);
    CHECK_EQ(r.stats[5].reflect_ray_presents, r.stats[3].reflect_ray_presents);
    CHECK(r.stats[1].hit_texture_layers >= 2u);
    CHECK_EQ(r.stats[5].hit_textures_missed, 0u);
    const double vr = ray_vertex[0] / 255.0, vb = ray_vertex[2] / 255.0;
    uint32_t reflecting = 0, red = 0, blue = 0, wrong = 0, far_seen = 0, far_off_floor = 0, screen_moved = 0;
    for (size_t p = 0; p + 4 <= off.size(); p += 4) {
        const bool on_floor = off[p] == 0 && off[p + 1] == 0 && off[p + 2] == 0;
        if (!std::equal(&colored[p], &colored[p] + 4, &near_only[p])) {
            ++far_seen;
            far_off_floor += !on_floor;
        }
        screen_moved += !std::equal(&screen[p], &screen[p] + 4, &screen_near[p]);
        const double share = white[p + 1];
        if (!on_floor || share < 8.0)
            continue;
        ++reflecting;
        // The red part t of the texel: red over the vertex color's red, its blue part blue over its blue.
        const double rr = colored[p] / vr, bb = colored[p + 2] / vb;
        const double t = rr + bb > 0.0 ? rr / (rr + bb) : 0.5;
        const double want_r = vr * t * share, want_b = vb * (1.0 - t) * share;
        const bool ok = std::fabs(colored[p] - want_r) <= 3.0 && std::fabs(colored[p + 2] - want_b) <= 3.0 &&
                        colored[p + 1] <= 3 && white[p] == white[p + 1] && white[p + 2] == white[p + 1];
        if (!ok && wrong++ < 8)
            std::printf("  pixel %zu: (%u, %u, %u) where the share is %u, (%.1f, 0, %.1f) wanted\n", p / 4, colored[p],
                        colored[p + 1], colored[p + 2], white[p + 1], want_r, want_b);
        red += t > 0.95 && share >= 16.0;
        blue += t < 0.05 && share >= 16.0;
    }
    std::printf("  reflections by rays: %u floor pixels reflect, %u red, %u blue, %u wrong; the far box changes %u "
                "(%u off the floor), at screen %u\n",
                reflecting, red, blue, wrong, far_seen, far_off_floor, screen_moved);
    CHECK(reflecting >= 64u);
    CHECK(red >= 8u);
    CHECK(blue >= 8u);
    CHECK_EQ(wrong, 0u);
    CHECK(far_seen >= 8u);
    CHECK_EQ(far_off_floor, 0u);
    CHECK_EQ(screen_moved, 0u);
#endif
}

TEST_CASE("material lowering: the added lights at a reflected ray's hit") {
    // The boxes in a lighting channel, at rays: with the added lights on and none given, with a light by the near box's
    // face, and with that light and the added lights off. Where the floor reflects the near box, the light makes it
    // brighter and nowhere darker; with the added lights off the floor is as with none given, byte for byte.
#if !SONAR_TEST_RAYS
    // A build without ray queries draws nothing by rays: nothing to check.
#else
    const RayFrames r = draw_ray_reflections({{SL_REFLECTIONS_OFF, 2, true, false, 1},
                                              {SL_REFLECTIONS_RAYS, 4, true, false, 1},
                                              {SL_REFLECTIONS_RAYS, 4, true, false, 2},
                                              {SL_REFLECTIONS_RAYS, 4, true, false, 3}});
    REQUIRE_EQ(r.pixels.size(), size_t{4});
    const std::vector<uint8_t>&off = r.pixels[0], &unlit = r.pixels[1], &lamp = r.pixels[2], &lights_off = r.pixels[3];
    uint32_t reflecting = 0, brighter = 0, darker = 0, off_moved = 0;
    for (size_t p = 0; p + 4 <= off.size(); p += 4) {
        const bool on_floor = off[p] == 0 && off[p + 1] == 0 && off[p + 2] == 0;
        if (!on_floor)
            continue;
        off_moved += !std::equal(&unlit[p], &unlit[p] + 4, &lights_off[p]);
        if (unlit[p] + unlit[p + 2] < 8)
            continue;
        ++reflecting;
        bool up = false, down = false;
        for (size_t k = 0; k < 3; ++k) {
            up |= lamp[p + k] > unlit[p + k] + 2;
            down |= lamp[p + k] + 1 < unlit[p + k];
        }
        brighter += up;
        darker += down;
    }
    std::printf("  added lights at a hit: %u floor pixels reflect, %u brighter, %u darker; added lights off moves %u\n",
                reflecting, brighter, darker, off_moved);
    CHECK(reflecting >= 64u);
    CHECK(brighter >= reflecting / 4);
    CHECK_EQ(darker, 0u);
    CHECK_EQ(off_moved, 0u);
#endif
}

TEST_CASE("material lowering: ray reflections capture overhead blended emitters and block them with occluders") {
#if !SONAR_TEST_RAYS
    // A build without ray queries draws nothing by rays: nothing to check.
#else
    Library lib;
    REQUIRE_EQ(sl_render_set_reflections(SL_REFLECTIONS_OFF), SL_OK);
    const float fy = static_cast<float>(ray_floor);
    const float floor_vertices[4][3] = {{-400, fy, 10}, {400, fy, 10}, {400, fy, -400}, {-400, fy, -400}};
    const uint16_t quad_indices[6] = {0, 1, 2, 0, 2, 3};
    const sl_vertex_attribute position_only[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = 12;
    md.attributes = position_only;
    md.attribute_count = 1;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = floor_vertices;
    md.indices = quad_indices;
    const sl_mesh floor = sl_mesh_create(&md);
    REQUIRE(floor.id != 0);

    struct BoxVertex {
        float position[3];
        float uv[2];
        uint8_t color[4];
    };
    const sl_vertex_attribute box_attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                  {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12},
                                                  {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 20}};
    BoxVertex white_cube[8];
    for (uint32_t v = 0; v < 8; ++v) {
        const float x = static_cast<float>((v & 1) ^ ((v >> 1) & 1)), y = static_cast<float>((v >> 1) & 1),
                    z = static_cast<float>((v >> 2) & 1);
        white_cube[v] = {{x, y, z}, {x, 1.0f - y}, {255, 255, 255, 255}};
    }
    const uint16_t cube_indices[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                       3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
    sl_mesh_desc cd = md;
    cd.vertex_count = 8;
    cd.vertex_stride = sizeof(BoxVertex);
    cd.attributes = box_attributes;
    cd.attribute_count = 3;
    cd.index_count = 36;
    cd.vertices = white_cube;
    cd.indices = cube_indices;
    const sl_mesh unit_box = sl_mesh_create(&cd);
    REQUIRE(unit_box.id != 0);

    uint8_t white[8 * 8 * 4];
    std::memset(white, 255, sizeof white);
    sl_texture_desc td{};
    td.width = 8;
    td.height = 8;
    td.format = SL_TEXTURE_RGBA8;
    td.data = white;
    const sl_texture white_tex = sl_texture_create(&td);
    REQUIRE(white_tex.id != 0);
    sl_texture_binding white_binding{};
    white_binding.texture = white_tex;
    white_binding.sampler.wrap_u = white_binding.sampler.wrap_v = SL_WRAP_CLAMP;
    white_binding.sampler.min_filter = white_binding.sampler.mag_filter = SL_FILTER_LINEAR;

    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    stage.texture = SL_COMBINER_NO_TEXTURE;
    stage.channel = SL_COLOR_ZERO;
    sl_material_desc floor_desc{};
    floor_desc.cull = SL_CULL_NONE;
    floor_desc.combiner = &combiner;
    const sl_material floor_mat = sl_material_create(&floor_desc);
    REQUIRE(floor_mat.id != 0);
    sl_combiner_params floor_params{};
    floor_params.registers[1][3] = 255;

    sl_material_desc add_desc{};
    add_desc.cull = SL_CULL_NONE;
    add_desc.blend = SL_BLEND_ADD;
    add_desc.depth_write = false;
    const sl_material add_mat = sl_material_create(&add_desc);
    REQUIRE(add_mat.id != 0);

    sl_material_desc opaque_desc{};
    opaque_desc.cull = SL_CULL_NONE;
    const sl_material opaque_mat = sl_material_create(&opaque_desc);
    REQUIRE(opaque_mat.id != 0);

    sl_material_desc cutout_desc{};
    cutout_desc.cull = SL_CULL_NONE;
    cutout_desc.alpha_cutoff = 0.5f;
    const sl_material cutout_mat = sl_material_create(&cutout_desc);
    REQUIRE(cutout_mat.id != 0);

    sl_view_desc vd = shadow_view();
    vd.camera.view.m[1][1] = static_cast<float>(ray_tilt_cos);
    vd.camera.view.m[1][2] = static_cast<float>(-ray_tilt);
    vd.camera.view.m[2][1] = static_cast<float>(ray_tilt);
    vd.camera.view.m[2][2] = static_cast<float>(ray_tilt_cos);

    const double emit_lo[3] = {-5.0, 2.5, -22.0}, emit_hi[3] = {5.0, 5.5, -12.0};
    const double roof_lo[3] = {-8.0, 0.5, -26.0}, roof_hi[3] = {8.0, 1.5, -10.0};
    const double cut_lo[3] = {-1.5, -4.5, -17.0}, cut_hi[3] = {1.5, -1.0, -14.0};
    const size_t frame_bytes = size_t{shadow_target} * shadow_target * 4;
    const auto render_case = [&](sl_reflections_mode mode, bool draw_emit, bool draw_roof, bool draw_cutout) {
        REQUIRE_EQ(sl_render_set_reflections(mode), SL_OK);
        for (uint32_t pass = 0; pass < 4; ++pass) {
            sl_frame* frame = sl_frame_begin();
            REQUIRE(frame != nullptr);
            const sl_view view = sl_frame_view(frame, &vd);
            REQUIRE(view.id != 0);
            const sl_mat34 floor_at = sl_mat34_identity();
            const sl_xform floor_xf = sl_xform_set(frame, 0xD00u, &floor_at, 0);
            const sl_mat34 emit_at = span(emit_lo, emit_hi), roof_at = span(roof_lo, roof_hi),
                           cut_at = span(cut_lo, cut_hi);
            const sl_xform emit_xf = sl_xform_set(frame, 0xD01u, &emit_at, 0);
            const sl_xform roof_xf = sl_xform_set(frame, 0xD02u, &roof_at, 0);
            const sl_xform cut_xf = sl_xform_set(frame, 0xD03u, &cut_at, 0);
            REQUIRE((floor_xf.id && emit_xf.id && roof_xf.id && cut_xf.id));

            sl_draw_desc d{};
            d.mesh = floor;
            d.material = floor_mat;
            d.xforms = &floor_xf;
            d.xform_count = 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WATER;
            d.combiner_params = &floor_params;
            REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);

            d.mesh = unit_box;
            d.combiner_params = nullptr;
            d.textures = &white_binding;
            d.texture_count = 1;
            d.cls = SL_DRAW_CLASS_WORLD;
            if (draw_roof) {
                d.material = opaque_mat;
                d.color = {0, 0, 0, 1};
                d.xforms = &roof_xf;
                REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            }
            if (draw_emit) {
                d.material = add_mat;
                d.color = {0, 1, 0, 1};
                d.xforms = &emit_xf;
                REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            }
            if (draw_cutout) {
                d.material = cutout_mat;
                d.color = {1, 1, 1, 1};
                d.xforms = &cut_xf;
                REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
            }
            REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
            REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        }
        std::vector<uint8_t> pixels(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
        return pixels;
    };

    const std::vector<uint8_t> off = render_case(SL_REFLECTIONS_OFF, false, false, false);
    const std::vector<uint8_t> open_emit = render_case(SL_REFLECTIONS_RAYS, true, false, false);
    const std::vector<uint8_t> blocked_emit = render_case(SL_REFLECTIONS_RAYS, true, true, false);
    const std::vector<uint8_t> cutout_only = render_case(SL_REFLECTIONS_RAYS, false, false, true);

    uint32_t green_open = 0, green_blocked = 0, cutout_seen = 0;
    for (size_t p = 0; p + 4 <= off.size(); p += 4) {
        const bool on_floor = off[p] == 0 && off[p + 1] == 0 && off[p + 2] == 0;
        if (!on_floor)
            continue;
        if (open_emit[p + 1] >= 12 && open_emit[p + 1] > open_emit[p] + 8)
            ++green_open;
        if (blocked_emit[p + 1] >= 12 && blocked_emit[p + 1] > blocked_emit[p] + 8)
            ++green_blocked;
        if (cutout_only[p] >= 8 && cutout_only[p + 1] >= 8 && cutout_only[p + 2] >= 8)
            ++cutout_seen;
    }
    std::printf("  ray overhead blended & cutout: open green %u, roof-blocked green %u, cutout reflected %u\n",
                green_open, green_blocked, cutout_seen);
    CHECK(green_open >= 64u);
    CHECK(green_blocked < green_open / 4);
    CHECK(cutout_seen >= 64u);
#endif
}

// ---- Smoothed text --------------------------------------------------------------------------------------------------

// The page smoothed text is read from, 8 by 8 texels, drawn over a 64 by 64 target, so that each texel covers 8 by 8
// pixels whose centers are at 1/16, 3/16 and so on to 15/16 of a texel.
constexpr uint32_t text_page = 8, text_target = 64;

std::vector<uint8_t> text_page_texels() {
    Rng rng{0x5E7A};
    std::vector<uint8_t> texels(size_t{text_page} * text_page * 4);
    for (uint8_t& t : texels)
        t = rng.byte(256);
    return texels;
}

// The page drawn over the target by a combiner that passes its texel through, in GX's steps or in floats, the draw
// marked as text or not, with smoothed text on or off: the target's RGBA8 rows.
std::vector<uint8_t> draw_text_page(bool floats, bool text, bool smooth) {
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = text_target;
    desc.height = text_target;
    desc.pipeline_cache = "";
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(sl_render_set_exact_materials(floats ? 0 : 1), SL_OK);
    REQUIRE_EQ(sl_render_set_smooth_text(smooth ? 1 : 0), SL_OK);

    struct PageVertex {
        float position[3];
        float uv[2];
    };
    const PageVertex vertices[4] = {
        {{-1, 1, 0}, {0, 0}}, {{1, 1, 0}, {1, 0}}, {{1, -1, 0}, {1, 1}}, {{-1, -1, 0}, {0, 1}}};
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = sizeof(PageVertex);
    md.attributes = attributes;
    md.attribute_count = 2;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = vertices;
    md.indices = indices;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    const std::vector<uint8_t> texels = text_page_texels();
    sl_texture_desc td{};
    td.width = text_page;
    td.height = text_page;
    td.format = SL_TEXTURE_RGBA8;
    td.data = texels.data();
    const sl_texture page = sl_texture_create(&td);
    REQUIRE(page.id != 0);

    // The stage's texel through, color and alpha, from the mesh's coordinates as they are.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.texture = 0;
    stage.texcoord = 0;
    stage.channel = SL_COLOR_ZERO;
    sl_material_desc material_desc{};
    material_desc.cull = SL_CULL_NONE;
    material_desc.combiner = &combiner;
    const sl_material material = sl_material_create(&material_desc);
    REQUIRE(material.id != 0);
    sl_combiner_params params{};

    sl_view_desc vd{};
    vd.camera.view = sl_mat34_identity();
    vd.camera.projection = sl_mat44_identity();
    vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    vd.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    vd.clear_depth = 1.0f;
    for (uint32_t pass = 0; pass < 2; ++pass) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view view = sl_frame_view(frame, &vd);
        REQUIRE(view.id != 0);
        const sl_mat34 still = sl_mat34_identity();
        const sl_xform xf = sl_xform_set(frame, 1, &still, 0);
        REQUIRE(xf.id != 0);
        sl_texture_binding binding{};
        binding.texture = page;
        binding.sampler.wrap_u = SL_WRAP_CLAMP;
        binding.sampler.wrap_v = SL_WRAP_CLAMP;
        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.xforms = &xf;
        d.xform_count = 1;
        d.color = {1, 1, 1, 1};
        d.cls = SL_DRAW_CLASS_HUD;
        d.flags = text ? SL_DRAW_TEXT : 0u;
        d.textures = &binding;
        d.texture_count = 1;
        d.combiner_params = &params;
        REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    std::vector<uint8_t> pixels(size_t{text_target} * text_target * 4);
    REQUIRE_EQ(sl_render_read_pixels(pixels.data(), pixels.size(), 0), SL_OK);
    return pixels;
}

// The cubic's weights at f, 0 to 1, from the texel before the sample's to the second after it.
std::array<double, 4> cubic_weights(double f) {
    return {f * (-0.5 + f * (1.0 - 0.5 * f)), 1.0 + f * f * (-2.5 + 1.5 * f), f * (0.5 + f * (2.0 - 1.5 * f)),
            f * f * (-0.5 + 0.5 * f)};
}

TEST_CASE("material lowering: smoothed text by numbers") {
    // Each pixel of the page drawn as text, smoothed, within 1 of the cubic worked on the CPU: the sixteen texels
    // about the sample, each clamped to the page, by the weights at its offsets within its texel, then clamped to 0
    // to 255. Unsmoothed, or smoothed but not text, the draw is the same as before.
    const std::vector<uint8_t> texels = text_page_texels();
    const auto texel = [&](int x, int y, size_t k) {
        x = std::clamp(x, 0, int{text_page} - 1);
        y = std::clamp(y, 0, int{text_page} - 1);
        return static_cast<double>(texels[(size_t(y) * text_page + size_t(x)) * 4 + k]);
    };
    for (const bool floats : {false, true}) {
        const std::vector<uint8_t> smoothed = draw_text_page(floats, true, true);
        const std::vector<uint8_t> plain = draw_text_page(floats, true, false);
        CHECK(draw_text_page(floats, false, true) == plain);
        CHECK(draw_text_page(floats, false, false) == plain);
        uint32_t off = 0, differ_plain = 0;
        int worst = 0;
        for (uint32_t py = 0; py < text_target; ++py)
            for (uint32_t px = 0; px < text_target; ++px) {
                const double sx = (px + 0.5) / text_target * text_page - 0.5,
                             sy = (py + 0.5) / text_target * text_page - 0.5;
                const int ix = static_cast<int>(std::floor(sx)), iy = static_cast<int>(std::floor(sy));
                const std::array<double, 4> wx = cubic_weights(sx - ix), wy = cubic_weights(sy - iy);
                const uint8_t* got = &smoothed[(size_t{py} * text_target + px) * 4];
                int differ = 0;
                std::array<int, 4> want{};
                for (size_t k = 0; k < 4; ++k) {
                    double sum = 0.0;
                    for (int y = 0; y < 4; ++y)
                        for (int x = 0; x < 4; ++x)
                            sum += texel(ix - 1 + x, iy - 1 + y, k) * wx[size_t(x)] * wy[size_t(y)];
                    want[k] = static_cast<int>(std::lround(std::clamp(sum, 0.0, 255.0)));
                    differ = std::max(differ, std::abs(int{got[k]} - want[k]));
                }
                if (differ > 1 && off++ < 4)
                    std::printf("  %s pixel (%u, %u): %u %u %u %u, by the cubic %d %d %d %d\n",
                                floats ? "floats" : "GX's steps", px, py, got[0], got[1], got[2], got[3], want[0],
                                want[1], want[2], want[3]);
                worst = std::max(worst, differ);
                differ_plain += std::memcmp(got, &plain[(size_t{py} * text_target + px) * 4], 4) != 0;
            }
        std::printf("  %s: the worst %d from the cubic, %u of %u pixels not as unsmoothed\n",
                    floats ? "floats" : "GX's steps", worst, differ_plain, text_target * text_target);
        CHECK_EQ(off, 0u);
        CHECK(differ_plain > 0);
    }
}

// ---- Smoothed cutouts -----------------------------------------------------------------------------------------------

// The page a cutout is read from, 8 by 8 texels of white, clear in its left four columns and solid in its right four,
// read linearly over a 64 by 64 target, so that the alpha climbs from 0 to 255 over 8 pixels; the quad's coordinates
// lean a quarter of a pixel a row, so the climb meets each row's pixels a quarter of a pixel further on.
constexpr uint32_t cutout_page = 8, cutout_target = 64;
// The cutout's alpha test: GREATER than this.
constexpr uint8_t cutout_reference = 131;

enum class Cutout { opaque, blended, early_depth };

struct CutoutPicture {
    std::vector<uint8_t> pixels; // the target's RGBA8 rows
    uint32_t samples = 0;        // a pixel's samples, as the device gave them
};

// The page drawn over a target of `samples` a pixel by a combiner that passes its texel through and tests its alpha,
// in GX's steps or in floats, with smoothed cutouts on or off.
CutoutPicture draw_cutout(bool floats, uint32_t samples, bool smooth, Cutout kind) {
    const Library library(nullptr);
    sl_init_desc init{};
    init.app_name = "gpu-material-lowering";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.backend = SL_GPU_BACKEND_SDLGPU;
    desc.width = cutout_target;
    desc.height = cutout_target;
    desc.samples = samples;
    desc.pipeline_cache = "";
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
    REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
    REQUIRE_EQ(sl_render_set_exact_materials(floats ? 0 : 1), SL_OK);
    REQUIRE_EQ(sl_render_set_smooth_cutouts(smooth ? 1 : 0), SL_OK);

    struct PageVertex {
        float position[3];
        float uv[2];
    };
    const PageVertex vertices[4] = {
        {{-1, 1, 0}, {-0.125f, 0}}, {{1, 1, 0}, {0.875f, 0}}, {{1, -1, 0}, {1.125f, 1}}, {{-1, -1, 0}, {0.125f, 1}}};
    const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                              {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
    const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc md{};
    md.vertex_count = 4;
    md.vertex_stride = sizeof(PageVertex);
    md.attributes = attributes;
    md.attribute_count = 2;
    md.index_count = 6;
    md.index_format = SL_INDEX_U16;
    md.primitive = SL_PRIMITIVE_TRIANGLES;
    md.vertices = vertices;
    md.indices = indices;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);
    std::vector<uint8_t> texels(size_t{cutout_page} * cutout_page * 4, 255);
    for (uint32_t y = 0; y < cutout_page; ++y)
        for (uint32_t x = 0; x < cutout_page / 2; ++x)
            texels[(size_t{y} * cutout_page + x) * 4 + 3] = 0;
    sl_texture_desc td{};
    td.width = cutout_page;
    td.height = cutout_page;
    td.format = SL_TEXTURE_RGBA8;
    td.data = texels.data();
    const sl_texture page = sl_texture_create(&td);
    REQUIRE(page.id != 0);

    // The stage's texel through, color and alpha, and the alpha test over it.
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    sl_combiner_stage& stage = combiner.stages[0];
    stage.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    stage.konst_color = SL_KCSEL_K0;
    stage.konst_alpha = SL_KCSEL_K0_A;
    stage.texture = 0;
    stage.texcoord = 0;
    stage.channel = SL_COLOR_ZERO;
    combiner.alpha_test = 1;
    combiner.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    combiner.alpha_ref[0] = cutout_reference;
    combiner.alpha_op = SL_AOP_AND;
    combiner.early_depth = kind == Cutout::early_depth ? 1 : 0;
    sl_material_desc material_desc{};
    material_desc.blend = kind == Cutout::blended ? SL_BLEND_ALPHA : SL_BLEND_OPAQUE;
    material_desc.cull = SL_CULL_NONE;
    material_desc.combiner = &combiner;
    const sl_material material = sl_material_create(&material_desc);
    REQUIRE(material.id != 0);
    sl_combiner_params params{};

    sl_view_desc vd{};
    vd.camera.view = sl_mat34_identity();
    vd.camera.projection = sl_mat44_identity();
    vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    vd.clear_color = {0.0f, 0.0f, 0.0f, 1.0f};
    vd.clear_depth = 1.0f;
    for (uint32_t pass = 0; pass < 2; ++pass) {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        const sl_view view = sl_frame_view(frame, &vd);
        REQUIRE(view.id != 0);
        const sl_mat34 still = sl_mat34_identity();
        const sl_xform xf = sl_xform_set(frame, 1, &still, 0);
        REQUIRE(xf.id != 0);
        sl_texture_binding binding{};
        binding.texture = page;
        binding.sampler.wrap_u = SL_WRAP_CLAMP;
        binding.sampler.wrap_v = SL_WRAP_CLAMP;
        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.xforms = &xf;
        d.xform_count = 1;
        d.color = {1, 1, 1, 1};
        d.cls = SL_DRAW_CLASS_WORLD;
        d.textures = &binding;
        d.texture_count = 1;
        d.combiner_params = &params;
        REQUIRE_EQ(sl_frame_draw(frame, view, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    }
    CutoutPicture out;
    REQUIRE_EQ(sl_render_get_samples(&out.samples), SL_OK);
    out.pixels.resize(size_t{cutout_target} * cutout_target * 4);
    REQUIRE_EQ(sl_render_read_pixels(out.pixels.data(), out.pixels.size(), 0), SL_OK);
    return out;
}

TEST_CASE("material lowering: smoothed cutouts by numbers") {
    // The alpha at a pixel's center, 0 to 255, the slope it climbs at across one pixel, and the test's threshold.
    const auto alpha_at = [](uint32_t px, uint32_t py) {
        const double along = px + 0.5 + 0.25 * (py + 0.5 - 32.0);
        return 255.0 * std::clamp((along - 28.0) / 8.0, 0.0, 1.0);
    };
    const double slope = 255.0 / 8.0 * std::sqrt(1.0 + 0.25 * 0.25), threshold = cutout_reference + 0.5;
    // The fewest and the most of n samples a pixel of alpha a may cover: the share of the pixel inside the edge, half
    // and how far the alpha is over the threshold along its slope, rounded to the nearest count, with the alpha taken
    // within a step and a half, as the sampler's and the combiner's steps leave it, and the slope within a twentieth.
    const auto counts = [&](double a, uint32_t n) {
        double low = 1.0, high = 0.0;
        for (const double da : {-1.5, 1.5})
            for (const double ds : {0.95, 1.05}) {
                const double share = std::clamp((a + da - threshold) / (slope * ds) + 0.5, 0.0, 1.0);
                low = std::min(low, share);
                high = std::max(high, share);
            }
        return std::pair{static_cast<uint32_t>(low * n + 0.5), static_cast<uint32_t>(high * n + 0.5)};
    };
    const auto pixel = [](const CutoutPicture& p, uint32_t px, uint32_t py) {
        return &p.pixels[(size_t{py} * cutout_target + px) * 4];
    };
    for (const bool floats : {false, true}) {
        const char* const math = floats ? "floats" : "GX's steps";
        for (const uint32_t n : {4u, 2u, 8u}) {
            const CutoutPicture smoothed = draw_cutout(floats, n, true, Cutout::opaque);
            if (smoothed.samples != n) {
                std::printf("  %s: the device gives %u samples a pixel for %u: skipped\n", math, smoothed.samples, n);
                continue;
            }
            const CutoutPicture plain = draw_cutout(floats, n, false, Cutout::opaque);
            REQUIRE_EQ(plain.samples, n);
            // Smoothed, each pixel is white over the share of its samples the edge covers, and the clear's black
            // over the rest. Unsmoothed, each is whole, as its alpha passes the test.
            uint32_t off = 0, hard = 0, one_count = 0;
            std::array<uint32_t, 9> covered{};
            for (uint32_t py = 0; py < cutout_target; ++py)
                for (uint32_t px = 0; px < cutout_target; ++px) {
                    const double a = alpha_at(px, py);
                    const auto [fewest, most] = counts(a, n);
                    one_count += fewest == most;
                    const uint8_t* const got = pixel(smoothed, px, py);
                    bool fits = false;
                    for (uint32_t count = fewest; count <= most && !fits; ++count) {
                        const int want = static_cast<int>(std::lround(255.0 * count / n));
                        fits = std::abs(int{got[0]} - want) <= 1 && std::abs(int{got[1]} - want) <= 1 &&
                               std::abs(int{got[2]} - want) <= 1;
                        covered[count] += fits;
                    }
                    if (!fits && off++ < 4)
                        std::printf("  %s, %u samples, pixel (%u, %u) of alpha %.2f: %u %u %u, for %u to %u samples\n",
                                    math, n, px, py, a, got[0], got[1], got[2], fewest, most);
                    const uint8_t* const was = pixel(plain, px, py);
                    const uint8_t whole = a > threshold ? 255 : 0;
                    const bool decided =
                        std::abs(a - threshold) <= 2.0 ? was[0] == 0 || was[0] == 255 : was[0] == whole;
                    if (!(decided && was[1] == was[0] && was[2] == was[0]) && hard++ < 4)
                        std::printf("  %s, %u samples, unsmoothed pixel (%u, %u) of alpha %.2f: %u %u %u\n", math, n,
                                    px, py, a, was[0], was[1], was[2]);
                }
            uint32_t partial = 0;
            for (uint32_t count = 1; count < n; ++count)
                partial += covered[count];
            std::printf("  %s, %u samples: %u pixels partly covered, %u of %u with one count to fit\n", math, n,
                        partial, one_count, cutout_target * cutout_target);
            CHECK_EQ(off, 0u);
            CHECK_EQ(hard, 0u);
            // One pixel of three rows in four is partly covered: 48, at a quarter, a half and three quarters of 4.
            CHECK(partial >= (n == 2 ? 12u : 40u));
            if (n == 4) {
                CHECK(covered[1] >= 12);
                CHECK(covered[2] >= 12);
                CHECK(covered[3] >= 12);
            }
        }
        // At one sample a pixel the setting changes nothing; nor does it for a blended draw or one of early depth.
        CHECK(draw_cutout(floats, 1, true, Cutout::opaque).pixels ==
              draw_cutout(floats, 1, false, Cutout::opaque).pixels);
        for (const Cutout kind : {Cutout::blended, Cutout::early_depth})
            CHECK(draw_cutout(floats, 4, true, kind).pixels == draw_cutout(floats, 4, false, kind).pixels);
    }
}

TEST_CASE("material lowering: random combiners of every feature") { compare("random", cells(256, 0x16C09)); }

// ---- In floats ------------------------------------------------------------------------------------------------------

TEST_CASE("material lowering in floats: random combiners, clamped") {
    // Every input, operation, bias and scale, the swap tables and konst and the fog's kinds, with no alpha test or
    // cutoff, whose edges move: what the floats change is the colors' last levels. A few channels are further
    // apart: the furthest where a range table's k is near 0 and multiplies the depth's last bit, the rest where
    // stages' scales of 2 and 4 multiply a level's difference.
    const std::vector<Cell> list = cells(256, 0x16D01, [](Cell& c, uint32_t, Rng& rng) {
        fit_floats(c, rng);
        c.combiner.alpha_test = 0;
        c.cutoff = 0.0f;
    });
    compare_floats("random in floats", list, 4, 500, 0.25);
}

TEST_CASE("material lowering in floats: the alpha test about its reference") {
    // Each first compare under each operation, the last stage's alpha a konst a level below the first reference, at
    // it or a level above, the second reference random: the same pixels as GX's steps, as the color is a konst too.
    const std::vector<Cell> list = cells(8 * 4 * 3, 0x16D02, [](Cell& c, uint32_t i, Rng& rng) {
        fit_floats(c, rng);
        sl_combiner_desc& k = c.combiner;
        k.stage_count = 1;
        sl_combiner_stage& s = k.stages[0];
        s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, 0, 0, 1, 0};
        s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, 0, 0, 1, 0};
        s.konst_color = SL_KCSEL_K0;
        s.konst_alpha = SL_KCSEL_K0_A;
        const auto reference = static_cast<uint8_t>(1 + rng.below(254));
        c.params.konst[0][3] = static_cast<int16_t>(reference + static_cast<int>(i / 32) - 1);
        k.alpha_test = 1;
        k.alpha_comp[0] = static_cast<uint8_t>(i % 8);
        k.alpha_ref[0] = reference;
        k.alpha_op = static_cast<uint8_t>(i / 8 % 4);
        k.fog = SL_FOG_NONE;
        c.cutoff = 0.0f;
        c.blend = SL_BLEND_OPAQUE;
        c.kind = Kind::mesh;
    });
    compare_floats("alpha test in floats", list, 0, 0, 0.0);
}

TEST_CASE("material lowering: every variant") {
    // Each kind of draw: meshes, frame meshes (blended), meshes with joints (skinned), points and particles, with
    // motion vectors and without; then at four samples, where the GPU resolves the depth color.
    const auto kinds = [](Cell& c, uint32_t i, Rng&) {
        static const Kind all[] = {Kind::mesh, Kind::frame_mesh, Kind::skinned, Kind::points, Kind::particles};
        c.kind = all[i % 5];
        if (i / 5 % 4 == 0)
            c.blend = SL_BLEND_OPAQUE; // writes motion
        c.combiner.early_depth = static_cast<uint8_t>(i / 5 % 3 == 1);
        c.combiner.depth_texture = static_cast<uint8_t>(i / 5 % 3 == 2 ? 1 + i / 15 % 2 : 0);
    };
    const std::vector<Cell> list = cells(160, 0x16C0A, kinds);
    Options motion;
    motion.motion = true;
    const Variants moved = compare("variants with motion vectors", list, motion);
    Options sampled;
    sampled.samples = 4;
    const Variants resolved = compare("variants at four samples", list, sampled);
    for (const Variants& v : {moved, resolved}) {
        CHECK(v.particles > 0);
        CHECK(v.skinned > 0);
        CHECK(v.blended > 0);
        CHECK(v.points > 0);
        CHECK(v.combiner[render::combiner_plain] > 0);
        CHECK(v.combiner[render::combiner_early_depth] > 0);
        CHECK(v.combiner[render::combiner_writes_depth] > 0);
    }
    CHECK(moved.motion > 0);
    CHECK(resolved.depth_color > 0);
}

// The largest record a combiner makes, through the sink: the writer's time beside the sink's wait for its pipeline,
// which is the lowering and the driver's compile.
TEST_CASE("material lowering: the largest record's lowering and compile") {
    std::vector<Cell> list = cells(1, 0x16C0B, [](Cell& c, uint32_t, Rng& rng) {
        sl_combiner_desc& k = c.combiner;
        k.stage_count = SL_COMBINER_MAX_STAGES;
        k.indirect_count = SL_COMBINER_MAX_INDIRECTS;
        for (uint32_t i = 0; i < SL_COMBINER_MAX_STAGES; ++i) {
            sl_combiner_stage& s = k.stages[i];
            s.color = random_unit(rng, 16);
            s.alpha = random_unit(rng, 8);
            s.color.op = s.alpha.op = SL_TEV_ADD;
            s.texture = static_cast<uint8_t>(i % SL_DRAW_MAX_TEXTURES);
            s.texcoord = static_cast<uint8_t>(i % 8);
            random_stage_indirect(rng, s.indirect);
            s.indirect.matrix = static_cast<uint8_t>(1 + i % 3);
        }
        k.texgen_count = SL_COMBINER_MAX_TEXGENS;
        for (uint32_t n = 0; n < SL_COMBINER_MAX_TEXGENS; ++n) {
            k.texgens[n] = {SL_TEXGEN_MATRIX, static_cast<uint8_t>(SL_TEXGEN_FROM_TEXCOORD0 + n), 1, 1, 1, 0};
            if (n == 7)
                k.texgens[n] = {SL_TEXGEN_EMBOSS, 6, 0, 0, 0, 3};
        }
        k.channel_count = 2;
        for (sl_combiner_lighting& l : k.lighting)
            l = {1, 1, 0, 0xFF, SL_DIFFUSE_CLAMP, SL_ATTENUATION_SPOT};
        k.alpha_test = 1;
        k.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
        k.alpha_comp[1] = SL_ALPHA_COMPARE_LESS;
        k.alpha_op = SL_AOP_XOR;
        k.fog = SL_FOG_EXP2;
        k.fog_range = 1;
        k.output = SL_COMBINER_OUTPUT_RGBA6_DITHER;
        k.depth_texture = SL_COMBINER_DEPTH_TEXTURE_ADD;
        k.depth_format = SL_COMBINER_DEPTH_Z24X8;
        c.kind = Kind::mesh;
        c.attributes = every_attribute;
        c.light_count = SL_COMBINER_MAX_LIGHTS;
        for (uint32_t n = 0; n < SL_COMBINER_MAX_LIGHTS; ++n)
            c.lights[n] = static_cast<uint8_t>(1 + n);
    });
    // Drawn natively with the shader wait on, the first present waits for the pipeline: from the hook's call, before
    // the lowering, to that present's return is the sink's lowering and the driver's compile, and a frame's drawing.
    const Drawn native = draw_cells(list, Options{}, true);
    REQUIRE_EQ(native.lowered.size(), size_t{1});
    const double sink = std::chrono::duration<double, std::milli>(native.first_present - native.began[0]).count();
    render::Specialization record;
    render::ShaderVariant variant{};
    REQUIRE(render::parse_native(native.lowered[0].c_str(), &record, &variant));
    std::vector<double> times;
    size_t vertex = 0, fragment = 0;
    for (int k = 0; k < 41; ++k) {
        render::LoweredShaders shaders;
        const auto t0 = std::chrono::steady_clock::now();
        REQUIRE_EQ(render::lower_material(record, variant, &shaders, nullptr), SL_OK);
        times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        vertex = shaders.vertex.words.size();
        fragment = shaders.fragment.words.size();
    }
    std::sort(times.begin(), times.end());
    std::printf("  largest record: vertex %zu and fragment %zu words; the writer %.3f ms (median), the sink's "
                "lowering, compile and first frame %.3f ms\n",
                vertex, fragment, times[times.size() / 2], sink);
    compare("the largest record", list);
}

TEST_CASE("material lowering: overhead, culling, fill nuance and relief regressions") {
    // End-to-end GPU regressions for: (1) overhead moving world objects casting down onto steep angled prelit ramps
    // across shadow maps and rays, (2) single-sided closed doors turned from a rear key light casting no phantom
    // shadows, (3) secondary fill lights and local lamps softening shadow intensity, and (4) magnified high-contrast
    // panels under made normals keeping smooth interiors free of diagonal ghost tiling while preserving bevel relief.
    const sl_view_desc vd = shadow_view();
    const size_t frame_bytes = size_t{shadow_target} * shadow_target * 4;
    const auto capture = [&]() {
        std::vector<uint8_t> out(frame_bytes);
        REQUIRE_EQ(sl_render_read_pixels(out.data(), out.size(), 0), SL_OK);
        return out;
    };
    const auto make_combiner = [](bool lit_channel, bool textured) {
        sl_combiner_desc combiner{};
        combiner.stage_count = 1;
        for (uint8_t t = 0; t < 4; ++t)
            for (uint8_t c = 0; c < 4; ++c)
                combiner.swap[t][c] = c;
        sl_combiner_stage& st = combiner.stages[0];
        st.konst_color = SL_KCSEL_K0;
        st.konst_alpha = SL_KCSEL_K0_A;
        st.color = {SL_CC_ZERO,
                    textured ? SL_CC_TEXC : SL_CC_ZERO,
                    textured ? SL_CC_RASC : SL_CC_ZERO,
                    textured ? SL_CC_ZERO : SL_CC_RASC,
                    SL_TEV_ADD,
                    SL_TB_ZERO,
                    SL_CS_SCALE_1,
                    1,
                    SL_TEVPREV};
        st.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                    SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        st.texture = textured ? 0 : SL_COMBINER_NO_TEXTURE;
        st.texcoord = 0;
        st.channel = SL_COLOR0A0;
        combiner.channel_count = 1;
        if (lit_channel) {
            combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                    3, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
        } else {
            combiner.lighting[0] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                    0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
        }
        combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                                0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
        if (textured) {
            combiner.texgen_count = 1;
            combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_TEXCOORD0, 0, 0, 0, 0};
        }
        return combiner;
    };

    // (1) Overhead moving prelit ship casting down onto a steep 70-degree prelit ramp across LOW, MEDIUM, HIGH, RAYS.
    {
        const Library library(nullptr);
        sl_init_desc init{};
        init.app_name = "gpu-regressions-overhead";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = shadow_target;
        desc.height = shadow_target;
        desc.pipeline_cache = "";
        desc.flags = SL_RENDER_RAY_SCENE;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);

        // 70-degree sloped ramp facing the camera around (0, -h, -h): normal (0, cos 70°, sin 70°).
        const double w = 24.0;
        const double h = w * tip;
        const double c70 = std::cos(70.0 * 3.14159265358979323846 / 180.0);
        const double s70 = std::sin(70.0 * 3.14159265358979323846 / 180.0);
        // Plane through (0, 0, 0) with tangent (0, -s70, c70), placed at (0, -h, -h).
        const float half = 40.0f;
        const float ramp_v[4][3] = {{-half, static_cast<float>(half * s70), static_cast<float>(-half * c70)},
                                    {half, static_cast<float>(half * s70), static_cast<float>(-half * c70)},
                                    {half, static_cast<float>(-half * s70), static_cast<float>(half * c70)},
                                    {-half, static_cast<float>(-half * s70), static_cast<float>(half * c70)}};
        const uint16_t qidx[6] = {0, 1, 2, 0, 2, 3};
        const sl_vertex_attribute pos_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = 12;
        md.attributes = pos_attr;
        md.attribute_count = 1;
        md.index_count = 6;
        md.index_format = SL_INDEX_U16;
        md.primitive = SL_PRIMITIVE_TRIANGLES;
        md.vertices = ramp_v;
        md.indices = qidx;
        const sl_mesh ramp_mesh = sl_mesh_create(&md);
        REQUIRE(ramp_mesh.id != 0);

        float cube[8][3];
        for (uint32_t v = 0; v < 8; ++v) {
            cube[v][0] = static_cast<float>((v & 1) ^ ((v >> 1) & 1));
            cube[v][1] = static_cast<float>((v >> 1) & 1);
            cube[v][2] = static_cast<float>((v >> 2) & 1);
        }
        const uint16_t cidx[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                   3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
        sl_mesh_desc cd = md;
        cd.vertex_count = 8;
        cd.index_count = 36;
        cd.vertices = cube;
        cd.indices = cidx;
        const sl_mesh ship_mesh = sl_mesh_create(&cd);
        REQUIRE(ship_mesh.id != 0);

        const sl_combiner_desc prelit_comb = make_combiner(false, false);
        sl_material_desc mat{};
        mat.cull = SL_CULL_NONE;
        mat.combiner = &prelit_comb;
        const sl_material prelit_mat = sl_material_create(&mat);
        REQUIRE(prelit_mat.id != 0);

        sl_combiner_params p{};
        for (uint32_t k = 0; k < 4; ++k)
            p.material[0][k] = prelit_color[k];
        sl_combiner_params ship_p{};
        for (uint32_t k = 0; k < 4; ++k)
            ship_p.material[0][k] = 180;

        const std::vector<sl_shadows> levels = {SL_SHADOWS_LOW, SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH, SL_SHADOWS_RAYS};
        auto draw_ship_scene = [&](sl_shadows level) {
            REQUIRE_EQ(sl_render_set_shadows(level), SL_OK);
            std::vector<uint8_t> px;
            // Draw 4 frames with the ship flying overhead above the camera (y = +8 > 2.5 * world_meter_) so it is
            // classified as a moving overhead world object and passes across the sun ray onto the 70-degree ramp.
            for (uint32_t f = 0; f < 4; ++f) {
                sl_frame* frame = sl_frame_begin();
                REQUIRE(frame != nullptr);
                const sl_view view = sl_frame_view(frame, &vd);
                if (f == 0)
                    REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
                const sl_mat34 ramp_at = translation(0.0f, static_cast<float>(-h), static_cast<float>(-h));
                const sl_xform ramp_xf = sl_xform_set(frame, 0xB00u, &ramp_at, 0);
                const double ship_x = -0.6 + 0.2 * f;
                const double lo[3] = {ship_x - 3.5, 6.0, -h - 3.5}, hi[3] = {ship_x + 3.5, 9.0, -h + 3.5};
                const sl_mat34 ship_at = span(lo, hi);
                const sl_xform ship_xf = sl_xform_set(frame, 0xB01u, &ship_at, 0);
                const sl_mat34 key_at = translation(0.0f, 1e5f, 0.0f);
                const sl_xform key_xf = sl_xform_set(frame, 0xB02u, &key_at, 0);
                const sl_light_desc key_desc = {.xform = key_xf,
                                                .color = {key_color, key_color, key_color, 255},
                                                .angle_attenuation = {1, 0, 0},
                                                .distance_attenuation = {1, 0, 0}};
                REQUIRE(sl_frame_light(frame, &key_desc).id != 0);

                sl_draw_desc ramp_d{};
                ramp_d.mesh = ramp_mesh;
                ramp_d.material = prelit_mat;
                ramp_d.xforms = &ramp_xf;
                ramp_d.xform_count = 1;
                ramp_d.color = {1, 1, 1, 1};
                ramp_d.cls = SL_DRAW_CLASS_WORLD;
                ramp_d.combiner_params = &p;
                REQUIRE_EQ(sl_frame_draw(frame, view, &ramp_d), SL_OK);

                sl_draw_desc ship_d{};
                ship_d.mesh = ship_mesh;
                ship_d.material = prelit_mat;
                ship_d.xforms = &ship_xf;
                ship_d.xform_count = 1;
                ship_d.color = {1, 1, 1, 1};
                ship_d.cls = SL_DRAW_CLASS_WORLD;
                ship_d.combiner_params = &ship_p;
                REQUIRE_EQ(sl_frame_draw(frame, view, &ship_d), SL_OK);

                REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
                if (f == 3)
                    px = capture();
            }
            return px;
        };
        const std::vector<uint8_t> off = draw_ship_scene(SL_SHADOWS_OFF);
        for (const sl_shadows level : levels) {
            const std::vector<uint8_t> got = draw_ship_scene(level);
            uint32_t darkened = 0;
            for (size_t i = 0; i + 3 < got.size(); i += 4)
                if (got[i] < off[i] && got[i + 1] < off[i + 1])
                    ++darkened;
            std::printf("  overhead ship on 70° ramp, level %u: %u pixels shadowed\n", unsigned{level}, darkened);
            CHECK(darkened >= 64);
        }
    }

    // (2) Single-sided closed door (SL_CULL_BACK) facing the camera away from a rear key light casts no phantom shadow.
    {
        const Library library(nullptr);
        sl_init_desc init{};
        init.app_name = "gpu-regressions-door";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = shadow_target;
        desc.height = shadow_target;
        desc.pipeline_cache = "";
        desc.flags = SL_RENDER_RAY_SCENE;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL), SL_OK);

        const double w = 24.0;
        const double h = w * tip;
        const float floor_v[4][3] = {{-40, 0, 10}, {40, 0, 10}, {40, 0, -40}, {-40, 0, -40}};
        const uint16_t qidx[6] = {0, 1, 2, 0, 2, 3};
        const sl_vertex_attribute pos_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = 12;
        md.attributes = pos_attr;
        md.attribute_count = 1;
        md.index_count = 6;
        md.index_format = SL_INDEX_U16;
        md.primitive = SL_PRIMITIVE_TRIANGLES;
        md.vertices = floor_v;
        md.indices = qidx;
        const sl_mesh floor_mesh = sl_mesh_create(&md);
        REQUIRE(floor_mesh.id != 0);

        // Vertical door quad at z = 0 with CCW winding facing +z (toward the camera, away from rear sun at -z).
        struct Vtx {
            float pos[3], nrm[3];
        };
        const sl_vertex_attribute pn_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
        const Vtx door_v[4] = {{{-4.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                               {{4.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                               {{4.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 1.0f}},
                               {{-4.0f, 6.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}};
        sl_mesh_desc dd = md;
        dd.vertex_stride = sizeof(Vtx);
        dd.attributes = pn_attr;
        dd.attribute_count = 2;
        dd.vertices = door_v;
        const sl_mesh door_mesh = sl_mesh_create(&dd);
        REQUIRE(door_mesh.id != 0);

        const sl_combiner_desc prelit_comb = make_combiner(false, false);
        const sl_combiner_desc lit_comb = make_combiner(true, false);
        sl_material_desc fmat{};
        fmat.cull = SL_CULL_NONE;
        fmat.combiner = &prelit_comb;
        const sl_material floor_mat = sl_material_create(&fmat);
        sl_material_desc dmat{};
        dmat.cull = SL_CULL_BACK;
        dmat.combiner = &lit_comb;
        const sl_material door_mat = sl_material_create(&dmat);
        REQUIRE((floor_mat.id && door_mat.id));

        sl_combiner_params fp{}, dp{};
        for (uint32_t k = 0; k < 4; ++k) {
            fp.material[0][k] = prelit_color[k];
            dp.ambient[0][k] = 40;
            dp.material[0][k] = 200;
        }
        auto draw_door_scene = [&](sl_shadows level) {
            REQUIRE_EQ(sl_render_set_shadows(level), SL_OK);
            std::vector<uint8_t> px;
            for (uint32_t f = 0; f < 3; ++f) {
                sl_frame* frame = sl_frame_begin();
                REQUIRE(frame != nullptr);
                const sl_view view = sl_frame_view(frame, &vd);
                if (f == 0)
                    REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
                const sl_mat34 floor_at = translation(0.0f, static_cast<float>(-h), 0.0f);
                const sl_xform floor_xf = sl_xform_set(frame, 0xC00u, &floor_at, 0);
                // Door stands upright at z = -h - 2, facing +z toward the camera; key light shines from behind (-z,
                // +y).
                const sl_mat34 door_at = translation(0.0f, static_cast<float>(-h), static_cast<float>(-h - 2.0));
                const sl_xform door_xf = sl_xform_set(frame, 0xC01u, &door_at, 0);
                const sl_mat34 key_at =
                    translation(0.0f, static_cast<float>(tip * 1e5), static_cast<float>(-tip * 1e5));
                const sl_xform key_xf = sl_xform_set(frame, 0xC02u, &key_at, 0);
                const sl_light_desc key_desc = {.xform = key_xf,
                                                .color = {key_color, key_color, key_color, 255},
                                                .angle_attenuation = {1, 0, 0},
                                                .distance_attenuation = {1, 0, 0}};
                const sl_light key_l = sl_frame_light(frame, &key_desc);
                REQUIRE(key_l.id != 0);

                sl_draw_desc fd{};
                fd.mesh = floor_mesh;
                fd.material = floor_mat;
                fd.xforms = &floor_xf;
                fd.xform_count = 1;
                fd.color = {1, 1, 1, 1};
                fd.cls = SL_DRAW_CLASS_WORLD;
                fd.combiner_params = &fp;
                REQUIRE_EQ(sl_frame_draw(frame, view, &fd), SL_OK);

                sl_draw_desc ddraw{};
                ddraw.mesh = door_mesh;
                ddraw.material = door_mat;
                ddraw.xforms = &door_xf;
                ddraw.xform_count = 1;
                ddraw.color = {1, 1, 1, 1};
                ddraw.cls = SL_DRAW_CLASS_WORLD;
                ddraw.combiner_params = &dp;
                ddraw.lights = &key_l;
                ddraw.light_count = 1;
                REQUIRE_EQ(sl_frame_draw(frame, view, &ddraw), SL_OK);

                REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
                if (f == 2)
                    px = capture();
            }
            return px;
        };
        const std::vector<uint8_t> off = draw_door_scene(SL_SHADOWS_OFF);
        for (const sl_shadows level : {SL_SHADOWS_MEDIUM, SL_SHADOWS_HIGH, SL_SHADOWS_RAYS}) {
            const std::vector<uint8_t> got = draw_door_scene(level);
            uint32_t phantom = 0;
            for (size_t i = 0; i + 3 < got.size(); i += 4)
                if (std::memcmp(&got[i], &off[i], 4) != 0)
                    ++phantom;
            std::printf("  back-facing closed door, level %u: %u phantom shadow pixels\n", unsigned{level}, phantom);
            CHECK_EQ(phantom, 0u);
        }
    }

    // (3) Shadow intensity nuance: secondary fill light and local added light each soften shadows over key-light-only.
    {
        const Library library(nullptr);
        sl_init_desc init{};
        init.app_name = "gpu-regressions-fill";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = shadow_target;
        desc.height = shadow_target;
        desc.pipeline_cache = "";
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);
        REQUIRE_EQ(sl_render_set_lighting(SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED), SL_OK);
        REQUIRE_EQ(sl_render_set_shadows(SL_SHADOWS_MEDIUM), SL_OK);

        const double w = 24.0;
        const double h = w * tip;
        struct Vtx {
            float pos[3], nrm[3];
        };
        const sl_vertex_attribute pn_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12}};
        const sl_vertex_attribute pos_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0}};
        const float floor_v[4][3] = {{-40, 0, 10}, {40, 0, 10}, {40, 0, -40}, {-40, 0, -40}};
        const uint16_t qidx[6] = {0, 1, 2, 0, 2, 3};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = 12;
        md.attributes = pos_attr;
        md.attribute_count = 1;
        md.index_count = 6;
        md.index_format = SL_INDEX_U16;
        md.primitive = SL_PRIMITIVE_TRIANGLES;
        md.vertices = floor_v;
        md.indices = qidx;
        const sl_mesh floor_mesh = sl_mesh_create(&md);

        float cube[8][3];
        for (uint32_t v = 0; v < 8; ++v) {
            cube[v][0] = static_cast<float>((v & 1) ^ ((v >> 1) & 1));
            cube[v][1] = static_cast<float>((v >> 1) & 1);
            cube[v][2] = static_cast<float>((v >> 2) & 1);
        }
        const uint16_t cidx[36] = {0, 1, 2, 0, 2, 3, 4, 6, 5, 4, 7, 6, 0, 4, 5, 0, 5, 1,
                                   3, 2, 6, 3, 6, 7, 0, 3, 7, 0, 7, 4, 1, 5, 6, 1, 6, 2};
        Vtx lit_cube[8];
        for (uint32_t v = 0; v < 8; ++v)
            lit_cube[v] = {{cube[v][0], cube[v][1], cube[v][2]}, {0, 1, 0}};
        sl_mesh_desc cd = md;
        cd.vertex_count = 8;
        cd.vertex_stride = sizeof(Vtx);
        cd.attributes = pn_attr;
        cd.attribute_count = 2;
        cd.index_count = 36;
        cd.vertices = lit_cube;
        cd.indices = cidx;
        const sl_mesh char_mesh = sl_mesh_create(&cd);

        const uint8_t lamp_px[8] = {255, 220, 160, 255, 255, 220, 160, 255};
        sl_texture_desc ld{};
        ld.width = 2;
        ld.height = 1;
        ld.format = SL_TEXTURE_RGBA8;
        ld.data = lamp_px;
        const sl_texture lamp_tex = sl_texture_create(&ld);
        sl_texture_binding lamp_bind{};
        lamp_bind.texture = lamp_tex;

        const sl_combiner_desc prelit_comb = make_combiner(false, false);
        const sl_combiner_desc lit_comb = make_combiner(true, false);
        sl_material_desc fmat{};
        fmat.cull = SL_CULL_NONE;
        fmat.combiner = &prelit_comb;
        const sl_material floor_mat = sl_material_create(&fmat);
        sl_material_desc cmat{};
        cmat.cull = SL_CULL_NONE;
        cmat.combiner = &lit_comb;
        const sl_material char_mat = sl_material_create(&cmat);
        sl_material_desc lmat{};
        lmat.cull = SL_CULL_NONE;
        lmat.flags = SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_DEPTH_WRITE;
        const sl_material lamp_mat = sl_material_create(&lmat);

        sl_combiner_params fp{}, cp{};
        for (uint32_t k = 0; k < 4; ++k) {
            fp.material[0][k] = prelit_color[k];
            cp.ambient[0][k] = 10;
            cp.material[0][k] = 255;
        }
        auto draw_nuance = [&](bool add_fill, bool add_lamp) {
            std::vector<uint8_t> px;
            for (uint32_t f = 0; f < 3; ++f) {
                sl_frame* frame = sl_frame_begin();
                const sl_view view = sl_frame_view(frame, &vd);
                if (f == 0)
                    REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
                const sl_mat34 floor_at = translation(0.0f, static_cast<float>(-h), 0.0f);
                const sl_xform floor_xf = sl_xform_set(frame, 0xD00u, &floor_at, 0);
                const double lo[3] = {-2.0, -h + 4.0, -h - 2.0}, hi[3] = {2.0, -h + 8.0, -h + 2.0};
                const sl_mat34 char_at = span(lo, hi);
                const sl_xform char_xf = sl_xform_set(frame, 0xD01u, &char_at, 0);
                const sl_mat34 key_at = translation(0.0f, 1e5f, 0.0f);
                const sl_xform key_xf = sl_xform_set(frame, 0xD02u, &key_at, 0);
                const sl_mat34 fill_at = translation(-1e5f, 0.5e5f, 0.0f);
                const sl_xform fill_xf = sl_xform_set(frame, 0xD03u, &fill_at, 0);
                const sl_mat34 lamp_at = translation(2.5f, static_cast<float>(-h + 1.5), static_cast<float>(-h));
                const sl_xform lamp_xf = sl_xform_set(frame, 0xD04u, &lamp_at, 0);
                const sl_light_desc key_desc = {.xform = key_xf,
                                                .color = {200, 200, 200, 255},
                                                .angle_attenuation = {1, 0, 0},
                                                .distance_attenuation = {1, 0, 0}};
                const sl_light_desc fill_desc = {.xform = fill_xf,
                                                 .color = {160, 160, 160, 255},
                                                 .angle_attenuation = {1, 0, 0},
                                                 .distance_attenuation = {1, 0, 0}};
                const sl_light lights[2] = {sl_frame_light(frame, &key_desc), sl_frame_light(frame, &fill_desc)};

                sl_draw_desc fd{};
                fd.mesh = floor_mesh;
                fd.material = floor_mat;
                fd.xforms = &floor_xf;
                fd.xform_count = 1;
                fd.color = {1, 1, 1, 1};
                fd.cls = SL_DRAW_CLASS_WORLD;
                fd.combiner_params = &fp;
                REQUIRE_EQ(sl_frame_draw(frame, view, &fd), SL_OK);

                sl_draw_desc cdw{};
                cdw.mesh = char_mesh;
                cdw.material = char_mat;
                cdw.xforms = &char_xf;
                cdw.xform_count = 1;
                cdw.color = {1, 1, 1, 1};
                cdw.cls = SL_DRAW_CLASS_CHARACTER;
                cdw.combiner_params = &cp;
                cdw.lights = lights;
                cdw.light_count = add_fill ? 2u : 1u;
                REQUIRE_EQ(sl_frame_draw(frame, view, &cdw), SL_OK);

                if (add_lamp) {
                    sl_draw_desc lw{};
                    lw.mesh = char_mesh;
                    lw.material = lamp_mat;
                    lw.xforms = &lamp_xf;
                    lw.xform_count = 1;
                    lw.color = {1, 1, 1, 1};
                    lw.cls = SL_DRAW_CLASS_WORLD;
                    lw.flags = SL_DRAW_GIVES_LIGHT;
                    lw.textures = &lamp_bind;
                    lw.texture_count = 1;
                    REQUIRE_EQ(sl_frame_draw(frame, view, &lw), SL_OK);
                }
                REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
                if (f == 2)
                    px = capture();
            }
            return px;
        };
        const std::vector<uint8_t> key_only = draw_nuance(false, false);
        const std::vector<uint8_t> with_fill = draw_nuance(true, false);
        const std::vector<uint8_t> with_lamp = draw_nuance(false, true);
        // Center pixel of the character's overhead shadow on the floor is near (64, 64), where key_only < prelit_color.
        uint32_t shadow_px = 0;
        uint64_t sum_key = 0, sum_fill = 0, sum_lamp = 0;
        int min_red_key = 255;
        for (uint32_t py = 58; py <= 70; ++py) {
            for (uint32_t px = 58; px <= 70; ++px) {
                const size_t at = (size_t{py} * shadow_target + px) * 4;
                if (key_only[at] < 160 && key_only[at + 1] < 130) {
                    ++shadow_px;
                    sum_key += uint64_t{key_only[at]} + key_only[at + 1] + key_only[at + 2];
                    sum_fill += uint64_t{with_fill[at]} + with_fill[at + 1] + with_fill[at + 2];
                    sum_lamp += uint64_t{with_lamp[at]} + with_lamp[at + 1] + with_lamp[at + 2];
                    min_red_key = std::min(min_red_key, int{key_only[at]});
                }
            }
        }
        std::printf("  shadow intensity nuance (%u deep px): min_r %d, sum key %llu, fill %llu, lamp %llu\n", shadow_px,
                    min_red_key, static_cast<unsigned long long>(sum_key), static_cast<unsigned long long>(sum_fill),
                    static_cast<unsigned long long>(sum_lamp));
        CHECK(shadow_px >= 16);
        CHECK(min_red_key >= 80); // capped linear-light shadow never crushes to pitch black
        CHECK(sum_fill > sum_key);
        CHECK(sum_lamp > sum_key);
    }

    // (4) Magnified high-contrast striped sci-fi panel under made normals: smooth panel interior stays free of
    // diagonal ghost tiling while true seam edges still receive relief bevel shading.
    {
        const Library library(nullptr);
        sl_init_desc init{};
        init.app_name = "gpu-regressions-relief";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.backend = SL_GPU_BACKEND_SDLGPU;
        desc.width = shadow_target;
        desc.height = shadow_target;
        desc.pipeline_cache = "";
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        REQUIRE_EQ(sl_render_set_shader_wait(1), SL_OK);
        REQUIRE_EQ(sl_render_set_specialized_shaders(1), SL_OK);

        // 64x64 high-contrast rail texture: dark grooves + bright yellow trim bands on the left/right edges (making
        // texture roughness high), and a completely smooth uniform silver panel across the center (x in [20, 44]).
        std::vector<uint8_t> rail_px(64u * 64u * 4u, 255u);
        for (uint32_t y = 0; y < 64; ++y) {
            for (uint32_t x = 0; x < 64; ++x) {
                const size_t at = (size_t{y} * 64u + x) * 4u;
                uint8_t r = 150, g = 150, b = 155;
                if (x < 12 || x >= 52) {
                    const bool lamp_band = (y % 16) < 8;
                    r = lamp_band ? 245 : 30;
                    g = lamp_band ? 225 : 30;
                    b = lamp_band ? 40 : 35;
                } else if (x < 16 || x >= 48) {
                    r = g = b = 45; // dark panel seam border
                }
                rail_px[at] = r;
                rail_px[at + 1] = g;
                rail_px[at + 2] = b;
                rail_px[at + 3] = 255;
            }
        }
        sl_texture_desc td{};
        td.width = 64;
        td.height = 64;
        td.format = SL_TEXTURE_RGBA8;
        td.data = rail_px.data();
        const sl_texture rail_tex = sl_texture_create(&td);
        sl_texture_binding rail_bind{};
        rail_bind.texture = rail_tex;
        rail_bind.sampler.wrap_u = rail_bind.sampler.wrap_v = SL_WRAP_REPEAT;
        rail_bind.sampler.min_filter = rail_bind.sampler.mag_filter = SL_FILTER_LINEAR;

        // Magnified quad filling the view: UV [0.1, 0.9] x [0.1, 0.9] across 128px (~2.5x texel magnification).
        struct UVtx {
            float pos[3], uv[2];
        };
        const sl_vertex_attribute uv_attr[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                               {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 12}};
        const UVtx quad_v[4] = {{{-2.0f, -2.0f, -2.0f}, {0.1f, 0.1f}},
                                {{2.0f, -2.0f, -2.0f}, {0.9f, 0.1f}},
                                {{2.0f, 2.0f, -2.0f}, {0.9f, 0.9f}},
                                {{-2.0f, 2.0f, -2.0f}, {0.1f, 0.9f}}};
        const uint16_t qidx[6] = {0, 1, 2, 0, 2, 3};
        sl_mesh_desc qd{};
        qd.vertex_count = 4;
        qd.vertex_stride = sizeof(UVtx);
        qd.attributes = uv_attr;
        qd.attribute_count = 2;
        qd.index_count = 6;
        qd.index_format = SL_INDEX_U16;
        qd.primitive = SL_PRIMITIVE_TRIANGLES;
        qd.vertices = quad_v;
        qd.indices = qidx;
        const sl_mesh quad_mesh = sl_mesh_create(&qd);

        const sl_combiner_desc tex_comb = make_combiner(false, true);
        sl_material_desc qmat{};
        qmat.cull = SL_CULL_NONE;
        qmat.combiner = &tex_comb;
        const sl_material quad_mat = sl_material_create(&qmat);
        sl_combiner_params qp{};
        for (uint32_t k = 0; k < 4; ++k)
            qp.material[0][k] = 220;

        sl_view_desc front_vd{};
        front_vd.camera.view = sl_mat34_identity();
        front_vd.camera.projection = vd.camera.projection;
        front_vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        front_vd.clear_color = {0, 0, 0, 1};
        front_vd.clear_depth = 1.0f;

        auto draw_rail = [&](uint32_t lighting_flags) {
            REQUIRE_EQ(sl_render_set_lighting(lighting_flags), SL_OK);
            std::vector<uint8_t> px;
            for (uint32_t f = 0; f < 3; ++f) {
                sl_frame* frame = sl_frame_begin();
                const sl_view view = sl_frame_view(frame, &front_vd);
                if (f == 0)
                    REQUIRE_EQ(sl_view_snap(frame, view), SL_OK);
                const sl_mat34 id = sl_mat34_identity();
                const sl_xform qxf = sl_xform_set(frame, 0xE00u, &id, 0);
                // Side raking key light from (+1, +0.3, +1) to strongly bring out relief on seams and any ghosting.
                const sl_mat34 key_at = translation(1e5f, 3e4f, 1e5f);
                const sl_xform key_xf = sl_xform_set(frame, 0xE01u, &key_at, 0);
                const sl_light_desc key_desc = {.xform = key_xf,
                                                .color = {220, 220, 220, 255},
                                                .angle_attenuation = {1, 0, 0},
                                                .distance_attenuation = {1, 0, 0}};
                REQUIRE(sl_frame_light(frame, &key_desc).id != 0);

                sl_draw_desc draw{};
                draw.mesh = quad_mesh;
                draw.material = quad_mat;
                draw.xforms = &qxf;
                draw.xform_count = 1;
                draw.color = {1, 1, 1, 1};
                draw.cls = SL_DRAW_CLASS_WORLD;
                draw.combiner_params = &qp;
                draw.textures = &rail_bind;
                draw.texture_count = 1;
                REQUIRE_EQ(sl_frame_draw(frame, view, &draw), SL_OK);
                REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
                REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
                if (f == 2)
                    px = capture();
            }
            return px;
        };
        const std::vector<uint8_t> off = draw_rail(SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED);
        const std::vector<uint8_t> on = draw_rail(SL_LIGHTING_PER_PIXEL | SL_LIGHTING_ADDED | SL_LIGHTING_MADE_NORMALS);
        // Center panel interior (x in [54, 74], y in [32, 96] maps to u in ~[0.44, 0.56], well inside [20..44]/64):
        // must stay completely smooth with no diagonal ghost stripes.
        int lo = 255, hi = 0;
        for (uint32_t py = 32; py <= 96; ++py) {
            for (uint32_t px = 54; px <= 74; ++px) {
                const size_t at = (size_t{py} * shadow_target + px) * 4;
                lo = std::min(lo, int{on[at]});
                hi = std::max(hi, int{on[at]});
            }
        }
        // Across the whole panel (including the seam borders at u = 16/64 and 48/64), made normals must still express
        // genuine relief shading compared to made normals OFF.
        uint32_t seam_diff = 0;
        for (size_t i = 0; i + 3 < on.size(); i += 4)
            if (std::abs(int{on[i]} - int{off[i]}) >= 4)
                ++seam_diff;
        std::printf("  magnified rail made_normals: interior spread %d (%d..%d), seam relief pixels %u\n", hi - lo, lo,
                    hi, seam_diff);
        CHECK(hi - lo <= 2);
        CHECK(seam_diff >= 64);
    }
}

} // namespace
