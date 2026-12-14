// SPDX-License-Identifier: GPL-3.0-or-later
// The scene's ray structures through the GPU sink (M6 steps 17l.2 and 17l.3, SL_RENDER_RAY_SCENE): a floor of indexed
// triangles and two panels of one unindexed mesh, one cut out and one blended, drawn in a view of the world; then rays
// traced against them by sl_render_trace_rays, by mask, their hits' distances, draws, triangles and barycentrics
// checked against the scene's own numbers; the floor moved in a second frame and traced at the presents of alpha 0.5
// and 1, as each blends it; and the arguments the call refuses. Then three skinned quads, by joints, by weights and by
// terms, each bent by moving its second joint, traced where each present's transforms put their vertices, over more
// presents than a bottom level is refit before it is built afresh; and the three with a morph target, which raises
// their far corners, at weights, without weights, bent, and the one without joints in a frame of no skinned draw. A
// build without SONAR_SDL3_RAYS has no structures: the call is unsupported. Runs again on lavapipe as
// gpu_ray_scene_lavapipe.
#include <sonar/dev/render.h>
#include <sonar/render.h>
#include <sonar/sonar.h>

#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>

namespace {

constexpr uint32_t size = 64;

sl_mat34 translation(float x, float y, float z) {
    sl_mat34 m{};
    m.m[0][0] = m.m[1][1] = m.m[2][2] = 1.0f;
    m.m[0][3] = x;
    m.m[1][3] = y;
    m.m[2][3] = z;
    return m;
}

class Library {
  public:
    Library() {
        sl_init_desc init{};
        init.app_name = "gpu-ray-scene-test";
        init.log_level = SL_LOG_ERROR;
        init.flags = SL_INIT_NO_LOG_FILE;
        REQUIRE_EQ(sl_init(&init), SL_OK);
        sl_render_desc desc{};
        desc.sink = SL_RENDER_SINK_GPU;
        desc.width = desc.height = size;
        desc.flags = SL_RENDER_RAY_SCENE;
        desc.pipeline_cache = "";
        REQUIRE_EQ(sl_render_init(&desc), SL_OK);
    }
    ~Library() { sl_shutdown(); }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
};

struct Scene {
    sl_mesh floor{}, panel{};
    sl_material opaque{}, cutout{}, blended{};

    Scene() {
        // The floor: a quad at y = 0 from -1 to 1 in x and z, two triangles by 16-bit indices.
        static const float floor_vertices[4][3] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
        static const uint16_t floor_indices[6] = {0, 1, 2, 0, 2, 3};
        static const sl_vertex_attribute position = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = 12;
        md.attributes = &position;
        md.attribute_count = 1;
        md.vertices = floor_vertices;
        md.index_format = SL_INDEX_U16;
        md.index_count = 6;
        md.indices = floor_indices;
        floor = sl_mesh_create(&md);
        REQUIRE(floor.id != 0);
        // A panel: a quad at x = 0 from -1 to 1 in y and z, six vertices unindexed.
        static const float panel_vertices[6][3] = {{0, -1, -1}, {0, 1, -1}, {0, 1, 1},
                                                   {0, -1, -1}, {0, 1, 1},  {0, -1, 1}};
        sl_mesh_desc pd{};
        pd.vertex_count = 6;
        pd.vertex_stride = 12;
        pd.attributes = &position;
        pd.attribute_count = 1;
        pd.vertices = panel_vertices;
        panel = sl_mesh_create(&pd);
        REQUIRE(panel.id != 0);
        sl_material_desc desc{};
        desc.cull = SL_CULL_NONE;
        opaque = sl_material_create(&desc);
        desc.alpha_cutoff = 0.5f;
        cutout = sl_material_create(&desc);
        desc.alpha_cutoff = 0.0f;
        desc.blend = SL_BLEND_ALPHA;
        blended = sl_material_create(&desc);
        REQUIRE(opaque.id != 0);
        REQUIRE(cutout.id != 0);
        REQUIRE(blended.id != 0);
    }

