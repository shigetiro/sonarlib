// The overlay's GPU renderer (ui/draw.hpp): keeps the overlay's textures and geometry on a device and draws them
// over each window's swapchain image, after the letterboxed main target, at the window's own resolution. The GPU
// sink makes one on its device and attaches it to the overlay and to the window system.
//
// Geometry. draw() copies the commands and uploads the vertices and indices at once, in a command buffer of its
// own; each later draw_over() draws them, until the next draw(). So a port that calls sl_ui_frame before
// sl_window_present shows the overlay of the same frame, and every window presenting through the device shows it,
// scaled from the overlay's viewport to the window's pixels.
//
// Textures. RGBA8, sampled with linear filtering and clamped edges. An update uploads only its rectangle, after
// every draw already submitted; a destroyed texture is released, which the device defers until the GPU is done.
//
// Memory. Buffers grow to the largest frame's geometry, in powers of two, and are kept; a frame whose geometry
// fits and that updates no texture allocates nothing; a texture update allocates its staging. Main thread, like the
// overlay.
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
    // Draws the last draw()'s geometry into target, loading what it holds. Commands whose texture is unknown are
    // skipped, and so is everything when making a pipeline for the target's format failed.
    void draw_over(gpu::CommandBuffer* cmd, gpu::Texture* target, uint32_t width, uint32_t height) override;

    // For tests: textures held, and commands the last draw() kept.
    uint32_t texture_count() const { return static_cast<uint32_t>(textures_.size()); }
    uint32_t command_count() const { return static_cast<uint32_t>(commands_.size()); }

  private:
    struct TextureEntry {
        uint64_t id;
        gpu::Texture* texture;
        uint32_t width, height;
    };

    TextureEntry* find(uint64_t id);
    gpu::GraphicsPipeline* pipeline(gpu::Format format);
    // Makes the buffers hold at least these many bytes. False when they cannot.
    bool reserve(uint32_t vertex_bytes, uint32_t index_bytes);
    // Logs the message the first time only.
    void fail(const char* message);

    gpu::Device& device_;
    gpu::Shader* vertex_shader_ = nullptr;
    gpu::Shader* fragment_shader_ = nullptr;
    gpu::Sampler* sampler_ = nullptr;
    gpu::GraphicsPipeline* pipelines_[static_cast<uint32_t>(gpu::Format::count)] = {};
    bool pipeline_failed_[static_cast<uint32_t>(gpu::Format::count)] = {};
    Vector<TextureEntry> textures_;

    gpu::Buffer* vertices_ = nullptr;
    gpu::Buffer* indices_ = nullptr;
    gpu::TransferBuffer* staging_ = nullptr;
    uint32_t vertex_capacity_ = 0, index_capacity_ = 0; // bytes
    Vector<ui::UiCommand> commands_;
    float display_pos_[2] = {0, 0};
    float display_size_[2] = {0, 0};
    bool failed_logged_ = false;
};

} // namespace sonar::render
