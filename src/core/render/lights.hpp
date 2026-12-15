// SPDX-License-Identifier: GPL-3.0-or-later
// The lights core adds where draws give light: the textures' mean colors, the lights' places at a present, and their
// bins in each view of the world, which the GPU sink uploads for the fragment programs (material_lowering.cpp,
// ChannelLighting::add_lights).
#pragma once

#include "render/frame.hpp"
#include "render/sink.hpp"

#include <sonar/base/math.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>

namespace sonar::render {

// Each view of the world's grid: its viewport in 16 x 9 cells, and its depth in 24 slices spaced by ratio from its
// projection's near plane to its far.
constexpr uint32_t light_grid_x = 16, light_grid_y = 9, light_grid_z = 24;

// A texture's mean color, from the level 0 texels sl_texture_create was given, each weighted by its alpha and at most
// 4096 of them sampled: light_color_set | 0xRRGGBB, black when every alpha is 0, or 0 for none (BC7's, no data). Its
// mean alpha, 0 to 255, goes to alpha, 0 for none. Its glow goes to glow, in the same form: as pso-rewritten's
// glowTextureColor, the mean of the light its texels add, red, green and blue times alpha, decoded (gamma 2.2), each
// weighted by its linear luminance, so that a glow's bright core sets it and not the dark or clear texels around it,
// encoded again.
uint32_t texture_mean(const Texture& t, const void* data, uint8_t* alpha, uint32_t* glow);

// A bound texture's means for shown_light, 0 to 255: its mean color, weighted by alpha, and its mean alpha; known
// false for a texture that has none (texture_mean).
struct TextureMean {
    float rgb[3] = {255.0f, 255.0f, 255.0f};
    float alpha = 255.0f;
    bool known = true;
};

// The light a draw gives that no rule colors: the color it shows, as light_color_set | 0xRRGGBB, or 0 when that is
// black or a texture it reads has no mean. A combiner material's stages run once in floats, as the Presentation tier
// runs them, each texture input reading its texture's means (means, one for each of the count textures the draw binds),
// one it does not bind 255, each register and konst color the draw's, and each rasterized color as its lighting
// channels give it, through the stage's swap table: the mesh's mean color ras (red, green, blue and alpha, 0 to 1; null
// reads 1) without channels, else each channel's material color, the draw's (sl_combiner_params.material) or ras by
// its source, a lit channel as fully lit, and color 1 zero past the channel count. Without a combiner, ras times the
// draw's color times texture 0's means. The color is then scaled as the blend scales the source: by its alpha for
// ALPHA and ADD, by a custom equation's source factor where that reads the source alone, and 0 for one that subtracts.
uint32_t shown_light(const Material& material, const sl_draw_desc& d, const TextureMean* means, uint32_t count,
                     const float* ras = nullptr);

// The luminance of a color as shown_light gives it, by 0.2126, 0.7152 and 0.0722, from 0 to 1: 0 for none. A blob
// shadow above one half stays while shadows are drawn, a glow the classes took for a shadow (classes.cpp).
float shown_luminance(uint32_t color);

// A light at a present: its place in the world of its view, its reach in the world's units, its color in linear
// light, and its kind (FrameLight::kind) as a float, which the fragment programs read (material_lowering.cpp,
// ChannelLighting): 0 a light that moves, 1 a fixed one, 2 the console's. Its view is its light's, as an index in the
// present's views (FrameLight::view): the views of its lens take it at its place in that view's eye space, and any
// other at its place in the world by their own camera (LightsWriter::write). Its coverage is its light's
// (FrameLight::coverage), which merge_lights takes into its color, and its owner its light's (FrameLight::owner): the
// tag of the owner whose draws it lights alone, 0 for all. Its size is its light's (FrameLight::size), the radius of
// what gives it in the world's units, which a receiver's ray toward it stops short of (LightsWriter::write).
struct PlacedLight {
    float position[3];
    float reach;
    float color[3];
    float kind = 0.0f;
    uint32_t view = 0;
    float coverage = 1.0f;
    uint32_t owner = 0;
    float size = 0.0f;
};

// A transform of the current frame, as an index in its xforms, as a present places it: blended from previous as the
// presenter blends it (resolve.cpp), or as the resolved frame holds it when pairing is null; the identity for one past
// the frame's.
Mat34 presented_world(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                      const Pairing* pairing, uint32_t xform);

// Places the current frame's lights (sl_frame::given_lights) at a present: each at its box's center by its draw's first
// transform, blended from previous as the presenter blends it (resolve.cpp), or as the resolved frame holds it when
// pairing is null, the presenter having blended it. out holds one per light. False when out of memory.
bool place_lights(const sl_resolved_frame& frame, const Frame& current, const Frame* previous, const Pairing* pairing,
                  Vector<PlacedLight>& out);

// Merges placed lights in place, as pso-rewritten's clusters, so that one glow drawn in several layers, a fixture's
// halos or an effect's sparks give one light and not one for each: in the order of their places along a fixed slant,
// then of the rest of what they are, and not the order they come in, which a camera's move changes, so that the same
// lights give the same lights wherever the camera is, each joins the first light kept before it of its view, kind and
// owner whose place, the mean of its lights' places weighted by their power (their brightest part times their
// coverage), is within half the smaller of their reaches, the smaller of the kept light's lights' reaches, or is kept.
// A kept light's color is its lights' colors times their coverages, summed, over their coverages' sum or 1 where that
// is less, so that sparks light as much together as their area does; its reach the largest of theirs, its coverage 1,
// and its size the sphere about its place that holds each of its lights' own, an area light as wide as the glows it
// stands for. At most max_given_lights are merged; any past them are dropped.
void merge_lights(Vector<PlacedLight>& lights);

// Deduplicates world-space lights observed identically across disjoint-viewport world views (split-screen tiles) so
// shared lamps and effects keep their single-view intensity instead of multiplying by the player count. No-op when
// the frame has no disjoint world views.
void dedup_split_view_lights(Vector<PlacedLight>& lights, const sl_view_desc* views, uint32_t view_count);

// The near and far distances, as w, of a projection whose depth is 0 at near and w at far (sl_camera); false
// unless it is a perspective one with a near distance above 0. A far that is not past near, as an infinite one,
// is taken as 65536 times near.
bool depth_range(const sl_mat44& projection, float* near, float* far);

// Whether a view bins lights, so its draws may receive them: a perspective view of the main target that is not 2D,
// its near distance above 0.
bool lights_view(const sl_view_desc& view);

// Whether two views share one lens, and so one eye space: the same target, projection and viewport, both 2D or
// neither. A game may draw one scene in several such views whose cameras differ, the world in one by the scene's
// camera and its effects in another whose vertices are in eye space already; a point's place in one's eye space is
// its place in the other's.
bool same_lens(const sl_view_desc& a, const sl_view_desc& b);

// The lights buffer, in 32-bit words, which the fragment programs read at storage slot 1:
// - a word for each view and owner tag, at tag * views + view: its header's row, a row being 4 words. Tag 0's header
//   bins the lights of all draws, and tag t's those and the lights of tag t's owner (FrameLight::owner), whose draws
//   read it (sl_frame::draw_light_owners);
// - each header, light_header_rows rows:
//   - 0 to 2, floats: M0, M1 and M3. For a point e = (x, y, z, 1) in eye space, w = max(M3·e, 1e-6); its cell's
//     column is clamp(M0·e / w, 0, X - 1) and its row clamp(M1·e / w, 0, Y - 1), each truncated;
//   - 3: the slices' scale and bias, floats: its slice is clamp(log2(w) * scale + bias, 0, Z - 1), truncated; then
//     the word of its view's ray stops; then 0;
//   - 4: the world's up, +Y as shadows.hpp has it, a unit direction in the view's eye space, then 0: what the map's
//     relief tilts toward in its baked light (material_lowering.cpp, FragmentLowering::relieve);
//   - 5: the key light's unit direction toward the light in the view's eye space, then its share (0 where none);
//   - 6: the key light's linear RGB color, then 0;
//   - 7: the words of its first light, cell and index, and X | Y << 8 | Z << 16;
// - each light, 2 rows of floats: its eye-space position and reach, then its color and its kind (PlacedLight::kind),
//   once for each view, its tags' headers naming tag 0's; then the view's ray stops, a float for each light: the
//   least a receiver's ray toward it stops short of it, in the view's eye space, its size (PlacedLight::size) or
//   write's stop, the larger; or -1 where it lights its owner's draws alone (PlacedLight::owner), which a receiver
//   casts no ray toward (material_lowering.cpp, ChannelLighting::light_seen);
// - each cell, by (slice * Y + row) * X + column, a word: its first index in the low light_cell_first_bits bits
//   and their count above them;
// - the indices, a byte each, four to a word, the first in its lowest bits.
// A view that bins none, as a 2D one, has the empty header, at every tag: one cell with none, and no up. A view that
// bins lights has its own header while none are given, of one cell, so that its draws still read its up.
constexpr uint32_t light_header_rows = 8;
constexpr uint32_t light_cell_first_bits = 23;
// The least a receiver's ray toward an added light stops short of it at SL_SHADOWS_RAYS, where the light's own size is
// less, in meters by sl_render_desc.world_meter (none without it): about the radius of a lamp's glass bulb, so the
// bulb housing does not block its own rays while solid counters, walls, and ceilings block light cleanly.
constexpr float ray_light_stop_meters = 0.35f;

// The scene's key light for relief direction and specular highlights when added lights are drawn (0 share: none).
struct SceneKeyLight {
    float direction[3] = {}; // unit vector toward the key light in world space
    float color[3] = {};     // linear RGB radiance
    float share = 0.0f;      // share of the scene's baked light the key carries, 0 to 1
};

// The words of a buffer whose views all have the empty header, at each of light_owners tags and tag 0, and writes them
// to out, which holds that many.
size_t empty_lights_words(uint32_t view_count, uint32_t light_owners = 0);
void write_empty_lights(uint32_t* out, uint32_t view_count, uint32_t light_owners = 0);

class LightsWriter {
  public:
    // Writes the buffer's words for a present's views and lights, with light_owners owner tags. Each view that bins
    // lights takes each light at its place in the eye space of the light's own view where that view is of its lens
    // (same_lens), else at its place in the world by its own camera. one_cell: each view's grid is one cell (the GPU
    // sink's test hook). stop: the least a receiver's ray toward any light stops short of it, a length in the world
    // (ray_light_stop_meters), where its size is less. key: the frame's key light for relief and specular highlights,
    // or null for none. False, with no words, when out of memory.
    bool write(const PlacedLight* lights, uint32_t light_count, const sl_view_desc* views, uint32_t view_count,
               bool one_cell, uint32_t light_owners = 0, float stop = 0.0f, const SceneKeyLight* key = nullptr);
    const Vector<uint32_t>& words() const { return words_; }

  private:
    struct Box {
        uint16_t lo[3], hi[3]; // cells, inclusive; lo[0] > hi[0]: culled
    };
    // A view's eye from its world, that matrix's largest scale, and its lens: the first view of the same (same_lens).
    struct Eye {
        Mat34 from_world;
        float scale;
        uint32_t lens;
    };
    Vector<uint32_t> words_;
    Vector<Box> boxes_;
    Vector<uint32_t> cells_;
    Vector<Eye> eyes_;
};

} // namespace sonar::render
