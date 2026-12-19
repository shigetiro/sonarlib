// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/lights.hpp"
#include "render/place.hpp"

#include "render/texture_convert.hpp"

#include <sonar/base/math.hpp>
#include <sonar/dev/render.h>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <iterator>

namespace sonar::render {
namespace {

constexpr uint32_t mean_samples = 4096; // texels a mean is sampled over
constexpr uint32_t mean_blocks = 256;   // a BC texture's 4 x 4 blocks, as many texels
constexpr float cell_margin = 1e-3f;    // a light's cells widened by this much of a cell, for the GPU's rounding
constexpr float min_w = 1e-6f;          // as the fragment programs clamp w
constexpr int max_root_depth = 8;       // joints of joints followed to their roots
constexpr uint32_t none = UINT32_MAX;

struct Pow22Table {
    double v[256];
    Pow22Table() {
        for (int i = 0; i < 256; ++i)
            v[i] = std::pow(static_cast<double>(i) / 255.0, 2.2);
    }
};

const double* pow22_table() {
    static const Pow22Table table;
    return table.v;
}

struct MeanSum {
    double rgb[3] = {};
    double weight = 0.0;
    uint64_t count = 0;
    // The light the texels add, linear: red, green and blue times alpha, decoded, each weighted by its linear
    // luminance, as pso-rewritten's glowTextureColor, so that a glow's core sets it.
    double glow[3] = {};
    double glow_weight = 0.0;
    const double* pow22 = pow22_table();
    void add(const uint8_t* c) {
        const double a = c[3];
        const double pa = pow22[c[3]];
        const double r = pow22[c[0]] * pa;
        const double g = pow22[c[1]] * pa;
        const double b = pow22[c[2]] * pa;
        rgb[0] += c[0] * a;
        rgb[1] += c[1] * a;
        rgb[2] += c[2] * a;
        weight += a;
        ++count;
        const double luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        glow[0] += r * luminance;
        glow[1] += g * luminance;
        glow[2] += b * luminance;
        glow_weight += luminance;
    }
    void add_n(const uint8_t* c, uint32_t n) {
        const double fn = static_cast<double>(n);
        const double a = c[3];
        const double wa = a * fn;
        const double pa = pow22[c[3]];
        const double r = pow22[c[0]] * pa;
        const double g = pow22[c[1]] * pa;
        const double b = pow22[c[2]] * pa;
        rgb[0] += c[0] * wa;
        rgb[1] += c[1] * wa;
        rgb[2] += c[2] * wa;
        weight += wa;
        count += n;
        const double luminance = 0.2126 * r + 0.7152 * g + 0.0722 * b;
        const double wl = luminance * fn;
        glow[0] += r * wl;
        glow[1] += g * wl;
        glow[2] += b * wl;
        glow_weight += wl;
    }
};

// The presented matrix of current transform i, blended from previous as resolve.cpp blends it.
Mat34 presented(const Frame& cur, const Frame* prev, const Pairing& pairing, uint32_t i, float t, int depth) {
    const XformRecord& b = cur.xforms[i];
    const uint32_t p = prev && pairing.match ? pairing.match[i] : none;
    if (p == none || p >= prev->xform_count || t >= 1.0f)
        return Mat34(b.world);
    if (t <= 0.0f)
        return Mat34(prev->xforms[p].world);
    if (b.flags & SL_XFORM_LERP) {
        sl_mat34 before = prev->xforms[p].world;
        for (uint32_t k = 0; k < pairing.shift_count; ++k) {
            if (pairing.shifts[k].xform == i) {
                before.m[0][3] += pairing.shifts[k].s;
                before.m[1][3] += pairing.shifts[k].t;
            }
        }
        return Mat34(lerp_elements(before, b.world, t));
    }
    // A motion that restarted holds its current pose, or is shown in parts (Renderer::judge_phase).
    const uint8_t hold = pairing.hold ? pairing.hold[i] : 0;
    const auto blend = [&](const Trs& a, const Trs& c) {
        return hold == 2 ? blend_restart(pairing.restarts[i], a, c, t) : blend_trs(hold ? c : a, c, t);
    };
    if (pairing.relative && pairing.relative[i] && b.root >= 1 && b.root - 1 < i && depth < max_root_depth)
        return presented(cur, prev, pairing, b.root - 1, t, depth + 1) * blend(prev->local[p], cur.local[i]);
    return blend(prev->trs[p], cur.trs[i]);
}

float dot4(const float (&a)[4], const float (&e)[3]) { return a[0] * e[0] + a[1] * e[1] + a[2] * e[2] + a[3]; }

// A cell coordinate's range, inclusive, of a span from lo to hi in cells, widened by the margin and clamped to
// the n cells; NaN spans take them all.
void cell_span(float lo, float hi, uint32_t n, uint16_t* first, uint16_t* last) {
    const float top = static_cast<float>(n - 1);
    if (!(lo == lo) || !(hi == hi)) { // NaN
        *first = 0, *last = static_cast<uint16_t>(n - 1);
        return;
    }
    *first = static_cast<uint16_t>(std::floor(std::clamp(lo - cell_margin, 0.0f, top)));
    *last = static_cast<uint16_t>(std::floor(std::clamp(hi + cell_margin, 0.0f, top)));
}

// depth_range's near distance, false where it has none: the whole of its test, as any far it finds or falls back on
// passes.
bool near_distance(const sl_mat44& projection, float* near) {
    const auto& m = projection.m;
    if (m[3][2] == 0.0f || m[2][2] == 0.0f)
        return false;
    const float zn = -m[2][3] / m[2][2];
    const float n = m[3][2] * zn + m[3][3];
    if (!std::isfinite(n) || !(n > 0.0f))
        return false;
    *near = n;
    return true;
}

} // namespace

bool depth_range(const sl_mat44& projection, float* near, float* far) {
    const auto& m = projection.m;
    float n = 0.0f;
    if (!near_distance(projection, &n))
        return false;
    float f = INFINITY;
    if (m[2][2] != m[3][2])
        f = m[3][2] * ((m[3][3] - m[2][3]) / (m[2][2] - m[3][2])) + m[3][3];
    if (!std::isfinite(f) || !(f > n))
        f = n * 65536.0f;
    *near = n;
    *far = f;
    return true;
}

uint32_t texture_mean(const Texture& t, const void* data, uint8_t* alpha, uint32_t* glow) {
    *alpha = 0;
    *glow = 0;
    if (!data || t.width == 0 || t.height == 0)
        return 0;
    const auto* bytes = static_cast<const uint8_t*>(data);
    const uint32_t w = t.width, h = t.height;
    MeanSum sum;
    switch (t.format) {
    case SL_TEXTURE_RGBA8:
    case SL_TEXTURE_R8:
    case SL_TEXTURE_RG8:
    case SL_TEXTURE_RGB565:
    case SL_TEXTURE_RGBA4444:
    case SL_TEXTURE_RGB5A1: {
        const uint64_t texels = uint64_t{w} * h;
        const uint64_t samples = std::min<uint64_t>(texels, mean_samples);
        const uint64_t step = texels > mean_samples ? texels / mean_samples : 1;
        for (uint64_t k = 0; k < samples; ++k) {
            const uint64_t i = k * step;
            uint8_t c[4];
            if (t.format == SL_TEXTURE_RGBA8) {
                std::memcpy(c, bytes + i * 4, 4);
            } else if (t.format == SL_TEXTURE_R8) {
                c[0] = c[1] = c[2] = c[3] = bytes[i];
            } else if (t.format == SL_TEXTURE_RG8) {
                c[0] = c[1] = c[2] = bytes[i * 2];
                c[3] = bytes[i * 2 + 1];
            } else if (t.format == SL_TEXTURE_RGBA4444) {
                rgba4444_to_rgba8(bytes + i * 2, 1, 1, c);
            } else if (t.format == SL_TEXTURE_RGB5A1) {
                rgb5a1_to_rgba8(bytes + i * 2, 1, 1, c);
            } else {
                rgb565_to_rgba8(bytes + i * 2, 1, 1, c);
            }
            sum.add(c);
        }
        break;
    }
    case SL_TEXTURE_BC1: {
        const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
        const uint64_t blocks = uint64_t{bx} * by;
        const uint64_t samples = std::min<uint64_t>(blocks, mean_blocks);
        const uint64_t step = blocks > mean_blocks ? blocks / mean_blocks : 1;
        const auto expand5 = [](uint32_t v) -> uint8_t { return static_cast<uint8_t>((v << 3) | (v >> 2)); };
        const auto expand6 = [](uint32_t v) -> uint8_t { return static_cast<uint8_t>((v << 2) | (v >> 4)); };
        for (uint64_t k = 0; k < samples; ++k) {
            const uint64_t b = k * step;
            const uint8_t* block = bytes + b * 8;
            const uint32_t c0 = uint32_t{block[0]} | (uint32_t{block[1]} << 8);
            const uint32_t c1 = uint32_t{block[2]} | (uint32_t{block[3]} << 8);
            uint8_t pal[4][4];
            pal[0][0] = expand5(c0 >> 11);
            pal[0][1] = expand6((c0 >> 5) & 63u);
            pal[0][2] = expand5(c0 & 31u);
            pal[0][3] = 255;
            pal[1][0] = expand5(c1 >> 11);
            pal[1][1] = expand6((c1 >> 5) & 63u);
            pal[1][2] = expand5(c1 & 31u);
            pal[1][3] = 255;
            if (c0 > c1) {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((2u * pal[0][ch] + pal[1][ch] + 1u) / 3u);
                    pal[3][ch] = static_cast<uint8_t>((pal[0][ch] + 2u * pal[1][ch] + 1u) / 3u);
                }
                pal[2][3] = pal[3][3] = 255;
            } else {
                for (int ch = 0; ch < 3; ++ch) {
                    pal[2][ch] = static_cast<uint8_t>((uint32_t{pal[0][ch]} + pal[1][ch]) >> 1);
                    pal[3][ch] = 0;
                }
                pal[2][3] = 255;
                pal[3][3] = 0;
            }
            const uint32_t x0 = static_cast<uint32_t>(b % bx) * 4, y0 = static_cast<uint32_t>(b / bx) * 4;
            uint32_t indices = uint32_t{block[4]} | (uint32_t{block[5]} << 8) | (uint32_t{block[6]} << 16) |
                               (uint32_t{block[7]} << 24);
            uint32_t cnt[4] = {};
            if (x0 + 4 <= w && y0 + 4 <= h) {
                for (uint32_t i = 0; i < 16; ++i) {
                    ++cnt[indices & 3u];
                    indices >>= 2;
                }
            } else {
                for (uint32_t y = 0; y < 4 && y0 + y < h; ++y)
                    for (uint32_t x = 0; x < 4 && x0 + x < w; ++x)
                        ++cnt[(indices >> ((y * 4 + x) * 2)) & 3u];
            }
            for (uint32_t e = 0; e < 4; ++e)
                if (cnt[e])
                    sum.add_n(pal[e], cnt[e]);
        }
        break;
    }
    case SL_TEXTURE_BC2:
    case SL_TEXTURE_BC3: {
        const uint32_t bx = (w + 3) / 4, by = (h + 3) / 4;
        const uint64_t blocks = uint64_t{bx} * by;
        const uint64_t samples = std::min<uint64_t>(blocks, mean_blocks);
        const uint64_t step = blocks > mean_blocks ? blocks / mean_blocks : 1;
        for (uint64_t k = 0; k < samples; ++k) {
            const uint64_t b = k * step;
            const uint8_t* block = bytes + b * 16;
            uint8_t texels[64];
            if (t.format == SL_TEXTURE_BC2)
                bc2_to_rgba8(block, 4, 4, texels);
            else
                bc3_to_rgba8(block, 4, 4, texels);
            const uint32_t x0 = static_cast<uint32_t>(b % bx) * 4, y0 = static_cast<uint32_t>(b / bx) * 4;
            for (uint32_t y = 0; y < 4 && y0 + y < h; ++y)
                for (uint32_t x = 0; x < 4 && x0 + x < w; ++x)
                    sum.add(texels + (y * 4 + x) * 4);
        }
        break;
    }
    default: return 0; // BC7: no decoder of its own
    }
    if (sum.count == 0)
        return 0;
    *alpha = static_cast<uint8_t>(std::clamp(std::round(sum.weight / static_cast<double>(sum.count)), 0.0, 255.0));
    uint32_t packed = light_color_set;
    for (int k = 0; k < 3 && sum.weight > 0.0; ++k) {
        const double v = std::clamp(std::round(sum.rgb[k] / sum.weight), 0.0, 255.0);
        packed |= static_cast<uint32_t>(v) << (16 - 8 * k);
    }
    // Encoded again as the colors it is shown with, which multiply it before the light decodes it (classes.cpp).
    *glow = light_color_set;
    for (int k = 0; k < 3 && sum.glow_weight > 0.0; ++k) {
        const double v = std::clamp(std::round(255.0 * std::pow(sum.glow[k] / sum.glow_weight, 1.0 / 2.2)), 0.0, 255.0);
        *glow |= static_cast<uint32_t>(v) << (16 - 8 * k);
    }
    return packed;
}

