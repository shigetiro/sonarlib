// emu64's recorder (record.hpp): the views, rectangles and lights as emu64.c's dl_G_MTX, GXSetViewport and
// GXSetScissor calls, fill_rectangle, draw_rectangle and dirty_check give them to GX.
#include "record.hpp"

#include "material.hpp"
#include "texture.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using namespace sonar;
using namespace sonar::emu64;

constexpr uint8_t G_TEXRECT = 0xE4;
constexpr uint32_t G_CYC_COPY = 2u << 20, G_TF_BILERP = 0x2000;
constexpr uint8_t G_TA_DOLPHIN = 1, GX_PERSPECTIVE = 0;
constexpr uint32_t max_lights = 7; // the count, as the materials clamp it

// a · b, as PSMTXConcat.
sl_mat34 concat(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
            if (j == 3)
                r.m[i][j] += a.m[i][3];
        }
    }
    return r;
}

// m's 3x3 with column 3 zero.
sl_mat34 linear(const sl_mat34& m) {
    sl_mat34 r = m;
    for (auto& row : r.m)
        row[3] = 0.0f;
    return r;
}

// Whether every element of m is finite.
bool finite(const sl_mat34& m) {
    for (const auto& row : m.m)
        for (const float v : row)
            if (!std::isfinite(v))
                return false;
    return true;
}

// m · (v, w): a point for w 1, a direction for w 0.
void apply(const sl_mat34& m, const float v[3], float w, float out[3]) {
    for (int i = 0; i < 3; ++i)
        out[i] = m.m[i][0] * v[0] + m.m[i][1] * v[1] + m.m[i][2] * v[2] + m.m[i][3] * w;
}

// m's inverse, an affine matrix's; false when its 3x3's determinant is 0 or anything is not finite.
bool invert(const sl_mat34& m, sl_mat34& out) {
    const auto& a = m.m;
    const float c00 = a[1][1] * a[2][2] - a[1][2] * a[2][1];
    const float c01 = a[1][2] * a[2][0] - a[1][0] * a[2][2];
    const float c02 = a[1][0] * a[2][1] - a[1][1] * a[2][0];
    const float det = a[0][0] * c00 + a[0][1] * c01 + a[0][2] * c02;
    if (det == 0.0f || !std::isfinite(det))
        return false;
    sl_mat34 r;
    r.m[0][0] = c00 / det;
    r.m[0][1] = (a[0][2] * a[2][1] - a[0][1] * a[2][2]) / det;
    r.m[0][2] = (a[0][1] * a[1][2] - a[0][2] * a[1][1]) / det;
    r.m[1][0] = c01 / det;
    r.m[1][1] = (a[0][0] * a[2][2] - a[0][2] * a[2][0]) / det;
    r.m[1][2] = (a[0][2] * a[1][0] - a[0][0] * a[1][2]) / det;
    r.m[2][0] = c02 / det;
    r.m[2][1] = (a[0][1] * a[2][0] - a[0][0] * a[2][1]) / det;
    r.m[2][2] = (a[0][0] * a[1][1] - a[0][1] * a[1][0]) / det;
    for (int i = 0; i < 3; ++i)
        r.m[i][3] = -(r.m[i][0] * a[0][3] + r.m[i][1] * a[1][3] + r.m[i][2] * a[2][3]);
    for (const auto& row : r.m)
        for (const float v : row)
            if (!std::isfinite(v))
                return false;
    out = r;
    return true;
}

// emu64_init's ortho_mtx: C_MTXOrtho(t 1, b -1, l -1, r 1, n -1, f 1).
void ortho(float (&m)[4][4]) {
    const float t = 1.0f, b = -1.0f, l = -1.0f, r = 1.0f, n = -1.0f, f = 1.0f;
    std::memset(m, 0, sizeof m);
    float tmp = 1 / (r - l);
    m[0][0] = 2 * tmp;
    m[0][3] = (tmp * -(r + l));
    tmp = 1 / (t - b);
    m[1][1] = 2 * tmp;
    m[1][3] = (tmp * -(t + b));
    tmp = 1 / (f - n);
    m[2][2] = (-1 * tmp);
    m[2][3] = (-f * tmp);
    m[3][3] = 1;
}

