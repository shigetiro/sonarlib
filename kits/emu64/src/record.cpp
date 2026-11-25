// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's recorder (record.hpp): the views, rectangles and lights as emu64.c's dl_G_MTX, GXSetViewport and
// GXSetScissor calls, fill_rectangle, draw_rectangle and dirty_check give them to GX.
#include "record.hpp"

#include "material.hpp"
#include "texture.hpp"

#include <sonar/kit/emu64/emu64.h>
#include <sonar/fmt/gx/copy.h>
#include <sonar/fmt/gx/display_list.h>
#include <sonar/fmt/gx/material.h>
#include <sonar/dev/render_capture.h>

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
constexpr uint32_t max_lights = 7;    // the count, as the materials clamp it
constexpr uint32_t frame_width = 640; // the frame emu64 draws: the main target's logical width
constexpr uint32_t frame_height = 480;

// An anchor's column and its rows (render.h), and the anchor of a mark: the marker's word without the kit's bit.
constexpr uint32_t anchor_column = 0xFu, anchor_rows = SL_ANCHOR_TOP | SL_ANCHOR_BOTTOM;
constexpr sl_anchor mark_anchor(uint32_t mark) {
    return static_cast<sl_anchor>(mark & ~uint32_t{SL_EMU64_ANCHOR_FRAME});
}

// The ordinals of an owner's or part's transforms: joints and lights below 2^23, then its instances' texture
// matrices, 2 a section, to 2^23 + 2^22, then its frame meshes', 2 each, to 2^24. Its instances and its frame meshes
// take ordinals below 2^24 each. A part marker's w1 below 2^24 opens a part.
constexpr uint64_t joint_end = 1u << 23, instance_end = joint_end + (1u << 22), mesh_end = 1u << 24;
constexpr uint64_t count_end = 1u << 24;
// The owner of the kit's views' ids (Recorder::add_view), "emu64vw" in its bytes.
constexpr uint64_t view_owner = 0x656d7536347677ull;
constexpr uint32_t part_end = 1u << 24;

// The BP registers a GX list the kit takes may write: those a copy reads and no draw after it does. The copy
// filter's sample pattern (0x01 to 0x04), the source (0x49, 0x4A), the destination and its stride (0x4B, 0x4D), the
// copy (0x52) and its vertical filter (0x53, 0x54). Any other would set GX's state for the draws after the list.
bool copy_register(uint32_t reg) {
    return (reg >= 0x01 && reg <= 0x04) || reg == 0x49 || reg == 0x4A || reg == 0x4B || reg == 0x4D ||
           (reg >= 0x52 && reg <= 0x54);
}

// A list's decode: its own register state, and the copies it holds so far.
struct ListDecode {
    sl_gx_register_state state;
    const void* (*memory)(void* user, uint32_t address, size_t size);
    void* user;
    sonar::Vector<Recorder::ListCopy>* copies;
};

// A BP write: a copy register's, and at BP 0x52 a copy to a texture in reach that does not clear, or nonzero.
int list_bp(void* user, uint32_t value) {
    ListDecode& d = *static_cast<ListDecode*>(user);
    const uint32_t reg = value >> 24;
    if (!copy_register(reg))
        return 1;
    sl_gx_register_bp_write(&d.state, value);
    if (reg != 0x52)
        return 0;
    sl_gx_copy copy{};
    if (((value >> 11) & 1u) != 0 ||
        sl_gx_copy_decode(&d.state, frame_width, frame_height, &copy) != SL_GX_COPY_TEXTURE)
        return 1;
    const void* texels = d.memory(d.user, copy.address, copy.bytes);
    return texels && d.copies->push_back({copy, texels}) ? 0 : 1;
}

// Draws, CP and XF writes: nonzero, refusing the list.
int list_draw(void*, const sl_gx_draw*) { return 1; }
int list_cp(void*, uint32_t, uint32_t) { return 1; }
int list_xf(void*, uint32_t, const void*, uint32_t) { return 1; }
int list_xf_indexed(void*, uint32_t, uint32_t, uint32_t, const void*, uint32_t) { return 1; }

// A draw's label: the host address of the command that drew it (sl_frame_label).
uint64_t label(const sl_emu64_gfx* gfx) { return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(gfx)); }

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

uint32_t take(uint32_t& count, uint64_t end) {
    const uint32_t k = count;
    if (k < end)
        ++count;
    return k;
}

