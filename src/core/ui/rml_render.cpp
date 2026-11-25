// SPDX-License-Identifier: GPL-3.0-or-later
// RmlUi's render interface (ui/rml_render.hpp).
#include "ui/rml_render.hpp"

#include <sonar/base/log.h>
#include <sonar/base/memory.hpp>

#include <RmlUi/Core/DecorationTypes.h>
#include <RmlUi/Core/Dictionary.h>
#include <RmlUi/Core/Math.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <type_traits>

namespace sonar::ui {
namespace {

constexpr size_t max_mesh_vertices = 65536; // indices are 16-bit

uint32_t color_bits(const Rml::ColourbPremultiplied& c) {
    return static_cast<uint32_t>(c.red) | static_cast<uint32_t>(c.green) << 8 | static_cast<uint32_t>(c.blue) << 16 |
           static_cast<uint32_t>(c.alpha) << 24;
}

void to_float(const Rml::ColourbPremultiplied& c, float out[4]) {
    out[0] = c.red / 255.0f;
    out[1] = c.green / 255.0f;
    out[2] = c.blue / 255.0f;
    out[3] = c.alpha / 255.0f;
}

// A color matrix, row-major, from its rows' first three columns, alpha kept.
void rows(UiFilter& f, const float (&r)[3][3]) {
    std::memset(f.matrix, 0, sizeof f.matrix);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            f.matrix[i * 4 + j] = r[i][j];
    f.matrix[15] = 1;
}

// A color matrix of diagonal d and last column c, alpha kept.
void diagonal(UiFilter& f, float d, float c) {
    std::memset(f.matrix, 0, sizeof f.matrix);
    for (int i = 0; i < 3; ++i) {
        f.matrix[i * 4 + i] = d;
        f.matrix[i * 4 + 3] = c;
    }
    f.matrix[15] = 1;
}

} // namespace

void RmlRender::Arrays::clear() {
    vertices.clear();
    indices.clear();
    commands.clear();
    transforms.clear();
    filters.clear();
    gradients.clear();
}

UiStream RmlRender::Arrays::stream() const {
    UiStream s;
    s.vertices = vertices.data();
    s.vertex_count = static_cast<uint32_t>(vertices.size());
    s.indices = indices.data();
    s.index_count = static_cast<uint32_t>(indices.size());
    s.commands = commands.data();
    s.command_count = static_cast<uint32_t>(commands.size());
    s.transforms = transforms.data();
    s.transform_count = static_cast<uint32_t>(transforms.size());
    s.filters = filters.data();
    s.filter_count = static_cast<uint32_t>(filters.size());
    s.gradients = gradients.data();
    s.gradient_count = static_cast<uint32_t>(gradients.size());
    return s;
}

RmlRender::~RmlRender() {
    for (Texture* texture : textures_)
        destroy(texture);
}

bool RmlRender::init() {
    Texture* white = mem_new<Texture>();
    if (!white)
        return false;
    if (!textures_.push_back(white)) {
        mem_delete(white);
        return false;
    }
    white_ = white; // the destructor frees it from here on
    if (!white_->pixels.resize(4))
        return false;
    white_->id = next_id_++;
    white_->generation = 1;
    white_->width = white_->height = 1;
    std::memset(white_->pixels.data(), 0xff, 4);
    send(*white_);
    return true;
}

uint32_t RmlRender::texture_count() const {
    uint32_t count = 0;
    for (const Texture* texture : textures_)
        count += texture->released ? 0u : 1u;
    return count;
}

uint32_t RmlRender::bake_count() const {
    uint32_t count = 0;
    for (const Texture* texture : textures_)
        count += !texture->released && texture->bake ? 1u : 0u;
    return count;
}

void RmlRender::send(const Texture& texture) const {
    if (texture.bake)
        texture.bake->pending = true; // drawn by the renderer from its bake, at the next frame's end
    else if (renderer_)
        renderer_->texture_update(UiTexture{texture.id, texture.generation, texture.width, texture.height,
                                            texture.pixels.data(), 0, 0, texture.width, texture.height});
}

void RmlRender::destroy(Texture* texture) {
    if (renderer_)
        renderer_->texture_destroy(texture->id);
    mem_delete(texture->bake);
    mem_delete(texture);
}

void RmlRender::flush_releases() {
    size_t kept = 0;
    for (size_t i = 0; i < textures_.size(); ++i) {
        Texture* texture = textures_[i];
        if (texture->released)
            destroy(texture);
        else
            textures_[kept++] = texture;
    }
    (void)textures_.resize(kept); // shrinking
}

void RmlRender::set_renderer(Renderer* renderer) {
    if (renderer == renderer_)
        return;
    flush_releases();
    for (const Texture* texture : textures_)
        if (renderer_)
            renderer_->texture_destroy(texture->id);
    renderer_ = renderer;
    for (const Texture* texture : textures_)
        send(*texture);
}

// ---- Frames ----

void RmlRender::begin_frame(float width, float height, float scale) {
    in_frame_ = true;
    failed_ = false;
    scale_ = scale > 0 ? scale : 1.0f;
    width_ = width;
    height_ = height;
    scissor_ = false;
    transform_ = 0;
    clip_mask_ = false;
    reads_base_ = false;
    frame_.clear();
    layers_.clear();
}

bool RmlRender::end_frame(UiDrawData& out) {
    in_frame_ = false;
    out = UiDrawData{};
    bakes_.clear();
    // The bakes made since the last frame's end, and those a new renderer has not drawn.
    for (Texture* texture : textures_) {
        if (texture->released || !texture->bake || !texture->bake->pending)
            continue;
        if (!bakes_.push_back(UiBake{texture->id,
                                     texture->width,
                                     texture->height,
                                     {texture->bake->origin[0], texture->bake->origin[1]},
                                     texture->bake->scale,
                                     texture->bake->arrays.stream()})) {
            failed_ = true;
            break;
        }
    }
    if (!layers_.empty()) {
        if (!failed_)
            SL_LOG(SL_LOG_WARN, "ui", "RmlUi left %zu layers pushed at the frame's end", layers_.size());
        failed_ = true;
    }
    if (!failed_) {
        static_cast<UiStream&>(out) = frame_.stream();
        out.bakes = bakes_.data();
        out.bake_count = static_cast<uint32_t>(bakes_.size());
        out.reads_base = reads_base_;
        for (Texture* texture : textures_)
            if (texture->bake)
                texture->bake->pending = false;
    }
    out.display_size[0] = width_;
    out.display_size[1] = height_;
    out.framebuffer_scale[0] = out.framebuffer_scale[1] = scale_;
    flush_releases();
    return !failed_;
}

// ---- Geometry ----

Rml::CompiledGeometryHandle RmlRender::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                       Rml::Span<const int> indices) {
    Mesh* mesh = mem_new<Mesh>();
    if (!mesh)
        return 0;
    if (vertices.size() > max_mesh_vertices) {
        mesh->oversized = true;
        return reinterpret_cast<Rml::CompiledGeometryHandle>(mesh);
    }
    if (!mesh->vertices.resize(vertices.size()) || !mesh->indices.resize(indices.size())) {
        mem_delete(mesh);
        return 0;
    }
    for (size_t i = 0; i < vertices.size(); ++i) {
        const Rml::Vertex& v = vertices[i];
        mesh->vertices[i] = UiVertex{v.position.x, v.position.y, v.tex_coord.x, v.tex_coord.y, color_bits(v.colour)};
    }
    for (size_t i = 0; i < indices.size(); ++i) {
        const int index = indices[i];
        mesh->indices[i] =
            static_cast<uint16_t>(index >= 0 && static_cast<size_t>(index) < vertices.size() ? index : 0);
    }
    return reinterpret_cast<Rml::CompiledGeometryHandle>(mesh);
}

