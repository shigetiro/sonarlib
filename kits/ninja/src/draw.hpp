// SPDX-License-Identifier: GPL-3.0-or-later
// What the chunk draw (draw.cpp), the Ginja draw (ginja_draw.cpp) and the screen draws (screen.cpp) share: the draw
// object, with its material cache, the materials it found this frame and the buffers a draw reuses, GX's pixel state
// as core's (pixel.cpp), and the helpers they read.
#pragma once

#include "compile.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/fmt/gx/material.h>
#include <sonar/kit/ninja/ninja.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace sonar::ninja {

// Stage 0's swaps (GXSetTevSwapMode of GXSetTevSwapModeTable's tables): swapped, it reads the rasterized colour through
// ras and its texture's sample through texture, each the channel red, green, blue and alpha read, 0 red to 3 alpha;
// unswapped, each channel as itself, and the tables are zero.
struct Swap {
    uint8_t swapped = 0;
    uint8_t ras[4] = {};
    uint8_t texture[4] = {};
    bool operator==(const Swap&) const = default;
};
static_assert(sizeof(Swap) == 9);

// A desc's swap fields: swapped 0 or 1, and swapped, each channel 0 to 3.
bool valid_swap(uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]);
// The swap of a desc's valid fields, Swap{} where unswapped or where both tables are the identity.
Swap swap_of(uint8_t swapped, const uint8_t (&ras)[4], const uint8_t (&texture)[4]);
// A swapped key's stage 0 reads through tables 1 and 2, which take its swaps in place of GXInit's; c has its stages.
void apply_swap(const Swap& swap, sl_combiner_desc& c);

// What a chunk section draws with: the material's key.
struct Key {
    uint8_t textured = 0;     // MODULATE with texture 0, not PASSCLR
    uint8_t env = 0;          // coordinates from the normals
    uint8_t lit = 0;          // COLOR0's lighting
    uint8_t material_vtx = 0; // the material colour from the vertex
    uint8_t lights = 0;       // the lit channel's lights
    uint8_t blend = 0;        // GX_BM_BLEND, not GX_BM_NONE
    uint8_t src = 0, dst = 0; // GX's blend factors, with blend
    uint8_t early = 0;        // GXSetZCompLoc(GX_TRUE)
    uint8_t write = 0;        // depth writes
    uint8_t reference = 0;    // the alpha test's
    uint8_t cull = 0;         // sl_cull
    uint8_t fog = 0;          // sl_fog
    uint8_t fog_range = 0;
    Swap swap; // stage 0's
    bool operator==(const Key&) const = default;
};
static_assert(sizeof(Key) == 23);

