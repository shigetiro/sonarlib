// SPDX-License-Identifier: GPL-3.0-or-later
// The blend between ticks on the GPU against the CPU's, byte for byte: the same frames presented at the
// same alphas by a GPU sink that blends on the CPU (render::BlendHook::cpu) and by one that blends on the GPU, each
// present's records, transforms and previous transforms read back through the hook and compared. The frames hold every
// kind of transform (unblended, element by element, decomposed, a joint of a joint, a turn small enough for nlerp, a
// turn whose sign flips, one that shrinks to nothing and grows again, snapped, new), normal matrices set in both frames
// and in the current one alone, lights, generators and a texture scroll that wraps, lit, skinned and particle draws,
// depth offsets, draws whose color and combiner constants blend, order-independent batches, a stretched view on a wider
// display with draws anchored to its sides, a camera that moves, the 2D layer of a virtual window, and enough blended
// constants that the present's rows go to storage, not uniforms; looping motions that restart, held and, with smooth
// motion, shown in parts; with motion vectors and without, each pair presented
// at alpha 0, 1 and 64 alphas between, and some presents asked for their result. Then pairs presented at alpha 1 as
// with interpolation off or while the game stalls, once, three times, and with presents below 1 after and before:
// without motion vectors a pair's first present at 1 takes the CPU's path, with no dispatch, and is still
// the CPU's blend byte for byte. Needs a GPU that runs SPIR-V and compute, where the sink blends on the GPU; elsewhere
// there is nothing to compare, which the test says, and on Linux, Vulkan alone, it fails.
//
// SDL's GPU device needs a video driver with Vulkan: SONAR_GPU_TEST_VIDEO_DRIVER names one, such as "offscreen" on
// lavapipe, else the platform's default runs. No window appears either way: a virtual window has none.
#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

#include "render/gpu_sink.hpp"
#include "sl_test.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace {

using sonar::Mat34;
using sonar::Mat44;
using sonar::Vec3;

constexpr uint32_t size = 64;

// What the hook was told at each present, in order.
struct Told {
    bool layer = false;
    bool gpu = false;
    std::vector<uint8_t> records, transforms, previous;
};

void told(void* user, bool layer, bool gpu, const void* records, size_t records_size, const void* transforms,
          size_t transforms_size, const void* previous, size_t previous_size) {
    const auto bytes = [](const void* p, size_t n) {
        const auto* b = static_cast<const uint8_t*>(p);
        return n ? std::vector<uint8_t>(b, b + n) : std::vector<uint8_t>{};
    };
    static_cast<std::vector<Told>*>(user)->push_back(
        {layer, gpu, bytes(records, records_size), bytes(transforms, transforms_size), bytes(previous, previous_size)});
}

struct Run {
    uint32_t flags = 0; // sl_render_desc.flags
    bool wide = false;  // a 2 : 1 display, its view stretched
    bool layer = false; // a virtual window, whose 2D layer each present draws
    // Draws whose combiner constants blend, 44 rows each of the present's: with 15 they take three blocks of
    // uniforms, with 24 they are too many and the blend reads them from storage (blend_rows.comp).
    uint32_t konsts = 1;
    bool smooth = false; // smooth motion (sl_render_set_smooth_motion); not with a layer, whose window it follows
};

class Library {
  public:
    Library(const Run& run, bool cpu, std::vector<Told>* out) {
        sonar::render::BlendHook hook{};
        hook.cpu = cpu;
        hook.user = out;
        hook.presented = told;
        sonar::render::set_blend_hook(&hook);
        sl_init_desc init{};
        init.app_name = "gpu-blend-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        if (run.layer) {
            sl_window_init_desc windows{};
            const char* driver = std::getenv("SONAR_GPU_TEST_VIDEO_DRIVER");
            windows.video_driver = driver && *driver ? driver : nullptr;
            REQUIRE_EQ(sl_window_init(&windows), SL_OK);
        }
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        desc.flags = run.flags;
        desc.pipeline_cache = "";
        desc.aspect_width = run.wide ? 2 : 0;
        desc.aspect_height = run.wide ? 1 : 0;
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
        if (run.smooth)
            REQUIRE_EQ(sl_render_set_smooth_motion(1), SL_OK);
        if (run.layer) {
            sl_window_desc w{};
            w.flags = SL_WINDOW_VIRTUAL;
            w.width = 96;
            w.height = 64;
            w.pacing = SL_WINDOW_PACING_IMMEDIATE;
            window_ = sl_window_create(&w);
            REQUIRE(window_.id != 0);
        }
    }
    ~Library() {
        sl_shutdown();
        sonar::render::set_blend_hook(nullptr);
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;

    // Presents at alpha, asking for the result or not, then the window, whose layer the next present tells.
    void present(float alpha, bool out) const {
        sl_resolved_frame resolved;
        REQUIRE_EQ(sl_render_present_resolved(alpha, out ? &resolved : nullptr), SL_OK);
        if (window_.id) {
            CHECK(sl_window_frame_begin(window_) != 0);
            REQUIRE_EQ(sl_window_present(window_, alpha), SL_OK);
        }
    }

  private:
    sl_window window_{};
};

