// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/hit_records.hpp"

#include "render/ray_place.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

namespace sonar::render {
namespace {

bool takes(const sl_combiner_unit& u, uint8_t input) {
    return u.a == input || u.b == input || u.c == input || u.d == input;
}

// A stage's constant: the KONST its color unit takes, or else a register's starting value it takes that no earlier
// stage wrote, as REG0 to REG2 at 1 to 3.
bool constant_of(const sl_combiner_desc& c, uint32_t s, HitRecipe& r) {
    const sl_combiner_stage& st = c.stages[s];
    if (takes(st.color, SL_CC_KONST)) {
        r.konst = st.konst_color;
        return true;
    }
    for (uint8_t reg = 1; reg <= 3; ++reg) {
        if (!takes(st.color, static_cast<uint8_t>(SL_CC_C0 + 2 * (reg - 1))))
            continue;
        bool written = false;
        for (uint32_t e = 0; e < s && !written; ++e)
            written = c.stages[e].color.dest == reg;
        if (!written) {
            r.reg = reg;
            return true;
        }
    }
    return false;
}

// A blended stage's alpha constant: the KONST its alpha unit takes, or an unwritten register's starting alpha.
bool alpha_constant_of(const sl_combiner_desc& c, uint32_t s, HitRecipe& r) {
    const sl_combiner_stage& st = c.stages[s];
    if (takes(st.alpha, SL_CA_KONST)) {
        r.alpha_konst = st.konst_alpha;
        return true;
    }
    for (uint8_t reg = 1; reg <= 3; ++reg) {
        if (!takes(st.alpha, static_cast<uint8_t>(SL_CA_A0 + (reg - 1))))
            continue;
        bool written = false;
        for (uint32_t e = 0; e < s && !written; ++e)
            written = c.stages[e].alpha.dest == reg;
        if (!written) {
            r.alpha_reg = reg;
            return true;
        }
    }
    return false;
}

// A value as the sink reads a register or konst color's: its low 11 bits signed, clamped to 0 to 255.
uint32_t channel_value(int16_t v) {
    int32_t x = v & 0x7FF;
    if (x & 0x400)
        x -= 0x800;
    return static_cast<uint32_t>(std::clamp<int32_t>(x, 0, 255));
}

uint32_t pack(uint32_t r, uint32_t g, uint32_t b, uint32_t a) { return r | g << 8 | b << 16 | a << 24; }

// Up to n components of an attribute as floats, the rest 0; false for a format it does not read.
bool read_components(const uint8_t* p, uint32_t format, uint32_t n, float* out) {
    for (uint32_t c = 0; c < n; ++c)
        out[c] = 0.0f;
    switch (format) {
    case SL_VERTEX_FLOAT1:
    case SL_VERTEX_FLOAT2:
    case SL_VERTEX_FLOAT3:
    case SL_VERTEX_FLOAT4: std::memcpy(out, p, 4u * std::min(n, format - SL_VERTEX_FLOAT1 + 1u)); break;
    case SL_VERTEX_UNORM8X4:
        for (uint32_t c = 0; c < n && c < 4; ++c)
            out[c] = p[c] / 255.0f;
        break;
    case SL_VERTEX_SNORM16X2:
    case SL_VERTEX_SNORM16X4: {
        int16_t s[4] = {};
        std::memcpy(s, p, format == SL_VERTEX_SNORM16X4 ? 8 : 4);
        for (uint32_t c = 0; c < n && c < 4; ++c)
            out[c] = std::max(s[c] / 32767.0f, -1.0f);
        break;
    }
    default: return false;
    }
    for (uint32_t c = 0; c < n; ++c)
        if (!std::isfinite(out[c]))
            out[c] = 0.0f;
    return true;
}

} // namespace

uint32_t hit_blend_flags(const Material& material) {
    if (material.blend == SL_BLEND_OPAQUE)
        return 0u;
    if (material.blend == SL_BLEND_ADD)
        return hit_additive;
    if (material.blend == SL_BLEND_CUSTOM && material.blend_equation.color_op == SL_BLEND_OP_ADD &&
        material.blend_equation.color_dst == SL_BLEND_FACTOR_ONE) {
        if (material.blend_equation.color_src == SL_BLEND_FACTOR_ONE)
            return hit_add_one;
        if (material.blend_equation.color_src == SL_BLEND_FACTOR_SRC_ALPHA)
            return hit_additive;
    }
    return hit_blended;
}

HitRecipe hit_recipe(const Material& material) {
    HitRecipe r;
    const uint32_t blend_flags = hit_blend_flags(material);
    if (!material.has_combiner) {
        r.texture = 0;
        r.flags = hit_rasterized | hit_vertex_material | hit_draw_color | blend_flags |
                  (blend_flags ? (hit_alpha_tex | hit_alpha_ras | hit_alpha_const) : 0u);
        return r;
    }
    const sl_combiner_desc& c = material_combiner(material);
    const uint32_t count = std::min<uint32_t>(c.stage_count, SL_COMBINER_MAX_STAGES);
    if (!count) {
        r.flags = blend_flags;
        return r;
    }
    // The stages up to the last that writes PREV make what is drawn; the last stage's output is PREV's anyway.
    uint32_t end = count;
    for (uint32_t s = count; s-- > 0;)
        if (c.stages[s].color.dest == SL_TEVPREV) {
            end = s + 1;
            break;
        }
    uint32_t textured = UINT32_MAX;
    for (uint32_t s = 0; s < end && textured == UINT32_MAX; ++s) {
        const sl_combiner_stage& st = c.stages[s];
        if (st.texture != SL_COMBINER_NO_TEXTURE && (takes(st.color, SL_CC_TEXC) || takes(st.color, SL_CC_TEXA)))
            textured = s;
    }
    if (textured != UINT32_MAX) {
        const sl_combiner_stage& st = c.stages[textured];
        const bool indirect = st.indirect.lookup < c.indirect_count;
        if (!indirect && !c.texgen_count && st.texcoord == 0) {
            r.texture = st.texture;
        } else if (!indirect && st.texcoord < c.texgen_count) {
            const sl_combiner_texgen& g = c.texgens[st.texcoord];
            if (g.type == SL_TEXGEN_MATRIX && g.source == SL_TEXGEN_FROM_TEXCOORD0 && !g.projected && !g.normalize) {
                r.texture = st.texture;
                r.generator = st.texcoord;
            }
        }
    }
    for (uint32_t s = 0; s < end; ++s) {
        const sl_combiner_stage& st = c.stages[s];
        if (!takes(st.color, SL_CC_RASC) && !takes(st.color, SL_CC_RASA))
            continue;
        if (st.channel != SL_COLOR0A0 && st.channel != SL_COLOR1A1)
            break;
        const uint32_t n = st.channel == SL_COLOR1A1 ? 1u : 0u;
        const uint32_t channel = n ? hit_channel1 : 0u;
        if (!c.channel_count) {
            r.flags |= hit_rasterized | hit_vertex_material | channel;
        } else if (n < c.channel_count) {
            const sl_combiner_lighting& l = c.lighting[n];
            r.flags |= hit_rasterized | hit_channel | channel | (l.lit ? hit_lit : 0u) |
                       (l.material_source == SL_CHANNEL_FROM_VERTEX ? hit_vertex_material : 0u) |
                       (l.lit && l.ambient_source == SL_CHANNEL_FROM_VERTEX ? hit_vertex_ambient : 0u);
        }
        break;
    }
    if (textured == UINT32_MAX || !constant_of(c, textured, r))
        for (uint32_t s = 0; s < end; ++s)
            if (constant_of(c, s, r))
                break;
    if (blend_flags) {
        uint32_t alpha_end = count;
        for (uint32_t s = count; s-- > 0;)
            if (c.stages[s].alpha.dest == SL_TEVPREV) {
                alpha_end = s + 1;
                break;
            }
        for (uint32_t s = 0; s < alpha_end; ++s) {
            const sl_combiner_stage& st = c.stages[s];
            if (takes(st.alpha, SL_CA_TEXA) && st.texture != SL_COMBINER_NO_TEXTURE)
                r.flags |= hit_alpha_tex;
            if (takes(st.alpha, SL_CA_RASA) && (st.channel == SL_COLOR0A0 || st.channel == SL_COLOR1A1)) {
                r.flags |= hit_alpha_ras;
                if ((r.flags & hit_rasterized) == 0u) {
                    const uint32_t n = st.channel == SL_COLOR1A1 ? 1u : 0u;
                    if (n)
                        r.flags |= hit_channel1;
                    if (!c.channel_count ||
                        (n < c.channel_count && c.lighting[n].material_source == SL_CHANNEL_FROM_VERTEX))
                        r.flags |= hit_vertex_material;
                }
            }
            if ((r.flags & hit_alpha_const) == 0u && alpha_constant_of(c, s, r))
                r.flags |= hit_alpha_const;
        }
    }
    r.flags |= blend_flags;
    return r;
}

void hit_matrix(const float (*texture)[4], const float (*post)[4], float scale_s, float scale_t, float (&out)[2][3]) {
    // Each matrix on (s, t, 1, 1) as a 2 x 3 on (s, t, 1): its first two rows, the last two columns summed.
    float a[2][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    float b[2][3] = {{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}};
    for (int i = 0; i < 2; ++i) {
        if (texture)
            a[i][0] = texture[i][0], a[i][1] = texture[i][1], a[i][2] = texture[i][2] + texture[i][3];
        if (post)
            b[i][0] = post[i][0], b[i][1] = post[i][1], b[i][2] = post[i][2] + post[i][3];
    }
    const float scale[2] = {scale_s, scale_t};
    for (int i = 0; i < 2; ++i) {
        out[i][0] = scale[i] * (b[i][0] * a[0][0] + b[i][1] * a[1][0]);
        out[i][1] = scale[i] * (b[i][0] * a[0][1] + b[i][1] * a[1][1]);
        out[i][2] = scale[i] * (b[i][0] * a[0][2] + b[i][1] * a[1][2] + b[i][2]);
    }
}

uint32_t hit_rgba8(float r, float g, float b, float a) {
    const auto u = [](float x) {
        return static_cast<uint32_t>(std::lround(std::clamp(std::isfinite(x) ? x : 0.0f, 0.0f, 1.0f) * 255.0f));
    };
    return pack(u(r), u(g), u(b), u(a));
}

uint32_t hit_constant(const HitRecipe& recipe, const sl_combiner_params* params, const sl_vec4& color) {
    if (recipe.flags & hit_draw_color)
        return hit_rgba8(color.x, color.y, color.z, color.w);
    static constexpr uint8_t fractions[8] = {255, 223, 191, 159, 128, 96, 64, 32};
    uint32_t a = 255u;
    if (recipe.flags & hit_alpha_const) {
        if (recipe.alpha_reg >= 1 && recipe.alpha_reg <= 3) {
            a = params ? channel_value(params->registers[recipe.alpha_reg][3]) : 0u;
        } else if (recipe.alpha_konst != HitRecipe::none) {
            const uint32_t asel = recipe.alpha_konst;
            if (asel < 8)
                a = fractions[asel];
            else if (asel >= 12 && asel < 16 && params)
                a = channel_value(params->konst[asel - 12][3]);
            else if (asel >= 16 && asel < 32 && params)
                a = channel_value(params->konst[asel & 3][(asel - 16) >> 2]);
            else
                a = 0u;
        }
    }
    if (recipe.reg >= 1 && recipe.reg <= 3) {
        if (!params)
            return pack(0, 0, 0, a);
        const int16_t* v = params->registers[recipe.reg];
        return pack(channel_value(v[0]), channel_value(v[1]), channel_value(v[2]), a);
    }
    if (recipe.konst == HitRecipe::none)
        return pack(255u, 255u, 255u, a);
    const uint32_t sel = recipe.konst;
    if (sel < 8)
        return pack(fractions[sel], fractions[sel], fractions[sel], a);
    if (sel < 12 || !params)
        return pack(0, 0, 0, a);
    if (sel < 16) {
        const int16_t* k = params->konst[sel - 12];
        return pack(channel_value(k[0]), channel_value(k[1]), channel_value(k[2]), a);
    }
    const uint32_t v = channel_value(params->konst[sel & 3][(sel - 16) >> 2]);
    return pack(v, v, v, a);
}

HitRecord hit_record(const HitRecipe& recipe, const HitPlace& place, const sl_combiner_params* params,
                     const sl_vec4& color, const float (&matrix)[2][3], uint32_t layer, uint32_t sampling) {
    HitRecord r{};
    r.attributes = place.attributes;
    r.indices = place.indices;
    r.first = place.first;
    r.positions = place.positions;
    r.layer = recipe.texture == HitRecipe::none ? hit_none : layer;
    std::memcpy(r.matrix, matrix, sizeof r.matrix);
    r.constant = hit_constant(recipe, params, color);
    const uint32_t n = recipe.flags & hit_channel1 ? 1u : 0u;
    const auto rgba = [](const uint8_t (&c)[4]) { return pack(c[0], c[1], c[2], c[3]); };
    r.material = params ? rgba(params->material[n]) : pack(0, 0, 0, 0);
    r.ambient = params ? rgba(params->ambient[n]) : pack(0, 0, 0, 0);
    r.flags = recipe.flags & hit_record_flags;
    r.sampling = r.layer == hit_none ? 0u : sampling;
    return r;
}

HitVertexFormat hit_vertex_format(const Mesh& m, bool positions) {
    HitVertexFormat f;
    const sl_vertex_attribute* const attrs = mesh_attributes(m);
    if (!attrs)
        return f;
    f.position = positions ? mesh_attribute(attrs, m.attribute_count, SL_VERTEX_POSITION) : nullptr;
    f.uv = mesh_attribute(attrs, m.attribute_count, SL_VERTEX_TEXCOORD);
    f.color = mesh_attribute(attrs, m.attribute_count, SL_VERTEX_COLOR);
    return f;
}

void hit_vertex(const HitVertexFormat& f, const uint8_t* vertex, uint8_t (&out)[hit_vertex_bytes]) {
    float p[3] = {}, st[2] = {}, rgba[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (f.position && !read_components(vertex + f.position->offset, static_cast<uint32_t>(f.position->format), 3, p))
        p[0] = p[1] = p[2] = 0.0f;
    if (f.position && f.position->format == SL_VERTEX_FLOAT2)
        p[2] = 0.0f;
    if (f.uv)
        (void)read_components(vertex + f.uv->offset, static_cast<uint32_t>(f.uv->format), 2, st);
    if (f.color) {
        const auto format = static_cast<uint32_t>(f.color->format);
        if (read_components(vertex + f.color->offset, format, 4, rgba) && format == SL_VERTEX_FLOAT3)
            rgba[3] = 1.0f;
    }
    const uint32_t packed = hit_rgba8(rgba[0], rgba[1], rgba[2], rgba[3]);
    std::memcpy(out, p, 12);
    std::memcpy(out + 12, st, 8);
    std::memcpy(out + 20, &packed, 4);
}

bool hit_attributes(const Mesh& m, const void* vertices, const void* indices, Vector<uint8_t>& out,
                    HitAttributes& layout) {
    out.clear();
    layout = {};
    const bool indexed = m.index_format != SL_INDEX_NONE;
    const RayKind kind = ray_kind(m);
    if (kind == RayKind::none || !vertices || (indexed && (!indices || !m.index_count)))
        return false;
    const HitVertexFormat format = hit_vertex_format(m, kind == RayKind::rigid);
    const uint64_t vertex_bytes = uint64_t{m.vertex_count} * hit_vertex_bytes;
    const uint64_t total = vertex_bytes + (indexed ? uint64_t{m.index_count} * 4u : 0u);
    if (total > UINT32_MAX || !out.resize(static_cast<size_t>(total)))
        return false;
    uint8_t* o = out.data();
    const auto* from = static_cast<const uint8_t*>(vertices);
    for (uint32_t v = 0; v < m.vertex_count; ++v) {
        uint8_t to[hit_vertex_bytes];
        hit_vertex(format, from + size_t{v} * m.vertex_stride, to);
        std::memcpy(o + size_t{v} * hit_vertex_bytes, to, hit_vertex_bytes);
    }
    if (indexed) {
        const auto* in = static_cast<const uint8_t*>(indices);
        uint8_t* to = o + vertex_bytes;
        for (uint32_t i = 0; i < m.index_count; ++i) {
            uint32_t x;
            if (m.index_format == SL_INDEX_U16) {
                uint16_t s;
                std::memcpy(&s, in + size_t{i} * 2u, 2);
                x = s;
            } else {
                std::memcpy(&x, in + size_t{i} * 4u, 4);
            }
            x = std::min(x, m.vertex_count);
            std::memcpy(to + size_t{i} * 4u, &x, 4);
        }
    }
    layout.vertex_count = m.vertex_count;
    layout.index_count = indexed ? m.index_count : 0;
    layout.index_offset = static_cast<uint32_t>(vertex_bytes);
    return true;
}

uint32_t HitArena::take(uint32_t words) {
    if (!words)
        return hit_none;
    for (;;) {
        for (size_t i = 0; i < free_.size(); ++i) {
            Span& s = free_[i];
            if (s.words < words)
                continue;
            const uint32_t at = s.at;
            s.at += words;
            s.words -= words;
            if (!s.words)
                free_.erase(i);
            used_ += words;
            return at;
        }
        // Nothing fits: doubled, at most to max_words, the new part free, merged with a free span that ends at the old
        // end; not grown when the words would not fit at the most.
        const bool tail = !free_.empty() && free_[free_.size() - 1].at + free_[free_.size() - 1].words == capacity_;
        if (uint64_t{tail ? free_[free_.size() - 1].words : 0u} + (max_ - std::min(max_, capacity_)) < words)
            return hit_none;
        const uint64_t grown = std::min<uint64_t>(std::max<uint64_t>(uint64_t{capacity_} * 2u, 1024u), max_);
        const auto added = static_cast<uint32_t>(grown - capacity_);
        if (tail) {
            free_[free_.size() - 1].words += added;
        } else if (!free_.push_back({capacity_, added})) {
            return hit_none;
        }
        capacity_ = static_cast<uint32_t>(grown);
    }
}

void HitArena::free(uint32_t at, uint32_t words) {
    if (at == hit_none || !words)
        return;
    used_ -= std::min(used_, words);
    size_t i = 0;
    while (i < free_.size() && free_[i].at < at)
        ++i;
    // Merged with the span before and the span after where they touch it.
    const bool before = i > 0 && free_[i - 1].at + free_[i - 1].words == at;
    const bool after = i < free_.size() && at + words == free_[i].at;
    if (before && after) {
        free_[i - 1].words += words + free_[i].words;
        free_.erase(i);
    } else if (before) {
        free_[i - 1].words += words;
    } else if (after) {
        free_[i].at = at;
        free_[i].words += words;
    } else {
        if (!free_.push_back({at, words}))
            return; // out of memory: the place is lost to later takes, not to correctness
        for (size_t j = free_.size() - 1; j > i; --j)
            std::swap(free_[j], free_[j - 1]);
    }
}

} // namespace sonar::render