bool ordinal_id(bool owned, uint64_t owner, uint64_t ordinal, uint64_t end, uint64_t& id, uint32_t& refused) {
    id = 0;
    if (!owned)
        return true;
    if (ordinal >= end) {
        ++refused;
        return false;
    }
    id = SL_ID(owner, ordinal);
    return true;
}

bool operator==(const JointKey& a, const JointKey& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

Recorder::Recorder(sl_frame* frame, sl_emu64_textures* textures) : frame_(frame), textures_(textures) {
    (void)scopes_.emplace_back(); // the frame's; without it, every event is dropped
}

void Recorder::set_widening(float widening) { widening_ = widening > 1.0f ? widening : 1.0f; }

void Recorder::set_memory(const void* (*memory)(void* user, uint32_t address, size_t size), void* user) {
    memory_ = memory;
    memory_user_ = user;
}

void Recorder::set_clear(const sl_vec4& color, float depth) {
    clear_pending_ = true;
    clear_color_ = color;
    clear_depth_ = depth;
}

// The id of s's ordinal below end, inside an owner when any scope is open (ordinal_id).
bool Recorder::id_of(const Scope& s, uint64_t ordinal, uint64_t end, uint64_t& id) {
    return ordinal_id(depth_ != 0, s.owner, ordinal, end, id, counts_.refused);
}

// The innermost scope that is not a part: the frame's outside every owner. A part opens only inside an owner.
Recorder::Scope& Recorder::owner_scope() {
    uint32_t d = depth_;
    while (scopes_[d].part)
        --d;
    return scopes_[d];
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

// The view of a camera, a projection of emu64's, a viewport and a scissor, with its shape's anchor. False for one of
// no area, which takes no draws.
bool Recorder::describe(const sl_mat34& camera, const float (&p)[4][4], uint8_t type, const Viewport& viewport,
                        const Scissor& scissor, sl_view_desc& d) {
    d = sl_view_desc{};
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
    // On a wider display a perspective view of the whole frame shows more of its scene, and every other view is
    // laid out against the frame.
    d.anchor = sl_view_default_anchor(&d, frame_width);
    return true;
}

// Adds the view, under a mark. The scene's, which its shape stretches, is no mark's. Every other is the game's 2D:
// it takes the mark's anchor, and SL_VIEW_2D unless the mark keeps it out with SL_EMU64_ANCHOR_FRAME.
bool Recorder::append_view(const sl_mat34& camera, const float (&p)[4][4], uint8_t type, const Viewport& viewport,
                           const Scissor& scissor, uint32_t mark) {
    view_ = sl_view{};
    view_mark_ = mark;
    view_scene_ = false;
    sl_view_desc d{};
    if (!describe(camera, p, type, viewport, scissor, d))
        return false;
    view_scene_ = d.anchor == SL_ANCHOR_STRETCH;
    if (!view_scene_) {
        d.anchor = mark_anchor(mark);
        if (!(mark & SL_EMU64_ANCHOR_FRAME))
            d.flags |= SL_VIEW_2D;
    }
    if (!clear_view())
        return false;
    return add_view(d, view_scene_ ? ViewClass::scene : ViewClass::other, view_);
}

// Adds a view with its id (emu64.h): its kind's, the class, the target, whether its projection is orthographic,
// SL_VIEW_2D and the anchor, under the kit's owner, and its order among the task's views of that kind. So a view the
// game adds or drops moves no view of another kind to its place. Past max_view_kinds kinds a view has none, and core
// pairs it by its place. False, counted in views_over, when core refuses it, which takes no place in the order.
bool Recorder::add_view(sl_view_desc& d, ViewClass c, sl_view& out) {
    const sl_mat44& p = d.camera.projection;
    const bool orthographic = p.m[3][0] == 0.0f && p.m[3][1] == 0.0f && p.m[3][2] == 0.0f;
    const uint32_t key = static_cast<uint32_t>(c) | (orthographic ? 4u : 0u) | ((d.flags & SL_VIEW_2D) ? 8u : 0u) |
                         (static_cast<uint32_t>(d.anchor) & 0xFFu) << 8 | (d.target & 0xFFu) << 16;
    uint32_t k = 0;
    while (k < view_kind_count_ && view_kinds_[k].key != key)
        ++k;
    if (k == view_kind_count_ && k < max_view_kinds)
        view_kinds_[view_kind_count_++] = ViewKind{key, 0};
    d.id = k < view_kind_count_ ? sl_id_make(view_owner + key, view_kinds_[k].count) : 0;
    out = sl_frame_view(frame_, &d);
    if (out.id == 0) {
        ++counts_.views_over;
        return false;
    }
    if (k < view_kind_count_)
        ++view_kinds_[k].count;
    return true;
}

// The copy clear is the display's, as GX clears the rectangle the copy reads whatever the viewport and scissor:
// a view of its own before the task's first, stretched, with no draws. One core refuses, counted in views_over,
// leaves it to the next.
bool Recorder::clear_view() {
    if (!clear_pending_)
        return true;
    sl_view_desc clear{};
    clear.target = SL_TARGET_MAIN;
    clear.camera.view = sl_mat34_identity();
    clear.camera.projection = sl_mat44_identity();
    clear.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    clear.clear_color = clear_color_;
    clear.clear_depth = clear_depth_;
    clear.anchor = SL_ANCHOR_STRETCH;
    sl_view view;
    if (!add_view(clear, ViewClass::clear, view))
        return false;
    clear_pending_ = false;
    return true;
}

// A copy's view, after the frame's draws so far and the pending clear's: the main target, the whole display,
// stretched, with no draws. The draws after it start a new view. False, counted in views_over, when core refuses
// it.
bool Recorder::copy_view(sl_view& out) {
    out = sl_view{};
    if (!clear_view())
        return false;
    sl_view_desc d{};
    d.target = SL_TARGET_MAIN;
    d.camera.view = sl_mat34_identity();
    d.camera.projection = sl_mat44_identity();
    d.anchor = SL_ANCHOR_STRETCH;
    dirty_ = true;
    return add_view(d, ViewClass::copy, out);
}

// A list the game built, which emu64 hands GXCallDisplayList, read once as data: the GPU's bytes, its length rounded
// down to 32, decoded by formats/gx into a register state of the list's own, emu64_init's RGBA6_Z24 pixel format its
// one register set. Its copies are recorded as core's, in its order, once the whole list has decoded. Anything else it
// does refuses the whole list, recording nothing, counted in refused.
void Recorder::gx_list(const Replay&, const GxList& list) {
    list_copies_.clear();
    ListDecode d{};
    sl_gx_register_state_init(&d.state);
    d.state.bp[0x43] = SL_GX_PF_RGBA6_Z24;
    d.memory = memory_;
    d.user = memory_user_;
    d.copies = &list_copies_;
    sl_gx_dl_callbacks callbacks{};
    callbacks.user = &d;
    callbacks.draw = list_draw; // before any array is read, so memory stays NULL
    callbacks.bp = list_bp;
    callbacks.cp = list_cp;
    callbacks.xf = list_xf;
    callbacks.xf_indexed = list_xf_indexed;
    sl_gx_vertex_state vertices{};
    if (!memory_ || !list.address ||
        sl_gx_dl_decode(list.address, list.length & ~uint32_t{31}, &vertices, &callbacks, nullptr, 0, nullptr) !=
            SL_GX_DL_OK) {
        ++counts_.refused;
        return;
    }
    for (const ListCopy& c : list_copies_)
        record_copy(c);
}

// A list's copy, into its memory's copy target (texture.hpp), in a view of its own. On a wider display a frame copy,
// a whole copy of the whole frame, copies the display's columns: its target is that wide, its source the columns
// beside the frame's too, which its stretched view reads from the display's first column to its last.
void Recorder::record_copy(const ListCopy& c) {
    sl_copy_desc d = c.copy.desc;
    uint32_t columns = c.copy.width;
    if (widening_ > 1.0f && !(d.flags & SL_COPY_FLAG_HALF) && d.source.x == 0 && d.source.y == 0 &&
        d.source.width == frame_width && d.source.height == frame_height) {
        const uint32_t display = static_cast<uint32_t>(std::lround(frame_width * widening_)) & ~1u;
        if (display > frame_width) {
            columns = display;
            d.source.x = -static_cast<int32_t>((display - frame_width) / 2);
            d.source.width = display;
        }
    }
    if (!copy_view(d.view))
        return;
    d.texture = copy_target(*textures_, c.texels, c.copy.width, c.copy.height, c.copy.read_format, columns);
    if (d.texture.id == 0 || sl_frame_copy(frame_, &d) != SL_OK)
        ++counts_.refused;
}

// Whether a rectangle covers the whole frame in a view of the frame's whole width, which a wider display stretches.
bool Recorder::whole_frame(const Replay& replay, float x0, float y0, float x1, float y1) const {
    if (x0 != 0.0f || y0 != 0.0f || x1 < static_cast<float>(frame_width) || y1 < static_cast<float>(frame_height))
        return false;
    float ortho_mtx[4][4];
    ortho(ortho_mtx);
    sl_view_desc d;
    return describe(sl_mat34_identity(), ortho_mtx, 1, replay.viewport(), replay.scissor(), d) &&
           sl_view_spans_width(&d, frame_width);
}

// The view of V and emu64's projection, appended before the first draw after a change or an NDC view, and for a 2D
// view after a marker of another word.
bool Recorder::world_view(const Replay& replay) {
    ViewKey key;
    std::memset(&key, 0, sizeof key);
    const sl_emu64_projection p = replay.projection();
    std::memcpy(key.projection.mtx, p.mtx, sizeof p.mtx);
    key.projection.type = p.type;
    key.v = replay.position_mtx();
    key.viewport = replay.viewport();
    key.scissor = replay.scissor();
    if (kind_ == Kind::world && !dirty_ && same(key, key_) && (view_scene_ || view_mark_ == mark_))
        return view_.id != 0;
    kind_ = Kind::world;
    dirty_ = false;
    std::memcpy(&key_, &key, sizeof key); // padding included, for same()
    return append_view(space_.v, key.projection.mtx, key.projection.type, key.viewport, key.scissor, mark_);
}

// The rectangles' view under a mark, the task's or a rectangle's own: the identity camera, ortho_mtx and the current
// viewport and scissor, appended before the first rectangle after a change, a 3D draw or a rectangle of another
// mark.
bool Recorder::ndc_view(const Replay& replay, uint32_t mark) {
    ViewKey key;
    std::memset(&key, 0, sizeof key);
    key.viewport = replay.viewport();
    key.scissor = replay.scissor();
    if (kind_ == Kind::ndc && !dirty_ && same(key, key_) && view_mark_ == mark)
        return view_.id != 0;
    kind_ = Kind::ndc;
    dirty_ = false;
    std::memcpy(&key_, &key, sizeof key);
    float m[4][4];
    ortho(m);
    return append_view(sl_mat34_identity(), m, 1, key.viewport, key.scissor, mark);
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
        // In the innermost owner's count, a part's lights its owner's.
        lights_[i] = sl_light{};
        Scope& s = owner_scope();
        uint64_t id = 0;
        if (!id_of(s, take(s.transforms, joint_end), joint_end, id)) {
            lights_ok_ = false;
            continue;
        }
        d.xform = sl_xform_set(frame_, id, &x, snap_lights_ ? SL_XFORM_LERP | SL_XFORM_SNAP : SL_XFORM_LERP);
        if (d.xform.id != 0)
            lights_[i] = sl_frame_light(frame_, &d);
        if (lights_[i].id == 0) {
            ++counts_.refused;
            lights_ok_ = false;
        }
    }
    return lights_ok_;
}

// Entry n for each bit n of texture_matrices: texture_mtx[n], times V3 where bit n of normal_matrices is set, of
// ordinal first + n in the scope's count, below end. False when one was refused.
bool Recorder::texture_xforms(const sl_emu64_draw_material& m, uint64_t first, uint64_t end, sl_xform* out,
                              uint32_t& count) {
    count = 0;
    const sl_mat34 v3 = linear(space_.v);
    for (uint32_t n = 0; n < 2; ++n) {
        out[n] = sl_xform{};
        if ((m.texture_matrices >> n & 1) == 0)
            continue;
        const sl_mat34 x = (m.normal_matrices >> n & 1) != 0 ? concat(m.texture_mtx[n], v3) : m.texture_mtx[n];
        uint64_t id = 0;
        if (!id_of(scope(), first + n, end, id))
            return false;
        out[n] = sl_xform_set(frame_, id, &x, SL_XFORM_LERP);
        if (out[n].id == 0) {
            ++counts_.refused;
            return false;
        }
        count = n + 1;
    }
    return true;
}

// A frame mesh drawn with no transform in the current view at an anchor, with the material's bindings and texture
// matrices, and the current lights when lit, labeled with the address of the command that drew it. ordinal is its
// place in the scope's frame meshes.
bool Recorder::frame_draw(const sl_mesh_desc& desc, uint64_t id, uint32_t ordinal, const sl_emu64_draw_material& m,
                          bool lit, sl_anchor anchor, const sl_emu64_gfx* gfx) {
    sl_xform xforms[2];
    uint32_t xform_count = 0;
    if (!texture_xforms(m, instance_end + uint64_t{ordinal} * 2, mesh_end, xforms, xform_count))
        return false;
    const sl_mesh mesh = sl_frame_mesh(frame_, id, &desc);
    if (mesh.id == 0) {
        ++counts_.refused;
        return false;
    }
    TileBindings textures;
    bind_tiles(textures_, m, textures);
    sl_draw_desc d{};
    d.mesh = mesh;
    d.material = m.material;
    d.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
    d.cls = SL_DRAW_CLASS_UNKNOWN;
    d.flags = m.order_independent ? SL_DRAW_ORDER_INDEPENDENT : 0;
    d.textures = textures.count != 0 ? textures.bindings : nullptr;
    d.texture_count = textures.count;
    d.combiner_params = &m.params;
    d.texture_xforms = xform_count != 0 ? xforms : nullptr;
    d.texture_xform_count = xform_count;
    d.light_count = lit ? light_count_ : 0;
    d.lights = d.light_count != 0 ? lights_ : nullptr;
    d.anchor = anchor;
    sl_frame_label(frame_, label(gfx));
    if (sl_frame_draw(frame_, view_, &d) != SL_OK) {
        ++counts_.refused;
        return false;
    }
    return true;
}

void Recorder::instance(const Replay& replay, const Instance& in) {
    if (scopes_.empty())
        return;
    uint64_t id = 0;
    if (!id_of(scope(), take(scope().instances, count_end), count_end, id))
        return;
    // Its texture matrices' ordinals: 2 a section from the scope's count of them, which stops at 2^22, the end of
    // their range, so it cannot wrap.
    Scope& here = scope();
    const uint32_t matrices = here.matrices;
    const uint64_t reserved = uint64_t{matrices} + uint64_t{in.section_count} * 2;
    here.matrices = static_cast<uint32_t>(reserved > instance_end - joint_end ? instance_end - joint_end : reserved);
    refresh_space(replay);
    if (!world_view(replay))
        return;
    const sl_model model = in.program->models[in.model].model;
    if (model.id == 0) {
        ++counts_.refused;
        return;
    }
    // Grown, never shrunk: each joint and section is written below, and each texture transform read is written.
    if ((joints_.size() < in.joint_count && !joints_.resize(in.joint_count)) ||
        (sections_.size() < in.section_count && !sections_.resize(in.section_count)) ||
        (texture_xforms_.size() < size_t{in.section_count} * 2 &&
         !texture_xforms_.resize(size_t{in.section_count} * 2)))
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
            uint64_t joint_id = 0;
            sl_xform x{};
            if (id_of(s, take(s.transforms, joint_end), joint_end, joint_id)) {
                x = sl_xform_set(frame_, joint_id, &world, 0);
                // A singular joint (scaled to 0, say) normalizes to a normal matrix that is not finite: none is set,
                // so the transform's own matrix stands in, and it is no refusal.
                if (x.id == 0)
                    ++counts_.refused;
                else if (finite(normal) && sl_xform_set_normal(frame_, x, &normal) != SL_OK)
                    ++counts_.refused;
            }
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
        skip = skip || !texture_xforms(m, joint_end + matrices + uint64_t{i} * 2, instance_end, xforms, xform_count);
        if (skip) {
            out.flags = SL_INSTANCE_SECTION_SKIP;
            continue;
        }
        const TileBindings& textures = in.textures[i];
        out.flags = m.order_independent ? SL_INSTANCE_SECTION_ORDER_INDEPENDENT : 0;
        out.material = m.material;
        out.combiner_params = &m.params;
        out.textures = textures.count != 0 ? textures.bindings : nullptr;
        out.texture_count = textures.count;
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
    d.anchor = mark_anchor(mark_);
    sl_frame_label(frame_, label(in.program->operations[in.program->models[in.model].first_op].gfx));
    if (sl_frame_instance(frame_, view_, &d) != SL_OK)
        ++counts_.refused;
    else
        ++counts_.instances;
}

void Recorder::cpu_draw(const Replay& replay, const CpuDraw& draw) {
    if (scopes_.empty())
        return;
    const uint32_t ordinal = take(scope().meshes, count_end);
    uint64_t id = 0;
    if (!id_of(scope(), ordinal, count_end, id))
        return;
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
    frame_draw(desc, id, ordinal, m, replay.light_count() != 0, mark_anchor(mark_), draw.gfx);
}

void Recorder::rect(const Replay& replay, const Rect& rect) {
    if (scopes_.empty())
        return;
    const uint32_t ordinal = take(scope().meshes, count_end);
    uint64_t id = 0;
    if (!id_of(scope(), ordinal, count_end, id))
        return;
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

    const TextureState state = texture_state(replay.materials());
    const bool copy = (state.othermode_high & G_CYC_COPY) != 0;
    // The mark it is recorded under: the task's, or its own when it fills the frame.
    uint32_t mark = mark_;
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
        // A rectangle of the whole frame from a frame copy, the copy's own picture drawn back, is stretched whatever
        // the mark: its texture coordinates over the tile's columns then cover the copy's, one for one.
        if (binds_frame_copy(*textures_, tile) && whole_frame(replay, x0, y0, x1, y1))
            mark = SL_ANCHOR_STRETCH;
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
        // A fill of the whole frame, a fade or a clear, in a view of the frame's whole width covers a wider display:
        // it is stretched, whatever the mark, which the draws after it go back to.
        if (whole_frame(replay, x0, y0, x1, y1))
            mark = SL_ANCHOR_STRETCH;
    }
    if (!ndc_view(replay, mark))
        return;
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
    frame_draw(desc, id, ordinal, m, false, mark_anchor(mark), rect.commands);
}

