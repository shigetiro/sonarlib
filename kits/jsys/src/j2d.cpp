// J2D's port, quads and lines as core's views and frame meshes (jsys/j2d.h). The object keeps the current port and
// the two materials; every draw is a view, a frame mesh and a draw of its own.
#include <sonar/jsys/j2d.h>

#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

// A frame mesh's vertex: the position through J2D's position matrix, and the color.
struct Vertex {
    float position[3];
    uint8_t color[4];
};
static_assert(sizeof(Vertex) == 16, "a J2D vertex is 16 bytes");

constexpr uint32_t max_vertices = 65536;

// One stage that passes the mesh's color and alpha, unlit, written at `output`.
sl_combiner_desc pass_through(sl_combiner_output output) {
    sl_combiner_desc c{};
    c.stage_count = 1;
    sl_combiner_stage& s = c.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_1;
    for (auto& table : c.swap)
        for (uint8_t i = 0; i < 4; ++i)
            table[i] = i;
    c.output = static_cast<uint8_t>(output);
    return c;
}

// A material of the blend; for an output that quantizes, the pass-through combiner at it.
sl_material make_material(sl_blend blend, sl_combiner_output output, const char* name) {
    sl_material_desc d{};
    d.blend = blend;
    d.cull = SL_CULL_NONE;
    d.flags = SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE | SL_MATERIAL_UNLIT;
    d.debug_name = name;
    const sl_combiner_desc combiner = pass_through(output);
    if (output != SL_COMBINER_OUTPUT_RGBA8)
        d.combiner = &combiner;
    if (blend == SL_BLEND_CUSTOM) {
        d.blend_equation = sl_blend_equation{SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_OP_ADD,
                                             SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_OP_ADD};
    }
    return sl_material_create(&d);
}

Vertex transform(const sl_mat34& m, const sl_jsys_j2d_vertex& v) {
    Vertex out{};
    for (int r = 0; r < 3; ++r)
        out.position[r] = m.m[r][0] * v.x + m.m[r][1] * v.y + m.m[r][2] * v.z + m.m[r][3];
    for (int c = 0; c < 4; ++c)
        out.color[c] = v.color[c];
    return out;
}

// Whether the blend is one of the two, read as its bits: C can pass any value, and a C++ load of one past the enum's
// two is undefined, so a compiler may take every value for a known one.
bool known(const sl_jsys_j2d_blend& blend) {
    unsigned int value = 0;
    static_assert(sizeof value == sizeof blend, "a blend is an unsigned int's size");
    std::memcpy(&value, &blend, sizeof value);
    return value == static_cast<unsigned int>(SL_JSYS_J2D_OPAQUE) ||
           value == static_cast<unsigned int>(SL_JSYS_J2D_BLEND);
}

} // namespace

struct sl_jsys_j2d {
    uint32_t frame_width = 0, frame_height = 0;
    sl_material opaque{}, blend{};
    // The current port: setPort's viewport and scissor, and the ortho's projection once one with area is set.
    sl_viewport viewport{};
    sl_rect scissor{};
    sl_mat44 projection{};
    bool ortho = false;
    sl_jsys_j2d_stats stats{};
    sonar::Vector<Vertex> lines; // a strip's vertices, two a line

    // Whether the port draws: a viewport and scissor of area, and a projection.
    bool drawable() const {
        return ortho && viewport.width > 0.0f && viewport.height > 0.0f && scissor.width != 0 && scissor.height != 0;
    }

    sl_view_desc view(bool stretch) const {
        sl_view_desc d{};
        d.target = SL_TARGET_MAIN;
        d.camera.view = sl_mat34_identity();
        d.camera.projection = projection;
        d.viewport = viewport;
        d.scissor = scissor;
        d.flags = stretch ? 0u : SL_VIEW_2D;
        d.anchor = stretch ? SL_ANCHOR_STRETCH : SL_ANCHOR_CENTER;
        return d;
    }

