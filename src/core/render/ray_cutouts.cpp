// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/ray_cutouts.hpp"

#include "render/texture_convert.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

// An alpha as a register holds it while the stages are followed: a product of factors, or not followed.
struct Alpha {
    bool followed = true;
    bool zero = false;
    bool vertex = false;
    uint8_t texture = CutoutRecipe::none;
    uint8_t generator = CutoutRecipe::none;
    bool textured = false;
    uint8_t factor_count = 0;
    CutoutFactor factors[CutoutRecipe::max_factors] = {};
};

Alpha unfollowed() {
    Alpha a;
    a.followed = false;
    return a;
}
Alpha zero_alpha() {
    Alpha a;
    a.zero = true;
    return a;
}
Alpha factor_alpha(CutoutConstant kind, uint8_t value) {
    Alpha a;
    a.factor_count = 1;
    a.factors[0] = {kind, value};
    return a;
}
// 1, as GX's 255 is in its products.
bool is_one(const Alpha& a) { return a.followed && !a.zero && !a.vertex && !a.textured && a.factor_count == 0; }

Alpha product(const Alpha& x, const Alpha& y) {
    if (!x.followed || !y.followed)
        return unfollowed();
    if (x.zero || y.zero)
        return zero_alpha();
    if ((x.vertex && y.vertex) || (x.textured && y.textured) ||
        x.factor_count + y.factor_count > CutoutRecipe::max_factors)
        return unfollowed();
    Alpha p = x;
    p.vertex = x.vertex || y.vertex;
    if (y.textured) {
        p.textured = true;
        p.texture = y.texture;
        p.generator = y.generator;
    }
    for (uint32_t f = 0; f < y.factor_count; ++f)
        p.factors[p.factor_count++] = y.factors[f];
    return p;
}

// The sum of two alphas where one is 0; not followed otherwise.
Alpha sum(const Alpha& x, const Alpha& y) {
    if (!x.followed || !y.followed)
        return unfollowed();
    if (x.zero)
        return y;
    if (y.zero)
        return x;
    return unfollowed();
}

// A stage's texture's alpha, where its coordinates are followed.
Alpha texture_alpha(const sl_combiner_desc& c, const sl_combiner_stage& st) {
    if (st.texture == SL_COMBINER_NO_TEXTURE)
        return Alpha{}; // reads 255
    if (st.texture >= 8 || st.tex_swap > 3 || c.swap[st.tex_swap][3] != 3 || st.indirect.lookup < c.indirect_count)
        return unfollowed();
    Alpha a;
    a.textured = true;
    a.texture = st.texture;
    if (!c.texgen_count) {
        if (st.texcoord != 0)
            return unfollowed();
        return a;
    }
    if (st.texcoord >= c.texgen_count)
        return unfollowed();
    const sl_combiner_texgen& g = c.texgens[st.texcoord];
    if (g.type != SL_TEXGEN_MATRIX || g.source != SL_TEXGEN_FROM_TEXCOORD0 || g.projected || g.normalize)
        return unfollowed();
    a.generator = st.texcoord;
    return a;
}

// A stage's rasterized alpha: its channel's, unlit, from the vertex or the material.
Alpha rasterized_alpha(const sl_combiner_desc& c, const sl_combiner_stage& st) {
    if (st.channel == SL_COLOR_ZERO)
        return zero_alpha();
    if ((st.channel != SL_COLOR0A0 && st.channel != SL_COLOR1A1) || st.ras_swap > 3 || c.swap[st.ras_swap][3] != 3)
        return unfollowed();
    const uint8_t n = st.channel == SL_COLOR1A1 ? 1 : 0;
    if (!c.channel_count) {
        if (n)
            return unfollowed(); // the mesh's color 1, which the words do not hold
        Alpha a;
        a.vertex = true;
        return a;
    }
    if (n >= c.channel_count)
        return zero_alpha();
    const sl_combiner_lighting& l = c.lighting[2 + n];
    if (l.lit)
        return unfollowed();
    if (l.material_source == SL_CHANNEL_FROM_VERTEX) {
        if (n)
            return unfollowed();
        Alpha a;
        a.vertex = true;
        return a;
    }
    return factor_alpha(CutoutConstant::material, n);
}

