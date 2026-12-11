// SPDX-License-Identifier: GPL-3.0-or-later
// Dynamic shadows from the key light, on the CPU: the key light's choice, the cascades' fit to the first view of the
// world, and the matrices and block the GPU sink pushes for its casters and receivers. Apart from the sink so unit
// tests reach them.
//
// Threads: the free functions on any thread; a KeyLight on the thread that owns it, the sink's render thread.
#pragma once

#include "render/frame.hpp"

#include <sonar/render.h>

#include <cstddef>
#include <cstdint>

namespace sonar::render {

constexpr uint32_t max_cascades = 4;
constexpr uint32_t shadow_disc_taps = 16;

// A level's cascades and its maps' side in texels: 2 and 1,024 at low (1), 3 and 2,048 at medium (2), 4 and 4,096
// at high (3); 0 and 0 for off or a level past them.
uint32_t shadow_cascades(uint32_t level);
uint32_t shadow_map_size(uint32_t level);
// SL_SHADOWS_RAYS: no maps, rays toward the key light through the scene of rays.
constexpr uint32_t shadow_rays = 4;

// A light of the frame as the key's choice reads it.
struct KeyCandidate {
    uint64_t identity; // its transform's id; 0: none, so it never stays the key from one frame to the next
    float position[3]; // where its transform places it, in the world
    float color[3];    // 0 to 255
};

// The camera's place in the world, the view's far distance in the world's units, and the distance from the camera
// past which a light is far enough to be a candidate: 100 times the far distance. False for a view that is not a
// perspective one (lights.hpp, depth_range) or whose matrix cannot be inverted.
struct KeyReach {
    double camera[3];
    double far;
    double reach;
};
bool key_reach(const sl_view_desc& view, KeyReach& out);

// The least a key light rises from the camera, as the sine of its angle above the world's level, +Y being up: 0.2,
// about 12 degrees. The shadows of a light lower than that would streak across the floor.
constexpr double min_key_rise = 0.2;

// The key light: a light at least the reach from the camera, its color's luminance (0.2126, 0.7152, 0.0722) above 0,
// that rises at least min_key_rise from it, is a candidate, and the brightest candidate is the key, the first of
// equals. The key stays while it is a candidate, by its transform's identity or its direction when another object
// takes the same light, until another is 1.25 times brighter, and keeps a small hysteresis on rise so a light near
// min_key_rise does not flip between directional and sky shadows.
class KeyLight {
  public:
    // The key's index among the frame's lights, or UINT32_MAX when none is a candidate.
    uint32_t choose(const KeyCandidate* lights, uint32_t count, const KeyReach& reach);
    // Of the last choice, the brightest light at the reach, its luminance above 0, that rose too little to be a
    // candidate, the first of equals: a scene lit from its side or below, which the sky stands in for
    // (sky_share). UINT32_MAX for none.
    uint32_t level() const { return level_; }
    // Forgets the key, so the next choice takes the brightest.
    void reset() {
        identity_ = 0;
        has_dir_ = false;
        level_ = UINT32_MAX;
    }

