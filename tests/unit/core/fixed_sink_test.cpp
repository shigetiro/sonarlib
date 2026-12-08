// SPDX-License-Identifier: GPL-3.0-or-later
// Unit tests for the legacy console fixed-function stack: GlStateCache, smart 16-bit texture packing, FixedSink
// (native triangle strips, Opaque->Punch-Through->Translucent bucketing, CPU skinning & morphing, hardware AA),
// and FixedUiRenderer driven by a real RmlUi overlay with zero FBOs.
#include "render/fixed_sink.hpp"
#include "render/texture_convert.hpp"
#if defined(SONAR_WITH_UI)
#include "render/fixed_ui_renderer.hpp"
#include "ui/ui.hpp"
#endif

#include <gpu/fixed_driver.hpp>
#include <gpu/gl_state_cache.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/render.h>
#include <sonar/sonar.h>
#include <sonar/ui.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace {

using namespace sonar;
using namespace sonar::gpu;
using namespace sonar::render;

struct RecordedDraw {
    Primitive primitive = Primitive::triangle_list;
    FixedRasterState raster{};
    uint32_t tex0 = 0;
    uint32_t vertex_count = 0;
    uint32_t index_count = 0;
    FixedVertex first_vertex{};
};

struct RecordedTex {
    uint32_t handle = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    FixedTexFormat format = FixedTexFormat::rgba8;
};

class RecordingFixedDriver final : public FixedDriver {
  public:
    RecordingFixedDriver(uint32_t max_samples, bool prefer_16bit) {
        std::snprintf(caps_.driver, sizeof caps_.driver, "gldc");
        std::snprintf(caps_.device_name, sizeof caps_.device_name, "Mock Dreamcast PowerVR2");
        caps_.width = 640;
        caps_.height = 480;
        caps_.max_samples = max_samples;
        caps_.max_texture_units = 2;
        caps_.max_texture_size = 1024;
        caps_.prefer_16bit_textures = prefer_16bit;
        caps_.has_scissor = true;
        caps_.has_fog = true;
        caps_.has_native_strips = true;
        caps_.has_pvr_vq = true;
    }

    void destroy() override {
        if (owned)
            mem_delete(this);
    }

    const FixedCaps& caps() const override { return caps_; }
    bool begin_frame() override {
        ++begins;
        return true;
    }
    void end_frame() override { ++ends; }
    bool swap_buffers() override {
        ++swaps;
        return true;
    }
    bool set_samples(uint32_t samples) override {
        active_samples_ = samples > caps_.max_samples ? caps_.max_samples : (samples ? samples : 1u);
        return true;
    }
    uint32_t active_samples() const override { return active_samples_; }

    void set_viewport(int32_t, int32_t, int32_t, int32_t) override {}
    void set_scissor(bool enabled, int32_t, int32_t, int32_t, int32_t) override {
        if (enabled)
            ++scissors_enabled;
    }
    void clear(bool, const float[4], bool, float) override { ++clears; }
    void set_projection(const float[16]) override {}
    void set_modelview(const float[16]) override {}
    void set_raster_state(const FixedRasterState& s) override { cur_raster_ = s; }
    void set_fog(const FixedFogState&) override {}
    void set_lighting(const FixedLightingState&) override {}

    uint32_t create_texture(uint32_t width, uint32_t height, FixedTexFormat format, uint32_t, const void*, size_t,
                            const FixedSamplerState&) override {
        const uint32_t h = next_tex_++;
        (void)textures.push_back({h, width, height, format});
        return h;
    }
    void update_texture(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, FixedTexFormat, const void*) override {
        ++tex_updates;
    }
    void destroy_texture(uint32_t) override { ++tex_destroys; }
    void bind_texture(uint32_t unit, uint32_t handle, const FixedSamplerState*, FixedTexEnv) override {
        if (unit == 0)
            cur_tex0_ = handle;
    }