Alpha konst_alpha(uint8_t sel) {
    if (sel == SL_KCSEL_1)
        return Alpha{};
    if (sel < 8 || sel >= SL_KCSEL_K0_R)
        return factor_alpha(CutoutConstant::konst, sel);
    return zero_alpha(); // K0 to K3 read 0 in an alpha unit; 8 to 11 are not selections
}

void follow(const sl_combiner_desc& c, CutoutRecipe& r) {
    const uint32_t count = std::min<uint32_t>(c.stage_count, SL_COMBINER_MAX_STAGES);
    if (!count)
        return;
    Alpha regs[4];
    for (uint8_t reg = 0; reg < 4; ++reg)
        regs[reg] = factor_alpha(CutoutConstant::reg, reg);
    Alpha last = unfollowed();
    for (uint32_t s = 0; s < count; ++s) {
        const sl_combiner_stage& st = c.stages[s];
        const sl_combiner_unit& u = st.alpha;
        const auto input = [&](uint8_t in) -> Alpha {
            switch (in) {
            case SL_CA_APREV:
            case SL_CA_A0:
            case SL_CA_A1:
            case SL_CA_A2: return regs[in];
            case SL_CA_TEXA: return texture_alpha(c, st);
            case SL_CA_RASA: return rasterized_alpha(c, st);
            case SL_CA_KONST: return konst_alpha(st.konst_alpha);
            case SL_CA_ZERO: return zero_alpha();
            default: return unfollowed();
            }
        };
        Alpha out = unfollowed();
        if (u.op == SL_TEV_ADD && u.bias == SL_TB_ZERO && u.scale == SL_CS_SCALE_1) {
            // d + a (1 - c) + b c, followed where it is one product.
            const Alpha a = input(u.a), b = input(u.b), cc = input(u.c), d = input(u.d);
            if (cc.followed && cc.zero)
                out = sum(d, a);
            else if (is_one(cc))
                out = sum(d, b);
            else if (a.followed && a.zero)
                out = sum(d, product(b, cc));
        }
        if (u.dest < 4)
            regs[u.dest] = out;
        last = out;
    }
    if (!last.followed)
        return;
    r.followed = true;
    r.zero = last.zero;
    r.vertex = last.vertex && !last.zero;
    if (last.textured && !last.zero) {
        r.texture = last.texture;
        r.generator = last.generator;
    }
    r.factor_count = last.zero ? 0 : last.factor_count;
    std::copy(last.factors, last.factors + r.factor_count, r.factors);
}

bool compare(uint32_t a, uint8_t comp, uint8_t ref) {
    switch (comp) {
    case SL_ALPHA_COMPARE_NEVER: return false;
    case SL_ALPHA_COMPARE_LESS: return a < ref;
    case SL_ALPHA_COMPARE_EQUAL: return a == ref;
    case SL_ALPHA_COMPARE_LEQUAL: return a <= ref;
    case SL_ALPHA_COMPARE_GREATER: return a > ref;
    case SL_ALPHA_COMPARE_NEQUAL: return a != ref;
    case SL_ALPHA_COMPARE_GEQUAL: return a >= ref;
    default: return true;
    }
}

// A value as the sink reads a register or konst color's: its low 11 bits signed, clamped to 0 to 255.
uint32_t channel_value(int16_t v) {
    int32_t x = v & 0x7FF;
    if (x & 0x400)
        x -= 0x800;
    return static_cast<uint32_t>(std::clamp<int32_t>(x, 0, 255));
}

uint32_t factor_value(const CutoutFactor& f, const sl_combiner_params* params, const sl_vec4& color) {
    switch (f.kind) {
    case CutoutConstant::konst: {
        if (f.value < 8) {
            static constexpr uint8_t fractions[8] = {255, 223, 191, 159, 128, 96, 64, 32};
            return fractions[f.value];
        }
        return params ? channel_value(params->konst[f.value & 3][(f.value - SL_KCSEL_K0_R) >> 2]) : 0u;
    }
    case CutoutConstant::reg: return params ? channel_value(params->registers[f.value & 3][3]) : 0u;
    case CutoutConstant::material: return params ? params->material[f.value & 1][3] : 0u;
    case CutoutConstant::color: {
        const float w = std::isfinite(color.w) ? std::clamp(color.w, 0.0f, 1.0f) : 0.0f;
        return static_cast<uint32_t>(std::lround(w * 255.0f));
    }
    }
    return 0;
}

