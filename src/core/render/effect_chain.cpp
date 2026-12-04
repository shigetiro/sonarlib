// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/effect_chain.hpp"

#include <gpu/device.hpp>

#include <sonar/dev/render.h>
#include <sonar/log.h>
#include <sonar/shaders/builtin_shaders.hpp>

#include <algorithm>
#include <cmath>
#include <iterator>

namespace sonar::render {
namespace {

// effects_bright.frag's and effects_tent.frag's Pass: a destination pixel p reads the source at origin + p · ratio,
// its taps kept between low and high, in source pixels.
struct PassUniforms {
    float origin[2];
    float ratio[2];
    float low[2];
    float high[2];
    float texel[2]; // 1 / the source texture's size
    float threshold;
    float knee;
};
static_assert(sizeof(PassUniforms) == 48);

// effects_kept_w.frag's KeptW: a texel p reads the depth at origin + p · ratio, kept between low and high, and its w
// is numerator / (ndc · p32 − p22), ndc = (depth − min_depth) · depth_scale.
struct KeptWUniforms {
    float origin[2];
    float ratio[2];
    int32_t low[2];
    int32_t high[2];
    float numerator, p32, p22, min_depth;
    float depth_scale;
    float pad[3];
};
static_assert(sizeof(KeptWUniforms) == 64);

// effects_composite.frag's Composite.
struct CompositeUniforms {
    float origin[2];
    float ratio[2];
    float high[2];
    float texel[2];
    float strength; // the bloom's, over its levels
    float pad[3];
};
static_assert(sizeof(CompositeUniforms) == 48);

constexpr gpu::Format bloom_format = gpu::Format::rgba16_float;
constexpr gpu::Format w_format = gpu::Format::r32_float;
constexpr uint32_t most_level = 1280; // the first level's longer side, at most

gpu::Texture* create_target(gpu::Device& device, gpu::Format format, uint32_t width, uint32_t height,
                            const char* name) {
    gpu::TextureDesc desc{};
    desc.type = gpu::TextureType::tex2d;
    desc.format = format;
    desc.usage = gpu::texture_color_target | gpu::texture_sampler;
    desc.width = width;
    desc.height = height;
    desc.debug_name = name;
    return device.create_texture(desc);
}

// The first level's size for a target of width x height: half of it, at most most_level on either side, which
// holds the first level of any region in it.
uint32_t level_side(uint32_t side) { return std::clamp((side + 1) / 2, 1u, most_level); }
uint32_t next_side(uint32_t side) { return std::max(1u, (side + 1) / 2); }

} // namespace

EffectChain::~EffectChain() {
    release_textures();
    release_history();
    for (gpu::GraphicsPipeline* p : {bright_, tent_, tent_add_, kept_w_, composite_, march_, rays_, surround_pipeline_})
        device_.release(p);
    device_.release(march_shader_);
    device_.release(rays_shader_);
    device_.release(surround_shader_);
    device_.release(repeat_);
    device_.release(none_);
    device_.release(linear_);
    device_.release(point_);
    for (gpu::Shader* s : fragment_shaders_)
        device_.release(s);
    device_.release(vertex_shader_);
}

bool EffectChain::init() {
    const sl_shader_blob_set* vs = sl_shader_blob_library_find(&builtin_shaders, "fullscreen.vert");
    vertex_shader_ = vs ? gpu::create_shader(device_, *vs) : nullptr;
    bool made = vertex_shader_ != nullptr;
    for (uint32_t i = 0; i < stage_count; ++i) {
        const sl_shader_blob_set* fs = sl_shader_blob_library_find(&builtin_shaders, fragment_names[i]);
        fragment_shaders_[i] = fs ? gpu::create_shader(device_, *fs) : nullptr;
        made = made && fragment_shaders_[i];
    }
    gpu::SamplerDesc sampler{};
    sampler.min_filter = sampler.mag_filter = gpu::Filter::linear;
    sampler.address_u = sampler.address_v = sampler.address_w = gpu::AddressMode::clamp_to_edge;
    sampler.debug_name = "effects linear";
    linear_ = device_.create_sampler(sampler);
    sampler.min_filter = sampler.mag_filter = gpu::Filter::nearest;
    sampler.debug_name = "effects point";
    point_ = device_.create_sampler(sampler);
    ready_ = made && linear_ && point_;
    if (!ready_)
        SL_ERROR("render", "the GPU sink's effects cannot create their shaders or samplers: bloom and screen-space "
                           "reflections are not drawn");
    return ready_;
}

void EffectChain::fail(const char* message, bool& logged) {
    if (!logged)
        SL_WARN("render", "%s", message);
    logged = true;
}

gpu::GraphicsPipeline* EffectChain::pipeline(Stage stage, gpu::Format format, bool add) {
    static constexpr const char* names[] = {"effects bright", "effects tent", "effects kept w", "effects composite"};
    static_assert(std::size(names) == stage_count);
    gpu::GraphicsPipelineDesc d{};
    d.vertex = vertex_shader_;
    d.fragment = fragment_shaders_[stage];
    d.rasterizer.cull = gpu::CullMode::none;
    d.color_targets[0].format = format;
    if (add) {
        gpu::ColorTarget& t = d.color_targets[0];
        t.blend = true;
        t.src_color = t.dst_color = t.src_alpha = t.dst_alpha = gpu::BlendFactor::one;
        t.color_op = t.alpha_op = gpu::BlendOp::add;
    }
    d.color_target_count = 1;
    d.debug_name = add ? "effects tent added" : names[stage];
    return device_.create_pipeline(d);
}

void EffectChain::release_textures() {
    for (gpu::Texture*& t : bloom_) {
        device_.release(t);
        t = nullptr;
    }
    bloom_width_ = bloom_height_ = 0;
    bloom_failed_ = false;
}

void EffectChain::release_history() {
    device_.release(history_.color);
    device_.release(history_.w);
    history_ = {};
    history_width_ = history_height_ = 0;
    history_failed_ = false;
    for (gpu::Texture*& t : surround_) {
        device_.release(t);
        t = nullptr;
    }
    surround_at_ = 0;
}

bool EffectChain::surround(gpu::CommandBuffer* cmd, const SurroundUniforms& uniforms) {
    if (!ready_ || !history_.color || !history_.w || surround_failed_)
        return false;
    if (!surround_pipeline_) {
        const sl_shader_blob_set* fs = sl_shader_blob_library_find(&builtin_shaders, "effects_surround.frag");
        surround_shader_ = fs ? gpu::create_shader(device_, *fs) : nullptr;
        gpu::GraphicsPipelineDesc d{};
        d.vertex = vertex_shader_;
        d.fragment = surround_shader_;
        d.rasterizer.cull = gpu::CullMode::none;
        d.color_targets[0].format = bloom_format;
        d.color_target_count = 1;
        d.debug_name = "effects surround";
        surround_pipeline_ = surround_shader_ ? device_.create_pipeline(d) : nullptr;
        surround_failed_ = surround_pipeline_ == nullptr;
    }
    const uint32_t width = 3 * surround_side, height = 2 * surround_side;
    const uint32_t into = surround_[surround_at_] ? 1 - surround_at_ : surround_at_;
    if (surround_pipeline_ && !surround_[into])
        surround_[into] = create_target(device_, bloom_format, width, height, "effects surroundings");
    if (!surround_pipeline_ || !surround_[into]) {
        fail("the GPU sink's effects cannot make the surroundings' textures, shader or pipeline: reflections read none",
             logged_);
        return false;
    }
    // The ones before, or the kept color in their place where there are none, which the block then leaves unread.
    gpu::Texture* const before = into != surround_at_ ? surround_[surround_at_] : history_.color;
    const gpu::TextureSamplerBinding in[] = {{history_.color, linear_}, {history_.w, point_}, {before, linear_}};
    const gpu::Rect rect{0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    if (!record(cmd, {surround_[into], rect, false, surround_pipeline_, in, 3, &uniforms, sizeof uniforms}))
        return false;
    surround_at_ = into;
    return true;
}

bool EffectChain::history_textures(uint32_t width, uint32_t height) {
    if (history_width_ == width && history_height_ == height)
        return !history_failed_;
    release_history();
    history_width_ = width;
    history_height_ = height;
    const uint32_t w = level_side(width), h = level_side(height);
    bool made = kept_w_ || (kept_w_ = pipeline(stage_kept_w, w_format, false));
    made = made && (history_.color = create_target(device_, bloom_format, w, h, "effects kept color")) != nullptr;
    made = made && (history_.w = create_target(device_, w_format, w, h, "effects kept w")) != nullptr;
    if (made)
        return true;
    device_.release(history_.color);
    device_.release(history_.w);
    history_ = {};
    history_failed_ = true; // at this size
    fail("the GPU sink's effects cannot make the kept scene's textures or pipeline: screen-space reflections are not "
         "drawn",
         logged_);
    return false;
}

bool EffectChain::march(gpu::CommandBuffer* cmd, gpu::Texture* into, gpu::Texture* depth, gpu::Format depth_format,
                        gpu::Texture* eye, gpu::Texture* face, uint32_t width, uint32_t height,
                        const MarchUniforms& uniforms) {
    if (!ready_ || !history_.color || !history_.w || !into || !depth || !eye || !face || width == 0 || height == 0)
        return false;
    if (march_depth_ != depth_format) {
        device_.release(march_);
        march_ = nullptr;
        march_depth_ = depth_format;
        march_failed_ = false;
    }
    if (!march_ && !march_failed_) {
        if (!march_shader_) {
            const sl_shader_blob_set* fs = sl_shader_blob_library_find(&builtin_shaders, "effects_reflect.frag");
            march_shader_ = fs ? gpu::create_shader(device_, *fs) : nullptr;
        }
        // Only where the surface pass drew: its depth, tested GREATER at a depth of 1, unwritten.
        gpu::GraphicsPipelineDesc d{};
        d.vertex = vertex_shader_;
        d.fragment = march_shader_;
        d.rasterizer.cull = gpu::CullMode::none;
        d.depth_stencil.depth_test = true;
        d.depth_stencil.depth_compare = gpu::CompareOp::greater;
        d.color_targets[0].format = bloom_format;
        d.color_target_count = 1;
        d.depth_format = depth_format;
        d.debug_name = "effects reflect";
        march_ = march_shader_ ? device_.create_pipeline(d) : nullptr;
        march_failed_ = march_ == nullptr;
    }
    if (!march_) {
        fail(
            "the GPU sink's effects cannot make the march's shader or pipeline: screen-space reflections are not drawn",
            logged_);
        return false;
    }
    gpu::RenderPassDesc desc{};
    desc.color[0].texture = into;
    desc.color[0].load = gpu::LoadOp::clear;
    desc.color[0].store = gpu::StoreOp::store;
    desc.color[0].clear = {0.0f, 0.0f, 0.0f, 0.0f};
    desc.color_count = 1;
    desc.depth = {depth,
                  gpu::LoadOp::load,
                  gpu::StoreOp::dont_care,
                  gpu::LoadOp::dont_care,
                  gpu::StoreOp::dont_care,
                  1.0f,
                  0,
                  false,
                  0};
    gpu::RenderPass* pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the GPU sink's effects cannot begin a pass: they are not drawn", logged_);
        return false;
    }
    const gpu::Rect rect{0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    device_.bind_pipeline(pass, march_);
    device_.set_viewport(pass, {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 1.0f, 1.0f});
    device_.set_scissor(pass, rect);
    // The surroundings, or the kept color in their place where there are none, which the block then leaves unread.
    gpu::Texture* const around = surroundings() ? surroundings() : history_.color;
    const gpu::TextureSamplerBinding textures[5] = {
        {eye, point_}, {face, point_}, {history_.color, linear_}, {history_.w, point_}, {around, linear_}};
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, textures, 5);
    device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &uniforms, sizeof uniforms);
    device_.draw(pass, 3, 1, 0, 0);
    device_.end_render_pass(pass);
    return true;
}