void RmlRender::clip(float out[4]) const {
    if (scissor_)
        std::memcpy(out, scissor_rect_, sizeof scissor_rect_);
    else {
        out[0] = out[1] = 0;
        out[2] = width_;
        out[3] = height_;
    }
}

UiCommand* RmlRender::append(UiOp op) {
    if (failed_)
        return nullptr;
    if (!frame_.commands.reserve(frame_.commands.size() + 1)) {
        failed_ = true;
        return nullptr;
    }
    UiCommand command{};
    clip(command.clip);
    command.op = op;
    (void)frame_.commands.push_back(command); // reserved
    return &frame_.commands.back();
}

UiCommand* RmlRender::append(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation, UiOp op) {
    const Mesh* mesh = reinterpret_cast<const Mesh*>(handle);
    if (failed_ || !mesh)
        return nullptr;
    if (mesh->oversized) {
        ++oversized_;
        if (!logged_oversized_) {
            logged_oversized_ = true;
            SL_LOG(SL_LOG_WARN, "ui", "a mesh of more than %zu vertices is not drawn", max_mesh_vertices);
        }
        return nullptr;
    }
    if (mesh->indices.empty())
        return nullptr;
    Vector<UiVertex>& vertices = frame_.vertices;
    Vector<uint16_t>& indices = frame_.indices;
    const uint32_t base_vertex = static_cast<uint32_t>(vertices.size());
    const uint32_t base_index = static_cast<uint32_t>(indices.size());
    if (!vertices.reserve(vertices.size() + mesh->vertices.size()) ||
        !indices.reserve(indices.size() + mesh->indices.size())) {
        failed_ = true;
        return nullptr;
    }
    UiCommand* command = append(op);
    if (!command)
        return nullptr;
    const float inverse = 1.0f / scale_;
    for (const UiVertex& v : mesh->vertices)
        (void)vertices.push_back(
            UiVertex{(v.x + translation.x) * inverse, (v.y + translation.y) * inverse, v.u, v.v, v.color}); // reserved
    for (const uint16_t index : mesh->indices)
        (void)indices.push_back(index); // reserved
    command->first_index = base_index;
    command->index_count = static_cast<uint32_t>(mesh->indices.size());
    command->vertex_offset = base_vertex;
    command->vertex_count = static_cast<uint32_t>(mesh->vertices.size());
    command->transform = transform_;
    return command;
}