// A BC1, BC2 or BC3 level's alphas a block at a time, as its decoder gives them (texture_convert.hpp), the last block
// read kept for the next texel in it.
class BlockAlphas {
  public:
    BlockAlphas(sl_texture_format format, const uint8_t* in, uint32_t width)
        : format_(format), bytes_(format == SL_TEXTURE_BC1 ? 8u : 16u), blocks_x_((width + 3) / 4), in_(in) {}
    // Whether a block's first columns x rows texels, those inside the level, are all 255. A BC1 block of four colors
    // is, whatever its indices.
    bool opaque(uint32_t bx, uint32_t by, uint32_t columns, uint32_t rows) {
        const uint8_t* block = in_ + (size_t{by} * blocks_x_ + bx) * bytes_;
        if (format_ == SL_TEXTURE_BC1 && (block[0] | block[1] << 8) > (block[2] | block[3] << 8))
            return true;
        read(block);
        for (uint32_t y = 0; y < rows; ++y)
            for (uint32_t x = 0; x < columns; ++x)
                if (alphas_[y * 4 + x] != 255)
                    return false;
        return true;
    }
    uint8_t at(uint32_t x, uint32_t y) {
        read(in_ + (size_t{y / 4} * blocks_x_ + x / 4) * bytes_);
        return alphas_[(y % 4) * 4 + x % 4];
    }

  private:
    void read(const uint8_t* block) {
        if (block == last_)
            return;
        last_ = block;
        if (format_ == SL_TEXTURE_BC1)
            bc1_alphas(block, alphas_);
        else if (format_ == SL_TEXTURE_BC2)
            bc2_alphas(block, alphas_);
        else
            bc3_alphas(block, alphas_);
    }
    sl_texture_format format_;
    uint32_t bytes_, blocks_x_;
    const uint8_t* in_;
    const uint8_t* last_ = nullptr;
    uint8_t alphas_[16] = {};
};

// A mask's words from alpha_at(x, y), level 0's alpha at a texel, for a level a scan found an alpha below 255 in.
template <class AlphaAt>
bool sampled_mask(uint32_t w, uint32_t h, AlphaAt alpha_at, Vector<uint32_t>& out, CutoutMask& mask) {
    uint32_t shift = 0;
    while ((w >> shift) > max_mask_side || (h >> shift) > max_mask_side)
        ++shift;
    const uint32_t mw = std::max<uint32_t>(w >> shift, 1u), mh = std::max<uint32_t>(h >> shift, 1u);
    if (!out.resize((size_t{mw} * mh + 3) / 4))
        return false;
    std::memset(out.data(), 0, out.size() * 4u);
    for (uint32_t y = 0; y < mh; ++y)
        for (uint32_t x = 0; x < mw; ++x) {
            const uint32_t i = y * mw + x;
            out[i >> 2] |= uint32_t{alpha_at(std::min(x << shift, w - 1), std::min(y << shift, h - 1))}
                           << (8 * (i & 3));
        }
    mask.kind = CutoutMaskKind::mask;
    mask.width = mw;
    mask.height = mh;
    return true;
}

} // namespace

void cutout_pass(bool test, const uint8_t (&comp)[2], const uint8_t (&ref)[2], uint8_t op, float cutoff,
                 uint32_t (&pass)[8]) {
    std::memset(pass, 0, sizeof pass);
    for (uint32_t a = 0; a < 256; ++a) {
        bool kept = true;
        if (test) {
            const bool x = compare(a, comp[0], ref[0]), y = compare(a, comp[1], ref[1]);
            switch (op) {
            case SL_AOP_AND: kept = x && y; break;
            case SL_AOP_OR: kept = x || y; break;
            case SL_AOP_XOR: kept = x != y; break;
            default: kept = x == y; break;
            }
        }
        // Fragments below the cutoff are discarded.
        if (cutoff > 0.0f && static_cast<float>(a) / 255.0f < cutoff)
            kept = false;
        if (kept)
            pass[a >> 5] |= 1u << (a & 31);
    }
}

