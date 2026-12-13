// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/reflections.hpp"

#include "render/hit_textures.hpp"
#include "render/lights.hpp"
#include "render/shadows.hpp"
#include "render/texture_convert.hpp"

#include <sonar/base/math.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

double dot3(const double (&a)[3], const double (&b)[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// cos(0.01): normals within a hundredth of a radian.
constexpr double same_normal_cosine = 0.99995000041666;
constexpr double same_distance_share = 0.002;

// Whether a plane's normal is near enough to the world's up to be turned up: a level surface, a pool's, is seen
// from above whatever side the camera is on; any other, a wall a rule file marks, from the camera's side.
constexpr double level_up = 0.5;

int sign(double v) { return (v > 0.0) - (v < 0.0); }

// A square's half diagonal over its side: a piece's reach from its center across the plane.
constexpr double half_diagonal = 0.70710678118654752;

// Whether a sphere is in a view: inside each of its four sides and in front of the camera, the clip's rows w ± x,
// w ± y and w taken as planes in the world.
bool in_view(const sl_mat44& clip, const double (&at)[3], double radius) {
    const auto row = [&](int r, double (&out)[4]) {
        for (int k = 0; k < 4; ++k)
            out[k] = clip.m[r][k];
    };
    double x[4], y[4], w[4];
    row(0, x), row(1, y), row(3, w);
    double planes[5][4];
    for (int k = 0; k < 4; ++k) {
        planes[0][k] = w[k] + x[k];
        planes[1][k] = w[k] - x[k];
        planes[2][k] = w[k] + y[k];
        planes[3][k] = w[k] - y[k];
        planes[4][k] = w[k];
    }
    for (const double (&p)[4] : planes) {
        // A side with no direction holds everywhere or nowhere: an orthographic view's w is 1 at every place.
        const double length = std::sqrt(p[0] * p[0] + p[1] * p[1] + p[2] * p[2]);
        if (length > 0.0 ? (p[0] * at[0] + p[1] * at[1] + p[2] * at[2] + p[3]) / length < -radius : p[3] < 0.0)
            return false;
    }
    return true;
}

} // namespace

bool place_reflectors(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                      const Pairing* pairing, Vector<PlacedReflector>& out) {
    out.clear();
    if (!out.reserve(current.reflectors.size()))
        return false;
    for (const FrameReflector& r : current.reflectors) {
        if (r.draw >= current.draw_count || r.axis > 2)
            continue;
        const uint32_t v = current.draws[r.draw].view.id - 1;
        if (v >= current.view_count || !lights_view(current.views[v]))
            continue;
        const Mat34 world = presented_world(frame, current, previous, pairing, r.xform);
        const Vec3 at = transform_point(world, Vec3{r.center[0], r.center[1], r.center[2]});
        // The plane's normal is the cross of the transform's two other columns, which a transform that scales one
        // axis more than another, or shears, turns as the plane turns, where the axis's own column would not.
        const int a = (r.axis + 1) % 3, b = (r.axis + 2) % 3;
        const double ca[3] = {world.m[0][a], world.m[1][a], world.m[2][a]};
        const double cb[3] = {world.m[0][b], world.m[1][b], world.m[2][b]};
        double n[3] = {ca[1] * cb[2] - ca[2] * cb[1], ca[2] * cb[0] - ca[0] * cb[2], ca[0] * cb[1] - ca[1] * cb[0]};
        const double length = std::sqrt(dot3(n, n));
        if (!(length > 0.0) || !std::isfinite(length) || !std::isfinite(at.x) || !std::isfinite(at.y) ||
            !std::isfinite(at.z))
            continue;
        for (double& c : n)
            c /= length;
        // The cross's length is how the transform scales an area across the plane; its root, a side.
        const double area = static_cast<double>(r.area) * length;
        const double radius = static_cast<double>(r.side) * std::sqrt(length) * half_diagonal;
        (void)out.push_back(
            PlacedReflector{{n[0], n[1], n[2]}, {at.x, at.y, at.z}, r.largest, r.f0, v, area, radius, r.sharp});
    }
    return true;
}

namespace {

// A texture's texels one at a time, a BC texture's by the block that holds them, the last block kept. The format is
// fixed for a whole measure, so no texel asks it again.
template <sl_texture_format Format>
class Texels {
  public:
    Texels(const Texture& t, const uint8_t* bytes) : t_(t), bytes_(bytes) {}
    void at(uint32_t x, uint32_t y, uint8_t (&c)[4]) {
        const uint64_t i = uint64_t{y} * t_.width + x;
        if constexpr (Format == SL_TEXTURE_RGBA8) {
            std::memcpy(c, bytes_ + i * 4, 4);
        } else if constexpr (Format == SL_TEXTURE_R8) {
            // Its alpha is its value, which says nothing of where it is painted: covered throughout.
            c[0] = c[1] = c[2] = bytes_[i];
            c[3] = 255;
        } else if constexpr (Format == SL_TEXTURE_RG8) {
            c[0] = c[1] = c[2] = bytes_[i * 2];
            c[3] = bytes_[i * 2 + 1];
        } else if constexpr (Format == SL_TEXTURE_RGB565) {
            rgb565_to_rgba8(bytes_ + i * 2, 1, 1, c);
        } else {
            static_assert(Format == SL_TEXTURE_BC1 || Format == SL_TEXTURE_BC2 || Format == SL_TEXTURE_BC3);
            const uint64_t block = uint64_t{y / 4} * ((t_.width + 3) / 4) + x / 4;
            if (block != cached_) {
                const uint8_t* in = bytes_ + block * (Format == SL_TEXTURE_BC1 ? 8 : 16);
                if constexpr (Format == SL_TEXTURE_BC1)
                    bc1_to_rgba8(in, 4, 4, block_);
                else if constexpr (Format == SL_TEXTURE_BC2)
                    bc2_to_rgba8(in, 4, 4, block_);
                else
                    bc3_to_rgba8(in, 4, 4, block_);
                cached_ = block;
            }
            std::memcpy(c, block_ + ((y % 4) * 4 + x % 4) * 4, 4);
        }
    }

  private:
    const Texture& t_;
    const uint8_t* bytes_;
    uint64_t cached_ = UINT64_MAX;
    uint8_t block_[64] = {};
};

constexpr uint32_t detail_grid = 64; // cells each way at most
constexpr uint32_t detail_box = 4;   // texels each way a cell reads at most
constexpr double detail_scale = 400.0;

// Each channel's share of a texel's luminance for every value it can hold: 0.2126 * red, 0.7152 * green and
// 0.0722 * blue, the same doubles the products give one texel at a time (the build contracts no multiply-add).
struct LuminanceShares {
    double red[256], green[256], blue[256];
};
constexpr LuminanceShares luminance_shares = [] {
    LuminanceShares s{};
    for (int c = 0; c < 256; ++c) {
        s.red[c] = 0.2126 * c;
        s.green[c] = 0.7152 * c;
        s.blue[c] = 0.0722 * c;
    }
    return s;
}();

template <sl_texture_format Format>
uint8_t measure_detail(const Texture& t, const uint8_t* bytes) {
    Texels<Format> texels(t, bytes);
    const uint32_t gw = std::min(detail_grid, t.width), gh = std::min(detail_grid, t.height);
    float luminance[detail_grid * detail_grid];
    bool paint[detail_grid * detail_grid];
    uint32_t painted = 0;
    const uint32_t blocks_x = (t.width + 3) / 4;
    const auto expand5 = [](uint32_t v) -> uint32_t { return (v << 3) | (v >> 2); };
    const auto expand6 = [](uint32_t v) -> uint32_t { return (v << 2) | (v >> 4); };
    uint64_t cached_bc1_block = UINT64_MAX;
    double bc1_lum[4] = {};
    bool bc1_opaque[4] = {};
    uint32_t bc1_indices = 0;
    for (uint32_t cy = 0; cy < gh; ++cy) {
        const uint32_t y0 = static_cast<uint32_t>(uint64_t{cy} * t.height / gh);
        const uint32_t y1 = static_cast<uint32_t>(uint64_t{cy + 1} * t.height / gh);
        const uint32_t bh = std::min(detail_box, y1 - y0), by = y0 + (y1 - y0 - bh) / 2;
        for (uint32_t cx = 0; cx < gw; ++cx) {
            const uint32_t x0 = static_cast<uint32_t>(uint64_t{cx} * t.width / gw);
            const uint32_t x1 = static_cast<uint32_t>(uint64_t{cx + 1} * t.width / gw);
            const uint32_t bw = std::min(detail_box, x1 - x0), bx = x0 + (x1 - x0 - bw) / 2;
            double sum = 0.0;
            uint32_t covered = 0;
            if constexpr (Format == SL_TEXTURE_BC1) {
                if ((bx >> 2) == ((bx + bw - 1) >> 2) && (by >> 2) == ((by + bh - 1) >> 2)) {
                    const uint64_t blk = uint64_t{by >> 2} * blocks_x + (bx >> 2);
                    if (blk != cached_bc1_block) {
                        const uint8_t* in = bytes + blk * 8;
                        const uint32_t c0 = uint32_t{in[0]} | (uint32_t{in[1]} << 8);
                        const uint32_t c1 = uint32_t{in[2]} | (uint32_t{in[3]} << 8);
                        const uint32_t r0 = expand5(c0 >> 11), g0 = expand6((c0 >> 5) & 63u), b0 = expand5(c0 & 31u);
                        const uint32_t r1 = expand5(c1 >> 11), g1 = expand6((c1 >> 5) & 63u), b1 = expand5(c1 & 31u);
                        bc1_lum[0] = luminance_shares.red[r0] + luminance_shares.green[g0] + luminance_shares.blue[b0];
                        bc1_lum[1] = luminance_shares.red[r1] + luminance_shares.green[g1] + luminance_shares.blue[b1];
                        bc1_opaque[0] = bc1_opaque[1] = bc1_opaque[2] = true;
                        if (c0 > c1) {
                            const uint32_t r2 = (2u * r0 + r1 + 1u) / 3u;
                            const uint32_t g2 = (2u * g0 + g1 + 1u) / 3u;
                            const uint32_t b2 = (2u * b0 + b1 + 1u) / 3u;
                            const uint32_t r3 = (r0 + 2u * r1 + 1u) / 3u;
                            const uint32_t g3 = (g0 + 2u * g1 + 1u) / 3u;
                            const uint32_t b3 = (b0 + 2u * b1 + 1u) / 3u;
                            bc1_lum[2] =
                                luminance_shares.red[r2] + luminance_shares.green[g2] + luminance_shares.blue[b2];
                            bc1_lum[3] =
                                luminance_shares.red[r3] + luminance_shares.green[g3] + luminance_shares.blue[b3];
                            bc1_opaque[3] = true;
                        } else {
                            const uint32_t r2 = (r0 + r1) >> 1;
                            const uint32_t g2 = (g0 + g1) >> 1;
                            const uint32_t b2 = (b0 + b1) >> 1;
                            bc1_lum[2] =
                                luminance_shares.red[r2] + luminance_shares.green[g2] + luminance_shares.blue[b2];
                            bc1_lum[3] = 0.0;
                            bc1_opaque[3] = false;
                        }
                        bc1_indices = uint32_t{in[4]} | (uint32_t{in[5]} << 8) | (uint32_t{in[6]} << 16) |
                                      (uint32_t{in[7]} << 24);
                        cached_bc1_block = blk;
                    }
                    if (bw == 4 && bh == 4) {
                        const uint32_t idx = bc1_indices;
                        const uint32_t lo = idx & 0x55555555u;
                        const uint32_t hi = (idx >> 1) & 0x55555555u;
                        const uint32_t n0 = static_cast<uint32_t>(std::popcount((~lo & ~hi) & 0x55555555u));
                        const uint32_t n1 = static_cast<uint32_t>(std::popcount(lo & ~hi));
                        const uint32_t n2 = static_cast<uint32_t>(std::popcount(~lo & hi));
                        const uint32_t n3 = 16u - n0 - n1 - n2;
                        sum = static_cast<double>(n0) * bc1_lum[0] + static_cast<double>(n1) * bc1_lum[1] +
                              static_cast<double>(n2) * bc1_lum[2] +
                              (bc1_opaque[3] ? static_cast<double>(n3) * bc1_lum[3] : 0.0);
                        covered = bc1_opaque[3] ? 16u : (16u - n3);
                    } else {
                        const uint32_t lx0 = bx & 3u, ly0 = by & 3u;
                        for (uint32_t y = ly0; y < ly0 + bh; ++y)
                            for (uint32_t x = lx0; x < lx0 + bw; ++x) {
                                const uint32_t code = (bc1_indices >> ((y * 4 + x) * 2)) & 3u;
                                if (bc1_opaque[code]) {
                                    sum += bc1_lum[code];
                                    ++covered;
                                }
                            }
                    }
                } else {
                    for (uint32_t y = by; y < by + bh; ++y)
                        for (uint32_t x = bx; x < bx + bw; ++x) {
                            uint8_t c[4];
                            texels.at(x, y, c);
                            if (c[3] < 128)
                                continue;
                            sum +=
                                luminance_shares.red[c[0]] + luminance_shares.green[c[1]] + luminance_shares.blue[c[2]];
                            ++covered;
                        }
                }
            } else {
                for (uint32_t y = by; y < by + bh; ++y)
                    for (uint32_t x = bx; x < bx + bw; ++x) {
                        uint8_t c[4];
                        texels.at(x, y, c);
                        if (c[3] < 128)
                            continue;
                        sum += luminance_shares.red[c[0]] + luminance_shares.green[c[1]] + luminance_shares.blue[c[2]];
                        ++covered;
                    }
            }
            const uint32_t cell = cy * gw + cx;
            paint[cell] = covered * 2 >= bw * bh;
            luminance[cell] = paint[cell] ? static_cast<float>(sum / (255.0 * covered)) : 0.0f;
            painted += paint[cell] ? 1u : 0u;
        }
    }
    if (painted == 0 || painted * 5 < gw * gh)
        return detail_unmeasured;
    double difference = 0.0, total = 0.0;
    for (uint32_t cy = 0; cy < gh; ++cy)
        for (uint32_t cx = 0; cx < gw; ++cx) {
            const uint32_t cell = cy * gw + cx;
            if (!paint[cell])
                continue;
            const uint32_t around[4] = {cy * gw + (cx + 1) % gw, cy * gw + (cx + gw - 1) % gw,
                                        ((cy + 1) % gh) * gw + cx, ((cy + gh - 1) % gh) * gw + cx};
            double near = 0.0;
            uint32_t n = 0;
            for (const uint32_t a : around)
                if (paint[a] && a != cell)
                    near += luminance[a], ++n;
            total += luminance[cell];
            if (n)
                difference += std::fabs(luminance[cell] - near / n);
        }
    const double detail = difference / painted / std::max(total / painted, 0.05);
    return static_cast<uint8_t>(std::clamp(std::round(detail * detail_scale), 0.0, 254.0));
}

} // namespace

uint8_t paint_detail(const Texture& t, const void* data) {
    if (!data || t.width == 0 || t.height == 0)
        return detail_unmeasured;
    const auto* bytes = static_cast<const uint8_t*>(data);
    switch (t.format) {
    case SL_TEXTURE_RGBA8: return measure_detail<SL_TEXTURE_RGBA8>(t, bytes);
    case SL_TEXTURE_R8: return measure_detail<SL_TEXTURE_R8>(t, bytes);
    case SL_TEXTURE_RG8: return measure_detail<SL_TEXTURE_RG8>(t, bytes);
    case SL_TEXTURE_RGB565: return measure_detail<SL_TEXTURE_RGB565>(t, bytes);
    case SL_TEXTURE_BC1: return measure_detail<SL_TEXTURE_BC1>(t, bytes);
    case SL_TEXTURE_BC2: return measure_detail<SL_TEXTURE_BC2>(t, bytes);
    case SL_TEXTURE_BC3: return measure_detail<SL_TEXTURE_BC3>(t, bytes);
    default: return detail_unmeasured;
    }
}

float paint_roughness(uint8_t detail) {
    if (detail == detail_unmeasured)
        return 0.6f;
    constexpr float smooth = 0.03f * static_cast<float>(detail_scale), busy = 0.15f * static_cast<float>(detail_scale);
    const float t = std::clamp((static_cast<float>(detail) - smooth) / (busy - smooth), 0.0f, 1.0f);
    return 0.45f + 0.5f * t * t * (3.0f - 2.0f * t);
}

uint8_t roughness_step(uint8_t detail) { return paint_roughness(detail) < 0.525f ? 2 : 3; }

float paint_gloss(uint8_t detail) {
    if (detail == detail_unmeasured)
        return 0.0f;
    return std::clamp((0.75f - paint_roughness(detail)) / 0.3f, 0.0f, 1.0f);
}

uint32_t env_textures(const Material& material) {
    if (!material.has_combiner)
        return 0;
    const sl_combiner_desc& c = material_combiner(material);
    uint32_t textures = 0;
    for (uint32_t i = 0; i < c.stage_count && i < SL_COMBINER_MAX_STAGES; ++i) {
        const sl_combiner_stage& s = c.stages[i];
        if (s.texture < SL_DRAW_MAX_TEXTURES && s.texcoord < c.texgen_count && s.texcoord < SL_COMBINER_MAX_TEXGENS &&
            c.texgens[s.texcoord].type == SL_TEXGEN_MATRIX && c.texgens[s.texcoord].source == SL_TEXGEN_FROM_NORMAL)
            textures |= 1u << s.texture;
    }
    return textures;
}

uint32_t specular_channels(const Material& material) {
    if (!material.has_combiner)
        return 0;
    const sl_combiner_desc& c = material_combiner(material);
    uint32_t channels = 0;
    for (uint32_t j = 0; j < 2 && j < c.channel_count; ++j) {
        const sl_combiner_lighting& l = c.lighting[j];
        if (l.lit && l.lights && l.attenuation == SL_ATTENUATION_SPECULAR &&
            l.material_source == SL_CHANNEL_FROM_REGISTER)
            channels |= 1u << j;
    }
    return channels;
}

float maker_gloss(const Material& material, const sl_draw_desc& d, const TextureMean* means, uint32_t count,
                  const float* ras) {
    const uint32_t env = env_textures(material), specular = specular_channels(material);
    if (env == 0 && (specular == 0 || !d.combiner_params))
        return 0.0f;
    const float shown = shown_luminance(shown_light(material, d, means, count, ras));
    if (!(shown > 0.0f))
        return 0.0f;
    TextureMean dark[SL_DRAW_MAX_TEXTURES];
    count = std::min<uint32_t>(count, SL_DRAW_MAX_TEXTURES);
    for (uint32_t t = 0; t < count; ++t) {
        dark[t] = means[t];
        if (env >> t & 1u)
            dark[t].rgb[0] = dark[t].rgb[1] = dark[t].rgb[2] = 0.0f;
    }
    sl_draw_desc without = d;
    sl_combiner_params params{};
    if (specular && d.combiner_params) {
        params = *d.combiner_params;
        for (uint32_t j = 0; j < 2; ++j)
            if (specular >> j & 1u)
                params.material[j][0] = params.material[j][1] = params.material[j][2] = 0;
        without.combiner_params = &params;
    }
    const float left = shown_luminance(shown_light(material, without, dark, count, ras));
    return std::clamp(1.0f - left / shown, 0.0f, 1.0f);
}

float grazing_share(float f0, uint8_t rough) {
    return grazing_at(f0, reflect_roughness[rough < reflect_rough_steps ? rough : 0]);
}

float grazing_at(float f0, float r) {
    // reflected()'s terms at a cosine of 0, where 2^(-9.28 n.v) is 1.
    const float x = 1.0f - r;
    const float a004 = std::min(x * x, 1.0f) * x + 0.0425f - 0.0275f * r;
    const float scale = 1.04f - 0.572f * r - 1.04f * a004, bias = 1.04f * a004 + 0.022f * r - 0.04f;
    return std::clamp(f0 * scale + bias, 0.0f, 1.0f);
}

float reflective_roughness(uint8_t rough, uint8_t plane, uint8_t shine) {
    if (rough == 0 || rough >= reflect_rough_steps)
        return 0.0f;
    if (plane || shine == 0)
        return reflect_roughness[rough];
    return static_cast<float>(shine) / 255.0f;
}

uint32_t reflect_shine(float f0, float roughness) {
    const auto unorm16 = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f); };
    return unorm16(f0) | unorm16(roughness) << 16;
}

