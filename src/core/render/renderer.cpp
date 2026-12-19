// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/capture.hpp"
#include "render/fixed_sink.hpp"
#include "render/gpu_sink.hpp"
#include "render/lights.hpp"
#include "render/null_sink.hpp"
#include "render/reflections.hpp"
#include "render/render.hpp"
#include "render/valid_combiner.hpp"
#include "runtime/window.hpp"

#include <sonar/dev/render.h>
#include <sonar/base/config.h>
#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/log.h>
#include <sonar/base/hash.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/time.h>

#include <algorithm>
#include <bit>
#include <cinttypes>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <type_traits>

#if defined(SL_PLATFORM_DREAMCAST)
constexpr uint32_t frame_mesh_attr_stride = 6;
#else
constexpr uint32_t frame_mesh_attr_stride = SL_MESH_MAX_ATTRIBUTES;
#endif

bool sl_frame::allocate(const sonar::render::Capacities& caps) {
    // Optional per-frame tables (combiner_params, labels, owner_spans, particle_sorted, scene_lights, normals, phases)
    // allocate lazily on first use so frames without them keep memory tight across all targets.
    if (!views.resize(caps.views) || !cut.resize(caps.views) || !xforms.resize(caps.xforms) ||
        !draws.resize(caps.draws) || !refs.resize(caps.xform_refs) || !texture_refs.resize(caps.texture_refs) ||
        !snaps.resize(caps.snaps) || !owner_snaps.resize(caps.snaps) || !forgets.resize(caps.snaps) ||
        !owners.resize(caps.owner_depth) || !order.resize(caps.draws) || !batch.resize(caps.draws) ||
        !view_first.resize(caps.views + 1) || !draw_ok.resize(caps.draws) || !copies.resize(caps.copies) ||
        !copy_ok.resize(caps.copies) || !mesh_descs.resize(caps.frame_meshes) ||
        !mesh_attributes.resize(size_t{caps.frame_meshes} * frame_mesh_attr_stride) ||
        !mesh_ids.resize(caps.frame_meshes) || !mesh_smooth.resize(caps.frame_meshes) ||
        !mesh_data.resize(caps.frame_mesh_bytes) || !mesh_particles.resize(caps.frame_meshes) ||
        !lights.resize(caps.lights) || !light_refs.resize(caps.light_refs) || !unseen.resize(caps.draws) ||
        !morph_weights.resize(caps.morph_weights))
        return false;
    // Direct-present consoles (frame_slots <= 2) never interpolate between frames, so skip TRS/matching arrays.
    if constexpr (sonar::render::frame_slots > 2) {
        if (!draw_keys.resize(caps.draws) || !draw_instances.resize(caps.draws) || !trs.resize(caps.xforms) ||
            !local.resize(caps.xforms) || !snap_cause.resize(caps.xforms) || !places.resize(caps.xforms) ||
            !sorted.resize(caps.xforms) || !xform_draw.resize(caps.xforms) || !next_draw.resize(caps.draws) ||
            !instance_sorted.resize(caps.draws) || !mesh_snap_cause.resize(caps.frame_meshes) ||
            !mesh_sorted.resize(caps.frame_meshes))
            return false;
    }
    return true;
}

void sl_frame::begin(uint64_t frame_serial) {
    serial = frame_serial;
    tag = static_cast<uint32_t>(frame_serial % sonar::handle_max_generation) + 1;
    view_count = xform_count = draw_count = ref_count = texture_ref_count = snap_count = forget_count = copy_count = 0;
    owner_snap_count = 0;
    mesh_count = mesh_data_bytes = light_count = light_ref_count = instance_count = instance_draws = normal_count = 0;
    morph_weight_count = phase_count = scene_light_count = combiner_param_count = 0;
    snap_all = false;
    owner_depth = owner_underflows = owner_overflows = owner_span_count = 0;
    sorted_count = mesh_sorted_count = instance_sorted_count = 0;
    label = 0;
    unseen_mark = 0;
    any_unseen = false;
    light_only_draws = 0;
    hash = 0;
    problems = 0;
}