sl_mesh mesh_of(const void* vertices, uint32_t count, uint32_t stride, const sl_vertex_attribute* attributes,
                uint32_t attribute_count) {
    sl_mesh_desc desc{};
    desc.vertex_count = count;
    desc.vertex_stride = stride;
    desc.attributes = attributes;
    desc.attribute_count = attribute_count;
    desc.vertices = vertices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// A square `half` from the origin each way at depth 0, its normal 0, -0.6, 0.8, each vertex by joint `joint`.
struct Vertex {
    float position[3];
    float normal[3];
    uint8_t joints[4];
};
sl_mesh square(float half, bool skinned, uint8_t joint = 0) {
    static const sl_vertex_attribute attributes[] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                     {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12},
                                                     {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 24}};
    const float corners[6][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, -1}, {1, 1}, {-1, 1}};
    Vertex vertices[6];
    for (uint32_t i = 0; i < 6; ++i) {
        // Joints 0 to 2 across a skinned square's vertices, from `joint`.
        const auto j = static_cast<uint8_t>(joint + i % 3);
        vertices[i] = {{half * corners[i][0], half * corners[i][1], 0.0f}, {0.0f, -0.6f, 0.8f}, {j, 0, 0, 0}};
    }
    return mesh_of(vertices, 6, sizeof(Vertex), attributes, skinned ? 3 : 2);
}

sl_material plain(sl_blend blend = SL_BLEND_OPAQUE, float depth_offset = 0.0f) {
    sl_material_desc desc{};
    desc.blend = blend;
    desc.cull = SL_CULL_NONE;
    desc.depth_offset = depth_offset;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_combiner_desc one_stage() {
    sl_combiner_desc combiner{};
    combiner.stage_count = 1;
    combiner.stages[0].konst_color = SL_KCSEL_K0;
    combiner.stages[0].konst_alpha = SL_KCSEL_K0_A;
    for (uint8_t t = 0; t < 4; ++t)
        for (uint8_t c = 0; c < 4; ++c)
            combiner.swap[t][c] = c;
    return combiner;
}

sl_material made(const sl_combiner_desc& combiner, float depth_offset = 0.0f) {
    sl_material_desc md{};
    md.combiner = &combiner;
    md.cull = SL_CULL_NONE;
    md.depth_offset = depth_offset;
    const sl_material m = sl_material_create(&md);
    REQUIRE(m.id != 0);
    return m;
}

// Channel 0 lit by light 0, clamped, with distance and angle attenuation, then the raster color.
sl_material lit_material() {
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    combiner.channel_count = 1;
    combiner.lighting[0] = {1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            1, SL_DIFFUSE_CLAMP,         SL_ATTENUATION_SPOT};
    combiner.lighting[2] = {0, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER,
                            0, SL_DIFFUSE_NONE,          SL_ATTENUATION_NONE};
    return made(combiner);
}

// Texture 0 at generator 0's coordinates, a matrix generator from the position, and generator 1 from the normal
// through a post matrix.
sl_material generated_material() {
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = 0;
    s.texcoord = 0;
    s.channel = SL_COLOR_ZERO;
    combiner.texgen_count = 2;
    combiner.texgens[0] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_POSITION, 0, 1, 0, 0};
    combiner.texgens[1] = {SL_TEXGEN_MATRIX, SL_TEXGEN_FROM_NORMAL, 0, 1, 1, 0};
    return made(combiner, 0.001f);
}