    void draw_arrays(Primitive primitive, const FixedVertex* vertices, const float*, uint32_t vertex_count) override {
        RecordedDraw rd{};
        rd.primitive = primitive;
        rd.raster = cur_raster_;
        rd.tex0 = cur_tex0_;
        rd.vertex_count = vertex_count;
        if (vertices && vertex_count)
            rd.first_vertex = vertices[0];
        (void)draws.push_back(rd);
    }
    void draw_indexed_u16(Primitive primitive, const FixedVertex* vertices, const float*, uint32_t vertex_count,
                          const uint16_t*, uint32_t index_count) override {
        RecordedDraw rd{};
        rd.primitive = primitive;
        rd.raster = cur_raster_;
        rd.tex0 = cur_tex0_;
        rd.vertex_count = vertex_count;
        rd.index_count = index_count;
        if (vertices && vertex_count)
            rd.first_vertex = vertices[0];
        (void)draws.push_back(rd);
    }
    void draw_indexed_u32(Primitive primitive, const FixedVertex* vertices, const float*, uint32_t vertex_count,
                          const uint32_t*, uint32_t index_count) override {
        RecordedDraw rd{};
        rd.primitive = primitive;
        rd.raster = cur_raster_;
        rd.tex0 = cur_tex0_;
        rd.vertex_count = vertex_count;
        rd.index_count = index_count;
        if (vertices && vertex_count)
            rd.first_vertex = vertices[0];
        (void)draws.push_back(rd);
    }

    bool owned = false;
    FixedCaps caps_{};
    uint32_t active_samples_ = 1;
    uint32_t next_tex_ = 1;
    FixedRasterState cur_raster_{};
    uint32_t cur_tex0_ = 0;
    uint32_t begins = 0;
    uint32_t ends = 0;
    uint32_t swaps = 0;
    uint32_t clears = 0;
    uint32_t scissors_enabled = 0;
    uint32_t tex_updates = 0;
    uint32_t tex_destroys = 0;
    Vector<RecordedTex> textures;
    Vector<RecordedDraw> draws;
};

} // namespace

TEST_CASE("gl_state_cache: eliminates redundant GL state changes and resets on invalidate") {
    GlStateCache c{};
    c.valid = true;
    CHECK(c.should_set_cull_enabled(true));
    CHECK(!c.should_set_cull_enabled(true));
    CHECK(c.should_set_blend_enabled(true));
    CHECK(!c.should_set_blend_enabled(true));
    CHECK(c.should_bind_texture(0, 0x0DE1u, 42u));
    CHECK(!c.should_bind_texture(0, 0x0DE1u, 42u));
    CHECK(c.issued == 3);
    CHECK(c.avoided == 3);

    c.forget_texture(42u);
    CHECK(c.should_bind_texture(0, 0x0DE1u, 42u));

    c.invalidate();
    CHECK(c.should_set_blend_enabled(true));
    CHECK(c.should_bind_texture(0, 0x0DE1u, 42u));
}

TEST_CASE("fixed_sink: smart 16-bit texture packing chooses RGB565, RGB5A1, and RGBA4444") {
    Vector<uint16_t> out;

    // Fully opaque -> RGB565.
    const uint8_t opaque[8] = {255, 0, 0, 255, 0, 255, 0, 255};
    CHECK(pack_rgba8_smart_16bit(opaque, 2, 1, out) == FixedTexFormat::rgb565);
    CHECK(out.size() == 2);
    CHECK(out[0] == 0xF800u);
    CHECK(out[1] == 0x07E0u);

    // 1-bit punch-through alpha -> RGB5A1.
    const uint8_t cutout[8] = {255, 255, 255, 255, 0, 0, 255, 0};
    CHECK(pack_rgba8_smart_16bit(cutout, 2, 1, out) == FixedTexFormat::rgb5a1);
    uint8_t decoded[8] = {};
    rgb5a1_to_rgba8(reinterpret_cast<const uint8_t*>(out.data()), 2, 1, decoded);
    CHECK(decoded[3] == 255);
    CHECK(decoded[7] == 0);

    // Smooth translucent alpha -> RGBA4444.
    const uint8_t smooth[8] = {255, 128, 64, 128, 0, 255, 0, 255};
    CHECK(pack_rgba8_smart_16bit(smooth, 2, 1, out) == FixedTexFormat::rgba4444);
    rgba4444_to_rgba8(reinterpret_cast<const uint8_t*>(out.data()), 2, 1, decoded);
    CHECK(decoded[0] == 255);
    CHECK(decoded[3] > 100 && decoded[3] < 160);
}