namespace sonar::render {
namespace {

constexpr uint32_t default_resources = 4096;
constexpr uint32_t max_duplicate_logs = 32; // frames

void copy_name(char (&out)[debug_name_max], const char* name) {
    size_t n = 0;
    for (; name && name[n] && n + 1 < debug_name_max; ++n)
        out[n] = name[n];
    out[n] = '\0';
}

bool valid_indices(const sl_mesh_desc& desc) {
    const auto* bytes = static_cast<const unsigned char*>(desc.indices);
    for (uint32_t i = 0; i < desc.index_count; ++i) {
        uint32_t index;
        if (raw(desc.index_format) == SL_INDEX_U16) {
            uint16_t v;
            std::memcpy(&v, bytes + size_t{i} * 2, 2);
            index = v;
        } else {
            std::memcpy(&index, bytes + size_t{i} * 4, 4);
        }
        if (index >= desc.vertex_count)
            return false;
    }
    return true;
}

bool valid_mesh(const sl_mesh_desc& desc) {
    const uint32_t prim = raw(desc.primitive);
    const bool is_tri = prim == SL_PRIMITIVE_TRIANGLES || prim == SL_PRIMITIVE_TRIANGLE_STRIP;
    if (desc.vertex_count == 0 || desc.vertex_stride == 0 || !desc.attributes || desc.attribute_count == 0 ||
        desc.attribute_count > SL_MESH_MAX_ATTRIBUTES || prim > SL_PRIMITIVE_TRIANGLE_STRIP ||
        prim == SL_PRIMITIVE_PARTICLES)
        return false;
    bool joints = false, weights = false;
    for (uint32_t i = 0; i < desc.attribute_count; ++i) {
        const sl_vertex_attribute& a = desc.attributes[i];
        const uint32_t size = vertex_format_size(raw(a.format));
        if (raw(a.semantic) > SL_VERTEX_TANGENT || size == 0 || uint64_t{a.offset} + size > desc.vertex_stride)
            return false;
        // Joints are UINT8X4, of triangles or triangle strips alone.
        if (a.semantic == SL_VERTEX_JOINTS && (a.format != SL_VERTEX_UINT8X4 || !is_tri))
            return false;
        // Weights are a weights format.
        if (a.semantic == SL_VERTEX_WEIGHTS && !weights_format(raw(a.format)))
            return false;
        joints = joints || a.semantic == SL_VERTEX_JOINTS;
        weights = weights || a.semantic == SL_VERTEX_WEIGHTS;
    }
    // Weights blend joints, so need them.
    if (weights && !joints)
        return false;
    // Terms take the place of joints and weights, on triangles or triangle strips; their starts run from 0 up to the
    // term count, and their joints are a byte's.
    if (!desc.term_starts) {
        if (desc.term_count != 0 || desc.terms)
            return false;
    } else {
        if (joints || weights || !is_tri || (desc.term_count != 0 && !desc.terms) || desc.term_starts[0] != 0 ||
            desc.term_starts[desc.vertex_count] != desc.term_count)
            return false;
        for (uint32_t v = 0; v < desc.vertex_count; ++v)
            if (desc.term_starts[v + 1] < desc.term_starts[v])
                return false;
        for (uint32_t t = 0; t < desc.term_count; ++t)
            if (desc.terms[t].joint > 255)
                return false;
    }
    switch (raw(desc.index_format)) {
    case SL_INDEX_NONE: return desc.index_count == 0 && !desc.indices;
    case SL_INDEX_U16:
    case SL_INDEX_U32: return desc.index_count > 0 && (!desc.indices || valid_indices(desc));
    }
    return false;
}

// A valid mesh's morph targets: at most SL_MESH_MAX_MORPH_TARGETS, with position deltas, and normal deltas only
// where it has a FLOAT3 normal; a FLOAT3 position at a multiple of 4 bytes in a stride of such, as the GPU sink
// reads it in words; known flags; every delta finite. None is valid.
bool valid_morph(const sl_mesh_desc& desc) {
    if (desc.morph_target_count == 0)
        return desc.morph_flags == 0;
    if (desc.morph_target_count > SL_MESH_MAX_MORPH_TARGETS || !desc.morph_positions ||
        (desc.morph_flags & ~uint32_t{SL_MESH_MORPH_NORMALIZE}) != 0)
        return false;
    // The targets of a mesh with terms move its terms, whose positions and normals are their own; else they move the
    // vertices' FLOAT3 position and normal, which morph.comp reads as words.
    const auto float3 = [&desc](sl_vertex_semantic semantic) {
        const sl_vertex_attribute* a = mesh_attribute(desc.attributes, desc.attribute_count, semantic);
        return a && a->format == SL_VERTEX_FLOAT3 && a->offset % 4 == 0;
    };
    if (!desc.term_starts && (desc.vertex_stride % 4 != 0 || !float3(SL_VERTEX_POSITION) ||
                              (desc.morph_normals && !float3(SL_VERTEX_NORMAL))))
        return false;
    const uint64_t count =
        uint64_t{desc.morph_target_count} * (desc.term_starts ? desc.term_count : desc.vertex_count) * 3;
    if (count > UINT32_MAX / sizeof(float))
        return false;
    for (uint64_t i = 0; i < count; ++i)
        if (!std::isfinite(desc.morph_positions[i]) || (desc.morph_normals && !std::isfinite(desc.morph_normals[i])))
            return false;
    return true;
}

// A combiner unit: inputs below 16 (color) or 8 (alpha), an operation GX names, and a comparison without bias or
// scale.
bool valid_unit(const sl_combiner_unit& u, uint32_t inputs) {
    const bool compare = u.op >= SL_TEV_COMP_R8_GT && u.op <= SL_TEV_COMP_RGB8_EQ;
    return u.a < inputs && u.b < inputs && u.c < inputs && u.d < inputs && (u.op <= SL_TEV_SUB || compare) &&
           u.bias <= SL_TB_SUBHALF && u.scale <= SL_CS_DIVIDE_2 && (!compare || (u.bias == 0 && u.scale == 0)) &&
           u.clamp <= 1 && u.dest <= SL_TEVREG2;
}

// A stage's use of an indirect lookup; a lookup past the combiner's count is taken, and offsets nothing.
bool valid_stage_indirect(const sl_combiner_stage_indirect& s) {
    return s.lookup < SL_COMBINER_MAX_INDIRECTS && s.format <= SL_ITF_3 && s.bias <= SL_ITB_STU &&
           s.bump_alpha <= SL_ITBA_U && s.matrix <= 15 && s.wrap_s <= 7 && s.wrap_t <= 7 && s.add_prev <= 1;
}

// Coordinate generator n: a matrix one's source and switches, or an emboss one's earlier source and light.
bool valid_texgen(const sl_combiner_texgen& t, uint32_t n) {
    if (t.type == SL_TEXGEN_EMBOSS)
        return t.source < n && t.light < SL_COMBINER_MAX_LIGHTS && t.projected == 0 && t.abc1 == 0 && t.normalize == 0;
    const bool type = t.type == SL_TEXGEN_MATRIX || t.type == SL_TEXGEN_COLOR0 || t.type == SL_TEXGEN_COLOR1;
    return type && t.source <= SL_TEXGEN_FROM_TEXCOORD0 + 7 && (t.type == SL_TEXGEN_MATRIX || t.source == 0) &&
           t.projected <= 1 && t.abc1 <= 1 && t.normalize <= 1 && t.light == 0;
}

bool valid_lighting(const sl_combiner_lighting& l) {
    return l.lit <= 1 && l.material_source <= SL_CHANNEL_FROM_VERTEX && l.ambient_source <= SL_CHANNEL_FROM_VERTEX &&
           l.diffuse <= SL_DIFFUSE_CLAMP && l.attenuation <= SL_ATTENUATION_NONE;
}

// The highest joint a valid mesh's vertices name (Mesh::highest_joint): each vertex's x, or with weights each joint
// of nonzero weight, or with terms each term's joint of nonzero weight. 0 without joints or terms, or without vertices
// and terms. With joints and vertices, or terms, each element's into elements (Mesh::element_joints): each index's
// vertex's, or each vertex's unindexed, NULL indices naming vertex 0; false when memory for them runs out.
bool highest_joint(const sl_mesh_desc& desc, uint32_t& highest, Vector<uint8_t>& elements, bool keep_elements) {
    highest = 0;
    elements.clear();
    const sl_vertex_attribute* joints = mesh_attribute(desc.attributes, desc.attribute_count, SL_VERTEX_JOINTS);
    if (!desc.term_starts && (!joints || !desc.vertices))
        return true;
    const sl_vertex_attribute* weights = mesh_attribute(desc.attributes, desc.attribute_count, SL_VERTEX_WEIGHTS);
    Vector<uint8_t> vertex_joints;
    if (keep_elements && !vertex_joints.resize(desc.vertex_count))
        return false;
    for (uint32_t v = 0; v < desc.vertex_count; ++v) {
        uint8_t high = 0;
        if (desc.term_starts) {
            for (uint32_t t = desc.term_starts[v]; t < desc.term_starts[v + 1]; ++t)
                if (desc.terms[t].weight != 0.0f)
                    high = std::max(high, static_cast<uint8_t>(desc.terms[t].joint));
        } else {
            const auto* vertex = static_cast<const uint8_t*>(desc.vertices) + size_t{v} * desc.vertex_stride;
            float w[4] = {1.0f, 0.0f, 0.0f, 0.0f};
            if (weights)
                vertex_weights(vertex + weights->offset, raw(weights->format), w);
            for (uint32_t i = 0; i < 4; ++i)
                if (w[i] != 0.0f)
                    high = std::max(high, vertex[joints->offset + i]);
        }
        if (keep_elements)
            vertex_joints[v] = high;
        highest = std::max<uint32_t>(highest, high);
    }
    if (!keep_elements)
        return true;
    if (raw(desc.index_format) == SL_INDEX_NONE) {
        elements = std::move(vertex_joints);
        return true;
    }
    if (!elements.resize(desc.index_count))
        return false;
    const auto* bytes = static_cast<const unsigned char*>(desc.indices);
    for (uint32_t i = 0; i < desc.index_count; ++i) {
        uint32_t index = 0;
        if (bytes && raw(desc.index_format) == SL_INDEX_U16) {
            uint16_t v;
            std::memcpy(&v, bytes + size_t{i} * 2, 2);
            index = v;
        } else if (bytes) {
            std::memcpy(&index, bytes + size_t{i} * 4, 4);
        }
        elements[i] = vertex_joints[index]; // below vertex_count: valid_mesh checked
    }
    return true;
}

// The highest joint the elements of range name in the mesh of handle id, or DrawInstance::mesh_joints when the mesh
// kept none (no joints, NULL vertices or a stale handle) or the range lies outside it.
uint32_t range_joint(const HandlePool<Mesh, resource_pool_block>& meshes, uint32_t id, sl_range range) {
    const Mesh* mesh = meshes.get(id);
    if (!mesh || mesh->element_joints.empty())
        return DrawInstance::mesh_joints;
    const uint64_t total = mesh->element_joints.size();
    const uint64_t first = range.first;
    const uint64_t count = range.count ? range.count : (first < total ? total - first : 0);
    if (count == 0 || first + count > total)
        return DrawInstance::mesh_joints;
    uint8_t high = 0;
    for (uint64_t e = first; e < first + count; ++e)
        high = std::max(high, mesh->element_joints[e]);
    return high;
}

} // namespace

bool valid_combiner(const sl_combiner_desc& c) {
    if (c.stage_count == 0 || c.stage_count > SL_COMBINER_MAX_STAGES || c.indirect_count > SL_COMBINER_MAX_INDIRECTS ||
        c.texgen_count > SL_COMBINER_MAX_TEXGENS || c.channel_count > 2)
        return false;
    for (uint32_t n = 0; n < c.texgen_count; ++n)
        if (!valid_texgen(c.texgens[n], n))
            return false;
    for (const sl_combiner_lighting& l : c.lighting)
        if (!valid_lighting(l))
            return false;
    for (uint32_t j = 0; j < c.indirect_count; ++j) {
        const sl_combiner_indirect& ind = c.indirects[j];
        if (ind.texture >= SL_DRAW_MAX_TEXTURES || ind.texcoord > 7 || ind.scale_s > 15 || ind.scale_t > 15)
            return false;
    }
    for (uint32_t i = 0; i < c.stage_count; ++i) {
        const sl_combiner_stage& s = c.stages[i];
        if (!valid_unit(s.color, 16) || !valid_unit(s.alpha, 8) ||
            (s.texture >= SL_DRAW_MAX_TEXTURES && s.texture != SL_COMBINER_NO_TEXTURE) || s.texcoord > 7 ||
            s.channel < SL_COLOR0A0 || s.channel > SL_ALPHA_BUMPN || s.konst_color > SL_KCSEL_K3_A ||
            s.konst_alpha > SL_KCSEL_K3_A || s.ras_swap > 3 || s.tex_swap > 3 || !valid_stage_indirect(s.indirect))
            return false;
    }
    for (const auto& table : c.swap)
        for (uint8_t source : table)
            if (source > 3)
                return false;
    const uint32_t fog_function = c.fog & 7u;
    if (c.fog > (SL_FOG_ORTHO | SL_FOG_REVEXP2) || fog_function == 1 || fog_function == 3 || c.fog_range > 1 ||
        c.output > SL_COMBINER_OUTPUT_RGBA6_DITHER || c.constant_alpha > 1 || c.write > SL_COMBINER_WRITE_INVERTED ||
        c.depth_texture > SL_COMBINER_DEPTH_TEXTURE_REPLACE || c.depth_format > SL_COMBINER_DEPTH_Z24X8 ||
        c.early_depth > 1)
        return false;
    return c.alpha_test == 0 || (c.alpha_test == 1 && c.alpha_comp[0] <= SL_ALPHA_COMPARE_ALWAYS &&
                                 c.alpha_comp[1] <= SL_ALPHA_COMPARE_ALWAYS && c.alpha_op <= SL_AOP_XNOR);
}

namespace {

bool valid_equation(const sl_blend_equation& e) {
    return e.color_src <= SL_BLEND_FACTOR_INV_DST_ALPHA && e.color_dst <= SL_BLEND_FACTOR_INV_DST_ALPHA &&
           e.alpha_src <= SL_BLEND_FACTOR_INV_DST_ALPHA && e.alpha_dst <= SL_BLEND_FACTOR_INV_DST_ALPHA &&
           e.color_op <= SL_BLEND_OP_SUBTRACT && e.alpha_op <= SL_BLEND_OP_SUBTRACT;
}

bool valid_material(const sl_material_desc& desc) {
    return raw(desc.blend) <= SL_BLEND_CUSTOM &&
           (desc.blend != SL_BLEND_CUSTOM || valid_equation(desc.blend_equation)) && raw(desc.cull) <= SL_CULL_NONE &&
           (desc.flags & SL_MATERIAL_NO_DEPTH_TEST || raw(desc.depth_compare) <= SL_DEPTH_NEVER) &&
           std::isfinite(desc.alpha_cutoff) && std::isfinite(desc.depth_offset) &&
           (!desc.combiner || valid_combiner(*desc.combiner));
}

// Whether a draw of the material may give light: it adds, and lights no channel, as classes.cpp's "What glows" asks
// before it looks at the draw's class.
bool glows(const Material& m) {
    const bool additive =
        m.blend == SL_BLEND_ADD || (m.blend == SL_BLEND_CUSTOM && m.blend_equation.color_dst == SL_BLEND_FACTOR_ONE &&
                                    m.blend_equation.color_op == SL_BLEND_OP_ADD);
    if (!additive)
        return false;
    if (m.has_combiner) {
        const sl_combiner_desc& comb = material_combiner(m);
        for (uint32_t c = 0; c < comb.channel_count && c < 2; ++c)
            if (comb.lighting[c].lit || comb.lighting[c + 2].lit)
                return false;
    }
    return true;
}

// A texture's sides, format and levels; its data is read as data_bytes() of them. A copy target is RGBA8 with one
// level, and may have no data. A dynamic texture is uncompressed (RGBA8..RGB565) with one level, and may have no data.
bool valid_texture(const sl_texture_desc& desc) {
    constexpr uint32_t max_side = 16384;
    const bool copy_target = (desc.flags & SL_TEXTURE_COPY_TARGET) != 0;
    const bool dynamic = (desc.flags & SL_TEXTURE_DYNAMIC) != 0;
    if (copy_target && dynamic)
        return false;
    const uint32_t fmt = raw(desc.format);
    const bool uncompressed = fmt <= SL_TEXTURE_RGB565 || fmt == SL_TEXTURE_RGBA4444 || fmt == SL_TEXTURE_RGB5A1;
    return desc.width > 0 && desc.width <= max_side && desc.height > 0 && desc.height <= max_side &&
           fmt <= SL_TEXTURE_RGB5A1 && desc.mip_count <= texture_max_levels(desc.width, desc.height) &&
           (desc.flags & ~(SL_TEXTURE_COPY_TARGET | SL_TEXTURE_DYNAMIC)) == 0 &&
           (desc.data || copy_target || dynamic) &&
           (!copy_target || (fmt == SL_TEXTURE_RGBA8 && desc.mip_count <= 1)) &&
           (!dynamic || (uncompressed && desc.mip_count <= 1));
}

// A view, transform or light handle of frame f: its number in the frame, from 1, in a handle's index bits, and the
// frame's tag in its generation bits.
uint32_t frame_handle(const Frame& f, uint32_t number) { return handle_make_id(number, f.tag); }

// The number a handle of frame f names among the frame's first count, or 0 when it is zero, of another frame or past
// count. The frame records numbers, so what reads a recorded frame never sees a tag.
uint32_t frame_number(const Frame& f, uint32_t id, uint32_t count) {
    const uint32_t number = handle_index(id);
    return handle_generation(id) == f.tag && number != 0 && number <= count ? number : 0;
}

// Whether a handle that may be zero is zero or names one of frame f's first count.
bool zero_or_of_frame(const Frame& f, uint32_t id, uint32_t count) {
    return id == 0 || frame_number(f, id, count) != 0;
}

inline bool is_finite_f32(float v) {
    uint32_t bits;
    std::memcpy(&bits, &v, sizeof bits);
    return (bits & 0x7F800000u) != 0x7F800000u;
}

// Whether a draw's or an instance's morph weights are taken: at most SL_MESH_MAX_MORPH_TARGETS, each finite.
bool valid_weights(const float* weights, uint32_t count) {
    if (count > SL_MESH_MAX_MORPH_TARGETS || (count && !weights))
        return false;
    for (uint32_t i = 0; i < count; ++i)
        if (!is_finite_f32(weights[i]))
            return false;
    return true;
}

// Whether sl_frame_draw takes a draw's texture bindings, texture matrices, lights and morph weights in frame f. Its
// view and transforms are checked apart.
bool valid_references(const Frame& f, const sl_draw_desc& desc) {
    bool valid = (desc.texture_count == 0 || desc.textures) && desc.texture_count <= SL_DRAW_MAX_TEXTURES &&
                 (desc.texture_xform_count == 0 || desc.texture_xforms) &&
                 desc.texture_xform_count <= 2 * SL_COMBINER_MAX_TEXGENS && (desc.light_count == 0 || desc.lights) &&
                 desc.light_count <= SL_COMBINER_MAX_LIGHTS;
    // A texture matrix's zero handle is the identity.
    for (uint32_t i = 0; valid && i < desc.texture_xform_count; ++i)
        valid = zero_or_of_frame(f, desc.texture_xforms[i].id, f.xform_count);
    // As is a light's: it adds nothing.
    for (uint32_t i = 0; valid && i < desc.light_count; ++i)
        valid = zero_or_of_frame(f, desc.lights[i].id, f.light_count);
    return valid && valid_weights(desc.morph_weights, desc.morph_weight_count);
}

// Whether an instance leaves section s out.
bool skipped(const sl_instance_desc& desc, uint32_t s) {
    return desc.sections && (desc.sections[s].flags & SL_INSTANCE_SECTION_SKIP);
}

// The draw an instance records for section s, its transforms the instance's joints before the section's joint map.
sl_draw_desc section_draw(const Model& model, uint32_t s, const sl_instance_desc& desc) {
    const sl_model_section& section = model.sections[s];
    sl_draw_desc d{};
    d.mesh = model.meshes[section.mesh];
    d.range = section.range;
    d.material = section.material;
    d.xforms = desc.joints;
    d.xform_count = section.joints ? section.joint_count : desc.joint_count;
    d.color = section.color;
    d.cls = section.cls;
    d.flags = section.flags;
    d.textures = section.textures;
    d.texture_count = section.texture_count;
    d.combiner_params = section.combiner_params;
    d.anchor = desc.anchor;
    d.morph_weights = desc.morph_weights;
    d.morph_weight_count = desc.morph_weight_count;
    if (desc.cls != SL_DRAW_CLASS_UNKNOWN)
        d.cls = desc.cls;
    d.flags |= desc.flags;
    if (!desc.sections)
        return d;
    const sl_instance_section& o = desc.sections[s];
    if (o.flags & SL_INSTANCE_SECTION_ORDER_INDEPENDENT)
        d.flags |= SL_DRAW_ORDER_INDEPENDENT;
    if (o.mesh.id) {
        d.mesh = o.mesh;
        d.range = o.range;
    }
    if (o.material.id)
        d.material = o.material;
    if (o.color)
        d.color = *o.color;
    if (o.combiner_params)
        d.combiner_params = o.combiner_params;
    if (o.texture_count) {
        d.textures = o.textures;
        d.texture_count = o.texture_count;
    }
    d.texture_xforms = o.texture_xforms;
    d.texture_xform_count = o.texture_xform_count;
    d.lights = o.lights;
    d.light_count = o.light_count;
    return d;
}

// A copy's format, flags, filter and gamma; its view, texture and source are checked elsewhere.
bool valid_copy(const sl_copy_desc& desc) {
    const uint32_t format = raw(desc.format);
    return (format <= SL_COPY_GB8 || format == SL_COPY_XFB) && (desc.flags & ~0x1FFu) == 0 && desc.filter[0] <= 126 &&
           desc.filter[1] <= 189 && desc.filter[2] <= 126 && desc.gamma >= 0.0f && std::isfinite(desc.gamma);
}

uint32_t or_default(uint32_t value, uint32_t fallback) { return value ? value : fallback; }

// A table slot for a key that is a hash or a plain integer: the top bits of its Fibonacci product.
size_t slot_of(uint64_t key, uint32_t shift) { return static_cast<size_t>((key * 0x9e3779b97f4a7c15ull) >> shift); }

// The smallest power of two of at least `count` entries, at most 2^29, as the shift that slot_of takes for it.
uint32_t table_shift(uint64_t count) {
    uint32_t bits = 1;
    while (bits < 29 && (uint64_t{1} << bits) < count)
        ++bits;
    return 64 - bits;
}

// What a batch's draws share: everything but their transforms and anchor, the color as its bits.
struct DrawState {
    uint32_t mesh, first, count, material, xform_count, texture_count, cls, flags, params, texture_xform_count,
        light_count, color[4];
};
static_assert(std::has_unique_object_representations_v<DrawState>);

DrawState draw_state(const sl_draw_desc& d) {
    DrawState s{d.mesh.id,
                d.range.first,
                d.range.count,
                d.material.id,
                d.xform_count,
                d.texture_count,
                raw(d.cls),
                d.flags,
                d.combiner_params != nullptr,
                d.texture_xform_count,
                d.light_count,
                {}};
    std::memcpy(s.color, &d.color, sizeof s.color);
    return s;
}

inline bool words_equal_4(const void* a, const void* b, size_t bytes) {
#if defined(SL_PLATFORM_DREAMCAST) || defined(__SH4__)
    if (((reinterpret_cast<uintptr_t>(a) | reinterpret_cast<uintptr_t>(b) | bytes) & 3u) == 0u) {
        const auto* wa = static_cast<const uint32_t*>(a);
        const auto* wb = static_cast<const uint32_t*>(b);
        const size_t n = bytes >> 2;
        for (size_t i = 0; i < n; ++i)
            if (wa[i] != wb[i])
                return false;
        return true;
    }
#endif
    return std::memcmp(a, b, bytes) == 0;
}

bool same_state(const sl_draw_desc& a, const sl_draw_desc& b) {
    const DrawState sa = draw_state(a), sb = draw_state(b);
    return words_equal_4(&sa, &sb, sizeof sa) &&
           (!a.texture_count || words_equal_4(a.textures, b.textures, sizeof(sl_texture_binding) * a.texture_count)) &&
           (!a.combiner_params || words_equal_4(a.combiner_params, b.combiner_params, sizeof(sl_combiner_params))) &&
           (!a.texture_xform_count ||
            words_equal_4(a.texture_xforms, b.texture_xforms, sizeof(sl_xform) * a.texture_xform_count)) &&
           (!a.light_count || words_equal_4(a.lights, b.lights, sizeof(sl_light) * a.light_count)) &&
           a.morph_weight_count == b.morph_weight_count &&
           (!a.morph_weight_count ||
            words_equal_4(a.morph_weights, b.morph_weights, sizeof(float) * a.morph_weight_count));
}

// Fast cross-host deterministic 64-bit word hash for grouping draws by material and state.
inline uint64_t mix_word(uint64_t h, uint64_t w) {
    h ^= w + 0x9e3779b97f4a7c15ull;
    h *= 0xbf58476d1ce4e5b9ull;
    return h ^ (h >> 31);
}

inline uint64_t finalize_hash(uint64_t h) {
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
    return h ^ (h >> 31);
}

inline uint64_t hash_words_raw(const void* data, size_t bytes, uint64_t seed) {
    const auto* p = static_cast<const unsigned char*>(data);
    uint64_t h0 = seed ^ 0x243f6a8885a308d3ull;
    uint64_t h1 = seed + 0x9e3779b97f4a7c15ull;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    if ((reinterpret_cast<uintptr_t>(p) & 3u) == 0u) {
        const auto* w = static_cast<const uint32_t*>(data);
        while (bytes >= 16) {
            const uint64_t w0 = uint64_t{w[0]} | (uint64_t{w[1]} << 32);
            const uint64_t w1 = uint64_t{w[2]} | (uint64_t{w[3]} << 32);
            h0 = mix_word(h0, w0);
            h1 = mix_word(h1, w1);
            w += 4;
            bytes -= 16;
        }
        uint64_t h = h0 ^ (h1 * 0x94d049bb133111ebull);
        if (bytes >= 8) {
            h = mix_word(h, uint64_t{w[0]} | (uint64_t{w[1]} << 32));
            w += 2;
            bytes -= 8;
        }
        if (bytes >= 4) {
            h = mix_word(h, w[0]);
            w += 1;
            bytes -= 4;
        }
        p = reinterpret_cast<const unsigned char*>(w);
        if (bytes) {
            uint64_t tail = 0;
            for (size_t i = 0; i < bytes; ++i)
                tail |= uint64_t{p[i]} << (i * 8);
            h = mix_word(h, tail);
        }
        return h;
    }
#endif
    while (bytes >= 16) {
        h0 = mix_word(h0, sl_load_le64(p));
        h1 = mix_word(h1, sl_load_le64(p + 8));
        p += 16;
        bytes -= 16;
    }
    uint64_t h = h0 ^ (h1 * 0x94d049bb133111ebull);
    if (bytes >= 8) {
        h = mix_word(h, sl_load_le64(p));
        p += 8;
        bytes -= 8;
    }
    if (bytes >= 4) {
        h = mix_word(h, sl_load_le32(p));
        p += 4;
        bytes -= 4;
    }
    if (bytes) {
        uint64_t tail = 0;
        for (size_t i = 0; i < bytes; ++i)
            tail |= uint64_t{p[i]} << (i * 8);
        h = mix_word(h, tail);
    }
    return h;
}

// A hash of a draw's material and its textures with their samplers: the draws of one bind one material's pipelines
// and the same textures.
uint64_t material_hash(const sl_draw_desc& d) {
    uint64_t h = mix_word(0x243f6a8885a308d3ull, d.material.id);
    if (d.texture_count)
        h = hash_words_raw(d.textures, sizeof(sl_texture_binding) * d.texture_count, h);
    return finalize_hash(h);
}

uint64_t state_hash(const sl_draw_desc& d, uint64_t mat_hash) {
    uint64_t h0 = mat_hash ^ 0x243f6a8885a308d3ull;
    uint64_t h1 = mat_hash + 0x9e3779b97f4a7c15ull;
    h0 = mix_word(h0, uint64_t{d.mesh.id} | (uint64_t{d.range.first} << 32));
    h1 = mix_word(h1, uint64_t{d.range.count} | (uint64_t{d.material.id} << 32));
    h0 = mix_word(h0, uint64_t{d.xform_count} | (uint64_t{d.texture_count} << 32));
    h1 = mix_word(h1, uint64_t{raw(d.cls)} | (uint64_t{d.flags} << 32));
    h0 = mix_word(h0, uint64_t{d.combiner_params != nullptr} | (uint64_t{d.texture_xform_count} << 32));
    h1 = mix_word(h1, uint64_t{d.light_count} | (uint64_t{std::bit_cast<uint32_t>(d.color.x)} << 32));
    uint64_t col_yz;
    std::memcpy(&col_yz, &d.color.y, 8);
    h0 = mix_word(h0, col_yz);
    h1 = mix_word(h1, std::bit_cast<uint32_t>(d.color.w));
    uint64_t h = h0 ^ (h1 * 0x94d049bb133111ebull);
    if (d.combiner_params)
        h = hash_words_raw(d.combiner_params, sizeof(sl_combiner_params), h);
    if (d.texture_xform_count)
        h = hash_words_raw(d.texture_xforms, sizeof(sl_xform) * d.texture_xform_count, h);
    if (d.light_count)
        h = hash_words_raw(d.lights, sizeof(sl_light) * d.light_count, h);
    // A draw without weights hashes as before they were.
    if (d.morph_weight_count)
        h = hash_words_raw(d.morph_weights, sizeof(float) * d.morph_weight_count, h ^ d.morph_weight_count);
    return finalize_hash(h);
}

bool same_key(const IdIndex& a, const IdIndex& b) { return a.id == b.id && a.index == b.index; }
bool same_key(const InstanceKey& a, const InstanceKey& b) {
    return a.id == b.id && a.model == b.model && a.section == b.section && a.draw == b.draw;
}

// Sorts n keys, by the memo's sort when held: the same input, key for key, takes its kept output; another is sorted
// and kept.
template <class T, class Less>
void sort_kept(T* keys, uint32_t n, PrepareMemo::Sort<T>* kept, Less less) {
    if (n <= 1 || std::is_sorted(keys, keys + n, less))
        return;
    if (kept && kept->count == n &&
        std::equal(keys, keys + n, kept->in.data(), [](const T& a, const T& b) { return same_key(a, b); })) {
        std::copy(kept->out.data(), kept->out.data() + n, keys);
        return;
    }
    if (kept)
        std::copy(keys, keys + n, kept->in.data());
    std::sort(keys, keys + n, less);
    if (kept) {
        std::copy(keys, keys + n, kept->out.data());
        kept->count = n;
    }
}

// The frame's drawing order (frame.hpp, order). Each run of order-independent draws is grouped by material and
// textures, the groups in the order of their first draws, and within each group draws are grouped by state in the
// order of each state's first draw, then by index: a group binds its pipeline and textures once, draws of one state
// are next to each other, groups and states keep the game's order, and every host orders them alike. With the memo
// held, the views' first places and each place's input to the sorts the same as the kept ones take the kept order.
void order_draws_by_view(Frame& f) {
    uint32_t* first = f.view_first.data();
    uint32_t* order = f.order.data();
    std::fill(first, first + f.view_count + 1, 0u);
    for (uint32_t d = 0; d < f.draw_count; ++d)
        ++first[f.draws[d].view.id];
    for (uint32_t v = 1; v <= f.view_count; ++v)
        first[v] += first[v - 1];
    for (uint32_t d = 0; d < f.draw_count; ++d)
        order[first[f.draws[d].view.id - 1]++] = d;
    for (uint32_t v = f.view_count; v > 0; --v)
        first[v] = first[v - 1];
    first[0] = 0;
    std::fill(f.batch.data(), f.batch.data() + f.draw_count, 1u);
}

void order_draws(Frame& f, PrepareMemo* memo) {
    if (f.draw_keys.size() < f.draw_count && !f.draw_keys.resize(f.draw_count)) {
        order_draws_by_view(f);
        return;
    }
    uint32_t* first = f.view_first.data();
    uint32_t* order = f.order.data();
    std::fill(first, first + f.view_count + 1, 0u);
    for (uint32_t d = 0; d < f.draw_count; ++d)
        ++first[f.draws[d].view.id];
    for (uint32_t v = 1; v <= f.view_count; ++v)
        first[v] += first[v - 1];
    // Each view's start counts up past its draws to the next view's, then moves back.
    for (uint32_t d = 0; d < f.draw_count; ++d)
        order[first[f.draws[d].view.id - 1]++] = d;
    for (uint32_t v = f.view_count; v > 0; --v)
        first[v] = first[v - 1];
    first[0] = 0;

    const auto independent = [&](uint32_t k) {
        return (f.draws[order[k]].desc.flags & SL_DRAW_ORDER_INDEPENDENT) != 0;
    };
    IdIndex* keys = f.draw_keys.data();
    const auto before = [](const IdIndex& a, const IdIndex& b) {
        return a.id != b.id ? a.id < b.id : a.index < b.index;
    };
    // And, where the frame has unseen draws (sl_frame_unseen), a state's seen draws before its unseen ones, so each
    // makes one batch.
    const uint8_t* unseen = f.unseen.data();
    const auto before_seen = [unseen](const IdIndex& a, const IdIndex& b) {
        return a.id != b.id                         ? a.id < b.id
               : unseen[a.index] != unseen[b.index] ? unseen[a.index] < unseen[b.index]
                                                    : a.index < b.index;
    };
    // With the memo: each place's input to the sorts below, which is all they read, and whether the views' first
    // places and every place's input are the kept ones.
    PrepareMemo::Place* places = memo ? memo->new_places.data() : nullptr;
    uint64_t* states = memo ? memo->states.data() : nullptr;
    bool kept = false;
    if (memo) {
        for (uint32_t v = 0; v < f.view_count; ++v) {
            for (uint32_t k = first[v]; k < first[v + 1];) {
                if (!independent(k)) {
                    places[k] = {order[k], uint32_t{f.unseen[order[k]]} << 1, 0, 0};
                    ++k;
                    continue;
                }
                uint32_t end = k + 1;
                while (end < first[v + 1] && independent(end))
                    ++end;
                const bool run = end - k > 1;
                for (; k < end; ++k) {
                    places[k] = {order[k], 1u | uint32_t{f.unseen[order[k]]} << 1, 0, 0};
                    if (run) {
                        const sl_draw_desc& d = f.draws[order[k]].desc;
                        const uint64_t mh = material_hash(d);
                        places[k].material = mh;
                        places[k].state = states[order[k]] = state_hash(d, mh) >> 32;
                    }
                }
            }
        }
        static_assert(std::has_unique_object_representations_v<PrepareMemo::Place>, "compared by its bytes");
        kept = memo->draws == f.draw_count && memo->views == f.view_count &&
               std::equal(first, first + f.view_count + 1, memo->view_first.data()) &&
               (f.draw_count == 0 ||
                std::memcmp(places, memo->places.data(), sizeof(PrepareMemo::Place) * f.draw_count) == 0);
        if (kept)
            std::copy(memo->order.data(), memo->order.data() + f.draw_count, order);
    }
    // Whether the draw at position k shares HUD and shadow/blocker class bits while classed: a batch's draws must agree
    // on HUD placement, shadow casting, sky-caster routing, and flat-layer exclusion.
    const bool classed = f.classes.size() >= f.draw_count;
    const auto class_tag = [&](uint32_t k) -> uint32_t {
        if (!classed)
            return 0u;
        const DrawClass& c = f.classes[order[k]];
        return (c.cls == SL_DRAW_CLASS_HUD ? 1u : 0u) | (c.sky_casts ? 2u : 0u) | (c.layer ? 4u : 0u) |
               ((c.flags & SL_DRAW_CASTS_SHADOWS) ? 8u : 0u) | (c.soft_particle ? 16u : 0u) |
               (static_cast<uint32_t>(c.effect_fx) << 5);
    };
    for (uint32_t v = 0; v < f.view_count; ++v) {
        for (uint32_t k = first[v]; k < first[v + 1];) {
            if (!independent(k)) {
                f.batch[k++] = 1;
                continue;
            }
            uint32_t end = k + 1;
            while (end < first[v + 1] && independent(end))
                ++end;
            if (end - k > 1 && !kept) {
                // The groups, by material and textures, then index, so each group's first draw leads it.
                for (uint32_t j = k; j < end; ++j)
                    keys[j] = {places ? places[j].material : material_hash(f.draws[order[j]].desc), order[j]};
                std::sort(keys + k, keys + end, before);
                // Then by the group's first draw and each state's first draw, so states keep the game's first-seen
                // order regardless of handle generation IDs while batching identical states together.
                for (uint32_t a = k; a < end;) {
                    uint32_t b = a + 1;
                    while (b < end && keys[b].id == keys[a].id)
                        ++b;
                    const uint64_t group = uint64_t{keys[a].index} << 32;
                    for (uint32_t j = a; j < b; ++j)
                        keys[j].id =
                            states ? states[keys[j].index] : state_hash(f.draws[keys[j].index].desc, keys[j].id) >> 32;
                    std::sort(keys + a, keys + b, before);
                    for (uint32_t sa = a; sa < b;) {
                        uint32_t sb = sa + 1;
                        while (sb < b && keys[sb].id == keys[sa].id)
                            ++sb;
                        const uint64_t sub = group | keys[sa].index;
                        for (uint32_t j = sa; j < sb; ++j)
                            keys[j].id = sub;
                        sa = sb;
                    }
                    a = b;
                }
                if (f.any_unseen)
                    std::sort(keys + k, keys + end, before_seen);
                else
                    std::sort(keys + k, keys + end, before);
                for (uint32_t j = k; j < end; ++j)
                    order[j] = keys[j].index;
            }
            while (k < end) {
                const uint32_t tag = class_tag(k);
                uint32_t n = 1;
                while (k + n < end && same_state(f.draws[order[k]].desc, f.draws[order[k + n]].desc) &&
                       class_tag(k + n) == tag && unseen[order[k + n]] == unseen[order[k]])
                    ++n;
                f.batch[k] = n;
                k += n;
            }
        }
    }
    if (memo && !kept) {
        memo->draws = f.draw_count;
        memo->views = f.view_count;
        std::copy(first, first + f.view_count + 1, memo->view_first.data());
        memo->places.swap(memo->new_places);
        std::copy(order, order + f.draw_count, memo->order.data());
    }
}

} // namespace

bool PrepareMemo::allocate(const Capacities& caps) {
    xform_ids.count = instance_keys.count = mesh_ids.count = 0;
    draws = UINT32_MAX;
    views = 0;
    prev_id_mask = 0;
    prev_id_shift = 0;
    const size_t table_size = std::min<size_t>(std::bit_ceil(std::max<size_t>(size_t{caps.xforms} * 2, 16u)), 1u << 22);
    return prev_xforms.allocate(caps.xforms) && cur_xforms.allocate(caps.xforms) && world_same.resize(caps.xforms) &&
           matched_prev.resize(caps.xforms) && prev_id_table.resize(table_size) && xform_ids.in.resize(caps.xforms) &&
           xform_ids.out.resize(caps.xforms) && instance_keys.in.resize(caps.draws) &&
           instance_keys.out.resize(caps.draws) && mesh_ids.in.resize(caps.frame_meshes) &&
           mesh_ids.out.resize(caps.frame_meshes) && view_first.resize(size_t{caps.views} + 1) &&
           places.resize(caps.draws) && order.resize(caps.draws) && new_places.resize(caps.draws) &&
           states.resize(caps.draws);
}

sl_result Renderer::init(const sl_render_desc& asked) {
    if (initialized_)
        return SL_ERROR_ALREADY_INITIALIZED;
    // The sinks read the post chain during init, never NULL.
    sl_render_desc desc = asked;
    const sl_post_desc post_defaults{};
    if (!desc.post)
        desc.post = &post_defaults;
    if (raw(desc.sink) > SL_RENDER_SINK_GPU || raw(desc.backend) > SL_GPU_BACKEND_GL1 ||
        !(desc.snap_distance >= 0.0f) || !std::isfinite(desc.snap_distance) || desc.render_scale > 16 ||
        (desc.aspect_width == 0) != (desc.aspect_height == 0) || !valid_post(*desc.post) ||
        !valid_samples(desc.samples) || desc.max_pipelines > gpu_max_pipelines ||
        desc.max_samplers > gpu_max_samplers || desc.max_specializations > gpu_max_specializations ||
        desc.frames_in_flight > 3 || !(desc.world_meter >= 0.0f) || !std::isfinite(desc.world_meter) ||
        !(desc.companion_shadow_reach >= 0.0f) || !std::isfinite(desc.companion_shadow_reach))
        return SL_ERROR_INVALID_ARGUMENT;
    // A view's, transform's or light's number in its frame must fit a handle's index bits.
    caps_.views = std::min(or_default(desc.max_views, 16), handle_index_mask);
    caps_.draws = or_default(desc.max_draws, 4096);
    caps_.xforms = std::min(or_default(desc.max_xforms, 4096), handle_index_mask);
    caps_.xform_refs = or_default(desc.max_xform_refs,
                                  static_cast<uint32_t>(std::min<uint64_t>(uint64_t{caps_.draws} * 2, UINT32_MAX)));
    caps_.texture_refs = or_default(desc.max_texture_refs, caps_.draws);
    caps_.snaps = or_default(desc.max_snaps, 256);
    caps_.copies = or_default(desc.max_copies, 64);
    caps_.owner_depth = or_default(desc.max_owner_depth, 16);
    // A frame mesh's handle is its index + 1, which must fit a handle's index bits.
    caps_.frame_meshes = std::min(or_default(desc.max_frame_meshes, 256), handle_max_slots - 1);
    caps_.frame_mesh_bytes = std::min<uint32_t>(or_default(desc.max_frame_mesh_bytes, 1u << 20), 1u << 30);
    caps_.lights = std::min(or_default(desc.max_lights, 256), handle_index_mask);
    caps_.light_refs = or_default(desc.max_light_refs,
                                  static_cast<uint32_t>(std::min<uint64_t>(uint64_t{caps_.draws} * 2, UINT32_MAX)));
    caps_.morph_weights = or_default(desc.max_morph_weights, 4096);
    snap_distance_ = desc.snap_distance;
    classes_.set_world_meter(desc.world_meter);
    classes_.set_companion_shadow_reach(desc.companion_shadow_reach);
    const uint32_t max_meshes = std::min(or_default(desc.max_meshes, default_resources), handle_max_slots);
    const uint32_t max_materials = std::min(or_default(desc.max_materials, default_resources), handle_max_slots);
    resources_.meshes = HandlePool<Mesh, resource_pool_block>(max_meshes);
    const uint32_t max_textures = std::min(or_default(desc.max_textures, default_resources), handle_max_slots);
    resources_.materials = HandlePool<Material, resource_pool_block>(max_materials);
    resources_.textures = HandlePool<Texture, resource_pool_block>(max_textures);
    const uint32_t max_models = std::min(or_default(desc.max_models, default_resources), handle_max_slots);
    models_ = HandlePool<Model, resource_pool_block>(max_models);

    for (Frame& frame : frames_)
        if (!frame.allocate(caps_))
            return SL_ERROR_OUT_OF_MEMORY;
    if (!forgets_.resize(caps_.snaps) ||
        !pending_.resize(size_t{max_meshes} + max_materials + max_textures + max_models) ||
        !texgen_uses_.resize(max_materials) || !material_glows_.resize(max_materials) ||
        !out_xforms_.resize(caps_.xforms) || !out_views_.resize(caps_.views) ||
        !alone_zeros_.resize(std::max({caps_.xforms, caps_.views, caps_.frame_meshes})))
        return SL_ERROR_OUT_OF_MEMORY; // alone_zeros_ stays zero
    if constexpr (slot_count > 2) {
        if (!xform_match_.resize(caps_.xforms) || !xform_cause_.resize(caps_.xforms) ||
            !xform_relative_.resize(caps_.xforms) || !view_match_.resize(caps_.views) ||
            !wrap_candidates_.resize(caps_.xforms) || !xform_wrap_.resize(caps_.xforms) ||
            !wrap_shifts_.resize(caps_.xforms) || !camera_pairs_.resize(caps_.views) ||
            !view_candidates_.resize(caps_.views) || !view_jumps_.resize(caps_.views) ||
            !shown_xforms_.resize(caps_.xforms) || !shown_views_.resize(caps_.views) ||
            !previous_xforms_.resize(caps_.xforms) || !xform_history_.resize(caps_.xforms) ||
            !previous_cameras_.resize(caps_.views) || !view_history_.resize(caps_.views) ||
            !draw_match_.resize(caps_.draws) || !blended_draws_.resize(caps_.draws) ||
            !draw_blends_.resize(caps_.draws) || !mesh_match_.resize(caps_.frame_meshes) ||
            !mesh_cause_.resize(caps_.frame_meshes) || !previous_meshes_.resize(caps_.frame_meshes) ||
            !place_draws_.resize(caps_.frame_meshes) || !prev_place_draws_.resize(caps_.frame_meshes) ||
            !placed_.resize(caps_.frame_meshes) || !prev_placed_.resize(caps_.frame_meshes) ||
            !prev_taken_.resize(caps_.frame_meshes) || !xform_cross_.resize(caps_.xforms) ||
            !xform_same_.resize(caps_.xforms) || !xform_hold_.resize(caps_.xforms))
            return SL_ERROR_OUT_OF_MEMORY;
    }
#if defined(SL_PLATFORM_CONSOLE)
    // Skip PrepareMemo on low-RAM consoles: saves ~450 KiB of permanent RAM while prepare() still runs identically.
    memo_enabled_ = false;
#else
    if (!memo_.allocate(caps_))
        return SL_ERROR_OUT_OF_MEMORY;
    memo_enabled_ = true;
#endif
    // sl_owner_id's pairs in a frame, and the owners retired and still in use, each as many as a frame's transforms,
    // draws and frame meshes, which the ids go to, in a table of twice as many slots. retired_ and retired_spare_
    // allocate lazily on the first owner_retire() call.
    if constexpr (slot_count > 2) {
        const uint64_t owned = std::min<uint64_t>(uint64_t{caps_.xforms} + caps_.draws + caps_.frame_meshes, 1u << 28);
        pair_shift_ = retired_shift_ = table_shift(owned * 2);
        pair_limit_ = retired_limit_ = static_cast<uint32_t>(owned);
        const size_t slots = size_t{1} << (64 - pair_shift_);
        if (!pair_counts_.resize(slots))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    const bool hash = (desc.flags & SL_RENDER_HASH_FRAMES) != 0;
    capture_frames_ = (desc.flags & SL_RENDER_CAPTURE_FRAMES) != 0;
    on_gpu_ = desc.sink == SL_RENDER_SINK_GPU;
    init_desc_ = desc;
    init_post_ = *desc.post;
    init_desc_.post = &init_post_;
    init_has_pipeline_cache_ = desc.pipeline_cache != nullptr;
    if (desc.pipeline_cache) {
        if (!init_pipeline_cache_.assign(desc.pipeline_cache))
            return SL_ERROR_OUT_OF_MEMORY;
        init_desc_.pipeline_cache = init_pipeline_cache_.c_str();
    } else {
        init_pipeline_cache_.clear();
        init_desc_.pipeline_cache = nullptr;
    }
    max_meshes_ = max_meshes;
    max_materials_ = max_materials;
    max_textures_ = max_textures;
    hash_ = hash;
    if (on_gpu_) {
        const char* env_backend = std::getenv("SONAR_GPU_BACKEND");
        const bool want_gl1 =
            desc.backend == SL_GPU_BACKEND_GL1 ||
            (desc.backend == SL_GPU_BACKEND_AUTO && env_backend && std::strcmp(env_backend, "gl1") == 0);
        sl_result result = SL_ERROR_UNSUPPORTED;
        if (want_gl1) {
            result = create_fixed_sink(desc, max_meshes, max_materials, max_textures, hash, &sink_);
        } else {
            result = create_gpu_sink(desc, max_meshes, max_materials, max_textures, hash, &sink_);
            if (result == SL_ERROR_UNSUPPORTED && desc.backend == SL_GPU_BACKEND_AUTO && gpu::has_fixed_driver())
                result = create_fixed_sink(desc, max_meshes, max_materials, max_textures, hash, &sink_);
        }
        if (result != SL_OK)
            return result;
    } else {
        sink_ = mem_new<NullSink>(hash, or_default(desc.width, 640), or_default(desc.height, 480));
        if (!sink_)
            return SL_ERROR_OUT_OF_MEMORY;
    }
    for (uint32_t i = 0; i < slot_count; ++i) {
        preparations_[i].renderer = this;
        preparations_[i].frame = &frames_[i];
        frames_[i].slot = i;
    }
    // Without a worker, each submit prepares its frame before it returns. Single-core consoles prepare inline to avoid
    // a 64 KiB thread stack and extra scheduling handoffs.
#if !defined(SL_PLATFORM_DREAMCAST) && !defined(SL_PLATFORM_PSP) && !defined(SL_PLATFORM_3DS) &&                       \
    !defined(SL_PLATFORM_PS2)
    (void)jobs_.start(1, slot_count);
#endif
    packs_.init(*sink_);
    initialized_ = true;
    return SL_OK;
}

void Renderer::shutdown() {
    if (!initialized_)
        return;
    jobs_.stop(); // every frame prepared
    free_capture(capture_);
    capture_ = nullptr;
    capture_frames_ = false;
    classes_.shutdown(resources_); // its load stopped, before the meshes and textures it marked go
    resources_.meshes.for_each([this](uint32_t id, Mesh&) { sink_->mesh_destroyed(id); });
    resources_.materials.for_each([this](uint32_t id, Material&) { sink_->material_destroyed(id); });
    resources_.textures.for_each([this](uint32_t id, Texture&) { sink_->texture_destroyed(id); });
    resources_.meshes.clear();
    resources_.materials.clear();
    resources_.textures.clear();
    models_.clear();
    packs_.shutdown(); // its loads finished, before the sink they check against goes
    sink_->destroy();
    sink_ = nullptr;
    recording_ = nullptr;
    pending_count_ = forget_count_ = 0;
    recording_slot_ = latest_[0] = latest_[1] = held_[0] = held_[1] = none;
    copied_serial_.store(0, std::memory_order_relaxed);
    initialized_ = false;
}

sl_result Renderer::switch_backend(sl_gpu_backend backend, const char* driver) {
    if (!initialized_ || !on_gpu_ || !sink_)
        return SL_ERROR_UNSUPPORTED;
    const char* const want_driver = driver && *driver ? driver : nullptr;
    {
        const std::shared_lock lock(sink_mutex_);
        const sl_gpu_backend cur_backend = sink_->active_backend();
        const char* const cur_driver = sink_->backend_driver();
        if (backend == SL_GPU_BACKEND_GL && cur_backend == SL_GPU_BACKEND_GL)
            return SL_OK;
        if (backend == SL_GPU_BACKEND_GL1 && cur_backend == SL_GPU_BACKEND_GL1)
            return SL_OK;
        if (backend == SL_GPU_BACKEND_SDLGPU && cur_backend == SL_GPU_BACKEND_SDLGPU &&
            (!want_driver || (cur_driver && std::strcmp(cur_driver, want_driver) == 0)))
            return SL_OK;
        if (backend == SL_GPU_BACKEND_AUTO && !want_driver && cur_backend == SL_GPU_BACKEND_SDLGPU)
            return SL_OK;
    }

    sl_result switch_result = SL_OK;
    {
        // Lock order: sink_mutex_ -> present_mutex_ -> mutex_.
        const std::unique_lock sink_lock(sink_mutex_);
        const std::lock_guard presenting(present_mutex_);
        for (Preparation& p : preparations_)
            jobs_.wait(p.done);
        sink_->release_shown(false);

        const sl_gpu_backend prev_backend = sink_->active_backend();
        char prev_driver[16] = {};
        std::snprintf(prev_driver, sizeof prev_driver, "%s", sink_->backend_driver());
        SinkState saved{};
        sink_->save_state(saved);

        const bool packs_was_on = packs_.on();
        packs_.shutdown();

        // Tear down the old GPU device completely before initializing the new backend so drivers that share
        // process-wide graphics state (e.g. NVIDIA Vulkan/EGL on Linux, exclusive swapchains on Windows) never collide.
        if (WindowSystem* windows = window_system())
            windows->detach_gpu_for_switch();
        sink_->destroy();
        sink_ = nullptr;

        sl_render_desc desc = init_desc_;
        desc.post = &init_post_;
        desc.pipeline_cache = init_has_pipeline_cache_ ? init_pipeline_cache_.c_str() : nullptr;
        desc.backend = backend;

        RenderSink* new_sink = nullptr;
        if (backend == SL_GPU_BACKEND_GL1) {
            switch_result = create_fixed_sink(desc, max_meshes_, max_materials_, max_textures_, hash_, &new_sink);
        } else {
            switch_result =
                create_gpu_sink(desc, max_meshes_, max_materials_, max_textures_, hash_, &new_sink, want_driver,
                                /*ignore_env=*/true);
        }
        if (switch_result != SL_OK) {
            // Roll back onto the previous working backend so the game keeps rendering uninterrupted.
            desc.backend = prev_backend;
            if (prev_backend == SL_GPU_BACKEND_GL1) {
                (void)create_fixed_sink(desc, max_meshes_, max_materials_, max_textures_, hash_, &new_sink);
            } else {
                const char* const rollback_driver =
                    prev_backend == SL_GPU_BACKEND_SDLGPU && prev_driver[0] ? prev_driver : nullptr;
                if (create_gpu_sink(desc, max_meshes_, max_materials_, max_textures_, hash_, &new_sink, rollback_driver,
                                    /*ignore_env=*/true) != SL_OK) {
                    desc.backend = SL_GPU_BACKEND_AUTO;
                    (void)create_gpu_sink(desc, max_meshes_, max_materials_, max_textures_, hash_, &new_sink, nullptr,
                                          /*ignore_env=*/true);
                }
            }
            if (!new_sink) {
                SL_ERROR("render", "failed to restore previous GPU backend after failed switch");
                return switch_result;
            }
        }

        sink_ = new_sink;
        sink_->restore_state(saved);

        // Replay every material, texture, and mesh still in the pools (including deferred releases still referenced
        // by live frame slots until collect() reclaims them).
        resources_.materials.for_each([&](uint32_t id, const Material& m) { sink_->material_created(id, m); });
        resources_.textures.for_each([&](uint32_t id, const Texture& t) {
            sink_->texture_created(id, t, t.data.empty() ? nullptr : t.data.data());
        });
        resources_.meshes.for_each([&](uint32_t id, const Mesh& m) {
            const size_t vertex_bytes = size_t{m.vertex_count} * m.vertex_stride;
            const void* vertices = vertex_bytes && m.data.size() >= vertex_bytes ? m.data.data() : nullptr;
            const void* indices = m.index_format != SL_INDEX_NONE && m.data.size() > vertex_bytes
                                      ? m.data.data() + vertex_bytes
                                      : nullptr;
            const uint32_t* term_starts = m.terms && !m.term_starts.empty() ? m.term_starts.data() : nullptr;
            const sl_mesh_term* terms = m.terms && !m.term_list.empty() ? m.term_list.data() : nullptr;
            const float* morph_positions = m.morph_target_count && !m.morph.empty() ? m.morph.data() : nullptr;
            const size_t morph_deltas = size_t{m.morph_target_count} * (m.terms ? m.term_count : m.vertex_count) * 3;
            const float* morph_normals = morph_positions && m.morph_normals && m.morph.size() >= 2 * morph_deltas
                                             ? m.morph.data() + morph_deltas
                                             : nullptr;
            sink_->mesh_created(id, m, vertices, indices, term_starts, terms, morph_positions, morph_normals);
        });

        // Re-submit, classify, and prepare all live frame slots in ascending serial order so the very next present
        // draws seamlessly with zero missing frame meshes or pipelines.
        uint32_t live_slots[slot_count];
        uint32_t live_count = 0;
        {
            const std::lock_guard lock(mutex_);
            for (const uint32_t s : {latest_[0], latest_[1], held_[0], held_[1]}) {
                if (s == none || frames_[s].serial == 0)
                    continue;
                bool dup = false;
                for (uint32_t j = 0; j < live_count; ++j)
                    dup = dup || live_slots[j] == s;
                if (!dup)
                    live_slots[live_count++] = s;
            }
        }
        for (uint32_t i = 1; i < live_count; ++i) {
            const uint32_t slot = live_slots[i];
            uint32_t j = i;
            while (j > 0 && frames_[live_slots[j - 1]].serial > frames_[slot].serial) {
                live_slots[j] = live_slots[j - 1];
                --j;
            }
            live_slots[j] = slot;
        }
        for (uint32_t i = 0; i < live_count; ++i) {
            Frame& f = frames_[live_slots[i]];
            sink_->submitted(f, resources_);
            if (!f.classes.empty())
                sink_->classified(f);
            sink_->prepare(f);
        }

        packs_.init(*sink_);
        if (packs_was_on) {
            packs_.set(true);
            packs_.set_levels(detail_applied_.mipmaps);
        }

        // Reset presenter history so the first present on the new GPU backend builds fresh GPU history buffers.
        matched_[0] = matched_[1] = 0;
        shown_serial_ = 0;
        shown_xform_count_ = 0;
        shown_view_count_ = 0;
        shown_worlds_ = false;
        filled_serial_ = 0;
        if (switch_result == SL_OK)
            SL_INFO("render", "switched GPU backend live to %s", sink_->backend_driver());
    }
    render_mark_video_settings();
    return switch_result;
}

// ---- Resources ------------------------------------------------------------------------------------------------

sl_mesh Renderer::mesh_create(const sl_mesh_desc& desc) {
    if (!valid_mesh(desc) || !valid_morph(desc))
        return {0};
    const std::shared_lock sink_lock(sink_mutex_);
    collect();
    // The vertices then the indices, zero where they are NULL, as the GPU sink has them, kept while the mesh lives:
    // what a setting turned on later needs of it is made from them (Mesh::data).
    // Embedded console builds use a single fixed-function sink with no live backend switching or RT/reflection
    // analysis, so retaining a second full CPU copy of every mesh in Renderer wastes megabytes of scarce main RAM.
    Vector<uint8_t> data;
    Vector<uint32_t> term_starts;
    Vector<sl_mesh_term> terms;
    const uint32_t targets = desc.morph_target_count;
    const float* morph_normals = targets ? desc.morph_normals : nullptr;
    Vector<float> morph;
#if !defined(SL_PLATFORM_CONSOLE)
    const size_t vertex_bytes = size_t{desc.vertex_count} * desc.vertex_stride;
    const uint32_t index_format = raw(desc.index_format);
    const size_t index_bytes =
        index_format == SL_INDEX_NONE ? 0 : size_t{desc.index_count} * (index_format == SL_INDEX_U32 ? 4u : 2u);
    if (!data.resize(vertex_bytes + index_bytes))
        return {0};
    if (desc.vertices && vertex_bytes)
        std::memcpy(data.data(), desc.vertices, vertex_bytes);
    if (desc.indices && index_bytes)
        std::memcpy(data.data() + vertex_bytes, desc.indices, index_bytes);
    // And its terms.
    if (desc.term_starts) {
        if (!term_starts.resize(size_t{desc.vertex_count} + 1) || !terms.resize(desc.term_count))
            return {0};
        std::memcpy(term_starts.data(), desc.term_starts, sizeof(uint32_t) * (size_t{desc.vertex_count} + 1));
        if (desc.term_count)
            std::memcpy(terms.data(), desc.terms, sizeof(sl_mesh_term) * desc.term_count);
    }
    // And its morph targets' deltas, a vertex's or with terms a term's: the positions', then the normals' or none.
    if (targets) {
        const size_t deltas = size_t{targets} * (desc.term_starts ? desc.term_count : desc.vertex_count) * 3;
        if (!morph.resize(morph_normals ? 2 * deltas : deltas))
            return {0};
        std::memcpy(morph.data(), desc.morph_positions, deltas * sizeof(float));
        if (morph_normals)
            std::memcpy(morph.data() + deltas, morph_normals, deltas * sizeof(float));
    }
#endif
    const uint32_t id = resources_.meshes.create();
    if (!id) {
        static bool mesh_full_logged = false;
        if (!mesh_full_logged) {
            mesh_full_logged = true;
            SL_WARN("render", "mesh pool full/oom (live=%u slots=%u max_meshes=%u pend=%u)",
                    static_cast<unsigned>(resources_.meshes.size()),
                    static_cast<unsigned>(resources_.meshes.slot_count()), static_cast<unsigned>(max_meshes_),
                    static_cast<unsigned>(pending_count_));
        }
        return {0};
    }
    Mesh& m = *resources_.meshes.get(id);
    m.data = std::move(data);
    m.terms = desc.term_starts != nullptr;
    m.term_count = desc.term_count;
    m.term_starts = std::move(term_starts);
    m.term_list = std::move(terms);
    m.vertex_count = desc.vertex_count;
    m.vertex_stride = desc.vertex_stride;
    m.index_count = desc.index_count;
    m.index_format = desc.index_format;
    m.primitive = desc.primitive;
    m.attribute_count = desc.attribute_count;
#if defined(SL_PLATFORM_DREAMCAST)
    m.attributes_create = desc.attributes;
#else
    std::memcpy(m.attributes, desc.attributes, sizeof(sl_vertex_attribute) * desc.attribute_count);
#endif
    bool has_joints = m.terms;
    for (uint32_t a = 0; a < desc.attribute_count; ++a)
        has_joints = has_joints || desc.attributes[a].semantic == SL_VERTEX_JOINTS;
    m.has_joints = has_joints;
    copy_name(m.name, desc.debug_name);
    m.morph_target_count = targets;
    m.morph_flags = targets ? desc.morph_flags : 0;
    m.morph_normals = morph_normals != nullptr;
    m.morph = std::move(morph);
    m.used_serial = serial_;
    if (!highest_joint(desc, m.highest_joint, m.element_joints, slot_count > 2)) {
        (void)resources_.meshes.destroy(id);
        return {0};
    }
    sink_->mesh_created(id, m, desc.vertices, desc.indices, desc.term_starts, desc.term_count ? desc.terms : nullptr,
                        targets ? desc.morph_positions : nullptr, morph_normals);
#if defined(SL_PLATFORM_DREAMCAST)
    m.attributes_create = nullptr;
#endif
    meshes_.fetch_add(1, std::memory_order_relaxed);
    return {id};
}

void Renderer::mesh_release(sl_mesh mesh) {
    const std::shared_lock sink_lock(sink_mutex_);
    Mesh* m = resources_.meshes.get(mesh.id);
    if (!m || m->released)
        return;
    m->released = true;
    m->last_serial = serial_;
    pending_[pending_count_++] = {mesh.id, Kind::mesh};
    collect();
}

sl_material Renderer::material_create(const sl_material_desc& desc) {
    if (!valid_material(desc))
        return {0};
    const std::shared_lock sink_lock(sink_mutex_);
    collect();
    const uint32_t id = resources_.materials.create();
    if (!id) {
        static bool mat_full_logged = false;
        if (!mat_full_logged) {
            mat_full_logged = true;
            SL_WARN("render", "material pool full/oom (live=%u slots=%u max_materials=%u pend=%u)",
                    static_cast<unsigned>(resources_.materials.size()),
                    static_cast<unsigned>(resources_.materials.slot_count()), static_cast<unsigned>(max_materials_),
                    static_cast<unsigned>(pending_count_));
        }
        return {0};
    }
    Material& m = *resources_.materials.get(id);
    m.blend = desc.blend;
    m.cull = desc.cull;
    m.flags = desc.flags;
    m.alpha_cutoff = desc.alpha_cutoff;
    m.blend_equation = desc.blend == SL_BLEND_CUSTOM ? desc.blend_equation : sl_blend_equation{};
    m.depth_compare = desc.flags & SL_MATERIAL_NO_DEPTH_TEST ? SL_DEPTH_LEQUAL : desc.depth_compare;
    m.depth_offset = desc.depth_offset;
    m.has_combiner = desc.combiner != nullptr;
#if !defined(SL_PLATFORM_CONSOLE)
    m.combiner = {};
    sl_combiner_desc& comb = m.combiner;
#else
    sl_combiner_desc comb{};
    m.combiner_create = desc.combiner ? &comb : nullptr;
#endif
    if (desc.combiner) {
        comb.stage_count = desc.combiner->stage_count;
        std::memcpy(comb.stages, desc.combiner->stages, sizeof(sl_combiner_stage) * desc.combiner->stage_count);
        std::memcpy(comb.swap, desc.combiner->swap, sizeof comb.swap);
        if (desc.combiner->alpha_test) {
            comb.alpha_test = 1;
            std::memcpy(comb.alpha_comp, desc.combiner->alpha_comp, sizeof comb.alpha_comp);
            std::memcpy(comb.alpha_ref, desc.combiner->alpha_ref, sizeof comb.alpha_ref);
            comb.alpha_op = desc.combiner->alpha_op;
        }
        comb.fog = desc.combiner->fog;
        comb.fog_range = desc.combiner->fog_range;
        comb.output = desc.combiner->output;
        comb.write = desc.combiner->write;
        if (desc.combiner->depth_texture) {
            comb.depth_texture = desc.combiner->depth_texture;
            comb.depth_format = desc.combiner->depth_format;
        }
        comb.early_depth = desc.combiner->early_depth;
        if (desc.combiner->constant_alpha) {
            comb.constant_alpha = 1;
            comb.constant_alpha_value = desc.combiner->constant_alpha_value;
        }
        comb.indirect_count = desc.combiner->indirect_count;
        std::memcpy(comb.indirects, desc.combiner->indirects,
                    sizeof(sl_combiner_indirect) * desc.combiner->indirect_count);
        comb.texgen_count = desc.combiner->texgen_count;
        std::memcpy(comb.texgens, desc.combiner->texgens, sizeof(sl_combiner_texgen) * desc.combiner->texgen_count);
        comb.channel_count = desc.combiner->channel_count;
        std::memcpy(comb.lighting, desc.combiner->lighting, sizeof comb.lighting);
    }
    copy_name(m.name, desc.debug_name);
    texgen_uses_[handle_index(id)] = texgen_use(m);
    material_glows_[handle_index(id)] = glows(m) ? 1 : 0;
    sink_->material_created(id, m);
#if defined(SL_PLATFORM_CONSOLE)
    m.combiner_create = nullptr;
#endif
    materials_.fetch_add(1, std::memory_order_relaxed);
    return {id};
}

void Renderer::material_release(sl_material material) {
    const std::shared_lock sink_lock(sink_mutex_);
    Material* m = resources_.materials.get(material.id);
    if (!m || m->released)
        return;
    m->released = true;
    m->last_serial = serial_;
    pending_[pending_count_++] = {material.id, Kind::material};
    collect();
}

sl_texture Renderer::texture_create(const sl_texture_desc& desc) {
    if (!valid_texture(desc))
        return {0};
    const std::shared_lock sink_lock(sink_mutex_);
    collect();
    const uint32_t id = resources_.textures.create();
    if (!id) {
        static bool tex_full_logged = false;
        if (!tex_full_logged) {
            tex_full_logged = true;
            SL_WARN("render", "texture pool full (max_textures=%u); increase sl_render_desc.max_textures",
                    static_cast<unsigned>(max_textures_));
        }
        return {0};
    }
    Texture& t = *resources_.textures.get(id);
    t.width = desc.width;
    t.height = desc.height;
    t.format = desc.format;
    t.mip_count = desc.mip_count ? desc.mip_count : 1;
    t.flags = desc.flags;
    t.used_serial = serial_;
    copy_name(t.name, desc.debug_name);
#if !defined(SL_PLATFORM_CONSOLE)
    if (on_gpu_ && (desc.flags & SL_TEXTURE_COPY_TARGET) == 0 && desc.data) {
        const uint64_t bytes = t.data_bytes();
        if (bytes && bytes <= SIZE_MAX && t.data.resize(static_cast<size_t>(bytes)))
            std::memcpy(t.data.data(), desc.data, static_cast<size_t>(bytes));
    }
#endif
    const bool dynamic = (desc.flags & SL_TEXTURE_DYNAMIC) != 0;
    if (capture_frames_)
        t.hash = texture_hash(t, desc.data);
    // Its means, from which a draw that gives light without a rule's color finds the color it shows (lights.hpp).
    // And its paint's busyness, from which a flat, level floor is found polished (reflections.hpp). Both are made of
    // every static texture, each from a bounded sample of its texels, as its data is at hand only now: added lights,
    // shadows and reflections turned on later find them on the textures made before. Dynamic textures skip this work.
#if !defined(SL_PLATFORM_CONSOLE)
    if (!dynamic) {
        t.mean_color = texture_mean(t, desc.data, &t.mean_alpha, &t.glow_color);
        t.paint_detail = paint_detail(t, desc.data);
    } else
#endif
    {
        (void)dynamic;
        t.paint_detail = detail_unmeasured;
    }
    // A pack's entry counts only while its packs are in use, and never for a copy target or dynamic texture.
    t.pack = 0;
    if (const uint32_t generation = texture_pack_generation();
        generation != 0 && (desc.flags & (SL_TEXTURE_COPY_TARGET | SL_TEXTURE_DYNAMIC)) == 0) {
        packs_.count_made();
        if (desc.pack && texture_pack_entry_generation(desc.pack) == generation)
            t.pack = desc.pack;
    }
    sink_->texture_created(id, t, desc.data);
    if (t.pack)
        packs_.texture_made(id, t, serial_);
    textures_.fetch_add(1, std::memory_order_relaxed);
    return {id};
}

sl_result Renderer::texture_update(sl_texture texture, const void* data) {
    if (!data)
        return SL_ERROR_INVALID_ARGUMENT;
    const std::shared_lock sink_lock(sink_mutex_);
    Texture* t = resources_.textures.get(texture.id);
    if (!t || t->released || (t->flags & SL_TEXTURE_DYNAMIC) == 0)
        return SL_ERROR_INVALID_ARGUMENT;
#if !defined(SL_PLATFORM_CONSOLE)
    if (on_gpu_) {
        const uint64_t bytes = t->data_bytes();
        if (bytes && bytes <= SIZE_MAX && t->data.resize(static_cast<size_t>(bytes)))
            std::memcpy(t->data.data(), data, static_cast<size_t>(bytes));
    }
#endif
    if (capture_frames_)
        t->hash = texture_hash(*t, data);
    sink_->texture_updated(texture.id, *t, data);
    return SL_OK;
}

void Renderer::texture_set_pack(sl_texture texture, uint64_t pack) {
    const std::shared_lock sink_lock(sink_mutex_);
    // An entry of the packs in use stays: a texture's names, and so its entry, are the same while they are.
    Texture* t = resources_.textures.get(texture.id);
    const uint32_t generation = texture_pack_generation();
    if (!t || t->released || generation == 0 || (t->flags & SL_TEXTURE_COPY_TARGET) != 0 ||
        (t->pack && texture_pack_entry_generation(t->pack) == generation))
        return;
    packs_.count_made();
    t->pack = pack && texture_pack_entry_generation(pack) == generation ? pack : 0;
    if (t->pack)
        packs_.texture_made(texture.id, *t, serial_);
    else
        sink_->texture_kept(texture.id); // drawn as it is, so its levels may be made
}

void Renderer::texture_set_names(sl_texture texture, const char* const* names, uint32_t count) {
    Texture* t = resources_.textures.get(texture.id);
    if (t && !t->released)
        classes_.set_names(*t, names, count);
}

void Renderer::texture_release(sl_texture texture) {
    const std::shared_lock sink_lock(sink_mutex_);
    Texture* t = resources_.textures.get(texture.id);
    if (!t || t->released)
        return;
    t->released = true;
    t->last_serial = serial_;
    packs_.texture_released(texture.id);
    pending_[pending_count_++] = {texture.id, Kind::texture};
    collect();
}

sl_model Renderer::model_create(const sl_model_desc& desc) {
    bool valid = desc.mesh_count && desc.meshes && desc.section_count && desc.sections && desc.joint_count;
    size_t textures = 0, joints = 0, params = 0;
    for (uint32_t s = 0; valid && s < desc.section_count; ++s) {
        const sl_model_section& section = desc.sections[s];
        valid = section.mesh < desc.mesh_count && (section.joint_count == 0 || section.joints) &&
                section.texture_count <= SL_DRAW_MAX_TEXTURES && (section.texture_count == 0 || section.textures);
        for (uint32_t n = 0; valid && n < section.joint_count; ++n)
            valid = section.joints[n] < desc.joint_count;
        textures += section.texture_count;
        joints += section.joint_count;
        params += section.combiner_params ? 1 : 0;
    }
    if (!valid)
        return {0};
    const std::shared_lock sink_lock(sink_mutex_);
    collect();
    const uint32_t id = models_.create();
    if (!id) {
        static bool model_full_logged = false;
        if (!model_full_logged) {
            model_full_logged = true;
            SL_WARN("render", "model pool full/oom (live=%u slots=%u max_models=%u pend=%u)",
                    static_cast<unsigned>(models_.size()), static_cast<unsigned>(models_.slot_count()),
                    static_cast<unsigned>(init_desc_.max_models), static_cast<unsigned>(pending_count_));
        }
        return {0};
    }
    Model& m = *models_.get(id);
    if (!m.meshes.assign(desc.meshes, desc.mesh_count) || !m.sections.assign(desc.sections, desc.section_count) ||
        !m.textures.resize(textures) || !m.joints.resize(joints) || !m.combiner_params.resize(params)) {
        (void)models_.destroy(id);
        return {0};
    }
    // A joint map of no joints stays one, apart from NULL: its draws have no transforms.
    static constexpr uint32_t no_joints = 0;
    textures = joints = params = 0;
    for (sl_model_section& section : m.sections) {
        if (section.texture_count) {
            std::memcpy(&m.textures[textures], section.textures, sizeof(sl_texture_binding) * section.texture_count);
            section.textures = &m.textures[textures];
            textures += section.texture_count;
        } else {
            section.textures = nullptr;
        }
        if (section.joint_count) {
            std::memcpy(&m.joints[joints], section.joints, sizeof(uint32_t) * section.joint_count);
            section.joints = &m.joints[joints];
            joints += section.joint_count;
        } else if (section.joints) {
            section.joints = &no_joints;
        }
        if (section.combiner_params) {
            m.combiner_params[params] = *section.combiner_params;
            section.combiner_params = &m.combiner_params[params++];
        }
    }
    m.joint_count = desc.joint_count;
    if constexpr (slot_count > 2) {
        if (!m.highest_joints.resize(desc.section_count)) {
            (void)models_.destroy(id);
            return {0};
        }
        for (uint32_t s = 0; s < desc.section_count; ++s)
            m.highest_joints[s] =
                range_joint(resources_.meshes, desc.meshes[desc.sections[s].mesh].id, desc.sections[s].range);
    }
    copy_name(m.name, desc.debug_name);
    m.used_serial = serial_;
    live_models_.fetch_add(1, std::memory_order_relaxed);
    return {id};
}

void Renderer::model_release(sl_model model) {
    const std::shared_lock sink_lock(sink_mutex_);
    Model* m = models_.get(model.id);
    if (!m || m->released)
        return;
    m->released = true;
    m->last_serial = serial_;
    pending_[pending_count_++] = {model.id, Kind::model};
    collect();
}

void Renderer::tick(uint64_t sim_ns, bool latch) {
    // A tick that ended with no frame submitted in it, as in a load, lets a window that waits for frames present.
    const uint64_t ended = tick_sim_ns_.exchange(sim_ns, std::memory_order_acq_rel);
    if (ended != UINT64_MAX && submit_sim_ns_.load(std::memory_order_acquire) != ended)
        window_tick_without_frame();
    if (!latch)
        return;
    const std::shared_lock sink_lock(sink_mutex_);
    std::lock_guard presenting(present_mutex_);
    // The pair the last present showed is the two latest when a present ran since the last submit, and then the
    // latch lets go of no frame, so the sink has nothing to draw first. latest_ is written on this thread alone.
    bool moves;
    {
        std::lock_guard lock(mutex_);
        moves = held_[0] != latest_[0] || held_[1] != latest_[1];
    }
    if (moves)
        sink_->release_shown(true);
    std::lock_guard lock(mutex_);
    held_[0] = latest_[0];
    held_[1] = latest_[1];
    latched_ = UINT64_MAX;
    for (const uint32_t slot : latest_)
        if (slot != none)
            latched_ = std::min(latched_, frames_[slot].serial);
}

uint64_t Renderer::oldest_in_use() {
    std::lock_guard lock(mutex_);
    uint64_t oldest = latched_;
    for (const uint32_t slot : {recording_slot_, latest_[0], latest_[1], held_[0], held_[1]})
        if (slot != none)
            oldest = std::min(oldest, frames_[slot].serial);
    return oldest;
}

void Renderer::collect() {
    if (pending_count_ == 0)
        return;
    const uint64_t oldest = oldest_in_use();
    uint32_t kept = 0;
    for (uint32_t i = 0; i < pending_count_; ++i) {
        const Pending p = pending_[i];
        uint64_t last = 0;
        switch (p.kind) {
        case Kind::mesh: last = resources_.meshes.get(p.id)->used_serial; break;
        case Kind::material: last = resources_.materials.get(p.id)->last_serial; break;
        case Kind::texture: last = resources_.textures.get(p.id)->used_serial; break;
        case Kind::model: last = models_.get(p.id)->used_serial; break;
        }
        if (last >= oldest) {
            pending_[kept++] = p;
            continue;
        }
        switch (p.kind) {
        case Kind::mesh:
            (void)resources_.meshes.destroy(p.id);
            sink_->mesh_destroyed(p.id);
            meshes_.fetch_sub(1, std::memory_order_relaxed);
            break;
        case Kind::material:
            (void)resources_.materials.destroy(p.id);
            sink_->material_destroyed(p.id);
            materials_.fetch_sub(1, std::memory_order_relaxed);
            break;
        case Kind::texture:
            (void)resources_.textures.destroy(p.id);
            sink_->texture_destroyed(p.id);
            textures_.fetch_sub(1, std::memory_order_relaxed);
            break;
        case Kind::model:
            (void)models_.destroy(p.id);
            live_models_.fetch_sub(1, std::memory_order_relaxed);
            break;
        }
    }
    pending_count_ = kept;
    pending_releases_.store(kept, std::memory_order_relaxed);
}

// ---- Recording ------------------------------------------------------------------------------------------------

void Renderer::count_overflow(Limit limit) {
    overflows_.fetch_add(1, std::memory_order_relaxed);
    const uint32_t bit = 1u << static_cast<uint32_t>(limit);
    if (overflows_named_.fetch_or(bit, std::memory_order_relaxed) & bit)
        return;
    const uint64_t owned = uint64_t{caps_.xforms} + caps_.draws + caps_.frame_meshes;
    struct Named {
        const char* field;
        uint64_t value;
    };
    const Named named[] = {
        {"sl_render_desc.max_views", caps_.views},
        {"sl_render_desc.max_xforms", caps_.xforms},
        {"sl_render_desc.max_draws", caps_.draws},
        {"sl_render_desc.max_xform_refs", caps_.xform_refs},
        {"sl_render_desc.max_texture_refs", caps_.texture_refs},
        {"sl_render_desc.max_light_refs", caps_.light_refs},
        {"sl_render_desc.max_morph_weights", caps_.morph_weights},
        {"sl_render_desc.max_lights", caps_.lights},
        {"sl_render_desc.max_frame_meshes", caps_.frame_meshes},
        {"sl_render_desc.max_frame_mesh_bytes", caps_.frame_mesh_bytes},
        {"sl_render_desc.max_copies", caps_.copies},
        {"sl_render_desc.max_snaps", caps_.snaps},
        {"the owner pairs, sl_render_desc.max_xforms + max_draws + max_frame_meshes", owned},
        {"one owner pair's ordinals, fixed", uint64_t{1} << 24},
        {"the retired owners, sl_render_desc.max_xforms + max_draws + max_frame_meshes", owned},
        {"the scene lights, fixed", max_given_lights},
        {"the owners' runs of draws, sl_render_desc.max_draws", caps_.draws},
    };
    static_assert(std::size(named) == static_cast<size_t>(Limit::count));
    const Named& n = named[static_cast<uint32_t>(limit)];
    if (limit >= Limit::xform_refs && limit <= Limit::morph_weights)
        SL_WARN("render",
                "a frame's list for %s could not grow (2^30 entries or no memory): the calls past it are "
                "dropped",
                n.field);
    else
        SL_WARN("render", "a frame is full at %s, %" PRIu64 ": the calls past it are dropped", n.field, n.value);
}

bool Renderer::recording(const Frame* frame) {
    if (frame && frame == recording_)
        return true;
    count_problem();
    return false;
}

void Renderer::label(Frame* frame, uint64_t label) {
    if (recording(frame))
        frame->label = label;
}

void Renderer::unseen(Frame* frame, bool unseen) {
    if (recording(frame))
        frame->unseen_mark = unseen ? 1 : 0;
}

uint32_t Renderer::unseen_light(Frame* frame, bool light_only) {
    if (!recording(frame))
        return 0;
    frame->unseen_mark = light_only ? 2 : 0;
    return frame->light_only_draws;
}

// Read before a left-out section's references are checked, so a handle past the table counts as none.
bool Renderer::may_give_light(const sl_draw_desc& desc) const {
    const uint32_t m = handle_index(desc.material.id);
    return (desc.flags & SL_DRAW_GIVES_LIGHT) || (desc.material.id && m < material_glows_.size() && material_glows_[m]);
}

Frame* Renderer::frame_begin() {
    if (recording_)
        return nullptr;
    uint32_t slot = none;
    {
        std::lock_guard lock(mutex_);
        for (uint32_t i = 0; i < slot_count && slot == none; ++i)
            if (i != latest_[0] && i != latest_[1] && i != held_[0] && i != held_[1])
                slot = i;
        recording_slot_ = slot;
    }
    if constexpr (slot_count < 5) {
        // Low-memory ring (2 or 3 slots): if the presenter still holds the remaining free slot while newer frames wait
        // in latest_, synchronize with present_mutex_ so the presenter finishes and releases it.
        if (slot == none) {
            std::lock_guard presenting(present_mutex_);
            std::lock_guard lock(mutex_);
            held_[0] = latest_[0];
            held_[1] = latest_[1];
            for (uint32_t i = 0; i < slot_count && slot == none; ++i)
                if (i != latest_[0] && i != latest_[1])
                    slot = i;
            recording_slot_ = slot;
        }
    }
    SL_ASSERT(slot != none); // five slots (or two in low-memory mode), at most four (or one) in use
    wait_prepared(slot, begin_waits_, begin_wait_ns_);
    recording_ = &frames_[slot];
    recording_->begin(++serial_);
    // What sl_render_get_reach and sl_render_get_shadow_throw give while the frame records, so that all of its hooks
    // answer alike.
    const std::shared_lock sink_lock(sink_mutex_);
    const RenderSink::Reach reach = sink_->reach();
    reach_lights_.store(reach.lights, std::memory_order_relaxed);
    reach_share_.store(reach.shadow_share, std::memory_order_relaxed);
    for (int k = 0; k < 3; ++k)
        reach_way_[k].store(reach.shadow_way[k], std::memory_order_relaxed);
    // sl_owner_id counts afresh: the entries of earlier frames' stamps are empty.
    if (++pair_stamp_ == 0) {
        std::fill(pair_counts_.begin(), pair_counts_.end(), PairCount{});
        pair_stamp_ = 1;
    }
    pair_used_ = 0;
    collect();
    return recording_;
}

sl_view Renderer::frame_view(Frame* frame, const sl_view_desc& desc) {
    if (!recording(frame))
        return {0};
    if (frame->view_count == caps_.views) {
        count_overflow(Limit::views);
        return {0};
    }
    frame->views[frame->view_count] = desc;
    frame->cut[frame->view_count] = 0;
    return {frame_handle(*frame, ++frame->view_count)};
}

sl_xform Renderer::xform_set(Frame* frame, uint64_t id, const sl_mat34& world, uint32_t flags, sl_xform root) {
    if (!recording(frame))
        return {0};
    uint32_t root_number = frame_number(*frame, root.id, frame->xform_count);
    if (root.id != 0 && root_number == 0) {
        count_problem();
        return {0};
    }
    if (frame->xform_count == caps_.xforms) {
        count_overflow(Limit::xforms);
        return {0};
    }
    if (OwnerEntry* owner = id == 0 ? id_owner(*frame) : nullptr)
        id = sl_id_make(owner->owner, owner->next++);
    // Joints of joints blend relative to the topmost root, which is always earlier.
    if (root_number && frame->xforms[root_number - 1].root)
        root_number = frame->xforms[root_number - 1].root;
    frame->xforms[frame->xform_count] = {world, id, flags, root_number};
    if (!frame->has_normal.empty())
        frame->has_normal[frame->xform_count] = 0;
    if (!frame->phases.empty())
        frame->phases[frame->xform_count] = {0.0f, 0.0f};
    return {frame_handle(*frame, ++frame->xform_count)};
}

sl_result Renderer::xform_set_normal(Frame* frame, sl_xform xform, const sl_mat34& normal) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    bool finite = true;
    for (const auto& row : normal.m)
        for (float v : row)
            finite = finite && is_finite_f32(v);
    const uint32_t number = frame_number(*frame, xform.id, frame->xform_count);
    if (number == 0 || !finite || (!frame->has_normal.empty() && frame->has_normal[number - 1])) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (frame->normals.empty()) {
        if (!frame->normals.resize(caps_.xforms) || !frame->has_normal.resize(caps_.xforms, uint8_t{0}))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    frame->normals[number - 1] = normal;
    frame->has_normal[number - 1] = 1;
    ++frame->normal_count;
    return SL_OK;
}

sl_result Renderer::xform_set_phase(Frame* frame, sl_xform xform, float phase, float period) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t number = frame_number(*frame, xform.id, frame->xform_count);
    if (number == 0 || !is_finite_f32(phase) || !is_finite_f32(period) || !(period > 0.0f) ||
        (!frame->phases.empty() && frame->phases[number - 1].period > 0.0f)) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (frame->phases.empty()) {
        if (!frame->phases.resize(caps_.xforms, XformPhase{0.0f, 0.0f}))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    frame->phases[number - 1] = {phase, period};
    ++frame->phase_count;
    return SL_OK;
}

sl_result Renderer::draw(Frame* frame, sl_view view, const sl_draw_desc& desc) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    bool valid = frame_number(*frame, view.id, frame->view_count) != 0 && (desc.xform_count == 0 || desc.xforms) &&
                 valid_references(*frame, desc);
    for (uint32_t i = 0; valid && i < desc.xform_count; ++i)
        valid = frame_number(*frame, desc.xforms[i].id, frame->xform_count) != 0;
    if (!valid) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    // Kept for the light alone, a draw that gives none is left out (sl_frame_unseen_light).
    if (frame->unseen_mark == 2 && !may_give_light(desc))
        return SL_OK;
    if (frame->draw_count == caps_.draws) {
        count_overflow(Limit::draws);
        return SL_ERROR_BUSY;
    }
    if (!make_room(*frame, uint64_t{desc.xform_count} + desc.texture_xform_count, desc.texture_count, desc.light_count,
                   desc.morph_weight_count))
        return SL_ERROR_BUSY;
    store_draw(frame, view, desc, nullptr, {}, false);
    return SL_OK;
}

sl_result Renderer::instance(Frame* frame, sl_view view, const sl_instance_desc& desc) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    Model* model = models_.get(desc.model.id);
    bool valid = frame_number(*frame, view.id, frame->view_count) != 0 && model && !model->released &&
                 desc.joint_count == model->joint_count && desc.joints;
    for (uint32_t i = 0; valid && i < desc.joint_count; ++i)
        valid = frame_number(*frame, desc.joints[i].id, frame->xform_count) != 0;
    valid = valid && valid_weights(desc.morph_weights, desc.morph_weight_count);
    // Each section's draw is checked as sl_frame_draw checks one, and what they take of the frame is added up, so
    // the instance is recorded whole or not at all.
    const uint32_t section_count = valid ? static_cast<uint32_t>(model->sections.size()) : 0;
    uint64_t draws = 0, refs = 0, textures = 0, lights = 0;
    // Kept for the light alone, the sections that give none are left out (sl_frame_unseen_light).
    const bool light_only = frame->unseen_mark == 2;
    const auto left_out = [&](uint32_t s) {
        return skipped(desc, s) || (light_only && !may_give_light(section_draw(*model, s, desc)));
    };
    const sl_model_section* const model_sections = valid ? model->sections.data() : nullptr;
    const sl_instance_section* const overrides = desc.sections;
    for (uint32_t s = 0; valid && s < section_count; ++s) {
        if (left_out(s))
            continue;
        const sl_model_section& section = model_sections[s];
        const uint32_t xform_count = section.joints ? section.joint_count : desc.joint_count;
        uint32_t texture_count = section.texture_count;
        uint32_t texture_xform_count = 0;
        uint32_t light_count = 0;
        if (overrides) {
            const sl_instance_section& o = overrides[s];
            const sl_texture_binding* tex_bindings = section.textures;
            if (o.texture_count) {
                tex_bindings = o.textures;
                texture_count = o.texture_count;
            }
            texture_xform_count = o.texture_xform_count;
            light_count = o.light_count;
            valid = (texture_count == 0 || tex_bindings) && texture_count <= SL_DRAW_MAX_TEXTURES &&
                    (texture_xform_count == 0 || o.texture_xforms) &&
                    texture_xform_count <= 2 * SL_COMBINER_MAX_TEXGENS && (light_count == 0 || o.lights) &&
                    light_count <= SL_COMBINER_MAX_LIGHTS;
            for (uint32_t i = 0; valid && i < texture_xform_count; ++i)
                valid = zero_or_of_frame(*frame, o.texture_xforms[i].id, frame->xform_count);
            for (uint32_t i = 0; valid && i < light_count; ++i)
                valid = zero_or_of_frame(*frame, o.lights[i].id, frame->light_count);
        } else {
            valid = (texture_count == 0 || section.textures) && texture_count <= SL_DRAW_MAX_TEXTURES;
        }
        ++draws;
        refs += uint64_t{xform_count} + texture_xform_count;
        textures += texture_count;
        lights += light_count;
    }
    if (!valid) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (draws > caps_.draws - frame->draw_count) {
        count_overflow(Limit::draws);
        return SL_ERROR_BUSY;
    }
    if (!make_room(*frame, refs, textures, lights, draws ? desc.morph_weight_count : 0))
        return SL_ERROR_BUSY;
    // The weights, once for all its draws.
    sl_instance_desc stored = desc;
    stored.morph_weights = nullptr;
    if (draws && desc.morph_weight_count) {
        stored.morph_weights = frame->morph_weights.data() + frame->morph_weight_count;
        std::memcpy(frame->morph_weights.data() + frame->morph_weight_count, desc.morph_weights,
                    sizeof(float) * desc.morph_weight_count);
        frame->morph_weight_count += desc.morph_weight_count;
    }
    uint64_t id = desc.id;
    if (OwnerEntry* owner = id == 0 ? id_owner(*frame) : nullptr)
        id = sl_id_make(owner->owner, owner->next_instance++);
    const uint32_t instance = ++frame->instance_count;
    if (!model->released)
        model->used_serial = frame->serial;
    for (uint32_t s = 0; s < section_count; ++s) {
        if (left_out(s))
            continue;
        // A section drawn from its own mesh names the joints of its range; one an instance gives a mesh, that mesh's.
        const bool own_mesh = !desc.sections || desc.sections[s].mesh.id == 0;
        store_draw(
            frame, view, section_draw(*model, s, stored), model->sections[s].joints,
            {id, desc.model.id, s, instance,
             own_mesh && s < model->highest_joints.size() ? model->highest_joints[s] : DrawInstance::mesh_joints},
            true);
        ++frame->instance_draws;
    }
    return SL_OK;
}