void Recorder::view(const Replay&) { dirty_ = true; }

void Recorder::owner(const Replay&, uint64_t owner) {
    if (scopes_.empty())
        return;
    if (owner != 0) {
        open(owner, false);
        return;
    }
    Scope& s = scope();
    if (s.skips != 0) { // a marker inside it that opened nothing
        --s.skips;
        return;
    }
    if (depth_ == 0) {
        ++counts_.stray_closes;
        return;
    }
    sl_owner_end(frame_);
    --depth_;
    if (!s.part)
        ++serial_;
}

void Recorder::part(const Replay&, uint32_t part) {
    if (scopes_.empty())
        return;
    // Outside every owner, or out of range, it opens nothing: what it holds keeps the enclosing ids.
    if (depth_ == 0 || part >= part_end) {
        ++counts_.stray_parts;
        ++scope().skips;
        return;
    }
    open(sl_emu64_part(scope().owner, part), true);
}

// A marker's word is the mark when it is an anchor as core reads one, a column and at most one row, with or without
// the kit's bit. Any other sets nothing.
void Recorder::anchor(const Replay&, uint32_t word) {
    if ((word & anchor_column) > SL_ANCHOR_STRETCH || (word & anchor_rows) == anchor_rows ||
        (word & ~(anchor_column | anchor_rows | SL_EMU64_ANCHOR_FRAME)) != 0) {
        ++counts_.stray_anchors;
        return;
    }
    mark_ = word;
}

