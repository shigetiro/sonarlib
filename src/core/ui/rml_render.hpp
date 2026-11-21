// RmlUi's render interface for the overlay: what RmlUi draws, flattened into the overlay's draw data (ui/draw.hpp)
// for its renderer.
//
// RmlUi lays out in pixels, framebuffer_scale of them a viewport unit; the draw data is in viewport units, so each
// position and clip is divided by the scale.
//
// Geometry. A mesh RmlUi compiles is copied once into sl_mem. Each draw of it in a frame appends its vertices, moved
// by the draw's translation, and its indices, and is one command; its indices are 16-bit, relative to the command's
// vertex_offset, so a mesh of more than 65,536 vertices is not drawn, and the first such is logged. The scissor is
// each command's clip, the whole viewport while it is off. Untextured draws use a white texture of one pixel, so the
// renderer's one pipeline draws both.
//
// Textures. RmlUi's generated textures (its glyphs) each become a UiTexture, sent to the renderer when made. One RmlUi
// releases is destroyed in the renderer at the end of the frame, unless RmlUi generates one of the same size before
// then, as its font engine does each time a face's glyphs grow: that texture keeps the id, its generation one more.
// None are loaded from files. Colors and pixels are premultiplied by alpha, as RmlUi makes them.
//
// Main thread, like the overlay.
#pragma once

#include "ui/draw.hpp"

#include <sonar/base/vector.hpp>

#include <RmlUi/Core/RenderInterface.h>

#include <cstdint>

namespace sonar::ui {

class RmlRender final : public Rml::RenderInterface {
  public:
    RmlRender() = default;
    RmlRender(const RmlRender&) = delete;
    RmlRender& operator=(const RmlRender&) = delete;
    // Destroys what is left in the renderer.
    ~RmlRender() override;

    // Makes the white texture. False when out of memory.
    bool init();

    // A frame's draws: begin, RmlUi's render, end. `scale` is pixels per viewport unit, and width and height the
    // viewport's. end_frame fills `out` with this frame's geometry, then destroys the textures released; false when
    // out of memory, `out` then empty.
    void begin_frame(float width, float height, float scale);
    bool end_frame(UiDrawData& out);

    // Destroys the released textures in the renderer; end_frame does too.
    void flush_releases();

    // Moves every live texture from the renderer before to this one, as ui_set_renderer says (ui/ui.hpp).
    void set_renderer(Renderer* renderer);
    Renderer* renderer() const { return renderer_; }

    // ---- Rml::RenderInterface ----
    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;
    Rml::TextureHandle LoadTexture(Rml::Vector2i& dimensions, const Rml::String& source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source, Rml::Vector2i dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;
    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;

    // What tests read: the meshes not drawn for their size, and the live textures.
    uint32_t oversized_meshes() const { return oversized_; }
    uint32_t texture_count() const;

  private:
    struct Mesh {
        Vector<UiVertex> vertices; // in pixels
        Vector<uint16_t> indices;
        bool oversized = false;
    };

    struct Texture {
        uint64_t id = 0;
        uint32_t generation = 0;
        uint32_t width = 0, height = 0;
        Vector<uint8_t> pixels;
        bool released = false;
    };

    void send(const Texture& texture) const;
    void destroy(Texture* texture);

    Renderer* renderer_ = nullptr;
    Vector<Texture*> textures_; // live and released
    Texture* white_ = nullptr;
    uint64_t next_id_ = 1;
    uint32_t oversized_ = 0;
    bool logged_oversized_ = false;

    bool in_frame_ = false;
    bool failed_ = false;
    float scale_ = 1;
    float width_ = 0, height_ = 0;
    bool scissor_ = false;
    float scissor_rect_[4] = {};
    Vector<UiVertex> vertices_;
    Vector<uint16_t> indices_;
    Vector<UiCommand> commands_;
};

} // namespace sonar::ui