void RmlRender::RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation,
                               Rml::TextureHandle texture) {
    Texture* drawn = texture ? reinterpret_cast<Texture*>(texture) : white_;
    if (!drawn)
        return;
    if (drawn->bake && drawn->bake->pending && handle)
        fit_bake(*drawn, *reinterpret_cast<const Mesh*>(handle));
    if (UiCommand* command = append(handle, translation, UiOp::draw)) {
        command->texture = drawn->id;
        command->masked = clip_mask_;
    }
}

void RmlRender::ReleaseGeometry(Rml::CompiledGeometryHandle handle) { mem_delete(reinterpret_cast<Mesh*>(handle)); }

void RmlRender::EnableScissorRegion(bool enable) { scissor_ = enable; }

void RmlRender::SetScissorRegion(Rml::Rectanglei region) {
    scissor_region_ = region;
    const float inverse = 1.0f / scale_;
    scissor_rect_[0] = static_cast<float>(region.Left()) * inverse;
    scissor_rect_[1] = static_cast<float>(region.Top()) * inverse;
    scissor_rect_[2] = static_cast<float>(region.Right()) * inverse;
    scissor_rect_[3] = static_cast<float>(region.Bottom()) * inverse;
}

// ---- Textures ----

Rml::TextureHandle RmlRender::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) {
    dimensions = Rml::Vector2i(0, 0);
    if (source.rfind("sl-", 0) == 0) {
        const uint8_t* rgba = nullptr;
        uint32_t width = 0, height = 0;
        if (!image_source_ || !image_source_(image_user_, source.c_str(), rgba, width, height) || !rgba ||
            width > 4096 || height > 4096)
            return 0; // a picture gone, as a list read again lets go of the last one's
        const Rml::Vector2i size(static_cast<int>(width), static_cast<int>(height));
        const Rml::TextureHandle texture =
            GenerateTexture(Rml::Span<const Rml::byte>(rgba, size_t{width} * height * 4), size);
        if (texture)
            dimensions = size;
        return texture;
    }
    SL_LOG(SL_LOG_WARN, "ui", "RmlUi asked for the image \"%s\"; the overlay loads none", source.c_str());
    return 0;
}