bool water_material(const Material& material, uint32_t scrolled, uint32_t copied) {
    if (!material.has_combiner)
        return false;
    const sl_combiner_desc& c = material_combiner(material);
    for (uint32_t i = 0; i < c.stage_count && i < SL_COMBINER_MAX_STAGES; ++i) {
        const sl_combiner_stage& s = c.stages[i];
        const sl_combiner_stage_indirect& ind = s.indirect;
        const bool offset = ind.lookup < c.indirect_count && ind.lookup < SL_COMBINER_MAX_INDIRECTS &&
                            (ind.matrix & 3u) != 0 && (ind.matrix >> 2) != 3;
        if (!offset)
            continue;
        if (scrolled >> (s.texcoord & 7u) & 1u || scrolled >> (c.indirects[ind.lookup].texcoord & 7u) & 1u)
            return true;
        if (s.texture < SL_DRAW_MAX_TEXTURES && copied >> s.texture & 1u)
            return true;
    }
    return false;
}

bool same_plane(const ReflectPlane& a, const ReflectPlane& b) {
    return dot3(a.normal, b.normal) > same_normal_cosine &&
           std::fabs(a.d - b.d) <= same_distance_share * std::max(a.largest, b.largest);
}

bool PlaneChooser::choose(const PlacedReflector* placed, size_t count, const double (&camera)[3],
                          const sl_mat44& clip_from_world, double seconds, ReflectPlane& out) {
    pieces_.clear();
    for (size_t i = 0; i < count; ++i) {
        const PlacedReflector& p = placed[i];
        if (!(p.area > 0.0) || !in_view(clip_from_world, p.at, p.radius))
            continue;
        ReflectPlane plane;
        std::memcpy(plane.normal, p.normal, sizeof plane.normal);
        const double toward[3] = {camera[0] - p.at[0], camera[1] - p.at[1], camera[2] - p.at[2]};
        const bool flip =
            std::fabs(plane.normal[1]) >= level_up ? plane.normal[1] < 0.0 : dot3(plane.normal, toward) < 0.0;
        if (flip)
            for (double& c : plane.normal)
                c = -c;
        plane.d = -dot3(plane.normal, p.at);
        plane.largest = p.largest;
        plane.f0 = p.f0;
        // Its share of the view, as a solid angle: its area over its distance squared, times the cosine of the angle
        // it is seen at, so that a long ledge at the camera's height, seen edge on, does not outweigh the floor below.
        // Its distance is at least its area's side, so that a piece the camera is over is a share and not a pole.
        const double distance2 = std::max({dot3(toward, toward), p.area, 1e-12});
        const double seen = std::fabs(dot3(plane.normal, toward)) / std::sqrt(std::max(dot3(toward, toward), 1e-12));
        // Sharp reflectors (water, flat glass mirrors) rely on the planar mirror to reflect close overhead actors that
        // screen-space reflections cannot see, whereas rough painted floors already look smooth under SSR/probe.
        plane.size = (p.area * seen / distance2) * (p.sharp != 0 ? 4.0 : 1.0);
        plane.area = p.area;
        if (!pieces_.push_back(plane))
            break;
    }
    // Merged in an order of their own, the largest in area first, so a plane begins at its main piece whatever order
    // the draws came in; each into the first plane it is one with, whose normal and distance become its pieces' sums
    // by area over their area, so a small piece a step's height off moves it by its share alone.
    std::sort(pieces_.begin(), pieces_.end(), [](const ReflectPlane& a, const ReflectPlane& b) {
        if (a.area != b.area)
            return a.area > b.area;
        if (a.d != b.d)
            return a.d < b.d;
        if (a.size != b.size)
            return a.size > b.size;
        return std::lexicographical_compare(a.normal, a.normal + 3, b.normal, b.normal + 3);
    });
    planes_.clear();
    sums_.clear();
    for (const ReflectPlane& plane : pieces_) {
        const Sum sum{{plane.normal[0] * plane.area, plane.normal[1] * plane.area, plane.normal[2] * plane.area},
                      plane.d * plane.area};
        bool merged = false;
        for (size_t k = 0; k < planes_.size() && !merged; ++k) {
            ReflectPlane& q = planes_[k];
            if (!same_plane(q, plane))
                continue;
            Sum& t = sums_[k];
            for (int j = 0; j < 3; ++j)
                t.normal[j] += sum.normal[j];
            t.d += sum.d;
            q.area += plane.area;
            const double length = std::sqrt(dot3(t.normal, t.normal));
            for (int j = 0; j < 3; ++j)
                q.normal[j] = t.normal[j] / length;
            q.d = t.d / q.area;
            q.size += plane.size;
            if (plane.largest > q.largest)
                q.largest = plane.largest, q.f0 = plane.f0;
            merged = true;
        }
        if (merged)
            continue;
        if (!planes_.push_back(plane))
            break;
        if (!sums_.push_back(sum)) {
            planes_.pop_back();
            break;
        }
    }
    // The candidates: the planes the camera is above. The held one, while a candidate, stays until another is the
    // margin times larger.
    const ReflectPlane* best = nullptr;
    const ReflectPlane* held = nullptr;
    for (const ReflectPlane& q : planes_) {
        if (!(dot3(q.normal, camera) + q.d > 0.0) || !std::isfinite(q.size))
            continue;
        if (!best || q.size > best->size)
            best = &q;
        if (held_ && !held && same_plane(q, last_))
            held = &q;
    }
    if (!best) {
        held_ = false;
        return false;
    }
    // Its weight: the held one's rises by the time's share of the fade, or, overtaken, falls by it; at 0 the larger is
    // taken with what is left of the time, so a present two fades after the last shows it whole. One taken with none
    // held rises from 0, the first after reset() is whole.
    const float step = seconds > 0.0 ? static_cast<float>(std::min(seconds / mirror_fade_seconds, 2.0)) : 0.0f;
    ReflectPlane chosen;
    if (held && !(best->size > reflect_switch_margin * held->size)) {
        chosen = *held;
        chosen.weight = std::min(1.0f, last_.weight + step);
    } else if (held && last_.weight - step > 0.0f) {
        chosen = *held;
        chosen.weight = last_.weight - step;
    } else {
        chosen = *best;
        chosen.weight = std::min(1.0f, held ? step - last_.weight : fresh_ ? 1.0f : step);
    }
    held_ = true;
    fresh_ = false;
    last_ = chosen;
    if (!(chosen.weight > 0.0f))
        return false;
    out = chosen;
    return true;
}

