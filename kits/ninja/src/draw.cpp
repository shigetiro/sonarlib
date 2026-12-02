// SPDX-License-Identifier: GPL-3.0-or-later
// The chunk draw: a compiled chunk model recorded into a core frame as Ginja's chunk draw draws it. The console's
// state through one draw (setup_model_draw_state, dispatch_chunk_polygon_list's lighting, submit_chunk_material_color,
// set_chunk_blend_depth_mode, end_chunk_draw) is followed strip by strip from the compile's record of each strip and
// the desc, and each section takes the state its first strip draws with: its lighting, combiner, blend, depth and
// alpha test, through one material per distinct state. Joints take the console's eye-space matrices to core's world.
#include "draw.hpp"
#include "morph.hpp"

#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/fmt/gx/material.h>

#include <cmath>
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
constexpr int32_t ua_flag = 0x08;             // a strip's flags: blended (UA)
constexpr int32_t env_flag = 0x40;            // a strip's flags: texture coordinates from the normals (ENV)
constexpr int32_t il_flag = 0x01;             // a strip's flags: no lighting (IL)
constexpr uint32_t textured_frame_xforms = 2; // the environment matrices: the GPU sections', the CPU sections'

// setup_model_draw_state's texture matrix 4: s = 0.5 - x / 2 and t = 0.5 - y / 2.
const sl_mat34 environment = {{{-0.5f, 0, 0, 0.5f}, {0, -0.5f, 0, 0.5f}, {0, 0, 0, 1}}};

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

// The path a strip's masked flags give it, as dispatch_chunk_polygon_list picks it from the unmasked type.
Path masked_path(Path compiled, int32_t flags, bool has_vc) {
    const bool env = (flags & env_flag) != 0;
    if (compiled == Path::plain || compiled == Path::plain_env)
        return env ? Path::plain_env : Path::plain;
    if (compiled == Path::ignored)
        return compiled;
    return env ? Path::env_uv : has_vc ? Path::color_textured : Path::textured;
}

} // namespace

bool valid_swap(uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]) {
    if (swapped > 1)
        return false;
    for (int i = 0; swapped && i < 4; ++i)
        if (ras[i] > 3 || texture[i] > 3)
            return false;
    return true;
}

Swap swap_of(uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]) {
    static constexpr uint8_t own_channels[4] = {0, 1, 2, 3};
    Swap s;
    if (!swapped || (std::memcmp(ras, own_channels, sizeof own_channels) == 0 &&
                     std::memcmp(texture, own_channels, sizeof own_channels) == 0))
        return s;
    s.swapped = 1;
    std::memcpy(s.ras, ras, sizeof s.ras);
    std::memcpy(s.texture, texture, sizeof s.texture);
    return s;
}

void apply_swap(const Swap& swap, sl_combiner_desc& c) {
    if (!swap.swapped || c.stage_count == 0)
        return;
    std::memcpy(c.swap[1], swap.ras, sizeof swap.ras);
    std::memcpy(c.swap[2], swap.texture, sizeof swap.texture);
    c.stages[0].ras_swap = 1;
    c.stages[0].tex_swap = 2;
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
    apply_swap(k.swap, c);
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
    m = sl_material_desc{};
    m.struct_size = sizeof m;
    m.cull = static_cast<sl_cull>(k.cull);
    // The indirect stages are GXInit's, none, as Ginja sets none for a chunk draw.
    m.flags = (k.write ? 0u : SL_MATERIAL_NO_DEPTH_WRITE) | SL_MATERIAL_INDIRECT_STATED;
    m.debug_name = "ninja chunk";
    m.combiner = &c;
    m.depth_compare = SL_DEPTH_LEQUAL;
    if (k.blend) {
        m.blend = SL_BLEND_CUSTOM;
        m.blend_equation = {source_factor[k.src & 7], destination_factor[k.dst & 7], SL_BLEND_OP_ADD,
                            source_factor[k.src & 7], destination_factor[k.dst & 7], SL_BLEND_OP_ADD};
    } else {
        m.blend = SL_BLEND_OPAQUE;
    }
}

