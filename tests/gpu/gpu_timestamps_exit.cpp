// SPDX-License-Identifier: GPL-3.0-or-later
// The timestamp layer test's child (gpu_timestamps_test.cpp): a program that ends as the port's runs do. It names
// its thread, clears a target in each of several command buffers it submits and waits for, and ends with _Exit,
// its device never destroyed, so the layer's rows are those it read and flushed after each wait. Exits 0 when
// every submit and wait succeeded, 1 otherwise.
#include <gpu/device.hpp>

#include <pthread.h>

#include <cstdio>
#include <cstdlib>

namespace gpu = sonar::gpu;

int main() {
    constexpr int submits = 8; // the test's count
    if (pthread_setname_np(pthread_self(), "sl-ts-exit") != 0)
        std::_Exit(1);
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.driver = "vulkan";
    gpu::Device* device = nullptr;
    if (gpu::create_device(desc, &device) != SL_OK)
        std::_Exit(1);
    gpu::TextureDesc texture{};
    texture.format = gpu::Format::rgba8_unorm;
    texture.usage = gpu::texture_color_target;
    texture.width = 64;
    texture.height = 64;
    gpu::Texture* target = device->create_texture(texture);
    if (target == nullptr)
        std::_Exit(1);
    for (int i = 0; i < submits; ++i) {
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        if (cmd == nullptr)
            std::_Exit(1);
        gpu::RenderPassDesc pass{};
        pass.color_count = 1;
        pass.color[0].texture = target;
        pass.color[0].load = gpu::LoadOp::clear;
        pass.color[0].store = gpu::StoreOp::store;
        pass.color[0].clear = {0.25f * static_cast<float>(i % 4), 0.0f, 1.0f, 1.0f};
        gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
        if (render == nullptr)
            std::_Exit(1);
        device->end_render_pass(render);
        gpu::Fence* fence = device->submit_with_fence(cmd);
        if (fence == nullptr || !device->wait(fence))
            std::_Exit(1);
        device->release(fence);
    }
    std::fflush(stderr);
    std::_Exit(0); // no destroy, no exit handlers: what the layer has not flushed is lost
}
