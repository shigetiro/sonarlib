// A window's GPU swapchain as a present target (runtime/pacer.hpp): what a window presents through once a GPU
// device takes it (WindowSystem::set_gpu_device). Each present shows an image, the GPU sink's main target, scaled
// to fit the window with black bars, or black while it has none; then an overlay, the in-game UI, drawn over the
// whole window at its own resolution. The overlay may draw the image itself, through the GPU sink's post chain.
//
// A virtual window (SL_WINDOW_VIRTUAL) has no platform window to claim: attach_offscreen gives it an image of its
// own on the device instead, which each present draws the same way and read_pixels reads back. It presents
// immediately: nothing waits for a display.
//
// Swap modes are the device's present modes: Pacer::swap_fifo is present_vsync, swap_mailbox is present_mailbox and
// swap_immediate is present_immediate. Main thread.
#pragma once

#include "runtime/pacer.hpp"

#include <sonar/sonar.h>

#include <cstdint>

namespace sonar::gpu {
class Device;
struct CommandBuffer;
struct Texture;
} // namespace sonar::gpu

namespace sonar {

// Where an image of src_width x src_height lands, scaled to fit a window of dst_width x dst_height with its
// aspect ratio kept and centered: the black bars are the rest. Zero sizes give an empty rectangle.
struct Letterbox {
    uint32_t x, y, width, height;
};
Letterbox letterbox(uint32_t src_width, uint32_t src_height, uint32_t dst_width, uint32_t dst_height);

// What a swapchain draws over its image each present, and may draw the image with. Main thread.
class SwapchainOverlay {
  public:
    // A present begins drawing into a swapchain image: draw_image, when the target has an image, and draw_over
    // follow, then submitted always.
    virtual void begin_draw() {}
    // Records drawing image letterboxed into target, a swapchain image of width x height pixels, with the bars
    // black, in cmd, which presents it. False to leave it to the swapchain, which blits it with linear filtering.
    virtual bool draw_image(gpu::CommandBuffer* cmd, gpu::Texture* image, gpu::Texture* target, uint32_t width,
                            uint32_t height) {
        (void)cmd;
        (void)image;
        (void)target;
        (void)width;
        (void)height;
        return false;
    }
    // Records drawing into target, a swapchain image of width x height pixels that holds the letterboxed image,
    // in cmd, which presents it. Draws nothing to leave the image as it is.
    virtual void draw_over(gpu::CommandBuffer* cmd, gpu::Texture* target, uint32_t width, uint32_t height) = 0;
    // After the present's draw_over: whether its cmd was submitted. Follows each begin_draw.
    virtual void submitted(bool ok) { (void)ok; }

  protected:
    ~SwapchainOverlay() = default;
};

class SwapchainTarget final : public PresentTarget {
  public:
    SwapchainTarget() = default;
    SwapchainTarget(const SwapchainTarget&) = delete;
    SwapchainTarget& operator=(const SwapchainTarget&) = delete;
    ~SwapchainTarget() override { detach(); }

    // Claims the platform's native window for a swapchain on the device, which must outlive the attachment. The
    // device's errors: SL_ERROR_UNSUPPORTED when it cannot present to the window.
    sl_result attach(gpu::Device& device, void* native_window);
    // Makes an image of width x height pixels on the device to present into, for a virtual window.
    // SL_ERROR_OUT_OF_MEMORY when the device cannot make it.
    sl_result attach_offscreen(gpu::Device& device, uint32_t width, uint32_t height);
    // Makes the offscreen image again at width x height pixels: nothing is presented into it yet, as after
    // attach_offscreen, and what set_image set stays. SL_ERROR_OUT_OF_MEMORY, the old image kept as it was, when
    // the device cannot make it; SL_ERROR_INVALID_ARGUMENT with no offscreen image.
    sl_result resize_offscreen(uint32_t width, uint32_t height);
    // Releases the swapchain. Before the window or the device is destroyed.
    void detach();
    bool attached() const { return device_ != nullptr; }
    gpu::Device* device() const { return device_; }
    // The image each present shows: a texture of the attached device with sampler usage, which must outlive its
    // use here. Null: black. The overlay, when not null, draws over it and must outlive its use too. Detaching
    // clears both.
    void set_image(gpu::Texture* image, SwapchainOverlay* overlay = nullptr) {
        image_ = image;
        overlay_ = overlay;
    }

    uint32_t swap_modes() const override { return modes_; }
    bool set_swap(uint32_t swap) override;
    // Waits for a free swapchain image, draws the image into it, letterboxed, then the overlay, and presents it.
    // With no swapchain image to draw (a minimized window) it presents nothing and succeeds.
    bool present() override;
    // The offscreen image as read_texture reads it, into out with rows row_bytes apart: false when there is no
    // offscreen image or nothing was presented into it since it was made, or the read fails.
    bool read_pixels(void* out, uint32_t row_bytes);

  private:
    // An offscreen image of width x height pixels on the device; null when it cannot make one.
    static gpu::Texture* create_offscreen(gpu::Device& device, uint32_t width, uint32_t height);
    // Draws the image letterboxed into target, of width x height, then the overlay.
    void draw(gpu::CommandBuffer* cmd, gpu::Texture* target, uint32_t width, uint32_t height);

    gpu::Device* device_ = nullptr;
    void* window_ = nullptr;            // null for an offscreen image
    gpu::Texture* offscreen_ = nullptr; // attach_offscreen's
    bool drawn_ = false;                // a present drew into offscreen_
    gpu::Texture* image_ = nullptr;
    SwapchainOverlay* overlay_ = nullptr;
    uint32_t modes_ = 0;
};

} // namespace sonar
