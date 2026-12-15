// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/fixed_ui_renderer.hpp"

#include <sonar/log.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

constexpr const char* log_module = "render";

uint32_t pack_rgba_f(float r, float g, float b, float a) {
    const auto c = [](float v) -> uint32_t {
        const float clamped = std::clamp(v, 0.0f, 1.0f);
        return static_cast<uint32_t>(std::lround(clamped * 255.0f));
    };
    return c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
}

// Column-major 2D orthographic matrix mapping [x0, x1] x [y0, y1] (y down) to OpenGL NDC [-1, 1] x [1, -1].
void ortho_2d(float x0, float x1, float y0, float y1, float out[16]) {
    std::memset(out, 0, 16 * sizeof(float));
    const float inv_w = x1 != x0 ? 1.0f / (x1 - x0) : 1.0f;
    const float inv_h = y1 != y0 ? 1.0f / (y1 - y0) : 1.0f;
    out[0] = 2.0f * inv_w;
    out[5] = -2.0f * inv_h;
    out[10] = -1.0f;
    out[12] = -(x1 + x0) * inv_w;
    out[13] = (y1 + y0) * inv_h;
    out[15] = 1.0f;
}

void identity_4x4(float out[16]) {
    std::memset(out, 0, 16 * sizeof(float));
    out[0] = out[5] = out[10] = out[15] = 1.0f;
}

} // namespace

FixedUiRenderer::~FixedUiRenderer() {
    for (const TextureEntry& e : textures_)
        if (e.handle)
            driver_.destroy_texture(e.handle);
    if (white_tex_)
        driver_.destroy_texture(white_tex_);
}

bool FixedUiRenderer::init() {
    if (white_tex_)
        return true;
    gpu::FixedSamplerState sampler{};
    sampler.wrap_u = gpu::AddressMode::clamp_to_edge;
    sampler.wrap_v = gpu::AddressMode::clamp_to_edge;
    sampler.min_filter = gpu::Filter::nearest;
    sampler.mag_filter = gpu::Filter::nearest;
    const uint32_t dim = std::clamp<uint32_t>(driver_.caps().min_texture_size, 1u, 16u);
    const size_t texels = size_t{dim} * dim;
    if (driver_.caps().prefer_16bit_textures) {
        uint16_t white16[256];
        std::fill_n(white16, texels, uint16_t{0xFFFFu});
        white_tex_ = driver_.create_texture(dim, dim, gpu::FixedTexFormat::rgba4444, 1, white16,
                                            texels * sizeof(uint16_t), sampler);
    } else {
        uint8_t white32[1024];
        std::fill_n(white32, texels * 4u, uint8_t{255});
        white_tex_ = driver_.create_texture(dim, dim, gpu::FixedTexFormat::rgba8, 1, white32, texels * 4u, sampler);
    }
    if (!white_tex_) {
        SL_ERROR(log_module, "fixed UI renderer could not create its white texture");
        return false;
    }
    return true;
}

FixedUiRenderer::TextureEntry* FixedUiRenderer::find(uint64_t id) {
    for (TextureEntry& e : textures_)
        if (e.id == id)
            return &e;
    return nullptr;
}

void FixedUiRenderer::pack_rgba8_to_rgba4444(const uint8_t* rgba, uint32_t width, uint32_t height,
                                             uint32_t src_stride_px, uint32_t x, uint32_t y, uint16_t* out) {
    for (uint32_t r = 0; r < height; ++r) {
        const uint8_t* row = rgba + (size_t{y + r} * src_stride_px + x) * 4u;
        uint16_t* dst = out + size_t{r} * width;
        for (uint32_t c = 0; c < width; ++c) {
            const uint16_t r4 = static_cast<uint16_t>(row[c * 4 + 0] >> 4);
            const uint16_t g4 = static_cast<uint16_t>(row[c * 4 + 1] >> 4);
            const uint16_t b4 = static_cast<uint16_t>(row[c * 4 + 2] >> 4);
            const uint16_t a4 = static_cast<uint16_t>(row[c * 4 + 3] >> 4);
            dst[c] = static_cast<uint16_t>((r4 << 12) | (g4 << 8) | (b4 << 4) | a4);
        }
    }
}