// What a Ginja record draws with: the material's key, its combiner and material as fields, each 0 where unused.
struct GinjaKey {
    uint8_t stage_count = 0;    // 1 to 15
    uint8_t texgen_count = 0;   // 0 to 8
    uint8_t channel_count = 0;  // 0 to 2
    uint8_t lights = 0;         // the lit channels' lights
    uint8_t stages[16][4] = {}; // per stage: its binding or SL_COMBINER_NO_TEXTURE, coordinates, sl_channel, GX op
    uint8_t texgens[8][5] = {}; // per generator: sl_texgen_type, source, projected, abc1, light
    uint8_t lit = 0;            // both channels' lighting, as one kind 2 word sets them
    uint8_t ambient_source = 0; // sl_channel_source
    uint8_t material_source = 0;
    uint8_t blend = 0;         // sl_blend
    uint8_t equation[6] = {};  // sl_blend_equation's, with SL_BLEND_CUSTOM
    uint8_t write = 0;         // sl_combiner_write
    uint8_t flags = 0;         // SL_MATERIAL_*
    uint8_t depth_compare = 0; // sl_depth_compare
    uint8_t early = 0;         // the combiner's early_depth
    uint8_t alpha_test = 0;    // and the four fields after it, the combiner's
    uint8_t alpha_comp[2] = {};
    uint8_t alpha_ref[2] = {};
    uint8_t alpha_op = 0;
    uint8_t fog = 0; // sl_fog
    uint8_t fog_range = 0;
    uint8_t cull = 0; // sl_cull
    uint8_t reserved = 0;
    Swap swap; // stage 0's
    // Its bytes compared at once: a memo find compares the key it hits, and member by member that cost as much as the
    // rest of the find. Equal bytes are equal fields, as the key has no padding and no floats.
    bool operator==(const GinjaKey& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};
static_assert(sizeof(GinjaKey) == 141 && std::has_unique_object_representations_v<GinjaKey>);

// What a draw with GX's indirect stages draws with: its Ginja key, and its indirect lookups and the stages' uses of
// them as the combiner's fields. Only draws that use one take it, so the Ginja keys stay as they were.
struct IndirectKey {
    GinjaKey base;
    uint8_t indirect_count = 0;          // 0 to 4
    uint8_t indirects[4][4] = {};        // per lookup: its binding, coordinates, scale_s and scale_t
    uint8_t stage_indirects[16][8] = {}; // per stage: sl_combiner_stage_indirect's fields in its order
    uint8_t reserved[2] = {};
    bool operator==(const IndirectKey& o) const { return std::memcmp(this, &o, sizeof *this) == 0; } // as GinjaKey's
};
static_assert(sizeof(IndirectKey) == 288 && std::has_unique_object_representations_v<IndirectKey>);

struct Entry {
    sl_material material{};
    uint32_t frame = 0; // the draw's frame it was last found in the cache
};

// What the strips leave a chunk section to draw with.
struct State {
    Key key;
    uint8_t material[4] = {}; // the channel's material register, RGBA
    int32_t texture = -1;
    uint8_t wrap_s = 1, wrap_t = 1;
    bool skip = false;          // the pass leaves it out
    bool changed = false;       // the masks give its strips another path or lighting than the compile's
    bool hidden = false;        // the desc's drawn_nodes leaves its node out
    bool moved = false;         // the desc's uv offsets move its texture coordinates
    bool snap = false;          // unblended (SL_NINJA_UV_SNAP)
    int16_t uv_s = 0, uv_t = 0; // their sum
};

// The 16-bit sum of two steps, as the console's coordinates wrap.
constexpr int16_t wrap16(int32_t a, int32_t b) {
    return static_cast<int16_t>(static_cast<uint16_t>(static_cast<uint32_t>(a) + static_cast<uint32_t>(b)));
}

constexpr uint32_t known_uv_flags = SL_NINJA_UV_UNCLAMP | SL_NINJA_UV_SNAP;

// A desc's uv offsets: NULL only with none, each of a node of the model and of flags the kit knows.
inline bool valid_uv_offsets(const sl_ninja_uv_offset* offsets, uint32_t count, size_t nodes) {
    if (!offsets)
        return count == 0;
    for (uint32_t i = 0; i < count; ++i)
        if (offsets[i].node >= nodes || (offsets[i].flags & ~known_uv_flags) != 0)
            return false;
    return true;
}

// A desc's motion: a finite frame, and a loop of 0 frames for none or finite and above 0.
inline bool valid_motion(float frame, float frames) {
    return std::isfinite(frame) && std::isfinite(frames) && frames >= 0.0f;
}

// Gives each of a draw's node transforms the desc's motion phase, where it has a motion; the view joint, none.
inline sl_result set_motion_phases(sl_frame* frame, const sl_xform* joints, uint32_t count, uint32_t view_joint,
                                   float motion_frame, float motion_frames) {
    for (uint32_t i = 0; motion_frames > 0.0f && i < count; ++i) {
        if (i == view_joint)
            continue;
        const sl_result r = sl_xform_set_phase(frame, joints[i], motion_frame, motion_frames);
        if (r != SL_OK)
            return r;
    }
    return SL_OK;
}

// The node a write to node's model is kept under, as the compiles keep it: the first drawn node with that model, none
// when no node draws it.
inline uint32_t written_node(const sl_ninja_model& model, uint32_t node) {
    const uint32_t address = model.nodes[node].model;
    for (uint32_t i = 0; address != 0 && i < model.nodes.size(); ++i)
        if (model.nodes[i].model == address && (model.nodes[i].flags & SL_NINJA_MODEL_NODE_DRAWN) != 0)
            return i;
    return none;
}

// A Ginja array's move: the sum of the desc's offsets that reach it, and the transform of it alone, at the fraction
// of the first visit that read it through the identity.
struct UvSum {
    int16_t s = 0, t = 0;
    bool moved = false, snap = false;
    uint8_t frac = 0;
    sl_xform shared{};
};

// The frame mesh vertex of a CPU section.
struct CpuVertex {
    float position[3];
    float normal[3];
    uint8_t colour[4];
    float uv[2];
};
static_assert(sizeof(CpuVertex) == 36);

// A Ginja generator's texture matrix (GinjaVisitDraw::matrices): the identity, texture matrix k as 1 + k, or the
// node's environment matrix.
constexpr uint8_t matrix_identity = 0;
constexpr uint8_t matrix_environment = 11;

constexpr uint32_t texture_matrices = 10; // GX_TEXMTX0 to GX_TEXMTX9, which a generator's table names

// GXSetTevOrder's channels as core's: GX_COLOR0, GX_COLOR1, GX_ALPHA0, GX_ALPHA1, GX_COLOR0A0, GX_COLOR1A1,
// GX_COLOR_ZERO, GX_ALPHA_BUMP and GX_ALPHA_BUMPN, the rasterized colour each stage reads.
inline constexpr uint8_t stage_channel[9] = {SL_COLOR0A0, SL_COLOR1A1,   SL_COLOR0A0,   SL_COLOR1A1,   SL_COLOR0A0,
                                             SL_COLOR1A1, SL_COLOR_ZERO, SL_ALPHA_BUMP, SL_ALPHA_BUMPN};

// GX's null coordinate, texture map and channel, as a given stage names them.
constexpr uint8_t gx_null = 0xFF;
constexpr uint32_t gx_texmtx0 = 30, gx_identity = 60; // GX_TEXMTX0 (each next 3 on) and GX_IDENTITY

// GinjaKey's stage modes, which keep the bytes of PASSCLR (0) and MODULATE (1) as the keys were before the others,
// and sl_ninja_tev_mode's as them.
constexpr uint8_t key_passclr = 0, key_modulate = 1, key_decal = 2, key_blend = 3, key_replace = 4;
inline constexpr uint8_t mode_key[5] = {key_modulate, key_decal, key_blend, key_replace, key_passclr};

// The stages and generators a draw is given (sl_ninja_ginja_desc.stages, sl_ninja_screen_tev.stages), by stage and
// coordinate, and the texture each map holds by them.
struct Given {
    const sl_ninja_ginja_stage* stages[SL_COMBINER_MAX_STAGES] = {};
    uint32_t texgens[SL_COMBINER_MAX_TEXGENS] = {}; // as kind 10 words
    uint8_t texgen_set = 0;                         // bit n: texgens[n] was given
    const sl_texture_binding* maps[8] = {};         // the first given stage's texture of each map
};

// Reads given stages and generators into given: false for one GX would misread, one given twice, or NULL entries
// with a count.
bool given_stages(const sl_ninja_ginja_stage* stages, uint32_t stage_count, const sl_ninja_ginja_texgen* texgens,
                  uint32_t texgen_count, Given& given);

// A kind 10 word's generator as core's, and the texture matrix it names (GinjaVisitDraw::matrices): of the first
// texture_matrix_count, and with environment, matrix 4 as the node's environment matrix.
void texgen_of(uint32_t word, bool environment, uint32_t texture_matrix_count, uint8_t out[5], uint8_t& matrix);

// GXSetIndTexMtx's entry as the GPU holds it: 1024 times it, truncated as fctiwz truncates (NaN 0, saturated past 32
// bits), its low 11 bits signed.
int16_t indirect_entry(float x);

// Indirect stages and the stages' uses of them as GX takes them: at most 4 and 16, NULL only with no entries, each
// field in its GX argument's range, each stage's use given once, and the scale exponents -17 to 14.
bool valid_indirects(const sl_ninja_indirect_stage* indirects, uint32_t indirect_count,
                     const sl_ninja_tev_indirect* uses, uint32_t use_count, const int8_t (&exps)[3]);

// The uses of the stages below stage_count as IndirectKey::stage_indirects holds them, GXSetTevDirect's, all zero, for
// a stage given none: whether any stage takes one.
bool stage_uses(const sl_ninja_tev_indirect* uses, uint32_t use_count, uint32_t stage_count, uint8_t (&out)[16][8]);

// The indirect matrices and their scale exponents into p, as the GPU holds them.
void indirect_values(const float (&matrices)[3][2][3], const int8_t (&exps)[3], sl_combiner_params& p);

// What a Ginja record's draw takes, per drawn visit: its material, values, textures and texture matrices.
struct GinjaVisitDraw {
    GinjaKey key;
    uint32_t visit = 0; // index in the run's visits
    sl_material material{};
    sl_combiner_params params{};
    sl_texture_binding bindings[SL_DRAW_MAX_TEXTURES] = {};
    sl_xform texture_xforms[SL_COMBINER_MAX_TEXGENS] = {};
    uint8_t matrices[SL_COMBINER_MAX_TEXGENS] = {}; // per generator: matrix_identity, 1 + k or matrix_environment
    uint8_t binding_count = 0;
    uint8_t texture_xform_count = 0;
    uint8_t lights = 0;                // the section takes the draw's lights
    uint8_t indirect = 0;              // its stages take a use of the desc's indirect stages: it draws an IndirectKey
    uint8_t indirect_bindings[4] = {}; // with indirect, each indirect stage's binding
};

// The material colour a material parameter or chunk sets in the shadow pass.
inline constexpr uint8_t shadow_material[4] = {0, 0, 0, 0x7F};
inline const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};