bool EffectChain::march_rays(gpu::CommandBuffer* cmd, const sl_shader_blob_set* ray_shader, gpu::Texture* into,
                             gpu::Texture* depth, gpu::Format depth_format, gpu::Texture* eye, gpu::Texture* face,
                             uint32_t width, uint32_t height, const ReflectRays& rays,
                             const RayReflectUniforms& uniforms) {
    if (!ready_ || !history_.color || !into || !depth || !eye || !face || !rays.scene || !rays.records ||
        !rays.copies || width == 0 || height == 0)
        return false;
    if (rays_depth_ != depth_format) {
        device_.release(rays_);
        rays_ = nullptr;
        rays_depth_ = depth_format;
        rays_failed_ = false;
    }
    if (!rays_ && !rays_failed_) {
        if (!rays_shader_ && ray_shader)
            rays_shader_ = gpu::create_shader(device_, *ray_shader);
        if (!repeat_) {
            gpu::SamplerDesc sampler{};
            sampler.min_filter = sampler.mag_filter = gpu::Filter::linear;
            sampler.mipmap_mode = gpu::MipmapMode::linear;
            sampler.address_u = sampler.address_v = sampler.address_w = gpu::AddressMode::repeat;
            sampler.debug_name = "effects repeat";
            repeat_ = device_.create_sampler(sampler);
        }
        if (!none_)
            none_ = device_.create_buffer({gpu::buffer_graphics_storage, 16, "effects none"});
        // As the march's: only where the surface pass drew.
        gpu::GraphicsPipelineDesc d{};
        d.vertex = vertex_shader_;
        d.fragment = rays_shader_;
        d.rasterizer.cull = gpu::CullMode::none;
        d.depth_stencil.depth_test = true;
        d.depth_stencil.depth_compare = gpu::CompareOp::greater;
        d.color_targets[0].format = bloom_format;
        d.color_target_count = 1;
        d.depth_format = depth_format;
        d.debug_name = "effects reflect rays";
        rays_ = rays_shader_ && repeat_ && none_ ? device_.create_pipeline(d) : nullptr;
        rays_failed_ = rays_ == nullptr;
    }
    if (!rays_) {
        fail("the GPU sink's effects cannot make the rays' shader or pipeline: reflections by rays are drawn from the "
             "screen",
             logged_);
        return false;
    }
    gpu::RenderPassDesc desc{};
    desc.color[0].texture = into;
    desc.color[0].load = gpu::LoadOp::clear;
    desc.color[0].store = gpu::StoreOp::store;
    desc.color[0].clear = {0.0f, 0.0f, 0.0f, 0.0f};
    desc.color_count = 1;
    desc.depth = {depth,
                  gpu::LoadOp::load,
                  gpu::StoreOp::dont_care,
                  gpu::LoadOp::dont_care,
                  gpu::StoreOp::dont_care,
                  1.0f,
                  0,
                  false,
                  0};
    gpu::RenderPass* pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the GPU sink's effects cannot begin a pass: they are not drawn", logged_);
        return false;
    }
    const gpu::Rect rect{0, 0, static_cast<int32_t>(width), static_cast<int32_t>(height)};
    device_.bind_pipeline(pass, rays_);
    device_.set_viewport(pass, {0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 1.0f, 1.0f});
    device_.set_scissor(pass, rect);
    gpu::Texture* const around = surroundings() ? surroundings() : history_.color;
    const gpu::TextureSamplerBinding textures[5] = {
        {eye, point_}, {face, point_}, {history_.color, linear_}, {rays.copies, repeat_}, {around, linear_}};
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, textures, 5);
    gpu::Buffer* const buffers[3] = {rays.records, rays.attributes ? rays.attributes : none_,
                                     rays.skinned ? rays.skinned : none_};
    device_.bind_storage_buffers(pass, gpu::ShaderStage::fragment, 0, buffers, 3);
    gpu::AccelerationStructure* const scene = rays.scene;
    device_.bind_acceleration_structures(pass, 0, &scene, 1);
    device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &uniforms, sizeof uniforms);
    device_.draw(pass, 3, 1, 0, 0);
    device_.end_render_pass(pass);
    return true;
}

