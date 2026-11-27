// SPDX-License-Identifier: GPL-3.0-or-later
// The chunk draw: a compiled chunk model recorded into a core frame as Ginja's chunk draw draws it. The console's
// state through one draw (setup_model_draw_state, dispatch_chunk_polygon_list's lighting, submit_chunk_material_color,
// set_chunk_blend_depth_mode, end_chunk_draw) is followed strip by strip from the compile's record of each strip and
// the desc, and each section takes the state its first strip draws with: its lighting, combiner, blend, depth and
// alpha test, through one material per distinct state. Joints take the console's eye-space matrices to core's world.
#include "compile.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/fmt/gx/material.h>

#include <cstddef>
#include <cstring>

namespace sonar::ninja {
namespace {

constexpr uint32_t known_pass = SL_NINJA_PASS_OPAQUE | SL_NINJA_PASS_BLENDED;
constexpr uint32_t known_flags = SL_NINJA_DRAW_ALPHA | SL_NINJA_DRAW_MATERIAL_COLOR | SL_NINJA_DRAW_MATERIAL_ADD |
                                 SL_NINJA_DRAW_NO_DEPTH_WRITE | SL_NINJA_DRAW_MASK | SL_NINJA_DRAW_EXTRA_STAGES |
                                 SL_NINJA_DRAW_ENVIRONMENT | SL_NINJA_DRAW_ALPHA_REFERENCE_ZERO |
                                 SL_NINJA_DRAW_CMPR_ALPHA_FLAG | SL_NINJA_DRAW_BLEND_DEPTH;
constexpr uint32_t known_ginja_flags = SL_NINJA_GINJA_SHADOW;
constexpr uint32_t ua_flag = 0x08;            // a strip's flags: blended (UA)
constexpr uint32_t env_flag = 0x40;           // a strip's flags: texture coordinates from the normals (ENV)
constexpr uint32_t il_flag = 0x01;            // a strip's flags: no lighting (IL)
constexpr uint32_t textured_frame_xforms = 2; // the environment matrices: the GPU sections', the CPU sections'

// What a section draws with: the material's key.
struct Key {
    uint8_t textured = 0;     // MODULATE with texture 0, not PASSCLR
    uint8_t env = 0;          // coordinates from the normals
    uint8_t lit = 0;          // COLOR0's lighting
    uint8_t material_vtx = 0; // the material colour from the vertex
    uint8_t lights = 0;       // the lit channel's lights
    uint8_t blend = 0;        // GX_BM_BLEND, not GX_BM_NONE
    uint8_t src = 0, dst = 0; // GX's blend factors, with blend
    uint8_t early = 0;        // GXSetZCompLoc(GX_TRUE)
    uint8_t write = 0;        // depth writes
    uint8_t reference = 0;    // the alpha test's
    uint8_t cull = 0;         // sl_cull
    uint8_t fog = 0;          // sl_fog
    uint8_t fog_range = 0;
    uint8_t reserved[2] = {};
    bool operator==(const Key&) const = default;
};
static_assert(sizeof(Key) == 16);

struct Entry {
    sl_material material{};
    uint32_t frame = 0; // the draw's frame it was last found in the cache
};

// What the strips leave a section to draw with.
struct State {
    Key key;
    uint8_t material[4] = {}; // the channel's material register, RGBA
    int32_t texture = -1;
    uint8_t wrap_s = 1, wrap_t = 1;
    bool skip = false;    // the pass leaves it out
    bool changed = false; // the masks give its strips another path or lighting than the compile's
};

// The frame mesh vertex of a CPU section.
struct CpuVertex {
    float position[3];
    float normal[3];
    uint8_t colour[4];
    float uv[2];
};
static_assert(sizeof(CpuVertex) == 36);

// The material colour a material chunk sets in the shadow pass.
constexpr uint8_t shadow_material[4] = {0, 0, 0, 0x7F};
const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};
// setup_model_draw_state's texture matrix 4: s = 0.5 - x / 2 and t = 0.5 - y / 2.
const sl_mat34 environment = {{{-0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 0, 1}}};

// a * b, both affine.
sl_mat34 multiply(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        r.m[i][3] += a.m[i][3];
    }
    return r;
}