// K0 alone.
sl_material konst_material() {
    sl_combiner_desc combiner = one_stage();
    sl_combiner_stage& s = combiner.stages[0];
    s.color = {SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.alpha = {SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 1, SL_TEVPREV};
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR0A0;
    return made(combiner);
}

// Four colors in 2 x 2, sampled repeating, which the generated draws scroll.
sl_texture_binding repeating() {
    static const uint8_t texels[2 * 2 * 4] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 0, 255};
    sl_texture_desc desc{};
    desc.width = desc.height = 2;
    desc.format = SL_TEXTURE_RGBA8;
    desc.data = texels;
    sl_texture_binding b{};
    b.texture = sl_texture_create(&desc);
    REQUIRE(b.texture.id != 0);
    b.sampler.wrap_u = b.sampler.wrap_v = SL_WRAP_REPEAT;
    return b;
}

struct Assets {
    sl_mesh rigid = square(0.2f, false), skinned = square(0.2f, true), small = square(0.05f, false);
    sl_material opaque = plain(), alpha = plain(SL_BLEND_ALPHA), offset = plain(SL_BLEND_OPAQUE, -0.002f);
    sl_material lit = lit_material(), generated = generated_material(), konst = konst_material();
    sl_texture_binding scrolled = repeating();
};

Mat34 trs(Vec3 at, Vec3 axis, float radians, Vec3 scale) {
    return Mat34::from_translation(at) * Mat34::from_axis_angle(axis, radians) * Mat34::from_scale(scale);
}

// A turn about -y that Quat::from_matrix takes by w at frame 2 and by y at frame 3: the two quaternions lie on
// opposite sides, so their pair's blend flips one's sign.
Mat34 flipping(float t) { return trs({0.6f, -0.2f, 0.1f}, Vec3{0, -1, 0}, 0.9f * t, {1, 1, 1}); }
// Scaled to nothing in frame 1, which has no orientation, and turned past 90 degrees from the identity, its
// decomposition there, in the others: it shrinks to nothing and grows again, and turns with its pair.
Mat34 growing(uint32_t k) {
    const float s = k == 1 ? 0.0f : 1.0f;
    return trs({-0.2f, 0.6f, 0.1f}, Vec3{0, 0, 1}, 2.1f + 0.4f * static_cast<float>(k), {s, s, s});
}