// GX's blend factors as core's: a source's 2 and 3 read the target's colour, a destination's the fragment's.
inline constexpr uint8_t source_factor[8] = {
    SL_BLEND_FACTOR_ZERO,      SL_BLEND_FACTOR_ONE,           SL_BLEND_FACTOR_DST_COLOR, SL_BLEND_FACTOR_INV_DST_COLOR,
    SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA};
inline constexpr uint8_t destination_factor[8] = {
    SL_BLEND_FACTOR_ZERO,      SL_BLEND_FACTOR_ONE,           SL_BLEND_FACTOR_SRC_COLOR, SL_BLEND_FACTOR_INV_SRC_COLOR,
    SL_BLEND_FACTOR_SRC_ALPHA, SL_BLEND_FACTOR_INV_SRC_ALPHA, SL_BLEND_FACTOR_DST_ALPHA, SL_BLEND_FACTOR_INV_DST_ALPHA};

// a * b, both affine.
inline sl_mat34 multiply(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j)
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
        r.m[i][3] += a.m[i][3];
    }
    return r;
}

// A chunk model's joint as a draw of it sets it, world space, when node i's matrix is matrices[i], eye space, and
// inverse is world from eye: a node's joint inverse times its matrix, and the view joint inverse alone.
sl_mat34 joint_world(const sl_ninja_model& model, const sl_mat34* matrices, const sl_mat34& inverse, uint32_t joint);