// What GXSetProjection keeps of p by its type, with GX's depth, -w to 0, moved to core's 0 to w by adding row 3 to
// row 2, as sl_gxf_projection does.
sl_mat44 projection(const float (&p)[4][4], uint8_t type) {
    sl_mat44 m{};
    m.m[0][0] = p[0][0];
    m.m[1][1] = p[1][1];
    if (type == GX_PERSPECTIVE) {
        m.m[0][2] = p[0][2];
        m.m[1][2] = p[1][2];
        m.m[3][2] = -1.0f;
    } else {
        m.m[0][3] = p[0][3];
        m.m[1][3] = p[1][3];
        m.m[3][3] = 1.0f;
    }
    m.m[2][2] = p[2][2];
    m.m[2][3] = p[2][3];
    for (int col = 0; col < 4; ++col)
        m.m[2][col] += m.m[3][col];
    return m;
}

template <class T>
bool same(const T& a, const T& b) {
    return std::memcmp(&a, &b, sizeof a) == 0;
}

void bits(const sl_mat34& m, uint32_t* out) { std::memcpy(out, m.m, sizeof m.m); }

// A rectangle's vertex: POSITION FLOAT3, then TEXCOORD FLOAT2 for G_TEXRECT.
struct RectVertex {
    float position[3];
    float texcoord[2];
};

} // namespace