namespace {

// A morph of the model, and weights of its keys, each finite; or neither.
bool valid_morph(const sl_ninja_model& model, const sl_ninja_chunk_desc& d) {
    if (!d.morph)
        return !d.morph_weights && d.morph_weight_count == 0;
    if (d.morph->base != &model || (!d.morph_weights && d.morph_weight_count != 0) ||
        d.morph_weight_count > d.morph->key_count)
        return false;
    for (uint32_t n = 0; n < d.morph_weight_count; ++n)
        if (!std::isfinite(d.morph_weights[n]))
            return false;
    return true;
}

bool valid(const sl_ninja_model& model, const sl_ninja_chunk_desc& d) {
    const uint32_t fog_function = d.fog & 7u;
    return valid_morph(model, d) && d.matrices && d.matrix_count == model.nodes.size() &&
           (d.textures || d.texture_count == 0) && (d.lights || d.light_count == 0) &&
           d.light_count <= SL_COMBINER_MAX_LIGHTS && d.cull <= SL_GX_CULL_ALL &&
           d.fog <= (SL_FOG_ORTHO | SL_FOG_REVEXP2) && fog_function != 1 && fog_function != 3 && d.fog_range <= 1 &&
           (d.pass & ~known_pass) == 0 && (d.flags & ~known_flags) == 0 && (d.ginja_flags & ~known_ginja_flags) == 0 &&
           valid_uv_offsets(d.uv_offsets, d.uv_offset_count, model.nodes.size()) &&
           valid_motion(d.motion_frame, d.motion_frames) && valid_swap(d.swapped, d.ras_swap, d.texture_swap);
}

} // namespace
} // namespace sonar::ninja

