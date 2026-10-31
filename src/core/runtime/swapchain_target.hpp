// A window's GPU swapchain as a present target (runtime/pacer.hpp): what a window presents through once a GPU
// device takes it (WindowSystem::set_gpu_device). Until the render module (M2) draws into it, each present clears
// the image to black.
//
// Swap modes are the device's present modes: Pacer::swap_fifo is present_vsync, swap_mailbox is present_mailbox and
// swap_immediate is present_immediate. Main thread.
#pragma once

#include "runtime/pacer.hpp"

#include <sonar/sonar.h>

#include <cstdint>

namespace sonar::gpu {
class Device;
} // namespace sonar::gpu

namespace sonar {

class SwapchainTarget final : public PresentTarget {
  public:
    SwapchainTarget() = default;
    SwapchainTarget(const SwapchainTarget&) = delete;
    SwapchainTarget& operator=(const SwapchainTarget&) = delete;
    ~SwapchainTarget() override { detach(); }

    // Claims the platform's native window for a swapchain on the device, which must outlive the attachment. The
    // device's errors: SL_ERROR_UNSUPPORTED when it cannot present to the window.
    sl_result attach(gpu::Device& device, void* native_window);
    // Releases the swapchain. Before the window or the device is destroyed.
    void detach();
    bool attached() const { return device_ != nullptr; }
    gpu::Device* device() const { return device_; }

    uint32_t swap_modes() const override { return modes_; }
    bool set_swap(uint32_t swap) override;
    // Waits for a free image, clears it and presents it. With no image to draw (a minimized window) it presents
    // nothing and succeeds.
    bool present() override;

  private:
    gpu::Device* device_ = nullptr;
    void* window_ = nullptr;
    uint32_t modes_ = 0;
};

} // namespace sonar