bool EffectChain::bloom_textures(uint32_t width, uint32_t height) {
    if (bloom_width_ == width && bloom_height_ == height)
        return !bloom_failed_;
    release_textures();
    bloom_width_ = width;
    bloom_height_ = height;
    bool made = (bright_ || (bright_ = pipeline(stage_bright, bloom_format, false))) &&
                (tent_ || (tent_ = pipeline(stage_tent, bloom_format, false))) &&
                (tent_add_ || (tent_add_ = pipeline(stage_tent, bloom_format, true)));
    uint32_t w = level_side(width), h = level_side(height);
    for (uint32_t k = 0; made && k < levels; ++k) {
        bloom_[k] = create_target(device_, bloom_format, w, h, "effects bloom");
        made = bloom_[k] != nullptr;
        w = next_side(w);
        h = next_side(h);
    }
    if (made)
        return true;
    for (gpu::Texture*& t : bloom_) {
        device_.release(t);
        t = nullptr;
    }
    bloom_failed_ = true; // at this size
    fail("the GPU sink's effects cannot make bloom's textures or pipelines: bloom is not drawn", logged_);
    return false;
}

bool EffectChain::record(gpu::CommandBuffer* cmd, const Pass& p) {
    gpu::RenderPassDesc desc{};
    desc.color[0].texture = p.into;
    // Only the part drawn is read again, so what the rest holds does not matter; an added pass keeps what it holds.
    desc.color[0].load = p.add ? gpu::LoadOp::load : gpu::LoadOp::dont_care;
    desc.color[0].store = gpu::StoreOp::store;
    desc.color[0].cycle = !p.add;
    desc.color_count = 1;
    gpu::RenderPass* pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the GPU sink's effects cannot begin a pass: they are not drawn", logged_);
        return false;
    }
    device_.bind_pipeline(pass, p.pipeline);
    device_.set_viewport(pass, {static_cast<float>(p.rect.x), static_cast<float>(p.rect.y),
                                static_cast<float>(p.rect.width), static_cast<float>(p.rect.height), 0.0f, 1.0f});
    device_.set_scissor(pass, p.rect);
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, p.textures, p.texture_count);
    device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, p.uniforms, static_cast<uint32_t>(p.uniform_size));
    device_.draw(pass, 3, 1, 0, 0);
    device_.end_render_pass(pass);
    return true;
}