// convert_color_f32_to_u8: a paired-single store of scale 8, v * 256 saturated to 0 to 255 and truncated.
inline uint8_t quantize(float v) {
    v *= 256.0f;
    if (!(v > 0.0f))
        return 0;
    if (v >= 255.0f)
        return 255;
    return static_cast<uint8_t>(v);
}

// GX's front faces are clockwise as the compiles' triangles wind; core's back faces are.
inline uint8_t core_cull(uint8_t gx) {
    return gx == SL_GX_CULL_FRONT ? SL_CULL_BACK : gx == SL_GX_CULL_BACK ? SL_CULL_FRONT : SL_CULL_NONE;
}

// GX's pixel state, as GXSetBlendMode, GXSetZMode, GXSetZCompLoc and GXSetAlphaCompare set it: what the Ginja
// draw follows through a model's records, and what the screen draws take from the seam's record.
struct Gx {
    uint8_t blend_mode = 0, source = 0, destination = 0, logic_op = 0;
    uint8_t depth_test = 0, depth_compare = 0, depth_write = 0, early = 0;
    uint8_t alpha_compare[2] = {}, alpha_reference[2] = {}, alpha_op = 0;

    void blend(uint32_t mode, uint32_t src, uint32_t dst, uint32_t op) {
        blend_mode = static_cast<uint8_t>(mode);
        source = static_cast<uint8_t>(src);
        destination = static_cast<uint8_t>(dst);
        logic_op = static_cast<uint8_t>(op & 15u); // GXSetBlendMode keeps 4 bits
    }
    void blend(uint32_t word) { blend((word & 0xC000u) >> 14, (word & 0x3800u) >> 11, (word & 0x700u) >> 8, word); }
    void z(uint8_t test, uint8_t compare, uint8_t write) {
        depth_test = test;
        depth_compare = compare;
        depth_write = write;
    }
    void alpha(uint8_t c0, uint8_t r0, uint8_t op, uint8_t c1, uint8_t r1) {
        alpha_compare[0] = c0;
        alpha_reference[0] = r0;
        alpha_op = op;
        alpha_compare[1] = c1;
        alpha_reference[1] = r1;
    }
    void alpha_greater(uint8_t reference) { // ginja_set_alpha_compare
        alpha(SL_GX_GREATER, reference, SL_GX_AOP_AND, SL_GX_ALWAYS, 0);
    }
};