namespace {

// Makes `list` hold `used` + `more` entries, at twice its size or more, keeping its entries: where they moved, `moved`
// is the distance in bytes, as addresses (the old block is gone, so no pointer arithmetic spans the two). False past
// 2^30 entries or when memory runs out.
template <class T>
bool grow_list(sonar::Vector<T>& list, uint32_t used, uint64_t more, uintptr_t& moved) {
    moved = 0;
    const uint64_t need = uint64_t{used} + more;
    if (need <= list.size())
        return true;
    if (need > (uint64_t{1} << 30))
        return false;
    const uintptr_t before = reinterpret_cast<uintptr_t>(list.data());
    if (!list.resize(static_cast<size_t>(std::max<uint64_t>(need, uint64_t{list.size()} * 2))))
        return false;
    moved = reinterpret_cast<uintptr_t>(list.data()) - before; // modulo 2^N: adding it back is exact
    return true;
}

template <class T>
void move_pointer(const T*& p, uintptr_t moved) {
    if (p && moved)
        p = reinterpret_cast<const T*>(reinterpret_cast<uintptr_t>(p) + moved);
}

} // namespace

bool Renderer::make_room(Frame& frame, uint64_t refs, uint64_t textures, uint64_t lights, uint64_t weights) {
    uintptr_t refs_moved = 0, textures_moved = 0, lights_moved = 0, weights_moved = 0;
    Limit full = Limit::count;
    if (!grow_list(frame.refs, frame.ref_count, refs, refs_moved))
        full = Limit::xform_refs;
    else if (!grow_list(frame.texture_refs, frame.texture_ref_count, textures, textures_moved))
        full = Limit::texture_refs;
    else if (!grow_list(frame.light_refs, frame.light_ref_count, lights, lights_moved))
        full = Limit::light_refs;
    else if (!grow_list(frame.morph_weights, frame.morph_weight_count, weights, weights_moved))
        full = Limit::morph_weights;
    // The frame's draws point into the lists: those that moved are followed. A frame slot keeps a list's size once
    // grown, so it grows once at most per slot and size.
    if (refs_moved || textures_moved || lights_moved || weights_moved)
        for (uint32_t i = 0; i < frame.draw_count; ++i) {
            sl_draw_desc& d = frame.draws[i].desc;
            move_pointer(d.xforms, refs_moved);
            move_pointer(d.texture_xforms, refs_moved);
            move_pointer(d.textures, textures_moved);
            move_pointer(d.lights, lights_moved);
            move_pointer(d.morph_weights, weights_moved);
        }
    if (full == Limit::count)
        return true;
    count_overflow(full);
    return false;
}