// convert_color_f32_to_u8: a paired-single store of scale 8, v * 256 saturated to 0 to 255 and truncated.
uint8_t quantize(float v) {
    v *= 256.0f;
    if (!(v > 0.0f))
        return 0;
    if (v >= 255.0f)
        return 255;
    return static_cast<uint8_t>(v);
}

// The register submit_chunk_material_color sets from a chunk's colour c, outside the shadow pass.
void material_register(const sl_ninja_chunk_desc& d, const uint8_t c[4], uint8_t out[4]) {
    for (int i = 0; i < 4; ++i) {
        if (d.flags & SL_NINJA_DRAW_MATERIAL_COLOR)
            out[i] = quantize(d.material_color[i]);
        else if (d.flags & SL_NINJA_DRAW_MATERIAL_ADD)
            out[i] = quantize(static_cast<float>(c[i]) / 256.0f + d.material_color[i]); // u8_to_f32, then ps_add
        else
            out[i] = c[i];
    }
}

uint8_t core_cull(uint8_t gx) {
    // GX's front faces are clockwise as the compile's triangles wind; core's back faces are.
    return gx == SL_GX_CULL_FRONT ? SL_CULL_BACK : gx == SL_GX_CULL_BACK ? SL_CULL_FRONT : SL_CULL_NONE;
}

// The path a strip's masked flags give it, as dispatch_chunk_polygon_list picks it from the unmasked type.
Path masked_path(Path compiled, int32_t flags, bool has_vc) {
    const bool env = (flags & env_flag) != 0;
    if (compiled == Path::plain || compiled == Path::plain_env)
        return env ? Path::plain_env : Path::plain;
    if (compiled == Path::ignored)
        return compiled;
    return env ? Path::env_uv : has_vc ? Path::color_textured : Path::textured;
}

