// SPDX-License-Identifier: GPL-3.0-or-later
// The lowering of classic materials: a material's record and a pipeline's variant become a vertex and a fragment
// program of the material IR, written to SPIR-V. The programs do what the general shaders do for that record
// (mesh_combiner.frag.hlsl, mesh.hlsli, particles.hlsli), operation for operation, with what the record fixes made code
// and what a draw gives read from the same records rows. Float operations are never folded or reordered, so a native
// draw's pixels are the general shader's.
//
// Threads. lower_material is a pure function, safe on any thread for its own objects.
#pragma once

#include <material_ir/ir.hpp>
#include <material_ir/spirv.hpp>

#include <sonar/result.h>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace sonar::render {

// The combiner's fragment shader kinds, as PipelineKey::combiner holds them; 0: no combiner.
enum CombinerShader : uint8_t { combiner_plain = 1, combiner_early_depth = 2, combiner_writes_depth = 3 };

// The words of a combiner's fragment block that a material fixes (mesh_combiner.frag.hlsl, load_block), by their
// index in Specialization::constants: the flags, the fixed words, the four indirect lookups, and the sixteen stages'
// four words each.
constexpr uint32_t special_constants = 76;
enum SpecialConstant : uint32_t {
    special_flags = 0, // bit 0: specialized; bit 1: the material has an alpha cutoff; bit 2: a constant alpha
    special_stage_count = 1,
    special_inputs = 2,
    special_swap = 3,
    special_alpha_test = 4,
    special_fog = 5,
    special_indirect_count = 6,
    special_depth_texture = 7,
    special_indirects = 8,
    special_stages = 12
};
static_assert(special_stages + 4 * SL_COMBINER_MAX_STAGES == special_constants &&
              special_indirects + SL_COMBINER_MAX_INDIRECTS == special_stages);
// The bits of CombinerUniforms::alpha_test and ::fog a material fixes: the compares, the op and the enable; the fog's
// kind and range, the output and the write. The rest stays a draw's.
constexpr uint32_t special_alpha_test_bits = 0x010000FFu;
constexpr uint32_t special_fog_bits = 0x0000631Fu;

// What a material fixes of the combiner's shaders: the fragment's fixed words; the generator count, projected bits
// and channel count from which a pipeline's inputs are worked out for its mesh layout (combiner_inputs()); and the
// generators' and channels' words, as pack_combiner() packs them, from which its vertex side is lowered. Materials
// that differ only in what a draw gives, or in blend, cull or depth, share one.
struct Specialization {
    uint32_t constants[special_constants] = {}; // [special_inputs] is 0 here: a pipeline's key decides it
    uint32_t texgen_count = 0;
    uint32_t projected = 0;
    uint32_t channel_count = 0;
    uint32_t texgens[SL_COMBINER_MAX_TEXGENS] = {};        // MaterialMirror::texgens, 0 past the count
    uint32_t channels[SL_COMBINER_LIGHTING_CHANNELS] = {}; // MaterialMirror::channels, with their light masks

    bool operator==(const Specialization&) const = default;
};
static_assert(std::has_unique_object_representations_v<Specialization>);

// What a see-through draw marks in the main target's cover as the share of what is behind it that it hides
// (ShaderVariant::cover): none, its alpha, 1 - its alpha, its color's mean, 1 - that, or all of it; or, for an opaque
// cutout, none of it, which marks only its depth.
enum Cover : uint8_t {
    cover_none,
    cover_alpha,
    cover_inv_alpha,
    cover_color,
    cover_inv_color,
    cover_full,
    cover_cutout
};

