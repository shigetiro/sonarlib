#include "render/ui_renderer.hpp"

#include <gpu/device.hpp>

#include <sonar/base/log.h>
#include <sonar/shaders/builtin_shaders.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

constexpr uint32_t min_buffer_bytes = 64 * 1024;

uint32_t round4(uint32_t n) { return (n + 3) & ~3u; }

// The smallest power of two of at least n and min_buffer_bytes; 0 above 2 GiB.
uint32_t grown(uint32_t n) {
    uint32_t size = min_buffer_bytes;
    while (size < n) {
        if (size >= 0x80000000u)
            return 0;
        size <<= 1;
    }
    return size;
}

} // namespace

UiRenderer::~UiRenderer() {
    for (TextureEntry& t : textures_)
        device_.release(t.texture);
    for (gpu::GraphicsPipeline* p : pipelines_)
        device_.release(p);
    device_.release(vertices_);
    device_.release(indices_);
    device_.release(staging_);
    device_.release(sampler_);
    device_.release(vertex_shader_);
    device_.release(fragment_shader_);
}

bool UiRenderer::init() {
    const sl_shader_blob_set* vs = sl_shader_blob_library_find(&builtin_shaders, "ui.vert");
    const sl_shader_blob_set* fs = sl_shader_blob_library_find(&builtin_shaders, "ui.frag");
    vertex_shader_ = vs ? gpu::create_shader(device_, *vs) : nullptr;
    fragment_shader_ = fs ? gpu::create_shader(device_, *fs) : nullptr;
    gpu::SamplerDesc sampler{};
    sampler.min_filter = sampler.mag_filter = gpu::Filter::linear;
    sampler.address_u = sampler.address_v = sampler.address_w = gpu::AddressMode::clamp_to_edge;
    sampler.debug_name = "overlay";
    sampler_ = device_.create_sampler(sampler);
    if (!vertex_shader_ || !fragment_shader_ || !sampler_) {
        SL_ERROR("render", "the overlay's renderer cannot create its shaders or sampler");
        return false;
    }
    return true;
}

void UiRenderer::fail(const char* message) {
    if (!failed_logged_)
        SL_WARN("render", "%s", message);
    failed_logged_ = true;
}

// ---- Textures ---------------------------------------------------------------------------------------------------

UiRenderer::TextureEntry* UiRenderer::find(uint64_t id) {
    for (TextureEntry& t : textures_)
        if (t.id == id)
            return &t;
    return nullptr;
}

void UiRenderer::texture_update(const ui::UiTexture& texture) {
    if (!texture.id || !texture.rgba8 || !texture.width || !texture.height || !texture.update_w || !texture.update_h ||
        texture.x > texture.width || texture.update_w > texture.width - texture.x || texture.y > texture.height ||
        texture.update_h > texture.height - texture.y) {
        fail("the overlay sent a texture update the renderer cannot use: it is ignored");
        return;
    }
    TextureEntry* entry = find(texture.id);
    if (entry && (entry->width != texture.width || entry->height != texture.height)) {
        device_.release(entry->texture); // resized under its id: made anew, whole
        entry->texture = nullptr;
    }
    const bool fresh = !entry || !entry->texture;
    if (fresh) {
        gpu::TextureDesc desc{};
        desc.type = gpu::TextureType::tex2d;
        desc.format = gpu::Format::rgba8_unorm;
        desc.usage = gpu::texture_sampler;
        desc.width = texture.width;
        desc.height = texture.height;
        desc.debug_name = "overlay texture";
        gpu::Texture* made = device_.create_texture(desc);
        if (!made) {
            fail("the overlay's renderer cannot create a texture: what uses it is not drawn");
            if (entry)
                texture_destroy(texture.id);
            return;
        }
        if (entry) {
            entry->texture = made;
        } else if (!textures_.push_back({texture.id, made, texture.width, texture.height})) {
            device_.release(made);
            fail("the overlay's renderer is out of memory: a texture is not drawn");
            return;
        }
        entry = find(texture.id);
    }
    // A new texture gets all of its pixels, whatever rectangle came with it.
    const uint32_t x = fresh ? 0 : texture.x, y = fresh ? 0 : texture.y;
    const uint32_t w = fresh ? texture.width : texture.update_w, h = fresh ? texture.height : texture.update_h;
    const uint64_t bytes = uint64_t{w} * h * 4;
    if (bytes > UINT32_MAX) {
        fail("an overlay texture is larger than 4 GiB: it is not drawn");
        texture_destroy(texture.id);
        return;
    }
    gpu::TransferBuffer* transfer =
        device_.create_transfer_buffer({gpu::TransferUsage::upload, static_cast<uint32_t>(bytes), "overlay texture"});
    bool ok = false;
    if (transfer) {
        if (auto* out = static_cast<uint8_t*>(device_.map(transfer, false))) {
            const size_t row = size_t{w} * 4, stride = size_t{texture.width} * 4;
            for (uint32_t r = 0; r < h; ++r)
                std::memcpy(out + r * row, texture.rgba8 + (y + r) * stride + size_t{x} * 4, row);
            device_.unmap(transfer);
            if (gpu::CommandBuffer* cmd = device_.acquire_command_buffer()) {
                if (gpu::CopyPass* pass = device_.begin_copy_pass(cmd)) {
                    gpu::TextureRegion region{};
                    region.texture = entry->texture;
                    region.x = x;
                    region.y = y;
                    region.width = w;
                    region.height = h;
                    // Rewriting all of it may take fresh memory while submitted draws still read the old.
                    const bool whole = w == texture.width && h == texture.height;
                    ok = device_.upload(pass, {transfer, 0, 0, 0}, region, whole);
                    device_.end_copy_pass(pass);
                }
                ok = device_.submit(cmd) && ok;
            }
        }
    }
    device_.release(transfer); // freed once the copy finished
    if (!ok)
        fail("the overlay's renderer cannot upload a texture: it may show old pixels");
}

