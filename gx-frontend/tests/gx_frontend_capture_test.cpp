// SPDX-License-Identifier: GPL-3.0-or-later
// The GX front end against a native recording through frame captures (render_capture.h): a lit, textured GX scene,
// lit and generated on the CPU by the front end, captures the same as the scene recorded natively with a lighting
// channel and a coordinate generator for core to evaluate.
#include <sonar/dev/gx_frontend.h>
#include <sonar/dev/render.h>
#include <sonar/dev/render_capture.h>
#include <sonar/fmt/gx/texture_cache.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <bit>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <initializer_list>
#include <vector>

namespace {

// GX command bytes, big-endian, as gx_frontend_test.cpp writes them.
struct List {
    std::vector<uint8_t> bytes;

    List& u8(uint32_t v) {
        bytes.push_back(static_cast<uint8_t>(v));
        return *this;
    }
    List& u16(uint32_t v) { return u8(v >> 8).u8(v); }
    List& u32(uint32_t v) { return u16(v >> 16).u16(v); }
    List& f32(float v) { return u32(std::bit_cast<uint32_t>(v)); }
    List& draw(uint32_t primitive, uint32_t count) { return u8(primitive).u16(count); }
};

// sl_init and the null sink's render module with captures, for one test case; sl_shutdown at its end.
class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "gx-frontend-capture-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.flags = SL_RENDER_CAPTURE_FRAMES;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

void set_xf(sl_gx_register_state& r, uint32_t address, float value) {
    r.xf[address - 0x1000] = std::bit_cast<uint32_t>(value);
}

// A row-major matrix of rows x 4 floats, or a vector, written to XF memory at address.
void set_matrix(std::vector<uint32_t>& xf, uint32_t address, std::initializer_list<float> values) {
    for (float v : values)
        xf[address++] = std::bit_cast<uint32_t>(v);
}

// The two triangles' vertices: a model-space position, a unit normal and a color.
struct Vertex {
    float position[3];
    float normal[3];
    uint8_t color[4];
};
const Vertex quad[6] = {
    {{-1, -1, 0}, {0, 0, 1}, {255, 255, 255, 255}}, {{1, -1, 0}, {0, 0.6f, 0.8f}, {128, 64, 32, 255}},
    {{1, 1, 0}, {0, 0, 1}, {200, 150, 100, 255}},   {{-1, -1, 0}, {0.6f, 0, 0.8f}, {255, 255, 255, 255}},
    {{1, 1, 0}, {0, 0, 1}, {200, 150, 100, 255}},   {{-1, 1, 0}, {0, -0.8f, 0.6f}, {90, 180, 240, 128}},
};

// The texture: one 4 x 4 RGB565 tile at 0x8000, its texels big-endian.
constexpr uint32_t texture_address = 0x8000;

} // namespace