// The pipeline key's bits a module depends on.
struct ShaderVariant {
    uint16_t vertex_inputs; // the layout's bits, as mesh.hlsli reads them: 0-7 uvs, 8-9 colors, 10-12 vectors
    uint32_t inputs;        // combiner_inputs(): the varyings the fragment reads; projections at bits 10-17
    uint8_t combiner;       // a CombinerShader: plain, early or writes_depth
    bool motion, depth_color, particles, skinned, blended;
    // A skinned variant's mesh has weights: each vertex blended from its four joints (mesh.hlsli, MESH_WEIGHTS), its
    // weights at vertex storage slot 3, or 4 with motion.
    bool weighted;
    // A skinned variant's mesh has terms (sl_mesh_desc::terms): each vertex the sum of its terms, each a joint's
    // transform of the term's position and normal times its weight (mesh.hlsli, MESH_TERMS), its terms at vertex
    // storage slot 3, or 4 with motion. Never with weighted or made_normals.
    bool terms;
    bool points;    // a point list's, whose vertex writes its point size
    bool gradients; // every read by its gradients: a draw whose textures' biases pass ±2 (gpu_sink.cpp)
    // The combiner, fog and alpha test in floats from 0 to 1 where floats_fit() takes the record; GX's 8-bit steps
    // otherwise, and where this is false.
    bool floats;
    // With a cover on the main target, what the draw marks in it: a fragment output after the color, motion and depth
    // color of (1 - z, the share), which a cover_none variant does not have.
    uint8_t cover;
    // Where a material's channels are lit: 0 at its vertices; lighting_pixels at each pixel, by the game's lights;
    // lighting_added at each pixel, by the game's lights and the lights core adds; lighting_vertices_added at its
    // vertices by the game's lights, as the console lights them, and the lights core adds then added at each pixel
    // (vertices_keep_lighting(), or as lighting_added where it does not hold). A mesh's, whose material lights a
    // channel or, with made normals and added lights, has one; a particle's stays 0.
    uint8_t lighting;
    // Location 12 read from the mesh's made normals rather than its own.
    bool made_normals;
    // With made normals, an opaque draw's, a cutout's too, whose made normals take its paint's relief where the added
    // lights reach it prelit (material_lowering.cpp, reliefs()), as pso-rewritten's opaque and cutout surfaces do
    // (SceneShading.hlsli, paintRelief): a blended layer's, a glow's, a screen's or a decal's, keeps them smooth.
    bool relief;
    // A shadow caster's programs: its position the light's clip in a cascade, the four rows of vertex uniform slot 0
    // times the draw's own clip; and no fragment output, the alpha test's discards alone. A mesh's whose material does
    // not write its depth.
    bool caster;
    // A caster variant's into the blocker map (shadows.hpp, blocker_scale): both of its programs a caster's, and its
    // fragment discarded where it is not beyond the nearest caster: the last cascade's map at texture slot 8, read at
    // the fragment's position and depth by the row of fragment uniform slot 0 (BlockerRow).
    bool blocker;
    // A mesh receiver's level of shadows, 1 to 3: the maps at texture slot 8, after the material's 8, the blocker map
    // at slot 9 (blocker_texture_slot), and its cascades in fragment uniform slot 0 (shadows.hpp, ShadowUniforms).
    // Where its channels are lit per pixel, the key light's share is darkened where the maps shadow it. Where its
    // material lights no channel, a prelit one, the color it shows is, by the block's prelit share where its surface
    // faces the light, under its fog; without eye rows in its record, its eye position is made from its clip x, y and w
    // at location 13. 0: none.
    uint8_t shadows;
    // A text draw's (SL_DRAW_TEXT, sonar.video.smooth_text): each direct lookup sampled by a Catmull-Rom cubic over
    // the 4 by 4 texels around it, sixteen reads at level 0 at the texels' centers clamped to the texture, in place of
    // the sampler's one read. Indirect lookups are read as before.
    bool smooth_text;
    // A mesh's or particle's in a view whose edges reach the display's (SL_VIEW_EDGES, gpu_sink.cpp): its clip x
    // within one logical pixel of the frame's left or right edge, or past it, moved as far as that edge moves to the
    // display's, by the view's edge row, the row after the view's row (write_view). Not a caster's.
    bool edges;
    // A cutout's edge by samples (sonar.video.smooth_cutouts): the main target's samples a pixel, 2, 4, 8 or 16, where
    // the record's alpha test and cutoff are thresholds (smooths_cutouts()); 0, and any other record's: none. The
    // alpha's slope across the pixel gives the share of the pixel where it is over each threshold, and the fragment
    // covers that share of its samples, by its sample mask, in place of the test's all or none; the samples covered
    // turn with the pixel. Where the alpha has no slope, the test and the cutoff decide as they do without. Never a
    // caster's, nor with combiner_early_depth, whose depth is written before the fragment runs.
    uint8_t coverage;
    // A mesh's in the mirror (17k, sonar.video.reflections): its position the mirror's clip, the five rows of vertex
    // uniform slot 0 (gpu_sink.cpp, the mirror pass): four times the draw's own clip, then the view's depth range.
    // Its fragment program is the material's whole, at the main view's pixel and depth: the half-size target's pixel
    // doubled, and the depth its own clip gives (location 10). No motion, depth color, cover, coverage or edges; never
    // a caster's or a particle's.
    bool mirrored;
    // A reflective mesh's share of the mirror (reflects_opaque or reflects_blended): its color mixed with the mirror's
    // at the pixel, by the block after ShadowUniforms in fragment uniform slot 0 (shadows.hpp, ReflectUniforms), the
    // mirror at texture slot 10 (reflect_texture_slot); off the mirror's plane, with what its reflected ray met in the
    // scene the previous present kept, the march's result at slot 11 (march_result_slot), read at the same place as
    // the mirror. reflects_surface: the same mesh in the surface pass, which writes for the march its eye position,
    // with w 1 off the plane and 0 on it, to color 0, and its face's normal toward the eye and roughness to color 1,
    // and nothing else; no motion, depth color, cover or coverage. 0: none. Never a caster's, a particle's or a
    // mirrored one's.
    uint8_t reflects;
    // Whether a reflective mesh is rough (DrawClass::rough): 0 sharp, water's; 1 rough, at the roughness its block
    // holds (reflect_shine_word, reflective_roughness), whose share is Karis's at it, the mirror read blurred and the
    // kept scene's faded. Where its relief is read (FragmentLowering's reflect_reliefs: opaque, of a material that
    // lights nothing), its normal tilts by a share of it, the roughness widens by its change across the pixel and the
    // mirror moves with the tilt. 0 where it does not reflect.
    uint8_t reflect_rough;
    // Soft-particle depth fade for blended effects: 0 none, 1 fade alpha (SRC_ALPHA blends), 2 fade color+alpha
    // (ONE-source additive/premultiplied blends). Mutually exclusive with reflects != reflects_none.
    uint8_t soft_particle;
    // Improved-effects shader archetype (SL_LIGHTING_IMPROVED_EFFECTS, frame.hpp EffectFx):
    // 0 off; 1 emissive (4-tap B-spline upsampling, subtle micro-advection, edge sharpen, 3D Fresnel, HDR glow);
    // 2 volumetric (4-tap B-spline, micro-advection, 2.5D normals, dual-lobe Henyey-Greenstein & point lights);
    // 3 streak (exact original hue, raindrop dynamic light glints & chromatic energy trail HDR glow).
    // Mutually exclusive with reflects/caster/mirrored.
    uint8_t effect_fx;
    // With effect_fx >= 2 and !effect_subtractive, reads binned dynamic point lights (storage slot 1) at eye space
    // reconstructed from frag_coord for 2.5D volumetric point lighting and raindrop/streak light glints.
    bool effect_lights;
    // With effect_fx != 0, marks subtractive/darkening blends (dark magic, void clouds, inverse bursts) so they get
    // smooth B-spline upsampling and soft depth without artificial brightening or HDR glow.
    bool effect_subtractive;
    // With effect_fx != 0 and !effect_subtractive, scene shadow receiving for volumetric/emissive/streak effects:
    // 0 none; 1 wide volumetric CSM shadow maps (slots 8 & 9); 2 wide volumetric ray-traced cone query (ray scene).
    uint8_t effect_shadows;
    // With effect_fx != 0 and !effect_subtractive, premultiplied-alpha mode: 0 normal; 1 originally SRC_ALPHA+ONE;
    // 2 originally ONE+ONE.
    uint8_t effect_premul;
    // Stage 3 linear HDR effects target (effects_hdr_target, rgba16_float premul RGB + transmittance A; no motion,
    // depth_color, or cover outputs). When false with effect_fx != 0 and !effect_subtractive, runs G1 neutral sRGB.
    bool effect_hdr;
    // Skybox enhancement variant (SL_DRAW_CLASS_SKY with improved_effects): magnification-gated 4-tap cubic B-Spline
    // upsampling, IGN anti-banding dithering, pole-pinch mitigation, procedural relief/bump isolation, and spherical
    // art-faithful horizon aerial perspective + subtle directional Mie glow. Mutually exclusive with shadows,
    // reflects, caster, mirrored, effect_fx, soft_particle, made_normals, and relief.
    bool sky;
    // With sky, marks HD-replaced sky textures so legacy indirect/emboss bump distortion is suppressed on painted HD
    // sky art.
    bool sky_hd;
    // A blended variant's color 0 blends with the previous frame's as its position does, read at color 1's location,
    // 3, and color 1 is 0: a combiner's frame mesh with no color 1 that a kit marks SL_DRAW_SMOOTH_2D, while smooth
    // motion is on (gpu_sink.cpp, PipelineKey::vertex_blend 2). Never skinned, a particle set's or a point list's.
    bool blended_color;
    // With blended_color, texture coordinates 0 blend the same, the previous frame's read at coordinates 1's location,
    // 4, and coordinates 1 read the position, as a set the mesh lacks does: such a mesh with coordinates 0 and none 1
    // (PipelineKey::vertex_blend 3).
    bool blended_uv;
};
enum Lighting : uint8_t { lighting_vertices, lighting_pixels, lighting_added, lighting_vertices_added };
// How a reflective draw takes the mirror (ShaderVariant::reflects): an opaque one's color, or an alpha-blended one's
// color and alpha; or its surface for the march.
enum Reflects : uint8_t { reflects_none, reflects_opaque, reflects_blended, reflects_surface };
// The blocker map's texture slot, after the shadow maps' 8 (ShaderVariant::shadows).
constexpr uint32_t blocker_texture_slot = 9;
// The mirror's texture slot, after the blocker map's, read or not.
constexpr uint32_t reflect_texture_slot = 10;
// The march's result (17k.3), sampled linearly: the reflected color times its share, then the share.
constexpr uint32_t march_result_slot = 11;
// The shadow maps read as raw non-compare depth (PCSS blocker search, ShaderVariant::shadows >= 2).
constexpr uint32_t shadow_depth_slot = 12;
// A blocker variant's row in fragment uniform slot 0: the last cascade's layer in the maps, and 1 over the blocker
// map's width and height, so a fragment's position reads the maps where it is drawn; then 0.
struct BlockerRow {
    float layer;
    float texel[2];
    float unused;
};
static_assert(sizeof(BlockerRow) == 16);
// The rows of vertex uniform slot 0 a mirrored variant reads.
constexpr uint32_t mirror_vertex_rows = 5;
// The words of a reflects variant's combiner block that hold the draw's strength (DrawClass::strength), a float, and
// its shine: its Fresnel reflectance off the mirror's plane (DrawClass::f0) in 65535ths in the low 16 bits and the
// roughness it reflects at (reflective_roughness) in the high 16; after its fog's range table; 0 in any other draw's
// block.
constexpr uint32_t reflect_strength_word = 66, reflect_shine_word = 67;
// On effect_fx != 0 draws (mutually exclusive with reflects), words 66 and 67 of CombinerUniforms carry:
//   word 66 (float): assumed billboard half-thickness R in eye/world units (0.5 * quad_size, clamped)
//   word 67 (uint32): packed load-time texture stats, crisp filter flag, optional host hint, and original blend bits.
constexpr uint32_t effect_thickness_word = 66, effect_pack_word = 67;