// Frame k of the scene, k from 0: the cases above, moving and changing from frame to frame.
void record(const Assets& a, const Run& run, uint32_t k) {
    const float t = static_cast<float>(k);
    sl_frame* f = sl_frame_begin();
    REQUIRE(f != nullptr);
    // A perspective camera that pans and turns; on a wide display, stretched.
    sl_view_desc main{};
    main.id = 1;
    main.camera.view =
        Mat34::from_axis_angle(Vec3{0, 1, 0}, 0.05f * t) * Mat34::from_translation(Vec3{-0.1f * t, 0.05f * t, -3.0f});
    Mat44 projection{};
    projection.m[0][0] = 1.7f;
    projection.m[1][1] = 1.7f;
    projection.m[2][2] = -1.01f;
    projection.m[2][3] = -0.101f;
    projection.m[3][2] = -1.0f;
    projection.m[3][3] = 0.0f;
    main.camera.projection = projection;
    main.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    main.clear_color = {0.1f, 0.2f, 0.3f, 1.0f};
    main.clear_depth = 1.0f;
    main.anchor = run.wide ? SL_ANCHOR_STRETCH : SL_ANCHOR_CENTER;
    const sl_view v = sl_frame_view(f, &main);
    REQUIRE(v.id != 0);

    // The transforms: decomposed, element by element (sheared), unblended, a joint of a joint, a small turn, one
    // whose sign flips, one snapped in frame 2, one new from frame 2, a looping motion's, and a generator's matrices.
    const Vec3 axis = sonar::normalize(Vec3{0.3f, 1.0f, 0.2f});
    const Mat34 decomposed = trs({-0.5f + 0.1f * t, 0.2f, 0.0f}, axis, 0.9f * t, {1.0f + 0.1f * t, 1.0f, 0.8f});
    Mat34 sheared = Mat34::from_translation(Vec3{0.4f, -0.3f * t, 0.1f});
    sheared.m[0][1] = 0.2f * t;
    const Mat34 fixed = Mat34::from_translation(Vec3{0.0f, 0.6f, 0.2f * t});
    const Mat34 limb = decomposed * trs({0.3f, 0.0f, 0.0f}, Vec3{0, 0, 1}, 0.4f * t, {1, 1, 1});
    const Mat34 small_turn = trs({0.5f, 0.5f, 0.0f}, Vec3{0, 0, 1}, 0.0001f * t, {1, 1, 1});
    const Mat34 jumping = Mat34::from_translation(Vec3{-0.6f, -0.6f + (k == 2 ? 0.8f : 0.0f), 0.0f});
    const Mat34 newcomer = trs({0.1f * t, -0.5f, 0.3f}, Vec3{1, 0, 0}, 0.3f * t, {1, 1, 1});
    const sl_xform x_decomposed = sl_xform_set(f, SL_ID(1, 0), &decomposed, 0);
    const sl_xform x_sheared = sl_xform_set(f, SL_ID(1, 1), &sheared, SL_XFORM_LERP);
    const sl_xform x_fixed = sl_xform_set(f, 0, &fixed, 0);
    const sl_xform x_limb = sl_xform_set_joint(f, SL_ID(1, 2), &limb, x_decomposed, 0);
    const sl_xform x_small = sl_xform_set(f, SL_ID(1, 3), &small_turn, 0);
    const sl_xform x_jumping = sl_xform_set(f, SL_ID(1, 4), &jumping, k == 2 ? SL_XFORM_SNAP : 0);
    const Mat34 flipped = flipping(t);
    const sl_xform x_flipped = sl_xform_set(f, SL_ID(1, 6), &flipped, 0);
    const Mat34 grows = growing(k);
    const sl_xform x_growing = sl_xform_set(f, SL_ID(1, 7), &grows, 0);
    REQUIRE(x_decomposed.id && x_sheared.id && x_fixed.id && x_limb.id && x_small.id && x_jumping.id && x_flipped.id &&
            x_growing.id);
    // A looping motion's beam, 4 frames a frame in a loop of 11, back past its start in frames 3 and 6, where it holds
    // its pose between the ticks, or with smooth motion goes on to the loop's end and in from its start, in three parts
    // (sl_xform_set_phase): a joint of the decomposed one, with a normal matrix, and one in world space.
    const float phase = std::fmod(4.0f * static_cast<float>(k), 11.0f);
    const Mat34 beam_joint = decomposed * trs({0.0f, 0.05f * phase, 0.1f}, Vec3{0, 0, 1}, 0.05f * phase, {1, 1, 1});
    const Mat34 beam_world = trs({0.6f, -0.4f + 0.05f * phase, 0.0f}, Vec3{0, 1, 0}, 0.1f * phase, {1, 1, 1});
    const sl_xform x_beam = sl_xform_set_joint(f, SL_ID(1, 8), &beam_joint, x_decomposed, 0);
    const sl_xform x_beam_world = sl_xform_set(f, SL_ID(1, 9), &beam_world, 0);
    REQUIRE(x_beam.id && x_beam_world.id);
    REQUIRE_EQ(sl_xform_set_phase(f, x_beam, phase, 11.0f), SL_OK);
    REQUIRE_EQ(sl_xform_set_phase(f, x_beam_world, phase, 11.0f), SL_OK);
    sl_xform x_new{};
    if (k >= 2) {
        x_new = sl_xform_set(f, SL_ID(1, 5), &newcomer, 0);
        REQUIRE(x_new.id != 0);
    }
    // Normal matrices: the decomposed one's in every frame, the joint's from frame 1.
    const Mat34 normal = trs({}, Vec3{0, 0, 1}, 0.2f * t, {1.0f, 1.0f + 0.2f * t, 0.5f});
    REQUIRE_EQ(sl_xform_set_normal(f, x_decomposed, &normal), SL_OK);
    if (k >= 1)
        REQUIRE_EQ(sl_xform_set_normal(f, x_limb, &normal), SL_OK);
    REQUIRE_EQ(sl_xform_set_normal(f, x_beam, &normal), SL_OK);
    // Generator 0's scroll wraps from frame 1 to 2, 0.85 to 0.2 in s, and blends the short way.
    Mat34 texture_matrix = Mat34::from_scale(Vec3{0.5f, -0.5f, 1.0f});
    texture_matrix.m[0][3] = std::fmod(0.5f + 0.35f * t, 1.0f);
    texture_matrix.m[1][3] = 0.5f;
    const Mat34 post = trs({0.1f * t, 0.0f, 0.0f}, Vec3{0, 0, 1}, 0.0f, {0.5f, 0.5f, 1.0f});
    // Generator 0's texture matrix, generator 1's and its post matrix.
    const sl_xform generators[] = {sl_xform_set(f, SL_ID(2, 0), &texture_matrix, SL_XFORM_LERP),
                                   sl_xform_set(f, SL_ID(2, 1), &texture_matrix, SL_XFORM_LERP),
                                   {},
                                   {},
                                   {},
                                   {},
                                   {},
                                   {},
                                   {},
                                   sl_xform_set(f, SL_ID(2, 2), &post, SL_XFORM_LERP)};

    // Two lights: one on the small turn, one unblended.
    sl_light_desc ld{};
    ld.xform = x_small;
    ld.color[0] = 201;
    ld.color[1] = 101;
    ld.color[2] = 51;
    ld.color[3] = 255;
    ld.angle_attenuation[0] = 1.0f;
    ld.distance_attenuation[0] = 1.0f;
    ld.distance_attenuation[1] = 0.1f;
    const sl_light light_small = sl_frame_light(f, &ld);
    ld.xform = x_fixed;
    ld.color[1] = static_cast<uint8_t>(50 + 20 * k);
    const sl_light light_fixed = sl_frame_light(f, &ld);
    REQUIRE(light_small.id && light_fixed.id);
    const sl_light lights[2] = {light_small, light_fixed};

    sl_combiner_params params{};
    for (uint32_t c = 0; c < 4; ++c) {
        params.ambient[0][c] = 10;
        params.material[0][c] = 255;
    }
    const auto draw = [&](sl_mesh mesh, sl_material material, const sl_xform* xforms, uint32_t count,
                          sl_vec4 color = {1, 1, 1, 1}, uint32_t flags = 0, sl_anchor anchor = SL_ANCHOR_CENTER) {
        sl_draw_desc d{};
        d.mesh = mesh;
        d.material = material;
        d.xforms = count ? xforms : nullptr;
        d.xform_count = count;
        d.color = color;
        d.flags = flags;
        d.anchor = anchor;
        if (material.id == a.lit.id) {
            d.combiner_params = &params;
            d.lights = lights;
            d.light_count = 2;
        } else if (material.id == a.generated.id) {
            d.texture_xforms = generators;
            d.texture_xform_count = 10;
            d.textures = &a.scrolled;
            d.texture_count = 1;
        }
        REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
    };
    // Plain draws by each transform, and none; a draw's color that blends, one that does not, and depth offsets.
    for (const sl_xform& x :
         {x_decomposed, x_sheared, x_fixed, x_limb, x_small, x_jumping, x_flipped, x_growing, x_beam, x_beam_world})
        draw(a.rigid, a.opaque, &x, 1);
    draw(a.small, a.opaque, nullptr, 0);
    draw(a.rigid, a.alpha, &x_decomposed, 1, {1.0f, 0.5f * t, 0.2f, 0.5f});
    draw(a.rigid, a.offset, &x_sheared, 1, {0.2f, 0.4f, 0.6f, 1.0f});
    if (x_new.id)
        draw(a.rigid, a.opaque, &x_new, 1);
    // Lit draws, rigid and by joints; generated draws, rigid and by joints.
    const sl_xform joints[3] = {x_decomposed, x_limb, x_sheared};
    draw(a.rigid, a.lit, &x_decomposed, 1);
    draw(a.rigid, a.lit, &x_limb, 1);
    draw(a.rigid, a.lit, &x_beam, 1);
    draw(a.skinned, a.lit, joints, 3);
    draw(a.rigid, a.generated, &x_small, 1);
    draw(a.skinned, a.generated, joints, 3);
    draw(a.skinned, a.opaque, joints, 3, {0.5f, 0.5f, 1.0f, 1.0f});
    // Konsts that blend.
    for (uint32_t i = 0; i < run.konsts; ++i) {
        sl_combiner_params konst{};
        konst.konst[0][0] = static_cast<uint8_t>(40 * k + i);
        konst.konst[0][1] = 100;
        konst.konst[0][3] = 255;
        // Each by a transform of its own with an id: a draw matches through its first transform.
        const sl_xform x = sl_xform_set(f, SL_ID(4, i), &fixed, 0);
        REQUIRE(x.id != 0);
        sl_draw_desc d{};
        d.mesh = a.rigid;
        d.material = a.konst;
        d.xforms = &x;
        d.xform_count = 1;
        d.combiner_params = &konst;
        REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
    }
    // An order-independent batch, lit and plain, each by its own transform, one's color blending.
    for (uint32_t i = 0; i < 12; ++i) {
        const float fi = static_cast<float>(i);
        const Mat34 world =
            trs({-0.8f + 0.15f * fi, -0.8f + 0.02f * t, 0.1f * fi}, axis, 0.1f * fi + 0.2f * t, {1, 1, 1});
        const sl_xform x = sl_xform_set(f, SL_ID(3, i), &world, 0);
        REQUIRE(x.id != 0);
        draw(a.small, i % 2 ? a.lit : a.opaque, &x, 1, {1.0f, i == 3 ? 0.2f * t : 1.0f, 1.0f, 1.0f},
             SL_DRAW_ORDER_INDEPENDENT);
    }
    // Draws anchored to the stretched view's sides.
    draw(a.small, a.opaque, &x_small, 1, {1, 0, 0, 1}, 0, static_cast<sl_anchor>(SL_ANCHOR_LEFT | SL_ANCHOR_TOP));
    draw(a.small, a.opaque, &x_small, 1, {0, 1, 0, 1}, 0, SL_ANCHOR_RIGHT);
    draw(a.small, a.opaque, &x_fixed, 1, {0, 0, 1, 1}, 0, SL_ANCHOR_STRETCH);
    // Particles, some moving, one appearing.
    {
        sl_particle particles[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            particles[i].id = i + 1;
            particles[i].position = {0.2f * static_cast<float>(i) + 0.05f * t, 0.3f, 0.1f};
            particles[i].rotation = 0.3f * t;
            particles[i].size = {0.1f, 0.05f};
            particles[i].color = {1, 1, 1, 1};
        }
        const sl_mesh set = sl_frame_particles(f, 9, particles, k ? 3 : 2);
        REQUIRE(set.id != 0);
        draw(set, a.alpha, &x_sheared, 1);
    }
    // A second view, its camera fixed, with a lit draw and a generated one.
    {
        sl_view_desc second{};
        second.id = 2;
        second.camera.view = Mat34::from_translation(Vec3{0.0f, 0.0f, -2.0f});
        second.camera.projection = projection;
        second.viewport = {0.0f, 0.0f, 32.0f, 32.0f, 0.0f, 1.0f};
        second.flags = SL_VIEW_CLEAR_DEPTH;
        second.clear_depth = 1.0f;
        const sl_view w = sl_frame_view(f, &second);
        REQUIRE(w.id != 0);
        sl_draw_desc d{};
        d.mesh = a.rigid;
        d.material = a.lit;
        d.xforms = &x_limb;
        d.xform_count = 1;
        d.color = {1, 1, 1, 1};
        d.combiner_params = &params;
        d.lights = lights;
        d.light_count = 2;
        REQUIRE_EQ(sl_frame_draw(f, w, &d), SL_OK);
        d.material = a.generated;
        d.lights = nullptr;
        d.light_count = 0;
        d.combiner_params = nullptr;
        d.texture_xforms = generators;
        d.texture_xform_count = 10;
        d.textures = &a.scrolled;
        d.texture_count = 1;
        REQUIRE_EQ(sl_frame_draw(f, w, &d), SL_OK);
    }
    // The 2D layer: a draw by a transform that blends, a skinned one, and a color that blends.
    if (run.layer) {
        sl_view_desc layer{};
        layer.target = SL_TARGET_LAYER;
        layer.id = 3;
        layer.camera.view = Mat34{};
        layer.camera.projection = Mat44{};
        layer.viewport = {8.0f, 8.0f, 48.0f, 48.0f, 0.0f, 0.0f};
        layer.flags = SL_VIEW_2D;
        layer.anchor = static_cast<sl_anchor>(SL_ANCHOR_LEFT | SL_ANCHOR_BOTTOM);
        const sl_view l = sl_frame_view(f, &layer);
        REQUIRE(l.id != 0);
        sl_draw_desc d{};
        d.mesh = a.rigid;
        d.material = a.alpha;
        d.xforms = &x_sheared;
        d.xform_count = 1;
        d.color = {1.0f, 1.0f, 0.1f * t, 0.5f};
        REQUIRE_EQ(sl_frame_draw(f, l, &d), SL_OK);
        d.mesh = a.skinned;
        d.material = a.opaque;
        d.xforms = joints;
        d.xform_count = 3;
        REQUIRE_EQ(sl_frame_draw(f, l, &d), SL_OK);
    }
    REQUIRE_EQ(sl_frame_submit(f), SL_OK);
}