bool EffectChain::draw(gpu::CommandBuffer* cmd, const Effects& effects, const Target& target, const Scene& scene) {
    drawn_ = {};
    const bool bloom_on = effects.bloom != SL_BLOOM_OFF;
    if (!bloom_on)
        release_textures();
    if (!effects.history)
        release_history();
    const gpu::Rect& region = scene.region;
    if (!ready_ || !effects.on() || !target.color || region.width <= 0 || region.height <= 0)
        return false;
    const DepthToW to = depth_to_w(scene.projection, scene.viewport.min_depth, scene.viewport.max_depth);
    const bool bloom = bloom_on && bloom_textures(target.width, target.height);
    if (effects.history && !target.depth)
        fail("the GPU cannot sample the GPU sink's depth, or resolve it as a color when multisampled: screen-space "
             "reflections are not drawn",
             depth_logged_);
    const bool history = effects.history && target.depth && to.valid && scene.viewport.width != 0.0f &&
                         scene.viewport.height != 0.0f && history_textures(target.width, target.height);
    if (!bloom && !history)
        return false;

    // The first level's part: half the region, at most most_level on its longer side.
    const auto rw = static_cast<uint32_t>(region.width), rh = static_cast<uint32_t>(region.height);
    const double scale = std::min(0.5, static_cast<double>(most_level) / std::max(rw, rh));
    const uint32_t lw = std::clamp(static_cast<uint32_t>(std::lround(rw * scale)), 1u, level_side(target.width));
    const uint32_t lh = std::clamp(static_cast<uint32_t>(std::lround(rh * scale)), 1u, level_side(target.height));
    const auto fx = static_cast<float>(region.x), fy = static_cast<float>(region.y);
    const auto top_left = [](uint32_t w, uint32_t h) {
        return gpu::Rect{0, 0, static_cast<int32_t>(w), static_cast<int32_t>(h)};
    };

    if (history) {
        // The color, the region scaled to the first level's part.
        gpu::BlitDesc blit{};
        blit.source = {target.color, 0,  0, static_cast<uint32_t>(region.x), static_cast<uint32_t>(region.y), 0,
                       rw,           rh, 1};
        blit.destination = {history_.color, 0, 0, 0, 0, 0, lw, lh, 1};
        blit.filter = gpu::Filter::linear;
        blit.load = gpu::LoadOp::dont_care;
        blit.cycle = true;
        device_.blit(cmd, blit);
        // The w.
        KeptWUniforms u{};
        u.origin[0] = fx;
        u.origin[1] = fy;
        u.ratio[0] = static_cast<float>(rw) / static_cast<float>(lw);
        u.ratio[1] = static_cast<float>(rh) / static_cast<float>(lh);
        u.low[0] = region.x;
        u.low[1] = region.y;
        u.high[0] = region.x + region.width - 1;
        u.high[1] = region.y + region.height - 1;
        u.numerator = to.numerator;
        u.p32 = to.p32;
        u.p22 = to.p22;
        u.min_depth = to.min_depth;
        u.depth_scale = to.scale;
        const gpu::TextureSamplerBinding w_in[] = {{target.depth, point_}};
        if (!record(cmd, {history_.w, top_left(lw, lh), false, kept_w_, w_in, 1, &u, sizeof u}))
            return false;
        // A clip's x/w and y/w to the kept textures' u and v: the scene's pixel by its viewport, then the region's
        // pixel scaled to the first level's.
        const gpu::Viewport& vp = scene.viewport;
        const double tw = level_side(target.width), th = level_side(target.height);
        const double su = static_cast<double>(lw) / (rw * tw), sv = static_cast<double>(lh) / (rh * th);
        history_.screen[0] = static_cast<float>(0.5 * vp.width * su);
        history_.screen[1] = static_cast<float>((vp.x - fx + 0.5 * vp.width) * su);
        history_.screen[2] = static_cast<float>(-0.5 * vp.height * sv);
        history_.screen[3] = static_cast<float>((vp.y - fy + 0.5 * vp.height) * sv);
        history_.limit[0] = static_cast<float>(0.5 / tw);
        history_.limit[1] = static_cast<float>(0.5 / th);
        history_.limit[2] = static_cast<float>((lw - 0.5) / tw);
        history_.limit[3] = static_cast<float>((lh - 0.5) / th);
        drawn_.history = true;
    }

    if (bloom) {
        const sl_effects_tuning& t = effects.tuning;
        const gpu::TextureDesc& color = device_.texture_desc(target.color);
        PassUniforms u{};
        u.origin[0] = fx;
        u.origin[1] = fy;
        u.ratio[0] = static_cast<float>(rw) / static_cast<float>(lw);
        u.ratio[1] = static_cast<float>(rh) / static_cast<float>(lh);
        u.low[0] = fx + 0.5f;
        u.low[1] = fy + 0.5f;
        u.high[0] = fx + static_cast<float>(rw) - 0.5f;
        u.high[1] = fy + static_cast<float>(rh) - 0.5f;
        u.texel[0] = 1.0f / static_cast<float>(color.width);
        u.texel[1] = 1.0f / static_cast<float>(color.height);
        u.threshold = t.bloom_threshold;
        u.knee = t.bloom_knee;
        const gpu::TextureSamplerBinding bright_in[] = {{target.color, linear_}};
        if (!record(cmd, {bloom_[0], top_left(lw, lh), false, bright_, bright_in, 1, &u, sizeof u}))
            return false;
        // Each level's part, and its texture's size.
        uint32_t w[levels], h[levels], tw[levels], th[levels];
        w[0] = lw;
        h[0] = lh;
        tw[0] = level_side(target.width);
        th[0] = level_side(target.height);
        for (uint32_t k = 1; k < levels; ++k) {
            w[k] = next_side(w[k - 1]);
            h[k] = next_side(h[k - 1]);
            tw[k] = next_side(tw[k - 1]);
            th[k] = next_side(th[k - 1]);
        }
        // Down, each level from the one above it, then up, each level's tent added to the one above it.
        const auto tent = [&](uint32_t from, uint32_t into, bool add) {
            PassUniforms p{};
            p.ratio[0] = static_cast<float>(w[from]) / static_cast<float>(w[into]);
            p.ratio[1] = static_cast<float>(h[from]) / static_cast<float>(h[into]);
            p.low[0] = p.low[1] = 0.5f;
            p.high[0] = static_cast<float>(w[from]) - 0.5f;
            p.high[1] = static_cast<float>(h[from]) - 0.5f;
            p.texel[0] = 1.0f / static_cast<float>(tw[from]);
            p.texel[1] = 1.0f / static_cast<float>(th[from]);
            const gpu::TextureSamplerBinding in[] = {{bloom_[from], linear_}};
            return record(
                cmd, {bloom_[into], top_left(w[into], h[into]), add, add ? tent_add_ : tent_, in, 1, &p, sizeof p});
        };
        for (uint32_t k = 1; k < levels; ++k)
            if (!tent(k - 1, k, false))
                return false;
        for (uint32_t k = levels - 1; k > 0; --k)
            if (!tent(k, k - 1, true))
                return false;
        drawn_.bloom = true;
        const float strength = effects.bloom == SL_BLOOM_STRONG  ? t.bloom_strong
                               : effects.bloom == SL_BLOOM_FAINT ? t.bloom_faint
                                                                 : t.bloom_subtle;
        drawn_.strength = strength / static_cast<float>(levels);
    }

    drawn_.region = region;
    drawn_.level_width = lw;
    drawn_.level_height = lh;
    return true;
}

