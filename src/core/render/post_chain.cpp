#include "render/post_chain.hpp"

#include "runtime/swapchain_target.hpp"

#include <gpu/device.hpp>

#include <sonar/base/log.h>
#include <sonar/shaders/builtin_shaders.hpp>

#include <algorithm>
#include <cmath>

namespace sonar::render {
namespace {

// upscale.frag's filters.
enum Filter : uint32_t { filter_point, filter_bilinear, filter_sharp_bilinear, filter_area, filter_bicubic };

// upscale.frag's Upscale.
struct UpscaleUniforms {
    uint32_t mode;
    uint32_t pad[3];
    float source[2];
    float output[2];
    float prescale[2];
    float pad2[2];
};
static_assert(sizeof(UpscaleUniforms) == 48);

// fsr_easu.frag's Easu.
struct EasuUniforms {
    float scale[2];
    float offset[2];
    float source[2];
    float output[2];
};
static_assert(sizeof(EasuUniforms) == 32);

// fsr_rcas.frag's Rcas.
struct RcasUniforms {
    float sharpness;
    float pad[3];
    float source[2];
    float pad2[2];
};
static_assert(sizeof(RcasUniforms) == 32);

constexpr const char* pipeline_names[] = {"post upscale", "post fsr1", "post rcas"};
constexpr gpu::Format intermediate_format = gpu::Format::rgba8_unorm;

Filter filter(sl_upscale upscale) {
    switch (upscale) {
    case SL_UPSCALE_POINT: return filter_point;
    case SL_UPSCALE_SHARP_BILINEAR: return filter_sharp_bilinear;
    case SL_UPSCALE_AREA: return filter_area;
    case SL_UPSCALE_BICUBIC: return filter_bicubic;
    default: return filter_bilinear;
    }
}

} // namespace

PostChain::~PostChain() {
    release_intermediates();
    for (auto& stage : pipelines_)
        for (gpu::GraphicsPipeline* p : stage)
            device_.release(p);
    device_.release(sampler_);
    for (gpu::Shader* s : fragment_shaders_)
        device_.release(s);
    device_.release(vertex_shader_);
}

bool PostChain::init() {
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
    sampler.debug_name = "post";
    sampler_ = device_.create_sampler(sampler);
    ready_ = made && sampler_;
    if (!ready_)
        SL_ERROR("render", "the GPU sink's post chain cannot create its shaders or sampler: windows show the target "
                           "bilinear");
    return ready_;
}

void PostChain::set(const sl_post_desc& post) {
    post_ = post;
    if (post_.sharpen == SL_SHARPEN_NONE)
        release_intermediates();
}

void PostChain::fail(const char* message) {
    if (!failed_logged_)
        SL_WARN("render", "%s", message);
    failed_logged_ = true;
}

gpu::GraphicsPipeline* PostChain::pipeline(Stage stage, gpu::Format format) {
    const auto f = static_cast<uint32_t>(format);
    if (format == gpu::Format::invalid || f >= format_count || pipeline_failed_[stage][f])
        return nullptr;
    if (pipelines_[stage][f])
        return pipelines_[stage][f];
    gpu::GraphicsPipelineDesc d{};
    d.vertex = vertex_shader_;
    d.fragment = fragment_shaders_[stage];
    d.rasterizer.cull = gpu::CullMode::none;
    d.color_targets[0].format = format;
    d.color_target_count = 1;
    d.debug_name = pipeline_names[stage];
    pipelines_[stage][f] = device_.create_pipeline(d);
    if (!pipelines_[stage][f]) {
        pipeline_failed_[stage][f] = true;
        fail("the GPU sink's post chain cannot create a pipeline for a window's format: it shows the target bilinear");
    }
    return pipelines_[stage][f];
}

gpu::Texture* PostChain::intermediate(uint32_t width, uint32_t height) {
    Intermediate* oldest = &intermediates_[0];
    for (Intermediate& i : intermediates_) {
        if (i.texture && i.width == width && i.height == height) {
            i.used = draws_;
            return i.texture;
        }
        if (!i.texture || (oldest->texture && i.used < oldest->used))
            oldest = &i;
    }
    // The device defers the release until the GPU is done with it.
    device_.release(oldest->texture);
    gpu::TextureDesc desc{};
    desc.type = gpu::TextureType::tex2d;
    desc.format = intermediate_format;
    desc.usage = gpu::texture_color_target | gpu::texture_sampler;
    desc.width = width;
    desc.height = height;
    desc.debug_name = "post upscale";
    *oldest = {device_.create_texture(desc), width, height, draws_};
    if (!oldest->texture) {
        *oldest = {};
        fail("the GPU sink's post chain cannot make a texture to sharpen in: it shows the target bilinear");
    }
    return oldest->texture;
}

void PostChain::release_intermediates() {
    for (Intermediate& i : intermediates_) {
        device_.release(i.texture);
        i = {};
    }
}

bool PostChain::draw(gpu::CommandBuffer* cmd, gpu::Texture* image, gpu::Texture* target, uint32_t width,
                     uint32_t height) {
    const bool sharpen = post_.sharpen == SL_SHARPEN_RCAS;
    if (!ready_ || (post_.upscale == SL_UPSCALE_BILINEAR && !sharpen))
        return false;
    const gpu::TextureDesc& source = device_.texture_desc(image);
    const Letterbox box = letterbox(source.width, source.height, width, height);
    if (!box.width || !box.height)
        return false;
    ++draws_;
    // EASU only upscales.
    sl_upscale upscale = post_.upscale;
    if (upscale == SL_UPSCALE_FSR1 && (box.width < source.width || box.height < source.height))
        upscale = SL_UPSCALE_AREA;
    const Stage stage = upscale == SL_UPSCALE_FSR1 ? stage_easu : stage_upscale;
    const gpu::Format target_format = device_.texture_desc(target).format;

    // Everything is made before anything is recorded, so a failure leaves the window to the swapchain.
    gpu::GraphicsPipeline* first = pipeline(stage, sharpen ? intermediate_format : target_format);
    gpu::GraphicsPipeline* rcas = sharpen ? pipeline(stage_rcas, target_format) : nullptr;
    gpu::Texture* upscaled = sharpen ? intermediate(box.width, box.height) : nullptr;
    if (!first || (sharpen && (!rcas || !upscaled)))
        return false;

    const auto sw = static_cast<float>(source.width), sh = static_cast<float>(source.height);
    const auto bw = static_cast<float>(box.width), bh = static_cast<float>(box.height);
    // The first pass draws the letterbox, into the window or, to sharpen, at the origin of the texture.
    gpu::RenderPassDesc desc{};
    desc.color[0].texture = sharpen ? upscaled : target;
    desc.color[0].load = gpu::LoadOp::clear; // the bars
    desc.color[0].store = gpu::StoreOp::store;
    desc.color[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
    desc.color[0].cycle = sharpen;
    desc.color_count = 1;
    gpu::RenderPass* pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the GPU sink's post chain cannot begin drawing into a window: it shows the target bilinear");
        return false;
    }
    const auto x = static_cast<float>(sharpen ? 0 : box.x), y = static_cast<float>(sharpen ? 0 : box.y);
    device_.bind_pipeline(pass, first);
    device_.set_viewport(pass, {x, y, bw, bh, 0.0f, 1.0f});
    device_.set_scissor(pass, {static_cast<int32_t>(x), static_cast<int32_t>(y), static_cast<int32_t>(box.width),
                               static_cast<int32_t>(box.height)});
    const gpu::TextureSamplerBinding binding{image, sampler_};
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, &binding, 1);
    if (stage == stage_easu) {
        // ffxFsrPopulateEasuConstants's con0, for the whole source.
        EasuUniforms u{};
        u.scale[0] = sw / bw;
        u.scale[1] = sh / bh;
        u.offset[0] = 0.5f * u.scale[0] - 0.5f;
        u.offset[1] = 0.5f * u.scale[1] - 0.5f;
        u.source[0] = sw;
        u.source[1] = sh;
        u.output[0] = bw;
        u.output[1] = bh;
        device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &u, sizeof u);
    } else {
        UpscaleUniforms u{};
        u.mode = filter(upscale);
        u.source[0] = sw;
        u.source[1] = sh;
        u.output[0] = bw;
        u.output[1] = bh;
        u.prescale[0] = static_cast<float>(std::max(1u, box.width / source.width));
        u.prescale[1] = static_cast<float>(std::max(1u, box.height / source.height));
        device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &u, sizeof u);
    }
    device_.draw(pass, 3, 1, 0, 0);
    device_.end_render_pass(pass);
    if (!sharpen)
        return true;

    desc.color[0].texture = target;
    desc.color[0].cycle = false;
    pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the GPU sink's post chain cannot begin drawing into a window: it shows the target bilinear");
        return false;
    }
    device_.bind_pipeline(pass, rcas);
    device_.set_viewport(pass, {static_cast<float>(box.x), static_cast<float>(box.y), bw, bh, 0.0f, 1.0f});
    device_.set_scissor(pass, {static_cast<int32_t>(box.x), static_cast<int32_t>(box.y),
                               static_cast<int32_t>(box.width), static_cast<int32_t>(box.height)});
    const gpu::TextureSamplerBinding sharpened{upscaled, sampler_};
    device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, &sharpened, 1);
    RcasUniforms u{};
    u.sharpness = post_.sharpness > 0.0f ? post_.sharpness : std::exp2(-0.2f); // FSR 1's default, 0.2 stops
    u.source[0] = bw;
    u.source[1] = bh;
    device_.push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &u, sizeof u);
    device_.draw(pass, 3, 1, 0, 0);
    device_.end_render_pass(pass);
    return true;
}

} // namespace sonar::render