namespace {

using sonar::ninja::Key;
using sonar::ninja::Path;
using sonar::ninja::State;
using sonar::ninja::Strip;

// What the desc's uv offsets do to the strips whose texture a type 8 chunk of index texture set in a list kept under
// node: the steps' sum, and whether a write cleared the chunk's clamps. written holds each offset's written_node.
struct UvWrite {
    int16_t s = 0, t = 0;
    bool found = false, unclamp = false, snap = false;
};
UvWrite uv_write(const sl_ninja_chunk_desc& d, const uint32_t* written, uint32_t node, int32_t texture) {
    UvWrite w;
    if (node == sonar::ninja::none || texture < 0)
        return w;
    for (uint32_t i = 0; i < d.uv_offset_count; ++i) {
        const sl_ninja_uv_offset& o = d.uv_offsets[i];
        if (written[i] != node || o.texture != texture)
            continue;
        w.s = sonar::ninja::wrap16(w.s, o.s);
        w.t = sonar::ninja::wrap16(w.t, o.t);
        w.found = true;
        w.unclamp = w.unclamp || (o.flags & SL_NINJA_UV_UNCLAMP) != 0;
        w.snap = w.snap || (o.flags & SL_NINJA_UV_SNAP) != 0;
    }
    return w;
}

// The state each section's first strip draws with, and the state the draw leaves, as the console's globals follow
// the strips from desc.start.
void simulate(const sl_ninja_model& m, const sl_ninja_chunk_desc& d, const uint32_t* written, State* states,
              sl_ninja_draw_state& end) {
    using namespace sonar::ninja;
    const bool shadow = (d.ginja_flags & SL_NINJA_GINJA_SHADOW) != 0;
    const float alpha = d.material_color[3];
    const bool opaque = !((d.flags & SL_NINJA_DRAW_MATERIAL_COLOR) && alpha != 1.0f) &&
                        !((d.flags & SL_NINJA_DRAW_MATERIAL_ADD) && alpha != 0.0f);
    const uint8_t cull = core_cull(d.cull);
    const uint8_t fog = shadow ? static_cast<uint8_t>(SL_FOG_NONE) : d.fog;
    const Swap swap = swap_of(d.swapped, d.ras_swap, d.texture_swap);
    int32_t prev = 0, dirty = -1;
    bool lit = false, material_vtx = false;
    uint8_t reference = d.start.alpha_reference;
    for (uint32_t i = 0; i < m.strips.size(); ++i) {
        const Strip& s = m.strips[i];
        if (!node_drawn(d.drawn_nodes, s.node)) { // the console runs no list of a node its walk does not draw
            if (s.section >= 0 && m.sections[static_cast<size_t>(s.section)].first_strip == i) {
                State& st = states[s.section];
                st = State{};
                st.skip = st.hidden = true;
            }
            continue;
        }
        uint16_t header = s.wire;
        if (d.flags & SL_NINJA_DRAW_MASK)
            header = static_cast<uint16_t>((header & d.and_mask) | d.or_mask);
        const int32_t flags = static_cast<int16_t>(header) >> 8;
        const int32_t changed = (flags ^ prev) | dirty;
        prev = flags;
        dirty = 0;
        const bool has_vc = (s.bits & strip_has_vc) != 0;
        if (changed & il_flag) { // set_strip_lighting_chan_ctrl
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
        k.swap = swap;

        if (shadow)
            std::memcpy(st.material, s.bits & strip_material_chunk ? shadow_material : d.start.material, 4);
        else if (s.bits & strip_material_set)
            material_register(d, s.material, st.material);
        else
            std::memcpy(st.material, d.start.material, 4);
        st.texture = texture;
        st.wrap_s = s.texture >= 0 ? s.wrap_s : d.start.wrap_s;
        st.wrap_t = s.texture >= 0 ? s.wrap_t : d.start.wrap_t;
        if (d.uv_offset_count != 0) {
            const UvWrite w = uv_write(d, written, s.texture_node, s.texture);
            if (w.unclamp) {
                st.wrap_s = unclamped(st.wrap_s, (s.bits & strip_mirror_s) != 0);
                st.wrap_t = unclamped(st.wrap_t, (s.bits & strip_mirror_t) != 0);
            }
            if (w.found && (s.bits & strip_uv_moves) && path_has_uv(s.path)) {
                st.moved = true;
                st.snap = w.snap;
                st.uv_s = w.s;
                st.uv_t = w.t;
            }
        }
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
    if (d.uv_offset_count != 0 && uv_write(d, written, e.texture_node, e.texture).unclamp) {
        end.wrap_s = unclamped(end.wrap_s, (e.bits & strip_mirror_s) != 0);
        end.wrap_t = unclamped(end.wrap_t, (e.bits & strip_mirror_t) != 0);
    }
}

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
    if (draw->ginja_memo.size() > 4096)
        draw->ginja_memo.clear();
}

namespace sonar::ninja {

sl_mat34 joint_world(const sl_ninja_model& model, const sl_mat34* matrices, const sl_mat34& inverse, uint32_t joint) {
    return joint == model.view_joint ? inverse : multiply(inverse, matrices[joint]);
}

} // namespace sonar::ninja

sl_result sl_ninja_draw_chunk(sl_ninja_draw* draw, sl_frame* frame, sl_view view, const sl_ninja_model* model,
                              const sl_ninja_chunk_desc* desc, sl_ninja_chunk_result* result) {
    using namespace sonar::ninja;
    if (!draw || !frame || !model || !desc)
        return SL_ERROR_INVALID_ARGUMENT;
    sl_ninja_chunk_desc scratch;
    if (!(desc = SL_SIZED_READ_GROWN(sl_ninja_chunk_desc, drawn_nodes, desc, &scratch)) ||
        (result && !SL_SIZED_CHECK_GROWN(sl_ninja_chunk_result, hidden_sections, result)) || model->ginja ||
        !valid(*model, *desc))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_ninja_chunk_desc& d = *desc;
    sl_mat34 inverse = identity;
    if (d.view && !invert(*d.view, inverse))
        return SL_ERROR_INVALID_ARGUMENT;

    sl_ninja_chunk_result out{};
    out.struct_size = sizeof out;
    const auto section_count = static_cast<uint32_t>(model->sections.size());
    if (!draw->states.resize(section_count) || !draw->written_nodes.resize(d.uv_offset_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < d.uv_offset_count; ++i)
        draw->written_nodes[i] = written_node(*model, d.uv_offsets[i].node);
    simulate(*model, d, draw->written_nodes.data(), draw->states.data(), out.end);
    if (section_count == 0) {
        if (result)
            SL_SIZED_WRITE_GROWN(sl_ninja_chunk_result, hidden_sections, result, out);
        return SL_OK;
    }
    const sl_model core = d.morph ? d.morph->model : model->model;
    if (!sl_render_is_initialized() || core.id == 0)
        return SL_ERROR_NOT_INITIALIZED;
    // The CPU sections' moves: a morph's at the weights.
    TermMoves moves;
    const TermMoves* moving = nullptr;
    if (d.morph && !d.morph->moved.empty() && d.morph_weight_count != 0) {
        moves.deltas = d.morph->term_deltas.data();
        moves.moved = d.morph->moved.data();
        moves.term_count = static_cast<uint32_t>(d.morph->moved.size());
        moves.weights = d.morph_weights;
        moves.weight_count = d.morph_weight_count;
        moves.normalize = (d.morph->flags & SL_NINJA_MORPH_NORMALIZE) != 0;
        moving = &moves;
    }

    // Each section's material, and what leaves it undrawn.
    if (!draw->materials.resize(section_count) || !draw->sections.resize(section_count) ||
        !draw->params.resize(section_count) || !draw->bindings.resize(section_count) ||
        (d.uv_offset_count != 0 && !draw->uv_xforms.resize(section_count)))
        return SL_ERROR_OUT_OF_MEMORY;
    bool env_gpu = false, env_cpu = false;
    for (uint32_t i = 0; i < section_count; ++i) {
        const Section& section = model->sections[i];
        State& st = draw->states[i];
        draw->materials[i] = sl_material{};
        out.path_changes += st.changed ? 1u : 0u;
        if (st.skip) {
            ++(st.hidden ? out.hidden_sections : out.passed_over);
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

    // The joints: each node's, then the view joint, in world space.
    if (!draw->joints.resize(model->joint_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t j = 0; j < model->joint_count; ++j) {
        const sl_mat34 world = joint_world(*model, d.matrices, inverse, j);
        draw->joints[j] = j == 0 || j == model->view_joint
                              ? sl_xform_set(frame, make_id(d.id, j), &world, 0)
                              : sl_xform_set_joint(frame, make_id(d.id, j), &world, draw->joints[0], 0);
    }
    for (const sl_xform& x : draw->joints)
        if (x.id == 0)
            return SL_ERROR_BUSY;
    if (const sl_result phased = set_motion_phases(frame, draw->joints.data(), model->joint_count, model->view_joint,
                                                   d.motion_frame, d.motion_frames);
        phased != SL_OK)
        return phased;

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

    uint32_t moved_last = none; // the last section that made a transform of its move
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
        } else if (st.moved && st.key.textured) {
            // The write's steps, as the generator's matrix: the coordinates are the compile's, and never read again.
            // Sections moved alike in a row share one transform.
            const float scale = uv_scale(section.wire);
            sl_xform& x = draw->uv_xforms[i];
            const State* before = moved_last != none ? &draw->states[moved_last] : nullptr;
            if (before && before->uv_s == st.uv_s && before->uv_t == st.uv_t && before->snap == st.snap &&
                uv_scale(model->sections[moved_last].wire) == scale) {
                x = draw->uv_xforms[moved_last];
            } else {
                sl_mat34 shift = identity;
                shift.m[0][3] = static_cast<float>(st.uv_s) * scale;
                shift.m[1][3] = static_cast<float>(st.uv_t) * scale;
                x = sl_xform_set(frame, make_id(d.id, model->joint_count + textured_frame_xforms + i), &shift,
                                 SL_XFORM_LERP | (st.snap ? SL_XFORM_SNAP : 0u));
                if (x.id == 0)
                    return SL_ERROR_BUSY;
                moved_last = i;
            }
            is.texture_xforms = &x;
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
            if (!evaluate(*model, from.value, d.matrices, to.position, n, draw->chain, moving))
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
    instance.model = core;
    if (d.morph) {
        instance.morph_weights = d.morph_weights;
        instance.morph_weight_count = d.morph_weight_count;
    }
    instance.joints = draw->joints.data();
    instance.joint_count = model->joint_count;
    instance.sections = draw->sections.data();
    instance.id = d.id;
    instance.cls = d.cls;
    instance.flags = d.draw_flags;
    const sl_result r = sl_frame_instance(frame, view, &instance);
    if (r != SL_OK)
        return r;
    if (result)
        SL_SIZED_WRITE_GROWN(sl_ninja_chunk_result, hidden_sections, result, out);
    return SL_OK;
}