CutoutRecipe cutout_recipe(const Material& material) {
    CutoutRecipe r;
    if (!material.has_combiner) {
        const uint8_t none[2] = {SL_ALPHA_COMPARE_ALWAYS, SL_ALPHA_COMPARE_ALWAYS}, zero[2] = {0, 0};
        cutout_pass(false, none, zero, SL_AOP_AND, material.alpha_cutoff, r.pass);
        r.followed = true;
        r.texture = 0;
        r.vertex = true;
        r.factor_count = 1;
        r.factors[0] = {CutoutConstant::color, 0};
        return r;
    }
    const sl_combiner_desc& c = material_combiner(material);
    r.combiner = true;
    r.channels = c.channel_count != 0;
    cutout_pass(c.alpha_test != 0, c.alpha_comp, c.alpha_ref, c.alpha_op, material.alpha_cutoff, r.pass);
    follow(c, r);
    return r;
}

uint32_t cutout_constant(const CutoutRecipe& recipe, const sl_combiner_params* params, const sl_vec4& color) {
    if (recipe.zero)
        return 0;
    uint32_t a = 255;
    for (uint32_t f = 0; f < recipe.factor_count; ++f)
        a = cutout_multiply(a, factor_value(recipe.factors[f], params, color));
    return a;
}

bool cutout_mask(const Texture& texture, const void* data, Vector<uint32_t>& out, CutoutMask& mask) {
    out.clear();
    mask = {};
    const uint32_t w = texture.width, h = texture.height;
    if (!data || !w || !h || (texture.flags & SL_TEXTURE_COPY_TARGET))
        return true;
    // Level 0's alpha: in place for the formats that hold it a byte a texel, a block's alphas alone for the block
    // formats, with no colors decoded.
    const auto* in = static_cast<const uint8_t*>(data);
    uint32_t stride = 0, offset = 0; // bytes a texel and to its alpha
    switch (texture.format) {
    case SL_TEXTURE_RGBA8:
        stride = 4;
        offset = 3;
        break;
    case SL_TEXTURE_R8: stride = 1; break;
    case SL_TEXTURE_RG8:
        stride = 2;
        offset = 1;
        break;
    case SL_TEXTURE_RGB565: mask.kind = CutoutMaskKind::solid; return true;
    case SL_TEXTURE_BC1:
    case SL_TEXTURE_BC2:
    case SL_TEXTURE_BC3: {
        BlockAlphas blocks(texture.format, in, w);
        const uint32_t blocks_x = (w + 3) / 4, blocks_y = (h + 3) / 4;
        bool solid = true;
        for (uint32_t by = 0; by < blocks_y && solid; ++by)
            for (uint32_t bx = 0; bx < blocks_x && solid; ++bx)
                solid = blocks.opaque(bx, by, std::min<uint32_t>(w - bx * 4, 4u), std::min<uint32_t>(h - by * 4, 4u));
        if (solid) {
            mask.kind = CutoutMaskKind::solid;
            return true;
        }
        return sampled_mask(w, h, [&blocks](uint32_t x, uint32_t y) { return blocks.at(x, y); }, out, mask);
    }
    default: return true; // BC7: unknown
    }
    bool solid = true;
    for (uint32_t y = 0; y < h && solid; ++y)
        for (uint32_t x = 0; x < w; ++x)
            if (in[(size_t{y} * w + x) * stride + offset] != 255) {
                solid = false;
                break;
            }
    if (solid) {
        mask.kind = CutoutMaskKind::solid;
        return true;
    }
    return sampled_mask(
        w, h, [&](uint32_t x, uint32_t y) { return in[(size_t{y} * w + x) * stride + offset]; }, out, mask);
}

CutoutMaskKind cutout_alpha_kind(const Texture& texture, const void* data) {
    const uint32_t w = texture.width, h = texture.height;
    if (!data || !w || !h || (texture.flags & SL_TEXTURE_COPY_TARGET))
        return CutoutMaskKind::unknown;
    const auto* in = static_cast<const uint8_t*>(data);
    uint32_t stride = 0, offset = 0;
    switch (texture.format) {
    case SL_TEXTURE_RGBA8:
        stride = 4;
        offset = 3;
        break;
    case SL_TEXTURE_R8: stride = 1; break;
    case SL_TEXTURE_RG8:
        stride = 2;
        offset = 1;
        break;
    case SL_TEXTURE_RGB565: return CutoutMaskKind::solid;
    case SL_TEXTURE_BC1:
    case SL_TEXTURE_BC2:
    case SL_TEXTURE_BC3: {
        BlockAlphas blocks(texture.format, in, w);
        const uint32_t blocks_x = (w + 3) / 4, blocks_y = (h + 3) / 4;
        for (uint32_t by = 0; by < blocks_y; ++by)
            for (uint32_t bx = 0; bx < blocks_x; ++bx)
                if (!blocks.opaque(bx, by, std::min<uint32_t>(w - bx * 4, 4u), std::min<uint32_t>(h - by * 4, 4u)))
                    return CutoutMaskKind::mask;
        return CutoutMaskKind::solid;
    }
    default: return CutoutMaskKind::unknown;
    }
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x)
            if (in[(size_t{y} * w + x) * stride + offset] != 255)
                return CutoutMaskKind::mask;
    return CutoutMaskKind::solid;
}

