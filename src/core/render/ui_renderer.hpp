// SPDX-License-Identifier: GPL-3.0-or-later
// The overlay's GPU renderer (ui/draw.hpp): keeps the overlay's textures and geometry on a device and draws them
// over each window's swapchain image, after the letterboxed main target, at the window's own resolution. The GPU
// sink makes one on its device and attaches it to the overlay and to the window system.
//
// Geometry. draw() copies the operations and uploads the vertices and indices at once, in a command buffer of its
// own, where it also draws the frame's baked spans into their textures; each later draw_over() draws the stream,
// until the next draw(). So a port that calls sl_ui_frame before sl_window_present shows the overlay of the same
// frame, and every window presenting through the device shows it, scaled from the overlay's viewport to the
// window's pixels.
//
// Effects. A stream of draws alone is drawn in one pass straight over the window's image. Layers, the clip mask (a
// stencil texture) and the filters' scratch textures are made at the window's size and format when a stream first needs
// them. A stream that reads the base layer gets a canvas from canvas(): the window's image and the 2D layer are drawn
// into it in place of the swapchain's image, which can't be sampled, and draw_over() blits it into the swapchain's
// image after the overlay. Filters follow RmlUi's GL3 renderer.
//
// Textures. RGBA8, sampled with linear filtering and clamped edges. An update uploads only its rectangle, after
// every draw already submitted; a destroyed texture is released, which the device defers until the GPU is done.
//
// Memory. Buffers grow to the largest frame's geometry, in powers of two, and are kept; a frame whose geometry
// fits, that updates no texture and that has no effects allocates nothing; a texture update allocates its staging.
// The effects' textures are kept while frames shown use them, released after 120 frames shown without them, and at
// once when the overlay hides. Main thread, like the overlay.
#pragma once

#include "runtime/swapchain_target.hpp"
#include "ui/draw.hpp"

#include <gpu/types.hpp>

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::gpu {
class Device;
}

namespace sonar::render {

class UiRenderer final : public ui::Renderer, public SwapchainOverlay {
  public:
    explicit UiRenderer(gpu::Device& device) : device_(device) {}
    UiRenderer(const UiRenderer&) = delete;
    UiRenderer& operator=(const UiRenderer&) = delete;
    // Releases every object; the device must still exist.
    ~UiRenderer();

    // Creates the shaders and the sampler. False, logged, when the device cannot.
    bool init();

    void texture_update(const ui::UiTexture& texture) override;
    void texture_destroy(uint64_t id) override;
    void draw(const ui::UiDrawData& data) override;
    // The texture the window's image is to be drawn into in place of target, a swapchain image of width x height
    // pixels, when the last draw()'s stream reads the base layer; null to draw into target. The next draw_over()
    // into target draws over it and blits it into target.
    gpu::Texture* canvas(gpu::Texture* target, uint32_t width, uint32_t height) override;
    // What canvas() gave for the present under way, until its draw_over(); else null.
    gpu::Texture* bound_canvas() const { return canvas_bound_; }
    // Draws the last draw()'s stream into target, loading what it holds. Commands whose texture is unknown are
    // skipped, and so is everything when making a pipeline for the target's format failed.
    void draw_over(gpu::CommandBuffer* cmd, gpu::Texture* target, uint32_t width, uint32_t height) override;

    // For tests: textures held, commands the last draw() kept, and the effects' textures held (the canvas, layers,
    // scratch textures, stencil and mask image).
    uint32_t texture_count() const { return static_cast<uint32_t>(textures_.size()); }
    uint32_t command_count() const { return static_cast<uint32_t>(commands_.size()); }
    uint32_t effect_texture_count() const;

  private:
    struct TextureEntry {
        uint64_t id;
        gpu::Texture* texture;
        uint32_t width, height;
    };

    enum class Program : uint8_t {
        texture,            // ui.vert, ui.frag
        texture_transform,  // ui_transform.vert, ui.frag
        gradient,           // ui.vert, ui_gradient.frag
        gradient_transform, // ui_transform.vert, ui_gradient.frag
        composite,          // fullscreen.vert and each filter's fragment shader
        blur,
        color_matrix,
        drop_shadow,
        mask,
        count
    };
    enum class Blend : uint8_t { premultiplied, replace, none };
    // none: the pass has no stencil; off: it has one the draw neither tests nor writes.
    enum class Stencil : uint8_t { none, off, test, replace, increment };