bool mirror_matrix(const ReflectPlane& plane, const sl_mat44& clip_from_world, float (&out)[4][4], double clip_bias) {
    double c[4][4], inverse[4][4];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k)
            c[r][k] = clip_from_world.m[r][k];
    if (!invert4(c, inverse))
        return false;
    // R, the reflection about the plane: p - 2 (n · p + d) n.
    const double (&n)[3] = plane.normal;
    double reflect[4][4] = {};
    for (int r = 0; r < 3; ++r) {
        for (int k = 0; k < 3; ++k)
            reflect[r][k] = (r == k ? 1.0 : 0.0) - 2.0 * n[r] * n[k];
        reflect[r][3] = -2.0 * plane.d * n[r];
    }
    reflect[3][3] = 1.0;
    // C · R · C⁻¹.
    double cr[4][4], m[4][4];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += c[r][j] * reflect[j][k];
            cr[r][k] = sum;
        }
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += cr[r][j] * inverse[j][k];
            m[r][k] = sum;
        }
    // What is reflected lies on the far side of the plane in the mirrored world, the camera's side's image: the plane
    // with its sign turned, -(n, d), in the mirrored clip, whose points are C times the mirrored world's.
    const double world_plane[4] = {-n[0], -n[1], -n[2], -plane.d - clip_bias};
    double clip_plane[4];
    for (int k = 0; k < 4; ++k) {
        double sum = 0.0;
        for (int j = 0; j < 4; ++j)
            sum += inverse[j][k] * world_plane[j];
        clip_plane[k] = sum;
    }
    const double q[4] = {static_cast<double>(sign(clip_plane[0])), static_cast<double>(sign(clip_plane[1])), 1.0, 1.0};
    const double cq = clip_plane[0] * q[0] + clip_plane[1] * q[1] + clip_plane[2] * q[2] + clip_plane[3] * q[3];
    if (!(cq > 1e-12) || !std::isfinite(cq))
        return false;
    double row2[4] = {};
    for (int k = 0; k < 4; ++k)
        for (int j = 0; j < 4; ++j)
            row2[k] += clip_plane[j] / cq * m[j][k];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            out[r][k] = static_cast<float>(r == 2 ? row2[k] : m[r][k]);
            if (!std::isfinite(out[r][k]))
                return false;
        }
    return true;
}

