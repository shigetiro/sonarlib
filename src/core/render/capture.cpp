// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/capture.hpp"

#include "render/texture_convert.hpp"

#include <sonar/alloc.h>
#include <sonar/dev/render.h>
#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/base/math.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace sonar::render {
namespace {

// ---- Reading meshes ---------------------------------------------------------------------------------------------

// An attribute as the GPU sink's mirror_layout reads it (gpu_sink.cpp): one in a format it treats as absent is
// absent.
struct Attribute {
    bool present = false;
    uint32_t format = 0;
    uint32_t offset = 0;
};

// A draw's mesh as a capture reads it: a frame mesh from the frame, any other from its kept data.
struct Source {
    const sl_vertex_attribute* attributes = nullptr;
    uint32_t attribute_count = 0;
    uint32_t vertex_count = 0;
    uint32_t stride = 0;
    uint32_t index_format = SL_INDEX_NONE;
    uint32_t primitive = SL_PRIMITIVE_TRIANGLES;
    uint64_t elements = 0;
    const uint8_t* vertices = nullptr;
    const uint8_t* indices = nullptr;
    // A mesh with terms' kept starts and terms (sink.hpp, Mesh::term_starts); null without them.
    const uint32_t* term_starts = nullptr;
    const sl_mesh_term* terms = nullptr;
    uint32_t term_count = 0;
    // A retained mesh's morph targets (Mesh::morph): their count, flags and deltas, and whether they move normals.
    // The deltas are per vertex, or per term with terms.
    uint32_t morph_targets = 0;
    uint32_t morph_flags = 0;
    bool morph_normals = false;
    const float* morph = nullptr;
};

// The mesh draw d of f names; false when it has none, which the sink's checks have refused already.
bool find_source(const Frame& f, const Resources& resources, uint32_t id, Source& s) {
    if (is_frame_mesh(id)) {
        if (id > f.mesh_count)
            return false;
        const sl_mesh_desc& m = f.mesh_descs[id - 1];
        s.attributes = m.attributes;
        s.attribute_count = m.attribute_count;
        s.vertex_count = m.vertex_count;
        s.stride = m.vertex_stride;
        s.index_format = raw(m.index_format);
        s.primitive = raw(m.primitive);
        s.elements = element_count(m);
        s.vertices = static_cast<const uint8_t*>(m.vertices);
        s.indices = static_cast<const uint8_t*>(m.indices);
        return true;
    }
    const Mesh* m = resources.mesh(id, f.serial);
    if (!m)
        return false;
    s.attributes = mesh_attributes(*m);
    s.attribute_count = m->attribute_count;
    s.vertex_count = m->vertex_count;
    s.stride = m->vertex_stride;
    s.index_format = raw(m->index_format);
    s.primitive = raw(m->primitive);
    s.elements = m->element_count();
    // The kept data: the vertices, then the indices (sink.hpp, Mesh::data).
    s.vertices = m->data.data();
    s.indices = s.index_format == SL_INDEX_NONE ? nullptr : s.vertices + size_t{m->vertex_count} * m->vertex_stride;
    if (m->terms && !m->term_starts.empty()) {
        s.term_starts = m->term_starts.data();
        s.terms = m->term_list.data();
        s.term_count = m->term_count;
    }
    if (!m->morph.empty()) {
        s.morph_targets = m->morph_target_count;
        s.morph_flags = m->morph_flags;
        s.morph_normals = m->morph_normals;
        s.morph = m->morph.data();
    }
    return true;
}

const sl_vertex_attribute* find_attribute(const Source& s, uint32_t semantic) {
    for (uint32_t i = 0; i < s.attribute_count; ++i)
        if (raw(s.attributes[i].semantic) == semantic)
            return &s.attributes[i];
    return nullptr;
}

// The first attribute of a semantic, as mirror_layout takes it: absent in UINT8X4, or, for a set of texture
// coordinates, in any format but FLOAT2 and SNORM16X2.
Attribute layout_attribute(const Source& s, uint32_t semantic) {
    const sl_vertex_attribute* a = find_attribute(s, semantic);
    if (!a)
        return {};
    const uint32_t format = raw(a->format);
    const bool texcoord =
        semantic == SL_VERTEX_TEXCOORD || (semantic >= SL_VERTEX_TEXCOORD1 && semantic <= SL_VERTEX_TEXCOORD7);
    if (texcoord ? format != SL_VERTEX_FLOAT2 && format != SL_VERTEX_SNORM16X2 : format == SL_VERTEX_UINT8X4)
        return {};
    return {true, format, a->offset};
}

// An attribute of the vertex at `vertex` as the GPU's vertex input reads it: the components its format has, the
// rest from (0, 0, 0, 1); UNORM8X4 as v / 255 and SNORM16 as v / 32767, at least -1. A null vertex reads zero bytes.
Vec4 fetch(const uint8_t* vertex, const Attribute& a) {
    uint8_t bytes[16] = {};
    if (vertex)
        std::memcpy(bytes, vertex + a.offset, vertex_format_size(a.format));
    float c[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    switch (a.format) {
    case SL_VERTEX_FLOAT1:
    case SL_VERTEX_FLOAT2:
    case SL_VERTEX_FLOAT3:
    case SL_VERTEX_FLOAT4: std::memcpy(c, bytes, vertex_format_size(a.format)); break;
    case SL_VERTEX_UNORM8X4:
        for (int i = 0; i < 4; ++i)
            c[i] = static_cast<float>(bytes[i]) / 255.0f;
        break;
    case SL_VERTEX_SNORM16X2:
    case SL_VERTEX_SNORM16X4:
        for (uint32_t i = 0; i < (a.format == SL_VERTEX_SNORM16X2 ? 2u : 4u); ++i) {
            int16_t v;
            std::memcpy(&v, bytes + 2 * i, sizeof v);
            c[i] = std::max(static_cast<float>(v) / 32767.0f, -1.0f);
        }
        break;
    default: break;
    }
    return {c[0], c[1], c[2], c[3]};
}

// ---- Evaluating vertices, as shaders/mesh.hlsli does ------------------------------------------------------------

// Each channel of v clamped to 0 to 1, NaN reading 0, as HLSL's saturate.
Vec4 saturate(const Vec4& v) {
    const auto s = [](float x) { return std::fmin(std::fmax(x, 0.0f), 1.0f); };
    return {s(v.x), s(v.y), s(v.z), s(v.w)};
}

// v at unit length, or as it is, with false, when it has none (mesh.hlsli, normalize_nonzero).
bool normalize_nonzero(Vec3& v) {
    const float length_squared = dot(v, v);
    if (!(length_squared > 0.0f))
        return false;
    v = v * (1.0f / std::sqrt(length_squared));
    return true;
}

float safe_divide(float n, float d) { return d == 0.0f ? (n > 0.0f ? 1.0f : 0.0f) : n / d; }

// A light as the GPU sink pushes it (gpu_sink.cpp, the lights of a lit or embossed batch): in view space; a w of 0
// in its position marks a light the draw lacks.
struct Light {
    Vec4 position;
    Vec3 direction;
    Vec4 color;
    Vec3 angle;
    Vec3 distance;
};

// What evaluating one draw's vertices reads, worked out once for the draw.
struct DrawEval {
    const Frame* frame = nullptr;
    const sl_draw_desc* d = nullptr;
    Source source;
    Attribute position, colors[2], uvs[8], normal, binormal, tangent;
    bool skinned = false;
    uint32_t joints_offset = 0;
    bool weighted = false; // a skinned draw's mesh has weights
    uint32_t weights_format = 0, weights_offset = 0;
    bool termed = false;   // a skinned draw's mesh has terms
    Mat34 view;            // view from world
    Mat44 clip_from_world; // the view's projection times its camera's view
    Mat44 clip_from_model; // a rigid draw's: times its first transform
    Mat34 eye, eye_normal; // a rigid draw's view from model, and the view's rotation times its normal matrix
    bool combiner = false;
    uint32_t channel_count = 0;
    uint32_t texgen_count = 0;
    uint32_t texgens[SL_COMBINER_MAX_TEXGENS] = {}; // packed as gpu_sink.cpp packs them
    uint32_t projected = 0;                         // bit n: generator n divides by q
    Mat34 texgen_matrices[SL_COMBINER_MAX_TEXGENS][2];
    uint32_t channels[SL_COMBINER_LIGHTING_CHANNELS] = {};
    Vec4 ambient[2], material[2]; // the registers, 0 to 255
    Light lights[SL_COMBINER_MAX_LIGHTS];
};

// The world matrix of transform handle id of the frame, or the identity for a zero handle or one past its count.
Mat34 xform_world(const Frame& f, uint32_t id) {
    return id && id <= f.xform_count ? Mat34(f.xforms[id - 1].world) : Mat34();
}

// Its normal matrix: sl_xform_set_normal's, or the world matrix where it has none.
Mat34 xform_normal(const Frame& f, uint32_t id) {
    return id && id <= f.xform_count && f.normal_count && f.has_normal[id - 1] ? Mat34(f.normals[id - 1])
                                                                               : xform_world(f, id);
}

// How much of light i's color reaches a vertex at view-space position p with unit normal n through a channel with
// control c (mesh.hlsli, light_scale).
float light_scale(const Light& light, uint32_t c, const Vec3& p, const Vec3& n) {
    const Vec3 dir = light.direction, cos_att = light.angle;
    Vec3 dist_att = light.distance;
    Vec3 ldir = light.position.xyz() - p;
    const uint32_t diffuse = (c >> 3) & 3u, attenuation = (c >> 5) & 3u;
    float attn = 1.0f;
    if (attenuation == 1u) { // spot
        const float dist2 = dot(ldir, ldir), dist = std::sqrt(dist2);
        if (dist > 0.0f)
            ldir = ldir / dist;
        const float angle = std::fmax(0.0f, dot(dir, ldir));
        attn = safe_divide(std::fmax(0.0f, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * dist + dist_att.z * dist2);
    } else if (attenuation == 0u) { // specular: dir is the half-angle
        normalize_nonzero(ldir);
        const float angle = dot(ldir, n) >= 0.0f ? std::fmax(0.0f, dot(dir, n)) : 0.0f;
        if (diffuse != 0u)
            normalize_nonzero(dist_att);
        attn = safe_divide(std::fmax(0.0f, cos_att.x + cos_att.y * angle + cos_att.z * angle * angle),
                           dist_att.x + dist_att.y * angle + dist_att.z * angle * angle);
    } else if (!normalize_nonzero(ldir)) {
        ldir = n;
    }
    if (diffuse == 0u)
        return attn;
    const float d = dot(ldir, n);
    return attn * (diffuse == 1u ? d : std::fmax(0.0f, d));
}

// Lighting channel j's color and alpha, 0 to 255, for a vertex at view-space position p with unit normal n and
// vertex color vtx, 0 to 255 (mesh.hlsli, channel_color).
Vec4 channel_color(const DrawEval& e, uint32_t j, const Vec3& p, const Vec3& n, const Vec4& vtx) {
    float result[4] = {};
    for (uint32_t part = 0; part < 2; ++part) {
        const uint32_t c = e.channels[j + part * 2];
        const Vec4 material = (c & 2u) ? vtx : e.material[j];
        Vec4 l{255.0f, 255.0f, 255.0f, 255.0f};
        if (c & 1u) {
            l = (c & 4u) ? vtx : e.ambient[j];
            for (uint32_t i = 0; i < SL_COMBINER_MAX_LIGHTS; ++i)
                if ((c >> (8 + i)) & 1u)
                    l = l + e.lights[i].color * light_scale(e.lights[i], c, p, n);
        }
        // The sum truncated to 0 to 255, then the material scaled by it in 256ths, 255 reading as 256. NaN reads
        // 255: the minimum is taken first.
        const float lf[4] = {l.x, l.y, l.z, l.w}, mf[4] = {material.x, material.y, material.z, material.w};
        for (uint32_t k = part ? 3u : 0u; k < (part ? 4u : 3u); ++k) {
            const uint32_t li = static_cast<uint32_t>(std::fmax(std::fmin(lf[k], 255.0f), 0.0f));
            result[k] = static_cast<float>((static_cast<uint32_t>(mf[k]) * (li + (li >> 7))) >> 8);
        }
    }
    return {result[0], result[1], result[2], result[3]};
}

// Generator n's s, t and q (mesh.hlsli, generate).
Vec3 generate(const DrawEval& e, uint32_t n, const Vec3& position, const Vec4 (&colors)[2], const Vec2 (&uvs)[8],
              const Vec3& normal, const Vec3& binormal, const Vec3& tangent, const Vec3 (&earlier)[8],
              const Vec3& eye_position, const Vec3& eye_tangent, const Vec3& eye_binormal) {
    const uint32_t g = e.texgens[n];
    const uint32_t type = g & 3u, source = (g >> 2) & 15u;
    if (type == 1u) {
        // The unit direction to the light, along the unnormalized tangent and binormal; none for a light the draw
        // lacks, or at the vertex. The source is an earlier generator (sl_material_create checks it).
        const Light& light = e.lights[(g >> 9) & 7u];
        Vec3 ldir = light.position.xyz() - eye_position;
        if (light.position.w == 0.0f || !normalize_nonzero(ldir))
            ldir = Vec3{};
        return earlier[source] + Vec3{dot(ldir, eye_tangent), dot(ldir, eye_binormal), 0.0f};
    }
    if (type != 0u)
        return {colors[type & 1u].x, colors[type & 1u].y, 1.0f};
    Vec4 coord{0.0f, 0.0f, 1.0f, 1.0f};
    if (source == 0u)
        coord = Vec4{position, 1.0f};
    else if (source == 1u)
        coord = Vec4{normal, 1.0f};
    else if (source == 2u)
        coord = colors[0];
    else if (source == 3u)
        coord = Vec4{binormal, 1.0f};
    else if (source == 4u)
        coord = Vec4{tangent, 1.0f};
    else if (source < 13u)
        coord = Vec4{uvs[source - 5u].x, uvs[source - 5u].y, 1.0f, 1.0f};
    if (!(g & 0x80u))
        coord.z = 1.0f;
    const Mat34& m = e.texgen_matrices[n][0];
    Vec3 stq{dot(m.row(0), coord), dot(m.row(1), coord), (g & 0x40u) ? dot(m.row(2), coord) : 1.0f};
    if (g & 0x100u) {
        const float length_squared = dot(stq, stq);
        if (length_squared > 0.0f)
            stq = stq * (1.0f / std::sqrt(length_squared));
    }
    const Mat34& post = e.texgen_matrices[n][1];
    const Vec4 p{stq, 1.0f};
    return {dot(post.row(0), p), dot(post.row(1), p), dot(post.row(2), p)};
}

// 0 to 255, as the combiner reads a color 0 to 1: saturated and rounded.
uint8_t to_byte(float v) { return static_cast<uint8_t>(std::round(std::fmin(std::fmax(v, 0.0f), 1.0f) * 255.0f)); }

void store_color(uint8_t (&out)[4], const Vec4& v) {
    out[0] = to_byte(v.x);
    out[1] = to_byte(v.y);
    out[2] = to_byte(v.z);
    out[3] = to_byte(v.w);
}

// Element e's position and normal moved by the draw's morph weights, as morph.comp.hlsl moves them: each target's
// delta times its weight added in turn, a weight past the mesh's targets or of zero skipped, and the normal made
// unit length again where the mesh asks and it is not zero. Normals move only where the targets have them. The
// elements are the vertices, or the terms of a mesh with terms.
void morph_element(const Source& s, const sl_draw_desc& d, uint32_t e, Vec3& position, Vec3& normal) {
    const uint32_t count = s.term_starts ? s.term_count : s.vertex_count;
    const size_t deltas = size_t{s.morph_targets} * count * 3;
    for (uint32_t t = 0; t < d.morph_weight_count && t < s.morph_targets; ++t) {
        const float w = d.morph_weights[t];
        if (w == 0.0f)
            continue;
        const float* p = s.morph + (size_t{t} * count + e) * 3;
        position += Vec3{p[0], p[1], p[2]} * w;
    }
    if (!s.morph_normals)
        return;
    bool moved = false;
    for (uint32_t t = 0; t < d.morph_weight_count && t < s.morph_targets; ++t) {
        const float w = d.morph_weights[t];
        if (w == 0.0f)
            continue;
        const float* n = s.morph + deltas + (size_t{t} * count + e) * 3;
        moved = moved || n[0] != 0.0f || n[1] != 0.0f || n[2] != 0.0f;
        normal += Vec3{n[0], n[1], n[2]} * w;
    }
    if ((s.morph_flags & SL_MESH_MORPH_NORMALIZE) != 0 && moved) {
        const float length_squared = dot(normal, normal);
        if (length_squared > 0.0f)
            normal = normal / std::sqrt(length_squared);
    }
}

// Vertex v of the draw, as the GPU sink's vertex shader writes it out (mesh.hlsli, main), with the coordinates
// divided by q where projected. A vertex past the mesh's reads zero bytes.
sl_capture_vertex evaluate(const DrawEval& e, uint32_t v) {
    const Source& s = e.source;
    const uint8_t* vertex = s.vertices && v < s.vertex_count ? s.vertices + size_t{v} * s.stride : nullptr;
    const Frame& f = *e.frame;
    const sl_draw_desc& d = *e.d;

    Vec3 model_position = fetch(vertex, e.position).xyz();
    Vec3 model_normal = e.normal.present ? fetch(vertex, e.normal).xyz() : Vec3{};
    if (s.morph && d.morph_weight_count && vertex && !s.term_starts)
        morph_element(s, d, v, model_position, model_normal);
    const Vec3 model_binormal = e.binormal.present ? fetch(vertex, e.binormal).xyz() : Vec3{};
    const Vec3 model_tangent = e.tangent.present ? fetch(vertex, e.tangent).xyz() : Vec3{};

    // The generators' sources, in model space for a rigid draw and in world space for a skinned one, and the view
    // space values lighting and emboss read.
    Vec3 position, normal, binormal, tangent, eye_position, eye_normal, eye_tangent, eye_binormal;
    Vec4 clip;
    if (e.skinned && e.termed) {
        // The sum, its terms in order, of each term of nonzero weight's position taken by its joint's transform, its
        // normal by that joint's normal matrix, and the vertex's binormal and tangent by it, times its weight, as
        // mesh.hlsli's MESH_TERMS sums them, each term's position and normal first moved by the draw's morph weights
        // where the mesh has targets. A joint past the draw's transforms, which the sink's checks refuse, is the
        // identity.
        const uint32_t first = s.term_starts && v < s.vertex_count ? s.term_starts[v] : 0u;
        const uint32_t end = s.term_starts && v < s.vertex_count ? s.term_starts[v + 1] : 0u;
        for (uint32_t t = first; t < end; ++t) {
            const sl_mesh_term& term = s.terms[t];
            if (term.weight == 0.0f)
                continue;
            const uint32_t id = term.joint < d.xform_count ? d.xforms[term.joint].id : 0u;
            const Mat34 world = xform_world(f, id), world_normal = xform_normal(f, id);
            Vec3 term_position{term.position[0], term.position[1], term.position[2]};
            Vec3 term_normal{term.normal[0], term.normal[1], term.normal[2]};
            if (s.morph && d.morph_weight_count)
                morph_element(s, d, t, term_position, term_normal);
            position += transform_point(world, term_position) * term.weight;
            if (e.normal.present)
                normal += transform_vector(world_normal, term_normal) * term.weight;
            binormal += transform_vector(world_normal, model_binormal) * term.weight;
            tangent += transform_vector(world_normal, model_tangent) * term.weight;
        }
        clip = transform(e.clip_from_world, Vec4{position, 1.0f});
        eye_position = transform_point(e.view, position);
        eye_normal = transform_vector(e.view, normal);
        eye_tangent = transform_vector(e.view, tangent);
        eye_binormal = transform_vector(e.view, binormal);
    } else if (e.skinned && e.weighted) {
        // The sum, joint x to w, of each joint of nonzero weight's transform of the vertex times its weight, as
        // mesh.hlsli's MESH_WEIGHTS sums it. A joint past the draw's transforms, which the sink's checks refuse, is
        // the identity.
        float w[4] = {};
        if (vertex)
            vertex_weights(vertex + e.weights_offset, e.weights_format, w);
        for (uint32_t i = 0; i < 4; ++i) {
            if (w[i] == 0.0f)
                continue;
            const uint32_t joint = vertex[e.joints_offset + i];
            const uint32_t id = joint < d.xform_count ? d.xforms[joint].id : 0u;
            const Mat34 world = xform_world(f, id), world_normal = xform_normal(f, id);
            position += transform_point(world, model_position) * w[i];
            normal += transform_vector(world_normal, model_normal) * w[i];
            binormal += transform_vector(world_normal, model_binormal) * w[i];
            tangent += transform_vector(world_normal, model_tangent) * w[i];
        }
        clip = transform(e.clip_from_world, Vec4{position, 1.0f});
        eye_position = transform_point(e.view, position);
        eye_normal = transform_vector(e.view, normal);
        eye_tangent = transform_vector(e.view, tangent);
        eye_binormal = transform_vector(e.view, binormal);
    } else if (e.skinned) {
        // The transform its joint names; a joint past the draw's transforms, which the sink's checks refuse, is
        // the identity.
        const uint32_t joint = vertex ? vertex[e.joints_offset] : 0u;
        const uint32_t id = joint < d.xform_count ? d.xforms[joint].id : 0u;
        const Mat34 world = xform_world(f, id), world_normal = xform_normal(f, id);
        position = transform_point(world, model_position);
        normal = transform_vector(world_normal, model_normal);
        binormal = transform_vector(world_normal, model_binormal);
        tangent = transform_vector(world_normal, model_tangent);
        clip = transform(e.clip_from_world, Vec4{position, 1.0f});
        eye_position = transform_point(e.view, position);
        eye_normal = transform_vector(e.view, normal);
        eye_tangent = transform_vector(e.view, tangent);
        eye_binormal = transform_vector(e.view, binormal);
    } else {
        position = model_position;
        normal = model_normal;
        binormal = model_binormal;
        tangent = model_tangent;
        clip = transform(e.clip_from_model, Vec4{position, 1.0f});
        eye_position = transform_point(e.eye, position);
        eye_normal = transform_vector(e.eye_normal, normal);
        eye_tangent = transform_vector(e.eye_normal, tangent);
        eye_binormal = transform_vector(e.eye_normal, binormal);
    }
    normalize_nonzero(eye_normal);

    sl_capture_vertex out{};
    out.clip[0] = clip.x;
    out.clip[1] = clip.y;
    out.clip[2] = clip.z;
    out.clip[3] = clip.w;
    if (e.normal.present) {
        out.normal[0] = eye_normal.x;
        out.normal[1] = eye_normal.y;
        out.normal[2] = eye_normal.z;
    }

    const bool has0 = e.colors[0].present, has1 = e.colors[1].present;
    const Vec4 raw0 = has0 ? fetch(vertex, e.colors[0]) : Vec4{}, raw1 = has1 ? fetch(vertex, e.colors[1]) : Vec4{};
    Vec2 uvs[8];
    for (uint32_t n = 0; n < 8; ++n)
        if (e.uvs[n].present) {
            const Vec4 uv = fetch(vertex, e.uvs[n]);
            uvs[n] = {uv.x, uv.y};
        }

    if (!e.combiner) {
        // The fixed function: color 0 is the mesh's, white without one, and color 1 zero; the mesh's sets as they
        // are.
        if (has0)
            store_color(out.color[0], raw0);
        else
            std::memset(out.color[0], 255, sizeof out.color[0]);
        for (uint32_t n = 0; n < 8; ++n) {
            out.texcoord[n][0] = uvs[n].x;
            out.texcoord[n][1] = uvs[n].y;
        }
        return out;
    }

    // Colors as the combiner reads them, 0 to 1.
    Vec4 colors[2] = {has0 ? saturate(raw0) : Vec4{}, has1 ? saturate(raw1) : Vec4{}};
    if (e.channel_count != 0) {
        // The vertex colors 0 to 255: color 0's, or color 1's when the mesh has it alone, and color 1's when it has
        // both; white for a channel without one.
        const Vec4 white{255.0f, 255.0f, 255.0f, 255.0f};
        const auto scaled = [](const Vec4& c) {
            return Vec4{std::round(c.x * 255.0f), std::round(c.y * 255.0f), std::round(c.z * 255.0f),
                        std::round(c.w * 255.0f)};
        };
        const Vec4 vtx0 = has0 ? scaled(colors[0]) : has1 ? scaled(colors[1]) : white;
        const Vec4 vtx1 = has0 && has1 ? scaled(colors[1]) : white;
        const Vec4 lit0 = channel_color(e, 0, eye_position, eye_normal, vtx0);
        const Vec4 lit1 = e.channel_count > 1 ? channel_color(e, 1, eye_position, eye_normal, vtx1) : Vec4{};
        colors[0] = lit0 / 255.0f;
        colors[1] = lit1 / 255.0f;
        const float l0[4] = {lit0.x, lit0.y, lit0.z, lit0.w}, l1[4] = {lit1.x, lit1.y, lit1.z, lit1.w};
        for (int k = 0; k < 4; ++k) {
            out.color[0][k] = static_cast<uint8_t>(l0[k]);
            out.color[1][k] = static_cast<uint8_t>(l1[k]);
        }
    } else {
        store_color(out.color[0], colors[0]);
        store_color(out.color[1], colors[1]);
    }

    Vec3 stq[8];
    for (uint32_t n = 0; n < 8; ++n)
        stq[n] = e.texgen_count == 0 ? Vec3{uvs[n].x, uvs[n].y, 1.0f} : Vec3{0.0f, 0.0f, 1.0f};
    for (uint32_t n = 0; n < e.texgen_count; ++n)
        stq[n] = generate(e, n, position, colors, uvs, normal, binormal, tangent, stq, eye_position, eye_tangent,
                          eye_binormal);
    for (uint32_t n = 0; n < 8; ++n) {
        const bool divide = ((e.projected >> n) & 1u) && stq[n].z != 0.0f;
        out.texcoord[n][0] = divide ? stq[n].x / stq[n].z : stq[n].x;
        out.texcoord[n][1] = divide ? stq[n].y / stq[n].z : stq[n].y;
    }
    return out;
}

// Sets up draw i of f for evaluation; false for a draw a capture leaves out: one the sink's checks refused, an
// unseen one (sl_frame_unseen), a particle set, or one whose mesh has no position the GPU sink can draw.
bool prepare_draw(const Frame& f, const Resources& resources, uint32_t i, DrawEval& e) {
    if (!f.draw_ok[i] || f.unseen[i])
        return false;
    const sl_resolved_draw& rd = f.draws[i];
    const sl_draw_desc& d = rd.desc;
    e.frame = &f;
    e.d = &d;
    if (!find_source(f, resources, d.mesh.id, e.source) || e.source.primitive == SL_PRIMITIVE_PARTICLES)
        return false;
    const Material* material = resources.material(d.material.id, f.serial);
    if (!material)
        return false;
    const sl_vertex_attribute* position = find_attribute(e.source, SL_VERTEX_POSITION);
    if (!position || raw(position->format) == SL_VERTEX_UINT8X4)
        return false;
    e.position = {true, raw(position->format), position->offset};
    e.colors[0] = layout_attribute(e.source, SL_VERTEX_COLOR);
    e.colors[1] = layout_attribute(e.source, SL_VERTEX_COLOR1);
    e.uvs[0] = layout_attribute(e.source, SL_VERTEX_TEXCOORD);
    for (uint32_t n = 1; n < 8; ++n)
        e.uvs[n] = layout_attribute(e.source, SL_VERTEX_TEXCOORD1 + n - 1);
    e.normal = layout_attribute(e.source, SL_VERTEX_NORMAL);
    e.binormal = layout_attribute(e.source, SL_VERTEX_BINORMAL);
    e.tangent = layout_attribute(e.source, SL_VERTEX_TANGENT);
    if (e.source.term_starts) {
        e.skinned = true;
        e.termed = true;
    } else if (const sl_vertex_attribute* joints = find_attribute(e.source, SL_VERTEX_JOINTS)) {
        e.skinned = true;
        e.joints_offset = joints->offset;
        if (const sl_vertex_attribute* weights = find_attribute(e.source, SL_VERTEX_WEIGHTS)) {
            e.weighted = true;
            e.weights_format = raw(weights->format);
            e.weights_offset = weights->offset;
        }
    }

    // The current frame's matrices, as gpu_sink.cpp's draw_view sets them up.
    const sl_view_desc& view = f.views[rd.view.id - 1];
    e.view = Mat34(view.camera.view);
    e.clip_from_world = Mat44(view.camera.projection) * e.view;
    // The material's depth offset, folded in as the GPU sink folds it (offset_depth): clip z gains it times w.
    for (int c = 0; c < 4; ++c)
        e.clip_from_world.m[2][c] += material->depth_offset * e.clip_from_world.m[3][c];
    if (!e.skinned) {
        const uint32_t id = d.xform_count ? d.xforms[0].id : 0u;
        const Mat34 world = xform_world(f, id), normal = xform_normal(f, id);
        e.clip_from_model = e.clip_from_world * world;
        e.eye = e.view * world;
        e.eye_normal = e.view * normal;
    }

    e.combiner = material->has_combiner;
    if (!e.combiner)
        return true;
    const sl_combiner_desc& c = material_combiner(*material);
    e.channel_count = c.channel_count;
    e.texgen_count = c.texgen_count;
    // Packed as gpu_sink.cpp's material mirror packs them; an emboss generator divides as its source does.
    for (uint32_t n = 0; n < c.texgen_count; ++n) {
        const sl_combiner_texgen& t = c.texgens[n];
        e.texgens[n] = uint32_t{t.type} | uint32_t{t.source} << 2 | uint32_t{t.projected} << 6 | uint32_t{t.abc1} << 7 |
                       uint32_t{t.normalize} << 8 | uint32_t{t.light} << 9;
        if (t.type == SL_TEXGEN_MATRIX ? t.projected != 0
                                       : t.type == SL_TEXGEN_EMBOSS && (e.projected >> t.source & 1u))
            e.projected |= 1u << n;
        // Its texture matrix and post matrix (gpu_sink.cpp, push_generate): a zero handle, or one past the draw's,
        // is the identity.
        for (uint32_t m = 0; m < 2; ++m) {
            const uint32_t entry = m * SL_COMBINER_MAX_TEXGENS + n;
            e.texgen_matrices[n][m] = xform_world(f, entry < d.texture_xform_count ? d.texture_xforms[entry].id : 0u);
        }
    }
    // The lights in view space, and the channels' controls without the lights the draw lacks (gpu_sink.cpp,
    // draw_view).
    uint32_t present = 0;
    for (uint32_t l = 0; l < d.light_count && l < SL_COMBINER_MAX_LIGHTS; ++l) {
        const uint32_t id = d.lights[l].id;
        if (!id || id > f.light_count)
            continue;
        const sl_light_desc& light = f.lights[id - 1];
        const Mat34 world = xform_world(f, light.xform.id);
        e.lights[l].position = Vec4{transform_point(e.view, world.column(3)), 1.0f};
        e.lights[l].direction = transform_vector(e.view, world.column(2));
        e.lights[l].color = Vec4{static_cast<float>(light.color[0]), static_cast<float>(light.color[1]),
                                 static_cast<float>(light.color[2]), static_cast<float>(light.color[3])};
        e.lights[l].angle = Vec3{light.angle_attenuation[0], light.angle_attenuation[1], light.angle_attenuation[2]};
        e.lights[l].distance =
            Vec3{light.distance_attenuation[0], light.distance_attenuation[1], light.distance_attenuation[2]};
        present |= 1u << l;
    }
    for (uint32_t k = 0; k < SL_COMBINER_LIGHTING_CHANNELS; ++k) {
        const sl_combiner_lighting& l = c.lighting[k];
        const uint32_t control = uint32_t{l.lit} | uint32_t{l.material_source} << 1 | uint32_t{l.ambient_source} << 2 |
                                 uint32_t{l.diffuse} << 3 | uint32_t{l.attenuation} << 5 | uint32_t{l.lights} << 8;
        e.channels[k] = control & (0xFFu | present << 8);
    }
    const sl_combiner_params* params = d.combiner_params;
    for (uint32_t j = 0; j < 2; ++j) {
        const uint8_t* a = params ? params->ambient[j] : nullptr;
        const uint8_t* m = params ? params->material[j] : nullptr;
        e.ambient[j] = a ? Vec4{float(a[0]), float(a[1]), float(a[2]), float(a[3])} : Vec4{};
        e.material[j] = m ? Vec4{float(m[0]), float(m[1]), float(m[2]), float(m[3])} : Vec4{};
    }
    return true;
}

// Vertices a primitive of this kind has.
uint32_t primitive_vertices(uint32_t primitive) {
    return primitive == SL_PRIMITIVE_LINES ? 2u : primitive == SL_PRIMITIVE_POINTS ? 1u : 3u;
}

// The draw's elements, from its range's first, as the null sink's checks count them.
void draw_range(const sl_draw_desc& d, const Source& s, uint64_t& first, uint64_t& count) {
    first = d.range.first;
    count = d.range.count ? d.range.count : (first < s.elements ? s.elements - first : 0);
}

// The vertex element e names: itself unindexed, else its index.
uint32_t element_vertex(const Source& s, uint64_t e) {
    if (s.index_format == SL_INDEX_NONE)
        return static_cast<uint32_t>(e);
    if (!s.indices)
        return 0;
    if (s.index_format == SL_INDEX_U32) {
        uint32_t v;
        std::memcpy(&v, s.indices + e * 4, sizeof v);
        return v;
    }
    uint16_t v;
    std::memcpy(&v, s.indices + e * 2, sizeof v);
    return v;
}

// The draw by description, normalized so that what is evaluated into the vertices is not compared twice, and what
// changes nothing drawn is not compared at all: SL_MATERIAL_UNLIT and SL_MATERIAL_INDIRECT_STATED, the alpha reference
// of a comparison always or never true, the fog's parameters with fog off and the depth bias without a depth texture.
// The depth offset is in the positions.
void describe(const Frame& f, const Resources& resources, uint32_t i, const DrawEval& e, uint32_t primitive,
              sl_capture_draw& out) {
    const sl_draw_desc& d = *e.d;
    const Material& m = *resources.material(d.material.id, f.serial);
    out.draw = i;
    out.view = f.draws[i].view.id - 1;
    out.label = i < f.labels.size() ? f.labels[i] : 0;
    out.primitive = static_cast<sl_primitive>(primitive);
    out.normals = e.normal.present ? 1u : 0u;
    out.material.blend = m.blend;
    out.material.cull = m.cull;
    out.material.flags = m.flags & ~uint32_t{SL_MATERIAL_UNLIT | SL_MATERIAL_INDIRECT_STATED};
    out.material.alpha_cutoff = m.alpha_cutoff;
    out.material.debug_name = nullptr;
    out.material.combiner = m.has_combiner ? &out.combiner : nullptr;
    out.material.blend_equation = m.blend_equation;
    out.material.depth_compare = m.depth_compare;
    out.material.depth_offset = 0.0f; // in the positions
    if (m.has_combiner) {
        out.combiner = material_combiner(m);
        for (uint32_t j = out.combiner.indirect_count; j < SL_COMBINER_MAX_INDIRECTS; ++j)
            out.combiner.indirects[j] = {};
        out.combiner.texgen_count = 0;
        std::memset(out.combiner.texgens, 0, sizeof out.combiner.texgens);
        out.combiner.channel_count = 0;
        std::memset(out.combiner.lighting, 0, sizeof out.combiner.lighting);
        for (uint32_t j = 0; j < 2; ++j)
            if (out.combiner.alpha_comp[j] == SL_ALPHA_COMPARE_ALWAYS ||
                out.combiner.alpha_comp[j] == SL_ALPHA_COMPARE_NEVER)
                out.combiner.alpha_ref[j] = 0;

        out.params = d.combiner_params ? *d.combiner_params : sl_combiner_params{};
        std::memset(out.params.ambient, 0, sizeof out.params.ambient);
        std::memset(out.params.material, 0, sizeof out.params.material);
        if (out.combiner.fog == SL_FOG_NONE) {
            out.params.fog_a = 0.0f;
            out.params.fog_c = 0.0f;
            out.params.fog_b_magnitude = 0;
            std::memset(out.params.fog_range_k, 0, sizeof out.params.fog_range_k);
            out.params.fog_range_center = 0;
            std::memset(out.params.fog_color, 0, sizeof out.params.fog_color);
            out.params.fog_b_shift = 0;
        }
        if (out.combiner.depth_texture == SL_COMBINER_DEPTH_TEXTURE_OFF)
            out.params.depth_bias = 0;
        // A size of 0 takes the size of the texture the set's first reader samples: 1 for an empty slot.
        const sl_combiner_desc& c = material_combiner(m);
        for (uint32_t set = 0; set < 8; ++set) {
            uint32_t slot = UINT32_MAX;
            for (uint32_t s = 0; s < c.stage_count && slot == UINT32_MAX; ++s)
                if (c.stages[s].texture != SL_COMBINER_NO_TEXTURE && c.stages[s].texcoord == set)
                    slot = c.stages[s].texture;
            for (uint32_t j = 0; j < c.indirect_count && slot == UINT32_MAX; ++j)
                if (c.indirects[j].texcoord == set)
                    slot = c.indirects[j].texture;
            if (slot == UINT32_MAX)
                continue; // nothing reads it
            const Texture* t = slot < d.texture_count && d.textures[slot].texture.id
                                   ? resources.texture(d.textures[slot].texture.id, f.serial)
                                   : nullptr;
            uint16_t (&size)[2] = out.params.texcoord_size[set];
            if (size[0] == 0)
                size[0] = static_cast<uint16_t>(t ? t->width : 1u);
            if (size[1] == 0)
                size[1] = static_cast<uint16_t>(t ? t->height : 1u);
        }
    } else {
        out.color = d.color;
    }
    out.texture_count = d.texture_count;
    for (uint32_t t = 0; t < d.texture_count && t < SL_DRAW_MAX_TEXTURES; ++t) {
        const sl_texture_binding& b = d.textures[t];
        const Texture* texture = b.texture.id ? resources.texture(b.texture.id, f.serial) : nullptr;
        if (!texture)
            continue;
        out.textures[t] = {texture->hash, texture->width, texture->height, texture->mip_count, texture->flags};
        out.samplers[t] = b.sampler;
    }
}

// ---- The capture's block ----------------------------------------------------------------------------------------

// A capture is one block: its size, then the sl_capture, its views, draws and triangles, each aligned.
constexpr size_t block_align = alignof(std::max_align_t);

constexpr size_t align_up(size_t n, size_t a) { return (n + a - 1) / a * a; }

constexpr size_t capture_offset = align_up(sizeof(size_t), alignof(sl_capture));

// ---- Comparing --------------------------------------------------------------------------------------------------

// Whether two values agree within tol; a value that is not a number agrees only with another that is not.
bool near(float a, float b, float tol) {
    if (std::isnan(a) || std::isnan(b))
        return std::isnan(a) && std::isnan(b);
    return a == b || std::fabs(a - b) <= tol;
}

bool same(float a, float b) { return near(a, b, 0.0f); }

bool same_view(const sl_view_desc& a, const sl_view_desc& b) {
    return a.target == b.target && same(a.viewport.x, b.viewport.x) && same(a.viewport.y, b.viewport.y) &&
           same(a.viewport.width, b.viewport.width) && same(a.viewport.height, b.viewport.height) &&
           same(a.viewport.min_depth, b.viewport.min_depth) && same(a.viewport.max_depth, b.viewport.max_depth) &&
           a.scissor.x == b.scissor.x && a.scissor.y == b.scissor.y && a.scissor.width == b.scissor.width &&
           a.scissor.height == b.scissor.height;
}

bool same_material(const sl_capture_draw& a, const sl_capture_draw& b) {
    const sl_material_desc &x = a.material, &y = b.material;
    return raw(x.blend) == raw(y.blend) && raw(x.cull) == raw(y.cull) && x.flags == y.flags &&
           same(x.alpha_cutoff, y.alpha_cutoff) &&
           std::memcmp(&x.blend_equation, &y.blend_equation, sizeof x.blend_equation) == 0 &&
           raw(x.depth_compare) == raw(y.depth_compare) && same(x.depth_offset, y.depth_offset) &&
           (x.combiner == nullptr) == (y.combiner == nullptr) &&
           std::memcmp(&a.combiner, &b.combiner, sizeof a.combiner) == 0;
}

bool same_sampler(const sl_sampler_desc& a, const sl_sampler_desc& b) {
    return raw(a.wrap_u) == raw(b.wrap_u) && raw(a.wrap_v) == raw(b.wrap_v) && raw(a.min_filter) == raw(b.min_filter) &&
           raw(a.mag_filter) == raw(b.mag_filter) && raw(a.mip_filter) == raw(b.mip_filter) &&
           same(a.min_lod, b.min_lod) && same(a.max_lod, b.max_lod) && same(a.lod_bias, b.lod_bias);
}

bool same_position(const sl_capture_vertex& a, const sl_capture_vertex& b, float clip) {
    const float tol = clip * std::max(1.0f, std::fabs(a.clip[3]));
    for (int k = 0; k < 4; ++k)
        if (!near(a.clip[k], b.clip[k], tol))
            return false;
    return true;
}

// Whether a draw's combiner reads color k: a stage below its count whose channel is COLOR0A0 or COLOR1A1, or color
// 0 for the fixed function.
bool reads_color(const sl_capture_draw& d, uint32_t k) {
    if (!d.material.combiner)
        return k == 0;
    for (uint32_t s = 0; s < d.combiner.stage_count && s < SL_COMBINER_MAX_STAGES; ++s)
        if (d.combiner.stages[s].channel == (k ? SL_COLOR1A1 : SL_COLOR0A0))
            return true;
    return false;
}

// Whether a draw's combiner reads set n: a stage below its count that samples a texture at it, or an indirect
// below its count; set 0 for a fixed-function draw that binds slot 0.
bool reads_set(const sl_capture_draw& d, uint32_t n) {
    if (!d.material.combiner)
        return n == 0 && d.textures[0].width != 0;
    for (uint32_t s = 0; s < d.combiner.stage_count && s < SL_COMBINER_MAX_STAGES; ++s)
        if (d.combiner.stages[s].texture != SL_COMBINER_NO_TEXTURE && d.combiner.stages[s].texcoord == n)
            return true;
    for (uint32_t j = 0; j < d.combiner.indirect_count && j < SL_COMBINER_MAX_INDIRECTS; ++j)
        if (d.combiner.indirects[j].texcoord == n)
            return true;
    return false;
}

uint32_t draw_of(const sl_capture* c, uint32_t triangle) {
    return c && triangle < c->triangle_count ? c->triangles[triangle].draw : UINT32_MAX;
}

// The first difference of triangle n, set in diff; SAME when they agree.
sl_capture_field compare_triangle(const sl_capture& a, const sl_capture& b, uint32_t n, const sl_capture_tolerance& t,
                                  sl_capture_difference& diff) {
    const sl_capture_triangle &ta = a.triangles[n], &tb = b.triangles[n];
    const sl_capture_draw &da = a.draws[ta.draw], &db = b.draws[tb.draw];
    if (ta.vertex_count != tb.vertex_count || raw(da.primitive) != raw(db.primitive))
        return SL_CAPTURE_PRIMITIVE;
    if (!(t.ignore & SL_CAPTURE_IGNORE_VIEWS) && !same_view(a.views[da.view], b.views[db.view]))
        return SL_CAPTURE_VIEW;
    if (!(t.ignore & SL_CAPTURE_IGNORE_MATERIAL) && !same_material(da, db))
        return SL_CAPTURE_MATERIAL;
    if (!(t.ignore & SL_CAPTURE_IGNORE_PARAMS) && std::memcmp(&da.params, &db.params, sizeof da.params) != 0)
        return SL_CAPTURE_PARAMS;
    if (!(t.ignore & SL_CAPTURE_IGNORE_COLORS) && !(same(da.color.x, db.color.x) && same(da.color.y, db.color.y) &&
                                                    same(da.color.z, db.color.z) && same(da.color.w, db.color.w)))
        return SL_CAPTURE_DRAW_COLOR;
    if (!(t.ignore & SL_CAPTURE_IGNORE_TEXTURES)) {
        for (uint32_t s = 0; s < SL_DRAW_MAX_TEXTURES; ++s) {
            const sl_capture_texture &x = da.textures[s], &y = db.textures[s];
            if (x.hash != y.hash || x.width != y.width || x.height != y.height || x.levels != y.levels ||
                (x.flags & SL_TEXTURE_COPY_TARGET) != (y.flags & SL_TEXTURE_COPY_TARGET)) {
                diff.index = s;
                return SL_CAPTURE_TEXTURE;
            }
        }
        for (uint32_t s = 0; s < SL_DRAW_MAX_TEXTURES; ++s)
            if (da.textures[s].width != 0 && !same_sampler(da.samplers[s], db.samplers[s])) {
                diff.index = s;
                return SL_CAPTURE_SAMPLER;
            }
    }

    // A triangle agrees in the first rotation, from 0, whose positions all agree; lines and points in order.
    const uint32_t count = std::min<uint32_t>(ta.vertex_count, 3);
    uint32_t rotation = 0;
    if (count == 3) {
        while (rotation < 3) {
            uint32_t i = 0;
            while (i < 3 && same_position(ta.v[i], tb.v[(i + rotation) % 3], t.clip))
                ++i;
            if (i == 3)
                break;
            ++rotation;
        }
        if (rotation == 3) {
            for (uint32_t i = 0; i < 3; ++i)
                if (!same_position(ta.v[i], tb.v[i], t.clip)) {
                    diff.vertex = i;
                    return SL_CAPTURE_POSITION;
                }
        }
    } else {
        for (uint32_t i = 0; i < count; ++i)
            if (!same_position(ta.v[i], tb.v[i], t.clip)) {
                diff.vertex = i;
                return SL_CAPTURE_POSITION;
            }
    }
    for (uint32_t i = 0; i < count; ++i) {
        const sl_capture_vertex &va = ta.v[i], &vb = tb.v[(i + rotation) % count];
        diff.vertex = i;
        if (da.normals && db.normals && !(t.ignore & SL_CAPTURE_IGNORE_NORMALS))
            for (int k = 0; k < 3; ++k)
                if (!near(va.normal[k], vb.normal[k], t.normal))
                    return SL_CAPTURE_NORMAL;
        if (!(t.ignore & SL_CAPTURE_IGNORE_COLORS))
            for (uint32_t c = 0; c < 2; ++c) {
                if (!reads_color(da, c))
                    continue;
                for (int k = 0; k < 4; ++k) {
                    const uint32_t x = va.color[c][k], y = vb.color[c][k];
                    if ((x > y ? x - y : y - x) > t.color) {
                        diff.index = c;
                        return SL_CAPTURE_COLOR;
                    }
                }
            }
        if (!(t.ignore & SL_CAPTURE_IGNORE_TEXCOORDS))
            for (uint32_t set = 0; set < 8; ++set) {
                if (!reads_set(da, set))
                    continue;
                if (!near(va.texcoord[set][0], vb.texcoord[set][0], t.texcoord) ||
                    !near(va.texcoord[set][1], vb.texcoord[set][1], t.texcoord)) {
                    diff.index = set;
                    return SL_CAPTURE_TEXCOORD;
                }
            }
    }
    diff.vertex = 0;
    return SL_CAPTURE_SAME;
}

} // namespace

uint64_t texture_hash(const Texture& texture, const void* data) {
    if (texture.flags & SL_TEXTURE_COPY_TARGET)
        return 0;
    sl_hash_state state;
    sl_hash_reset(&state, 0);
    uint8_t header[12];
    sl_store_le32(header, texture.width);
    sl_store_le32(header + 4, texture.height);
    sl_store_le32(header + 8, texture.mip_count);
    sl_hash_update(&state, header, sizeof header);
    // Each level as RGBA8, converted a piece at a time so hashing allocates nothing.
    constexpr uint32_t piece = 64; // texels
    uint8_t out[piece * 4];
    const auto* in = static_cast<const uint8_t*>(data);
    for (uint32_t level = 0; level < texture.mip_count; ++level) {
        const uint32_t w = texture_level_side(texture.width, level), h = texture_level_side(texture.height, level);
        const uint64_t texels = uint64_t{w} * h;
        switch (texture.format) {
        case SL_TEXTURE_RGBA8: sl_hash_update(&state, in, static_cast<size_t>(texels * 4)); break;
        case SL_TEXTURE_R8:
        case SL_TEXTURE_RG8:
        case SL_TEXTURE_RGB565:
        case SL_TEXTURE_RGBA4444:
        case SL_TEXTURE_RGB5A1:
            for (uint64_t first = 0; first < texels; first += piece) {
                const uint32_t n = static_cast<uint32_t>(std::min<uint64_t>(piece, texels - first));
                if (texture.format == SL_TEXTURE_RGB565) {
                    rgb565_to_rgba8(in + first * 2, n, 1, out);
                } else if (texture.format == SL_TEXTURE_RGBA4444) {
                    rgba4444_to_rgba8(in + first * 2, n, 1, out);
                } else if (texture.format == SL_TEXTURE_RGB5A1) {
                    rgb5a1_to_rgba8(in + first * 2, n, 1, out);
                } else {
                    // R8 as r, r, r, r and RG8 as r, r, r, g.
                    const bool rg = texture.format == SL_TEXTURE_RG8;
                    for (uint32_t k = 0; k < n; ++k) {
                        const uint8_t r = rg ? in[(first + k) * 2] : in[first + k];
                        out[k * 4] = out[k * 4 + 1] = out[k * 4 + 2] = r;
                        out[k * 4 + 3] = rg ? in[(first + k) * 2 + 1] : r;
                    }
                }
                sl_hash_update(&state, out, size_t{n} * 4);
            }
            break;
        case SL_TEXTURE_BC1: {
            // Row by row: each texel row of a row of blocks, block by block.
            const uint32_t blocks_w = (w + 3) / 4, blocks_h = (h + 3) / 4;
            for (uint32_t by = 0; by < blocks_h; ++by) {
                const uint32_t rows = std::min<uint32_t>(4u, h - by * 4);
                for (uint32_t r = 0; r < rows; ++r)
                    for (uint32_t bx = 0; bx < blocks_w; ++bx) {
                        const uint32_t cols = std::min<uint32_t>(4u, w - bx * 4);
                        bc1_to_rgba8(in + (size_t{by} * blocks_w + bx) * 8, cols, rows, out);
                        sl_hash_update(&state, out + size_t{r} * cols * 4, size_t{cols} * 4);
                    }
            }
            break;
        }
        case SL_TEXTURE_BC2:
        case SL_TEXTURE_BC3:
        case SL_TEXTURE_BC7:
            sl_hash_update(&state, in, static_cast<size_t>(texture_level_bytes(texture.format, w, h)));
            break;
        }
        in += texture_level_bytes(texture.format, w, h);
    }
    return sl_hash_digest(&state);
}

sl_capture* build_capture(const Frame& f, const Resources& resources) {
    // Count first, then fill one block.
    uint64_t draws = 0, triangles = 0;
    uint32_t skipped = 0;
    for (uint32_t i = 0; i < f.draw_count; ++i) {
        DrawEval e;
        if (!prepare_draw(f, resources, i, e)) {
            ++skipped;
            continue;
        }
        uint64_t first, count;
        draw_range(e.d[0], e.source, first, count);
        ++draws;
        triangles += count / primitive_vertices(e.source.primitive);
    }
    if (triangles > UINT32_MAX)
        return nullptr;
    const size_t views_offset = align_up(capture_offset + sizeof(sl_capture), alignof(sl_view_desc));
    const size_t draws_offset = align_up(views_offset + sizeof(sl_view_desc) * f.view_count, alignof(sl_capture_draw));
    const size_t triangles_offset =
        align_up(draws_offset + sizeof(sl_capture_draw) * draws, alignof(sl_capture_triangle));
    const size_t total = triangles_offset + sizeof(sl_capture_triangle) * triangles;
    auto* block = static_cast<uint8_t*>(sl_mem_alloc(total, block_align));
    if (!block)
        return nullptr;
    std::memset(block, 0, total);
    std::memcpy(block, &total, sizeof total);
    auto* capture = reinterpret_cast<sl_capture*>(block + capture_offset);
    auto* views = reinterpret_cast<sl_view_desc*>(block + views_offset);
    auto* out_draws = reinterpret_cast<sl_capture_draw*>(block + draws_offset);
    auto* out_triangles = reinterpret_cast<sl_capture_triangle*>(block + triangles_offset);
    if (f.view_count)
        std::memcpy(views, f.views.data(), sizeof(sl_view_desc) * f.view_count);
    capture->serial = f.serial;
    capture->views = views;
    capture->view_count = f.view_count;
    capture->draws = out_draws;
    capture->draw_count = static_cast<uint32_t>(draws);
    capture->triangles = out_triangles;
    capture->triangle_count = static_cast<uint32_t>(triangles);
    capture->skipped = skipped;
    capture->copies = f.copy_count;

    uint32_t draw = 0, triangle = 0;
    for (uint32_t i = 0; i < f.draw_count; ++i) {
        DrawEval e;
        if (!prepare_draw(f, resources, i, e))
            continue;
        const uint32_t per = primitive_vertices(e.source.primitive);
        describe(f, resources, i, e, e.source.primitive, out_draws[draw]);
        uint64_t first, count;
        draw_range(*e.d, e.source, first, count);
        for (uint64_t p = 0; p < count / per; ++p) {
            sl_capture_triangle& t = out_triangles[triangle++];
            t.draw = draw;
            t.vertex_count = per;
            for (uint32_t k = 0; k < per; ++k)
                t.v[k] = evaluate(e, element_vertex(e.source, first + p * per + k));
        }
        ++draw;
    }
    return capture;
}

void free_capture(sl_capture* capture) {
    if (!capture)
        return;
    uint8_t* block = reinterpret_cast<uint8_t*>(capture) - capture_offset;
    size_t total;
    std::memcpy(&total, block, sizeof total);
    sl_mem_free(block, total, block_align);
}

int compare_captures(const sl_capture* a, const sl_capture* b, const sl_capture_tolerance* tolerance,
                     sl_capture_difference* difference) {
    const sl_capture_tolerance t =
        tolerance ? *tolerance : sl_capture_tolerance{1.0f / 1024.0f, 1.0f / 256.0f, 1u, 1.0f / 4096.0f, 0u};
    sl_capture_difference diff{};
    sl_capture_field field = SL_CAPTURE_SAME;
    if (!a || !b) {
        if (a || b) {
            field = SL_CAPTURE_COUNTS_DIFFER;
            diff.draw[0] = draw_of(a, 0);
            diff.draw[1] = draw_of(b, 0);
        }
    } else {
        const uint32_t n = std::min(a->triangle_count, b->triangle_count);
        for (uint32_t i = 0; i < n && field == SL_CAPTURE_SAME; ++i) {
            diff = {};
            diff.triangle = i;
            diff.draw[0] = a->triangles[i].draw;
            diff.draw[1] = b->triangles[i].draw;
            field = compare_triangle(*a, *b, i, t, diff);
        }
        if (field == SL_CAPTURE_SAME && a->triangle_count != b->triangle_count) {
            field = SL_CAPTURE_COUNTS_DIFFER;
            diff = {};
            diff.triangle = n;
            diff.draw[0] = draw_of(a, n);
            diff.draw[1] = draw_of(b, n);
        }
    }
    if (difference) {
        if (field == SL_CAPTURE_SAME)
            *difference = sl_capture_difference{};
        else {
            diff.field = field;
            *difference = diff;
        }
    }
    return field == SL_CAPTURE_SAME ? 1 : 0;
}

} // namespace sonar::render