    // A frame: the floor at height floor_y (draw 0), the cut-out panel at x = 3 (draw 1), the blended one at x = -3
    // (draw 2), each of the world.
    void submit(float floor_y) const {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        sl_view_desc main{};
        main.id = 1;
        main.camera.view = translation(0.0f, -1.0f, -6.0f);
        sl_mat44 projection{};
        projection.m[0][0] = 1.7f;
        projection.m[1][1] = 1.7f;
        projection.m[2][2] = -1.01f;
        projection.m[2][3] = -0.101f;
        projection.m[3][2] = -1.0f;
        main.camera.projection = projection;
        main.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        main.clear_depth = 1.0f;
        main.anchor = SL_ANCHOR_CENTER;
        const sl_view v = sl_frame_view(f, &main);
        REQUIRE(v.id != 0);
        const sl_mat34 floor_at = translation(0.0f, floor_y, 0.0f), right = translation(3.0f, 0.0f, 0.0f),
                       left = translation(-3.0f, 0.0f, 0.0f);
        const sl_xform xforms[3] = {sl_xform_set(f, SL_ID(1, 0), &floor_at, 0), sl_xform_set(f, SL_ID(1, 1), &right, 0),
                                    sl_xform_set(f, SL_ID(1, 2), &left, 0)};
        const sl_mesh meshes[3] = {floor, panel, panel};
        const sl_material materials[3] = {opaque, cutout, blended};
        for (uint32_t i = 0; i < 3; ++i) {
            sl_draw_desc d{};
            d.mesh = meshes[i];
            d.range = {0, 6};
            d.material = materials[i];
            d.xforms = &xforms[i];
            d.xform_count = 1;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_WORLD;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    }
};

// Three quads at y = 0 from -1 to 1 in x and z, their corners at x = -1 by joint 0, at x = 1 by joint 1: by joints
// alone; by weights, those at x = 1 a fifth of joint 0 and four fifths of joint 1; and by terms, those at x = 1 half
// of each. Drawn by two transforms each, a translation to x = 0, 4 and -4, joint 0's at height a, joint 1's at b: a
// point at x = 0.3 of a quad is then at height a + 0.65 (b - a) by joints, a + 0.52 (b - a) by weights and
// a + 0.325 (b - a) by terms.
struct Skinned {
    sl_mesh jointed{}, weighted{}, termed{};
    sl_material material{};

    Skinned() {
        static const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
        static const float corners[4][3] = {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}};
        struct Vertex {
            float position[3];
            uint8_t joints[4];
            uint8_t weights[4];
        };
        static Vertex vertices[4];
        for (uint32_t v = 0; v < 4; ++v) {
            const bool far = v == 1 || v == 2;
            vertices[v] = {{corners[v][0], corners[v][1], corners[v][2]},
                           {far ? uint8_t{1} : uint8_t{0}, 1, 0, 0},
                           {far ? uint8_t{51} : uint8_t{255}, far ? uint8_t{204} : uint8_t{0}, 0, 0}};
        }
        static const sl_vertex_attribute attributes[3] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                          {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12},
                                                          {SL_VERTEX_WEIGHTS, SL_VERTEX_UNORM8X4, 16}};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = sizeof(Vertex);
        md.attributes = attributes;
        md.attribute_count = 2;
        md.vertices = vertices;
        md.index_format = SL_INDEX_U16;
        md.index_count = 6;
        md.indices = indices;
        jointed = sl_mesh_create(&md);
        REQUIRE(jointed.id != 0);
        // The weighted quad's joints are 0 and 1 at every corner, weighed apart.
        static Vertex both[4];
        for (uint32_t v = 0; v < 4; ++v) {
            both[v] = vertices[v];
            both[v].joints[0] = 0;
        }
        md.vertices = both;
        md.attribute_count = 3;
        weighted = sl_mesh_create(&md);
        REQUIRE(weighted.id != 0);
        static const uint32_t starts[5] = {0, 1, 3, 5, 6};
        static const sl_mesh_term terms[6] = {{0, 1.0f, {-1, 0, -1}, {0, 1, 0}}, {0, 0.5f, {1, 0, -1}, {0, 1, 0}},
                                              {1, 0.5f, {1, 0, -1}, {0, 1, 0}},  {0, 0.5f, {1, 0, 1}, {0, 1, 0}},
                                              {1, 0.5f, {1, 0, 1}, {0, 1, 0}},   {0, 1.0f, {-1, 0, 1}, {0, 1, 0}}};
        md.vertices = nullptr;
        md.vertex_stride = 12;
        md.attribute_count = 1;
        md.term_starts = starts;
        md.terms = terms;
        md.term_count = 6;
        termed = sl_mesh_create(&md);
        REQUIRE(termed.id != 0);
        sl_material_desc desc{};
        desc.cull = SL_CULL_NONE;
        material = sl_material_create(&desc);
        REQUIRE(material.id != 0);
    }

