// SPDX-License-Identifier: GPL-3.0-or-later
// The timestamp tool's layer (tools/gpu_timestamps/layer.c) under a real device. The
// test runs with VK_INSTANCE_LAYERS naming the layer and GPU_TIMESTAMPS_OUT naming its rows' file: it names its
// thread, clears a target in each of several command buffers it submits and waits for, destroys the device, and reads
// the rows back; then it runs a child that does the same and ends with _Exit, its device never destroyed, as the
// port's runs end (gpu_timestamps_exit.cpp). Linux and Vulkan only; the device is the host's GPU, as in every gpu
// test.
#include <gpu/device.hpp>

#include "sl_test.hpp"

#include <pthread.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace gpu = sonar::gpu;

namespace {

constexpr int submits = 8;
constexpr const char* thread_name = "sl-timestamps";

struct Row {
    uint64_t seq, cpu_begin, gpu_start, gpu_end, cpu_record;
    std::string thread;
};

std::vector<Row> read_rows(const char* path) {
    std::vector<Row> rows;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        Row row;
        std::string extra;
        REQUIRE(static_cast<bool>(fields >> row.seq >> row.cpu_begin >> row.gpu_start >> row.gpu_end >>
                                  row.cpu_record >> row.thread));
        CHECK(!(fields >> extra)); // six fields, no more
        rows.push_back(row);
    }
    return rows;
}

void check_rows(const std::vector<Row>& rows, const char* thread) {
    std::set<uint64_t> seqs;
    int named = 0;
    for (const Row& row : rows) {
        CHECK(row.gpu_start > 0);
        CHECK(row.gpu_end >= row.gpu_start);
        CHECK(row.gpu_end - row.gpu_start < UINT64_C(100000000));
        CHECK(row.cpu_begin > 0);
        CHECK(seqs.insert(row.seq).second); // one row a command buffer
        named += row.thread == thread;
    }
    // SDL_GPU may submit command buffers of its own, as at the device's creation, on this thread too.
    CHECK(named >= submits);
    CHECK_EQ(static_cast<int>(rows.size()), static_cast<int>(seqs.size()));
}

} // namespace

TEST_CASE("gpu_timestamps: each submitted command buffer is a row from its named thread, its end after its start") {
    const char* path = std::getenv("GPU_TIMESTAMPS_OUT");
    REQUIRE(path != nullptr);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(path).parent_path(), ec);
    std::filesystem::remove(path, ec);
    REQUIRE_EQ(pthread_setname_np(pthread_self(), thread_name), 0);

    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.driver = "vulkan";
    desc.debug = true; // where the validation layer is installed, it sits below this one and checks its commands
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    gpu::TextureDesc texture{};
    texture.format = gpu::Format::rgba8_unorm;
    texture.usage = gpu::texture_color_target;
    texture.width = 64;
    texture.height = 64;
    gpu::Texture* target = device->create_texture(texture);
    REQUIRE(target != nullptr);
    for (int i = 0; i < submits; ++i) {
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        gpu::RenderPassDesc pass{};
        pass.color_count = 1;
        pass.color[0].texture = target;
        pass.color[0].load = gpu::LoadOp::clear;
        pass.color[0].store = gpu::StoreOp::store;
        pass.color[0].clear = {0.25f * static_cast<float>(i % 4), 0.0f, 1.0f, 1.0f};
        gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
        REQUIRE(render != nullptr);
        device->end_render_pass(render);
        gpu::Fence* fence = device->submit_with_fence(cmd);
        REQUIRE(fence != nullptr);
        CHECK(device->wait(fence));
        device->release(fence);
    }
    device->release(target);
    device->destroy(); // the layer reads every slot still unread and flushes its file

    check_rows(read_rows(path), thread_name);
}

TEST_CASE("gpu_timestamps: a program that ends with _Exit after its waits loses no row") {
    const char* out = std::getenv("GPU_TIMESTAMPS_OUT");
    REQUIRE(out != nullptr);
    const std::filesystem::path path = std::filesystem::path(out).parent_path() / "exit_rows";
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::filesystem::remove(path, ec);
    // Each row is read after the wait that follows its submit and flushed then: none waits for the device's destroy.
    const std::string command = "GPU_TIMESTAMPS_OUT='" + path.string() + "' '" SL_TEST_TIMESTAMPS_EXIT "'";
    REQUIRE_EQ(std::system(command.c_str()), 0);
    check_rows(read_rows(path.c_str()), "sl-ts-exit");
}