bool probe_matrix(uint32_t face, const double (&camera)[3], double near_plane, double far_plane,
                  const sl_mat44& clip_from_world, float (&out)[4][4]) {
    if (face >= 6 || !(near_plane > 0.0) || !(far_plane > near_plane) || !std::isfinite(near_plane) ||
        !std::isfinite(far_plane))
        return false;
    double c[4][4], inverse[4][4];
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k)
            c[r][k] = clip_from_world.m[r][k];
    if (!invert4(c, inverse))
        return false;
    // Left-handed (right, up, forward) matching surround.hlsli's surround_direction(face, st): b.r x b.u = +b.f,
    // opposite a standard right-handed camera (right x up = -forward), so triangle winding is reversed in clip space
    // and entry.mirrored's flipped culling draws front faces directly without flipping X in effects_probe_pack.frag.
    struct Basis {
        double f[3], r[3], u[3];
    };
    static constexpr Basis bases[6] = {
        {{1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}, {0.0, 1.0, 0.0}},  // +X
        {{-1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}, {0.0, 1.0, 0.0}},  // -X
        {{0.0, 1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, -1.0}},  // +Y
        {{0.0, -1.0, 0.0}, {1.0, 0.0, 0.0}, {0.0, 0.0, 1.0}},  // -Y
        {{0.0, 0.0, 1.0}, {1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}},   // +Z
        {{0.0, 0.0, -1.0}, {-1.0, 0.0, 0.0}, {0.0, 1.0, 0.0}}, // -Z
    };
    const Basis& b = bases[face];
    const double z_scale = far_plane / (far_plane - near_plane);
    const double z_bias = -near_plane * z_scale;
    double cf[4][4] = {};
    for (int k = 0; k < 3; ++k) {
        cf[0][k] = b.r[k];
        cf[1][k] = b.u[k];
        cf[2][k] = z_scale * b.f[k];
        cf[3][k] = b.f[k];
    }
    cf[0][3] = -dot3(b.r, camera);
    cf[1][3] = -dot3(b.u, camera);
    const double fc = dot3(b.f, camera);
    cf[2][3] = -z_scale * fc + z_bias;
    cf[3][3] = -fc;
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += cf[r][j] * inverse[j][k];
            out[r][k] = static_cast<float>(sum);
            if (!std::isfinite(out[r][k]))
                return false;
        }
    return true;
}