bool EffectChain::composite(gpu::CommandBuffer* cmd, gpu::RenderPass* pass, const Attachments& a) {
    if (!drawn_.bloom)
        return false; // nothing to composite, the kept scene alone or nothing
    if (!composite_ || !(composite_for_ == a)) {
        if (composite_for_ == a && composite_failed_)
            return false;
        device_.release(composite_);
        gpu::GraphicsPipelineDesc d{};
        d.vertex = vertex_shader_;
        d.fragment = fragment_shaders_[stage_composite];
        d.rasterizer.cull = gpu::CullMode::none;
        // dst + bloom; the target's alpha kept.
        gpu::ColorTarget& c = d.color_targets[0];
        c.format = a.color;
        c.blend = true;
        c.src_color = gpu::BlendFactor::one;
        c.dst_color = gpu::BlendFactor::one;
        c.color_op = gpu::BlendOp::add;
        c.src_alpha = gpu::BlendFactor::zero;
        c.dst_alpha = gpu::BlendFactor::one;
        c.alpha_op = gpu::BlendOp::add;
        d.color_target_count = 1;
        for (const gpu::Format f : {a.motion, a.depth_color})
            if (f != gpu::Format::invalid) {
                d.color_targets[d.color_target_count].format = f;
                d.color_targets[d.color_target_count++].write_mask = gpu::write_none;
            }
        d.depth_format = a.depth;
        d.samples = a.samples;
        d.debug_name = "effects composite";
        composite_ = device_.create_pipeline(d);
        composite_for_ = a;
        composite_failed_ = composite_ == nullptr;
        if (!composite_) {
            fail("the GPU sink's effects cannot make their composite's pipeline: they are not drawn",
                 composite_logged_);
            return false;
        }
    }
    const gpu::Rect& r = drawn_.region;
    CompositeUniforms u{};
    u.origin[0] = static_cast<float>(r.x);
    u.origin[1] = static_cast<float>(r.y);
    u.ratio[0] = static_cast<float>(drawn_.level_width) / static_cast<float>(r.width);
    u.ratio[1] = static_cast<float>(drawn_.level_height) / static_cast<float>(r.height);
    u.high[0] = static_cast<float>(drawn_.level_width) - 0.5f;
    u.high[1] = static_cast<float>(drawn_.level_height) - 0.5f;
    const gpu::TextureDesc& level = device_.texture_desc(bloom_[0]);
    u.texel[0] = 1.0f / static_cast<float>(level.width);
    u.texel[1] = 1.0f / static_cast<float>(level.height);
    u.strength = drawn_.strength;
    const gpu::TextureSamplerBinding in[] = {{bloom_[0], linear_}};
    device_.bind_pipeline(pass, composite_);
    device_.set_viewport(pass, {static_cast<float>(r.x), static_cast<float>(r.y), static_cast<float>(r.width),
                                static_cast<float>(r.height), 0.0f, 1.0f});
    device_.set_scissor(pass, r);
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, in, 1);
    device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &u, sizeof u);
    device_.draw(pass, 3, 1, 0, 0);
    return true;
}

} // namespace sonar::render
