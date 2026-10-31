#include "runtime/swapchain_target.hpp"

#include <gpu/device.hpp>

#include <sonar/base/log.h>

namespace sonar {
namespace {

constexpr const char* log_module = "window";

uint32_t to_swap(uint32_t present_modes) {
    uint32_t swap = 0;
    if (present_modes & gpu::present_vsync)
        swap |= Pacer::swap_fifo;
    if (present_modes & gpu::present_mailbox)
        swap |= Pacer::swap_mailbox;
    if (present_modes & gpu::present_immediate)
        swap |= Pacer::swap_immediate;
    return swap;
}

uint32_t to_present(uint32_t swap) {
    switch (swap) {
    case Pacer::swap_fifo: return gpu::present_vsync;
    case Pacer::swap_mailbox: return gpu::present_mailbox;
    case Pacer::swap_immediate: return gpu::present_immediate;
    default: return 0;
    }
}

} // namespace

sl_result SwapchainTarget::attach(gpu::Device& device, void* native_window) {
    detach();
    if (!native_window)
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_result result = device.claim_window(native_window);
    if (result != SL_OK)
        return result;
    device_ = &device;
    window_ = native_window;
    modes_ = to_swap(device.present_modes(native_window));
    return SL_OK;
}

void SwapchainTarget::detach() {
    if (!device_)
        return;
    device_->release_window(window_);
    device_ = nullptr;
    window_ = nullptr;
    modes_ = 0;
}

bool SwapchainTarget::set_swap(uint32_t swap) {
    const uint32_t mode = to_present(swap);
    return device_ && mode && device_->set_present_mode(window_, mode);
}

bool SwapchainTarget::present() {
    if (!device_)
        return false;
    gpu::CommandBuffer* cmd = device_->acquire_command_buffer();
    if (!cmd)
        return false;
    gpu::Texture* image = nullptr;
    if (!device_->acquire_swapchain_texture(cmd, window_, true, &image, nullptr, nullptr)) {
        device_->cancel(cmd);
        return false;
    }
    if (image) {
        gpu::RenderPassDesc pass{};
        pass.color_count = 1;
        pass.color[0].texture = image;
        pass.color[0].load = gpu::LoadOp::clear;
        pass.color[0].store = gpu::StoreOp::store;
        pass.color[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
        if (gpu::RenderPass* rp = device_->begin_render_pass(cmd, pass))
            device_->end_render_pass(rp);
        else
            SL_WARN(log_module, "cannot clear the swapchain image");
    }
    return device_->submit(cmd);
}

} // namespace sonar