    // The fill rule (j2d.h): a quad whose corners, through the position matrix, the projection and the viewport in
    // double, make an axis-aligned rectangle that, clipped to the viewport, covers every pixel center of the frame,
    // in a view that spans the frame's width.
    bool fills_frame(const sl_view_desc& d, const sl_mat34& m, const sl_jsys_j2d_vertex* corners) const {
        if (!sl_view_spans_width(&d, frame_width))
            return false;
        double x[4], y[4];
        for (int i = 0; i < 4; ++i) {
            const double v[4] = {corners[i].x, corners[i].y, corners[i].z, 1.0};
            double world[4] = {0.0, 0.0, 0.0, 1.0};
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 4; ++c)
                    world[r] += double{m.m[r][c]} * v[c];
            double clip[4] = {};
            for (int r = 0; r < 4; ++r)
                for (int c = 0; c < 4; ++c)
                    clip[r] += double{projection.m[r][c]} * world[c];
            x[i] = double{viewport.x} + (clip[0] / clip[3] + 1.0) * 0.5 * double{viewport.width};
            y[i] = double{viewport.y} + (1.0 - clip[1] / clip[3]) * 0.5 * double{viewport.height};
        }
        // Two x values and two y values, each corner one of the four pairs.
        double x0 = x[0], x1 = x[0], y0 = y[0], y1 = y[0];
        for (int i = 1; i < 4; ++i) {
            if (x[i] != x0)
                x1 = x[i];
            if (y[i] != y0)
                y1 = y[i];
        }
        if (x0 == x1 || y0 == y1)
            return false;
        int seen = 0;
        for (int i = 0; i < 4; ++i) {
            if ((x[i] != x0 && x[i] != x1) || (y[i] != y0 && y[i] != y1))
                return false;
            seen |= 1 << ((x[i] == x1 ? 1 : 0) | (y[i] == y1 ? 2 : 0));
        }
        if (seen != 0xF)
            return false;
        if (x0 > x1) {
            const double t = x0;
            x0 = x1;
            x1 = t;
        }
        if (y0 > y1) {
            const double t = y0;
            y0 = y1;
            y1 = t;
        }
        // Clipped to the viewport, every pixel center of the frame inside.
        const double left = x0 > viewport.x ? x0 : double{viewport.x};
        const double right =
            x1 < double{viewport.x} + viewport.width ? x1 : double{viewport.x} + double{viewport.width};
        const double top = y0 > viewport.y ? y0 : double{viewport.y};
        const double bottom =
            y1 < double{viewport.y} + viewport.height ? y1 : double{viewport.y} + double{viewport.height};
        return left <= 0.5 && right > static_cast<double>(frame_width) - 0.5 && top <= 0.5 &&
               bottom > static_cast<double>(frame_height) - 0.5;
    }

    // A view, then a frame mesh of `count` vertices of `primitive`, drawn in the blend's material.
    sl_result record(sl_frame* frame, const sl_view_desc& d, const Vertex* vertices, uint32_t count,
                     sl_primitive primitive, sl_jsys_j2d_blend b) {
        const sl_view v = sl_frame_view(frame, &d);
        if (v.id == 0) {
            ++stats.refused;
            return SL_ERROR_BUSY;
        }
        const sl_vertex_attribute attributes[2] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(Vertex, position)},
                                                   {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(Vertex, color)}};
        sl_mesh_desc m{};
        m.vertex_count = count;
        m.vertex_stride = sizeof(Vertex);
        m.attributes = attributes;
        m.attribute_count = 2;
        m.index_format = SL_INDEX_NONE;
        m.primitive = primitive;
        m.vertices = vertices;
        m.debug_name = "j2d";
        const sl_mesh mesh = sl_frame_mesh(frame, 0, &m);
        if (mesh.id == 0) {
            ++stats.refused;
            return SL_ERROR_BUSY;
        }
        sl_draw_desc draw{};
        draw.mesh = mesh;
        draw.material = b == SL_JSYS_J2D_BLEND ? blend : opaque;
        draw.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        draw.cls = SL_DRAW_CLASS_UNKNOWN;
        draw.anchor = d.anchor == SL_ANCHOR_STRETCH ? SL_ANCHOR_STRETCH : SL_ANCHOR_CENTER;
        if (sl_frame_draw(frame, v, &draw) != SL_OK) {
            ++stats.refused;
            return SL_ERROR_BUSY;
        }
        ++stats.draws;
        return SL_OK;
    }
};

