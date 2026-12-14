// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// What a reflected ray sees of the draw it hits (M6 step 17m.1), found on the CPU apart from the GPU's objects, for
// unit tests: each material's hit recipe, made once from its combiner; each draw's hit record at a present, from its
// recipe and values; each traced mesh's attributes as the reflections' trace reads them
// (effects_reflect_rays.frag.glsl); and the places of those attributes in the one buffer that holds them all.
//
// A hit's albedo is the recipe's product, the same at every hit of a draw: the texture's small copy
// (render/hit_textures.hpp) at the mesh's first coordinates through the record's matrix, times the rasterized color,
// times the constant. Not the combiner run on the GPU (16y): a GameCube material is a few stages, most a texture times
// a color, and a hit seen in a reflection, at half size, needs that much.

#include "render/sink.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// A place, layer or index that is none.
inline constexpr uint32_t hit_none = 0xFFFFFFFFu;

// HitRecipe.flags and HitRecord.flags, as the trace reads them.
inline constexpr uint32_t hit_rasterized = 1u;      // times the rasterized color
inline constexpr uint32_t hit_lit = 2u;             // the rasterized color is lit: its material times its light
inline constexpr uint32_t hit_vertex_material = 4u; // its material color is the vertex's, not the record's
inline constexpr uint32_t hit_vertex_ambient = 8u;  // its ambient color is the vertex's, not the record's
inline constexpr uint32_t hit_channel = 64u;        // a lighting channel gives it, which the added lights reach
inline constexpr uint32_t hit_blended = 128u;       // alpha-blended translucent draw
inline constexpr uint32_t hit_additive = 256u;      // additive emissive draw (src_alpha * rgb + dst)
inline constexpr uint32_t hit_add_one = 512u;       // unweighted additive emissive draw (1 * rgb + dst)
inline constexpr uint32_t hit_alpha_tex = 1024u;    // blended draw's alpha takes texture alpha
inline constexpr uint32_t hit_alpha_ras = 2048u;    // blended draw's alpha takes rasterized alpha
inline constexpr uint32_t hit_alpha_const = 4096u;  // blended draw's alpha takes record.constant.a
inline constexpr uint32_t hit_effect_proxy = 8192u; // 3-plane crossed-quad proxy weighted by dot(n,dir)^2
// The recipe's alone: the constant is the draw's color (a material without a combiner), and the rasterized color is
// color channel 1's.
inline constexpr uint32_t hit_draw_color = 16u;
inline constexpr uint32_t hit_channel1 = 32u;
inline constexpr uint32_t hit_record_flags = hit_rasterized | hit_lit | hit_vertex_material | hit_vertex_ambient |
                                             hit_channel | hit_blended | hit_additive | hit_add_one | hit_alpha_tex |
                                             hit_alpha_ras | hit_alpha_const | hit_effect_proxy;

// What a material's hits are, from its combiner, at its make:
// - texture: the draw's texture slot the first stage samples whose color unit takes its texture's color or alpha, kept
//   where its coordinates are the mesh's first, as they are or through a matrix generator of them neither projected
//   nor normalized, with no indirect lookup on the stage; generator the generator, or none for the mesh's coordinates
//   as they are. Else none.
// - hit_rasterized: a stage's color unit up to and including the last that writes PREV takes the rasterized color,
//   of color 0 or 1 (hit_channel1); with lighting channels, hit_channel and that channel's lit flag and sources. A
//   channel that gives zero is not taken.
// - the constant: what the textured stage's color unit takes of KONST (konst, its selection) or a register's starting
//   value (reg, REG0 to REG2 as 1 to 3), or else the first stage's up to the last that writes PREV; none otherwise.
// Without a combiner: slot 0 at the first coordinates as they are, the vertex color and the draw's color.
struct HitRecipe {
    static constexpr uint8_t none = 0xFF;
    uint8_t texture = none;
    uint8_t generator = none;
    uint8_t konst = none;       // sl_combiner_konst, or 8 to 11
    uint8_t reg = 0;            // 0: none
    uint8_t alpha_konst = none; // blended alpha stage's konst_alpha selection
    uint8_t alpha_reg = 0;      // blended alpha stage's REG0 to REG2 (1 to 3), 0: none
    uint32_t flags = 0;         // hit_*
};
HitRecipe hit_recipe(const Material& material);

// A draw's record, one for each instance of a top level, at its custom index: 16 words, as the trace reads them.
struct HitRecord {
    uint32_t attributes; // the mesh's first vertex in the attributes, in words
    uint32_t indices;    // its first index in the attributes, in words; hit_none: the vertices three by three
    uint32_t first;      // the range's first element
    uint32_t positions;  // a skinned draw's first position, in floats, in the skinned positions; hit_none: rigid
    uint32_t layer;      // its texture's layer of small copies; hit_none: none, which reads white
    float matrix[2][3];  // the mesh's first coordinates (s, t, 1) to the copy's, rows s and t
    uint32_t constant;   // RGBA8, red in the low byte, as are the two below; white for none
    uint32_t material;   // the rasterized channel's material color, where it is not the vertex's
    uint32_t ambient;    // its ambient color, the same way
    uint32_t flags;      // hit_record_flags
    uint32_t sampling;   // how the copy is sampled: hit_sampling's
};
static_assert(sizeof(HitRecord) == 64);