float shown_luminance(uint32_t color) {
    if (color == 0)
        return 0.0f;
    return (0.2126f * static_cast<float>(color >> 16 & 255u) + 0.7152f * static_cast<float>(color >> 8 & 255u) +
            0.0722f * static_cast<float>(color & 255u)) /
           255.0f;
}

uint32_t shown_light(const Material& material, const sl_draw_desc& d, const TextureMean* means, uint32_t count,
                     const float* ras) {
    const auto unit = [](float v) { return std::clamp(v, 0.0f, 1.0f); };
    float rasterized[4] = {1.0f, 1.0f, 1.0f, 1.0f};
    if (ras)
        for (int k = 0; k < 4; ++k)
            rasterized[k] = unit(ras[k]);
    // Texture t's means, 0 to 1, or false for none; one the draw does not bind reads 1.
    const auto mean = [&](uint32_t t, float (&out)[4]) {
        out[0] = out[1] = out[2] = out[3] = 1.0f;
        if (t >= count)
            return true;
        if (!means[t].known)
            return false;
        for (int k = 0; k < 3; ++k)
            out[k] = unit(means[t].rgb[k] / 255.0f);
        out[3] = unit(means[t].alpha / 255.0f);
        return true;
    };
    float shown[4];
    if (!material.has_combiner) {
        float tex[4] = {1.0f, 1.0f, 1.0f, 1.0f};
        if (count > 0 && !mean(0, tex))
            return 0;
        const float color[4] = {d.color.x, d.color.y, d.color.z, d.color.w};
        for (int k = 0; k < 4; ++k)
            shown[k] = rasterized[k] * unit(color[k]) * tex[k];
    } else {
        const sl_combiner_desc& c = material_combiner(material);
        const sl_combiner_params* p = d.combiner_params;
        float reg[4][4], konst[4][4];
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k) {
                reg[r][k] = p ? static_cast<float>(p->registers[r][k]) / 255.0f : 0.0f;
                konst[r][k] = p ? unit(static_cast<float>(p->konst[r][k] & 255) / 255.0f) : 0.0f;
            }
        const auto swapped = [&](float (&v)[4], uint32_t table) {
            const float in[4] = {v[0], v[1], v[2], v[3]};
            for (int k = 0; k < 4; ++k)
                v[k] = in[c.swap[table & 3][k] & 3];
        };
        // 255, 223, 191, 159, 128, 96, 64 and 32 over 255, for selections 0 to 7.
        const auto fraction = [](uint32_t sel) {
            return static_cast<float>(sel < 4 ? 255 - 32 * static_cast<int>(sel) : 32 * (8 - static_cast<int>(sel))) /
                   255.0f;
        };
        // Color 0 and color 1 as the lighting channels give them (sl_combiner_desc.channel_count): the mesh's colors as
        // they are without channels, else each channel's material color, the draw's or the mesh's by its source, and
        // zero for color 1 past the count. A lit channel's lights are not known here: it reads as fully lit, its
        // material color.
        float channel[2][4];
        for (uint32_t j = 0; j < 2; ++j)
            for (uint32_t k = 0; k < 4; ++k) {
                const sl_combiner_lighting& l = c.lighting[k < 3 ? j : j + 2];
                if (c.channel_count == 0 || (j < c.channel_count && l.material_source == SL_CHANNEL_FROM_VERTEX))
                    channel[j][k] = rasterized[k];
                else if (j < c.channel_count && p)
                    channel[j][k] = static_cast<float>(p->material[j][k]) / 255.0f;
                else
                    channel[j][k] = 0.0f;
            }
        uint32_t color_dest = 0, alpha_dest = 0;
        const uint32_t stages = std::min<uint32_t>(c.stage_count, SL_COMBINER_MAX_STAGES);
        for (uint32_t i = 0; i < stages; ++i) {
            const sl_combiner_stage& s = c.stages[i];
            float tex[4] = {1.0f, 1.0f, 1.0f, 1.0f};
            if (s.texture != SL_COMBINER_NO_TEXTURE) {
                if (!mean(s.texture, tex))
                    return 0;
                swapped(tex, s.tex_swap);
            }
            // The stage's rasterized color: color 0's or 1's through its swap table, black for none.
            const bool rasterizes = s.channel == SL_COLOR0A0 || s.channel == SL_COLOR1A1;
            float ras_color[4] = {};
            if (rasterizes) {
                std::memcpy(ras_color, channel[s.channel == SL_COLOR1A1 ? 1 : 0], sizeof ras_color);
                swapped(ras_color, s.ras_swap);
            }
            float kc[3], ka;
            for (int k = 0; k < 3; ++k) {
                const uint32_t sel = s.konst_color;
                kc[k] = sel < 8    ? fraction(sel)
                        : sel < 12 ? 0.0f
                        : sel < 16 ? konst[sel - 12][k]
                                   : konst[sel & 3][(sel - 16) >> 2];
            }
            ka = s.konst_alpha < 8    ? fraction(s.konst_alpha)
                 : s.konst_alpha < 16 ? 0.0f
                                      : konst[s.konst_alpha & 3][(s.konst_alpha - 16) >> 2];
            // Input sel of a color unit in channel k, or of an alpha unit; a, b and c in 0 to 1.
            const auto color_in = [&](uint32_t sel, int k, bool abc) {
                float v;
                if (sel < 8)
                    v = reg[sel >> 1][(sel & 1) ? 3 : k];
                else
                    switch (sel) {
                    case SL_CC_TEXC: v = tex[k]; break;
                    case SL_CC_TEXA: v = tex[3]; break;
                    case SL_CC_RASC: v = ras_color[k]; break;
                    case SL_CC_RASA: v = ras_color[3]; break;
                    case SL_CC_ONE: v = 1.0f; break;
                    case SL_CC_HALF: v = 128.0f / 255.0f; break;
                    case SL_CC_KONST: v = kc[k]; break;
                    default: v = 0.0f; break;
                    }
                return abc ? unit(v) : v;
            };
            const auto alpha_in = [&](uint32_t sel, bool abc) {
                float v;
                if (sel < 4)
                    v = reg[sel][3];
                else
                    v = sel == SL_CA_TEXA ? tex[3] : sel == SL_CA_RASA ? ras_color[3] : sel == SL_CA_KONST ? ka : 0.0f;
                return abc ? unit(v) : v;
            };
            // d + lerp(a, b, c) or d - lerp(a, b, c) with the bias and scale, or d plus c where a comparison holds.
            const auto regular = [](float a, float b, float cc, float dd, const sl_combiner_unit& u) {
                const float lerp = a + (b - a) * cc;
                float v = dd + (u.bias == SL_TB_ADDHALF   ? 128.0f / 255.0f
                                : u.bias == SL_TB_SUBHALF ? -128.0f / 255.0f
                                                          : 0.0f);
                v = u.op == SL_TEV_SUB ? v - lerp : v + lerp;
                return v * (u.scale == SL_CS_SCALE_2    ? 2.0f
                            : u.scale == SL_CS_SCALE_4  ? 4.0f
                            : u.scale == SL_CS_DIVIDE_2 ? 0.5f
                                                        : 1.0f);
            };
            const auto close = [](float a, float b) { return std::fabs(a - b) < 0.5f / 255.0f; };
            // A comparison of the color inputs a and b by red, by green then red, or by blue, green and red.
            const auto compares = [&](const sl_combiner_unit& u, bool from_alpha) {
                float a[3], b[3];
                for (int k = 0; k < 3; ++k) {
                    a[k] = color_in(from_alpha ? s.color.a : u.a, k, true);
                    b[k] = color_in(from_alpha ? s.color.b : u.b, k, true);
                }
                const int top = u.op <= SL_TEV_COMP_R8_EQ ? 0 : u.op <= SL_TEV_COMP_GR16_EQ ? 1 : 2;
                const bool equal = (u.op & 1) != 0;
                for (int k = top; k >= 0; --k)
                    if (!close(a[k], b[k]))
                        return !equal && a[k] > b[k];
                return equal;
            };
            const sl_combiner_unit& cu = s.color;
            float color[3];
            for (int k = 0; k < 3; ++k) {
                const float a = color_in(cu.a, k, true), b = color_in(cu.b, k, true), cc = color_in(cu.c, k, true);
                const float dd = color_in(cu.d, k, false);
                if (cu.op <= SL_TEV_SUB)
                    color[k] = regular(a, b, cc, dd, cu);
                else if (cu.op >= SL_TEV_COMP_RGB8_GT)
                    color[k] = dd + (((cu.op & 1) ? close(a, b) : a > b + 0.5f / 255.0f) ? cc : 0.0f);
                else
                    color[k] = dd + (compares(cu, false) ? cc : 0.0f);
                color[k] = cu.clamp ? unit(color[k]) : std::clamp(color[k], -1024.0f / 255.0f, 1023.0f / 255.0f);
            }
            const sl_combiner_unit& au = s.alpha;
            const float a = alpha_in(au.a, true), b = alpha_in(au.b, true), cc = alpha_in(au.c, true);
            const float dd = alpha_in(au.d, false);
            float alpha;
            if (au.op <= SL_TEV_SUB)
                alpha = regular(a, b, cc, dd, au);
            else if (au.op >= SL_TEV_COMP_A8_GT)
                alpha = dd + (((au.op & 1) ? close(a, b) : a > b + 0.5f / 255.0f) ? cc : 0.0f);
            else
                alpha = dd + (compares(au, true) ? cc : 0.0f);
            alpha = au.clamp ? unit(alpha) : std::clamp(alpha, -1024.0f / 255.0f, 1023.0f / 255.0f);
            // Both units read their inputs before either writes.
            color_dest = cu.dest & 3;
            alpha_dest = au.dest & 3;
            for (int k = 0; k < 3; ++k)
                reg[color_dest][k] = color[k];
            reg[alpha_dest][3] = alpha;
        }
        for (int k = 0; k < 3; ++k)
            shown[k] = unit(reg[color_dest][k]);
        shown[3] = unit(reg[alpha_dest][3]);
        if (c.write != SL_COMBINER_WRITE_VALUE)
            for (float& v : shown)
                v = c.write == SL_COMBINER_WRITE_ZERO ? 0.0f : c.write == SL_COMBINER_WRITE_ONES ? 1.0f : 1.0f - v;
    }

    // The blend's share of the source.
    float share[3] = {1.0f, 1.0f, 1.0f};
    if (material.blend == SL_BLEND_ALPHA || material.blend == SL_BLEND_ADD) {
        share[0] = share[1] = share[2] = shown[3];
    } else if (material.blend == SL_BLEND_CUSTOM) {
        const sl_blend_equation& e = material.blend_equation;
        for (int k = 0; k < 3; ++k) {
            switch (e.color_op == SL_BLEND_OP_SUBTRACT ? uint32_t{SL_BLEND_FACTOR_ZERO} : uint32_t{e.color_src}) {
            case SL_BLEND_FACTOR_ZERO: share[k] = 0.0f; break;
            case SL_BLEND_FACTOR_SRC_COLOR: share[k] = shown[k]; break;
            case SL_BLEND_FACTOR_INV_SRC_COLOR: share[k] = 1.0f - shown[k]; break;
            case SL_BLEND_FACTOR_SRC_ALPHA: share[k] = shown[3]; break;
            case SL_BLEND_FACTOR_INV_SRC_ALPHA: share[k] = 1.0f - shown[3]; break;
            default: break; // one, or the destination's, which no light knows
            }
        }
    }
    uint32_t packed = 0;
    for (int k = 0; k < 3; ++k) {
        const float v = std::clamp(std::round(shown[k] * share[k] * 255.0f), 0.0f, 255.0f);
        packed |= static_cast<uint32_t>(v) << (16 - 8 * k);
    }
    return packed ? light_color_set | packed : 0;
}