void Renderer::store_draw(Frame* frame, sl_view view, const sl_draw_desc& desc, const uint32_t* joint_map,
                          const DrawInstance& from, bool weights_stored) {
    sl_xform* refs = frame->refs.data() + frame->ref_count;
    if (joint_map) {
        for (uint32_t n = 0; n < desc.xform_count; ++n)
            refs[n] = desc.xforms[joint_map[n]];
    } else if (desc.xform_count) {
        std::memcpy(refs, desc.xforms, sizeof(sl_xform) * desc.xform_count);
    }
    sl_xform* texture_refs = refs + desc.xform_count;
    if (desc.texture_xform_count)
        std::memcpy(texture_refs, desc.texture_xforms, sizeof(sl_xform) * desc.texture_xform_count);
    // The frame records numbers, the handles checked already.
    for (uint32_t n = 0; n < desc.xform_count + desc.texture_xform_count; ++n)
        refs[n].id = handle_index(refs[n].id);
    frame->ref_count += desc.xform_count + desc.texture_xform_count;
    sl_texture_binding* textures = frame->texture_refs.data() + frame->texture_ref_count;
    if (desc.texture_count) {
        std::memcpy(textures, desc.textures, sizeof(sl_texture_binding) * desc.texture_count);
        for (uint32_t n = 0; n < desc.texture_count; ++n) {
            if (Texture* tex = resources_.textures.get(desc.textures[n].texture.id); tex && !tex->released)
                tex->used_serial = frame->serial;
        }
    }
    if (desc.mesh.id != 0 && handle_generation(desc.mesh.id) != 0) {
        if (Mesh* mesh = resources_.meshes.get(desc.mesh.id); mesh && !mesh->released)
            mesh->used_serial = frame->serial;
    }
    frame->texture_ref_count += desc.texture_count;
    sl_light* lights = frame->light_refs.data() + frame->light_ref_count;
    for (uint32_t n = 0; n < desc.light_count; ++n)
        lights[n].id = handle_index(desc.lights[n].id);
    frame->light_ref_count += desc.light_count;
    sl_combiner_params* params = nullptr;
    if (desc.combiner_params) {
        // Deduplicate combiner_params against the most recent unique entries (avoiding O(N^2) memcmp scans over
        // 192-byte structs on every draw while still sharing repeated fog/ambient params across sequential draws).
        const uint32_t count = frame->combiner_param_count;
        const uint32_t min_p = count > 8u ? (count - 8u) : 0u;
        const sl_combiner_params* const want = desc.combiner_params;
        for (uint32_t p = count; p > min_p; --p) {
            sl_combiner_params& cand = frame->combiner_params[p - 1];
            if (cand.fog_a == want->fog_a && cand.fog_c == want->fog_c && cand.material[0][0] == want->material[0][0] &&
                cand.material[0][3] == want->material[0][3] && cand.ambient[0][0] == want->ambient[0][0] &&
                cand.registers[0][0] == want->registers[0][0] &&
                std::memcmp(&cand, want, sizeof(sl_combiner_params)) == 0) {
                params = &cand;
                break;
            }
        }
        if (!params) {
            if (frame->combiner_param_count == frame->combiner_params.size()) {
                const sl_combiner_params* const old_base = frame->combiner_params.data();
                const uint32_t cur_cap = static_cast<uint32_t>(frame->combiner_params.size());
                const uint32_t next_cap = std::min(caps_.draws, std::max<uint32_t>(16u, cur_cap * 2u));
                if (next_cap > cur_cap && frame->combiner_params.resize(next_cap)) {
                    sl_combiner_params* const new_base = frame->combiner_params.data();
                    if (old_base && new_base != old_base) {
                        for (uint32_t i = 0; i < frame->draw_count; ++i) {
                            const sl_combiner_params* prev_ptr = frame->draws[i].desc.combiner_params;
                            if (prev_ptr)
                                frame->draws[i].desc.combiner_params = new_base + (prev_ptr - old_base);
                        }
                    }
                }
            }
            if (frame->combiner_param_count < frame->combiner_params.size()) {
                params = &frame->combiner_params[frame->combiner_param_count++];
                *params = *desc.combiner_params;
            }
        }
    }
    const float* weights = desc.morph_weights;
    if (desc.morph_weight_count && !weights_stored) {
        float* to = frame->morph_weights.data() + frame->morph_weight_count;
        std::memcpy(to, desc.morph_weights, sizeof(float) * desc.morph_weight_count);
        frame->morph_weight_count += desc.morph_weight_count;
        weights = to;
    }
    if constexpr (slot_count > 2)
        frame->draw_instances[frame->draw_count] = from;
    if (capture_frames_ || frame->label != 0 || !frame->labels.empty()) {
        if (frame->labels.empty())
            (void)frame->labels.resize(caps_.draws, uint64_t{0});
        if (!frame->labels.empty())
            frame->labels[frame->draw_count] = frame->label;
    }
    frame->unseen[frame->draw_count] = frame->unseen_mark != 0 ? 1 : 0;
    frame->any_unseen = frame->any_unseen || frame->unseen_mark;
    frame->light_only_draws += frame->unseen_mark == 2 ? 1u : 0u;
    sl_resolved_draw& d = frame->draws[frame->draw_count++];
    d.view.id = handle_index(view.id);
    d.desc = desc;
    d.desc.xforms = desc.xform_count ? refs : nullptr;
    d.desc.textures = desc.texture_count ? textures : nullptr;
    d.desc.combiner_params = params;
    d.desc.texture_xforms = desc.texture_xform_count ? texture_refs : nullptr;
    d.desc.lights = desc.light_count ? lights : nullptr;
    d.desc.morph_weights = desc.morph_weight_count ? weights : nullptr;
    if ((desc.flags & SL_DRAW_SMOOTH_2D) && is_frame_mesh(desc.mesh.id) && desc.mesh.id <= frame->mesh_count)
        frame->mesh_smooth[desc.mesh.id - 1] = 1;
}