void clip_from_world(const sl_mat44& projection, const sl_mat34& view, double (&out)[4][4]) {
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = k == 3 ? static_cast<double>(projection.m[r][3]) : 0.0;
            for (int j = 0; j < 3; ++j)
                sum += static_cast<double>(projection.m[r][j]) * view.m[j][k];
            out[r][k] = sum;
        }
}

namespace {

// The world from the eye of view, its eye from the world inverted. False where it cannot be.
bool world_from_eye(const sl_mat34& view, double (&out)[4][4]) {
    double full[4][4] = {};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            full[r][k] = view.m[r][k];
    full[3][3] = 1.0;
    return invert4(full, out);
}

} // namespace

bool clip_from_eye(const double (&clip_from_world)[4][4], const sl_mat34& view, double (&out)[4][4]) {
    double world[4][4];
    if (!world_from_eye(view, world))
        return false;
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 4; ++k) {
            double sum = 0.0;
            for (int j = 0; j < 4; ++j)
                sum += clip_from_world[r][j] * world[j][k];
            if (!std::isfinite(sum))
                return false;
            out[r][k] = sum;
        }
    return true;
}

bool march_uniforms(const ScreenHistory& history, const sl_mat34& view, MarchUniforms& out) {
    std::memset(&out, 0, sizeof out);
    // The kept clip of a point in this view's eye space: C W e, its rows of x, y and w.
    double clip[4][4];
    if (!history.kept || !clip_from_eye(history.clip_from_world, view, clip))
        return false;
    static constexpr int rows[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            out.march[r][k] = static_cast<float>(clip[rows[r]][k]);
    std::memcpy(out.screen, history.screen, sizeof out.screen);
    std::memcpy(out.limit, history.limit, sizeof out.limit);
    out.trace[0] = march_steps;
    out.trace[1] = march_length;
    out.trace[2] = march_thickness;
    return true;
}

bool ray_reflect_uniforms(const ScreenHistory& history, const sl_mat34& view, const sl_mat44& projection, double far,
                          uint32_t height, RayReflectUniforms& out) {
    std::memset(&out, 0, sizeof out);
    double world[4][4];
    if (!march_uniforms(history, view, out.march) || !world_from_eye(view, world) || height == 0) {
        std::memset(&out, 0, sizeof out);
        return false;
    }
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k)
            out.world[r][k] = static_cast<float>(world[r][k]);
    // A texel's angle across the view's height: its tangent's span, 2 / p11, over the texels; 0 for a projection
    // without perspective.
    const double p11 = projection.m[1][1];
    const bool perspective = projection.m[3][2] != 0.0f;
    const double angle = perspective && p11 != 0.0 ? 2.0 / (std::fabs(p11) * height) : 0.0;
    out.cone[0] = std::isfinite(angle) ? static_cast<float>(angle) : 0.0f;
    const double reach = ray_reach * far;
    out.cone[1] = std::isfinite(reach) && reach > 0.0 ? static_cast<float>(reach) : 0.0f;
    out.cone[2] = static_cast<float>(hit_copy_size);
    out.cone[3] = static_cast<float>(hit_copy_levels);
    return true;
}