TEST_CASE("fixed_sink: triangle strips, pass bucketing (OP->PT->TR), CPU morphing, and 2x AA") {
    RecordingFixedDriver driver(/*max_samples=*/2, /*prefer_16bit=*/true);
    sl_render_desc desc{};
    desc.width = 640;
    desc.height = 480;
    desc.samples = 4; // clamped to Dreamcast max_samples = 2

    RenderSink* sink = nullptr;
    CHECK(create_fixed_sink_with_driver(desc, 16, 16, 16, false, &driver, &sink) == SL_OK);
    REQUIRE(sink != nullptr);

    // Features advertise hardware AA (MSAA/FSAA) and CPU morph targets.
    CHECK((sink->features() & SL_RENDER_FEATURE_MSAA) != 0);
    CHECK((sink->features() & SL_RENDER_FEATURE_MORPH) != 0);
    CHECK(sink->samples() == 2);
    CHECK(sink->active_backend() == SL_GPU_BACKEND_GL1);
    CHECK(std::strcmp(sink->backend_driver(), "gldc") == 0);
    CHECK(sink->set_samples(1) == SL_OK);
    CHECK(sink->samples() == 1);
    CHECK(sink->set_samples(2) == SL_OK);
    CHECK(sink->samples() == 2);

    // Create a triangle-strip mesh with 1 morph target shifting vertex 0 by +2.0 on X.
    struct Vtx {
        float x, y, z;
        float u, v;
    };
    const Vtx verts[4] = {{0, 0, 0, 0, 0}, {1, 0, 0, 1, 0}, {0, 1, 0, 0, 1}, {1, 1, 0, 1, 1}};
    const float morph_pos[12] = {2.0f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    Mesh mesh{};
    mesh.vertex_count = 4;
    mesh.vertex_stride = sizeof(Vtx);
    mesh.primitive = SL_PRIMITIVE_TRIANGLE_STRIP;
    mesh.attribute_count = 2;
    mesh.attributes[0] = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(Vtx, x)};
    mesh.attributes[1] = {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(Vtx, u)};
    mesh.morph_target_count = 1;
    const uint32_t mesh_id = handle_make_id(0, 1);
    sink->mesh_created(mesh_id, mesh, verts, nullptr, nullptr, nullptr, morph_pos, nullptr);

    // Create 3 materials: Translucent (id 0), Punch-Through (id 1), Opaque (id 2).
    Material m_tr{};
    m_tr.blend = SL_BLEND_ALPHA;
    const uint32_t mat_tr = handle_make_id(0, 1);
    sink->material_created(mat_tr, m_tr);

    Material m_pt{};
    m_pt.blend = SL_BLEND_OPAQUE;
    m_pt.alpha_cutoff = 0.5f;
    const uint32_t mat_pt = handle_make_id(1, 1);
    sink->material_created(mat_pt, m_pt);

    Material m_op{};
    m_op.blend = SL_BLEND_OPAQUE;
    const uint32_t mat_op = handle_make_id(2, 1);
    sink->material_created(mat_op, m_op);

    // Create an opaque RGBA8 texture -> auto-packed to RGB565 on Dreamcast.
    const uint8_t tex_rgba[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    sonar::render::Texture tex{};
    tex.width = 2;
    tex.height = 2;
    tex.format = SL_TEXTURE_RGBA8;
    tex.mip_count = 1;
    const uint32_t tex_id = handle_make_id(0, 1);
    sink->texture_created(tex_id, tex, tex_rgba);

    // Build a minimal resolved frame recording TR, then PT, then OP.
    sl_view_desc vd{};
    vd.target = SL_TARGET_MAIN;
    vd.camera.view.m[0][0] = vd.camera.view.m[1][1] = vd.camera.view.m[2][2] = 1.0f;
    vd.camera.projection.m[0][0] = vd.camera.projection.m[1][1] = vd.camera.projection.m[2][2] =
        vd.camera.projection.m[3][3] = 1.0f;

    sl_mat34 ident{};
    ident.m[0][0] = ident.m[1][1] = ident.m[2][2] = 1.0f;
    sl_xform xf{1};
    sl_texture_binding tb{};
    tb.texture = {tex_id};
    const float morph_w = 0.5f;

    sl_resolved_draw rdraws[3] = {};
    const uint32_t mats[3] = {mat_tr, mat_pt, mat_op};
    for (int i = 0; i < 3; ++i) {
        rdraws[i].view = {1};
        rdraws[i].desc.mesh = {mesh_id};
        rdraws[i].desc.range = {0, 4};
        rdraws[i].desc.material = {mats[i]};
        rdraws[i].desc.xforms = &xf;
        rdraws[i].desc.xform_count = 1;
        rdraws[i].desc.color = {1.0f, 1.0f, 1.0f, 1.0f};
        rdraws[i].desc.textures = &tb;
        rdraws[i].desc.texture_count = 1;
        if (i == 2) {
            rdraws[i].desc.morph_weights = &morph_w;
            rdraws[i].desc.morph_weight_count = 1;
        }
    }

    sl_resolved_frame rf{};
    rf.view_count = 1;
    rf.views = &vd;
    rf.draw_count = 3;
    rf.draws = rdraws;
    rf.xform_count = 1;
    rf.xforms = &ident;

    Frame frame{};
    REQUIRE(frame.order.resize(3));
    REQUIRE(frame.draw_ok.resize(3));
    REQUIRE(frame.view_first.resize(2));
    frame.order[0] = 0;
    frame.order[1] = 1;
    frame.order[2] = 2;
    frame.draw_ok[0] = frame.draw_ok[1] = frame.draw_ok[2] = 1;
    frame.view_first[0] = 0;
    frame.view_first[1] = 3;

    sink->present(rf, frame, nullptr, nullptr);

    // Verify 16-bit auto-packing uploaded as RGB565.
    bool saw_rgb565 = false;
    for (const RecordedTex& t : driver.textures)
        if (t.width == 2 && t.height == 2 && t.format == FixedTexFormat::rgb565)
            saw_rgb565 = true;
    CHECK(saw_rgb565);

    // Verify 3 draws submitted as native TRIANGLE_STRIP in Opaque -> Punch-Through -> Translucent order.
    REQUIRE(driver.draws.size() == 3);
    for (const RecordedDraw& d : driver.draws) {
        CHECK(d.primitive == Primitive::triangle_strip);
        CHECK(d.vertex_count == 4);
    }
    CHECK(!driver.draws[0].raster.blend && !driver.draws[0].raster.alpha_test); // Opaque first
    CHECK(!driver.draws[1].raster.blend && driver.draws[1].raster.alpha_test);  // Punch-through second
    CHECK(driver.draws[2].raster.blend);                                        // Translucent last

    // Verify CPU morph target moved vertex 0's X by 0.5 * 2.0 = 1.0 on the opaque draw!
    CHECK(std::fabs(driver.draws[0].first_vertex.x - 1.0f) < 1e-4f);

    sink->destroy();
}

#if defined(SONAR_WITH_UI)
TEST_CASE("fixed_ui_renderer: renders real RmlUi overlay pages with zero FBOs and RGBA4444 glyphs") {
    sl_init_desc init{};
    init.app_name = "fixed_ui_test";
    REQUIRE(sl_init(&init) == SL_OK);

    RecordingFixedDriver driver(/*max_samples=*/2, /*prefer_16bit=*/true);
    {
        FixedUiRenderer ui_renderer(driver);
        REQUIRE(ui_renderer.init());

        sl_ui_desc ud{};
        REQUIRE(sl_ui_init(&ud) == SL_OK);
        CHECK(ui_set_renderer(&ui_renderer));

        const sl_ui_item items[] = {
            {SL_UI_ITEM_SECTION, "Online"},
            {SL_UI_ITEM_TEXT, "Dreamcast Online Menu"},
        };
        sl_ui_page_desc page{};
        page.title = "Online";
        page.items = items;
        page.item_count = 2;
        sl_ui_page online_page{};
        CHECK(sl_ui_add_page(&page, &online_page) == SL_OK);
        CHECK(sl_ui_show() == SL_OK);

        sl_ui_frame_desc uf{};
        uf.width = 640;
        uf.height = 480;
        uf.framebuffer_scale = 1.0f;
        uf.delta_seconds = 1.0f / 60.0f;
        CHECK(sl_ui_frame(&uf) == SL_OK);

        CHECK(ui_renderer.texture_count() > 0);
        CHECK(ui_renderer.command_count() > 0);

        ui_renderer.draw_over(640, 480);
        CHECK(ui_renderer.draw_calls() > 0);
        CHECK(!driver.draws.empty());

        // On prefer_16bit_textures=true, every RmlUi glyph/white texture is quantized to RGBA4444.
        for (const RecordedTex& t : driver.textures)
            CHECK(t.format == FixedTexFormat::rgba4444);

        sl_ui_shutdown();
    }

    sl_shutdown();
}
#endif
