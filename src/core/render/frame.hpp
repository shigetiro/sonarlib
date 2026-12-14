// SPDX-License-Identifier: GPL-3.0-or-later
// A frame's storage (render.h, Recording): what the game recorded, and what submission derives from it for the
// presenter.
//
// Every array is sized at init to the descriptor's capacities and never grows; begin() only resets counts. The
// game thread writes a frame while it records and submits it, and then a worker derives the rest (render.hpp,
// Preparation). From then on, until the slot is free again, the frame is read-only: the presenter and the sink
// read it, nobody writes it.
#pragma once

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/math.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sonar::render {

// An enum from C, read as its bits: C may store any int in it, which C++ must not load as the enum.
template <class E>
uint32_t raw(const E& value) {
    static_assert(sizeof(E) == sizeof(uint32_t));
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// Frames a renderer holds (render.hpp, Frames).
// Low-RAM legacy consoles (Dreamcast: 16 MB stock main RAM) use a 2-slot direct-present ring (1 recording + 1
// presenting) with zero frame-interpolation buffers, saving >1.1 MiB of main RAM and per-frame matrix decomposition
// CPU so heavy 3D areas (Principal's Office, Pioneer 2, Forest) run with zero OOMs.
#if defined(SONAR_TARGET_DREAMCAST) || defined(__DREAMCAST__)
constexpr uint32_t frame_slots = 2;
#else
constexpr uint32_t frame_slots = 5;
#endif

// The per-frame capacities, from sl_render_desc with defaults applied.
struct Capacities {
    uint32_t views = 16;
    uint32_t draws = 4096;
    uint32_t xforms = 4096;
    uint32_t xform_refs = 8192;
    uint32_t texture_refs = 4096;
    uint32_t snaps = 256;
    uint32_t copies = 64;
    uint32_t owner_depth = 16;
    uint32_t frame_meshes = 256;
    uint32_t frame_mesh_bytes = 1u << 20;
    uint32_t lights = 256;
    uint32_t light_refs = 8192;
    uint32_t morph_weights = 4096;
};

// Where each frame mesh's data starts in the frame's mesh_data: vertices, then indices, each at a multiple of this.
constexpr uint32_t frame_mesh_alignment = 16;

// A particle set's records are its vertices, which the GPU sink reads as they are (gpu_sink.cpp).
static_assert(sizeof(sl_particle) == 48 && offsetof(sl_particle, position) == 8 &&
              offsetof(sl_particle, rotation) == 20 && offsetof(sl_particle, size) == 24 &&
              offsetof(sl_particle, color) == 32);

// The presenter's blends of a transform between ticks (resolve.cpp): element by element; and translation and scale
// lerped, rotation slerped between their blend_rotations.
sl_mat34 lerp_elements(const sl_mat34& a, const sl_mat34& b, float t);
Mat34 blend_trs(const Trs& a, const Trs& b, float t);
// blend_trs's transform before it is composed.
Trs mix_trs(const Trs& a, const Trs& b, float t);

// A looping motion that restarted at a pair and was played forward, shown in parts (Renderer::judge_phase): from the
// previous pose it goes on at its step before up to the loop's last key, at alpha s1, holds that pose, and from s2 it
// comes from the current pose less the step before, up to the current pose. x1 is the previous pose moved on by the
// step before, x2 the current pose moved back by it; 0 <= s1 <= s2 <= 1.
struct Restart {
    float s1, s2;
    Trs x1, x2;
};

// The poses a restart blends between at alpha t, by its part: up to s1 from a, the previous frame's, toward x1; the
// pose at s1 held until s2; then from x2 to b, the current frame's. blend_restart blends them at t.
struct RestartEnds {
    Trs from, to;
};
RestartEnds restart_ends(const Restart& r, const Trs& a, const Trs& b, float t);
// The part of a restart alpha t shows: 0 up to s1, 1 to s2, 2 after.
constexpr uint32_t restart_part(const Restart& r, float t) { return t <= r.s1 ? 0u : t < r.s2 ? 1u : 2u; }
Mat34 blend_restart(const Restart& r, const Trs& a, const Trs& b, float t);

struct XformRecord {
    sl_mat34 world;
    uint64_t id; // 0: none
    uint32_t flags;
    uint32_t root; // a joint's root transform, as its handle; 0: blends in world space
};

// A transform's place in a looping motion (sl_xform_set_phase): the motion's frame and its loop's length in frames.
struct XformPhase {
    float at;
    float period; // 0: none
};

// An id and the transform that has it, for matching by merge-join.
struct IdIndex {
    uint64_t id;
    uint32_t index;
};

struct OwnerEntry {
    uint64_t owner;         // the value its ids are made of (Renderer::owner_now)
    uint32_t next;          // the next ordinal for an id-0 transform
    uint32_t next_mesh;     // and for an id-0 frame mesh
    uint32_t next_instance; // and for an id-0 instance
    uint32_t plain;         // 1 + the depth of the innermost plain owner at or below it, which ids id-0 items; 0: none
    uint32_t first_draw;    // the frame's draw count at its begin
};

// The draws recorded between an owner's begin and its end, as indices in draws, kept at its end when there are any:
// an inner owner's before the one around it.
struct OwnerSpan {
    uint64_t owner; // OwnerEntry::owner
    uint32_t first;
    uint32_t end;
};

// The instance that recorded a draw (sl_frame_instance), and which of its model's sections the draw is: all 0 for a
// plain draw, its highest_joint mesh_joints.
struct DrawInstance {
    static constexpr uint32_t mesh_joints = UINT32_MAX;
    uint64_t id;       // the instance's; 0: none
    uint32_t model;    // its model's handle
    uint32_t section;  // the section's index in the model
    uint32_t instance; // the frame's instances counted from 1, which tells two instances of one id apart
    // The highest joint the draw's vertices name, for a model's section drawn from its own mesh: its range's
    // (Model::highest_joints); mesh_joints for any other draw, whose mesh's highest joint counts (Mesh::highest_joint).
    uint32_t highest_joint = mesh_joints;
};

// A draw of an instance with an id, for matching by merge-join: its instance's id, model and section, then the draw.
struct InstanceKey {
    uint64_t id;
    uint32_t model;
    uint32_t section;
    uint32_t draw;
    uint32_t repeated; // 1: the id is given to more than one instance of the frame, so it matches nothing
};

// Improved-effects shader archetype for blended non-depth-writing effects (SL_LIGHTING_IMPROVED_EFFECTS).
enum EffectFx : uint8_t {
    effect_fx_none = 0,
    effect_fx_emissive = 1,   // textured additive/glowing effects: fire, spells, explosions, runes, photon blades
    effect_fx_volumetric = 2, // textured translucent/subtractive effects: smoke, dust, mist, frost, dark magic
    effect_fx_streak = 3,     // untextured streaks/trails/lines: rain, sword trails, lightning, energy lines
};

// A draw's class as the scene's classes found it (classes.hpp), while they are wanted.
struct DrawClass {
    uint8_t cls;    // sl_draw_class
    uint8_t reason; // ClassReason
    uint8_t rough;  // a reflective one's step of roughness (reflect_roughness), 0 for any other
    uint8_t plane;  // 1: a reflective one with a plane to mirror (classes.cpp); 0: any other, which reads the screen
    uint32_t flags; // SL_DRAW_*: STATIC to REFLECTIVE found, ORDER_INDEPENDENT the draw's
    uint32_t rule;  // the rule's index + 1 in the rules loaded; 0: none
    // A reflective one's strength, 0 to 1, the share of its Fresnel's reflection it takes (classes.cpp, the gloss its
    // own data gives), and its Fresnel reflectance; 0 for any other.
    float strength;
    float f0;
    // 1: it stops the rays toward the added lights (SL_RAY_MASK_OCCLUDES), as an opaque draw of the world or a
    // character that writes depth, prelit or not, does where no rule file says it casts nothing; or it casts
    // (SL_DRAW_CASTS_SHADOWS). 0 for any other.
    uint8_t occludes;
    // 1: a flat cut-out of the world laid on a flat solid part of it (classes.cpp), which rays pass: its marks would
    // shadow the surface it lies on, which stops them itself. 0 for any other.
    uint8_t layer;
    // 1: casts via shadow_target (characters and elevated/long-travel moving world objects like aerial ships) so
    // overhead domes/ribs never discard their shadows and sky lighting keeps them casting. 0 for ground world casters.
    uint8_t sky_casts;
    // 1: non-floor-flat blended depth-tested non-depth-writing effect draw eligible for soft-particle depth fade.
    uint8_t soft_particle;
    // EffectFx archetype when SL_LIGHTING_IMPROVED_EFFECTS is active; 0 otherwise.
    uint8_t effect_fx;
    // Assumed billboard half-thickness (0.5 * world quad size) for Stage 3 soft fade & thickness shadow integration.
    float effect_radius;
    // The added lights' highlight on it (material_lowering.cpp, ChannelLighting::add_lights), while lights are
    // wanted, or, of a reflective one, reflections: its roughness, then its Fresnel reflectance at normal incidence in
    // red, green and blue, in 255ths (classes.cpp); all 0 for none, which the shaders take as a surface of no metal
    // at specular_roughness. A reflective one without a plane reflects at its roughness (reflective_roughness).
    uint8_t shine[4];
};

// A light's color packed as light_color_set | 0xRRGGBB; 0 for none.
constexpr uint32_t light_color_set = 1u << 24;

// The lights a frame's draws give that it keeps: the brightest at the camera. And the most a frame records by
// sl_frame_scene_light.
constexpr uint32_t max_given_lights = 256;

// The owners a frame's lights may light alone (SL_SCENE_LIGHT_OWNER_ONLY): each takes a tag from 1, its lights a
// header in each view (lights.hpp).
constexpr uint32_t max_light_owners = 15;

// An added light's kind, as the fragment programs read it (lights.hpp, PlacedLight::kind).
enum class LightKind : uint8_t {
    // A light that moves, an effect's, a spell's, an item's: it adds to every receiver in full.
    moving = 0,
    // A fixed one, a map's lamp: its maker may have baked its light into the colors of the prelit surfaces around it,
    // and it adds to those by how lit they are.
    fixed = 1,
    // The console's own, a positional light of GX's (sl_frame_light) that the draws' vertex lighting gave their lit
    // channels already: it adds to the prelit surfaces alone.
    console = 2,
};

// A light a frame gives, while the GPU sink adds lights (lights.hpp): a draw's glow (SL_DRAW_GIVES_LIGHT), a kit's
// light of the scene (sl_frame_scene_light) or the console's positional light a draw binds.
struct FrameLight {
    uint32_t draw;   // the draw it comes from, as an index in draws; UINT32_MAX for a kit's light of the scene
    uint32_t xform;  // the transform it moves with, as an index in xforms; UINT32_MAX for none, the identity
    float center[3]; // its place in that transform's space
    float reach;     // in the world's units
    float color[3];  // linear light, its intensity in it
    // How much of a full light it is, 0 to 1, by its glow's area against its reach: lights merged sum theirs
    // (merge_lights), so many sparks together light as a whole glow would.
    float coverage = 1.0f;
    LightKind kind = LightKind::moving;
    uint32_t view = 0;  // its view, as an index in views: its place is in that view's world
    float score = 0.0f; // the classes' sort's: how bright it is at its view's camera
    // The owner whose draws it lights alone, as its tag (sl_frame::draw_light_owners), 1 to max_light_owners; 0: all.
    uint32_t owner = 0;
    // The radius of what gives it, in the world's units: a glow's the sphere around it, half its box's diagonal, an
    // area light's, which a ray toward it stops short of (lights.hpp, PlacedLight::size); 0 for a kit's light of the
    // scene or the console's.
    float size = 0.0f;
    // How far it has come in, or is left of it once gone, 0 to 1, by the last frame's lights (classes.cpp,
    // fade_lights); its color is times it once the classes have sorted the frame's lights.
    float fade = 1.0f;
    // 1: temporally smoothed emissive effect cluster (already clustered and smoothed in classes.cpp).
    uint8_t effect_cluster = 0;
};

// A light of the scene a kit gives (sl_frame_scene_light), as recorded: its transform as an index in xforms,
// UINT32_MAX for none, its view as an index in views, and, where its flags have SL_SCENE_LIGHT_OWNER_ONLY, the owner
// whose draws it lights alone (OwnerEntry::owner).
struct SceneLight {
    uint32_t xform;
    uint32_t view;
    float position[3];
    float radius;
    float color[3];
    uint32_t flags;
    uint64_t owner;
};

// Maximum number of dynamic emissive effect crossed-quad proxies added to the RT reflection TLAS per frame.
constexpr uint32_t max_effect_reflectors = 64;

// A dynamic emissive effect piece (flame, lightning bolt, spark cluster, blade trail) emitted as a reflection-only
// 3-plane crossed-quad proxy in RayScene (SL_RAY_MASK_BLENDED only; strictly excluded from shadow and occlusion rays).
struct FrameEffectReflector {
    uint32_t draw;   // originating draw index in current frame
    uint32_t view;   // world view index (SL_VIEW_OVER_SCENE remapped into its primary 3D scene view)
    float center[3]; // world-space center
    float half[3];   // world-space positive half-extents (enlarged on flat axes so rays never hit edge-on)
    uint32_t color;  // RGBA8 (red in low byte, matching hit_rgba8) emissive color & alpha (untextured fallback)
    uint32_t tint;   // RGBA8 (red in low byte) draw/vertex tint applied when sampling sprite texture copy
    uint8_t src_one; // 1 for ONE+ONE additive, 0 for SRC_ALPHA+ONE
    uint8_t has_tex; // 1 when draw binds a texture
    float score;     // camera-proximity emission priority for top-K selection
};

// The reflective pieces a frame keeps: the nearest planes come from a few draws each, of up to 32 pieces.
constexpr uint32_t max_reflectors = 1024;

// A piece of a reflective draw's plane (SL_DRAW_REFLECTIVE, reflections.hpp), while the GPU sink draws reflections:
// one for each of its range's pieces (ReflectPiece), or one for the whole range where its triangles cannot be read.
struct FrameReflector {
    uint32_t draw;   // its draw's index
    uint32_t xform;  // its draw's first transform, as an index in xforms; UINT32_MAX for none, the identity
    float center[3]; // its plane's point: its piece's box's center at the range's level (MeshShape::level), mesh units
    float largest;   // the range's box's largest side, in the world's units
    uint8_t axis;    // the range's box's thinnest axis, the plane's normal in the mesh's units: 0 to 2
    float f0;        // its Fresnel reflectance: water's, or a polished surface's (reflections.hpp)
    float area;      // its piece's area across the axis, in the mesh's units; the whole range's box's largest side
                     // squared, in the mesh's units, where its triangles cannot be read
    float side;      // its piece's box's largest side, in the mesh's units
    uint8_t sharp = 0; // 1: sharp water or mirror (rough == 0), prioritized for the planar mirror over rough floors
};

constexpr uint32_t max_shadow_casters = 256;

// An owner's draws of characters that cast shadows, by the box around them in the world, as a sphere: what the first
// cascade fits to (shadows.hpp, first_split), while the GPU sink draws shadows.
struct FrameCaster {
    float center[3];
    float radius;
    uint64_t owner; // its draws' owner (owner_prefix of their transform's id), the same while it lives; 0: none
};

} // namespace sonar::render

struct sl_frame {
    uint32_t slot = 0; // its index among the renderer's frame_slots, from init

    // ---- Recorded ----
    uint64_t serial = 0; // from 1, in begin order
    // The generation bits of the frame's view, transform and light handles, 1 to 4095 from its serial, so a handle
    // of one of the 4094 frames before is refused (frame_number).
    uint32_t tag = 0;
    uint64_t sim_ns = UINT64_MAX; // the latest tick's simulation time at submit; UINT64_MAX: no runtime ticked
    uint32_t view_count = 0;
    uint32_t xform_count = 0;
    uint32_t draw_count = 0;
    uint32_t ref_count = 0;
    uint32_t texture_ref_count = 0;
    uint32_t snap_count = 0;
    uint32_t owner_snap_count = 0;
    uint32_t forget_count = 0;
    uint32_t copy_count = 0;
    uint32_t light_count = 0;
    uint32_t light_ref_count = 0;
    uint32_t scene_light_count = 0;  // of scene_lights
    uint32_t mesh_count = 0;         // frame meshes
    uint32_t mesh_data_bytes = 0;    // of mesh_data
    uint32_t instance_count = 0;     // sl_frame_instance calls recorded
    uint32_t instance_draws = 0;     // draws they recorded
    uint32_t normal_count = 0;       // transforms given a normal matrix (sl_xform_set_normal)
    uint32_t phase_count = 0;        // transforms given a motion phase (sl_xform_set_phase)
    uint32_t morph_weight_count = 0; // of morph_weights
    bool snap_all = false;
    sonar::Vector<sl_view_desc> views;
    sonar::Vector<uint8_t> cut; // per view: sl_view_snap
    sonar::Vector<sonar::render::XformRecord> xforms;
    // Per transform: its normal matrix, valid where has_normal is 1, which recording it sets to 0.
    sonar::Vector<sl_mat34> normals;
    sonar::Vector<uint8_t> has_normal;
    // Per transform: its place in a looping motion, a period of 0 for none, which recording it sets.
    sonar::Vector<sonar::render::XformPhase> phases;
    // desc.xforms points into refs, desc.texture_xforms into refs just after them, desc.textures into texture_refs,
    // desc.lights into light_refs, desc.combiner_params into deduplicated entries of combiner_params, and
    // desc.morph_weights into morph_weights, an instance's draws sharing its weights.
    sonar::Vector<sl_resolved_draw> draws;
    sonar::Vector<sl_combiner_params> combiner_params;
    uint32_t combiner_param_count = 0;
    // Per draw: the label current when it was recorded (sl_frame_label), for captures alone.
    sonar::Vector<uint64_t> labels;
    uint64_t label = 0; // the current label; 0 at begin
    // Per draw: 1 where it was recorded unseen (sl_frame_unseen), which the view's own pass leaves out; any_unseen,
    // whether any draw of the frame was.
    sonar::Vector<uint8_t> unseen;
    uint8_t unseen_mark = 0; // the current mark: 1 unseen, 2 unseen for the light alone (sl_frame_unseen_light)
    bool any_unseen = false;
    uint32_t light_only_draws = 0;                             // the draws recorded under the mark 2
    sonar::Vector<sonar::render::DrawInstance> draw_instances; // per draw
    sonar::Vector<sl_xform> refs;
    sonar::Vector<sl_texture_binding> texture_refs;
    sonar::Vector<sl_copy_desc> copies;
    sonar::Vector<sl_light_desc> lights;
    sonar::Vector<sl_light> light_refs;
    sonar::Vector<sonar::render::SceneLight> scene_lights; // max_given_lights, from sl_frame_scene_light
    sonar::Vector<float> morph_weights;
    sonar::Vector<uint64_t> snaps;       // ids, as sl_xform_snap gave them
    sonar::Vector<uint64_t> owner_snaps; // owner prefixes (the id >> 24), from sl_owner_snap
    sonar::Vector<uint64_t> forgets;     // owner prefixes, from sl_owner_forget before submit
    // The frame's own meshes (sl_frame_mesh), each with its id. mesh_descs[i].attributes points at
    // mesh_attributes[i * SL_MESH_MAX_ATTRIBUTES], its data into mesh_data; its debug_name is NULL.
    sonar::Vector<sl_mesh_desc> mesh_descs;
    sonar::Vector<sl_vertex_attribute> mesh_attributes;
    sonar::Vector<uint64_t> mesh_ids; // 0: none
    sonar::Vector<uint8_t> mesh_data;
    // Per frame mesh, 1 where a draw marked SL_DRAW_SMOOTH_2D draws it: the presenter matches it only while smooth
    // motion is on (resolve.cpp, match()).
    sonar::Vector<uint8_t> mesh_smooth;
    // The smooth motion the latest present's match took when the frame was submitted: with it, the GPU sink blends
    // the marked frame meshes' colors as well as their positions (gpu_sink.cpp, mirror_frame_meshes()).
    bool smooth_2d = false;
    // The draw-distance factor active when this frame was recorded (window_draw_distance()): a change triggers a full
    // environment-probe refresh when the frame is presented.
    float draw_distance = 1.0f;

    // Owners while recording.
    sonar::Vector<sonar::render::OwnerEntry> owners;
    uint32_t owner_depth = 0;
    sonar::Vector<sonar::render::OwnerSpan> owner_spans; // max_draws
    uint32_t owner_span_count = 0;
    uint32_t owner_underflows = 0; // sl_owner_end without a begin
    uint32_t owner_overflows = 0;  // sl_owner_begin past max_owner_depth

    // ---- Derived at submit: by the sink (draw_ok, copy_ok, hash, problems), then by a worker (the rest) ----
    sonar::Vector<sonar::Trs> trs;                // each transform decomposed
    sonar::Vector<sonar::Trs> local;              // each joint's transform relative to its root, decomposed
    sonar::Vector<uint8_t> snap_cause;            // sl_snap_cause from this frame alone; SL_SNAP_NONE when it may blend
    sonar::Vector<uint8_t> places;                // 1: places a draw in a perspective view, so may snap by distance
    sonar::Vector<sonar::render::IdIndex> sorted; // transforms with an id, by id then index
    uint32_t sorted_count = 0;
    sonar::Vector<uint8_t> mesh_snap_cause;            // per frame mesh, as snap_cause
    sonar::Vector<sonar::render::IdIndex> mesh_sorted; // frame meshes with an id, as sorted
    uint32_t mesh_sorted_count = 0;
    // Each particle set's particles by id then index, at mesh_particles[i] for set i: its particles' indices in the
    // set, those with id 0 first.
    sonar::Vector<uint32_t> mesh_particles;
    sonar::Vector<sonar::render::IdIndex> particle_sorted;
    // The draws whose first transform each transform is, in recorded order: xform_draw[x] is the first and
    // next_draw[d] the one after d, UINT32_MAX ending the list. Draws match the previous frame's through them, except
    // those of instances with an id, which match through instance_sorted, by instance id, model and section.
    sonar::Vector<uint32_t> xform_draw;
    sonar::Vector<uint32_t> next_draw;
    sonar::Vector<sonar::render::InstanceKey> instance_sorted;
    uint32_t instance_sorted_count = 0;
    // The order sinks draw in: draw indices, each view's in turn. view_first[v] is view v's first, and
    // view_first[view_count] one past the last. Each run of order-independent draws is grouped by material and
    // textures, and within a group draws that differ only in their transforms and anchor are next to each other, as a
    // batch, its draws all the HUD's (SL_DRAW_CLASS_HUD) or none while the frame is classed, and all unseen or none
    // (sl_frame_unseen), a state's seen draws first; batch[k] is the length of the batch at position k, 1 for any
    // other draw, and is set only at a batch's first position.
    sonar::Vector<uint32_t> order;
    sonar::Vector<uint32_t> batch;
    sonar::Vector<uint32_t> view_first;
    sonar::Vector<sonar::render::IdIndex> draw_keys; // while ordering: each draw's sort key
    sonar::Vector<uint8_t> draw_ok; // per draw, from the sink: its mesh, material, textures and range passed the checks
    // Per draw while the scene's classes are wanted, after the sink's checks: their class, flags and reason (the
    // draws of a hidden class then refused in draw_ok); empty, its memory freed, while they are not.
    sonar::Vector<sonar::render::DrawClass> classes;
    // While the GPU sink adds lights (SL_LIGHTING_ADDED), after the classes: the lights the frame gives (FrameLight),
    // the 256 brightest at their views' cameras, then by draw; empty otherwise.
    sonar::Vector<sonar::render::FrameLight> given_lights;
    // With them, per draw where any of those lights its owner's draws alone (FrameLight::owner): the tag of the
    // innermost such owner it was recorded in, 0 for none; empty when none does. light_owner_count is how many tags
    // there are.
    sonar::Vector<uint8_t> draw_light_owners;
    uint32_t light_owner_count = 0;
    // While the GPU sink draws reflections (sl_render_set_reflections), after the classes: the reflective draws'
    // planes, the first max_reflectors in draw order; empty otherwise.
    sonar::Vector<sonar::render::FrameReflector> reflectors;
    // While improved effects and reflections are active: dynamic emissive effect pieces placed as reflection-only
    // crossed-quad proxies in the ray TLAS (SL_RAY_MASK_BLENDED only, excluded from shadow/occlusion rays).
    sonar::Vector<sonar::render::FrameEffectReflector> effect_reflectors;
    // While the GPU sink draws shadows (sl_render_set_shadows), after the classes: the casting characters of the views
    // of the world, an owner's draws together, the first max_shadow_casters by owner; empty otherwise.
    sonar::Vector<sonar::render::FrameCaster> shadow_casters;
    sonar::Vector<uint8_t> copy_ok; // per copy, from the sink: its texture and source passed the checks
    uint64_t hash = 0;
    uint32_t problems = 0;

    // Sizes every array; false when out of memory.
    bool allocate(const sonar::render::Capacities& caps);
    // Starts recording frame `serial`.
    void begin(uint64_t serial);
};

namespace sonar::render {

using Frame = sl_frame;

// A projection whose clip w does not depend on position, its last row (0, 0, 0, w): an orthographic view's, whose
// units are its own (a screen's, a layout's or a font's), not the world's.
inline bool orthographic(const sl_mat44& p) { return p.m[3][0] == 0.0f && p.m[3][1] == 0.0f && p.m[3][2] == 0.0f; }

// What two views with no id paired by their place must share (render.h, sl_view_desc::id): the target, whether the
// projection is orthographic, and SL_VIEW_2D.
inline uint64_t view_kind(const sl_view_desc& v) {
    return uint64_t{v.target} << 2 | (orthographic(v.camera.projection) ? 2u : 0u) | ((v.flags & SL_VIEW_2D) ? 1u : 0u);
}

// The prefix of every id SL_ID(owner, n) gives: bits 24 to 63.
constexpr uint64_t owner_prefix(uint64_t id) { return id >> 24; }

// Whether instance draw a comes before b by instance id, model and section, the order they match in.
constexpr bool instance_before(const InstanceKey& a, const InstanceKey& b) {
    if (a.id != b.id)
        return a.id < b.id;
    if (a.model != b.model)
        return a.model < b.model;
    return a.section < b.section;
}

// A frame mesh's handle is its index + 1 with generation 0, which no pooled handle has: resource lookups refuse it.
constexpr bool is_frame_mesh(uint32_t id) { return id != 0 && handle_generation(id) == 0; }

// What a mesh's ranges count: indices, or vertices for an unindexed mesh.
inline uint32_t element_count(const sl_mesh_desc& mesh) {
    return raw(mesh.index_format) == SL_INDEX_NONE ? mesh.vertex_count : mesh.index_count;
}

} // namespace sonar::render