RayCover cutout_cover(const CutoutRecipe& recipe, const CutoutMask* mask, bool mesh_ready, bool mesh_solid,
                      uint32_t constant) {
    if (!recipe.followed)
        return RayCover::cutout_unseen;
    bool every = true, none = true;
    for (uint32_t w = 0; w < 8; ++w) {
        every = every && recipe.pass[w] == 0xFFFFFFFFu;
        none = none && recipe.pass[w] == 0;
    }
    if (every)
        return RayCover::cutout_whole;
    if (none || recipe.zero || constant == 0)
        return cutout_passes(recipe.pass, 0) ? RayCover::cutout_whole : RayCover::cutout_unseen;
    const bool textured = recipe.texture != CutoutRecipe::none && mask;
    if (textured && mask->kind == CutoutMaskKind::unknown)
        return RayCover::cutout_unseen;
    const bool varies = (textured && mask->kind == CutoutMaskKind::mask) || (recipe.vertex && !mesh_solid);
    if (!varies)
        return cutout_passes(recipe.pass, constant) ? RayCover::cutout_whole : RayCover::cutout_unseen;
    return mesh_ready ? RayCover::cutout : RayCover::cutout_unseen;
}

uint32_t cutout_slot(const CutoutRecipe& recipe, const sl_draw_desc& d, bool uv) {
    return recipe.texture != CutoutRecipe::none && recipe.texture < d.texture_count && d.textures &&
                   (recipe.combiner || uv)
               ? recipe.texture
               : CutoutRecipe::none;
}

RayCover cutout_draw_cover(const CutoutRecipe& recipe, const sl_draw_desc& d, const CutoutMeshFacts& mesh,
                           const CutoutMask* mask, bool mesh_ready, bool mesh_solid) {
    uint32_t constant = cutout_constant(recipe, d.combiner_params, d.color);
    if (recipe.vertex) {
        if (recipe.channels && !mesh.color0 && mesh.color1)
            return RayCover::cutout_unseen;
        if (recipe.combiner && !recipe.channels && !mesh.color0)
            constant = 0;
    }
    return cutout_cover(recipe, mask, mesh_ready, mesh_solid, constant);
}

void cutout_generator_xforms(const CutoutRecipe& recipe, const sl_draw_desc& d, uint32_t (&ids)[2]) {
    ids[0] = ids[1] = 0;
    if (recipe.generator == CutoutRecipe::none)
        return;
    for (uint32_t k = 0; k < 2; ++k) {
        const uint32_t entry = k * SL_COMBINER_MAX_TEXGENS + recipe.generator;
        ids[k] = entry < d.texture_xform_count && d.texture_xforms ? d.texture_xforms[entry].id : 0u;
    }
}

CutoutRecord cutout_draw_record(const CutoutRecipe& recipe, const sl_draw_desc& d, uint32_t slot, uint32_t constant,
                                const CutoutMask* mask, uint32_t width, uint32_t height, const float (*texture)[4],
                                const float (*post)[4]) {
    CutoutRecord c{};
    c.attributes = c.indices = c.mask = hit_none;
    c.flags = constant << 8 | (recipe.vertex ? cutout_vertex_alpha : 0u);
    std::memcpy(c.pass, recipe.pass, sizeof c.pass);
    float scale[2] = {1.0f, 1.0f};
    if (slot != CutoutRecipe::none) {
        const sl_texture_binding& b = d.textures[slot];
        if (mask && mask->kind == CutoutMaskKind::mask) {
            c.size = mask->width | mask->height << 16;
            c.flags |= (static_cast<uint32_t>(b.sampler.wrap_u) & 3u) | (static_cast<uint32_t>(b.sampler.wrap_v) & 3u)
                                                                            << 2;
        }
        // Its coordinates through the generator's matrices, by the texels they span over the texture's.
        const uint32_t n = recipe.generator == CutoutRecipe::none ? 0u : recipe.generator;
        if (d.combiner_params && mask) {
            const uint16_t (&size)[2] = d.combiner_params->texcoord_size[n];
            if (size[0] && width)
                scale[0] = static_cast<float>(size[0]) / static_cast<float>(width);
            if (size[1] && height)
                scale[1] = static_cast<float>(size[1]) / static_cast<float>(height);
        }
    } else {
        texture = post = nullptr;
    }
    hit_matrix(texture, post, scale[0], scale[1], c.matrix);
    return c;
}