void FixedUiRenderer::texture_update(const ui::UiTexture& texture) {
    if (!texture.id || !texture.rgba8 || !texture.width || !texture.height || !texture.update_w || !texture.update_h ||
        texture.x > texture.width || texture.update_w > texture.width - texture.x || texture.y > texture.height ||
        texture.update_h > texture.height - texture.y)
        return;

    TextureEntry* entry = find(texture.id);
    if (entry && (entry->width != texture.width || entry->height != texture.height)) {
        driver_.destroy_texture(entry->handle);
        entry->handle = 0;
    }

    const bool use_16 = driver_.caps().prefer_16bit_textures;
    const gpu::FixedTexFormat fmt = use_16 ? gpu::FixedTexFormat::rgba4444 : gpu::FixedTexFormat::rgba8;
    const bool fresh = !entry || !entry->handle;

    const uint32_t x = fresh ? 0 : texture.x;
    const uint32_t y = fresh ? 0 : texture.y;
    const uint32_t w = fresh ? texture.width : texture.update_w;
    const uint32_t h = fresh ? texture.height : texture.update_h;

    const void* upload_ptr = nullptr;
    size_t upload_bytes = 0;
    if (use_16) {
        const size_t texels = size_t{w} * h;
        if (!scratch_16_.resize(texels))
            return;
        pack_rgba8_to_rgba4444(texture.rgba8, w, h, texture.width, x, y, scratch_16_.data());
        upload_ptr = scratch_16_.data();
        upload_bytes = texels * sizeof(uint16_t);
    } else if (x == 0 && w == texture.width) {
        upload_ptr = texture.rgba8 + size_t{y} * texture.width * 4u;
        upload_bytes = size_t{w} * h * 4u;
    } else {
        const size_t bytes = size_t{w} * h * 4u;
        if (!scratch_32_.resize(bytes))
            return;
        const size_t row_bytes = size_t{w} * 4u;
        const size_t stride_bytes = size_t{texture.width} * 4u;
        for (uint32_t r = 0; r < h; ++r)
            std::memcpy(scratch_32_.data() + r * row_bytes, texture.rgba8 + (size_t{y + r}) * stride_bytes + x * 4u,
                        row_bytes);
        upload_ptr = scratch_32_.data();
        upload_bytes = bytes;
    }

    if (fresh) {
        gpu::FixedSamplerState sampler{};
        sampler.wrap_u = gpu::AddressMode::clamp_to_edge;
        sampler.wrap_v = gpu::AddressMode::clamp_to_edge;
        sampler.min_filter = gpu::Filter::linear;
        sampler.mag_filter = gpu::Filter::linear;
        const uint32_t handle =
            driver_.create_texture(texture.width, texture.height, fmt, 1, upload_ptr, upload_bytes, sampler);
        if (!handle)
            return;
        if (entry) {
            entry->handle = handle;
            entry->width = texture.width;
            entry->height = texture.height;
            entry->format = fmt;
        } else if (!textures_.push_back({texture.id, handle, texture.width, texture.height, fmt})) {
            driver_.destroy_texture(handle);
        }
    } else {
        driver_.update_texture(entry->handle, x, y, w, h, entry->format, upload_ptr);
    }
}

void FixedUiRenderer::texture_destroy(uint64_t id) {
    for (size_t i = 0; i < textures_.size(); ++i) {
        if (textures_[i].id == id) {
            if (textures_[i].handle)
                driver_.destroy_texture(textures_[i].handle);
            textures_[i] = textures_.back();
            textures_.pop_back();
            return;
        }
    }
}