bool surround_due(const ScreenHistory& history, Surroundings& surroundings) {
    if (!history.kept || !history.around)
        return false;
    if (!surroundings.kept || std::memcmp(surroundings.clip, history.clip_from_world, sizeof surroundings.clip) != 0)
        return true;
    return ++surroundings.still >= surround_still_presents;
}

bool surround_uniforms(const ScreenHistory& history, const Surroundings& before, SurroundUniforms& out,
                       Surroundings& after) {
    std::memset(&out, 0, sizeof out);
    after = {};
    const double* eye = history.eye;
    if (!history.kept || !history.around || !(history.far > 0.0) || !std::isfinite(history.far) ||
        !std::isfinite(eye[0]) || !std::isfinite(eye[1]) || !std::isfinite(eye[2])) {
        return false;
    }
    // The kept clip of a point at the center plus a direction times its distance: the rows' xyz times the direction,
    // plus the center's own clip.
    static constexpr int rows[3] = {0, 1, 3};
    for (int r = 0; r < 3; ++r) {
        const double (&k)[4] = history.clip_from_world[rows[r]];
        const double own = k[0] * eye[0] + k[1] * eye[1] + k[2] * eye[2] + k[3];
        const double row[4] = {k[0], k[1], k[2], own};
        for (int c = 0; c < 4; ++c) {
            if (!std::isfinite(row[c])) {
                std::memset(&out, 0, sizeof out);
                return false;
            }
            out.kept[r][c] = static_cast<float>(row[c]);
        }
    }
    std::memcpy(out.screen, history.screen, sizeof out.screen);
    std::memcpy(out.limit, history.limit, sizeof out.limit);
    // The ones before, about a center near enough.
    const double moved[3] = {eye[0] - before.center[0], eye[1] - before.center[1], eye[2] - before.center[2]};
    const double length = std::sqrt(moved[0] * moved[0] + moved[1] * moved[1] + moved[2] * moved[2]);
    if (before.kept && std::isfinite(length) && length < surround_jump * history.far) {
        for (int k = 0; k < 3; ++k)
            out.moved[k] = static_cast<float>(moved[k]);
        out.moved[3] = 1.0f;
    }
    out.side[0] = static_cast<float>(surround_side);
    out.side[1] = 1.0f / static_cast<float>(surround_side);
    out.side[2] = static_cast<float>(std::min(history.far, surround_most_distance));
    after.kept = true;
    std::memcpy(after.center, eye, sizeof after.center);
    std::memcpy(after.clip, history.clip_from_world, sizeof after.clip);
    return true;
}

