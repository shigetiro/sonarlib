// SPDX-License-Identifier: GPL-3.0-or-later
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
// Effects. The advanced calls append operations to the stream in RmlUi's order, each with the state they are drawn
// with: the clip, the transform and the clip mask's test. A layer's handle is its depth in the stack, 0 the base.
// SaveLayerAsTexture, which RmlUi calls to make a box's shadow, ends a span its own PushLayer began: the span's
// operations, geometry and tables are moved out of the frame into the texture's bake, which the renderer draws once,
// and the PopLayer that follows is not recorded. A bake is kept while its texture lives, and handed over again when the
// renderer changes. RmlUi may make one while it lays out, outside a frame: operations recorded outside a frame are
// dropped at the next.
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

    // The pictures the overlay makes itself (a save's): an <img> whose source starts "sl-" gets its RGBA8 pixels from
    // here, or no texture when it returns false. Others are refused: no texture is loaded from a file.
    using ImageSource = bool (*)(void* user, const char* source, const uint8_t*& rgba, uint32_t& width,
                                 uint32_t& height);
    void set_image_source(ImageSource source, void* user) {
        image_source_ = source;
        image_user_ = user;
    }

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
    void EnableClipMask(bool enable) override;
    void RenderToClipMask(Rml::ClipMaskOperation operation, Rml::CompiledGeometryHandle geometry,
                          Rml::Vector2f translation) override;
    void SetTransform(const Rml::Matrix4f* transform) override;
    Rml::LayerHandle PushLayer() override;
    void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination, Rml::BlendMode blend_mode,
                         Rml::Span<const Rml::CompiledFilterHandle> filters) override;
    void PopLayer() override;
    Rml::TextureHandle SaveLayerAsTexture() override;
    Rml::CompiledFilterHandle SaveLayerAsMaskImage() override;
    Rml::CompiledFilterHandle CompileFilter(const Rml::String& name, const Rml::Dictionary& parameters) override;
    void ReleaseFilter(Rml::CompiledFilterHandle filter) override;
    Rml::CompiledShaderHandle CompileShader(const Rml::String& name, const Rml::Dictionary& parameters) override;
    void RenderShader(Rml::CompiledShaderHandle shader, Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation,
                      Rml::TextureHandle texture) override;
    void ReleaseShader(Rml::CompiledShaderHandle shader) override;

    // What tests read: the meshes not drawn for their size, and the live textures.
    uint32_t oversized_meshes() const { return oversized_; }
    uint32_t texture_count() const;
    // The baked textures alive.
    uint32_t bake_count() const;

  private:
    struct Mesh {
        Vector<UiVertex> vertices; // in pixels
        Vector<uint16_t> indices;
        bool oversized = false;
    };

    // A stream's arrays.
    struct Arrays {
        Vector<UiVertex> vertices;
        Vector<uint16_t> indices;
        Vector<UiCommand> commands;
        Vector<UiTransform> transforms;
        Vector<UiFilter> filters;
        Vector<UiGradient> gradients;
        void clear();
        UiStream stream() const;
    };

    // A baked texture's span, in a stream of its own.
    struct Bake {
        Arrays arrays;
        float origin[2] = {};
        float scale = 1;
        float clip[4] = {};  // the scissor it was made under, in units
        bool pending = true; // to hand to the renderer at the next frame's end
    };

    struct Texture {
        uint64_t id = 0;
        uint32_t generation = 0;
        uint32_t width = 0, height = 0;
        Vector<uint8_t> pixels;
        Bake* bake = nullptr; // a baked texture's: it has no pixels
        bool released = false;
    };

    // Where the frame's arrays were when a layer was pushed; a span baked from it is what follows.
    struct LayerMark {
        uint32_t vertices, indices, commands, transforms, filters, gradients;
        bool baked;
    };

    void send(const Texture& texture) const;
    void destroy(Texture* texture);
    // The clip of the command recorded next, in viewport units.
    void clip(float out[4]) const;
    // Appends the mesh's geometry and a command of op; nullptr when it is not drawn, failed_ set when out of memory.
    UiCommand* append(Rml::CompiledGeometryHandle geometry, Rml::Vector2f translation, UiOp op);
    // Appends a command with no geometry; nullptr when out of memory.
    UiCommand* append(UiOp op);
    // Moves what followed the top layer's push into bake; false when out of memory.
    bool extract(const LayerMark& mark, Bake& bake);
    void fit_bake(Texture& texture, const Mesh& mesh) const;

    Renderer* renderer_ = nullptr;
    ImageSource image_source_ = nullptr;
    void* image_user_ = nullptr;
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
    Rml::Rectanglei scissor_region_; // in RmlUi's pixels
    uint32_t transform_ = 0;         // the transform's in the frame's table, as UiCommand::transform
    bool clip_mask_ = false;
    bool reads_base_ = false;
    Arrays frame_;
    Vector<LayerMark> layers_;
    Vector<UiBake> bakes_; // the frame's, handed over
};

} // namespace sonar::ui