uint32_t FixedUiRenderer::eval_gradient(const ui::UiGradient& g, float u, float v, uint32_t base_color) {
    if (g.stop_count == 0)
        return base_color;
    float t = 0.0f;
    const float dx = u - g.p[0];
    const float dy = v - g.p[1];
    switch (g.kind) {
    case ui::UiGradientKind::linear:
    case ui::UiGradientKind::repeating_linear: {
        const float len2 = g.v[0] * g.v[0] + g.v[1] * g.v[1];
        t = len2 > 1e-8f ? (dx * g.v[0] + dy * g.v[1]) / len2 : 0.0f;
        break;
    }
    case ui::UiGradientKind::radial:
    case ui::UiGradientKind::repeating_radial: {
        const float sx = dx * g.v[0];
        const float sy = dy * g.v[1];
        t = std::sqrt(sx * sx + sy * sy);
        break;
    }
    case ui::UiGradientKind::conic:
    case ui::UiGradientKind::repeating_conic: {
        const float a = std::atan2(dy, dx) - std::atan2(g.v[1], g.v[0]);
        const float two_pi = 6.283185307179586f;
        t = std::fmod(a / two_pi + 1.0f, 1.0f);
        break;
    }
    }
    const bool repeating = g.kind == ui::UiGradientKind::repeating_linear ||
                           g.kind == ui::UiGradientKind::repeating_radial ||
                           g.kind == ui::UiGradientKind::repeating_conic;
    const uint32_t n = std::min(g.stop_count, ui::max_gradient_stops);
    if (repeating && n >= 2) {
        const float span = g.positions[n - 1] - g.positions[0];
        if (span > 1e-6f) {
            t = g.positions[0] + std::fmod(t - g.positions[0], span);
            if (t < g.positions[0])
                t += span;
        }
    }
    float rgba[4];
    if (t <= g.positions[0] || n == 1) {
        std::memcpy(rgba, g.colors[0], sizeof rgba);
    } else if (t >= g.positions[n - 1]) {
        std::memcpy(rgba, g.colors[n - 1], sizeof rgba);
    } else {
        uint32_t hi = 1;
        while (hi < n - 1 && g.positions[hi] < t)
            ++hi;
        const uint32_t lo = hi - 1;
        const float denom = g.positions[hi] - g.positions[lo];
        const float f = denom > 1e-6f ? std::clamp((t - g.positions[lo]) / denom, 0.0f, 1.0f) : 0.0f;
        for (int c = 0; c < 4; ++c)
            rgba[c] = g.colors[lo][c] + (g.colors[hi][c] - g.colors[lo][c]) * f;
    }
    const float ba = static_cast<float>((base_color >> 24) & 0xFFu) / 255.0f;
    return pack_rgba_f(rgba[0] * ba, rgba[1] * ba, rgba[2] * ba, rgba[3] * ba);
}

void FixedUiRenderer::draw(const ui::UiDrawData& data) {
    if (data.same && has_stream_ && data.command_count && !data.bake_count)
        return;

    has_stream_ = false;
    commands_.clear();
    vertices_.clear();
    indices_.clear();
    transforms_.clear();
    gradients_.clear();

    if (!data.command_count || !(data.display_size[0] > 0.0f) || !(data.display_size[1] > 0.0f))
        return;

    if (!commands_.assign(data.commands, data.command_count) ||
        !transforms_.assign(data.transforms, data.transform_count) ||
        !gradients_.assign(data.gradients, data.gradient_count) || !indices_.assign(data.indices, data.index_count) ||
        !vertices_.resize(data.vertex_count)) {
        commands_.clear();
        return;
    }

    for (uint32_t i = 0; i < data.vertex_count; ++i) {
        const ui::UiVertex& v = data.vertices[i];
        gpu::FixedVertex fv{};
        fv.x = v.x;
        fv.y = v.y;
        fv.z = 0.0f;
        fv.u = v.u;
        fv.v = v.v;
        fv.color = v.color;
        vertices_[i] = fv;
    }

    // Bake gradient colors into vertices on CPU so fixed-function hardware renders gradients without shaders.
    for (const ui::UiCommand& c : commands_) {
        if (c.op != ui::UiOp::draw || !c.gradient || c.gradient > gradients_.size())
            continue;
        const ui::UiGradient& g = gradients_[c.gradient - 1];
        const uint32_t end =
            std::min<uint32_t>(c.vertex_offset + c.vertex_count, static_cast<uint32_t>(vertices_.size()));
        for (uint32_t vi = c.vertex_offset; vi < end; ++vi) {
            gpu::FixedVertex& fv = vertices_[vi];
            fv.color = eval_gradient(g, fv.u, fv.v, fv.color);
            fv.u = 0.5f;
            fv.v = 0.5f;
        }
    }

    display_pos_[0] = data.display_pos[0];
    display_pos_[1] = data.display_pos[1];
    display_size_[0] = data.display_size[0];
    display_size_[1] = data.display_size[1];
    has_stream_ = true;
}