void UiRenderer::texture_destroy(uint64_t id) {
    for (size_t i = 0; i < textures_.size(); ++i)
        if (textures_[i].id == id) {
            device_.release(textures_[i].texture);
            textures_[i] = textures_.back();
            textures_.pop_back();
            return;
        }
}

// ---- Geometry -----------------------------------------------------------------------------------------------------

bool UiRenderer::reserve(uint32_t vertex_bytes, uint32_t index_bytes) {
    if (vertex_bytes <= vertex_capacity_ && index_bytes <= index_capacity_)
        return true;
    const uint32_t vertex_size = std::max(vertex_capacity_, grown(vertex_bytes));
    const uint32_t index_size = std::max(index_capacity_, grown(index_bytes));
    if (!vertex_size || !index_size || uint64_t{vertex_size} + index_size > UINT32_MAX)
        return false;
    gpu::Buffer* vb = device_.create_buffer({gpu::buffer_vertex, vertex_size, "overlay vertices"});
    gpu::Buffer* ib = device_.create_buffer({gpu::buffer_index, index_size, "overlay indices"});
    gpu::TransferBuffer* staging =
        device_.create_transfer_buffer({gpu::TransferUsage::upload, vertex_size + index_size, "overlay geometry"});
    if (!vb || !ib || !staging) {
        device_.release(vb);
        device_.release(ib);
        device_.release(staging);
        return false;
    }
    device_.release(vertices_);
    device_.release(indices_);
    device_.release(staging_);
    vertices_ = vb;
    indices_ = ib;
    staging_ = staging;
    vertex_capacity_ = vertex_size;
    index_capacity_ = index_size;
    return true;
}

void UiRenderer::draw(const ui::UiDrawData& data) {
    commands_.clear();
    if (!data.command_count || !data.vertex_count || !data.index_count || !(data.display_size[0] > 0.0f) ||
        !(data.display_size[1] > 0.0f))
        return;
    const uint64_t vertex_bytes = uint64_t{data.vertex_count} * sizeof(ui::UiVertex);
    const uint64_t index_bytes = round4(data.index_count * 2u);
    if (vertex_bytes > UINT32_MAX / 2 || data.index_count > UINT32_MAX / 4 ||
        !reserve(static_cast<uint32_t>(vertex_bytes), static_cast<uint32_t>(index_bytes))) {
        fail("the overlay's renderer cannot hold the overlay's geometry: it is not drawn");
        return;
    }
    if (!commands_.assign(data.commands, data.command_count)) {
        fail("the overlay's renderer is out of memory: the overlay is not drawn");
        return;
    }

    // Fresh staging and buffer memory each frame, so submitted presents keep reading the last frame's.
    bool ok = false;
    if (auto* out = static_cast<uint8_t*>(device_.map(staging_, true))) {
        std::memcpy(out, data.vertices, static_cast<size_t>(vertex_bytes));
        std::memcpy(out + vertex_capacity_, data.indices, size_t{data.index_count} * 2);
        device_.unmap(staging_);
        if (gpu::CommandBuffer* cmd = device_.acquire_command_buffer()) {
            if (gpu::CopyPass* pass = device_.begin_copy_pass(cmd)) {
                ok = device_.upload(pass, staging_, 0, {vertices_, 0, static_cast<uint32_t>(vertex_bytes)}, true) &&
                     device_.upload(pass, staging_, vertex_capacity_, {indices_, 0, static_cast<uint32_t>(index_bytes)},
                                    true);
                device_.end_copy_pass(pass);
            }
            ok = device_.submit(cmd) && ok;
        }
    }
    if (!ok) {
        commands_.clear();
        fail("the overlay's renderer cannot upload the overlay's geometry: it is not drawn");
        return;
    }
    display_pos_[0] = data.display_pos[0];
    display_pos_[1] = data.display_pos[1];
    display_size_[0] = data.display_size[0];
    display_size_[1] = data.display_size[1];
}

