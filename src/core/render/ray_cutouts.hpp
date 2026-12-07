// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What a ray sees of a cut-out (M6 step 17l.4): a draw whose material keeps fragments by an alpha test or cutoff is
// hit only where its alpha at the hit passes them, as its rasterized fragments are kept. Found on the CPU apart from
// the GPU's objects, for unit tests: each material's cut-out recipe, made once from its combiner; each texture's alpha
// mask, made once from its data; and each such draw's record at a present, which a ray receiver's candidate test
// reads at a hit (material_lowering.cpp, ray_visibility).
//
// The alpha a recipe follows is a product of factors, as the combiner's alpha units take them: at most one texture's
// alpha at the mesh's first coordinates, through a matrix or as they are; at most one lighting channel's unlit alpha,
// the vertex's or the material's; and constants. Not the combiner run on the GPU (16y): a cut-out's alpha is a
// texture's alpha times a color's in nearly every GameCube material, and its test needs that much. A material whose
// alpha is more is not followed, and its draws do not cast (RayCover::cutout_unseen).

#include "render/hit_records.hpp"
#include "render/ray_place.hpp"
#include "render/sink.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// A factor a recipe's alpha takes that is the same at every hit of a draw, read from its values at a present.
enum class CutoutConstant : uint8_t {
    konst,    // a konst alpha selection (sl_combiner_konst): a fraction, or a konst color's component
    reg,      // a register's starting alpha (sl_combiner_params.registers), PREV to REG2 as 0 to 3
    material, // a lighting channel's material alpha (sl_combiner_params.material), channel 0 or 1
    color,    // the draw's color's alpha (sl_draw_desc.color), for a material without a combiner
};
struct CutoutFactor {
    CutoutConstant kind = CutoutConstant::konst;
    uint8_t value = 0; // the selection, register or channel
};

// How a cut-out material's alpha is found at a hit, from its combiner, at its make:
// - followed: its alpha is such a product; otherwise none of the rest is set and its draws never cast.
// - texture: the draw's texture slot whose alpha it takes, sampled at the mesh's first coordinates as they are or
//   through generator, a matrix generator of them neither projected nor normalized, with no indirect lookup on the
//   stage and the alpha through its swap table as it is; none: no texture's.
// - vertex: it takes the vertex's alpha (color 0's), through channel 0 unlit from the vertex, or with no lighting
//   channels the mesh's color 0 as it is.
// - zero: a factor is 0, so the alpha is 0 at every hit.
// - factors: the constants it takes.
// - pass: bit a of word a / 32 where an alpha of a, 0 to 255, passes the material's alpha test and cutoff.
// Without a combiner: slot 0 at the first coordinates as they are, the vertex's alpha and the draw color's alpha, and
// its cutoff alone.
struct CutoutRecipe {
    static constexpr uint8_t none = 0xFF;
    static constexpr uint32_t max_factors = 4;
    bool followed = false;
    bool vertex = false;
    bool zero = false;
    bool combiner = false; // made from a combiner; else the fixed function's
    bool channels = false; // the combiner has lighting channels, so the vertex's alpha is channel 0's
    uint8_t texture = none;
    uint8_t generator = none;
    uint8_t factor_count = 0;
    CutoutFactor factors[max_factors] = {};
    uint32_t pass[8] = {};
};
CutoutRecipe cutout_recipe(const Material& material);
// The pass set of an alpha test (sl_combiner_desc.alpha_test, alpha_comp, alpha_ref and alpha_op; with test 0 every
// alpha passes) and a cutoff (sl_material_desc.alpha_cutoff; 0: none), into pass.
void cutout_pass(bool test, const uint8_t (&comp)[2], const uint8_t (&ref)[2], uint8_t op, float cutoff,
                 uint32_t (&pass)[8]);
inline bool cutout_passes(const uint32_t (&pass)[8], uint32_t alpha) { return (pass[alpha >> 5] >> (alpha & 31)) & 1u; }

// GX's product of two alphas, 0 to 255: (a * (b + (b >> 7))) >> 8.
inline uint32_t cutout_multiply(uint32_t a, uint32_t b) { return (a * (b + (b >> 7))) >> 8; }

// The product of a recipe's constants from a draw's values, 0 to 255: params (null: all 0) and its color.
uint32_t cutout_constant(const CutoutRecipe& recipe, const sl_combiner_params* params, const sl_vec4& color);

// A texture's alpha as cut-outs read it, at most max_mask_side texels a side: a texture whose every alpha is 255 is
// solid, and needs no mask; one whose data rays cannot read (a copy target, a format without a decoder here, no data)
// is unknown, and draws that take its alpha do not cast. A mask holds the largest level, or where a side is larger
// than max_mask_side, its texels at every 2^k-th column and row, with k the least that fits it; one alpha a byte,
// four to a word, the first in the low byte, row after row.
enum class CutoutMaskKind : uint8_t { solid, mask, unknown };
inline constexpr uint32_t max_mask_side = 256;
struct CutoutMask {
    CutoutMaskKind kind = CutoutMaskKind::unknown;
    uint32_t width = 0, height = 0;
};
// From a texture's data (Texture's format, sides and levels, data as the sink's texture_created reads it), its words
// into out. False when out of memory.
bool cutout_mask(const Texture& texture, const void* data, Vector<uint32_t>& out, CutoutMask& mask);
// Whether a texture's level 0 is completely opaque (solid), has any alpha below 255 (mask), or cannot be inspected
// (unknown), without allocating a bitmask.
CutoutMaskKind cutout_alpha_kind(const Texture& texture, const void* data);
inline uint32_t cutout_mask_words(const CutoutMask& m) {
    return m.kind == CutoutMaskKind::mask ? (m.width * m.height + 3) / 4 : 0;
}