void FixedUiRenderer::draw_over(uint32_t target_width, uint32_t target_height) {
    if (!has_stream_ || commands_.empty() || !target_width || !target_height)
        return;
    if (!white_tex_ && !init())
        return;

    driver_.set_viewport(0, 0, static_cast<int32_t>(target_width), static_cast<int32_t>(target_height));

    float proj[16];
    ortho_2d(display_pos_[0], display_pos_[0] + display_size_[0], display_pos_[1], display_pos_[1] + display_size_[1],
             proj);
    driver_.set_projection(proj);

    float ident[16];
    identity_4x4(ident);
    driver_.set_modelview(ident);

    gpu::FixedFogState no_fog{};
    driver_.set_fog(no_fog);
    gpu::FixedLightingState no_light{};
    driver_.set_lighting(no_light);

    gpu::FixedRasterState rs{};
    rs.cull = gpu::CullMode::none;
    rs.depth_test = false;
    rs.depth_write = false;
    rs.blend = true;
    rs.src_color = gpu::BlendFactor::one;
    rs.dst_color = gpu::BlendFactor::one_minus_src_alpha;
    rs.src_alpha = gpu::BlendFactor::one;
    rs.dst_alpha = gpu::BlendFactor::one_minus_src_alpha;
    rs.alpha_test = false;
    rs.multisample = false;
    driver_.set_raster_state(rs);

    if (driver_.caps().max_texture_units > 1)
        driver_.bind_texture(1, 0, nullptr, gpu::FixedTexEnv::modulate);

    gpu::FixedSamplerState ui_sampler{};
    ui_sampler.wrap_u = gpu::AddressMode::clamp_to_edge;
    ui_sampler.wrap_v = gpu::AddressMode::clamp_to_edge;
    ui_sampler.min_filter = gpu::Filter::linear;
    ui_sampler.mag_filter = gpu::Filter::linear;

    const float scale_x = static_cast<float>(target_width) / display_size_[0];
    const float scale_y = static_cast<float>(target_height) / display_size_[1];
    uint32_t active_transform = 0;

    for (const ui::UiCommand& c : commands_) {
        // Without FBOs/stencil, offscreen layer ops and clip masks degrade cleanly by passing base draws through.
        if (c.op != ui::UiOp::draw || !c.index_count)
            continue;
        if (c.first_index + c.index_count > indices_.size() || c.vertex_offset >= vertices_.size())
            continue;

        // Scissor rectangle (top-left UI units -> bottom-left OpenGL pixel coordinates).
        const float x0 = std::clamp(c.clip[0] * scale_x, 0.0f, static_cast<float>(target_width));
        const float y0 = std::clamp(c.clip[1] * scale_y, 0.0f, static_cast<float>(target_height));
        const float x1 = std::clamp(c.clip[2] * scale_x, 0.0f, static_cast<float>(target_width));
        const float y1 = std::clamp(c.clip[3] * scale_y, 0.0f, static_cast<float>(target_height));
        if (!(x1 > x0) || !(y1 > y0))
            continue;
        const int32_t sx = static_cast<int32_t>(std::floor(x0));
        const int32_t sw = static_cast<int32_t>(std::ceil(x1)) - sx;
        const int32_t sy_top = static_cast<int32_t>(std::floor(y0));
        const int32_t sh = static_cast<int32_t>(std::ceil(y1)) - sy_top;
        const int32_t sy_gl = static_cast<int32_t>(target_height) - (sy_top + sh);
        if (driver_.caps().has_scissor)
            driver_.set_scissor(true, sx, std::max<int32_t>(0, sy_gl), sw, sh);

        if (c.transform != active_transform) {
            if (c.transform && c.transform <= transforms_.size())
                driver_.set_modelview(transforms_[c.transform - 1].m);
            else
                driver_.set_modelview(ident);
            active_transform = c.transform;
        }

        uint32_t tex_handle = white_tex_;
        if (!c.gradient && c.texture) {
            const TextureEntry* te = find(c.texture);
            if (!te || !te->handle)
                continue;
            tex_handle = te->handle;
        }
        driver_.bind_texture(0, tex_handle, &ui_sampler, gpu::FixedTexEnv::modulate);

        const uint32_t vert_avail = static_cast<uint32_t>(vertices_.size()) - c.vertex_offset;
        driver_.draw_indexed_u16(gpu::Primitive::triangle_list, vertices_.data() + c.vertex_offset, nullptr, vert_avail,
                                 indices_.data() + c.first_index, c.index_count);
        ++draw_calls_;
    }

    if (driver_.caps().has_scissor)
        driver_.set_scissor(false, 0, 0, 0, 0);
}

} // namespace sonar::render