Rml::TextureHandle RmlRender::GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) {
    if (dimensions.x <= 0 || dimensions.y <= 0)
        return 0;
    const uint32_t width = static_cast<uint32_t>(dimensions.x), height = static_cast<uint32_t>(dimensions.y);
    const size_t bytes = size_t{width} * height * 4;
    if (source.size() < bytes)
        return 0;
    // A texture released this frame at this size is the same texture changed: its id stays.
    Texture* texture = nullptr;
    for (Texture* t : textures_)
        if (t->released && !t->bake && t->width == width && t->height == height) {
            texture = t;
            break;
        }
    if (texture) {
        texture->released = false;
        ++texture->generation;
    } else {
        texture = mem_new<Texture>();
        if (!texture || !textures_.push_back(texture)) {
            mem_delete(texture);
            return 0;
        }
        texture->id = next_id_++;
        texture->generation = 1;
        texture->width = width;
        texture->height = height;
    }
    if (!texture->pixels.resize(bytes)) {
        texture->released = true; // destroyed at the frame's end
        return 0;
    }
    std::memcpy(texture->pixels.data(), source.data(), bytes);
    send(*texture);
    return reinterpret_cast<Rml::TextureHandle>(texture);
}

void RmlRender::ReleaseTexture(Rml::TextureHandle handle) {
    if (Texture* texture = reinterpret_cast<Texture*>(handle); texture && texture != white_)
        texture->released = true;
}

// ---- Effects ----

void RmlRender::EnableClipMask(bool enable) { clip_mask_ = enable; }

void RmlRender::RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry,
                                 Rml::Vector2f translation) {
    UiCommand* command = append(geometry, translation, UiOp::clip_mask);
    if (!command) {
        if (failed_)
            return;
        command = append(UiOp::clip_mask); // no geometry: Set and Intersect leave nothing, SetInverse all
        if (!command)
            return;
    }
    switch (operation) {
    case Rml::ClipMaskOperation::Set: command->mask_op = UiMaskOp::set; break;
    case Rml::ClipMaskOperation::SetInverse: command->mask_op = UiMaskOp::set_inverse; break;
    case Rml::ClipMaskOperation::Intersect: command->mask_op = UiMaskOp::intersect; break;
    }
}

void RmlRender::SetTransform(const Rml::Matrix4f* transform) {
    if (!transform) {
        transform_ = 0;
        return;
    }
    if (!frame_.transforms.reserve(frame_.transforms.size() + 1)) {
        failed_ = true;
        return;
    }
    // Vertices are in viewport units, RmlUi's transform in its pixels: S^-1 M S, S the scale on x and y.
    constexpr bool column_major = std::is_same_v<Rml::Matrix4f, Rml::ColumnMajorMatrix4f>;
    const float* m = transform->data();
    UiTransform t;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 4; ++r) {
            const float value = column_major ? m[c * 4 + r] : m[r * 4 + c];
            const float sc = c < 2 ? scale_ : 1.0f, sr = r < 2 ? scale_ : 1.0f;
            t.m[c * 4 + r] = value * sc / sr;
        }
    (void)frame_.transforms.push_back(t); // reserved
    transform_ = static_cast<uint32_t>(frame_.transforms.size());
}

Rml::LayerHandle RmlRender::PushLayer() {
    if (!layers_.push_back(LayerMark{
            static_cast<uint32_t>(frame_.vertices.size()), static_cast<uint32_t>(frame_.indices.size()),
            static_cast<uint32_t>(frame_.commands.size()), static_cast<uint32_t>(frame_.transforms.size()),
            static_cast<uint32_t>(frame_.filters.size()), static_cast<uint32_t>(frame_.gradients.size()), false})) {
        failed_ = true;
        return 0;
    }
    (void)append(UiOp::push_layer);
    return static_cast<Rml::LayerHandle>(layers_.size());
}

void RmlRender::CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination, Rml::BlendMode blend_mode,
                                Rml::Span<const Rml::CompiledFilterHandle> filters) {
    if (failed_)
        return;
    const uint32_t first = static_cast<uint32_t>(frame_.filters.size());
    if (!frame_.filters.reserve(frame_.filters.size() + filters.size())) {
        failed_ = true;
        return;
    }
    for (const Rml::CompiledFilterHandle handle : filters)
        if (const UiFilter* filter = reinterpret_cast<const UiFilter*>(handle))
            (void)frame_.filters.push_back(*filter); // reserved
    UiCommand* command = append(UiOp::composite);
    if (!command)
        return;
    command->source = static_cast<uint32_t>(source);
    command->destination = static_cast<uint32_t>(destination);
    command->blend = blend_mode == Rml::BlendMode::Replace ? UiBlend::replace : UiBlend::blend;
    command->masked = clip_mask_;
    command->first_filter = first;
    command->filter_count = static_cast<uint32_t>(frame_.filters.size()) - first;
    if (source == 0)
        reads_base_ = true;
}