namespace sonar::emu64 {

bool operator==(const JointKey& a, const JointKey& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

Recorder::Recorder(sl_frame* frame, sl_emu64_textures* textures) : frame_(frame), textures_(textures) {
    (void)scopes_.emplace_back(); // the frame's; without it, every event is dropped
}

void Recorder::set_clear(const sl_vec4& color, float depth) {
    clear_pending_ = true;
    clear_color_ = color;
    clear_depth_ = depth;
}

// SL_ID(owner, k) with k the scope's count, or 0 outside every owner.
uint64_t Recorder::next_id(uint32_t& count) {
    const uint32_t k = count++;
    return depth_ == 0 ? 0 : SL_ID(scopes_[depth_].owner, k);
}

void Recorder::refresh_space(const Replay& replay) {
    const sl_mat34& v = replay.position_mtx();
    if (space_set_ && same(v, space_.from))
        return;
    space_set_ = true;
    space_.from = v;
    space_.v = v;
    if (!invert(v, space_.inverse)) { // counted, and the identity everywhere
        ++counts_.singular_views;
        space_.v = space_.inverse = sl_mat34_identity();
    }
    space_.inverse3 = linear(space_.inverse);
}

bool Recorder::append_view(const sl_mat34& camera, const float (&p)[4][4], uint8_t type, const Viewport& viewport,
                           const Scissor& scissor) {
    view_ = sl_view{};
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.view = camera;
    d.camera.projection = projection(p, type);
    d.viewport =
        sl_viewport{viewport.left, viewport.top, viewport.width, viewport.height, viewport.nearz, viewport.farz};
    // A viewport of negative width or height turned upright, with the projection's row 0 or 1 negated.
    if (d.viewport.width < 0.0f) {
        d.viewport.x += d.viewport.width;
        d.viewport.width = -d.viewport.width;
        for (float& v : d.camera.projection.m[0])
            v = -v;
    }
    if (d.viewport.height < 0.0f) {
        d.viewport.y += d.viewport.height;
        d.viewport.height = -d.viewport.height;
        for (float& v : d.camera.projection.m[1])
            v = -v;
    }
    d.scissor =
        sl_rect{static_cast<int32_t>(scissor.left), static_cast<int32_t>(scissor.top), scissor.width, scissor.height};
    // No area takes no draws, as core would read a width of 0 as the whole target.
    if (!(d.viewport.width > 0.0f) || !(d.viewport.height > 0.0f) || scissor.width == 0 || scissor.height == 0)
        return false;
    // The task's first view clears to the copy clear; a view that fails leaves it to the next.
    if (clear_pending_) {
        d.flags |= SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        d.clear_color = clear_color_;
        d.clear_depth = clear_depth_;
    }
    view_ = sl_frame_view(frame_, &d);
    if (view_.id == 0) {
        ++counts_.views_over;
        return false;
    }
    clear_pending_ = false;
    return true;
}

// The view of V and emu64's projection, appended before the first draw after a change or an NDC view.
bool Recorder::world_view(const Replay& replay) {
    ViewKey key;
    std::memset(&key, 0, sizeof key);
    const sl_emu64_projection p = replay.projection();
    std::memcpy(key.projection.mtx, p.mtx, sizeof p.mtx);
    key.projection.type = p.type;
    key.v = replay.position_mtx();
    key.viewport = replay.viewport();
    key.scissor = replay.scissor();
    if (kind_ == Kind::world && !dirty_ && same(key, key_))
        return view_.id != 0;
    kind_ = Kind::world;
    dirty_ = false;
    std::memcpy(&key_, &key, sizeof key); // padding included, for same()
    return append_view(space_.v, key.projection.mtx, key.projection.type, key.viewport, key.scissor);
}

// The rectangles' view: the identity camera, ortho_mtx and the current viewport and scissor, appended before the
// first rectangle after a change or a 3D draw.
bool Recorder::ndc_view(const Replay& replay) {
    ViewKey key;
    std::memset(&key, 0, sizeof key);
    key.viewport = replay.viewport();
    key.scissor = replay.scissor();
    if (kind_ == Kind::ndc && !dirty_ && same(key, key_))
        return view_.id != 0;
    kind_ = Kind::ndc;
    dirty_ = false;
    std::memcpy(&key_, &key, sizeof key);
    float m[4][4];
    ortho(m);
    return append_view(sl_mat34_identity(), m, 1, key.viewport, key.scissor);
}

// The current lights, recorded anew when the count, a slot in use, V or the stretch between owner markers differs
// from the set last recorded; false when one was refused.
bool Recorder::record_lights(const Replay& replay) {
    const uint32_t count = replay.light_count() > max_lights ? max_lights : replay.light_count();
    if (count == 0)
        return true;
    const Light* slots = replay.lights();
    if (lights_set_ && count == light_count_ && serial_ == light_serial_ && same(space_.from, light_v_) &&
        std::memcmp(slots, light_from_, count * sizeof(Light)) == 0)
        return lights_ok_;
    lights_set_ = true;
    light_count_ = count;
    std::memcpy(light_from_, slots, count * sizeof(Light));
    light_v_ = space_.from;
    light_serial_ = serial_;
    lights_ok_ = true;
    for (uint32_t i = 0; i < count; ++i) {
        // dirty_check's light object: D 0, angle (1, 2, 3) and distance (4, 5, 6), or with kc, D (1, 0, 0), angle 0
        // and distance (kc, k1, kq).
        const Light& l = slots[i];
        const bool kc = l.kc != 0.0f;
        const float dir[3] = {kc ? 1.0f : 0.0f, 0.0f, 0.0f};
        sl_light_desc d{};
        std::memcpy(d.color, l.color, sizeof d.color);
        for (int j = 0; j < 3; ++j)
            d.angle_attenuation[j] = kc ? 0.0f : static_cast<float>(j + 1);
        d.distance_attenuation[0] = kc ? l.kc : 4.0f;
        d.distance_attenuation[1] = kc ? l.k1 : 5.0f;
        d.distance_attenuation[2] = kc ? l.kq : 6.0f;
        // Translation V⁻¹ · L, column 2 V3⁻¹ · D, columns 0 and 1 zero.
        sl_mat34 x{};
        float at[3], axis[3];
        apply(space_.inverse, l.position, 1.0f, at);
        apply(space_.inverse3, dir, 0.0f, axis);
        for (int r = 0; r < 3; ++r) {
            x.m[r][2] = axis[r];
            x.m[r][3] = at[r];
        }
        lights_[i] = sl_light{};
        d.xform = sl_xform_set(frame_, next_id(scope().transforms), &x, SL_XF_LERP);
        if (d.xform.id != 0)
            lights_[i] = sl_frame_light(frame_, &d);
        if (lights_[i].id == 0) {
            ++counts_.refused;
            lights_ok_ = false;
        }
    }
    return lights_ok_;
}

// Entry n for each bit n of texture_matrices: texture_mtx[n], times V3 where bit n of normal_matrices is set. id
// SL_ID(id, base + n), or none for id 0. False when one was refused.
bool Recorder::texture_xforms(const sl_emu64_draw_material& m, uint64_t id, uint32_t base, sl_xform* out,
                              uint32_t& count) {
    count = 0;
    const sl_mat34 v3 = linear(space_.v);
    for (uint32_t n = 0; n < 2; ++n) {
        out[n] = sl_xform{};
        if ((m.texture_matrices >> n & 1) == 0)
            continue;
        const sl_mat34 x = (m.normal_matrices >> n & 1) != 0 ? concat(m.texture_mtx[n], v3) : m.texture_mtx[n];
        out[n] = sl_xform_set(frame_, id != 0 ? SL_ID(id, base + n) : 0, &x, SL_XF_LERP);
        if (out[n].id == 0) {
            ++counts_.refused;
            return false;
        }
        count = n + 1;
    }
    return true;
}

// Binding n of tile n for each bit n of textures, and the zero binding for the slots between.
void Recorder::bindings(const sl_emu64_draw_material& m, sl_texture_binding* out, uint32_t& count) {
    count = 0;
    for (uint32_t n = 0; n < 8; ++n) {
        out[n] = sl_texture_binding{};
        if ((m.textures >> n & 1) == 0)
            continue;
        sl_emu64_bind_tile(textures_, n, &out[n]);
        count = n + 1;
    }
}

// A frame mesh drawn with no transform in the current view, with the material's bindings and texture matrices, and
// the current lights when lit.
bool Recorder::frame_draw(const sl_mesh_desc& desc, uint64_t id, const sl_emu64_draw_material& m, bool lit) {
    sl_xform xforms[2];
    uint32_t xform_count = 0;
    if (!texture_xforms(m, id, 0, xforms, xform_count))
        return false;
    const sl_mesh mesh = sl_frame_mesh(frame_, id, &desc);
    if (mesh.id == 0) {
        ++counts_.refused;
        return false;
    }
    sl_texture_binding textures[8];
    uint32_t texture_count = 0;
    bindings(m, textures, texture_count);
    sl_draw_desc d{};
    d.mesh = mesh;
    d.material = m.material;
    d.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
    d.cls = SL_DRAW_CLASS_UNKNOWN;
    d.textures = texture_count != 0 ? textures : nullptr;
    d.texture_count = texture_count;
    d.combiner_params = &m.params;
    d.texture_xforms = xform_count != 0 ? xforms : nullptr;
    d.texture_xform_count = xform_count;
    d.light_count = lit ? light_count_ : 0;
    d.lights = d.light_count != 0 ? lights_ : nullptr;
    if (sl_frame_draw(frame_, view_, &d) != SL_OK) {
        ++counts_.refused;
        return false;
    }
    return true;
}

void Recorder::instance(const Replay& replay, const Instance& in) {
    if (scopes_.empty())
        return;
    const uint64_t id = next_id(scope().instances);
    refresh_space(replay);
    if (!world_view(replay))
        return;
    const sl_model model = in.program->models[in.model].model;
    if (model.id == 0) {
        ++counts_.refused;
        return;
    }
    if (!joints_.resize(in.joint_count) || !sections_.resize(in.section_count) ||
        !bindings_.resize(size_t{in.section_count} * 8) || !texture_xforms_.resize(size_t{in.section_count} * 2))
        return;

    // Each joint's transform, recorded at its key's first appearance in the scope and reused after.
    bool dropped = false;
    for (uint32_t j = 0; j < in.joint_count; ++j) {
        const JointMatrices& c = in.joints[j];
        JointKey key;
        key.address = c.address;
        bits(c.position, key.bits);
        bits(c.normal, key.bits + 12);
        bits(space_.from, key.bits + 24);
        Scope& s = scope();
        if (const sl_xform* found = s.joints.find(key)) {
            joints_[j] = *found;
        } else {
            const sl_mat34 world = concat(space_.inverse, c.position);
            const sl_mat34 normal = concat(space_.inverse3, c.normal);
            const sl_xform x = sl_xform_set(frame_, next_id(s.transforms), &world, 0);
            // A singular joint (scaled to 0, say) normalizes to a normal matrix that is not finite: none is set, so
            // the transform's own matrix stands in, and it is no refusal.
            if (x.id == 0)
                ++counts_.refused;
            else if (finite(normal) && sl_xform_set_normal(frame_, x, &normal) != SL_OK)
                ++counts_.refused;
            (void)s.joints.try_emplace(key, x);
            joints_[j] = x;
        }
        dropped = dropped || joints_[j].id == 0;
    }
    if (dropped)
        return;

    for (uint32_t i = 0; i < in.section_count; ++i) {
        const sl_emu64_draw_material& m = in.sections[i];
        sl_instance_section& out = sections_[i];
        out = sl_instance_section{};
        if (m.material.id == 0)
            ++counts_.refused;
        bool skip = m.material.id == 0 || m.cull_all != 0 || !record_lights(replay);
        sl_xform* xforms = texture_xforms_.data() + size_t{i} * 2;
        uint32_t xform_count = 0;
        skip = skip || !texture_xforms(m, id, i * 16, xforms, xform_count);
        if (skip) {
            out.flags = SL_SECTION_SKIP;
            continue;
        }
        sl_texture_binding* textures = bindings_.data() + size_t{i} * 8;
        uint32_t texture_count = 0;
        bindings(m, textures, texture_count);
        out.material = m.material;
        out.combiner_params = &m.params;
        out.textures = texture_count != 0 ? textures : nullptr;
        out.texture_count = texture_count;
        out.texture_xforms = xform_count != 0 ? xforms : nullptr;
        out.texture_xform_count = xform_count;
        out.light_count = replay.light_count() != 0 ? light_count_ : 0;
        out.lights = out.light_count != 0 ? lights_ : nullptr;
    }

    sl_instance_desc d{};
    d.model = model;
    d.joints = joints_.data();
    d.joint_count = in.joint_count;
    d.sections = sections_.data();
    d.id = id;
    if (sl_frame_instance(frame_, view_, &d) != SL_OK)
        ++counts_.refused;
    else
        ++counts_.instances;
}

void Recorder::cpu_draw(const Replay& replay, const CpuDraw& draw) {
    if (scopes_.empty())
        return;
    const uint64_t id = next_id(scope().meshes);
    const sl_emu64_draw_material& m = *draw.material;
    if (m.material.id == 0) {
        ++counts_.refused;
        return;
    }
    if (m.cull_all != 0 || draw.count == 0)
        return;
    refresh_space(replay);
    if (!world_view(replay) || !record_lights(replay))
        return;
    // Positions V⁻¹ times the CPU vertices', normals V3⁻¹ times theirs.
    if (!vertices_.resize(size_t{draw.count} * sizeof(CpuVertex)))
        return;
    auto* out = reinterpret_cast<CpuVertex*>(vertices_.data());
    for (uint32_t i = 0; i < draw.count; ++i) {
        out[i] = draw.vertices[i];
        apply(space_.inverse, draw.vertices[i].position, 1.0f, out[i].position);
        apply(space_.inverse3, draw.vertices[i].normal, 0.0f, out[i].normal);
    }
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(CpuVertex, position)},
        {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(CpuVertex, normal)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(CpuVertex, color)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(CpuVertex, texcoord)},
    };
    sl_mesh_desc desc{};
    desc.vertex_count = draw.count;
    desc.vertex_stride = sizeof(CpuVertex);
    desc.attributes = attributes;
    desc.attribute_count = sizeof attributes / sizeof attributes[0];
    desc.primitive = SL_PRIMITIVE_TRIANGLES;
    desc.vertices = out;
    desc.debug_name = "emu64 CPU draw";
    frame_draw(desc, id, m, replay.light_count() != 0);
}