// The display's widening where a wider display shows more at the sides of what the list draws: in the scene's view,
// which its draws would go into (world_view), while the mark's column is the center, whatever its row and the kit's
// bit, which say nothing there. 1, emu64's test, in every other view and under a mark of another column, whose draws
// core places as the game drew them.
float Recorder::cull_widening(const Replay& replay) {
    if ((mark_ & anchor_column) != SL_ANCHOR_CENTER || !(widening_ > 1.0f))
        return 1.0f;
    const sl_emu64_projection p = replay.projection();
    sl_view_desc d;
    if (!describe(sl_mat34_identity(), p.mtx, p.type, replay.viewport(), replay.scissor(), d))
        return 1.0f;
    return d.anchor == SL_ANCHOR_STRETCH ? widening_ : 1.0f;
}

// Opens a scope of its own for an owner or a part, a part starting no stretch of lights. One whose scope does not
// fit opens nothing, counted in refused, and the innermost scope skips its close.
void Recorder::open(uint64_t owner, bool part) {
    if (depth_ + 1 >= scopes_.size() && !scopes_.emplace_back()) {
        ++counts_.refused;
        ++scope().skips;
        return;
    }
    Scope& s = scopes_[++depth_];
    s.owner = owner;
    s.part = part;
    s.instances = s.transforms = s.meshes = s.matrices = s.skips = 0;
    s.joints.clear();
    if (!part)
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