void RmlRender::PopLayer() {
    if (layers_.empty())
        return;
    const bool baked = layers_.back().baked;
    layers_.pop_back();
    if (!baked) // a baked span's pop went with it
        (void)append(UiOp::pop_layer);
}

bool RmlRender::extract(const LayerMark& mark, Bake& bake) {
    Arrays& f = frame_;
    Arrays& b = bake.arrays;
    if (!b.vertices.assign(f.vertices.data() + mark.vertices, f.vertices.size() - mark.vertices) ||
        !b.indices.assign(f.indices.data() + mark.indices, f.indices.size() - mark.indices) ||
        !b.commands.assign(f.commands.data() + mark.commands, f.commands.size() - mark.commands) ||
        !b.transforms.assign(f.transforms.data() + mark.transforms, f.transforms.size() - mark.transforms) ||
        !b.filters.assign(f.filters.data() + mark.filters, f.filters.size() - mark.filters) ||
        !b.gradients.assign(f.gradients.data() + mark.gradients, f.gradients.size() - mark.gradients))
        return false;
    for (UiCommand& c : b.commands) {
        c.vertex_offset -= c.index_count ? mark.vertices : 0;
        c.first_index -= c.index_count ? mark.indices : 0;
        c.first_filter -= c.filter_count ? mark.filters : 0;
        c.gradient -= c.gradient ? mark.gradients : 0;
        // A transform set before the span began is copied into it.
        if (c.transform && c.transform <= mark.transforms) {
            if (!b.transforms.push_back(f.transforms[c.transform - 1]))
                return false;
            c.transform = static_cast<uint32_t>(b.transforms.size());
        } else if (c.transform)
            c.transform -= mark.transforms;
        // A span's layers count from its own first.
        const uint32_t below = static_cast<uint32_t>(layers_.size()) - 1;
        c.source -= c.op == UiOp::composite && c.source > below ? below : 0;
        c.destination -= c.op == UiOp::composite && c.destination > below ? below : 0;
    }
    (void)f.vertices.resize(mark.vertices); // shrinking
    (void)f.indices.resize(mark.indices);
    (void)f.commands.resize(mark.commands);
    (void)f.filters.resize(mark.filters);
    (void)f.gradients.resize(mark.gradients);
    // The frame's transforms stay: the state may still name them.
    return true;
}

// RmlUi clamps a box shadow's scissor to the window, so a shadow larger than the window is baked
// into a texture smaller than the quad that shows it, stretched over it. The bake grows to the quad,
// down and right from its origin, and the clips its span took from that scissor grow with it.
void RmlRender::fit_bake(Texture& texture, const Mesh& mesh) const {
    if (mesh.vertices.empty())
        return;
    float lo[2] = {mesh.vertices[0].x, mesh.vertices[0].y}, hi[2] = {lo[0], lo[1]};
    for (const UiVertex& v : mesh.vertices) {
        lo[0] = std::min(lo[0], v.x);
        lo[1] = std::min(lo[1], v.y);
        hi[0] = std::max(hi[0], v.x);
        hi[1] = std::max(hi[1], v.y);
    }
    const float w = std::round(hi[0] - lo[0]), h = std::round(hi[1] - lo[1]);
    if (w > float(max_bake_side) || h > float(max_bake_side) ||
        (w <= float(texture.width) && h <= float(texture.height)))
        return;
    Bake& bake = *texture.bake;
    texture.width = std::max(texture.width, static_cast<uint32_t>(w));
    texture.height = std::max(texture.height, static_cast<uint32_t>(h));
    const float right = bake.clip[0] + float(texture.width) / bake.scale;
    const float bottom = bake.clip[1] + float(texture.height) / bake.scale;
    for (UiCommand& c : bake.arrays.commands)
        if (std::memcmp(c.clip, bake.clip, sizeof c.clip) == 0) {
            c.clip[2] = right;
            c.clip[3] = bottom;
        }
    bake.clip[2] = right;
    bake.clip[3] = bottom;
}