    // A frame of the three quads, draws 0 to 2, characters, joint 0 at height a and joint 1 at b.
    void submit(float a, float b) const {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        sl_view_desc main{};
        main.id = 1;
        main.camera.view = translation(0.0f, -1.0f, -10.0f);
        sl_mat44 projection{};
        projection.m[0][0] = 1.0f;
        projection.m[1][1] = 1.0f;
        projection.m[2][2] = -1.01f;
        projection.m[2][3] = -0.101f;
        projection.m[3][2] = -1.0f;
        main.camera.projection = projection;
        main.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        main.clear_depth = 1.0f;
        main.anchor = SL_ANCHOR_CENTER;
        const sl_view v = sl_frame_view(f, &main);
        REQUIRE(v.id != 0);
        const sl_mesh meshes[3] = {jointed, weighted, termed};
        const float x[3] = {0.0f, 4.0f, -4.0f};
        for (uint32_t i = 0; i < 3; ++i) {
            const sl_mat34 first = translation(x[i], a, 0.0f), second = translation(x[i], b, 0.0f);
            const sl_xform xforms[2] = {sl_xform_set(f, SL_ID(2, 2 * i), &first, 0),
                                        sl_xform_set(f, SL_ID(2, 2 * i + 1), &second, 0)};
            sl_draw_desc d{};
            d.mesh = meshes[i];
            d.range = {0, 6};
            d.material = material;
            d.xforms = xforms;
            d.xform_count = 2;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_CHARACTER;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    }
};

// The quads of Skinned with a morph target each, which raises their far corners (x = 1) by 2: one without joints, one
// with joint 1 at the far corners, and one of terms, half joint 1's at the far corners.
struct Morphed {
    sl_mesh rigid{}, jointed{}, termed{};
    sl_material material{};