// The scene's frames presented as a run: a pair at alpha 1, then pairs at 0, 64 alphas between and 1, some asked
// for their result; then pairs at 1 alone, three times, with presents below 1 after and before, one asked for its
// result; and the last pair's presents repeated after a frame that changes what its views hold. With each present,
// whether the GPU sink blends it on the GPU: all but a pair's first at alpha 1 without motion vectors.
struct Presents {
    std::vector<Told> told;
    std::vector<bool> on_gpu; // by present, in order
};
Presents presents(const Run& run, bool cpu) {
    Presents p;
    {
        Library lib(run, cpu, &p.told);
        const Assets a;
        bool first = false; // the next present is its pair's first
        const auto frame = [&](uint32_t k) {
            record(a, run, k);
            first = true;
        };
        const auto show = [&](float alpha, bool out) {
            lib.present(alpha, out);
            p.on_gpu.push_back((run.flags & SL_RENDER_MOTION_VECTORS) || alpha < 1.0f || !first);
            first = false;
        };
        frame(0);
        show(1.0f, false);
        for (uint32_t k = 1; k < 4; ++k) {
            frame(k);
            show(0.0f, false);
            for (uint32_t i = 1; i <= 64; ++i)
                show(static_cast<float>(i) / 65.0f, i % 16 == 0);
            show(1.0f, k == 2);
        }
        frame(4); // a stall: three presents at 1
        for (uint32_t i = 0; i < 3; ++i)
            show(1.0f, false);
        frame(5); // interpolation off: one
        show(1.0f, true);
        frame(6); // below 1 after 1, on one pair
        show(1.0f, false);
        show(0.5f, false);
        show(1.0f, false);
        frame(7); // below 1, then the next pair at 1
        show(0.25f, false);
        show(0.75f, false);
        frame(8);
        show(1.0f, false);
        show(1.0f, false); // tells the last layer
    }
    return p;
}