sl_light Renderer::frame_light(Frame* frame, const sl_light_desc& desc) {
    if (!recording(frame))
        return {0};
    const uint32_t xform = frame_number(*frame, desc.xform.id, frame->xform_count);
    bool valid = xform != 0;
    for (int i = 0; valid && i < 3; ++i)
        valid = is_finite_f32(desc.angle_attenuation[i]) && is_finite_f32(desc.distance_attenuation[i]);
    if (!valid) {
        count_problem();
        return {0};
    }
    if (frame->light_count == caps_.lights) {
        count_overflow(Limit::lights);
        return {0};
    }
    frame->lights[frame->light_count] = desc;
    frame->lights[frame->light_count].xform.id = xform;
    return {frame_handle(*frame, ++frame->light_count)};
}

float Renderer::reach(float radius) const {
    // A light gives none past its reach, so what lies farther from the view lights none of it. A fixed light reaches
    // the farthest of a light's kinds.
    if (!(radius > 0.0f) || !std::isfinite(radius))
        radius = 0.0f;
    return reach_lights_.load(std::memory_order_relaxed) ? classes_.farthest_light(radius) : 0.0f;
}

float Renderer::shadow_throw(float (&way)[3]) const {
    for (int k = 0; k < 3; ++k)
        way[k] = reach_way_[k].load(std::memory_order_relaxed);
    return reach_share_.load(std::memory_order_relaxed);
}