// Whether a record's material lights a channel: one of its channels' color or alpha parts sums lights.
[[nodiscard]] bool lights_channels(const Specialization& special);

// Whether a record's alpha test and alpha cutoff are thresholds its alpha is over, with at least one: what a variant
// with coverage smooths. An alpha test is one where both compares are GREATER or GEQUAL under AND or OR, or where one
// is and the other is ALWAYS under AND or NEVER under OR; a test that always passes is no threshold; with any other
// test the record has none.
[[nodiscard]] bool smooths_cutouts(const Specialization& special);

// Whether a record draws in floats when its variant asks: no indirect lookup, compare operation or depth texture, and
// no stage's coordinate that wraps or adds the previous stage's.
[[nodiscard]] bool floats_fit(const Specialization& special);

struct LoweredShaders {
    material_ir::Spirv vertex, fragment;
};

// A record and a variant as one line of text, for the sink's log and the tests' corpus: the record's words in their
// order as 8 hex digits each, a space, then the variant's fields in hex, space-separated: vertex_inputs, inputs,
// combiner, motion, depth_color, particles, skinned (2 where weighted, 3 with terms), blended (2 with blended_color, 3
// with blended_uv too), points, gradients and floats, then cover where it is not cover_none, or where lighting,
// made_normals, caster, shadows, smooth_text, edges or coverage is not 0, and then lighting and made_normals (2 with
// relief) where one of those is not 0, and then caster and shadows where caster, shadows, smooth_text, edges or
// coverage is not 0, and then smooth_text where it is 1 or edges or coverage is not 0, and then edges where it is 1 or
// coverage is not 0, and then coverage where it is not 0.
constexpr size_t record_words = sizeof(Specialization) / 4;
constexpr size_t native_text_size = 8 * record_words + 64; // with the terminator
void format_native(const Specialization& special, const ShaderVariant& variant, char (&out)[native_text_size]);
// format_native's text back, leading and trailing spaces allowed. False when the text is not one.
[[nodiscard]] bool parse_native(const char* text, Specialization* special, ShaderVariant* variant);

// The two programs before they are written, for the lowering's tests.
struct LoweredPrograms {
    material_ir::Program vertex, fragment;
};

// SL_OK: *out holds both modules. SL_ERROR_OUT_OF_MEMORY: an allocation failed. SL_ERROR_INVALID_ARGUMENT: a null
// out; a caster of particles or of a material that writes its depth; a coverage that is not 0, 2, 4, 8 or 16, or one of
// a caster or with combiner_early_depth; or a program the IR refused, its first error in *error when that is not
// null: the lowering's bug. *out is unchanged unless SL_OK.
[[nodiscard]] sl_result lower_material(const Specialization& special, const ShaderVariant& variant, LoweredShaders* out,
                                       material_ir::Error* error);
// lower_material's first half: the programs it writes. The same results.
[[nodiscard]] sl_result lower_programs(const Specialization& special, const ShaderVariant& variant,
                                       LoweredPrograms* out, material_ir::Error* error);

} // namespace sonar::render