Mat34 presented_world(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                      const Pairing* pairing, uint32_t xform) {
    if (xform >= current.xform_count)
        return Mat34{};
    if (pairing)
        return presented(current, previous, *pairing, xform, frame.alpha, 0);
    return xform < frame.xform_count ? Mat34(frame.xforms[xform]) : Mat34{};
}

bool place_lights(const sl_resolved_frame& frame, const Frame& current, const Frame* previous, const Pairing* pairing,
                  Vector<PlacedLight>& out) {
    out.clear();
    if (!out.reserve(current.given_lights.size()))
        return false;
    for (const FrameLight& light : current.given_lights) {
        const Mat34 world = presented_world(frame, current, previous, pairing, light.xform);
        const Vec3 at = transform_point(world, Vec3{light.center[0], light.center[1], light.center[2]});
        if (!std::isfinite(at.x) || !std::isfinite(at.y) || !std::isfinite(at.z))
            continue;
        PlacedLight placed{{at.x, at.y, at.z},
                           light.reach,
                           {light.color[0], light.color[1], light.color[2]},
                           static_cast<float>(light.kind),
                           light.view,
                           light.coverage,
                           light.owner,
                           light.size};
        (void)out.push_back(placed);
    }
    return true;
}

void merge_lights(Vector<PlacedLight>& lights) {
    struct Group {
        float sum[3];   // places times powers
        float power;    // summed
        float color[3]; // colors times coverages, summed
        float coverage; // summed
        float least;    // the smallest reach
        float most;     // the largest
    };
    Group groups[max_given_lights];
    // The kept lights' first light, by group: lights[kept_first[g]] holds the group's view and kind.
    uint16_t kept_first[max_given_lights];
    // Each light's group, for its size.
    uint16_t group_of[max_given_lights];
    const uint32_t count = static_cast<uint32_t>(std::min<size_t>(lights.size(), max_given_lights));
    // In the order of their places along a slant, then of the rest of what they are, and not in the order they come
    // in: the classes sort them by how bright each is at the camera, which a step or a turn reorders, and a light that
    // joined the first group within its reach would join another, the groups' places jumping between presents, a
    // flicker on what they light. Along a slant and not by x, then y, then z: lights a level lines up share a
    // coordinate but for a rounding that a present's blend changes, which would reorder them from one present to the
    // next. The slant is the plastic number g's 1/g, 1/g^2 and 1/g^3, which no row of a level in whole units lies
    // square to. Each value by its bits, as a total order: two lights in the same place are each other's.
    const auto key = [](float v) {
        const int32_t bits = std::bit_cast<int32_t>(v);
        return bits ^ ((bits >> 31) & INT32_MAX);
    };
    float along[max_given_lights];
    uint16_t order[max_given_lights];
    for (uint32_t i = 0; i < count; ++i) {
        const float* p = lights[i].position;
        along[i] = 0.75487767f * p[0] + 0.56984029f * p[1] + 0.43015971f * p[2];
        order[i] = static_cast<uint16_t>(i);
    }
    std::sort(order, order + count, [&](uint16_t i, uint16_t j) {
        if (key(along[i]) != key(along[j]))
            return key(along[i]) < key(along[j]);
        const PlacedLight &a = lights[i], &b = lights[j];
        const float x[] = {a.position[0], a.position[1], a.position[2], a.reach,    a.color[0],
                           a.color[1],    a.color[2],    a.kind,        a.coverage, a.size};
        const float y[] = {b.position[0], b.position[1], b.position[2], b.reach,    b.color[0],
                           b.color[1],    b.color[2],    b.kind,        b.coverage, b.size};
        for (size_t k = 0; k < std::size(x); ++k)
            if (key(x[k]) != key(y[k]))
                return key(x[k]) < key(y[k]);
        return a.view != b.view ? a.view < b.view : a.owner < b.owner;
    });
    // Each light to its place in that order, cycle by cycle: the light order[j] names goes to j.
    for (uint32_t i = 0; i < count; ++i) {
        if (order[i] == i)
            continue;
        const PlacedLight held = lights[i];
        uint32_t j = i;
        for (;;) {
            const uint32_t from = order[j];
            order[j] = static_cast<uint16_t>(j);
            if (from == i) {
                lights[j] = held;
                break;
            }
            lights[j] = lights[from];
            j = from;
        }
    }
    uint32_t kept = 0;
    const auto place = [&](const Group& g, uint32_t i) {
        const PlacedLight& first = lights[i];
        if (!(g.power > 0.0f))
            return Vec3{first.position[0], first.position[1], first.position[2]};
        return Vec3{g.sum[0] / g.power, g.sum[1] / g.power, g.sum[2] / g.power};
    };
    for (uint32_t i = 0; i < count; ++i) {
        const PlacedLight& light = lights[i];
        const float coverage = std::clamp(light.coverage, 0.0f, 1.0f);
        const float power = std::max(0.0f, std::max({light.color[0], light.color[1], light.color[2]})) * coverage;
        uint32_t joined = kept;
        for (uint32_t g = 0; g < kept; ++g) {
            const PlacedLight& first = lights[kept_first[g]];
            if (first.view != light.view || first.kind != light.kind || first.owner != light.owner)
                continue;
            // Keep adjacent fixed map fixtures of distinct hues (e.g. cyan teleporter panels beside amber corridor
            // lamps) separate so they preserve crisp contrasting colors instead of averaging toward muddy white.
            if (light.kind == 1.0f) {
                const float g2 = groups[g].color[0] * groups[g].color[0] + groups[g].color[1] * groups[g].color[1] +
                                 groups[g].color[2] * groups[g].color[2];
                const float l2 =
                    light.color[0] * light.color[0] + light.color[1] * light.color[1] + light.color[2] * light.color[2];
                if (g2 > 0.0f && l2 > 0.0f) {
                    const float dot = groups[g].color[0] * light.color[0] + groups[g].color[1] * light.color[1] +
                                      groups[g].color[2] * light.color[2];
                    if (dot * dot < 0.64f * g2 * l2)
                        continue;
                }
            }
            const Vec3 at = place(groups[g], kept_first[g]);
            const float dx = light.position[0] - at.x, dy = light.position[1] - at.y, dz = light.position[2] - at.z;
            const float join = 0.5f * std::min(light.reach, groups[g].least);
            if (dx * dx + dy * dy + dz * dz <= join * join) {
                joined = g;
                break;
            }
        }
        if (joined == kept) {
            groups[kept] = Group{{0.0f, 0.0f, 0.0f}, 0.0f, {0.0f, 0.0f, 0.0f}, 0.0f, light.reach, light.reach};
            kept_first[kept] = static_cast<uint16_t>(i);
            ++kept;
        }
        group_of[i] = static_cast<uint16_t>(joined);
        Group& g = groups[joined];
        for (int k = 0; k < 3; ++k) {
            g.sum[k] += light.position[k] * power;
            g.color[k] += light.color[k] * coverage;
        }
        g.power += power;
        g.coverage += coverage;
        g.least = std::min(g.least, light.reach);
        g.most = std::max(g.most, light.reach);
    }
    // Each group's size: the sphere about its place that holds each of its lights' own.
    float sizes[max_given_lights];
    for (uint32_t g = 0; g < kept; ++g)
        sizes[g] = 0.0f;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t g = group_of[i];
        const PlacedLight& light = lights[i];
        const Vec3 at = place(groups[g], kept_first[g]);
        const float dx = light.position[0] - at.x, dy = light.position[1] - at.y, dz = light.position[2] - at.z;
        const float size = std::sqrt(dx * dx + dy * dy + dz * dz) + std::max(light.size, 0.0f);
        if (std::isfinite(size))
            sizes[g] = std::max(sizes[g], size);
    }
    // Each kept light in the place of its first: a group's first light is at or past the group's place in the order,
    // so none is written over before it is read.
    for (uint32_t g = 0; g < kept; ++g) {
        PlacedLight out = lights[kept_first[g]];
        const Vec3 at = place(groups[g], kept_first[g]);
        out.position[0] = at.x, out.position[1] = at.y, out.position[2] = at.z;
        const float over = std::max(1.0f, groups[g].coverage);
        for (int k = 0; k < 3; ++k)
            out.color[k] = groups[g].color[k] / over;
        out.reach = groups[g].most;
        out.coverage = 1.0f;
        out.size = sizes[g];
        lights[g] = out;
    }
    (void)lights.resize(kept); // shrinks, which cannot fail
}

