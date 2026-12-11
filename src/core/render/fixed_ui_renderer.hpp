// SPDX-License-Identifier: GPL-3.0-or-later
// Fixed-function RmlUi overlay renderer (ui/draw.hpp) on top of sonar::gpu::FixedDriver.
//
// Keeps the full sonarlib RmlUi overlay (online login/server menus, settings, saves, players, HUD, toasts, and
// controller on-screen keyboard) working on legacy consoles without FBOs or shaders (Dreamcast PowerVR2, PSP pspgl,
// GameCube/Wii opengx, 3DS picaGL, PS2 ps2gl, PS Vita vitaGL, and desktop OpenGL 1.2 compatibility contexts).
//
// Memory & performance:
//   - On low-VRAM consoles (caps.prefer_16bit_textures), glyph atlases and UI textures are automatically quantized
//     from RGBA8 to RGBA4444 (halving VRAM footprint while preserving smooth glyph anti-aliasing).
//   - Gradients (linear, radial, conic) are evaluated per-vertex on the CPU so zero fragment shaders are required.
//   - FBO-only effects (offscreen layers, blur/drop-shadow composites, stencil clip masks) degrade gracefully without
//     allocating any offscreen render targets.
//
// Main thread only, like the overlay.
#pragma once

#include "ui/draw.hpp"

#include <gpu/fixed_driver.hpp>

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::render {

class FixedUiRenderer final : public ui::Renderer {
  public:
    explicit FixedUiRenderer(gpu::FixedDriver& driver) : driver_(driver) {}
    FixedUiRenderer(const FixedUiRenderer&) = delete;
    FixedUiRenderer& operator=(const FixedUiRenderer&) = delete;
    ~FixedUiRenderer();

    // Creates the 1x1 white texture used for untextured / gradient draws.
    bool init();

    // ui::Renderer overrides.
    void texture_update(const ui::UiTexture& texture) override;
    void texture_destroy(uint64_t id) override;
    void draw(const ui::UiDrawData& data) override;

    // Draws the latest UiDrawData straight onto the current backbuffer over the 3D scene.
    void draw_over(uint32_t target_width, uint32_t target_height);

    // Telemetry for tests.
    uint32_t texture_count() const { return static_cast<uint32_t>(textures_.size()); }
    uint32_t command_count() const { return static_cast<uint32_t>(commands_.size()); }
    uint64_t draw_calls() const { return draw_calls_; }

  private:
    struct TextureEntry {
        uint64_t id = 0;
        uint32_t handle = 0;
        uint32_t width = 0;
        uint32_t height = 0;
        gpu::FixedTexFormat format = gpu::FixedTexFormat::rgba8;
    };

    TextureEntry* find(uint64_t id);
    static void pack_rgba8_to_rgba4444(const uint8_t* rgba, uint32_t width, uint32_t height, uint32_t src_stride_px,
                                       uint32_t x, uint32_t y, uint16_t* out);
    static uint32_t eval_gradient(const ui::UiGradient& g, float u, float v, uint32_t base_color);

    gpu::FixedDriver& driver_;
    uint32_t white_tex_ = 0;
    Vector<TextureEntry> textures_;
    Vector<uint16_t> scratch_16_;
    Vector<uint8_t> scratch_32_;

    Vector<gpu::FixedVertex> vertices_;
    Vector<uint16_t> indices_;
    Vector<ui::UiCommand> commands_;
    Vector<ui::UiTransform> transforms_;
    Vector<ui::UiGradient> gradients_;
    float display_pos_[2] = {0.0f, 0.0f};
    float display_size_[2] = {0.0f, 0.0f};
    bool has_stream_ = false;
    uint64_t draw_calls_ = 0;
};

} // namespace sonar::render