namespace {

// The GPU's floor of x within 2^23 of 0 (material_lowering.cpp, floor_of); NaN reads as the least.
float hit_floor(float x) {
    const float c = x > 8388608.0f ? 8388608.0f : x >= -8388608.0f ? x : -8388608.0f;
    const float t = static_cast<float>(static_cast<int32_t>(c));
    return t > c ? t - 1.0f : t;
}

// A coordinate into 0 to 1 by a wrap, as the GPU's wrapped().
float hit_wrapped(float x, uint32_t wrap) {
    if (wrap == SL_WRAP_CLAMP)
        return x > 1.0f ? 1.0f : x >= 0.0f ? x : 0.0f;
    if (wrap == SL_WRAP_MIRROR) {
        const float twice = x - 2.0f * hit_floor(x * 0.5f);
        return twice > 1.0f ? 2.0f - twice : twice;
    }
    return x - hit_floor(x);
}

// A texel's column or row: the coordinate times the side, truncated, at most the last.
uint32_t hit_texel(float x, uint32_t side) {
    const float f = x * static_cast<float>(side);
    const uint32_t i = f > 0.0f ? (f < 4294967040.0f ? static_cast<uint32_t>(f) : UINT32_MAX) : 0u;
    return std::min<uint32_t>(i, std::max<uint32_t>(side, 1u) - 1u);
}

} // namespace

bool cutout_hit_passes(const CutoutRecord& record, const uint32_t* words, size_t count, float s, float t, float alpha) {
    uint32_t a = 255;
    if (record.mask != hit_none) {
        const float (&m)[2][3] = record.matrix;
        const float u = hit_wrapped(m[0][0] * s + m[0][1] * t + m[0][2], record.flags & 3u);
        const float v = hit_wrapped(m[1][0] * s + m[1][1] * t + m[1][2], (record.flags >> 2) & 3u);
        const uint32_t width = record.size & 0xFFFFu, height = record.size >> 16;
        const uint32_t texel = hit_texel(v, height) * width + hit_texel(u, width);
        const size_t at = size_t{record.mask} + (texel >> 2);
        const uint32_t word = at < count && words ? words[at] : 0u;
        a = (word >> ((texel & 3u) * 8u)) & 255u;
    }
    if (record.flags & cutout_vertex_alpha) {
        const float clamped = alpha > 255.0f ? 255.0f : alpha >= 0.0f ? alpha : 0.0f;
        a = cutout_multiply(a, static_cast<uint32_t>(std::nearbyint(clamped)));
    }
    a = cutout_multiply(a, (record.flags >> 8) & 255u);
    return cutout_passes(record.pass, a);
}

bool cutout_solid_vertices(const Vector<uint8_t>& attributes, uint32_t vertex_count) {
    if (attributes.size() < size_t{vertex_count} * hit_vertex_bytes)
        return false;
    for (uint32_t v = 0; v < vertex_count; ++v)
        if (attributes[size_t{v} * hit_vertex_bytes + 23] != 255)
            return false;
    return true;
}

uint32_t CutoutWords::put(const uint32_t* words, uint32_t count) {
    const uint32_t at = arena_.take(count);
    if (at == hit_none)
        return hit_none;
    if (words_.size() < arena_.capacity() && !words_.resize(arena_.capacity())) {
        arena_.free(at, count);
        return hit_none;
    }
    std::memcpy(words_.data() + at, words, size_t{count} * 4u);
    if (first_ == end_) {
        first_ = at;
        end_ = at + count;
    } else {
        first_ = std::min(first_, at);
        end_ = std::max(end_, at + count);
    }
    return at;
}

} // namespace sonar::render