// The combiner and material a key draws with: GXInit's state where Ginja sets none.
void describe(const Key& k, sl_combiner_desc& c, sl_material_desc& m) {
    c = sl_combiner_desc{};
    c.stage_count = 1;
    sl_combiner_stage& s = c.stages[0];
    if (k.textured) { // MODULATE
        s.color = {SL_CC_ZERO, SL_CC_TEXC,    SL_CC_RASC, SL_CC_ZERO, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.alpha = {SL_CA_ZERO, SL_CA_TEXA,    SL_CA_RASA, SL_CA_ZERO, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.texture = 0;
    } else { // PASSCLR
        s.color = {SL_CC_ZERO, SL_CC_ZERO,    SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.alpha = {SL_CA_ZERO, SL_CA_ZERO,    SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD,
                   SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
        s.texture = SL_COMBINER_NO_TEXTURE;
    }
    s.texcoord = 0;
    s.channel = SL_COLOR0A0;
    s.konst_color = SL_KCSEL_1_4;
    s.konst_alpha = SL_KCSEL_1;
    static constexpr uint8_t swaps[4][4] = {{0, 1, 2, 3}, {0, 0, 0, 3}, {1, 1, 1, 3}, {2, 2, 2, 3}};
    std::memcpy(c.swap, swaps, sizeof c.swap);
    c.alpha_test = 1;
    c.alpha_comp[0] = SL_ALPHA_COMPARE_GREATER;
    c.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
    c.alpha_ref[0] = k.reference;
    c.alpha_op = SL_AOP_AND;
    c.fog = k.fog;
    c.fog_range = k.fog_range;
    c.early_depth = k.early;
    if (k.textured) {
        c.texgen_count = 1;
        sl_combiner_texgen& g = c.texgens[0];
        g.type = SL_TEXGEN_MATRIX;
        if (k.env) { // GX_TG_MTX3x4 of GX_TG_NRM through GX_TEXMTX4
            g.source = SL_TEXGEN_FROM_NORMAL;
            g.projected = 1;
            g.abc1 = 1;
        } else { // GX_TG_MTX2x4 of GX_TG_TEX0, GX_IDENTITY
            g.source = SL_TEXGEN_FROM_TEXCOORD0;
        }
    }
    c.channel_count = 1;
    const uint8_t source = k.material_vtx ? SL_CHANNEL_FROM_VERTEX : SL_CHANNEL_FROM_REGISTER;
    c.lighting[0] = {k.lit, source, SL_CHANNEL_FROM_REGISTER, k.lights, SL_DIFFUSE_CLAMP, SL_ATTENUATION_NONE};
    c.lighting[2] = {0, source, SL_CHANNEL_FROM_REGISTER, 0, SL_DIFFUSE_CLAMP, SL_ATTENUATION_NONE};

    // GX's blend factors: the source's 2 and 3 read the target's colour, the destination's the fragment's.
    static constexpr uint8_t src[8] = {SL_BLEND_FACTOR_ZERO,      SL_BLEND_FACTOR_ONE,
                                       SL_BLEND_FACTOR_DST_COLOR, SL_BLEND_FACTOR_INV_DST_COLOR,
                                       SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA,
                                       SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA};
    static constexpr uint8_t dst[8] = {SL_BLEND_FACTOR_ZERO,      SL_BLEND_FACTOR_ONE,
                                       SL_BLEND_FACTOR_SRC_COLOR, SL_BLEND_FACTOR_INV_SRC_COLOR,
                                       SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA,
                                       SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA};
    m = sl_material_desc{};
    m.struct_size = sizeof m;
    m.cull = static_cast<sl_cull>(k.cull);
    m.flags = k.write ? 0u : SL_MATERIAL_NO_DEPTH_WRITE;
    m.debug_name = "ninja chunk";
    m.combiner = &c;
    m.depth_compare = SL_DEPTH_LEQUAL;
    if (k.blend) {
        m.blend = SL_BLEND_CUSTOM;
        m.blend_equation = {src[k.src & 7], dst[k.dst & 7], SL_BLEND_OP_ADD,
                            src[k.src & 7], dst[k.dst & 7], SL_BLEND_OP_ADD};
    } else {
        m.blend = SL_BLEND_OPAQUE;
    }
}

bool valid(const sl_ninja_model& model, const sl_ninja_chunk_desc& d) {
    const uint32_t fog_function = d.fog & 7u;
    return d.matrices && d.matrix_count == model.nodes.size() && (d.textures || d.texture_count == 0) &&
           (d.lights || d.light_count == 0) && d.light_count <= SL_COMBINER_MAX_LIGHTS && d.cull <= SL_GX_CULL_ALL &&
           d.fog <= (SL_FOG_ORTHO | SL_FOG_REVEXP2) && fog_function != 1 && fog_function != 3 && d.fog_range <= 1 &&
           (d.pass & ~known_pass) == 0 && (d.flags & ~known_flags) == 0 && (d.ginja_flags & ~known_ginja_flags) == 0;
}

} // namespace
} // namespace sonar::ninja

struct sl_ninja_draw {
    sl_material_cache* cache = nullptr;
    uint32_t frame = 1;
    sonar::HashMap<sonar::ninja::Key, sonar::ninja::Entry> memo;
    sonar::Vector<sonar::ninja::State> states;
    sonar::Vector<sl_material> materials;
    sonar::Vector<sl_xform> joints;
    sonar::Vector<sl_instance_section> sections;
    sonar::Vector<sl_combiner_params> params;
    sonar::Vector<sl_texture_binding> bindings;
    sonar::Vector<sonar::ninja::CpuVertex> vertices;
    sonar::Vector<uint16_t> narrow;
    sonar::Vector<uint32_t> wide;
    sonar::Vector<uint32_t> chain;

    sl_ninja_draw() = default;
    sl_ninja_draw(const sl_ninja_draw&) = delete;
    sl_ninja_draw& operator=(const sl_ninja_draw&) = delete;
    ~sl_ninja_draw() { sl_material_cache_destroy(cache); }

    // The material for a key: found in the cache once a frame, so that the cache keeps it.
    sl_material material(const sonar::ninja::Key& key) {
        sonar::ninja::Entry* e = memo.find(key);
        if (e && e->frame == frame)
            return e->material;
        sl_combiner_desc combiner;
        sl_material_desc desc;
        sonar::ninja::describe(key, combiner, desc);
        const sl_material m = sl_material_cache_get(cache, &desc);
        if (m.id == 0)
            return m;
        if (!e) {
            const auto added = memo.try_emplace(key, sonar::ninja::Entry{});
            if (!added.value)
                return sl_material{};
            e = added.value;
        }
        e->material = m;
        e->frame = frame;
        return m;
    }
};

namespace {

using sonar::ninja::Key;
using sonar::ninja::Path;
using sonar::ninja::State;
using sonar::ninja::Strip;

// The state each section's first strip draws with, and the state the draw leaves, as the console's globals follow
// the strips from desc.start.
void simulate(const sl_ninja_model& m, const sl_ninja_chunk_desc& d, State* states, sl_ninja_draw_state& end) {
    using namespace sonar::ninja;
    const bool shadow = (d.ginja_flags & SL_NINJA_GINJA_SHADOW) != 0;
    const float alpha = d.material_color[3];
    const bool opaque = !((d.flags & SL_NINJA_DRAW_MATERIAL_COLOR) && alpha != 1.0f) &&
                        !((d.flags & SL_NINJA_DRAW_MATERIAL_ADD) && alpha != 0.0f);
    const uint8_t cull = core_cull(d.cull);
    const uint8_t fog = shadow ? static_cast<uint8_t>(SL_FOG_NONE) : d.fog;
    int32_t prev = 0, dirty = -1;
    bool lit = false, material_vtx = false;
    uint8_t reference = d.start.alpha_reference;
    for (uint32_t i = 0; i < m.strips.size(); ++i) {
        const Strip& s = m.strips[i];
        uint16_t header = s.wire;
        if (d.flags & SL_NINJA_DRAW_MASK)
            header = static_cast<uint16_t>((header & d.and_mask) | d.or_mask);
        const int32_t flags = static_cast<int16_t>(header) >> 8;
        const int32_t changed = (flags ^ prev) | dirty;
        prev = flags;
        dirty = 0;
        const bool has_vc = (s.bits & strip_has_vc) != 0;
        if (changed & static_cast<int32_t>(il_flag)) { // set_strip_lighting_chan_ctrl
            lit = !has_vc && !(flags & il_flag);
            material_vtx = has_vc;
        }
        if (s.path == Path::ignored)
            continue;

        // set_chunk_blend_depth_mode, with the texture the strip binds.
        const uint16_t blend = s.bits & strip_blend_set ? s.blend : d.start.blend;
        const uint8_t src = static_cast<uint8_t>((blend & 0x3800u) >> 11);
        const uint8_t dst = static_cast<uint8_t>((blend & 0x700u) >> 8);
        const int32_t texture = s.texture >= 0 ? s.texture : d.start.texture;
        const sl_ninja_texture_info* info =
            texture >= 0 && static_cast<uint32_t>(texture) < d.texture_count ? &d.textures[texture].info : nullptr;
        const bool cmpr = info && info->format == SL_GX_TF_CMPR;
        const bool alpha_flag = info && (info->flags & SL_NINJA_TEXTURE_ALPHA);
        const bool ua = (flags & ua_flag) != 0;
        bool blended_mark = false, opaque_mark = false, early = false, write = false;
        if (s.path == Path::plain) {
            write = false; // late, no writes, the reference kept
        } else if (ua) {
            const bool reason =
                (cmpr && (!(d.flags & SL_NINJA_DRAW_CMPR_ALPHA_FLAG) || alpha_flag)) || (d.flags & SL_NINJA_DRAW_ALPHA);
            blended_mark = true;
            if (opaque && reason && src == 4 && dst == 5) { // GX_BL_SRCALPHA, GX_BL_INVSRCALPHA
                write = true;
                reference = d.flags & SL_NINJA_DRAW_ALPHA_REFERENCE_ZERO ? 0 : d.alpha_reference;
            } else if ((d.flags & SL_NINJA_DRAW_BLEND_DEPTH) && !shadow) {
                write = true;
                reference = d.alpha_reference;
            } else {
                write = !opaque;
                reference = 0;
            }
        } else {
            opaque_mark = true;
            write = true;
            if (cmpr && alpha_flag)
                reference = 0x1F;
            else
                early = true;
        }
        if (d.flags & SL_NINJA_DRAW_NO_DEPTH_WRITE)
            write = false;

        if (s.section < 0 || m.sections[static_cast<size_t>(s.section)].first_strip != i)
            continue;
        const Section& section = m.sections[static_cast<size_t>(s.section)];
        State& st = states[s.section];
        st = State{};
        // The strip draws: the pass checks only textured strips' marks (draw_chunk_textured_strips and the like).
        if (d.pass && (s.path == Path::textured || s.path == Path::color_textured || s.path == Path::env_uv))
            st.skip = d.pass & SL_NINJA_PASS_OPAQUE ? blended_mark : opaque_mark;
        if (d.cull == SL_GX_CULL_ALL)
            st.skip = true;
        st.changed = masked_path(s.path, flags, has_vc) != s.path;
        bool section_lit = lit, section_vtx = material_vtx;
        if (lit && !(section.bits & strip_cpu) && !needs_normal(section.path, section.bits)) {
            // The compile kept no normals to light: drawn with its lighting.
            section_lit = (section.bits & strip_lit) != 0;
            section_vtx = (section.bits & strip_material_vtx) != 0;
            st.changed = true;
        }
        Key& k = st.key;
        k.textured = s.path != Path::plain;
        k.env = s.path == Path::plain_env || s.path == Path::env_uv;
        k.lit = section_lit;
        k.material_vtx = section_vtx;
        k.lights = section_lit ? static_cast<uint8_t>(d.light_mask) : 0;
        k.blend = ua;
        k.src = ua ? src : 0;
        k.dst = ua ? dst : 0;
        k.early = early;
        k.write = write;
        k.reference = reference;
        k.cull = cull;
        k.fog = fog;
        k.fog_range = fog != SL_FOG_NONE ? d.fog_range : 0;

        if (shadow)
            std::memcpy(st.material, s.bits & strip_material_chunk ? shadow_material : d.start.material, 4);
        else if (s.bits & strip_material_set)
            material_register(d, s.material, st.material);
        else
            std::memcpy(st.material, d.start.material, 4);
        st.texture = texture;
        st.wrap_s = s.texture >= 0 ? s.wrap_s : d.start.wrap_s;
        st.wrap_t = s.texture >= 0 ? s.wrap_t : d.start.wrap_t;
    }

    // What the lists leave, and end_chunk_draw's reference.
    const Strip& e = m.end;
    end = sl_ninja_draw_state{};
    if (shadow)
        std::memcpy(end.material, e.bits & strip_material_chunk ? shadow_material : d.start.material, 4);
    else if (e.bits & strip_material_set)
        material_register(d, e.material, end.material);
    else
        std::memcpy(end.material, d.start.material, 4);
    end.blend = e.bits & strip_blend_set ? e.blend : d.start.blend;
    end.alpha_reference = 0;
    end.texture = e.texture >= 0 ? e.texture : d.start.texture;
    end.wrap_s = e.texture >= 0 ? e.wrap_s : d.start.wrap_s;
    end.wrap_t = e.texture >= 0 ? e.wrap_t : d.start.wrap_t;
}

uint64_t make_id(uint64_t owner, uint32_t ordinal) { return owner ? sl_id_make(owner, ordinal) : 0; }

} // namespace

sl_ninja_draw* sl_ninja_draw_create(void) {
    auto* draw = sonar::mem_new<sl_ninja_draw>();
    if (!draw)
        return nullptr;
    draw->cache = sl_material_cache_create();
    if (!draw->cache) {
        sonar::mem_delete(draw);
        return nullptr;
    }
    return draw;
}

void sl_ninja_draw_destroy(sl_ninja_draw* draw) {
    if (draw)
        sonar::mem_delete(draw);
}

void sl_ninja_draw_advance(sl_ninja_draw* draw) {
    if (!draw)
        return;
    ++draw->frame;
    sl_material_cache_advance(draw->cache);
    if (draw->memo.size() > 4096) // keys the draws no longer meet
        draw->memo.clear();
}

sl_result sl_ninja_draw_chunk(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                              const sl_ninja_chunk_desc* desc, sl_ninja_chunk_result* result) {
    using namespace sonar::ninja;
    if (!draw || !frame || !model || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_ninja_chunk_desc scratch;
    if (!(desc = SL_SIZED_READ(sl_ninja_chunk_desc, desc, &scratch)) ||
        (result && !SL_SIZED_CHECK(sl_ninja_chunk_result, result)) || !valid(*model, *desc))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_chunk_desc& d = *desc;
    sl_mat34 inverse = identity;
    if (d.view && !invert(*d.view, inverse))
        return SL_ERROR_INVALID_ARGUMENT;

    sl_ninja_chunk_result out{};
    out.struct_size = sizeof out;
    const auto section_count = static_cast<uint32_t>(model->sections.size());
    if (!draw->states.resize(section_count))
        return SL_ERROR_OUT_OF_MEMORY;
    simulate(*model, d, draw->states.data(), out.end);
    if (section_count == 0) {
        if (result)
            SL_SIZED_WRITE(sl_ninja_chunk_result, result, out);
        return SL_OK;
    }
    if (!sl_render_is_initialized() || model->model.id == 0)
        return SL_ERROR_NOT_INITIALIZED;

    // Each section's material, and what leaves it undrawn.
    if (!draw->materials.resize(section_count) || !draw->sections.resize(section_count) ||
        !draw->params.resize(section_count) || !draw->bindings.resize(section_count))
        return SL_ERROR_OUT_OF_MEMORY;
    bool env_gpu = false, env_cpu = false;
    for (uint32_t i = 0; i < section_count; ++i) {
        const Section& section = model->sections[i];
        State& st = draw->states[i];
        draw->materials[i] = sl_material{};
        out.path_changes += st.changed ? 1u : 0u;
        if (st.skip) {
            ++out.passed_over;
            continue;
        }
        const bool cpu = (section.bits & strip_cpu) != 0;
        if (cpu && section.index_count == 0) { // nothing to draw: no frame mesh
            st.skip = true;
            continue;
        }
        if (st.key.textured) {
            if (st.texture < 0 || static_cast<uint32_t>(st.texture) >= d.texture_count ||
                d.textures[st.texture].texture.id == 0) {
                ++out.missing_textures;
                st.skip = true;
                continue;
            }
            if (d.flags & SL_NINJA_DRAW_EXTRA_STAGES)
                ++out.extra_stages;
        }
        draw->materials[i] = draw->material(st.key);
        if (draw->materials[i].id == 0)
            return sl_render_is_initialized() ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_NOT_INITIALIZED;
        if (st.key.env) {
            env_gpu = env_gpu || !cpu;
            env_cpu = env_cpu || cpu;
        }
    }

    // The joints: each node's, each rest joint's, then the view joint, in world space.
    if (!draw->joints.resize(model->joint_count))
        return SL_ERROR_OUT_OF_MEMORY;
    const uint32_t nodes = d.matrix_count;
    for (uint32_t i = 0; i < nodes; ++i) {
        const sl_mat34 world = multiply(inverse, d.matrices[i]);
        draw->joints[i] = i == 0 ? sl_xform_set(frame, make_id(d.id, 0), &world, 0)
                                 : sl_xform_set_joint(frame, make_id(d.id, i), &world, draw->joints[0], 0);
    }
    for (uint32_t r = 0; r < model->rest_joints.size(); ++r) {
        const sl_mat34 world = multiply(multiply(inverse, d.matrices[model->rest_joints[r]]), model->rest_inverse[r]);
        draw->joints[nodes + r] = sl_xform_set_joint(frame, make_id(d.id, nodes + r), &world, draw->joints[0], 0);
    }
    if (model->view_joint != none)
        draw->joints[model->view_joint] = sl_xform_set(frame, make_id(d.id, model->view_joint), &inverse, 0);
    for (const sl_xform& x : draw->joints)
        if (x.id == 0)
            return SL_ERROR_BUSY;

    // The environment matrices: GPU sections' generators read normals in world space, CPU sections' in eye space.
    const sl_mat34& matrix = d.flags & SL_NINJA_DRAW_ENVIRONMENT ? environment
                             : d.environment                     ? *d.environment
                                                                 : identity;
    sl_xform env[textured_frame_xforms] = {};
    if (env_gpu) {
        sl_mat34 rotation = d.view ? *d.view : identity;
        rotation.m[0][3] = rotation.m[1][3] = rotation.m[2][3] = 0.0f;
        const sl_mat34 m = multiply(matrix, rotation);
        env[0] = sl_xform_set(frame, make_id(d.id, model->joint_count), &m, SL_XFORM_LERP);
        if (env[0].id == 0)
            return SL_ERROR_BUSY;
    }
    if (env_cpu) {
        env[1] = sl_xform_set(frame, make_id(d.id, model->joint_count + 1), &matrix, SL_XFORM_LERP);
        if (env[1].id == 0)
            return SL_ERROR_BUSY;
    }

    for (uint32_t i = 0; i < section_count; ++i) {
        const Section& section = model->sections[i];
        const State& st = draw->states[i];
        sl_instance_section& is = draw->sections[i];
        is = sl_instance_section{};
        if (st.skip) {
            is.flags = SL_INSTANCE_SECTION_SKIP;
            continue;
        }
        const bool cpu = (section.bits & strip_cpu) != 0;
        is.material = draw->materials[i];

        sl_combiner_params& p = draw->params[i];
        p = sl_combiner_params{};
        if (d.params) {
            p.fog_a = d.params->fog_a;
            p.fog_c = d.params->fog_c;
            p.fog_b_magnitude = d.params->fog_b_magnitude;
            std::memcpy(p.fog_range_k, d.params->fog_range_k, sizeof p.fog_range_k);
            p.fog_range_center = d.params->fog_range_center;
            std::memcpy(p.fog_color, d.params->fog_color, sizeof p.fog_color);
            p.fog_b_shift = d.params->fog_b_shift;
        }
        std::memcpy(p.ambient[0], d.ambient, sizeof p.ambient[0]);
        std::memcpy(p.material[0], st.material, sizeof p.material[0]);
        is.combiner_params = &p;

        if (st.key.textured) {
            const sl_ninja_draw_texture& t = d.textures[st.texture];
            sl_texture_binding& b = draw->bindings[i];
            b = sl_texture_binding{};
            b.texture = t.texture;
            sl_ninja_sampler(&t.info, st.wrap_s, st.wrap_t, &b.sampler);
            is.textures = &b;
            is.texture_count = 1;
        }
        if (st.key.env) {
            is.texture_xforms = &env[cpu ? 1 : 0];
            is.texture_xform_count = 1;
        }
        if (st.key.lit) {
            is.lights = d.lights;
            is.light_count = d.light_count;
        }
        ++out.sections;
        if (!cpu)
            continue;

        // A CPU section: its vertices summed from the matrices, in eye space, as the view joint draws them.
        const bool normal = st.key.lit || st.key.env;
        if (!draw->vertices.resize(section.vertex_count))
            return SL_ERROR_OUT_OF_MEMORY;
        for (uint32_t v = 0; v < section.vertex_count; ++v) {
            const Vertex& from = model->vertices[section.first_vertex + v];
            CpuVertex& to = draw->vertices[v];
            float n[3];
            if (!evaluate(*model, from.value, d.matrices, to.position, n, draw->chain))
                return SL_ERROR_OUT_OF_MEMORY;
            for (int c = 0; c < 3; ++c)
                to.normal[c] = normal ? n[c] : 0.0f;
            std::memcpy(to.colour, from.colour, sizeof to.colour);
            std::memcpy(to.uv, from.uv, sizeof to.uv);
        }
        static const sl_vertex_attribute attributes[] = {
            {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(CpuVertex, position)},
            {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(CpuVertex, normal)},
            {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(CpuVertex, colour)},
            {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(CpuVertex, uv)},
        };
        sl_mesh_desc mesh{};
        mesh.struct_size = sizeof mesh;
        mesh.vertex_count = section.vertex_count;
        mesh.vertex_stride = sizeof(CpuVertex);
        mesh.attributes = attributes;
        mesh.attribute_count = 4;
        mesh.index_count = section.index_count;
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.vertices = draw->vertices.data();
        mesh.debug_name = "ninja chunk cpu";
        const uint32_t* local = model->indices.data() + section.first_index;
        if (section.vertex_count <= 65536) {
            if (!draw->narrow.resize(section.index_count))
                return SL_ERROR_OUT_OF_MEMORY;
            for (uint32_t k = 0; k < section.index_count; ++k)
                draw->narrow[k] = static_cast<uint16_t>(local[k]);
            mesh.index_format = SL_INDEX_U16;
            mesh.indices = draw->narrow.data();
        } else {
            mesh.index_format = SL_INDEX_U32;
            mesh.indices = local;
        }
        is.mesh = sl_frame_mesh(frame, make_id(d.id, i), &mesh);
        if (is.mesh.id == 0)
            return SL_ERROR_BUSY;
        is.range = sl_range{0, section.index_count};
        out.cpu_vertices += section.vertex_count;
    }

    sl_instance_desc instance{};
    instance.struct_size = sizeof instance;
    instance.model = model->model;
    instance.joints = draw->joints.data();
    instance.joint_count = model->joint_count;
    instance.sections = draw->sections.data();
    instance.id = d.id;
    const sl_result r = sl_frame_instance(frame, view, &instance);
    if (r != SL_OK)
        return r;
    if (result)
        SL_SIZED_WRITE(sl_ninja_chunk_result, result, out);
    return SL_OK;
}