// A cut-out draw's record, at its instance's custom index, as the candidate test reads it: 20 words.
inline constexpr uint32_t cutout_vertex_alpha = 1u << 4; // flags: times the vertex's alpha
struct CutoutRecord {
    uint32_t attributes; // its mesh's first vertex in the cut-outs' words (hit_attributes, 6 words a vertex)
    uint32_t indices;    // its first index there; hit_none: the vertices three by three
    uint32_t first;      // the range's first element
    uint32_t mask;       // its texture's mask's first word there; hit_none: none, which reads 255
    uint32_t size;       // the mask's width, and its height << 16
    // Bits 0-1 and 2-3 how s and t wrap (sl_wrap), cutout_vertex_alpha, bits 8-15 the constant's alpha.
    uint32_t flags;
    float matrix[2][3]; // the mesh's first coordinates (s, t, 1) to the texture's, 0 to 1 across it, rows s and t
    uint32_t pass[8];
};
static_assert(sizeof(CutoutRecord) == 80);
inline constexpr uint32_t cutout_record_words = sizeof(CutoutRecord) / 4;

// How a draw of a cut-out material covers: its recipe, its texture's mask (null: it samples none, or the slot is
// empty), whether its mesh's attributes are in the words (mesh_ready) and every vertex alpha is 255 (mesh_solid), and
// its constant. Rays test a cut-out at its hits where an alpha factor varies over it; otherwise it is whole where its
// constant alpha passes, and unseen where it does not or its alpha cannot be followed.
RayCover cutout_cover(const CutoutRecipe& recipe, const CutoutMask* mask, bool mesh_ready, bool mesh_solid,
                      uint32_t constant);

// A draw's mesh as its cut-out's cover and record read it: whether it has first coordinates, color 0 and color 1.
struct CutoutMeshFacts {
    bool uv = false, color0 = false, color1 = false;
};
// The texture slot whose alpha a cut-out draw takes, CutoutRecipe::none for none: the recipe's, unless the draw
// binds no texture there or, without a combiner, has no coordinates to sample one at.
uint32_t cutout_slot(const CutoutRecipe& recipe, const sl_draw_desc& d, bool uv);
// How a draw of a cut-out material covers (cutout_cover), from its values: its constant, and the vertex's alpha as
// the hits read it, color 0's or white where it has none; unseen where a lighting channel takes the mesh's color 1
// alone, which they do not read, and a constant 0 where a combiner without channels reads a color 0 the mesh has not.
// mask: the mask of the texture its slot binds, null for none.
RayCover cutout_draw_cover(const CutoutRecipe& recipe, const sl_draw_desc& d, const CutoutMeshFacts& mesh,
                           const CutoutMask* mask, bool mesh_ready, bool mesh_solid);
// The transforms' ids of a cut-out draw's generator's texture matrix and post matrix (sl_draw_desc.texture_xforms),
// 0 for none.
void cutout_generator_xforms(const CutoutRecipe& recipe, const sl_draw_desc& d, uint32_t (&ids)[2]);
// A cut-out draw's record but for the places of its mesh and mask (attributes, indices, first and mask, which are
// hit_none and 0): its flags and pass set from its recipe and constant, and where its slot binds a texture, that
// texture's sides and mask (null where it was not made, which samples as white), its sampler's wraps, and the matrix
// of its generator's rows (null: the identity) by the texels its coordinates span.
CutoutRecord cutout_draw_record(const CutoutRecipe& recipe, const sl_draw_desc& d, uint32_t slot, uint32_t constant,
                                const CutoutMask* mask, uint32_t width, uint32_t height, const float (*texture)[4],
                                const float (*post)[4]);
// Whether a hit on a cut-out passes its alpha test there, on the CPU, as the GPU's candidate test finds it
// (material_lowering.cpp): the hit's first coordinates and vertex alpha (0 to 255), its triangle's vertices' weighed
// by its barycentrics; through the record's matrix and wraps to its mask's nearest texel, read from words at the
// record's mask (count of them; a word past them reads 0), 255 where it has none; times the vertex's alpha where it
// takes it, then its constant; and that alpha's bit of its pass set.
bool cutout_hit_passes(const CutoutRecord& record, const uint32_t* words, size_t count, float s, float t, float alpha);

// Whether every vertex's alpha in hit_attributes' bytes is 255.
bool cutout_solid_vertices(const Vector<uint8_t>& attributes, uint32_t vertex_count);

// The words that hold the cut-outs' meshes' attributes and textures' masks, mirrored on the CPU for their upload: a
// HitArena's places, and the range written since the last upload. Not thread-safe: its owner locks it.
class CutoutWords {
  public:
    explicit CutoutWords(uint32_t max_words) : arena_(max_words) {}
    // A place of the words given, written; hit_none when it does not fit or out of memory.
    uint32_t put(const uint32_t* words, uint32_t count);
    void free(uint32_t at, uint32_t count) { arena_.free(at, count); }
    const Vector<uint32_t>& words() const { return words_; }
    uint32_t capacity() const { return arena_.capacity(); }
    uint32_t used() const { return arena_.used(); }
    // The words written since the last clear_written: [first, end), empty where first == end.
    uint32_t written_first() const { return first_; }
    uint32_t written_end() const { return end_; }
    void clear_written() { first_ = end_ = 0; }

  private:
    HitArena arena_;
    Vector<uint32_t> words_;
    uint32_t first_ = 0, end_ = 0;
};

} // namespace sonar::render