sl_result Renderer::frame_scene_light(Frame* frame, sl_view view, const sl_scene_light_desc& desc) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t v = frame_number(*frame, view.id, frame->view_count);
    const uint32_t xform = desc.xform.id ? frame_number(*frame, desc.xform.id, frame->xform_count) : UINT32_MAX;
    // A radius of 0 takes the library's reach for its kind, by the world's units.
    const float radius =
        desc.radius == 0.0f ? classes_.light_reach((desc.flags & SL_SCENE_LIGHT_FIXED) != 0) : desc.radius;
    const float values[7] = {desc.position.x, desc.position.y, desc.position.z, radius,
                             desc.color.x,    desc.color.y,    desc.color.z};
    // A light of an owner's draws alone takes the innermost owner open, one kept within max_owner_depth.
    const bool owned = (desc.flags & SL_SCENE_LIGHT_OWNER_ONLY) != 0;
    const uint32_t depth = frame->owner_depth;
    bool valid = v != 0 && xform != 0 && radius > 0.0f &&
                 (desc.flags & ~(SL_SCENE_LIGHT_FIXED | SL_SCENE_LIGHT_OWNER_ONLY)) == 0 &&
                 (!owned || (depth != 0 && depth <= caps_.owner_depth));
    for (int i = 0; valid && i < 7; ++i)
        valid = is_finite_f32(values[i]) && (i < 4 || values[i] >= 0.0f);
    if (!valid) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (frame->scene_lights.empty()) {
        if (!frame->scene_lights.resize(max_given_lights))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    if (frame->scene_light_count == frame->scene_lights.size()) {
        count_overflow(Limit::scene_lights);
        return SL_ERROR_BUSY;
    }
    frame->scene_lights[frame->scene_light_count++] =
        SceneLight{xform == UINT32_MAX ? UINT32_MAX : xform - 1,        v - 1,
                   {desc.position.x, desc.position.y, desc.position.z}, radius,
                   {desc.color.x, desc.color.y, desc.color.z},          desc.flags,
                   owned ? frame->owners[depth - 1].owner : 0};
    return SL_OK;
}

sl_mesh Renderer::frame_mesh(Frame* frame, uint64_t id, const sl_mesh_desc& desc) {
    if (!recording(frame))
        return {0};
    // A frame mesh has no terms and no morph targets.
    bool valid = valid_mesh(desc) && desc.vertices && (!desc.index_count || desc.indices) && !desc.term_starts &&
                 desc.morph_target_count == 0 && desc.morph_flags == 0;
    for (uint32_t a = 0; valid && a < desc.attribute_count; ++a)
        valid = desc.attributes[a].semantic != SL_VERTEX_JOINTS; // a frame mesh has no joints or terms
    if (!valid) {
        count_problem();
        return {0};
    }
    return store_frame_mesh(frame, id, desc);
}

sl_mesh Renderer::frame_particles(Frame* frame, uint64_t id, const sl_particle* particles, uint32_t count) {
    if (!recording(frame))
        return {0};
    if (!particles || count == 0) {
        count_problem();
        return {0};
    }
    static constexpr sl_vertex_attribute attributes[2] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(sl_particle, position)},
        {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, offsetof(sl_particle, color)}};
    sl_mesh_desc desc{};
    desc.vertex_count = count;
    desc.vertex_stride = sizeof(sl_particle);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.index_format = SL_INDEX_NONE;
    desc.primitive = SL_PRIMITIVE_PARTICLES;
    desc.vertices = particles;
    if constexpr (slot_count > 2) {
        if (frame->particle_sorted.empty()) {
            if (!frame->particle_sorted.resize(caps_.frame_mesh_bytes / sizeof(sl_particle)))
                return {0};
        }
    }
    return store_frame_mesh(frame, id, desc);
}

sl_mesh Renderer::store_frame_mesh(Frame* frame, uint64_t id, const sl_mesh_desc& desc) {
    const auto aligned = [](uint64_t n) {
        return (n + frame_mesh_alignment - 1) & ~uint64_t{frame_mesh_alignment - 1};
    };
    const uint64_t vertex_bytes = uint64_t{desc.vertex_count} * desc.vertex_stride;
    const uint64_t index_bytes = uint64_t{desc.index_count} * (raw(desc.index_format) == SL_INDEX_U32 ? 4 : 2);
    const uint64_t bytes = aligned(vertex_bytes) + aligned(index_bytes);
    if (frame->mesh_count == caps_.frame_meshes || bytes > caps_.frame_mesh_bytes - frame->mesh_data_bytes ||
        desc.attribute_count > frame_mesh_attr_stride) {
        count_overflow(frame->mesh_count == caps_.frame_meshes ? Limit::frame_meshes : Limit::frame_mesh_bytes);
        return {0};
    }
    if (OwnerEntry* owner = id == 0 ? id_owner(*frame) : nullptr)
        id = sl_id_make(owner->owner, owner->next_mesh++);
    // The data, its padding zeroed: the GPU sink uploads all of it.
    uint8_t* vertices = frame->mesh_data.data() + frame->mesh_data_bytes;
    uint8_t* indices = vertices + aligned(vertex_bytes);
    std::memcpy(vertices, desc.vertices, vertex_bytes);
    std::memset(vertices + vertex_bytes, 0, aligned(vertex_bytes) - vertex_bytes);
    if (index_bytes)
        std::memcpy(indices, desc.indices, index_bytes);
    std::memset(indices + index_bytes, 0, aligned(index_bytes) - index_bytes);
    frame->mesh_data_bytes += static_cast<uint32_t>(bytes);
    const uint32_t i = frame->mesh_count++;
    sl_vertex_attribute* attributes = frame->mesh_attributes.data() + size_t{i} * frame_mesh_attr_stride;
    std::memcpy(attributes, desc.attributes, sizeof(sl_vertex_attribute) * desc.attribute_count);
    sl_mesh_desc& m = frame->mesh_descs[i];
    m = desc;
    m.attributes = attributes;
    m.vertices = vertices;
    m.indices = index_bytes ? indices : nullptr;
    m.debug_name = nullptr;
    m.morph_positions = m.morph_normals = nullptr;
    frame->mesh_ids[i] = id;
    frame->mesh_smooth[i] = 0;
    return {i + 1};
}

sl_result Renderer::copy(Frame* frame, const sl_copy_desc& desc) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t view = frame_number(*frame, desc.view.id, frame->view_count);
    if (view == 0 || frame->views[view - 1].target == SL_TARGET_LAYER || !valid_copy(desc)) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (frame->copy_count == caps_.copies) {
        count_overflow(Limit::copies);
        return SL_ERROR_BUSY;
    }
    if (desc.texture.id != 0) {
        if (Texture* tex = resources_.textures.get(desc.texture.id); tex && !tex->released)
            tex->used_serial = frame->serial;
    }
    frame->copies[frame->copy_count] = desc;
    frame->copies[frame->copy_count++].view.id = view;
    return SL_OK;
}

void Renderer::owner_begin(Frame* frame, uint64_t owner, bool keyed) {
    if (!recording(frame))
        return;
    const uint32_t depth = frame->owner_depth;
    if (depth < caps_.owner_depth) {
        // A keyed owner leaves the id-0 items to the plain owner around it.
        const uint32_t plain = !keyed ? depth + 1 : depth ? frame->owners[depth - 1].plain : 0;
        frame->owners[depth] = {owner_now(owner, true), 0, 0, 0, plain, frame->draw_count};
    } else {
        ++frame->owner_overflows;
    }
    ++frame->owner_depth;
}