TEST_CASE("gx front end: a lit, generated and textured GX scene captures as its native recording") {
    Library library;
    std::vector<uint8_t> memory(32);
    for (size_t i = 0; i < memory.size(); ++i)
        memory[i] = static_cast<uint8_t>(i * 37 + 11);
    sl_gxf_desc desc{};
    desc.user = &memory;
    desc.memory = [](void* user, uint32_t address, size_t size) -> const void* {
        const std::vector<uint8_t>& bytes = *static_cast<std::vector<uint8_t>*>(user);
        return address >= texture_address && address - texture_address + size <= bytes.size()
                   ? bytes.data() + (address - texture_address)
                   : nullptr;
    };
    sl_gxf* gxf = sl_gxf_create(&desc);
    REQUIRE(gxf != nullptr);

    // ---- The GX state ----
    // GX after GXInit and a 640 x 480 render mode, as gx_frontend_test.cpp's standard registers, with no culling;
    // one generator, one channel and one stage.
    sl_gx_register_state r;
    sl_gx_register_state_init(&r);
    r.bp[0x00] = 1u | 1u << 4;           // one generator, one channel, one stage, no culling
    r.bp[0x40] = 1u | 3u << 1 | 1u << 4; // depth test LEQUAL, depth write
    r.bp[0x41] = 1u << 3;                // color write
    r.bp[0x20] = 342u << 12 | 342u;      // scissor top left
    r.bp[0x21] = 981u << 12 | 821u;      // bottom right, inclusive
    r.bp[0x59] = 171u << 10 | 171u;      // scissor offset, halved
    set_xf(r, 0x101A, 320.0f);
    set_xf(r, 0x101B, -240.0f);
    set_xf(r, 0x101C, 16777215.0f);
    set_xf(r, 0x101D, 342.0f + 320.0f);
    set_xf(r, 0x101E, 342.0f + 240.0f);
    set_xf(r, 0x101F, 16777215.0f);
    // A perspective projection: x' = 1.5 x + 0.25 z, y' = 2 y - 0.5 z, w = -z; C_MTXPerspective's depth terms for
    // a near plane at 0.1 and a far one at 10.
    const float perspective[6] = {1.5f, 0.25f, 2.0f, -0.5f, -0.1f / 9.9f, -1.0f / 9.9f};
    for (uint32_t i = 0; i < 6; ++i)
        set_xf(r, 0x1020 + i, perspective[i]);
    // Stage 0 reads map 0 at coordinates 0 and color 0: the texture times the rasterized color, and the texture's
    // alpha times the rasterized alpha (GX_MODULATE).
    r.bp[0x28] = 1u << 6;
    r.bp[0xC0] = 15u | 10u << 4 | 8u << 8 | 15u << 12;
    r.bp[0xC1] = 7u << 4 | 5u << 7 | 4u << 10 | 7u << 13;
    // Map 0: the RGB565 texture, repeating, with linear filters.
    r.bp[0x80] = 1u | 1u << 2 | 1u << 4 | 1u << 7;
    r.bp[0x88] = SL_GX_TF_RGB565 << 20 | 3u << 10 | 3u;
    r.bp[0x94] = texture_address >> 5;
    // Channel 0: COLOR0 lit by light 0, its material from the vertex and its ambient from the register, CLAMP
    // diffuse and SPOT attenuation; ALPHA0 the vertex's alpha, unlit.
    r.xf[0x09] = 1;
    r.xf[0x0A] = 0x1E283200u; // ambient (30, 40, 50, 0)
    r.xf[0x0E] = 1u | 1u << 1 | 1u << 2 | 2u << 7 | 3u << 9;
    r.xf[0x10] = 1u;
    // Generator 0: the position, ABC1, projected, through its texture matrix.
    r.xf[0x3F] = 1;
    r.xf[0x40] = 1u << 1 | 1u << 2 | SL_GX_ROW_POSITION << 7;

    // Format 0: direct positions, normals and colors; XYZ floats, normal floats, RGBA8. Position matrix 0; TEX0's
    // matrix at index 30, XF memory 120.
    sl_gx_vertex_state v{};
    v.vcd_lo = 1u << 9 | 1u << 11 | 1u << 13;
    v.vat_a[0] = 1u | 4u << 1 | 4u << 10 | 1u << 13 | 5u << 14;
    v.matrix_index_a = 30u << 6;

    // Position matrix 0 moves by (1, 0, -5); its normal matrix is the identity. The texture matrix's rows give
    // s = 0.25 x + 0.5, t = 0.25 y + 0.5 and q = 0.25 x + 1. Light 0 is at (2, 1, 0) in view space, pointing along z,
    // with color (100, 80, 60, 255), angle coefficients (0, 1, 0) and distance coefficients (1, 0, 0).
    std::vector<uint32_t> xf(SL_GXF_XF_MEMORY_WORDS);
    const float position_matrix[12] = {1, 0, 0, 1, 0, 1, 0, 0, 0, 0, 1, -5};
    const float texture_matrix[12] = {0.25f, 0, 0, 0.5f, 0, 0.25f, 0, 0.5f, 0.25f, 0, 0, 1};
    for (uint32_t i = 0; i < 12; ++i) {
        xf[i] = std::bit_cast<uint32_t>(position_matrix[i]);
        xf[120 + i] = std::bit_cast<uint32_t>(texture_matrix[i]);
    }
    set_matrix(xf, 0x400, {1, 0, 0, 0, 1, 0, 0, 0, 1});
    xf[0x603] = 0x64503CFFu;
    set_matrix(xf, 0x604, {0, 1, 0, 1, 0, 0});
    set_matrix(xf, 0x60A, {2, 1, 0});
    set_matrix(xf, 0x60D, {0, 0, 1});
    sl_gxf_set_state(gxf, &r, &v, xf.data());

    // ---- Frame A: the stream through the front end ----
    List list;
    list.draw(SL_GX_TRIANGLES, 6);
    for (const Vertex& q : quad) {
        list.f32(q.position[0]).f32(q.position[1]).f32(q.position[2]);
        list.f32(q.normal[0]).f32(q.normal[1]).f32(q.normal[2]);
        list.u8(q.color[0]).u8(q.color[1]).u8(q.color[2]).u8(q.color[3]);
    }
    REQUIRE_EQ(sl_gxf_commands(gxf, list.bytes.data(), list.bytes.size(), nullptr), SL_GX_DL_OK);
    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        CHECK_EQ(sl_gxf_record(gxf, frame), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    sl_capture* a = sl_capture_take();
    REQUIRE(a != nullptr);
    REQUIRE_EQ(a->draw_count, 1u);
    REQUIRE_EQ(a->triangle_count, 2u);
    CHECK_EQ(a->draws[0].texture_count, 1u);
    CHECK(a->draws[0].textures[0].hash != 0);

    // Vertex 2, (1, 1, 0), is (2, 1, -5) in view space, straight below the light: its direction to the light is
    // (0, 0, 1), along the light's, so the angle attenuation is 1 and the distance attenuation divides by 1, and it
    // is along the normal, so the diffuse factor is 1. The lit sum is the ambient plus the light's color,
    // (130, 120, 110), and the channel (m * (l + (l >> 7))) >> 8 with m the vertex's (200, 150, 100), l >> 7 being 1
    // for 130 alone: (200 * 131, 150 * 120, 100 * 110) >> 8 = (102, 70, 42), its alpha the vertex's 255. Its
    // generated coordinates are (0.75, 0.75, 1.25) divided by q, (0.6, 0.6); its clip x is 1.5 * 2 + 0.25 * -5 =
    // 1.75, and w is 5.
    const sl_capture_vertex& lit = a->triangles[0].v[2];
    CHECK_EQ(lit.color[0][0], 102u);
    CHECK_EQ(lit.color[0][1], 70u);
    CHECK_EQ(lit.color[0][2], 42u);
    CHECK_EQ(lit.color[0][3], 255u);
    CHECK_NEAR(lit.texcoord[0][0], 0.6f, 1e-6f);
    CHECK_NEAR(lit.texcoord[0][1], 0.6f, 1e-6f);
    CHECK_NEAR(lit.clip[0], 1.75f, 1e-6f);
    CHECK_NEAR(lit.clip[3], 5.0f, 1e-6f);

    // ---- Frame B: the same scene recorded natively ----
    // The texture from the same texels, decoded to RGBA8 rather than the front end's RGB565, and sampled as the map
    // samples it.
    sl_gx_texture level;
    REQUIRE(sl_gxf_texture(gxf, 0, 0, &level));
    std::vector<uint8_t> texels(sl_gx_texture_decoded_size(&level, SL_GX_TARGET_RGBA8));
    REQUIRE_EQ(texels.size(), 4u * 4u * 4u);
    REQUIRE_EQ(sl_gx_texture_decode(&level, SL_GX_TARGET_RGBA8, texels.data(), texels.size()), texels.size());
    sl_texture_desc td{};
    td.width = 4;
    td.height = 4;
    td.format = SL_TEXTURE_RGBA8;
    td.data = texels.data();
    sl_texture_binding bound{};
    bound.texture = sl_texture_create(&td);
    REQUIRE(bound.texture.id != 0);
    sl_gx_texmap map;
    REQUIRE(sl_gx_texmap_decode(&r, 0, &map));
    sl_gx_sampler(&map, &bound.sampler);

    const sl_vertex_attribute attributes[3] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(Vertex, position)},
                                               {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(Vertex, normal)},
                                               {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(Vertex, color)}};
    sl_mesh_desc md{};
    md.vertex_count = 6;
    md.vertex_stride = sizeof(Vertex);
    md.attributes = attributes;
    md.attribute_count = 3;
    md.vertices = quad;
    const sl_mesh mesh = sl_mesh_create(&md);
    REQUIRE(mesh.id != 0);

    // One stage reading texture 0 at set 0 and color 0; the channels and the generator as the registers set them.
    sl_combiner_desc c{};
    c.stage_count = 1;
    c.stages[0].color = {SL_CC_ZERO, SL_CC_TEXC,    SL_CC_RASC, SL_CC_ZERO, SL_TEV_ADD,
                         SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    c.stages[0].alpha = {SL_CA_ZERO, SL_CA_TEXA,    SL_CA_RASA, SL_CA_ZERO, SL_TEV_ADD,
                         SL_TB_ZERO, SL_CS_SCALE_1, 1,          SL_TEVPREV};
    c.stages[0].texture = 0;
    c.stages[0].texcoord = 0;
    c.stages[0].channel = SL_COLOR0A0;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t ch = 0; ch < 4; ++ch)
            c.swap[t][ch] = ch;
    c.texgen_count = 1;
    c.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_POSITION, 1, 1, 0, 0};
    c.channel_count = 1;
    c.lighting[0] = {1, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER, 1, SL_DIFFUSE_CLAMP, SL_ATTENUATION_SPOT};
    c.lighting[2] = {0, SL_CHANNEL_FROM_VERTEX, SL_CHANNEL_FROM_REGISTER, 0, SL_DIFFUSE_NONE, SL_ATTENUATION_NONE};
    sl_material_desc mat{};
    mat.combiner = &c;
    const sl_material material = sl_material_create(&mat);
    REQUIRE(material.id != 0);
    sl_combiner_params params{};
    const uint8_t ambient[4] = {30, 40, 50, 0};
    std::memcpy(params.ambient[0], ambient, 4);

    {
        sl_frame* frame = sl_frame_begin();
        REQUIRE(frame != nullptr);
        // The front end's view: an identity camera with the registers' projection, viewport and scissor.
        sl_view_desc vd{};
        vd.target = SL_TARGET_MAIN;
        vd.camera.view = sl_mat34_identity();
        vd.camera.projection = sl_gxf_projection(&r);
        vd.viewport = sl_gxf_viewport(&r);
        vd.scissor = sl_gxf_scissor(&r);
        const sl_view view = sl_frame_view(frame, &vd);
        REQUIRE(view.id != 0);
        // Position matrix 0 as the draw's transform; the view is the identity, so the light's transform is its
        // view-space place, with its z axis its direction.
        sl_mat34 world, texture_rows, at = sl_mat34_identity();
        std::memcpy(&world, position_matrix, sizeof world);
        std::memcpy(&texture_rows, texture_matrix, sizeof texture_rows);
        at.m[0][3] = 2.0f;
        at.m[1][3] = 1.0f;
        const sl_xform xf_draw = sl_xform_set(frame, 0, &world, 0);
        const sl_xform texture_xform = sl_xform_set(frame, 0, &texture_rows, SL_XFORM_LERP);
        sl_light_desc ld{};
        ld.xform = sl_xform_set(frame, 0, &at, 0);
        const uint8_t color[4] = {100, 80, 60, 255};
        std::memcpy(ld.color, color, 4);
        ld.angle_attenuation[1] = 1.0f;
        ld.distance_attenuation[0] = 1.0f;
        const sl_light light = sl_frame_light(frame, &ld);
        REQUIRE(light.id != 0);

        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.xforms = &xf_draw;
        d.xform_count = 1;
        d.color = {1.0f, 1.0f, 1.0f, 1.0f};
        d.textures = &bound;
        d.texture_count = 1;
        d.combiner_params = &params;
        d.texture_xforms = &texture_xform;
        d.texture_xform_count = 1;
        d.lights = &light;
        d.light_count = 1;
        CHECK_EQ(sl_frame_draw(frame, view, &d), SL_OK);
        REQUIRE_EQ(sl_frame_submit(frame), SL_OK);
    }
    sl_capture* b = sl_capture_take();
    REQUIRE(b != nullptr);

    // The defaults, ignoring the materials and parameters: the front end's combiner reads colors and coordinates
    // its mesh carries, and the native one generates them.
    sl_capture_tolerance tolerance = {1.0f / 1024.0f, 1.0f / 256.0f, 1, 1.0f / 4096.0f,
                                      SL_CAPTURE_IGNORE_MATERIAL | SL_CAPTURE_IGNORE_PARAMS};
    sl_capture_difference diff{};
    CHECK_EQ(sl_capture_compare(a, b, &tolerance, &diff), 1);
    CHECK_EQ(diff.field, SL_CAPTURE_SAME);
    CHECK_EQ(diff.triangle, 0u);
    sl_capture_destroy(a);
    sl_capture_destroy(b);
    sl_gxf_destroy(gxf);
}