Rml::TextureHandle RmlRender::SaveLayerAsTexture() {
    const Rml::Rectanglei region = scissor_region_;
    if (layers_.empty() || layers_.back().baked || failed_ || region.Width() <= 0 || region.Height() <= 0)
        return 0;
    Texture* texture = mem_new<Texture>();
    Bake* bake = mem_new<Bake>();
    if (!texture || !bake || !textures_.push_back(texture)) {
        mem_delete(texture);
        mem_delete(bake);
        failed_ = true;
        return 0;
    }
    texture->bake = bake; // freed with the texture from here on
    texture->id = next_id_++;
    texture->generation = 1;
    texture->width = static_cast<uint32_t>(region.Width());
    texture->height = static_cast<uint32_t>(region.Height());
    bake->scale = scale_;
    bake->origin[0] = static_cast<float>(region.Left()) / scale_;
    bake->origin[1] = static_cast<float>(region.Top()) / scale_;
    std::memcpy(bake->clip, scissor_rect_, sizeof bake->clip);
    if (!extract(layers_.back(), *bake)) {
        texture->released = true; // destroyed at the frame's end
        failed_ = true;
        return 0;
    }
    layers_.back().baked = true;
    return reinterpret_cast<Rml::TextureHandle>(texture);
}

Rml::CompiledFilterHandle RmlRender::SaveLayerAsMaskImage() {
    UiFilter* filter = mem_new<UiFilter>();
    if (!filter)
        return 0;
    filter->kind = UiFilterKind::mask;
    if (!append(UiOp::save_mask)) {
        mem_delete(filter);
        return 0;
    }
    return reinterpret_cast<Rml::CompiledFilterHandle>(filter);
}

Rml::CompiledFilterHandle RmlRender::CompileFilter(const Rml::String& name, const Rml::Dictionary& parameters) {
    UiFilter f;
    const float value = Rml::Get(parameters, "value", 1.0f);
    const float inverse = 1.0f / scale_;
    if (name == "opacity") {
        f.kind = UiFilterKind::opacity;
        f.value = value;
    } else if (name == "blur") {
        f.kind = UiFilterKind::blur;
        f.sigma = Rml::Get(parameters, "sigma", 1.0f) * inverse;
    } else if (name == "drop-shadow") {
        f.kind = UiFilterKind::drop_shadow;
        f.sigma = Rml::Get(parameters, "sigma", 0.0f) * inverse;
        to_float(Rml::Get(parameters, "color", Rml::Colourb()).ToPremultiplied(), f.color);
        const Rml::Vector2f offset = Rml::Get(parameters, "offset", Rml::Vector2f(0.0f));
        f.offset[0] = offset.x * inverse;
        f.offset[1] = offset.y * inverse;
    } else if (name == "brightness") {
        f.kind = UiFilterKind::color_matrix;
        diagonal(f, value, 0);
    } else if (name == "contrast") {
        f.kind = UiFilterKind::color_matrix;
        diagonal(f, value, 0.5f - 0.5f * value);
    } else if (name == "invert") {
        f.kind = UiFilterKind::color_matrix;
        const float v = Rml::Math::Clamp(value, 0.0f, 1.0f);
        diagonal(f, 1.0f - 2.0f * v, v);
    } else if (name == "grayscale") {
        f.kind = UiFilterKind::color_matrix;
        const float r = 1.0f - value, x = 0.2126f * value, y = 0.7152f * value, z = 0.0722f * value;
        rows(f, {{x + r, y, z}, {x, y + r, z}, {x, y, z + r}});
    } else if (name == "sepia") {
        f.kind = UiFilterKind::color_matrix;
        const float r = 1.0f - value;
        rows(f, {{0.393f * value + r, 0.769f * value, 0.189f * value},
                 {0.349f * value, 0.686f * value + r, 0.168f * value},
                 {0.272f * value, 0.534f * value, 0.131f * value + r}});
    } else if (name == "hue-rotate") {
        // https://www.w3.org/TR/filter-effects-1/#attr-valuedef-type-huerotate, as RmlUi's GL3 renderer has it
        f.kind = UiFilterKind::color_matrix;
        const float s = std::sin(value), c = std::cos(value);
        rows(f,
             {{0.213f + 0.787f * c - 0.213f * s, 0.715f - 0.715f * c - 0.715f * s, 0.072f - 0.072f * c + 0.928f * s},
              {0.213f - 0.213f * c + 0.143f * s, 0.715f + 0.285f * c + 0.140f * s, 0.072f - 0.072f * c - 0.283f * s},
              {0.213f - 0.213f * c - 0.787f * s, 0.715f - 0.715f * c + 0.715f * s, 0.072f + 0.928f * c + 0.072f * s}});
    } else if (name == "saturate") {
        f.kind = UiFilterKind::color_matrix;
        rows(f, {{0.213f + 0.787f * value, 0.715f - 0.715f * value, 0.072f - 0.072f * value},
                 {0.213f - 0.213f * value, 0.715f + 0.285f * value, 0.072f - 0.072f * value},
                 {0.213f - 0.213f * value, 0.715f - 0.715f * value, 0.072f + 0.928f * value}});
    } else {
        SL_LOG(SL_LOG_WARN, "ui", "the overlay draws no filter \"%s\"", name.c_str());
        return 0;
    }
    UiFilter* filter = mem_new<UiFilter>(f);
    return reinterpret_cast<Rml::CompiledFilterHandle>(filter);
}