// Where a draw's mesh lies in the attributes and its range in the mesh, and a skinned draw's positions.
struct HitPlace {
    uint32_t attributes = hit_none;
    uint32_t indices = hit_none;
    uint32_t first = 0;
    uint32_t positions = hit_none;
};

// The 2 x 3 matrix that takes a draw's first coordinates (s, t, 1) to its texture's, by the generator's texture
// matrix and post matrix (sl_draw_desc.texture_xforms; null: the identity), each three rows of four applied to
// (s, t, 1, 1), and scaled by the texels its coordinates span over its texture's size (sl_combiner_params.
// texcoord_size; 1 for 0).
void hit_matrix(const float (*texture)[4], const float (*post)[4], float scale_s, float scale_t, float (&out)[2][3]);

// RGBA8 of four values 0 to 1, rounded, red in the low byte.
uint32_t hit_rgba8(float r, float g, float b, float a);

// The recipe's constant from the draw's values: params (null: all 0) or the draw's color; white for none.
uint32_t hit_constant(const HitRecipe& recipe, const sl_combiner_params* params, const sl_vec4& color);

// HitRecord.sampling: the draw's wraps of s and t (sl_wrap) in bits 0 to 1 and 2 to 3, and its texture's channels as
// the copy holds them in bits 4 to 5: 0 RGBA, 1 red as all four (a one-channel texture), 2 red as color and green as
// alpha (a two-channel one), as the draws sample them.
inline constexpr uint32_t hit_swizzle_rgba = 0, hit_swizzle_rrrr = 1, hit_swizzle_rrrg = 2;
constexpr uint32_t hit_sampling(uint32_t wrap_s, uint32_t wrap_t, uint32_t swizzle) {
    return (wrap_s & 3u) | (wrap_t & 3u) << 2 | (swizzle & 3u) << 4;
}

// A draw's record by its recipe, its place, its values (null: all 0), its matrix, its texture's layer (hit_none:
// none, or none sampled) and how the layer is sampled (hit_sampling). The rasterized channel's material and ambient
// colors are params' for its channel.
HitRecord hit_record(const HitRecipe& recipe, const HitPlace& place, const sl_combiner_params* params,
                     const sl_vec4& color, const float (&matrix)[2][3], uint32_t layer, uint32_t sampling = 0);

// A traceable mesh's attributes (ray_kind not none) as the trace reads them: vertex_count vertices of 24 bytes, its
// position in the mesh's space as three floats (0 for a skinned mesh, whose positions are skinned each present), its
// first coordinates (SL_VERTEX_TEXCOORD) as two floats, 0 where it has none, and color 0 (SL_VERTEX_COLOR) as RGBA8,
// white where it has none; then with indices index_count of 32 bits from index_offset, in bytes, clamped to
// vertex_count as the ray input's are. A value that is not finite reads 0.
struct HitAttributes {
    uint32_t vertex_count = 0;
    uint32_t index_count = 0; // 0: none
    uint32_t index_offset = 0;
};
inline constexpr uint32_t hit_vertex_bytes = 24;
// Into out; false when the mesh is not traceable, its data is NULL, or out of memory.
bool hit_attributes(const Mesh& mesh, const void* vertices, const void* indices, Vector<uint8_t>& out,
                    HitAttributes& layout);
// The attributes a mesh's vertex's 24 bytes are read from: its position (none where positions is false), its first
// coordinates and color 0.
struct HitVertexFormat {
    const sl_vertex_attribute* position = nullptr;
    const sl_vertex_attribute* uv = nullptr;
    const sl_vertex_attribute* color = nullptr;
};
HitVertexFormat hit_vertex_format(const Mesh& mesh, bool positions);
// One vertex's 24 bytes, as hit_attributes writes them, from its bytes in the mesh.
void hit_vertex(const HitVertexFormat& format, const uint8_t* vertex, uint8_t (&out)[hit_vertex_bytes]);

// The places of the meshes' attributes in the one buffer, in words: first fit, freed places merged with their
// neighbours, the buffer doubled when nothing fits, at most max_words.
class HitArena {
  public:
    explicit HitArena(uint32_t max_words) : max_(max_words) {}
    // A place of words, or hit_none when it does not fit in max_words or out of memory; the buffer's size, capacity(),
    // may have doubled, by which the buffer is grown with its words kept.
    uint32_t take(uint32_t words);
    // A place take gave, with its words, freed.
    void free(uint32_t at, uint32_t words);
    uint32_t capacity() const { return capacity_; }
    uint32_t used() const { return used_; }

  private:
    struct Span {
        uint32_t at, words;
    };
    Vector<Span> free_; // by place
    uint32_t capacity_ = 0;
    uint32_t used_ = 0;
    uint32_t max_;
};

} // namespace sonar::render