    // A set of effect textures of one size and format, made as they are needed.
    struct Surfaces {
        uint32_t width = 0, height = 0;
        gpu::Format format = gpu::Format::invalid;
        Vector<gpu::Texture*> layers; // layer d at d - 1
        gpu::Texture* scratch[3] = {};
        gpu::Texture* stencil = nullptr;
        gpu::Texture* mask = nullptr;
        uint32_t count() const;
    };
    struct Run;
    struct MaskBounds {
        float min[2], max[2]; // min above max: unknown, the whole layer
    };

    TextureEntry* find(uint64_t id);
    gpu::GraphicsPipeline* pipeline(gpu::Format format, Program program, Blend blend, Stencil stencil);
    // Makes the buffers hold at least these many bytes. False when they cannot.
    bool reserve(uint32_t vertex_bytes, uint32_t index_bytes);
    // Logs the message the first time only.
    void fail(const char* message);

    // ---- The stream's operations (ui_renderer.cpp) ----
    gpu::Texture* surface(Surfaces& s, gpu::Texture*& slot, gpu::Format format, uint32_t usage, const char* name);
    gpu::Texture* layer(Run& r, uint32_t index);
    void release(Surfaces& s);
    void run(Run& r);
    // The pass open on into, made when another is open or none; false when it cannot begin.
    bool open(Run& r, gpu::Texture* into, bool stencil, bool clear);
    void close(Run& r);
    void geometry(Run& r, const ui::UiCommand& c, Blend blend, Stencil stencil, uint8_t reference);
    void clip_mask(Run& r, const ui::UiCommand& c);
    void composite(Run& r, const ui::UiCommand& c);
    void fullscreen(Run& r, gpu::Texture* into, bool stencil_pass, Program program, Blend blend, Stencil stencil,
                    const gpu::Rect& scissor, const gpu::Viewport& viewport, gpu::Texture* t0, gpu::Texture* t1,
                    const void* uniforms, uint32_t size);
    // read's region blurred into source's, temp the other texture it scales through; read may be source.
    void blur(Run& r, float sigma, gpu::Texture* read, gpu::Texture* source, gpu::Texture* temp,
              const gpu::Rect& region);
    bool copy(Run& r, gpu::Texture* from, gpu::Texture* to, const gpu::Rect& region);

    gpu::Device& device_;
    gpu::Shader* shaders_[10] = {};
    gpu::Sampler* sampler_ = nullptr;
    gpu::Texture* white_ = nullptr; // what a clip mask's geometry is drawn with
    gpu::Format stencil_format_ = gpu::Format::invalid;
    struct PipelineEntry {
        uint32_t key;
        gpu::GraphicsPipeline* pipeline; // null: it failed, and isn't tried again
    };
    Vector<PipelineEntry> pipelines_;
    Vector<TextureEntry> textures_;

    gpu::Buffer* vertices_ = nullptr;
    gpu::Buffer* indices_ = nullptr;
    gpu::TransferBuffer* staging_ = nullptr;
    uint32_t vertex_capacity_ = 0, index_capacity_ = 0; // bytes

    // The last draw()'s stream: its geometry follows the clear quad, at these bases.
    Vector<ui::UiCommand> commands_;
    Vector<ui::UiTransform> transforms_;
    Vector<ui::UiFilter> filters_;
    Vector<ui::UiGradient> gradients_;
    // Each clip_mask command's geometry's bounds, in viewport units, in the stream's order: a Set clears only where
    // the masks before it wrote.
    Vector<MaskBounds> mask_bounds_;
    uint32_t vertex_base_ = 0, index_base_ = 0;
    bool sent_ = false;       // the last draw's commands and geometry are held and on the GPU
    bool effects_ = false;    // an operation other than draw
    bool masks_ = false;      // a clip_mask operation
    bool reads_base_ = false; // a composite from layer 0
    float display_pos_[2] = {0, 0};
    float display_size_[2] = {0, 0};

    Surfaces main_;
    gpu::Texture* canvas_ = nullptr;
    uint32_t canvas_width_ = 0, canvas_height_ = 0;
    gpu::Format canvas_format_ = gpu::Format::invalid;
    gpu::Texture* canvas_bound_ = nullptr;
    uint32_t idle_frames_ = 0; // frames shown without effects since the last with them
    bool failed_logged_ = false;
};

} // namespace sonar::render