  private:
    uint64_t identity_ = 0;
    double dir_[3] = {};
    bool has_dir_ = false;
    uint32_t level_ = UINT32_MAX;
};

// Where a scene's far lights all rise too little (KeyLight::level), the sky stands in for the key: a light straight
// down, the direction toward it +Y, so a character keeps the shadow it casts on the floor below it. Its shadow takes
// sky_share of the light the sky gives a receiver: the light from near the zenith, cosine weighted, that a caster
// above it blocks, without the horizon it leaves open.
constexpr double sky_share = 0.6;

// The shadows' filter radius in the world, a share of the radius of the caster the first cascade fits to
// (first_split): 1/18 under a key light (physical contact-hardened penumbra reach across all shadow-map levels);
// 0.45 under the sky, whose light comes from all of it above.
constexpr double key_penumbra = 1.0 / 20.0, sky_penumbra = 0.45;

// Where a key light throws a caster's shadow, for sl_render_get_shadow_throw, in the caster's radii: into way, from
// the caster's center the way the light travels, as far along it as the light takes to fall the caster's height,
// taken as its diameter, so its top's shadow lands there; the light's rise from the camera held to at least
// min_key_rise. Under the sky, whose light comes straight down, a diameter down. Returns the share of a radius the
// shadow spreads beside that way: under the sky its filter's (sky_penumbra), 0 under a key light.
double shadow_throw(const KeyCandidate& key, const KeyReach& reach, bool sky, double (&way)[3]);

// The filter's radius in the world for a caster's radius (first_split's, as blend_radius takes it) and maps size
// texels a side: under a key light key_penumbra of it at every level so higher map resolutions deliver smoother,
// better-resolved contact-hardened penumbras rather than harder stencil edges; under the sky sky_penumbra of it at
// every level, the spread of the sky's light. 0 for no maps (size 0).
double shadow_penumbra(double radius, bool sky, uint32_t size);

// The blocker map (gpu_sink.cpp, draw_shadows): after the cascades, the world that occludes but does not cast, a
// prelit floor, wall or ceiling, drawn once more in each cascade's projection into a layer of its own at full
// resolution (blocker_scale = 1) matching the shadow map texel-for-texel, both faces, keeping a fragment only beyond
// the nearest caster in the cascade's map: so each layer holds the nearest such surface past the nearest caster. Each
// shadowed tap checks the blocker map at its own coordinates along the receiver's tangent plane with a tight margin
// (blocker_margin texels), so solid roofs and overhangs block overhead casters cleanly while open-air floors, steps,
// curbs, walls, and characters never suffer half-resolution bleed or binary cutouts.
constexpr uint32_t blocker_scale = 1;
constexpr double blocker_margin = 0.75;
// The blocker map's rule at SL_SHADOWS_RAYS (ray_visibility): a ray from a receiver toward the key light that meets a
// caster is darkened by it only where the caster is no farther along it than the nearest occluder, caster or not, by
// this share of that occluder's distance: a prelit floor, wall or ceiling met first keeps the caster's light from the
// receiver, and a caster's face flush with the world's still meets it.
constexpr double ray_blocker_margin = 1.0 / 1024.0;

// The luminance of a color, 0 to 255 a part: 0.2126, 0.7152 and 0.0722 of its red, green and blue.
double color_luminance(const float (&color)[3]);

// Whether a light is the key or the key given again, as a kit that sets the lights for each of its owners gives the
// sun once for each: a candidate whose direction from the camera is within a hundredth of the key's and whose color
// is the key's.
bool same_key(const KeyCandidate& light, const KeyCandidate& key, const KeyReach& reach);

// Whether a light is at the reach from the camera, its luminance above 0: a candidate for the key where it also rises
// enough. A far light that is not the key stands in for it on a draw none of whose lights is the key, as a game that
// lights each of its characters by a light of its own gives them (ChannelLighting::shadow, material_lowering.cpp).
bool far_light(const KeyCandidate& l, const KeyReach& reach);

// A cascade: a square on the light's plane around the bounding sphere of its slice of the view, its center snapped
// to a whole texel, and its depth across the sphere along the light.
struct Cascade {
    double axes[3][3]; // the light's right, up and forward (the way its light travels) in the world
    double sphere[3];  // the sphere's center in the world
    double radius;     // the sphere's, in the world's units
    double half;       // the square's half side: the radius and a texel
    double texel;      // a texel's side, in the world's units
    double origin[2];  // the square's center on the light's plane, a whole number of texels
    double depth[2];   // the depth's range along the light's forward axis
    double clip[3][4]; // the map's clip from the world: x and y from -1 to 1, y up, and depth from 0 to 1; w is 1
};

struct CascadeFit {
    uint32_t count = 0;
    double splits[max_cascades + 1] = {}; // the view's split distances, as w, from its near to its far
    double begins[max_cascades] = {};     // where each cascade's slice begins: its split, less the last tenth of the
                                          // cascade before it, which the two blend over
    double eye_scale = 1.0;               // the view's eye units in a world unit
    Cascade cascades[max_cascades] = {};
};

// Fits count cascades (1 to max_cascades) with maps size texels a side to a view's camera, its projection as its
// draws have it, toward the light: the unit direction from the scene to the key light. The split distances are the
// mean of the logarithmic and the uniform split; or, given a first split (first_split) above twice the near distance
// and below that mean's first, the first is it and the others grow from it to the far by one ratio. Without depth
// clamping, each cascade's depth reaches toward the light by the last cascade's diameter more. False, with no
// cascades, for a view that is not a perspective one, a matrix that cannot be inverted, or a direction that is not a
// unit one.
bool fit_cascades(const sl_mat34& view, const sl_mat44& projection, const double (&toward)[3], uint32_t count,
                  uint32_t size, bool depth_clamp, double first, CascadeFit& out);

// The first cascade's fit for a view, its camera and its projection as its draws have it, and the caster it fits to.
// The caster is the one previous fitted to while its center stays in the view (in front of the near plane, within the
// sides) and its split stays within two quarter powers of 2 of previous's; else the nearest caster, by its center's eye
// depth w, whose sphere is in front of the near plane and within the view's sides, one whose center is in the view
// before one whose sphere alone reaches into it, as one the camera stands in or passes. The split is twice the w of the
// caster's sphere's far side, rounded up to a quarter power of 2, so the first cascade holds the caster and the space
// around it. While that is within two quarters of previous's split, previous's split and radius stay together, so
// neither the cascade's texels nor the filter and the offsets that follow the radius change with each step a caster
// takes, or as one caster leaves the view and another is fitted to. Where no caster is in the view, previous stays;
// none (0) for a view that is not a perspective one.
struct FirstSplit {
    double split = 0.0;  // 0: none
    double radius = 0.0; // the caster's sphere's when the split was chosen, at the nearest quarter power of 2
    uint64_t owner = 0;  // the caster's owner (FrameCaster); 0: one without
};
FirstSplit first_split(const sl_mat34& view, const sl_mat44& projection, const FrameCaster* casters, uint32_t count,
                       const FirstSplit& previous);

// The radius the shadows' filter and offsets read (key_penumbra, ray_lift_radius) as the first cascade's fit takes
// another (first_split, as another caster is fitted to): from the one shown then toward the new over
// first_radius_blend ticks of the frames' clock (a frame's serial less 1, plus its alpha), evenly in its logarithm and
// eased at both ends, so a filter five times narrower does not come in one present. A change during a blend starts
// from the radius shown then. At a cut of the view, or with none before, the new radius at once.
constexpr double first_radius_blend = 8.0;
struct RadiusBlend {
    double from = 0.0;  // shown when the fit's radius changed; 0: not blending
    double to = 0.0;    // the fit's; 0: none yet
    double start = 0.0; // the frames' clock then
};
double blend_radius(RadiusBlend& blend, double radius, double now, bool cut);

// A prelit receiver's shadow share blended smoothly over first_radius_blend ticks as lit draws enter and leave the
// view, snapping immediately on the first frame or at a camera cut.
struct ShadeBlend {
    double from = 0.0;
    double to = 0.0;
    double start = 0.0;
    bool active = false;
    bool valid = false;
};
float blend_shade(ShadeBlend& blend, float target, double now, bool cut);

// The inverse of a 4x4 by Gauss-Jordan elimination with partial pivoting; false when it is singular.
bool invert4(const double (&a)[4][4], double (&out)[4][4]);

// A point's eye position from its clip position by a projection as its draws have it: clip x, y and w are the
// projection's rows 0, 1 and 3 times (eye, 1), so the eye is the inverse of those rows' 3x3 times (x, y, w) less their
// fourth column; each row of out times (clip x, clip y, clip w, 1). False, out as it was, when those rows cannot be
// inverted.
bool clip_eye_rows(const sl_mat44& projection, float (&out)[3][4]);

// A caster's matrix for a cascade: the cascade's clip from the world times the inverse of the view's clip from the
// world, as the draws' records hold it, so the light's clip of a vertex is this times its clip in the view. Made in
// doubles. False when clip_from_world cannot be inverted.
bool caster_matrix(const Cascade& cascade, const sl_mat44& clip_from_world, float (&out)[4][4]);

// The receivers' block in fragment uniform slot 0, for each view: what their fragment programs read
// (material_lowering.cpp, the receiver variant). A view that is not the one fitted has count 0, and is lit fully.
struct ShadowUniforms {
    float maps[max_cascades][3][4]; // each cascade's map u, v (0 to 1, down) and depth from the view's eye space
    float w_row[4];                 // the eye depth w of a point in eye space: the projection's last row
    float ends[4];                  // each cascade's far split, as w; past the count, the view's far
    float blends[4];                // where each cascade's last tenth begins, as w
    float texels[4];                // how far each cascade moves a point along its normal, in eye units: its
                                    // texel, or the filter's radius in the world where that is more
    float info[4];  // the count of cascades; the share of a lit receiver's ambient light the shadow takes, for the
                    // sky (sky_share), 0 for a key light; 1 where Pass 0's prelit roof depth was drawn into the upper
                    // half of the blocker map array (layers count..2*count-1), else 0; and 1 where the post-caster
                    // blocker map was drawn into layers 0..count-1 for the view, else 0
    float radii[4]; // each cascade's filter radius in its map's u and v: the filter's radius in the world, at least
                    // 1.5 texels
    float disc[shadow_disc_taps / 2][4]; // the 16 offsets of a Poisson disc in u and v, two to a row, within the unit
                                         // circle; the first 4 around its edge
    // For a receiver whose material lights no channel, a prelit one, which has no eye rows in its record: a point's
    // eye position from its clip position as the view's draws have it, each row times (clip x, clip y, clip w, 1).
    // The clip's z is not read, so a material's depth offset moves nothing.
    float eye[3][4];
    float key[4]; // the unit direction toward the key light in eye space, then the prelit share: how much of a
                  // prelit receiver's color the key light's shadow takes, 0 to 1
};
static_assert(sizeof(ShadowUniforms) == 30 * 16);

// SL_SHADOWS_RAYS' block (17l.4), in ShadowUniforms' place and of its size, its info, disc, eye and key rows at the
// same rows: a receiver reads those as at the other levels, and a reflects variant's block follows at the same row.
// What a receiver's rays toward the key light read.
struct RayShadowUniforms {
    float world[3][4]; // a point's world position from its eye position, each row times (x, y, z, 1)
    float toward[4];   // the unit direction toward the key light in the world, or the sky's +Y; then 0
    float across[4];   // two directions square to it and to each other, each as long as the tangent of the angle the
    float up[4];       // rays spread over around it; then 0. A disc tap's offset adds them to toward
    float lift[4]; // how far a ray starts off its surface along its normal, in eye units: a share of the eye depth, and
                   // the least; then its greatest length, in the world's; then 0
    float unused[9][4];
    float info[4]; // 1 where rays toward the key light are traced, 0 for a view with none; the sky's share, as
                   // ShadowUniforms::info; 1 where the added lights' rays are traced, 0 for a view with none;
                   // then 0
    float unused_radii[4];
    float disc[shadow_disc_taps / 2][4];
    float eye[3][4];
    float key[4];
};
static_assert(sizeof(RayShadowUniforms) == sizeof(ShadowUniforms) &&
              offsetof(RayShadowUniforms, info) == offsetof(ShadowUniforms, info) &&
              offsetof(RayShadowUniforms, disc) == offsetof(ShadowUniforms, disc) &&
              offsetof(RayShadowUniforms, eye) == offsetof(ShadowUniforms, eye) &&
              offsetof(RayShadowUniforms, key) == offsetof(ShadowUniforms, key));

// SL_SHADOWS_RAYS' rays: the tangent of the angle they spread over around a key light (~2.2 deg angular radius for
// natural contact-hardening soft penumbras), and around the sky's (~13.5 deg), which gives light from much of it above;
// how far a ray starts off its surface, a share of its eye depth, at least the share of the radius of the caster the
// first cascade would fit to (first_split); and how far it reaches, the view's far.
constexpr double ray_spread_key = 0.045, ray_spread_sky = 0.24;
constexpr double ray_lift_depth = 0.002, ray_lift_radius = 1.0 / 60.0;

// The reflects variant's block (material_lowering.cpp), after the shadows' block in fragment uniform slot 0, for each
// view: what its fragment program reads to blend the mirror in, and the surface variant's to draw its surface.
struct ReflectUniforms {
    // A point's eye position from its clip position as the view's draws have it (shadows.hpp, clip_eye_rows).
    float eye[3][4];
    // The plane in the view's eye space: its unit normal toward the camera's side, and d.
    float plane[4];
    // 1 / twice the mirror's width and height, so a fragment's position reads the mirror and the march's result; the
    // share's strength, 0 for a view with neither a mirror nor a march, which draws as before; and the plane's f0.
    float mirror[4];
    // 1 where the march through the scene kept (reflections.hpp, MarchUniforms) drew its result for this view's
    // surfaces, which a reflective fragment off the plane reads; 0 where it did not, which reflects nothing there.
    // Then the march result's levels, the plane's weight (ReflectPlane::weight, 0 with none), the share of the mirror
    // a fragment on it takes where the march gives the rest, and the mirror's levels: a rough surface reads each
    // blurred by its roughness squared times its levels (pso-rewritten's planarSample), 0 where it has its first alone.
    float trace[4];
    // The world position from the view's eye space: each row times (x, y, z, 1); its 3x3 transpose maps a world vector
    // back to eye space (used for procedural world-space water waves).
    float world[3][4];
    // Procedural liquid waves: animation time in seconds (wrapped), inverse world meter (1 / world_meter; 0 disables
    // procedural waves), wave normal amplitude, 0.
    float wave[4];
};
static_assert(sizeof(ReflectUniforms) == 10 * 16);

// The water's Fresnel reflectance, f0 0.02, and a polished surface's, 0.04, a dielectric's (17k.2): a reflective
// draw's (DrawClass::f0), the plane's in ReflectUniforms::mirror and, off the plane, the draw's in its block.
constexpr float reflect_f0 = 0.02f;
constexpr float polished_f0 = 0.04f;
// A reflective surface's roughness by its step (DrawClass::rough): 0 sharp, water's and a true mirror's, one a rule
// file marks; 1 to 3 a glossy surface's, a maker's shine at 1 and paint's at 2 or 3 from its busyness (reflections.hpp,
// roughness_step): polish and wet, which blur what they reflect and give less of it, not mirrors. A floor with a plane
// reflects at its step's; any other at its highlight's (DrawClass::shine, reflective_roughness), the step's where it
// has none. All under 0.75, past which pso-rewritten marches no reflection through the screen.
constexpr uint8_t reflect_rough_steps = 4;
constexpr float reflect_roughness[reflect_rough_steps] = {0.0f, 0.3f, 0.45f, 0.6f};
// Of a full chain of `levels`, which a rough surface reads the mirror or the march's result by
// (ReflectUniforms::trace), the ones made: those the roughest step reads, under its roughness squared times the
// chain's, and the one over that it blends in. The rest, which nothing reads, are neither made nor kept.
constexpr uint32_t reflect_levels_made(uint32_t levels) {
    constexpr float last = reflect_roughness[reflect_rough_steps - 1];
    const uint32_t read = static_cast<uint32_t>(last * last * static_cast<float>(levels)) + 2;
    return read < levels ? read : levels;
}

// The 16 offsets of the Poisson disc, within the unit circle; the first 4 near its edge, one in each quadrant.
extern const float shadow_disc[shadow_disc_taps][2];

// How the shadows shade: the share of a prelit receiver's color the shadow takes (ShadowUniforms::key), the share of
// a lit receiver's ambient light it takes (ShadowUniforms::info), and the filter's radius in the world's units, 0 for
// 1.5 texels of each cascade.
struct ShadowShade {
    float prelit = 0.0f;
    float ambient = 0.0f;
    double penumbra = 0.0;
};

// A frame's shares (ShadowShade's prelit and ambient) from its key light's luminance, or the level light's for the
// sky (KeyLight::level), and the ambient-plus-fill luminances of the lit draws it lights, summed over lit of them:
// the light's share of their light, floored by a physical indirect-bounce ambient share so shadows never crush to
// pure black even when console ambient is zero; a half where none are. Under the sky, the sky's share of the
// ambient's share. tuned (sl_effects_tuning::shadow_prelit) above 0 is the prelit share instead.
ShadowShade shadow_shade(double light, double ambient_sum, uint32_t lit, bool sky, float tuned);

// The block of a fitted view: its eye from world and its projection as its draws have it, with maps size texels a
// side, shaded by shade. A projection whose rows of x, y and w cannot be inverted leaves the eye rows and the prelit
// share 0, so a prelit receiver keeps its color.
void receiver_uniforms(const CascadeFit& fit, const sl_mat34& view, const sl_mat44& projection, uint32_t size,
                       const ShadowShade& shade, ShadowUniforms& out);
// The block of a view that has no cascades.
void empty_receiver_uniforms(ShadowUniforms& out);
// SL_SHADOWS_RAYS' block of a view: its eye from world and its projection as its draws have it, toward the light at
// toward in the world, its rays spread by spread (ray_spread_key or ray_spread_sky), lifted at least lift and reaching
// reach, both in the world's units, shaded by shade. A view whose eye from world cannot be inverted has the block of
// none, all 0. A toward of no length, a view with no key light, traces the added lights' rays alone: its block has
// the world rows, the lift and reach and info[2], and the rest 0. A projection whose rows of x, y and w cannot be
// inverted leaves the eye rows and the prelit share 0, as receiver_uniforms does.
void ray_receiver_uniforms(const sl_mat34& view, const sl_mat44& projection, const double (&toward)[3], double spread,
                           double lift, double reach, const ShadowShade& shade, RayShadowUniforms& out);

} // namespace sonar::render