std::string first_difference(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    if (a.size() != b.size())
        return "sizes " + std::to_string(a.size()) + " and " + std::to_string(b.size());
    for (size_t i = 0; i < a.size(); i += 4)
        if (std::memcmp(&a[i], &b[i], std::min<size_t>(4, a.size() - i)) != 0) {
            uint32_t x = 0, y = 0;
            std::memcpy(&x, &a[i], std::min<size_t>(4, a.size() - i));
            std::memcpy(&y, &b[i], std::min<size_t>(4, b.size() - i));
            char text[160];
            std::snprintf(text, sizeof(text), "byte %zu (row %zu word %zu): %08x (%g) and %08x (%g)", i, i / 16,
                          i % 16 / 4, x, static_cast<double>(std::bit_cast<float>(x)), y,
                          static_cast<double>(std::bit_cast<float>(y)));
            return text;
        }
    return {};
}

// The GPU's presents against the CPU's. False when the GPU sink blended none on the GPU.
bool same(const Run& run, const char* name) {
    const Presents on_cpu = presents(run, true), on_gpu = presents(run, false);
    const std::vector<Told>&cpu = on_cpu.told, &gpu = on_gpu.told;
    bool any = false;
    for (const Told& t : gpu)
        any = any || t.gpu;
    if (!any) {
        std::printf("  %s: the device does not blend on the GPU; nothing to compare\n", name);
#if defined(__linux__)
        // SDL_GPU drives Vulkan alone here, which takes SPIR-V and runs compute: the sink must blend on the GPU.
        CHECK(any);
#endif
        return false;
    }
    CHECK_EQ(cpu.size(), gpu.size());
    uint32_t layers = 0, skinned = 0, previous = 0, wrong = 0, cpu_path = 0, cpu_path_expected = 0, path_wrong = 0;
    // The hook is told each present's main target as it is drawn, and its window's layer at the next present: a layer
    // follows its present.
    size_t present = 0;
    bool expected = true;
    for (const bool on : on_gpu.on_gpu)
        cpu_path_expected += !on;
    for (size_t i = 0; i < cpu.size() && i < gpu.size(); ++i) {
        const Told &c = cpu[i], &g = gpu[i];
        if (!g.layer && present < on_gpu.on_gpu.size())
            expected = on_gpu.on_gpu[present++];
        CHECK(!c.gpu);
        if (g.gpu != expected && ++path_wrong <= 8)
            std::printf("  %s: present %zu%s blended on the %s, not the %s\n", name, i, g.layer ? " (layer)" : "",
                        g.gpu ? "GPU" : "CPU", expected ? "GPU" : "CPU");
        cpu_path += !g.layer && !g.gpu;
        CHECK_EQ(c.layer, g.layer);
        layers += g.layer;
        skinned += !g.transforms.empty();
        previous += !g.previous.empty();
        const struct {
            const char* what;
            const std::vector<uint8_t>& c;
            const std::vector<uint8_t>& g;
        } parts[] = {{"records", c.records, g.records},
                     {"transforms", c.transforms, g.transforms},
                     {"previous", c.previous, g.previous}};
        for (const auto& p : parts) {
            const std::string at = first_difference(p.c, p.g);
            if (at.empty())
                continue;
            if (++wrong <= 8)
                std::printf("  %s: present %zu%s, %s differ at %s\n", name, i, g.layer ? " (layer)" : "", p.what,
                            at.c_str());
        }
    }
    CHECK_EQ(wrong, 0u);
    CHECK_EQ(path_wrong, 0u);
    CHECK_EQ(present, on_gpu.on_gpu.size());
    CHECK_EQ(cpu_path, cpu_path_expected);
    if (!(run.flags & SL_RENDER_MOTION_VECTORS))
        CHECK(cpu_path > 0);
    CHECK(skinned > 0);
    if (run.flags & SL_RENDER_MOTION_VECTORS)
        CHECK_EQ(previous, skinned);
    if (run.layer)
        CHECK(layers > 0);
    std::printf("  %s: %zu presents, %u of a layer, %u with transforms, %u with previous ones, %u on the CPU's path, "
                "the same\n",
                name, gpu.size(), layers, skinned, previous, cpu_path);
    return true;
}

} // namespace

TEST_CASE("gpu blend: a present blended on the GPU is the CPU's, byte for byte") {
    // The flipped pair is one: decomposed as the presenter decomposes it, frames 2 and 3 lie on opposite sides.
    CHECK(sonar::dot(sonar::decompose(flipping(2.0f)).rotation, sonar::decompose(flipping(3.0f)).rotation) < 0.0f);
    // The growing one is one: read by its decompositions alone, frame 1's identity and frame 2 are a turn past 90.
    CHECK(std::fabs(sonar::dot(sonar::decompose(growing(1)).rotation, sonar::decompose(growing(2)).rotation)) <
          0.70710678f);
    if (!same({}, "plain"))
        return;
    same({SL_RENDER_MOTION_VECTORS, false, false, 15, true},
         "motion vectors, three blocks of uniform rows and smooth motion");
    same({0, true, false, 1, true}, "wide and smooth motion");
    same({SL_RENDER_MOTION_VECTORS, true, true}, "wide, motion vectors and a layer");
    same({0, false, true}, "a layer");
    same({SL_RENDER_MOTION_VECTORS, false, false, 24}, "motion vectors and the present's rows in storage");
}