uint64_t Renderer::owner_id(Frame* frame, uint64_t key) {
    if (!recording(frame))
        return 0;
    if constexpr (slot_count <= 2) {
        (void)key;
        return 0;
    }
    uint64_t pair = key;
    if (frame->owner_depth > 0) {
        // Past max_owner_depth the owner is not kept, so its ids are none.
        if (frame->owner_depth > caps_.owner_depth)
            return 0;
        pair = hash_combine(frame->owners[frame->owner_depth - 1].owner, key);
    }
    const size_t mask = pair_counts_.size() - 1;
    for (size_t i = slot_of(pair, pair_shift_);; i = (i + 1) & mask) {
        PairCount& entry = pair_counts_[i];
        if (entry.stamp != pair_stamp_) {
            if (pair_used_ == pair_limit_) {
                count_overflow(Limit::owners);
                return 0;
            }
            ++pair_used_;
            entry = {pair, 1, pair_stamp_};
            return sl_id_make(pair, 0);
        }
        if (entry.pair == pair) {
            // An ordinal is below 2^24.
            if (entry.count == 1u << 24) {
                count_overflow(Limit::ordinals);
                return 0;
            }
            return sl_id_make(pair, entry.count++);
        }
    }
}

Retired& Renderer::retired_slot(uint64_t owner) {
    const size_t mask = retired_.size() - 1;
    size_t i = slot_of(owner, retired_shift_);
    while (retired_[i].generation != 0 && retired_[i].owner != owner)
        i = (i + 1) & mask;
    return retired_[i];
}

uint64_t Renderer::owner_now(uint64_t owner, bool seen) {
    if (retired_count_ == 0)
        return owner;
    Retired& entry = retired_slot(owner);
    if (entry.generation == 0)
        return owner;
    if (seen)
        entry.seen = static_cast<uint32_t>(serial_);
    return hash_combine(owner, entry.generation);
}

void Renderer::compact_retired() {
    if (retired_spare_.empty()) {
        if (!retired_spare_.resize(retired_.size()))
            return;
    } else {
        std::fill(retired_spare_.begin(), retired_spare_.end(), Retired{});
    }
    retired_.swap(retired_spare_);
    const uint32_t now = static_cast<uint32_t>(serial_);
    retired_count_ = 0;
    for (const Retired& entry : retired_spare_) {
        if (entry.generation != 0 && now - entry.seen <= 1) {
            retired_slot(entry.owner) = entry;
            ++retired_count_;
        }
    }
}

sl_result Renderer::owner_retire(uint64_t owner) {
    if constexpr (slot_count <= 2) {
        (void)owner;
        return SL_OK;
    }
    if (retired_.empty()) {
        const size_t slots = size_t{1} << (64 - retired_shift_);
        if (!retired_.resize(slots))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    Retired* entry = &retired_slot(owner);
    if (entry->generation == 0) {
        if (retired_count_ == retired_limit_) {
            compact_retired();
            entry = &retired_slot(owner);
        }
        if (retired_count_ == retired_limit_) {
            count_overflow(Limit::retired);
            return SL_ERROR_BUSY;
        }
        ++retired_count_;
        *entry = {owner, 0, 0};
    }
    // A generation is never 0, the empty slot's.
    entry->generation = entry->generation == UINT32_MAX ? 1 : entry->generation + 1;
    entry->seen = static_cast<uint32_t>(serial_);
    return SL_OK;
}

void Renderer::owner_end(Frame* frame) {
    if (!recording(frame))
        return;
    if (frame->owner_depth == 0) {
        ++frame->owner_underflows;
        return;
    }
    // The draws recorded inside the owner, for the lights that light its draws alone (SL_SCENE_LIGHT_OWNER_ONLY).
    const uint32_t depth = --frame->owner_depth;
    if (depth >= caps_.owner_depth || frame->owners[depth].first_draw == frame->draw_count)
        return;
#if defined(SL_PLATFORM_CONSOLE)
    if (sink_ && sink_->active_backend() == SL_GPU_BACKEND_GL1)
        return;
#endif
    if (frame->owner_spans.empty()) {
        if (!frame->owner_spans.resize(caps_.draws))
            return;
    }
    if (frame->owner_span_count == frame->owner_spans.size()) {
        count_overflow(Limit::owner_spans);
        return;
    }
    const OwnerEntry& entry = frame->owners[depth];
    frame->owner_spans[frame->owner_span_count++] = {entry.owner, entry.first_draw, frame->draw_count};
}

sl_result Renderer::xform_snap(Frame* frame, uint64_t id) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    if (id == 0) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (frame->snap_count + frame->owner_snap_count == caps_.snaps) {
        count_overflow(Limit::snaps);
        return SL_ERROR_BUSY;
    }
    frame->snaps[frame->snap_count++] = id;
    return SL_OK;
}

sl_result Renderer::owner_snap(Frame* frame, uint64_t owner) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    if (frame->snap_count + frame->owner_snap_count == caps_.snaps) {
        count_overflow(Limit::snaps);
        return SL_ERROR_BUSY;
    }
    frame->owner_snaps[frame->owner_snap_count++] = owner_prefix(sl_id_make(owner_now(owner, false), 0));
    return SL_OK;
}

sl_result Renderer::camera_cut(Frame* frame, sl_view view) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t number = frame_number(*frame, view.id, frame->view_count);
    if (number == 0) {
        count_problem();
        return SL_ERROR_INVALID_ARGUMENT;
    }
    frame->cut[number - 1] = 1;
    return SL_OK;
}

void Renderer::snap_all(Frame* frame) {
    if (recording(frame))
        frame->snap_all = true;
}

sl_result Renderer::forget(uint64_t owner) {
    if (forget_count_ == caps_.snaps) {
        count_overflow(Limit::snaps);
        return SL_ERROR_BUSY;
    }
    forgets_[forget_count_++] = owner_prefix(sl_id_make(owner_now(owner, false), 0));
    return SL_OK;
}

// ---- Submission -----------------------------------------------------------------------------------------------

void Renderer::prepare(Frame& f) {
    const uint64_t start = sl_time_now_ns();
    if constexpr (slot_count <= 2) {
        if (on_gpu_ && !hash_)
            order_draws_by_view(f);
        else
            order_draws(f, nullptr);
        sink_->prepare(f);
        prepare_ns_.fetch_add(sl_time_now_ns() - start, std::memory_order_relaxed);
        return;
    }
    // The memo, unless disabled on low-RAM consoles or held by another preparation (PrepareMemo).
    std::unique_lock<std::mutex> held;
    PrepareMemo* memo = nullptr;
    if (memo_enabled_) {
        held = std::unique_lock<std::mutex>(memo_.lock, std::try_to_lock);
        if (held.owns_lock())
            memo = &memo_;
    }
    const auto by_id = [](const IdIndex& a, const IdIndex& b) {
        return a.id != b.id ? a.id < b.id : a.index < b.index;
    };
    uint8_t* cause = f.snap_cause.data();
    IdIndex* sorted = f.sorted.data();
    uint32_t n = 0;
    // With the memo, match each transform to the previous prepared frame sequentially via a tracked index shift,
    // falling back to a compact open-addressing table built lazily on the first shift.
    PrepareMemo::XformBank* const prev = memo ? &memo->prev_xforms : nullptr;
    PrepareMemo::XformBank* const cur = memo ? &memo->cur_xforms : nullptr;
    uint8_t* const world_same = memo ? memo->world_same.data() : nullptr;
    uint32_t* const matched_prev = memo ? memo->matched_prev.data() : nullptr;
    if (memo) {
        memo->prev_id_mask = 0;
        memo->prev_id_shift = 0;
    }
    bool prev_table_built = false;
    int64_t shift = 0;
    const auto build_prev_table = [&]() {
        prev_table_built = true;
        if (!prev || prev->count == 0 || size_t{prev->count} * 2 > memo->prev_id_table.size())
            return;
        const size_t active =
            std::min(memo->prev_id_table.size(), std::bit_ceil(std::max<size_t>(size_t{prev->count} * 2, 16u)));
        const uint32_t mask = static_cast<uint32_t>(active - 1);
        const uint32_t id_shift = 64u - static_cast<uint32_t>(std::countr_zero(active));
        memo->prev_id_mask = mask;
        memo->prev_id_shift = id_shift;
        uint32_t* const table = memo->prev_id_table.data();
        std::fill(table, table + active, 0u);
        const uint64_t* const pids = prev->id.data();
        for (uint32_t j = 0; j < prev->count; ++j) {
            const uint64_t id = pids[j];
            if (id == 0)
                continue;
            uint32_t s = static_cast<uint32_t>((id * 11400714819323198485ULL) >> id_shift);
            while (table[s] != 0)
                s = (s + 1) & mask;
            table[s] = j + 1;
        }
    };
    uint32_t cached_root = 0;
    bool cached_root_ok = false;
    Mat34 cached_to_root;
    for (uint32_t i = 0; i < f.xform_count; ++i) {
        XformRecord& x = f.xforms[i];
        if (x.id == 0) {
            // Nameless transforms never match across frames and never blend by TRS.
            x.root = 0;
            cause[i] = SL_SNAP_NONE;
            if (cur) {
                cur->id[i] = 0;
                world_same[i] = 0;
                matched_prev[i] = UINT32_MAX;
            }
            continue;
        }
        uint32_t p = UINT32_MAX;
        if (prev && prev->count) {
            const int64_t guess = static_cast<int64_t>(i) + shift;
            if (guess >= 0 && static_cast<uint64_t>(guess) < prev->count &&
                prev->id[static_cast<size_t>(guess)] == x.id) {
                p = static_cast<uint32_t>(guess);
            } else {
                if (!prev_table_built)
                    build_prev_table();
                if (memo->prev_id_mask) {
                    const uint32_t* const table = memo->prev_id_table.data();
                    const uint32_t mask = memo->prev_id_mask;
                    uint32_t s = static_cast<uint32_t>((x.id * 11400714819323198485ULL) >> memo->prev_id_shift);
                    while (const uint32_t entry = table[s]) {
                        if (prev->id[entry - 1] == x.id) {
                            p = entry - 1;
                            shift = static_cast<int64_t>(p) - static_cast<int64_t>(i);
                            break;
                        }
                        s = (s + 1) & mask;
                    }
                }
            }
        }
        const uint32_t root = x.root;
        bool same_world = false;
        if (p != UINT32_MAX && std::memcmp(&prev->world[p], &x.world, sizeof(sl_mat34)) == 0) {
            f.trs[i] = prev->trs[p];
            same_world = true;
        } else {
            f.trs[i] = decompose(x.world);
        }
        // A root that cannot be inverted leaves its joints in world space, as recorded from here on.
        bool has_local = false;
        sl_mat34 local_raw{};
        if (x.root) {
            const bool same_root = same_world && prev->root[p] != 0 && x.root - 1 < i && world_same[x.root - 1] &&
                                   matched_prev[x.root - 1] == prev->root[p] - 1;
            if (same_root) {
                if (prev->root_left[p]) {
                    f.local[i] = prev->local[p];
                    local_raw = prev->local_mat[p];
                    has_local = true;
                } else {
                    x.root = 0;
                }
            } else {
                if (x.root != cached_root) {
                    cached_root = x.root;
                    cached_root_ok = inverse_affine(f.xforms[x.root - 1].world, cached_to_root);
                }
                if (cached_root_ok) {
                    const Mat34 local_m = cached_to_root * Mat34(x.world);
                    local_raw = local_m;
                    if (p != UINT32_MAX && prev->has_local[p] &&
                        std::memcmp(&prev->local_mat[p], &local_raw, sizeof(sl_mat34)) == 0) {
                        f.local[i] = prev->local[p];
                    } else {
                        f.local[i] = decompose(local_m);
                    }
                    has_local = true;
                } else {
                    x.root = 0;
                }
            }
        }
        if (cur) {
            cur->id[i] = x.id;
            cur->world[i] = x.world;
            cur->root[i] = root;
            cur->root_left[i] = x.root;
            cur->trs[i] = f.trs[i];
            cur->has_local[i] = has_local ? 1u : 0u;
            if (has_local) {
                cur->local_mat[i] = local_raw;
                cur->local[i] = f.local[i];
            }
            world_same[i] = same_world ? 1u : 0u;
            matched_prev[i] = p;
        }
        cause[i] = SL_SNAP_NONE;
        sorted[n++] = {x.id, i};
    }
    if (memo) {
        cur->count = f.xform_count;
        memo->prev_xforms.swap(memo->cur_xforms);
    }
    sort_kept(sorted, n, memo ? &memo->xform_ids : nullptr, by_id);
    f.sorted_count = n;

    // Frame meshes likewise.
    uint8_t* mesh_cause = f.mesh_snap_cause.data();
    IdIndex* mesh_sorted = f.mesh_sorted.data();
    uint32_t m = 0;
    for (uint32_t i = 0; i < f.mesh_count; ++i) {
        mesh_cause[i] = SL_SNAP_NONE;
        if (f.mesh_ids[i])
            mesh_sorted[m++] = {f.mesh_ids[i], i};
    }
    sort_kept(mesh_sorted, m, memo ? &memo->mesh_ids : nullptr, by_id);
    f.mesh_sorted_count = m;
    // Each particle set's particles, to match by id with the previous frame's set.
    uint32_t p = 0;
    for (uint32_t i = 0; i < f.mesh_count; ++i) {
        const sl_mesh_desc& set = f.mesh_descs[i];
        if (raw(set.primitive) != SL_PRIMITIVE_PARTICLES)
            continue;
        f.mesh_particles[i] = p;
        IdIndex* first = f.particle_sorted.data() + p;
        const auto* particles = static_cast<const sl_particle*>(set.vertices);
        for (uint32_t k = 0; k < set.vertex_count; ++k)
            first[k] = {particles[k].id, k};
        std::sort(first, first + set.vertex_count, by_id);
        p += set.vertex_count;
    }

    // Causes from this frame alone, the stronger overwriting the weaker: duplicate, cut, forget, explicit, all. Each
    // id set more than once is also one of the frame's problems.
    const auto mark_repeats = [](const IdIndex* ids, uint32_t count, uint8_t* causes) {
        uint32_t repeated = 0;
        for (uint32_t k = 1; k < count; ++k)
            if (ids[k].id == ids[k - 1].id) {
                causes[ids[k].index] = causes[ids[k - 1].index] = SL_SNAP_DUPLICATE;
                if (k + 1 == count || ids[k + 1].id != ids[k].id)
                    ++repeated;
            }
        return repeated;
    };
    const uint32_t repeated = mark_repeats(sorted, n, cause);
    const uint32_t repeated_meshes = mark_repeats(mesh_sorted, m, mesh_cause);
    if (repeated || repeated_meshes) {
        if (duplicate_logs_.fetch_add(1, std::memory_order_relaxed) < max_duplicate_logs) {
            if (repeated)
                SL_WARN("render", "frame %llu: %u transform ids are set more than once, the lowest %016" PRIx64,
                        static_cast<unsigned long long>(f.serial), repeated, sorted[0].id);
            if (repeated_meshes)
                SL_WARN("render", "frame %llu: %u frame mesh ids are given more than once, the lowest %016" PRIx64,
                        static_cast<unsigned long long>(f.serial), repeated_meshes, mesh_sorted[0].id);
        }
        if (f.problems == 0)
            invalid_.fetch_add(1, std::memory_order_relaxed);
        problems_.fetch_add(repeated + repeated_meshes, std::memory_order_relaxed);
        f.problems += repeated + repeated_meshes;
    }
    bool any_cut = false;
    for (uint32_t v = 0; v < f.view_count; ++v)
        any_cut = any_cut || f.cut[v] != 0;
    if (any_cut) {
        for (uint32_t d = 0; d < f.draw_count; ++d) {
            const sl_resolved_draw& draw = f.draws[d];
            if (!f.cut[draw.view.id - 1])
                continue;
            for (uint32_t r = 0; r < draw.desc.xform_count; ++r)
                cause[draw.desc.xforms[r].id - 1] = SL_SNAP_CUT;
            for (uint32_t r = 0; r < draw.desc.texture_xform_count; ++r)
                if (draw.desc.texture_xforms[r].id)
                    cause[draw.desc.texture_xforms[r].id - 1] = SL_SNAP_CUT;
            for (uint32_t r = 0; r < draw.desc.light_count; ++r)
                if (draw.desc.lights[r].id)
                    cause[f.lights[draw.desc.lights[r].id - 1].xform.id - 1] = SL_SNAP_CUT;
            if (is_frame_mesh(draw.desc.mesh.id) && draw.desc.mesh.id <= f.mesh_count)
                mesh_cause[draw.desc.mesh.id - 1] = SL_SNAP_CUT;
        }
    }
    // The transforms that place a draw in a perspective view (its own and their roots) and each transform's linked
    // list of non-instanced draws, computed in one backward pass over the frame's draws.
    uint8_t* places = f.places.data();
    std::fill(places, places + f.xform_count, uint8_t{0});
    uint32_t* first_draw = f.xform_draw.data();
    std::fill(first_draw, first_draw + f.xform_count, UINT32_MAX);
    uint64_t ortho_mask = 0;
    for (uint32_t v = 0; v < f.view_count && v < 64; ++v)
        if (orthographic(f.views[v].camera.projection))
            ortho_mask |= uint64_t{1} << v;
    for (uint32_t d = f.draw_count; d-- > 0;) {
        const sl_resolved_draw& rd = f.draws[d];
        const sl_draw_desc& draw = rd.desc;
        f.next_draw[d] = UINT32_MAX;
        if (draw.xform_count) {
            if (f.draw_instances[d].id == 0) {
                const uint32_t x = draw.xforms[0].id - 1;
                f.next_draw[d] = first_draw[x];
                first_draw[x] = d;
            }
            const uint32_t v = rd.view.id - 1;
            const bool is_ortho = v < 64 ? ((ortho_mask >> v) & 1u) != 0 : orthographic(f.views[v].camera.projection);
            if (!is_ortho) {
                for (uint32_t r = 0; r < draw.xform_count; ++r) {
                    const uint32_t x = draw.xforms[r].id - 1;
                    places[x] = 1;
                    if (f.xforms[x].root)
                        places[f.xforms[x].root - 1] = 1;
                }
            }
        }
    }
    // The draws of instances with an id match by it instead, sorted. An id given to more than one instance matches
    // nothing, so all its draws are marked.
    InstanceKey* keys = f.instance_sorted.data();
    uint32_t k = 0;
    for (uint32_t d = 0; d < f.draw_count; ++d)
        if (const DrawInstance& from = f.draw_instances[d]; from.id)
            keys[k++] = {from.id, from.model, from.section, d, 0};
    sort_kept(keys, k, memo ? &memo->instance_keys : nullptr, [](const InstanceKey& a, const InstanceKey& b) {
        return instance_before(a, b) || (!instance_before(b, a) && a.draw < b.draw);
    });
    for (uint32_t first = 0, end = 0; first < k; first = end) {
        const uint32_t instance = f.draw_instances[keys[first].draw].instance;
        bool shared = false;
        for (end = first + 1; end < k && keys[end].id == keys[first].id; ++end)
            shared = shared || f.draw_instances[keys[end].draw].instance != instance;
        for (uint32_t r = first; shared && r < end; ++r)
            keys[r].repeated = 1;
    }
    f.instance_sorted_count = k;
    if (f.snap_all) {
        std::fill(cause, cause + f.xform_count, static_cast<uint8_t>(SL_SNAP_ALL));
        std::fill(mesh_cause, mesh_cause + f.mesh_count, static_cast<uint8_t>(SL_SNAP_ALL));
    } else if (f.forget_count || f.snap_count || f.owner_snap_count) {
        const uint64_t* snaps = f.snaps.data();
        const uint64_t* owner_snaps = f.owner_snaps.data();
        const uint64_t* forgets = f.forgets.data();
        const auto mark_prefixes = [](const IdIndex* items, uint32_t item_count, const uint64_t* prefixes,
                                      uint32_t prefix_count, uint8_t* causes, uint8_t value) {
            if (!item_count || !prefix_count)
                return;
            uint32_t pos = 0;
            for (uint32_t idx = 0; idx < prefix_count && pos < item_count; ++idx) {
                const uint64_t want = prefixes[idx];
                if (idx > 0 && want == prefixes[idx - 1])
                    continue;
                const uint64_t lo_id = want << 24;
                if (items[pos].id < lo_id) {
                    const IdIndex* it =
                        std::lower_bound(items + pos, items + item_count, lo_id,
                                         [](const IdIndex& a, uint64_t target) { return a.id < target; });
                    pos = static_cast<uint32_t>(it - items);
                }
                while (pos < item_count && owner_prefix(items[pos].id) == want) {
                    causes[items[pos].index] = value;
                    ++pos;
                }
            }
        };
        const auto mark_ids = [](const IdIndex* items, uint32_t item_count, const uint64_t* ids, uint32_t id_count,
                                 uint8_t* causes, uint8_t value) {
            if (!item_count || !id_count)
                return;
            uint32_t pos = 0;
            for (uint32_t idx = 0; idx < id_count && pos < item_count; ++idx) {
                const uint64_t want = ids[idx];
                if (idx > 0 && want == ids[idx - 1])
                    continue;
                if (items[pos].id < want) {
                    const IdIndex* it =
                        std::lower_bound(items + pos, items + item_count, want,
                                         [](const IdIndex& a, uint64_t target) { return a.id < target; });
                    pos = static_cast<uint32_t>(it - items);
                }
                while (pos < item_count && items[pos].id == want) {
                    causes[items[pos].index] = value;
                    ++pos;
                }
            }
        };
        mark_prefixes(sorted, n, forgets, f.forget_count, cause, SL_SNAP_FORGET);
        mark_prefixes(sorted, n, owner_snaps, f.owner_snap_count, cause, SL_SNAP_EXPLICIT);
        mark_ids(sorted, n, snaps, f.snap_count, cause, SL_SNAP_EXPLICIT);
        for (uint32_t i = 0; i < f.xform_count; ++i)
            if (f.xforms[i].flags & SL_XFORM_SNAP)
                cause[i] = SL_SNAP_EXPLICIT;
        mark_prefixes(mesh_sorted, m, forgets, f.forget_count, mesh_cause, SL_SNAP_FORGET);
        mark_prefixes(mesh_sorted, m, owner_snaps, f.owner_snap_count, mesh_cause, SL_SNAP_EXPLICIT);
        mark_ids(mesh_sorted, m, snaps, f.snap_count, mesh_cause, SL_SNAP_EXPLICIT);
    } else {
        for (uint32_t i = 0; i < f.xform_count; ++i)
            if (f.xforms[i].flags & SL_XFORM_SNAP)
                cause[i] = SL_SNAP_EXPLICIT;
    }
    order_draws(f, memo);
    if (held.owns_lock())
        held.unlock();
    sink_->prepare(f);
    prepare_ns_.fetch_add(sl_time_now_ns() - start, std::memory_order_relaxed);
}