void dedup_split_view_lights(Vector<PlacedLight>& lights, const sl_view_desc* views, uint32_t view_count) {
    if (lights.size() < 2 || !views || view_count < 2)
        return;
    // Fast check: only run when the frame actually has at least two disjoint world views (split-screen).
    bool has_split = false;
    uint32_t first_world = UINT32_MAX;
    for (uint32_t v = 0; v < view_count; ++v) {
        if (!lights_view(views[v]) || (views[v].flags & SL_VIEW_OVER_SCENE))
            continue;
        if (first_world == UINT32_MAX) {
            first_world = v;
        } else if (!view_bounds_overlap(views[first_world], views[v])) {
            has_split = true;
            break;
        }
    }
    if (!has_split)
        return;
    size_t kept = 0;
    for (size_t i = 0; i < lights.size(); ++i) {
        const PlacedLight& l = lights[i];
        bool merged = false;
        if (l.view < view_count && lights_view(views[l.view])) {
            for (size_t j = 0; j < kept; ++j) {
                PlacedLight& k = lights[j];
                if (k.view == l.view || k.view >= view_count || !lights_view(views[k.view]))
                    continue;
                if (k.kind != l.kind || k.owner != l.owner || view_bounds_overlap(views[k.view], views[l.view]))
                    continue;
                const float dx = l.position[0] - k.position[0];
                const float dy = l.position[1] - k.position[1];
                const float dz = l.position[2] - k.position[2];
                const float tol = 0.35f * std::min(l.reach, k.reach);
                if (dx * dx + dy * dy + dz * dz > tol * tol)
                    continue;
                const float k2 = k.color[0] * k.color[0] + k.color[1] * k.color[1] + k.color[2] * k.color[2];
                const float l2 = l.color[0] * l.color[0] + l.color[1] * l.color[1] + l.color[2] * l.color[2];
                if (k2 > 0.0f && l2 > 0.0f) {
                    const float dot = k.color[0] * l.color[0] + k.color[1] * l.color[1] + k.color[2] * l.color[2];
                    if (dot * dot < 0.64f * k2 * l2)
                        continue;
                }
                k.reach = std::max(k.reach, l.reach);
                k.size = std::max(k.size, l.size);
                k.coverage = std::max(k.coverage, l.coverage);
                for (int c = 0; c < 3; ++c)
                    k.color[c] = std::max(k.color[c], l.color[c]);
                merged = true;
                break;
            }
        }
        if (!merged)
            lights[kept++] = l;
    }
    (void)lights.resize(kept);
}