void Recorder::rect(const Replay& replay, const Rect& rect) {
    if (scopes_.empty())
        return;
    const uint64_t id = next_id(scope().meshes);
    const sl_emu64_gfx* c = rect.commands;
    const bool textured = (c[0].w0 >> 24) == G_TEXRECT;
    const uint32_t tile = static_cast<uint32_t>(c[0].w1 >> 24) & 7;
    TileState ts{};
    if (textured) {
        ts = tile_state(*textures_, tile);
        if (ts.width == 0 || ts.height == 0) { // draw_rectangle would divide by 0
            ++counts_.empty_tiles;
            return;
        }
    }
    const sl_emu64_draw_material& m = *rect.material;
    if (m.material.id == 0) {
        ++counts_.refused;
        return;
    }
    if (!ndc_view(replay))
        return;

    const TextureState state = texture_state(replay.materials());
    const bool copy = (state.othermode_high & G_CYC_COPY) != 0;
    float x0, y0, x1, y1, s0 = 0.0f, t0 = 0.0f, s1 = 0.0f, t1 = 0.0f;
    if (textured) {
        // draw_rectangle: Gtexrect2's yl and xl in w0 bits 0-11 and 12-23, yh, xh and the tile in w1's 0-11, 12-23
        // and 24-26, then t and s in the second command's w1 bits 0-15 and 16-31, dtdy and dsdx in the third's.
        float xh = static_cast<float>(c[0].w1 >> 12 & 0xFFF) / 4.0f;
        float yh = static_cast<float>(c[0].w1 & 0xFFF) / 4.0f;
        float xl = static_cast<float>(c[0].w0 >> 12 & 0xFFF) / 4.0f;
        float yl = static_cast<float>(c[0].w0 & 0xFFF) / 4.0f;
        const float s = static_cast<float>(c[1].w1 >> 16 & 0xFFFF) / 32.0f;
        const float t = static_cast<float>(c[1].w1 & 0xFFFF) / 32.0f;
        const float dsdx = static_cast<float>(c[2].w1 >> 16 & 0xFFFF) / 1024.0f;
        const float dtdy = static_cast<float>(c[2].w1 & 0xFFFF) / 1024.0f;
        if (copy) {
            xl += 1.0f;
            yl += 1.0f;
        }
        const float s_end = s + dsdx * (xl - xh);
        const float t_end = t + dtdy * (yl - yh);
        const float center =
            state.adjust == G_TA_DOLPHIN || (state.othermode_high & G_TF_BILERP) == 0 || copy ? 0.0f : 0.5f;
        const auto width = static_cast<float>(static_cast<int>(ts.width));
        const auto height = static_cast<float>(static_cast<int>(ts.height));
        s0 = (center + (s - ts.sl / 16.0f)) / width;
        t0 = (center + (t - ts.tl / 16.0f)) / height;
        s1 = (center + (s_end - ts.sl / 16.0f)) / width;
        t1 = (center + (t_end - ts.tl / 16.0f)) / height;
        x0 = xh;
        y0 = yh;
        x1 = xl;
        y1 = yl;
    } else {
        // dl_G_FILLRECT's fill_rectangle(x1, y1, x0, y0): Gfillrect2's x1 and y1 in w1 bits 14-23 and 2-11, its x0
        // and y0 in w0's.
        x0 = static_cast<float>(c[0].w1 >> 14 & 0x3FF);
        y0 = static_cast<float>(c[0].w1 >> 2 & 0x3FF);
        x1 = static_cast<float>(c[0].w0 >> 14 & 0x3FF);
        y1 = static_cast<float>(c[0].w0 >> 2 & 0x3FF);
        if (copy) {
            x1 += 1.0f;
            y1 += 1.0f;
        }
    }
    x0 = x0 * (1.0f / 320.0f) - 1.0f;
    y0 = y0 * -(1.0f / 240.0f) - -1.0f;
    x1 = x1 * (1.0f / 320.0f) - 1.0f;
    y1 = y1 * -(1.0f / 240.0f) - -1.0f;

    // GX's quad (x0, y0), (x1, y0), (x1, y1), (x0, y1) as (v0, v1, v2) and (v0, v2, v3).
    const RectVertex corners[4] = {
        {{x0, y0, 0.0f}, {s0, t0}}, {{x1, y0, 0.0f}, {s1, t0}}, {{x1, y1, 0.0f}, {s1, t1}}, {{x0, y1, 0.0f}, {s0, t1}}};
    const RectVertex vertices[6] = {corners[0], corners[1], corners[2], corners[0], corners[2], corners[3]};
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(RectVertex, position)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(RectVertex, texcoord)},
    };
    sl_mesh_desc desc{};
    desc.vertex_count = 6;
    desc.vertex_stride = textured ? sizeof(RectVertex) : sizeof(float[3]);
    desc.attributes = attributes;
    desc.attribute_count = textured ? 2 : 1;
    desc.primitive = SL_PRIMITIVE_TRIANGLES;
    float positions[6][3];
    if (textured) {
        desc.vertices = vertices;
    } else {
        for (int i = 0; i < 6; ++i)
            std::memcpy(positions[i], vertices[i].position, sizeof positions[i]);
        desc.vertices = positions;
    }
    desc.debug_name = textured ? "emu64 texture rectangle" : "emu64 fill rectangle";
    frame_draw(desc, id, m, false);
}

void Recorder::view(const Replay&) { dirty_ = true; }

void Recorder::owner(const Replay&, uint64_t owner) {
    if (scopes_.empty())
        return;
    if (owner == 0) {
        if (lost_ != 0) { // an open whose scope did not fit
            --lost_;
            return;
        }
        if (depth_ == 0) {
            ++counts_.stray_closes;
            return;
        }
        sl_owner_end(frame_);
        --depth_;
        ++serial_;
        return;
    }
    if (depth_ + 1 >= scopes_.size() && !scopes_.emplace_back()) {
        ++lost_;
        return;
    }
    Scope& s = scopes_[++depth_];
    s.owner = owner;
    s.instances = s.transforms = s.meshes = 0;
    s.joints.clear();
    ++serial_;
    sl_owner_begin(frame_, owner);
}

void Recorder::finish() {
    for (; depth_ > 0; --depth_) {
        sl_owner_end(frame_);
        ++counts_.open_owners;
    }
}

} // namespace sonar::emu64