void Renderer::prepare_job(void* preparation) {
    Preparation& p = *static_cast<Preparation*>(preparation);
    p.renderer->prepare(*p.frame);
}

void Renderer::wait_prepared(uint32_t slot, std::atomic<uint64_t>& waits, std::atomic<uint64_t>& wait_ns) {
    JobGroup& done = preparations_[slot].done;
    if (done.done())
        return;
    const uint64_t start = sl_time_now_ns();
    jobs_.wait(done);
    waits.fetch_add(1, std::memory_order_relaxed);
    wait_ns.fetch_add(sl_time_now_ns() - start, std::memory_order_relaxed);
}

sl_result Renderer::submit(Frame* frame) {
    if (!recording(frame))
        return SL_ERROR_INVALID_ARGUMENT;
    const std::shared_lock sink_lock(sink_mutex_);
    // Its time is the tick's it is submitted in, not begun in: a game that begins its frame before waiting for the
    // retrace submits it in the next tick, which it then belongs to.
    frame->sim_ns = tick_sim_ns_.load(std::memory_order_acquire);
    std::memcpy(frame->forgets.data(), forgets_.data(), sizeof(uint64_t) * forget_count_);
    frame->forget_count = forget_count_;
    forget_count_ = 0;
    // The sink hashes snaps, owner snaps and forgets sorted, so the order they were given in does not count.
    std::sort(frame->snaps.data(), frame->snaps.data() + frame->snap_count);
    std::sort(frame->owner_snaps.data(), frame->owner_snaps.data() + frame->owner_snap_count);
    std::sort(frame->forgets.data(), frame->forgets.data() + frame->forget_count);
    frame->smooth_2d = smooth_shown_.load(std::memory_order_relaxed);
    sink_->submitted(*frame, resources_);
    // The capture, after the sink's checks and before a worker derives the rest; the last one not taken is freed.
    free_capture(capture_);
    capture_ = capture_frames_ ? build_capture(*frame, resources_) : nullptr;
    if (frame->problems) {
        invalid_.fetch_add(1, std::memory_order_relaxed);
        problems_.fetch_add(frame->problems, std::memory_order_relaxed);
    }
    last_hash_.store(frame->hash, std::memory_order_relaxed);
    const uint32_t slot = static_cast<uint32_t>(frame - frames_);
    packs_.follow_packs();
    // The scene's classes, while wanted: after the capture and the hash, which keep a hidden class's draws, and before
    // a worker derives the rest, which then passes them by as every sink does.
    classes_.submit(*frame, resources_);
    if (!frame->classes.empty())
        sink_->classified(*frame);
    // The swap replaces the older of the two latest. When no present has run its copies, it is drawn first, as the
    // last chance of all: so a goldens run between captures, and a window more than two frames behind, still runs
    // them. latest_ is written on this thread alone, so it is read here without the lock. That draw runs with no
    // preparation beside it, this frame's starting after it: SDL_GPU's Vulkan backend (3.4) defragments memory in any
    // submit while no window is claimed, and moves resources that a command buffer another thread still records then
    // writes into their old memory, lost. sonarlib's SDL fix (third_party/sdl3/patches) defers that while any command
    // buffer is being recorded; an installed SDL lacks it, so this wait stays. This frame's preparation starts before
    // the swap, which lets a present find it.
    const uint32_t replaced = slot_count <= 2 ? latest_[1] : latest_[0];
    const auto prepare_and_swap = [&] {
        jobs_.submit(preparations_[slot].done, &prepare_job, &preparations_[slot]);
        std::lock_guard lock(mutex_);
        if constexpr (slot_count <= 2) {
            latest_[0] = none;
            latest_[1] = slot;
        } else {
            latest_[0] = latest_[1];
            latest_[1] = slot;
        }
        recording_slot_ = none;
    };
    if (replaced != none && copies_pending(frames_[replaced])) {
        std::lock_guard presenting(present_mutex_); // the latch's order: before mutex_
        if (copies_pending(frames_[replaced])) {    // a present may have drawn it meanwhile
            for (uint32_t i = 0; i < slot_count; ++i)
                wait_prepared(i, present_waits_, present_wait_ns_);
            draw_unpresented(replaced);
        }
        prepare_and_swap();
    } else {
        prepare_and_swap();
    }
    recording_ = nullptr;
    submitted_.fetch_add(1, std::memory_order_relaxed);
    submit_sim_ns_.store(frame->sim_ns, std::memory_order_release);
    window_frame_submitted(frame->serial);
    packs_.deliver(*sink_, frame->serial); // the replacements loaded, each drawn from the next frame's present
    collect();
    return SL_OK;
}

void Renderer::settle_texture_packs() {
    // Take any pending window mipmaps/anisotropy change first so levels pre-staged for a live toggle settle before
    // this present draws.
    take_display_texture_detail();
    // The stand-ins staged so far: packs' replacements, and with generated mipmaps the levels made.
    if (texture_pack_generation() == 0 && !detail_applied_.mipmaps)
        return;
    const std::lock_guard presenting(present_mutex_);
    for (Preparation& p : preparations_)
        jobs_.wait(p.done); // the sink's prepared draws are not being written
    sink_->settle_replacements();
}

sl_result Renderer::set_texture_packs(bool on) {
    // While the target follows a window, its sonar.video.texture_packs decides (present()).
    if (const WindowSystem* windows = window_system(); windows && windows->followed(nullptr))
        return SL_ERROR_BUSY;
    packs_asked_ = on;
    packs_.set(on && !packs_held_off_.load(std::memory_order_relaxed));
    return SL_OK;
}

sl_result Renderer::set_smooth_motion(bool on) {
    // While the target follows a window, its sonar.video.smooth_motion decides (present()).
    if (const WindowSystem* windows = window_system(); windows && windows->followed(nullptr))
        return SL_ERROR_BUSY;
    smooth_motion_asked_ = on;
    return SL_OK;
}

bool Renderer::detail_follows() const {
    const WindowSystem* windows = window_system();
    return windows && windows->followed(nullptr);
}

sl_result Renderer::set_mipmaps(bool on) {
    if (detail_follows())
        return SL_ERROR_BUSY;
    detail_asked_.mipmaps = on;
    return SL_OK;
}

sl_result Renderer::set_anisotropy(uint32_t samples) {
    if (samples > 16 || (samples > 1 && (samples & (samples - 1)) != 0))
        return SL_ERROR_INVALID_ARGUMENT;
    if (detail_follows())
        return SL_ERROR_BUSY;
    detail_asked_.anisotropy = static_cast<uint8_t>(samples > 1 ? samples : 0);
    return SL_OK;
}

sl_result Renderer::set_lod_bias(float levels) {
    if (!std::isfinite(levels) || levels < -2.0f || levels > 2.0f)
        return SL_ERROR_INVALID_ARGUMENT;
    if (detail_follows())
        return SL_ERROR_BUSY;
    detail_asked_.lod_bias = static_cast<int16_t>(std::lround(levels * 100.0f));
    return SL_OK;
}

namespace {

// A window's sonar.video.mipmaps, anisotropy and lod_bias as the sink takes them.
TextureDetail window_detail(bool mipmaps, uint32_t anisotropy, int32_t lod_bias) {
    TextureDetail detail;
    detail.mipmaps = mipmaps;
    detail.anisotropy = static_cast<uint8_t>(anisotropy > 1 ? std::min<uint32_t>(anisotropy, 16) : 0);
    detail.lod_bias = static_cast<int16_t>(std::clamp<int32_t>(lod_bias, -200, 200));
    return detail;
}

} // namespace

void Renderer::take_display_texture_detail() {
    bool mipmaps = false;
    uint32_t anisotropy = 0;
    int32_t lod_bias = 0;
    if (const WindowSystem* windows = window_system();
        windows && windows->bound_texture_detail(&mipmaps, &anisotropy, &lod_bias))
        detail_asked_ = window_detail(mipmaps, anisotropy, lod_bias);
    const std::lock_guard presenting(present_mutex_);
    apply_texture_detail();
}

void Renderer::apply_texture_detail() {
    TextureDetail detail = detail_asked_;
    if (const WindowSystem* windows = window_system(); windows) {
        bool mipmaps = false;
        uint32_t anisotropy = 0;
        int32_t lod_bias = 0;
        if (windows->followed_texture_detail(&mipmaps, &anisotropy, &lod_bias))
            detail = window_detail(mipmaps, anisotropy, lod_bias);
    }
    if (detail_held_off_.load(std::memory_order_relaxed))
        detail = {};
    if (detail == detail_applied_)
        return;
    detail_applied_ = detail;
    sink_->set_texture_detail(detail);
    packs_.set_levels(detail.mipmaps);
}

sl_result Renderer::set_bloom(sl_bloom bloom) {
    if (bloom != SL_BLOOM_OFF && bloom != SL_BLOOM_SUBTLE && bloom != SL_BLOOM_STRONG && bloom != SL_BLOOM_FAINT)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    if (detail_follows())
        return SL_ERROR_BUSY;
    effects_asked_.bloom = bloom;
    return SL_OK;
}

sl_result Renderer::set_ambient_occlusion(bool on) {
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    if (detail_follows())
        return SL_ERROR_BUSY;
    effects_asked_.occlusion = on;
    return SL_OK;
}

sl_result Renderer::set_bounce_lighting(bool on) {
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    if (detail_follows())
        return SL_ERROR_BUSY;
    effects_asked_.bounce = on;
    return SL_OK;
}

sl_result Renderer::set_vibrancy(bool on) {
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    if (detail_follows())
        return SL_ERROR_BUSY;
    effects_asked_.vibrancy = on;
    return SL_OK;
}

namespace {

// sl_effects_tuning's fields and their ranges (render.h).
struct TuningField {
    float sl_effects_tuning::* field;
    float most;
};
constexpr TuningField tuning_fields[] = {
    {&sl_effects_tuning::bloom_threshold, 1.0f},   {&sl_effects_tuning::bloom_knee, 1.0f},
    {&sl_effects_tuning::bloom_subtle, 8.0f},      {&sl_effects_tuning::bloom_strong, 8.0f},
    {&sl_effects_tuning::occlusion_radius, 0.25f}, {&sl_effects_tuning::occlusion_strength, 4.0f},
    {&sl_effects_tuning::occlusion_fade, 1.0f},    {&sl_effects_tuning::bloom_faint, 8.0f},
    {&sl_effects_tuning::shadow_prelit, 1.0f},     {&sl_effects_tuning::reflection_strength, 2.0f},
};
static_assert(sizeof(uint32_t) + std::size(tuning_fields) * sizeof(float) == sizeof(sl_effects_tuning));

} // namespace

sl_result Renderer::set_effect_params(const sl_effect_params* params) {
    EffectParams resolved{};
    if (params) {
        if (!std::isfinite(params->scatter_bias) || params->scatter_bias < -1.0f || params->scatter_bias > 1.0f)
            return SL_ERROR_INVALID_ARGUMENT;
        if (!std::isfinite(params->emission_exposure) || params->emission_exposure > 1.0f)
            return SL_ERROR_INVALID_ARGUMENT;
        if (!std::isfinite(params->ambient_floor) || params->ambient_floor < 0.0f || params->ambient_floor > 0.25f)
            return SL_ERROR_INVALID_ARGUMENT;
        if (params->debug_view > 10u)
            return SL_ERROR_INVALID_ARGUMENT;
        resolved.scatter_bias = params->scatter_bias;
        resolved.emission_exposure = params->emission_exposure < 0.0f ? 0.15f : params->emission_exposure;
        resolved.ambient_floor = params->ambient_floor;
        resolved.debug_view = params->debug_view;
        resolved.no_dither = params->no_dither != 0;
    }
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    effects_asked_.effect_params = resolved;
    return SL_OK;
}

sl_result Renderer::set_effects_tuning(const sl_effects_tuning* tuning) {
    sl_effects_tuning resolved{};
    for (const TuningField& f : tuning_fields) {
        const float v = tuning ? tuning->*f.field : 0.0f;
        if (!std::isfinite(v) || v < 0.0f || v > f.most)
            return SL_ERROR_INVALID_ARGUMENT;
        resolved.*f.field = v > 0.0f ? v : default_effects_tuning.*f.field;
    }
    if (!sink_->draws_effects())
        return SL_ERROR_UNSUPPORTED;
    effects_asked_.tuning = resolved;
    return SL_OK;
}

void Renderer::take_display_effects() {
    sl_bloom bloom = SL_BLOOM_OFF;
    bool occlusion = false;
    bool bounce = false;
    bool vibrancy = false;
    if (const WindowSystem* windows = window_system();
        windows && windows->bound_effects(&bloom, &occlusion, &bounce, &vibrancy)) {
        effects_asked_.bloom = bloom;
        effects_asked_.occlusion = occlusion;
        effects_asked_.bounce = bounce;
        effects_asked_.vibrancy = vibrancy;
        EffectParams ep{};
        if (windows->bound_effect_params(&ep.scatter_bias, &ep.emission_exposure, &ep.ambient_floor, &ep.debug_view,
                                         &ep.no_dither))
            effects_asked_.effect_params = ep;
    }
}

void Renderer::follow_display() {
    const std::lock_guard presenting(present_mutex_);
    apply_effects(); // as at a present, before the target is fitted
    sink_->fit_target();
}

void Renderer::apply_effects() {
    Effects effects = effects_asked_;
    if (const WindowSystem* windows = window_system(); windows) {
        (void)windows->followed_effects(&effects.bloom, &effects.occlusion, &effects.bounce, &effects.vibrancy);
        (void)windows->followed_effect_params(
            &effects.effect_params.scatter_bias, &effects.effect_params.emission_exposure,
            &effects.effect_params.ambient_floor, &effects.effect_params.debug_view, &effects.effect_params.no_dither);
    }
    if (effects_held_off_.load(std::memory_order_relaxed)) {
        effects.bloom = SL_BLOOM_OFF;
        effects.occlusion = false;
        effects.bounce = false;
        effects.vibrancy = false;
    }
    if (effects == effects_applied_)
        return;
    effects_applied_ = effects;
    sink_->set_effects(effects);
}

sl_capture* Renderer::capture_take() {
    sl_capture* capture = capture_;
    capture_ = nullptr;
    return capture;
}

void Renderer::stats(sl_render_stats& out) const {
    out = {};
    out.frames_submitted = submitted_.load(std::memory_order_relaxed);
    out.frames_presented = presented_.load(std::memory_order_relaxed);
    out.frames_invalid = invalid_.load(std::memory_order_relaxed);
    out.problems = problems_.load(std::memory_order_relaxed);
    out.overflows = overflows_.load(std::memory_order_relaxed);
    out.meshes = meshes_.load(std::memory_order_relaxed);
    out.materials = materials_.load(std::memory_order_relaxed);
    out.textures = textures_.load(std::memory_order_relaxed);
    out.models = live_models_.load(std::memory_order_relaxed);
    out.pending_releases = pending_releases_.load(std::memory_order_relaxed);
    out.prepare_ns = prepare_ns_.load(std::memory_order_relaxed);
    out.present_waits = present_waits_.load(std::memory_order_relaxed);
    out.present_wait_ns = present_wait_ns_.load(std::memory_order_relaxed);
    out.begin_waits = begin_waits_.load(std::memory_order_relaxed);
    out.begin_wait_ns = begin_wait_ns_.load(std::memory_order_relaxed);
    out.frames_drawn_unpresented = drawn_unpresented_.load(std::memory_order_relaxed);
    out.presents_held = presents_held_.load(std::memory_order_relaxed);
    {
        const std::shared_lock sink_lock(sink_mutex_);
        if (sink_)
            sink_->stats(out);
    }
    packs_.stats(out);
    classes_.stats(out);
}

} // namespace sonar::render