// Asked several times for each of a frame's draws: its near distance alone, as depth_range's far cannot fail it.
bool lights_view(const sl_view_desc& view) {
    float near = 0.0f;
    return view.target == SL_TARGET_MAIN && (view.flags & (SL_VIEW_2D | SL_VIEW_SHADOW_MAP)) == 0 &&
           near_distance(view.camera.projection, &near);
}

bool same_lens(const sl_view_desc& a, const sl_view_desc& b) {
    return a.target == b.target && ((a.flags ^ b.flags) & SL_VIEW_2D) == 0 &&
           std::memcmp(&a.camera.projection, &b.camera.projection, sizeof a.camera.projection) == 0 &&
           std::memcmp(&a.viewport, &b.viewport, sizeof a.viewport) == 0;
}

size_t empty_lights_words(uint32_t view_count, uint32_t light_owners) {
    const size_t slots = size_t{view_count} * (light_owners + 1);
    return ((slots + 3) / 4 + light_header_rows + 1) * 4;
}

void write_empty_lights(uint32_t* out, uint32_t view_count, uint32_t light_owners) {
    const uint32_t slots = view_count * (light_owners + 1);
    const uint32_t empty = (slots + 3) / 4;
    const size_t words = empty_lights_words(view_count, light_owners);
    std::fill(out, out + words, 0u);
    for (uint32_t v = 0; v < slots; ++v)
        out[v] = empty;
    uint32_t* e = out + size_t{empty + light_header_rows - 1} * 4;
    e[1] = (empty + light_header_rows) * 4;
    e[3] = 1u | 1u << 8 | 1u << 16;
}