// What GX's pixel state draws: something, nothing because the depth test passes nothing, or nothing because the draw
// changes nothing.
enum class Outcome : uint8_t { draws, never, nothing };

// The key's blend, writes and depth for GX's state. logic: a logic op drawn as a blend close to it (pixel.cpp).
Outcome blend_depth(const Gx& gx, GinjaKey& k, bool& logic);

// Whether GX's alpha test keeps every fragment.
bool keeps_all_alpha(const Gx& gx);

inline uint64_t make_id(uint64_t owner, uint32_t ordinal) { return owner ? sl_id_make(owner, ordinal) : 0; }

// Whether a desc's drawn_nodes, NULL for every node, has the node's bit.
inline bool node_drawn(const uint32_t* drawn_nodes, uint32_t node) {
    return !drawn_nodes || (drawn_nodes[node / 32] >> (node % 32) & 1u) != 0;
}

// The combiner and material each key draws with; c is what m.combiner points at.
void describe(const Key& k, sl_combiner_desc& c, sl_material_desc& m);
void describe(const GinjaKey& k, sl_combiner_desc& c, sl_material_desc& m);
void describe(const IndirectKey& k, sl_combiner_desc& c, sl_material_desc& m);

} // namespace sonar::ninja

struct sl_ninja_draw {
    sl_material_cache* cache = nullptr;
    uint32_t frame = 1;
    sonar::HashMap<sonar::ninja::Key, sonar::ninja::Entry> memo;
    sonar::HashMap<sonar::ninja::GinjaKey, sonar::ninja::Entry> ginja_memo;
    sonar::HashMap<sonar::ninja::IndirectKey, sonar::ninja::Entry> indirect_memo;
    sonar::Vector<sonar::ninja::State> states;
    sonar::Vector<sl_material> materials;
    sonar::Vector<sl_xform> joints;
    sonar::Vector<sl_instance_section> sections;
    sonar::Vector<sl_combiner_params> params;
    sonar::Vector<sl_texture_binding> bindings;
    sonar::Vector<sonar::ninja::CpuVertex> vertices;
    sonar::Vector<uint16_t> narrow;
    sonar::Vector<uint32_t> wide;
    sonar::Vector<uint32_t> chain;
    sonar::Vector<sonar::ninja::GinjaVisitDraw> visits; // the Ginja draw's, per visit of its run
    sonar::Vector<sl_xform> environments;               // the Ginja draw's, per node: texture matrix 4
    sonar::Vector<uint8_t> node_marks;                  // the Ginja draw's, per node: node_normal, node_environment
    sonar::Vector<sl_xform> uv_xforms;                  // per section, or per Ginja visit and generator: a moved one's
    sonar::Vector<sonar::ninja::UvSum> uv_sums;         // the Ginja draw's, per moved array
    sonar::Vector<uint32_t> written_nodes; // per uv offset, then per texture write or list write: its written_node
    sonar::Vector<uint8_t> taken;          // the chunk draw's, per list write: the bits of its mask it followed
    sonar::Vector<uint32_t> headers;       // the chunk draw's, per section: its strips' flags after the list writes
    // Cached view inverse across consecutive draws sharing the same camera matrix.
    bool has_cached_view = false;
    sl_mat34 cached_view{};
    sl_mat34 cached_view_inv{};
    // Tiny MRU cache for GinjaKey lookups to avoid hashing 141-byte keys on repeated prop/map draws.
    struct GinjaMru {
        sonar::ninja::GinjaKey key{};
        sl_material material{};
        uint32_t frame = 0;
        uint32_t sig = 0;
    };
    static constexpr uint32_t kGinjaMruSlots = 4u;
    GinjaMru ginja_mru[kGinjaMruSlots] = {};
    uint32_t ginja_mru_next = 0;