bool around_rows(const Surroundings& surroundings, const sl_mat34& view, double far, MarchUniforms& out) {
    std::memset(out.around, 0, sizeof out.around);
    std::memset(out.surround, 0, sizeof out.surround);
    double world[4][4];
    if (!surroundings.kept || !(far > 0.0) || !std::isfinite(far) || !world_from_eye(view, world))
        return false;
    float rows[3][4];
    for (int r = 0; r < 3; ++r)
        for (int k = 0; k < 4; ++k) {
            const double v = world[r][k] - (k == 3 ? surroundings.center[r] : 0.0);
            if (!std::isfinite(v))
                return false;
            rows[r][k] = static_cast<float>(v);
        }
    std::memcpy(out.around, rows, sizeof out.around);
    out.surround[0] = static_cast<float>(std::min(far, surround_most_distance));
    out.surround[1] = surround_steps;
    out.surround[2] = 1.0f;
    out.surround[3] = static_cast<float>(surround_side);
    return true;
}

uint32_t place_hit_lights(const PlacedLight* lights, uint32_t light_count, const sl_view_desc* views,
                          uint32_t view_count, uint32_t surfaces, double far, RayReflectUniforms& out) {
    std::memset(out.light_count, 0, sizeof out.light_count);
    std::memset(out.lights, 0, sizeof out.lights);
    if (!lights || !views || surfaces >= view_count)
        return 0;
    // A matrix's scale, its longest column's length, as LightsWriter::write takes an eye's.
    const auto scale_of = [](const auto& m) {
        double s = 0.0;
        for (int c = 0; c < 3; ++c)
            s = std::max(s, double{m[0][c]} * m[0][c] + double{m[1][c]} * m[1][c] + double{m[2][c]} * m[2][c]);
        return std::sqrt(s);
    };
    const double world_scale = scale_of(out.world);
    const double eye[3] = {out.world[0][3], out.world[1][3], out.world[2][3]};
    // Pick the ray_hit_lights most influential owner-0 lights around the camera rather than the first 8 in slant order,
    // so ray-traced reflections always receive the local lights closest to the viewer.
    struct Candidate {
        double score;
        double w[3];
        double reach;
        float color[3];
        float kind;
        uint32_t index;
    };
    Candidate best[ray_hit_lights];
    uint32_t n = 0;
    for (uint32_t i = 0; i < light_count; ++i) {
        const PlacedLight& light = lights[i];
        if (light.owner != 0 || !(light.reach > 0.0f) || !std::isfinite(light.reach))
            continue;
        const sl_mat34& camera =
            (light.view < view_count && same_lens(views[light.view], views[surfaces]) ? views[light.view]
                                                                                      : views[surfaces])
                .camera.view;
        double e[3], w[3];
        for (int r = 0; r < 3; ++r)
            e[r] = camera.m[r][0] * double{light.position[0]} + camera.m[r][1] * double{light.position[1]} +
                   camera.m[r][2] * double{light.position[2]} + camera.m[r][3];
        for (int r = 0; r < 3; ++r)
            w[r] = out.world[r][0] * e[0] + out.world[r][1] * e[1] + out.world[r][2] * e[2] + out.world[r][3];
        const double reach = light.reach * scale_of(camera.m) * world_scale;
        const double away = std::sqrt((w[0] - eye[0]) * (w[0] - eye[0]) + (w[1] - eye[1]) * (w[1] - eye[1]) +
                                      (w[2] - eye[2]) * (w[2] - eye[2]));
        if (!std::isfinite(away) || !(reach > 0.0) || !std::isfinite(reach) || !(away - reach < far * world_scale))
            continue;
        const double peak = std::max({double{light.color[0]}, double{light.color[1]}, double{light.color[2]}, 1e-4});
        const double ratio = away / reach;
        const double score = peak / (1.0 + ratio * ratio);
        Candidate cand{score, {w[0], w[1], w[2]}, reach, {light.color[0], light.color[1], light.color[2]}, light.kind,
                       i};
        if (n < ray_hit_lights) {
            best[n++] = cand;
        } else {
            uint32_t worst = 0;
            for (uint32_t j = 1; j < ray_hit_lights; ++j)
                if (best[j].score < best[worst].score ||
                    (best[j].score == best[worst].score && best[j].index > best[worst].index))
                    worst = j;
            if (cand.score > best[worst].score)
                best[worst] = cand;
        }
    }
    std::sort(best, best + n, [](const Candidate& a, const Candidate& b) {
        return a.score != b.score ? a.score > b.score : a.index < b.index;
    });
    for (uint32_t i = 0; i < n; ++i) {
        for (int k = 0; k < 3; ++k) {
            out.lights[i][0][k] = static_cast<float>(best[i].w[k]);
            out.lights[i][1][k] = best[i].color[k];
        }
        out.lights[i][0][3] = static_cast<float>(best[i].reach);
        out.lights[i][1][3] = best[i].kind;
    }
    out.light_count[0] = static_cast<float>(n);
    return n;
}

