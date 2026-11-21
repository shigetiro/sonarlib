// RmlUi's render interface (ui/rml_render.hpp).
#include "ui/rml_render.hpp"

#include <sonar/base/log.h>
#include <sonar/base/memory.hpp>

#include <cstring>

namespace sonar::ui {
namespace {

constexpr size_t max_mesh_vertices = 65536; // indices are 16-bit

uint32_t color_bits(const Rml::ColourbPremultiplied& c) {
    return static_cast<uint32_t>(c.red) | static_cast<uint32_t>(c.green) << 8 | static_cast<uint32_t>(c.blue) << 16 |
           static_cast<uint32_t>(c.alpha) << 24;
}

} // namespace

RmlRender::~RmlRender() {
    for (Texture* texture : textures_) {
        if (renderer_)
            renderer_->texture_destroy(texture->id);
        mem_delete(texture);
    }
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

void RmlRender::send(const Texture& texture) const {
    if (renderer_)
        renderer_->texture_update(UiTexture{texture.id, texture.generation, texture.width, texture.height,
                                            texture.pixels.data(), 0, 0, texture.width, texture.height});
}

void RmlRender::destroy(Texture* texture) {
    if (renderer_)
        renderer_->texture_destroy(texture->id);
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
    vertices_.clear();
    indices_.clear();
    commands_.clear();
}

bool RmlRender::end_frame(UiDrawData& out) {
    in_frame_ = false;
    out = UiDrawData{};
    if (!failed_) {
        out.vertices = vertices_.data();
        out.vertex_count = static_cast<uint32_t>(vertices_.size());
        out.indices = indices_.data();
        out.index_count = static_cast<uint32_t>(indices_.size());
        out.commands = commands_.data();
        out.command_count = static_cast<uint32_t>(commands_.size());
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

void RmlRender::RenderGeometry(Rml::CompiledGeometryHandle handle, Rml::Vector2f translation,
                               Rml::TextureHandle texture) {
    const Mesh* mesh = reinterpret_cast<const Mesh*>(handle);
    if (!in_frame_ || failed_ || !mesh)
        return;
    if (mesh->oversized) {
        ++oversized_;
        if (!logged_oversized_) {
            logged_oversized_ = true;
            SL_LOG(SL_LOG_WARN, "ui", "a mesh of more than %zu vertices is not drawn", max_mesh_vertices);
        }
        return;
    }
    if (mesh->indices.empty())
        return;
    const Texture* drawn = texture ? reinterpret_cast<const Texture*>(texture) : white_;
    if (!drawn)
        return;
    const uint32_t base_vertex = static_cast<uint32_t>(vertices_.size());
    const uint32_t base_index = static_cast<uint32_t>(indices_.size());
    if (!vertices_.reserve(vertices_.size() + mesh->vertices.size()) ||
        !indices_.reserve(indices_.size() + mesh->indices.size()) || !commands_.reserve(commands_.size() + 1)) {
        failed_ = true;
        return;
    }
    const float inverse = 1.0f / scale_;
    for (const UiVertex& v : mesh->vertices)
        (void)vertices_.push_back(
            UiVertex{(v.x + translation.x) * inverse, (v.y + translation.y) * inverse, v.u, v.v, v.color}); // reserved
    for (const uint16_t index : mesh->indices)
        (void)indices_.push_back(index); // reserved
    UiCommand command{};
    if (scissor_)
        std::memcpy(command.clip, scissor_rect_, sizeof command.clip);
    else {
        command.clip[2] = width_;
        command.clip[3] = height_;
    }
    command.texture = drawn->id;
    command.first_index = base_index;
    command.index_count = static_cast<uint32_t>(mesh->indices.size());
    command.vertex_offset = base_vertex;
    (void)commands_.push_back(command); // reserved
}

void RmlRender::ReleaseGeometry(Rml::CompiledGeometryHandle handle) { mem_delete(reinterpret_cast<Mesh*>(handle)); }

void RmlRender::EnableScissorRegion(bool enable) { scissor_ = enable; }

void RmlRender::SetScissorRegion(Rml::Rectanglei region) {
    const float inverse = 1.0f / scale_;
    scissor_rect_[0] = static_cast<float>(region.Left()) * inverse;
    scissor_rect_[1] = static_cast<float>(region.Top()) * inverse;
    scissor_rect_[2] = static_cast<float>(region.Right()) * inverse;
    scissor_rect_[3] = static_cast<float>(region.Bottom()) * inverse;
}

// ---- Textures ----

Rml::TextureHandle RmlRender::LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) {
    dimensions = Rml::Vector2i(0, 0);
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
        if (t->released && t->width == width && t->height == height) {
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

} // namespace sonar::ui