    static inline uint32_t ginja_key_sig(const sonar::ninja::GinjaKey& k) {
        uint32_t w0, w1, w2;
        std::memcpy(&w0, &k.stage_count, 4);
        std::memcpy(&w1, &k.stages[0][0], 4);
        std::memcpy(&w2, &k.lit, 4);
        return w0 ^ (w1 * 2654435761u) ^ (w2 * 2246822519u) ^ (static_cast<uint32_t>(k.fog) << 24) ^
               (static_cast<uint32_t>(k.cull) << 16) ^ (static_cast<uint32_t>(k.alpha_test) << 8) ^
               static_cast<uint32_t>(k.flags);
    }

    sl_ninja_draw() = default;
    sl_ninja_draw(const sl_ninja_draw&) = delete;
    sl_ninja_draw& operator=(const sl_ninja_draw&) = delete;
    ~sl_ninja_draw() { sl_material_cache_destroy(cache); }

    // The material for a key: found in the cache once a frame, so that the cache keeps it.
    sl_material material(const sonar::ninja::Key& key) { return find(memo, key); }
    sl_material material(const sonar::ninja::GinjaKey& key) {
        const uint32_t sig = ginja_key_sig(key);
        for (uint32_t i = 0; i < kGinjaMruSlots; ++i) {
            if (ginja_mru[i].frame == frame && ginja_mru[i].sig == sig && ginja_mru[i].key == key)
                return ginja_mru[i].material;
        }
        const sl_material m = find(ginja_memo, key);
        if (m.id != 0) {
            GinjaMru& slot = ginja_mru[ginja_mru_next++ & (kGinjaMruSlots - 1u)];
            slot.key = key;
            slot.material = m;
            slot.frame = frame;
            slot.sig = sig;
        }
        return m;
    }
    sl_material material(const sonar::ninja::IndirectKey& key) { return find(indirect_memo, key); }

  private:
    template <class K>
    sl_material find(sonar::HashMap<K, sonar::ninja::Entry>& memo_of, const K& key) {
        sonar::ninja::Entry* e = memo_of.find(key);
        if (e && e->frame == frame)
            return e->material;
        sl_combiner_desc combiner;
        sl_material_desc desc;
        sonar::ninja::describe(key, combiner, desc);
        const sl_material m = sl_material_cache_get(cache, &desc);
        if (m.id == 0)
            return m;
        if (!e) {
            const auto added = memo_of.try_emplace(key, sonar::ninja::Entry{});
            if (!added.value)
                return sl_material{};
            e = added.value;
        }
        e->material = m;
        e->frame = frame;
        return m;
    }
};