bool LightsWriter::write(const PlacedLight* lights, uint32_t light_count, const sl_view_desc* views,
                         uint32_t view_count, bool one_cell, uint32_t light_owners, float stop,
                         const SceneKeyLight* key) {
    words_.clear();
    light_count = std::min(light_count, max_given_lights);
    // One cell where none are given: the header is there for its up.
    one_cell = one_cell || light_count == 0;
    const uint32_t gx = one_cell ? 1 : light_grid_x, gy = one_cell ? 1 : light_grid_y;
    const uint32_t gz = one_cell ? 1 : light_grid_z;
    const uint32_t cell_count = gx * gy * gz;
    // The views' words, then the empty header and its one cell.
    if (!words_.resize(empty_lights_words(view_count, light_owners))) {
        words_.clear();
        return false;
    }
    write_empty_lights(words_.data(), view_count, light_owners);

    // Each view's eye from its world, and its lens.
    if (!eyes_.resize(view_count)) {
        words_.clear();
        return false;
    }
    for (uint32_t v = 0; v < view_count; ++v) {
        Eye& eye = eyes_[v];
        eye.from_world = Mat34(views[v].camera.view);
        const auto& m = eye.from_world.m;
        eye.scale = std::sqrt(std::max({m[0][0] * m[0][0] + m[1][0] * m[1][0] + m[2][0] * m[2][0],
                                        m[0][1] * m[0][1] + m[1][1] * m[1][1] + m[2][1] * m[2][1],
                                        m[0][2] * m[0][2] + m[1][2] * m[1][2] + m[2][2] * m[2][2]}));
        eye.lens = v;
        for (uint32_t u = 0; u < v; ++u)
            if (eyes_[u].lens == u && same_lens(views[u], views[v])) {
                eye.lens = u;
                break;
            }
    }

    for (uint32_t v = 0; v < view_count; ++v) {
        const sl_view_desc& view = views[v];
        float near = 0.0f, far = 0.0f;
        if (view.target != SL_TARGET_MAIN || (view.flags & (SL_VIEW_2D | SL_VIEW_SHADOW_MAP)) ||
            !depth_range(view.camera.projection, &near, &far))
            continue;
        const auto& p = view.camera.projection.m;
        float m0[4], m1[4], m3[4];
        for (int c = 0; c < 4; ++c) {
            m0[c] = static_cast<float>(gx) * 0.5f * (p[0][c] + p[3][c]);
            m1[c] = static_cast<float>(gy) * 0.5f * (p[3][c] - p[1][c]);
            m3[c] = p[3][c];
        }
        // The world's up in its eye space: the eye's +Y column, at unit length; none where it has no length.
        const auto& e = eyes_[v].from_world.m;
        float up[4] = {e[0][1], e[1][1], e[2][1], 0.0f};
        const float length = std::sqrt(up[0] * up[0] + up[1] * up[1] + up[2] * up[2]);
        for (int k = 0; k < 3; ++k)
            up[k] = length > 0.0f ? up[k] / length : 0.0f;
        // The scene's key light in its eye space, for relief direction and specular highlights.
        float key_dir[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        float key_color[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        if (key && key->share > 0.0f) {
            for (int k = 0; k < 3; ++k)
                key_dir[k] = e[k][0] * key->direction[0] + e[k][1] * key->direction[1] + e[k][2] * key->direction[2];
            const float kl = std::sqrt(key_dir[0] * key_dir[0] + key_dir[1] * key_dir[1] + key_dir[2] * key_dir[2]);
            if (kl > 0.0f && std::isfinite(kl)) {
                for (int k = 0; k < 3; ++k) {
                    key_dir[k] /= kl;
                    key_color[k] = std::max(key->color[k], 0.0f);
                }
                key_dir[3] = std::clamp(key->share, 0.0f, 1.0f);
            }
        }
        const float scale = static_cast<float>(gz) / std::log2(far / near);
        const float bias = -std::log2(near) * scale;
        const auto slice = [&](float w) { return std::log2(std::max(w, min_w)) * scale + bias; };

        // The lights in eye space, each by its own view's camera where that view is of this one's lens, else by this
        // one's, and the cells each one's box covers.
        const uint32_t header = static_cast<uint32_t>(words_.size() / 4);
        const uint32_t light_words = (header + light_header_rows) * 4;
        const uint32_t stop_words = light_words + light_count * 8;
        if (!boxes_.resize(light_count) || !cells_.resize(cell_count) ||
            !words_.resize(size_t{stop_words} + light_count)) {
            words_.clear();
            return false;
        }
        for (uint32_t i = 0; i < light_count; ++i) {
            const PlacedLight& light = lights[i];
            const Eye& eye = eyes_[light.view < view_count && eyes_[light.view].lens == eyes_[v].lens ? light.view : v];
            const Vec3 c =
                transform_point(eye.from_world, Vec3{light.position[0], light.position[1], light.position[2]});
            const float reach = light.reach * eye.scale;
            float* row = reinterpret_cast<float*>(&words_[light_words + size_t{i} * 8]);
            row[0] = c.x, row[1] = c.y, row[2] = c.z, row[3] = reach;
            row[4] = light.color[0], row[5] = light.color[1], row[6] = light.color[2], row[7] = light.kind;
            // Its ray stop: none toward a light of its owner alone, else its size clamped around the least stop (when
            // world_meter is known) so merged light clusters never skip solid intervening counters or walls.
            const float raw_size = std::isfinite(light.size) ? std::max(light.size, stop) : stop;
            const float size = stop > 0.0f ? std::min(raw_size, stop * 2.5f) : raw_size;
            const float ray_stop = light.owner != 0 ? -1.0f : size * eye.scale;
            std::memcpy(&words_[stop_words + i], &ray_stop, sizeof ray_stop);

            Box& box = boxes_[i];
            box.lo[0] = 1, box.hi[0] = 0; // culled
            if (!(reach > 0.0f))
                continue;
            float corners[8][3];
            float ws[8];
            float lo_w = INFINITY, hi_w = -INFINITY;
            for (uint32_t k = 0; k < 8; ++k) {
                corners[k][0] = c.x + ((k & 1) ? reach : -reach);
                corners[k][1] = c.y + ((k & 2) ? reach : -reach);
                corners[k][2] = c.z + ((k & 4) ? reach : -reach);
                ws[k] = dot4(m3, corners[k]);
                lo_w = std::min(lo_w, ws[k]);
                hi_w = std::max(hi_w, ws[k]);
            }
            // Nothing within its reach is between the near plane and the far one.
            if (hi_w < near || lo_w > far)
                continue;
            // Clip the box polyhedron against w >= w_clip so lights straddling the camera plane project to their
            // exact screen footprint instead of broadcasting across every cell on screen.
            const float w_clip = std::max(near, min_w);
            float lo_x = INFINITY, hi_x = -INFINITY, lo_y = INFINITY, hi_y = -INFINITY;
            bool any_front = false;
            const auto project_pt = [&](const float (&pt)[3], float w) {
                const float x = dot4(m0, pt) / w, y = dot4(m1, pt) / w;
                lo_x = std::min(lo_x, x), hi_x = std::max(hi_x, x);
                lo_y = std::min(lo_y, y), hi_y = std::max(hi_y, y);
                any_front = true;
            };
            for (uint32_t k = 0; k < 8; ++k) {
                if (ws[k] >= w_clip)
                    project_pt(corners[k], ws[k]);
            }
            for (uint32_t axis = 0; axis < 3; ++axis) {
                const uint32_t bit = 1u << axis;
                for (uint32_t a = 0; a < 8; ++a) {
                    if (a & bit)
                        continue;
                    const uint32_t b = a | bit;
                    if ((ws[a] < w_clip) == (ws[b] < w_clip))
                        continue;
                    const float denom = ws[b] - ws[a];
                    if (!(std::fabs(denom) > 1e-12f))
                        continue;
                    const float t = std::clamp((w_clip - ws[a]) / denom, 0.0f, 1.0f);
                    const float pt[3] = {corners[a][0] + t * (corners[b][0] - corners[a][0]),
                                         corners[a][1] + t * (corners[b][1] - corners[a][1]),
                                         corners[a][2] + t * (corners[b][2] - corners[a][2])};
                    project_pt(pt, w_clip);
                }
            }
            if (!any_front ||
                !(hi_x > 0.0f && lo_x < static_cast<float>(gx) && hi_y > 0.0f && lo_y < static_cast<float>(gy)))
                continue;
            cell_span(lo_x, hi_x, gx, &box.lo[0], &box.hi[0]);
            cell_span(lo_y, hi_y, gy, &box.lo[1], &box.hi[1]);
            cell_span(slice(std::max(lo_w, w_clip)), slice(hi_w), gz, &box.lo[2], &box.hi[2]);
        }
        // Bin the shared owner-0 lights once, then for each owner tag t > 0 reuse the base cell counts and only add
        // the few lights specific to owner t.
        uint32_t active_shared[max_given_lights];
        uint32_t active_shared_count = 0;
        uint32_t active_owned[max_given_lights];
        uint32_t active_owned_count = 0;
        for (uint32_t i = 0; i < light_count; ++i) {
            if (boxes_[i].lo[0] > boxes_[i].hi[0])
                continue;
            if (lights[i].owner == 0)
                active_shared[active_shared_count++] = i;
            else
                active_owned[active_owned_count++] = i;
        }
        Vector<uint32_t> base_counts;
        uint32_t base_total = 0;
        const bool reuse_base = light_owners > 0 && base_counts.resize(cell_count);
        const auto add_box_counts = [&](uint32_t* dst, uint32_t idx, uint32_t& sum_total) {
            const Box& box = boxes_[idx];
            const uint32_t nx = box.hi[0] - box.lo[0] + 1u;
            const uint32_t ny = box.hi[1] - box.lo[1] + 1u;
            const uint32_t nz = box.hi[2] - box.lo[2] + 1u;
            for (uint32_t z = box.lo[2]; z <= box.hi[2]; ++z) {
                const uint32_t z_off = z * gy;
                for (uint32_t y = box.lo[1]; y <= box.hi[1]; ++y) {
                    uint32_t* row = dst + (z_off + y) * gx + box.lo[0];
                    for (uint32_t x = 0; x < nx; ++x)
                        ++row[x];
                }
            }
            sum_total += nx * ny * nz;
        };
        const auto scatter_box = [&](uint32_t* cursors, uint32_t* out_words, uint32_t idx) {
            const Box& box = boxes_[idx];
            const uint32_t nx = box.hi[0] - box.lo[0] + 1u;
            for (uint32_t z = box.lo[2]; z <= box.hi[2]; ++z) {
                const uint32_t z_off = z * gy;
                for (uint32_t y = box.lo[1]; y <= box.hi[1]; ++y) {
                    uint32_t* row = cursors + (z_off + y) * gx + box.lo[0];
                    for (uint32_t x = 0; x < nx; ++x) {
                        const uint32_t place = row[x]++;
                        out_words[place >> 2] |= idx << ((place & 3u) << 3);
                    }
                }
            }
        };
        // A header for each owner tag, tag 0's before the lights: it bins the lights of all draws (owner 0), and tag
        // t's those and the lights of its owner, its draws' alone.
        for (uint32_t t = 0; t <= light_owners; ++t) {
            const uint32_t at = t == 0 ? header : static_cast<uint32_t>(words_.size() / 4);
            const uint32_t cell_words = static_cast<uint32_t>(words_.size()) + (t == 0 ? 0u : light_header_rows * 4);
            if (!words_.resize(size_t{cell_words} + cell_count)) {
                words_.clear();
                return false;
            }
            uint32_t total = 0;
            if (t == 0 || !reuse_base) {
                std::fill(cells_.begin(), cells_.end(), 0u);
                for (uint32_t s = 0; s < active_shared_count; ++s)
                    add_box_counts(cells_.data(), active_shared[s], total);
                if (t == 0 && reuse_base) {
                    std::memcpy(base_counts.data(), cells_.data(), cell_count * sizeof(uint32_t));
                    base_total = total;
                }
            } else {
                std::memcpy(cells_.data(), base_counts.data(), cell_count * sizeof(uint32_t));
                total = base_total;
            }
            if (t != 0) {
                for (uint32_t s = 0; s < active_owned_count; ++s) {
                    const uint32_t idx = active_owned[s];
                    if (lights[idx].owner == t)
                        add_box_counts(cells_.data(), idx, total);
                }
            }
            // Each cell's first index, then the indices.
            const uint32_t index_words = cell_words + cell_count;
            if (!words_.resize(size_t{index_words} + (total + 3) / 4)) {
                words_.clear();
                return false;
            }
            uint32_t first = 0;
            uint32_t* const cell_dst = words_.data() + cell_words;
            uint32_t* const cursors = cells_.data();
            for (uint32_t k = 0; k < cell_count; ++k) {
                const uint32_t count = cursors[k];
                cell_dst[k] = first | count << light_cell_first_bits;
                cursors[k] = first; // the next index's place
                first += count;
            }
            if (total > 0) {
                std::fill(words_.begin() + index_words, words_.end(), 0u);
                uint32_t* const idx_dst = words_.data() + index_words;
                for (uint32_t s = 0; s < active_shared_count; ++s)
                    scatter_box(cursors, idx_dst, active_shared[s]);
                if (t != 0) {
                    for (uint32_t s = 0; s < active_owned_count; ++s) {
                        const uint32_t idx = active_owned[s];
                        if (lights[idx].owner == t)
                            scatter_box(cursors, idx_dst, idx);
                    }
                }
            }
            // The header, now that its words are placed.
            if (!words_.resize((words_.size() + 3) / 4 * 4)) {
                words_.clear();
                return false;
            }
            float* h = reinterpret_cast<float*>(&words_[size_t{at} * 4]);
            std::memcpy(h, m0, sizeof m0);
            std::memcpy(h + 4, m1, sizeof m1);
            std::memcpy(h + 8, m3, sizeof m3);
            h[12] = scale, h[13] = bias, h[15] = 0.0f;
            words_[size_t{at} * 4 + 14] = stop_words;
            std::memcpy(h + 16, up, sizeof up);
            std::memcpy(h + 20, key_dir, sizeof key_dir);
            std::memcpy(h + 24, key_color, sizeof key_color);
            uint32_t* offsets = &words_[size_t{at + light_header_rows - 1} * 4];
            offsets[0] = light_words;
            offsets[1] = cell_words;
            offsets[2] = index_words;
            offsets[3] = gx | gy << 8 | gz << 16;
            words_[t * view_count + v] = at;
        }
    }
    return true;
}

} // namespace sonar::render