    Morphed() {
        static const uint16_t indices[6] = {0, 1, 2, 0, 2, 3};
        struct Vertex {
            float position[3];
            uint8_t joints[4];
        };
        static const Vertex vertices[4] = {{{-1, 0, -1}, {0, 0, 0, 0}},
                                           {{1, 0, -1}, {1, 0, 0, 0}},
                                           {{1, 0, 1}, {1, 0, 0, 0}},
                                           {{-1, 0, 1}, {0, 0, 0, 0}}};
        static const float raised[4][3] = {{0, 0, 0}, {0, 2, 0}, {0, 2, 0}, {0, 0, 0}};
        static const sl_vertex_attribute attributes[2] = {{SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
                                                          {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, 12}};
        sl_mesh_desc md{};
        md.vertex_count = 4;
        md.vertex_stride = sizeof(Vertex);
        md.attributes = attributes;
        md.attribute_count = 1;
        md.vertices = vertices;
        md.index_format = SL_INDEX_U16;
        md.index_count = 6;
        md.indices = indices;
        md.morph_positions = &raised[0][0];
        md.morph_target_count = 1;
        rigid = sl_mesh_create(&md);
        REQUIRE(rigid.id != 0);
        md.attribute_count = 2;
        jointed = sl_mesh_create(&md);
        REQUIRE(jointed.id != 0);
        static const uint32_t starts[5] = {0, 1, 3, 5, 6};
        static const sl_mesh_term terms[6] = {{0, 1.0f, {-1, 0, -1}, {0, 1, 0}}, {0, 0.5f, {1, 0, -1}, {0, 1, 0}},
                                              {1, 0.5f, {1, 0, -1}, {0, 1, 0}},  {0, 0.5f, {1, 0, 1}, {0, 1, 0}},
                                              {1, 0.5f, {1, 0, 1}, {0, 1, 0}},   {0, 1.0f, {-1, 0, 1}, {0, 1, 0}}};
        static const float term_raised[6][3] = {{0, 0, 0}, {0, 2, 0}, {0, 2, 0}, {0, 2, 0}, {0, 2, 0}, {0, 0, 0}};
        md.vertices = nullptr;
        md.vertex_stride = 12;
        md.attribute_count = 1;
        md.term_starts = starts;
        md.terms = terms;
        md.term_count = 6;
        md.morph_positions = &term_raised[0][0];
        termed = sl_mesh_create(&md);
        REQUIRE(termed.id != 0);
        sl_material_desc desc{};
        desc.cull = SL_CULL_NONE;
        material = sl_material_create(&desc);
        REQUIRE(material.id != 0);
    }

    // A frame of the three quads, draws 0 to 2, characters, joint 0 at height a and joint 1 at b, each draw's target
    // at weight, or with no weights when weighted is false. The rigid quad's draw names joint 0 alone; with alone, it
    // is the frame's one draw.
    void submit(float a, float b, float weight, bool weighted = true, bool alone = false) const {
        sl_frame* f = sl_frame_begin();
        REQUIRE(f != nullptr);
        sl_view_desc main{};
        main.id = 1;
        main.camera.view = translation(0.0f, -1.0f, -10.0f);
        sl_mat44 projection{};
        projection.m[0][0] = 1.0f;
        projection.m[1][1] = 1.0f;
        projection.m[2][2] = -1.01f;
        projection.m[2][3] = -0.101f;
        projection.m[3][2] = -1.0f;
        main.camera.projection = projection;
        main.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
        main.clear_depth = 1.0f;
        main.anchor = SL_ANCHOR_CENTER;
        const sl_view v = sl_frame_view(f, &main);
        REQUIRE(v.id != 0);
        const sl_mesh meshes[3] = {rigid, jointed, termed};
        const float x[3] = {0.0f, 4.0f, -4.0f};
        for (uint32_t i = 0; i < (alone ? 1u : 3u); ++i) {
            const sl_mat34 first = translation(x[i], a, 0.0f), second = translation(x[i], b, 0.0f);
            const sl_xform xforms[2] = {sl_xform_set(f, SL_ID(2, 2 * i), &first, 0),
                                        sl_xform_set(f, SL_ID(2, 2 * i + 1), &second, 0)};
            sl_draw_desc d{};
            d.mesh = meshes[i];
            d.range = {0, 6};
            d.material = material;
            d.xforms = xforms;
            d.xform_count = i == 0 ? 1u : 2u;
            d.color = {1, 1, 1, 1};
            d.cls = SL_DRAW_CLASS_CHARACTER;
            d.morph_weights = weighted ? &weight : nullptr;
            d.morph_weight_count = weighted ? 1u : 0u;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
        REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    }
};

sl_ray ray(float ox, float oy, float oz, float dx, float dy, float dz) {
    return {{ox, oy, oz}, 0.0f, {dx, dy, dz}, 100.0f};
}

[[maybe_unused]] bool near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

} // namespace

TEST_CASE("gpu: the scene's ray structures") {
    Library library;
    Scene scene;
    sl_ray_hit hit{};
    const sl_ray down = ray(0.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f);
    // Nothing is built before the first present; without rays, nothing ever is.
    const sl_result before = sl_render_trace_rays(&down, 1, SL_RAY_MASK_WORLD, &hit);
    // The sink says whether it can make the scene, as the shadows' rays choice is marked by.
    const bool rays_feature = (sl_render_get_features() & SL_RENDER_FEATURE_RAYS) != 0;
#if !SONAR_TEST_RAYS
    CHECK_EQ(before, SL_ERROR_UNSUPPORTED);
    CHECK(!rays_feature);
    return;
#else
    REQUIRE_EQ(before, SL_ERROR_NOT_FOUND);
    CHECK(rays_feature);
#endif

    scene.submit(-0.5f);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

    // Down onto the floor's first triangle, (-1, -1), (1, -1), (1, 1) in x and z: 0.3, 0.25 is at 0.025 of the second
    // corner's way and 0.625 of the third's.
    REQUIRE_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK(near(hit.t, 5.5f));
    CHECK_EQ(hit.draw, 0u);
    CHECK_EQ(hit.primitive, 0u);
    CHECK_EQ(hit.mask, SL_RAY_MASK_WORLD);
    CHECK(near(hit.barycentrics[0], 0.025f));
    CHECK(near(hit.barycentrics[1], 0.625f));
    // Its second triangle, past the diagonal.
    const sl_ray second = ray(0.25f, 5.0f, 0.3f, 0.0f, -1.0f, 0.0f);
    REQUIRE_EQ(sl_render_trace_rays(&second, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK_EQ(hit.primitive, 1u);
    // Masks that leave the floor out, a ray away from it, one off its side and one ending short of it miss.
    REQUIRE_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_CHARACTER | SL_RAY_MASK_BLENDED, &hit), SL_OK);
    CHECK_EQ(hit.t, -1.0f);
    sl_ray misses[3] = {ray(0.3f, 5.0f, 0.25f, 0.0f, 1.0f, 0.0f), ray(1.5f, 5.0f, 0.0f, 0.0f, -1.0f, 0.0f), down};
    misses[2].t_max = 5.0f;
    sl_ray_hit missed[3];
    REQUIRE_EQ(sl_render_trace_rays(misses, 3, 0xFFu, missed), SL_OK);
    for (const sl_ray_hit& h : missed)
        CHECK_EQ(h.t, -1.0f);

    // Across the panels from the right: the cut-out one at 2 units, the blended one behind it at 8, each by its mask.
    const sl_ray across = ray(5.0f, 0.2f, 0.1f, -1.0f, 0.0f, 0.0f);
    REQUIRE_EQ(sl_render_trace_rays(&across, 1, SL_RAY_MASK_CUTOUT | SL_RAY_MASK_BLENDED, &hit), SL_OK);
    CHECK(near(hit.t, 2.0f));
    CHECK_EQ(hit.draw, 1u);
    CHECK_EQ(hit.mask, SL_RAY_MASK_CUTOUT);
    REQUIRE_EQ(sl_render_trace_rays(&across, 1, SL_RAY_MASK_BLENDED, &hit), SL_OK);
    CHECK(near(hit.t, 8.0f));
    CHECK_EQ(hit.draw, 2u);
    CHECK_EQ(hit.mask, SL_RAY_MASK_BLENDED);
    REQUIRE_EQ(sl_render_trace_rays(&across, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK_EQ(hit.t, -1.0f);

    // The floor moved down a unit: the present halfway between the frames has it halfway, the next at its new place.
    scene.submit(-1.5f);
    REQUIRE_EQ(sl_render_present(0.5f), SL_OK);
    REQUIRE_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK(near(hit.t, 6.0f));
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    REQUIRE_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK(near(hit.t, 6.5f));

    // Many rays in one call, more than one group: a grid down onto the floor, every one a hit at 6.5.
    constexpr uint32_t grid = 16;
    sl_ray rays[grid * grid];
    sl_ray_hit hits[grid * grid];
    for (uint32_t z = 0; z < grid; ++z)
        for (uint32_t x = 0; x < grid; ++x)
            rays[z * grid + x] = ray(-0.9f + 1.8f * static_cast<float>(x) / (grid - 1), 5.0f,
                                     -0.9f + 1.8f * static_cast<float>(z) / (grid - 1), 0.0f, -1.0f, 0.0f);
    REQUIRE_EQ(sl_render_trace_rays(rays, grid * grid, SL_RAY_MASK_WORLD, hits), SL_OK);
    for (const sl_ray_hit& h : hits) {
        CHECK(near(h.t, 6.5f));
        CHECK_EQ(h.draw, 0u);
    }

    // What the call refuses: NULL with a count, a value not finite, t_min below 0 or above t_max; no rays are fine.
    CHECK_EQ(sl_render_trace_rays(nullptr, 1, 0xFFu, &hit), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_trace_rays(&down, 1, 0xFFu, nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_ray bad = down;
    bad.origin[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK_EQ(sl_render_trace_rays(&bad, 1, 0xFFu, &hit), SL_ERROR_INVALID_ARGUMENT);
    bad = down;
    bad.t_min = -1.0f;
    CHECK_EQ(sl_render_trace_rays(&bad, 1, 0xFFu, &hit), SL_ERROR_INVALID_ARGUMENT);
    bad = down;
    bad.t_min = 200.0f;
    CHECK_EQ(sl_render_trace_rays(&bad, 1, 0xFFu, &hit), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_render_trace_rays(nullptr, 0, 0xFFu, nullptr), SL_OK);
}

TEST_CASE("gpu: the scene's ray structures of skinned meshes") {
    Library library;
    Skinned scene;
#if !SONAR_TEST_RAYS
    sl_ray_hit hit{};
    const sl_ray down = ray(0.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f);
    CHECK_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_CHARACTER, &hit), SL_ERROR_UNSUPPORTED);
#else
    // Down onto each quad at x = 0.3 of it, from height 5.
    const sl_ray rays[3] = {ray(0.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f), ray(4.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f),
                            ray(-3.7f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f)};
    const float share[3] = {0.65f, 0.52f, 0.325f};
    const auto check = [&](float a, float b) {
        sl_ray_hit hits[3];
        REQUIRE_EQ(sl_render_trace_rays(rays, 3, SL_RAY_MASK_CHARACTER, hits), SL_OK);
        for (uint32_t i = 0; i < 3; ++i) {
            CHECK_NEAR(hits[i].t, 5.0f - (a + share[i] * (b - a)), 1e-3f);
            CHECK_EQ(hits[i].draw, i);
            CHECK_EQ(hits[i].mask, SL_RAY_MASK_CHARACTER);
        }
    };

    // Flat, then bent by joint 1 a unit below joint 0.
    scene.submit(-0.5f, -0.5f);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(-0.5f, -0.5f);
    scene.submit(-0.5f, -1.5f);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(-0.5f, -1.5f);
    // The world's mask misses them.
    sl_ray_hit hit{};
    REQUIRE_EQ(sl_render_trace_rays(rays, 1, SL_RAY_MASK_WORLD, &hit), SL_OK);
    CHECK_EQ(hit.t, -1.0f);

    // Past the refits a bottom level takes before it is built afresh, joint 1 going up and down: each present's
    // structures where its transforms put the quads.
    for (uint32_t i = 0; i < 130; ++i) {
        const float b = -1.5f + 0.02f * static_cast<float>(i % 50);
        scene.submit(-0.5f, b);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        if (i % 13 == 0)
            check(-0.5f, b);
    }
    // Raised as a whole: both joints up, flat at 1.
    scene.submit(1.0f, 1.0f);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(1.0f, 1.0f);
#endif
}

TEST_CASE("gpu: the scene's ray structures of morphed meshes") {
    Library library;
    Morphed scene;
#if !SONAR_TEST_RAYS
    sl_ray_hit hit{};
    const sl_ray down = ray(0.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f);
    CHECK_EQ(sl_render_trace_rays(&down, 1, SL_RAY_MASK_CHARACTER, &hit), SL_ERROR_UNSUPPORTED);
#else
    // Down onto each quad at x = 0.3 of it, from height 5: its far corners' share there is 0.65, and joint 1's 0, 0.65
    // and 0.325.
    const sl_ray rays[3] = {ray(0.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f), ray(4.3f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f),
                            ray(-3.7f, 5.0f, 0.25f, 0.0f, -1.0f, 0.0f)};
    const float share[3] = {0.0f, 0.65f, 0.325f};
    const auto check = [&](float a, float b, float weight, uint32_t count = 3) {
        sl_ray_hit hits[3];
        REQUIRE_EQ(sl_render_trace_rays(rays, count, SL_RAY_MASK_CHARACTER, hits), SL_OK);
        for (uint32_t i = 0; i < count; ++i) {
            CHECK_NEAR(hits[i].t, 5.0f - (a + share[i] * (b - a) + 0.65f * 2.0f * weight), 1e-3f);
            CHECK_EQ(hits[i].draw, i);
        }
    };

    // Unweighted, then at 0, a half and whole, then bent by joint 1 and raised.
    for (const float weight : {0.0f, 0.5f, 1.0f}) {
        scene.submit(-0.5f, -0.5f, weight);
        REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
        check(-0.5f, -0.5f, weight);
    }
    scene.submit(-0.5f, -0.5f, 1.0f, false);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(-0.5f, -0.5f, 0.0f);
    scene.submit(-0.5f, -1.5f, 0.5f);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(-0.5f, -1.5f, 0.5f);
    // The quad without joints alone, its frame without a skinned draw: raised all the same.
    scene.submit(0.5f, 0.5f, 1.0f, true, true);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);
    check(0.5f, 0.5f, 1.0f, 1);
#endif
}

TEST_CASE("gpu: Stage 3C emissive effect crossed-quad proxy hits all 3 axes on BLENDED and never casts shadows") {
    sl_init_desc init{};
    init.app_name = "gpu-ray-effect-proxy-test";
    init.log_level = SL_LOG_ERROR;
    init.flags = SL_INIT_NO_LOG_FILE;
    REQUIRE_EQ(sl_init(&init), SL_OK);
    sl_render_desc desc{};
    desc.sink = SL_RENDER_SINK_GPU;
    desc.width = desc.height = size;
    desc.flags = SL_RENDER_RAY_SCENE;
    desc.lighting = SL_LIGHTING_IMPROVED_EFFECTS | SL_LIGHTING_ADDED;
    desc.reflections = SL_REFLECTIONS_RAYS;
    desc.pipeline_cache = "";
    REQUIRE_EQ(sl_render_init(&desc), SL_OK);

#if SONAR_TEST_RAYS
    sl_material_desc md{};
    md.blend = SL_BLEND_ADD;
    md.cull = SL_CULL_NONE;
    md.flags = SL_MATERIAL_NO_DEPTH_WRITE;
    const sl_material add_mat = sl_material_create(&md);
    REQUIRE(add_mat.id != 0);

    static const float verts[6][3] = {
        {-1.0f, -1.0f, 0.0f}, {1.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 0.0f},
        {-1.0f, -1.0f, 0.0f}, {1.0f, 1.0f, 0.0f},  {-1.0f, 1.0f, 0.0f},
    };
    static const sl_vertex_attribute pos = {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0};

    sl_frame* f = sl_frame_begin();
    REQUIRE(f != nullptr);
    sl_view_desc main{};
    main.id = 1;
    main.camera.view = translation(0.0f, -1.0f, -8.0f);
    sl_mat44 projection{};
    projection.m[0][0] = 1.7f;
    projection.m[1][1] = 1.7f;
    projection.m[2][2] = -1.01f;
    projection.m[2][3] = -0.101f;
    projection.m[3][2] = -1.0f;
    main.camera.projection = projection;
    main.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
    main.clear_depth = 1.0f;
    main.anchor = SL_ANCHOR_CENTER;
    const sl_view v = sl_frame_view(f, &main);
    REQUIRE(v.id != 0);

    sl_mesh_desc fmd{};
    fmd.primitive = SL_PRIMITIVE_TRIANGLES;
    fmd.vertex_count = 6;
    fmd.vertex_stride = 12;
    fmd.attributes = &pos;
    fmd.attribute_count = 1;
    fmd.vertices = verts;
    const sl_mesh fmesh = sl_frame_mesh(f, SL_ID(9, 1), &fmd);
    REQUIRE(fmesh.id != 0);

    const sl_mat34 at = translation(2.0f, 3.0f, -4.0f);
    const sl_xform xf = sl_xform_set(f, SL_ID(9, 2), &at, 0);
    sl_draw_desc d{};
    d.mesh = fmesh;
    d.range = {0, 6};
    d.material = add_mat;
    d.xforms = &xf;
    d.xform_count = 1;
    d.color = {1.0f, 0.45f, 0.05f, 1.0f};
    d.cls = SL_DRAW_CLASS_EFFECT;
    REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
    REQUIRE_EQ(sl_frame_submit(f), SL_OK);
    REQUIRE_EQ(sl_render_present(1.0f), SL_OK);

    // Trace rays along all 3 orthogonal axes toward (2, 3, -4): even though the original frame mesh was a flat XY
    // quad (edge-on to -X and -Y rays!), the 3-plane crossed-quad proxy is hit cleanly from every axis on BLENDED.
    const sl_ray rays[3] = {
        ray(2.0f, 3.0f, 1.0f, 0.0f, 0.0f, -1.0f),  // along -Z (hits XY plane at z = -4, t = 5)
        ray(7.0f, 3.0f, -4.0f, -1.0f, 0.0f, 0.0f), // along -X (hits YZ plane at x = 2, t = 5)
        ray(2.0f, 8.0f, -4.0f, 0.0f, -1.0f, 0.0f), // along -Y (hits XZ plane at y = 3, t = 5)
    };
    sl_ray_hit hits[3]{};
    REQUIRE_EQ(sl_render_trace_rays(rays, 3, SL_RAY_MASK_BLENDED, hits), SL_OK);
    for (uint32_t i = 0; i < 3; ++i) {
        CHECK_NEAR(hits[i].t, 5.0f, 1e-2f);
        CHECK_EQ(hits[i].draw, 0u);
        CHECK_EQ(hits[i].mask, SL_RAY_MASK_BLENDED);
    }
    // Shadow and occlusion ray masks MUST miss every effect proxy (0 rectangular shadows!).
    sl_ray_hit sh[3]{};
    REQUIRE_EQ(sl_render_trace_rays(rays, 3, SL_RAY_MASK_CASTS_SHADOWS | SL_RAY_MASK_OCCLUDES, sh), SL_OK);
    for (uint32_t i = 0; i < 3; ++i)
        CHECK_EQ(sh[i].t, -1.0f);
#endif
    sl_shutdown();
}