gpu::GraphicsPipeline* UiRenderer::pipeline(gpu::Format format) {
    const auto i = static_cast<uint32_t>(format);
    if (format == gpu::Format::invalid || i >= static_cast<uint32_t>(gpu::Format::count) || pipeline_failed_[i])
        return nullptr;
    if (pipelines_[i])
        return pipelines_[i];
    using F = gpu::BlendFactor;
    gpu::GraphicsPipelineDesc d{};
    d.vertex = vertex_shader_;
    d.fragment = fragment_shader_;
    d.vertex_layout.buffers[0].stride = sizeof(ui::UiVertex);
    d.vertex_layout.buffer_count = 1;
    d.vertex_layout.attributes[0] = {0, 0, gpu::VertexFormat::float2, offsetof(ui::UiVertex, x)};
    d.vertex_layout.attributes[1] = {1, 0, gpu::VertexFormat::float2, offsetof(ui::UiVertex, u)};
    d.vertex_layout.attributes[2] = {2, 0, gpu::VertexFormat::ubyte4_norm, offsetof(ui::UiVertex, color)};
    d.vertex_layout.attribute_count = 3;
    d.rasterizer.cull = gpu::CullMode::none;
    // Premultiplied colors and textures, as RmlUi makes them; alpha keeps coverage, as the main target does.
    gpu::ColorTarget& t = d.color_targets[0];
    t.format = format;
    t.blend = true;
    t.src_color = F::one;
    t.dst_color = F::one_minus_src_alpha;
    t.src_alpha = F::one;
    t.dst_alpha = F::one_minus_src_alpha;
    d.color_target_count = 1;
    d.debug_name = "overlay";
    pipelines_[i] = device_.create_pipeline(d);
    if (!pipelines_[i]) {
        pipeline_failed_[i] = true;
        fail("the overlay's renderer cannot create a pipeline for a window's format: the overlay is not drawn");
    }
    return pipelines_[i];
}

void UiRenderer::draw_over(gpu::CommandBuffer* cmd, gpu::Texture* target, uint32_t width, uint32_t height) {
    if (commands_.empty() || !width || !height)
        return;
    gpu::GraphicsPipeline* p = pipeline(device_.texture_desc(target).format);
    if (!p)
        return;
    gpu::RenderPassDesc desc{};
    desc.color[0].texture = target;
    desc.color[0].load = gpu::LoadOp::load;
    desc.color[0].store = gpu::StoreOp::store;
    desc.color_count = 1;
    gpu::RenderPass* pass = device_.begin_render_pass(cmd, desc);
    if (!pass) {
        fail("the overlay's renderer cannot begin drawing into a window: the overlay is not drawn");
        return;
    }
    const float w = static_cast<float>(width), h = static_cast<float>(height);
    device_.bind_pipeline(pass, p);
    device_.set_viewport(pass, {0.0f, 0.0f, w, h, 0.0f, 1.0f});
    const gpu::BufferBinding vb{vertices_, 0};
    device_.bind_vertex_buffers(pass, 0, &vb, 1);
    device_.bind_index_buffer(pass, {indices_, 0}, gpu::IndexSize::u16);
    // Viewport units to clip space, y up: x from display_pos to display_pos + display_size is -1 to 1.
    const float sx = 2.0f / display_size_[0], sy = -2.0f / display_size_[1];
    const float transform[4] = {sx, sy, -1.0f - display_pos_[0] * sx, 1.0f - display_pos_[1] * sy};
    device_.push_uniforms(cmd, gpu::ShaderStage::vertex, 0, transform, sizeof transform);

    // Clip rectangles in viewport units to the target's pixels, whatever framebuffer scale the overlay had.
    const float px = w / display_size_[0], py = h / display_size_[1];
    uint64_t bound = 0; // texture ids are never 0, so the first command binds
    for (const ui::UiCommand& c : commands_) {
        const float x0 = std::clamp(c.clip[0] * px, 0.0f, w), y0 = std::clamp(c.clip[1] * py, 0.0f, h);
        const float x1 = std::clamp(c.clip[2] * px, 0.0f, w), y1 = std::clamp(c.clip[3] * py, 0.0f, h);
        if (!(x1 > x0) || !(y1 > y0))
            continue; // empty, or NaN
        const auto ix0 = static_cast<int32_t>(x0), iy0 = static_cast<int32_t>(y0);
        const gpu::Rect scissor{ix0, iy0, static_cast<int32_t>(std::ceil(x1)) - ix0,
                                static_cast<int32_t>(std::ceil(y1)) - iy0};
        if (c.texture != bound || !bound) {
            const TextureEntry* t = find(c.texture);
            if (!t)
                continue;
            const gpu::TextureSamplerBinding binding{t->texture, sampler_};
            device_.bind_samplers(pass, gpu::ShaderStage::fragment, 0, &binding, 1);
            bound = c.texture;
        }
        device_.set_scissor(pass, scissor);
        device_.draw_indexed(pass, c.index_count, 1, c.first_index, static_cast<int32_t>(c.vertex_offset), 0);
    }
    device_.end_render_pass(pass);
}

} // namespace sonar::render