sl_jsys_j2d* sl_jsys_j2d_create(uint32_t frame_width, uint32_t frame_height, sl_combiner_output output) {
    if (!sl_render_is_initialized() || output < SL_COMBINER_OUTPUT_RGBA8 || output > SL_COMBINER_OUTPUT_RGBA6_DITHER)
        return nullptr;
    sl_jsys_j2d* j2d = sonar::mem_new<sl_jsys_j2d>();
    if (!j2d)
        return nullptr;
    j2d->frame_width = frame_width;
    j2d->frame_height = frame_height;
    j2d->opaque = make_material(SL_BLEND_OPAQUE, output, "j2d opaque");
    j2d->blend = make_material(SL_BLEND_CUSTOM, output, "j2d blend");
    if (j2d->opaque.id == 0 || j2d->blend.id == 0) {
        sl_jsys_j2d_destroy(j2d);
        return nullptr;
    }
    return j2d;
}

void sl_jsys_j2d_destroy(sl_jsys_j2d* j2d) {
    if (!j2d)
        return;
    sl_material_release(j2d->opaque);
    sl_material_release(j2d->blend);
    sonar::mem_delete(j2d);
}

void sl_jsys_j2d_set_bounds(sl_jsys_j2d* j2d, float x, float y, float width, float height, uint32_t scissor_x,
                            uint32_t scissor_y, uint32_t scissor_width, uint32_t scissor_height) {
    if (!j2d)
        return;
    j2d->viewport = sl_viewport{x, y, width, height, 0.0f, 1.0f};
    j2d->scissor =
        sl_rect{static_cast<int32_t>(scissor_x), static_cast<int32_t>(scissor_y), scissor_width, scissor_height};
}

void sl_jsys_j2d_set_ortho(sl_jsys_j2d* j2d, float left, float top, float right, float bottom, float z_near,
                           float z_far) {
    if (!j2d)
        return;
    // C_MTXOrtho's arithmetic, its depth moved by one into core's 0 to 1.
    j2d->ortho = right != left && top != bottom && z_far != z_near;
    if (!j2d->ortho)
        return;
    sl_mat44& p = j2d->projection;
    p = sl_mat44{};
    float t = 1.0f / (right - left);
    p.m[0][0] = 2.0f * t;
    p.m[0][3] = -(right + left) * t;
    t = 1.0f / (top - bottom);
    p.m[1][1] = 2.0f * t;
    p.m[1][3] = -(top + bottom) * t;
    t = 1.0f / (z_far - z_near);
    p.m[2][2] = -t;
    p.m[2][3] = -z_near * t;
    p.m[3][3] = 1.0f;
}

sl_result sl_jsys_j2d_quad(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                           const sl_jsys_j2d_vertex corners[4], sl_jsys_j2d_blend blend) {
    if (!j2d || !frame || !position || !corners || !known(blend))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!j2d->drawable()) {
        ++j2d->stats.empty;
        return SL_OK;
    }
    const sl_jsys_j2d_vertex* c = corners;
    const Vertex v[6] = {transform(*position, c[0]), transform(*position, c[1]), transform(*position, c[2]),
                         transform(*position, c[0]), transform(*position, c[2]), transform(*position, c[3])};
    sl_view_desc d = j2d->view(false);
    if (j2d->fills_frame(d, *position, c))
        d = j2d->view(true);
    return j2d->record(frame, d, v, 6, SL_PRIMITIVE_TRIANGLES, blend);
}

sl_result sl_jsys_j2d_lines(sl_jsys_j2d* j2d, sl_frame* frame, const sl_mat34* position,
                            const sl_jsys_j2d_vertex* vertices, uint32_t count, int strip, sl_jsys_j2d_blend blend) {
    if (!j2d || !frame || !position || !vertices || !known(blend) || count > max_vertices)
        return SL_ERROR_INVALID_ARGUMENT;
    if (strip ? count < 2 : count == 0 || count % 2 != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (!j2d->drawable()) {
        ++j2d->stats.empty;
        return SL_OK;
    }
    const uint32_t n = strip ? 2 * (count - 1) : count;
    if (!j2d->lines.resize(n))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t i = 0; i < n; ++i)
        j2d->lines[i] = transform(*position, vertices[strip ? (i + 1) / 2 : i]);
    return j2d->record(frame, j2d->view(false), j2d->lines.begin(), n, SL_PRIMITIVE_LINES, blend);
}

void sl_jsys_j2d_get_stats(const sl_jsys_j2d* j2d, sl_jsys_j2d_stats* out) {
    if (!out)
        return;
    *out = j2d ? j2d->stats : sl_jsys_j2d_stats{};
}