void RmlRender::ReleaseFilter(Rml::CompiledFilterHandle filter) { mem_delete(reinterpret_cast<UiFilter*>(filter)); }

Rml::CompiledShaderHandle RmlRender::CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) {
    UiGradient g;
    const bool repeating = Rml::Get(parameters, "repeating", false);
    Rml::Vector2f p, v;
    if (name == "linear-gradient") {
        g.kind = repeating ? UiGradientKind::repeating_linear : UiGradientKind::linear;
        p = Rml::Get(parameters, "p0", Rml::Vector2f(0.0f));
        v = Rml::Get(parameters, "p1", Rml::Vector2f(0.0f)) - p;
    } else if (name == "radial-gradient") {
        g.kind = repeating ? UiGradientKind::repeating_radial : UiGradientKind::radial;
        p = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
        v = Rml::Vector2f(1.0f) / Rml::Get(parameters, "radius", Rml::Vector2f(1.0f));
    } else if (name == "conic-gradient") {
        g.kind = repeating ? UiGradientKind::repeating_conic : UiGradientKind::conic;
        p = Rml::Get(parameters, "center", Rml::Vector2f(0.0f));
        const float angle = Rml::Get(parameters, "angle", 0.0f);
        v = {std::cos(angle), std::sin(angle)};
    } else {
        SL_LOG(SL_LOG_WARN, "ui", "the overlay draws no shader \"%s\"", name.c_str());
        return 0;
    }
    g.p[0] = p.x;
    g.p[1] = p.y;
    g.v[0] = v.x;
    g.v[1] = v.y;
    const auto it = parameters.find("color_stop_list");
    if (it != parameters.end() && it->second.GetType() == Rml::Variant::COLORSTOPLIST) {
        const Rml::ColorStopList& stops = it->second.GetReference<Rml::ColorStopList>();
        g.stop_count = static_cast<uint32_t>(stops.size() < max_gradient_stops ? stops.size() : max_gradient_stops);
        for (uint32_t i = 0; i < g.stop_count; ++i) {
            g.positions[i] = stops[i].position.number;
            to_float(stops[i].color, g.colors[i]);
        }
    }
    UiGradient* gradient = mem_new<UiGradient>(g);
    return reinterpret_cast<Rml::CompiledShaderHandle>(gradient);
}

void RmlRender::RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry,
                             Rml::Vector2f translation, Rml::TextureHandle texture) {
    (void)texture;
    const UiGradient* gradient = reinterpret_cast<const UiGradient*>(shader);
    if (!gradient || failed_)
        return;
    if (!frame_.gradients.reserve(frame_.gradients.size() + 1)) {
        failed_ = true;
        return;
    }
    if (UiCommand* command = append(geometry, translation, UiOp::draw)) {
        (void)frame_.gradients.push_back(*gradient); // reserved
        command->gradient = static_cast<uint32_t>(frame_.gradients.size());
        command->masked = clip_mask_;
    }
}

void RmlRender::ReleaseShader(Rml::CompiledShaderHandle shader) { mem_delete(reinterpret_cast<UiGradient*>(shader)); }

} // namespace sonar::ui