void reflect_uniforms(const ReflectPlane* plane, bool marched, const sl_mat34& view, const sl_mat44& projection,
                      uint32_t width, uint32_t height, float strength, ReflectUniforms& out, float wave_time,
                      float inv_meter) {
    std::memset(&out, 0, sizeof out);
    // The world from the eye, W = [Rw | tw], the view inverted.
    double world[4][4];
    if ((!plane && !marched) || width == 0 || height == 0 || !clip_eye_rows(projection, out.eye) ||
        !world_from_eye(view, world)) {
        std::memset(&out, 0, sizeof out);
        return;
    }
    out.plane[3] = no_plane_d;
    if (plane) {
        // The plane in eye space: a point p = W e of the world has n · p + d = (Rwᵀ n) · e + (n · tw + d).
        double n[3], d = plane->d;
        for (int k = 0; k < 3; ++k) {
            n[k] = world[0][k] * plane->normal[0] + world[1][k] * plane->normal[1] + world[2][k] * plane->normal[2];
            d += plane->normal[k] * world[k][3];
        }
        const double length = std::sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]);
        if (length > 0.0 && std::isfinite(length) && std::isfinite(d)) {
            for (int k = 0; k < 3; ++k)
                out.plane[k] = static_cast<float>(n[k] / length);
            out.plane[3] = static_cast<float>(d / length);
            out.mirror[3] = plane->f0;
            out.trace[2] = plane->weight;
        }
    }
    out.mirror[0] = 1.0f / static_cast<float>(width);
    out.mirror[1] = 1.0f / static_cast<float>(height);
    out.mirror[2] = strength;
    out.trace[0] = marched ? 1.0f : 0.0f;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            out.world[r][c] = static_cast<float>(world[r][c]);
    out.wave[0] = wave_time;
    out.wave[1] = inv_meter > 0.0f && std::isfinite(inv_meter) ? inv_meter : 0.0f;
    out.wave[2] = out.wave[1] > 0.0f ? 1.0f : 0.0f;
}

} // namespace sonar::render
