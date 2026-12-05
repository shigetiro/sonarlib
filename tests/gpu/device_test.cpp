// SPDX-License-Identifier: GPL-3.0-or-later
// The GPU device, headless on the host's GPU: clears, uploads, copies and readbacks checked to the byte, a triangle
// drawn with the built-in shaders, indirect draws, fences, the descriptors the device refuses, and, on an SDL that
// carries sonarlib's fixes, a command buffer's writes kept while other submits defragment memory and a pipeline cache
// kept from one device for the next. Needs a GPU the sdlgpu backend can use; without one every case fails rather than
// skips.
#include <gpu/device.hpp>
#include <sonar/endian.h>
#include <sonar/hash.h>
#include <sonar/shaders/builtin_shaders.hpp>

#include "sl_test.hpp"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <thread>

namespace gpu = sonar::gpu;

namespace {

gpu::Device* open() {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.debug = true;
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    return device;
}

// Every object the case created was released.
void close(gpu::Device* device) {
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
}

gpu::Texture* make_texture(gpu::Device& device, uint32_t usage, uint32_t width, uint32_t height) {
    gpu::TextureDesc desc{};
    desc.format = gpu::Format::rgba8_unorm;
    desc.usage = usage;
    desc.width = width;
    desc.height = height;
    gpu::Texture* texture = device.create_texture(desc);
    REQUIRE(texture != nullptr);
    return texture;
}

// Submits the command buffer and waits for it.
void finish(gpu::Device& device, gpu::CommandBuffer* cmd) {
    gpu::Fence* fence = device.submit_with_fence(cmd);
    REQUIRE(fence != nullptr);
    CHECK(device.wait(fence));
    CHECK(device.signaled(fence));
    device.release(fence);
}

// Writes bytes into a new upload transfer buffer.
gpu::TransferBuffer* staged(gpu::Device& device, const void* data, uint32_t size) {
    gpu::TransferBuffer* transfer = device.create_transfer_buffer({gpu::TransferUsage::upload, size, "staging"});
    REQUIRE(transfer != nullptr);
    void* mapped = device.map(transfer, false);
    REQUIRE(mapped != nullptr);
    std::memcpy(mapped, data, size);
    device.unmap(transfer);
    return transfer;
}

constexpr uint32_t width = 8;
constexpr uint32_t height = 4;

uint8_t pattern(uint32_t x, uint32_t y, uint32_t channel) {
    return static_cast<uint8_t>((y * width + x) * 4 + channel);
}

} // namespace

TEST_CASE("gpu: device and caps") {
    gpu::Device* device = open();
    const gpu::Caps& caps = device->caps();
    CHECK_EQ(caps.backend, gpu::Backend::sdlgpu);
    CHECK(caps.driver[0] != '\0');
    CHECK(caps.shader_formats != 0);
    CHECK((caps.shader_formats & ~gpu::shader_all) == 0);
    // Gaps SDL_GPU has on every driver are reported, not emulated.
    CHECK(!caps.logic_ops);
    CHECK(!caps.geometry_shaders);
    CHECK(caps.depth_clamp);
    // SDL_GPU declares every renderer feature, the ten SL_RENDER_FEATURE_* bits.
    CHECK_EQ(caps.render_features, 0x3ffu);
    CHECK(device->supports_format(gpu::Format::rgba8_unorm, gpu::TextureType::tex2d,
                                  gpu::texture_sampler | gpu::texture_color_target));
    close(device);
}

TEST_CASE("gpu: clear, upload, copy and read back a texture") {
    gpu::Device* device = open();
    gpu::Texture* target = make_texture(*device, gpu::texture_color_target | gpu::texture_sampler, width, height);
    gpu::Texture* image = make_texture(*device, gpu::texture_sampler, width, height);
    CHECK_EQ(device->texture_desc(image).width, width);
    CHECK_EQ(device->texture_desc(image).depth_or_layers, 1u);
    CHECK_EQ(device->texture_desc(image).mip_levels, 1u);

    uint8_t texels[width * height * 4];
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
            for (uint32_t c = 0; c < 4; ++c)
                texels[(y * width + x) * 4 + c] = pattern(x, y, c);
    gpu::TransferBuffer* transfer = staged(*device, texels, sizeof texels);

    // Clear the target to magenta, upload the pattern, then copy a 3x2 block of the target into the image at (4, 1).
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPassDesc pass{};
    pass.color_count = 1;
    pass.color[0].texture = target;
    pass.color[0].load = gpu::LoadOp::clear;
    pass.color[0].store = gpu::StoreOp::store;
    pass.color[0].clear = {1.0f, 0.0f, 1.0f, 1.0f};
    gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
    REQUIRE(render != nullptr);
    device->end_render_pass(render);
    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    gpu::TextureRegion whole{};
    whole.texture = image;
    whole.width = width;
    whole.height = height;
    CHECK(device->upload(copy, {transfer, 0, 0, 0}, whole, false));
    gpu::TextureRegion block{};
    block.texture = target;
    block.x = 1;
    block.y = 2;
    block.width = 3;
    block.height = 2;
    gpu::TextureLocation at{};
    at.texture = image;
    at.x = 4;
    at.y = 1;
    CHECK(device->copy(copy, block, at, false));
    device->end_copy_pass(copy);
    finish(*device, cmd);

    uint8_t out[width * height * 4];
    std::memset(out, 0xAA, sizeof out);
    REQUIRE_EQ(gpu::read_texture(*device, whole, out, 0), SL_OK);
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x) {
            const bool copied = x >= 4 && x < 7 && y >= 1 && y < 3;
            const uint8_t magenta[4] = {255, 0, 255, 255};
            for (uint32_t c = 0; c < 4; ++c)
                if (out[(y * width + x) * 4 + c] != (copied ? magenta[c] : pattern(x, y, c)))
                    ++wrong;
        }
    CHECK_EQ(wrong, 0u);

    // A sub-region into rows wider than it: the bytes past each row are left alone.
    gpu::TextureRegion corner{};
    corner.texture = target;
    corner.x = 6;
    corner.y = 3;
    corner.width = 2;
    corner.height = 1;
    uint8_t row[12];
    std::memset(row, 0x11, sizeof row);
    REQUIRE_EQ(gpu::read_texture(*device, corner, row, sizeof row), SL_OK);
    const uint8_t expected[12] = {255, 0, 255, 255, 255, 0, 255, 255, 0x11, 0x11, 0x11, 0x11};
    CHECK_EQ(std::memcmp(row, expected, sizeof row), 0);

    device->release(transfer);
    device->release(image);
    device->release(target);
    close(device);
}

TEST_CASE("gpu: a blit from a block-compressed texture decodes it") {
    gpu::Device* device = open();
    if (!device->caps().texture_bc || !device->caps().blit_compressed) {
        std::fprintf(stderr, "  skipped: the device samples no BC1 texture, or its blit takes none\n");
        close(device);
        return;
    }
    // Two BC1 blocks side by side. The first: red and green, four colors (its first endpoint the greater), its
    // texels the two by turns. The second: blue and white, three colors and a clear one (its first endpoint the
    // smaller), its first row blue, white and two clear texels, the rest the two by turns.
    const uint8_t blocks[16] = {0x00, 0xF8, 0xE0, 0x07, 0x44, 0x11, 0x44, 0x11,
                                0x1F, 0x00, 0xFF, 0xFF, 0xF4, 0x11, 0x44, 0x11};
    const uint8_t colors[5][4] = {
        {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 255, 255}, {0, 0, 0, 0}};
    const auto expected = [&](uint32_t x, uint32_t y) -> const uint8_t* {
        const uint32_t turn = (x + y) & 1;
        if (x < 4)
            return colors[turn];
        return y == 0 && x >= 6 ? colors[4] : colors[2 + turn];
    };
    gpu::TextureDesc desc{};
    desc.format = gpu::Format::bc1_unorm;
    desc.usage = gpu::texture_sampler;
    desc.width = width;
    desc.height = height;
    gpu::Texture* image = device->create_texture(desc);
    REQUIRE(image != nullptr);
    gpu::Texture* target = make_texture(*device, gpu::texture_color_target | gpu::texture_sampler, width, height);
    gpu::TransferBuffer* transfer = staged(*device, blocks, sizeof blocks);

    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    CHECK(device->upload(copy, {transfer, 0, 0, 0}, {image, 0, 0, 0, 0, 0, width, height, 1}, false));
    device->end_copy_pass(copy);
    gpu::BlitDesc blit{};
    blit.source = {image, 0, 0, 0, 0, 0, width, height, 1};
    blit.destination = {target, 0, 0, 0, 0, 0, width, height, 1};
    blit.filter = gpu::Filter::nearest;
    blit.load = gpu::LoadOp::dont_care;
    CHECK(device->blit(cmd, blit));
    finish(*device, cmd);

    uint8_t out[width * height * 4];
    std::memset(out, 0xAA, sizeof out);
    REQUIRE_EQ(gpu::read_texture(*device, {target, 0, 0, 0, 0, 0, width, height, 1}, out, 0), SL_OK);
    uint32_t wrong = 0;
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
            wrong += std::memcmp(&out[(y * width + x) * 4], expected(x, y), 4) != 0 ? 1u : 0u;
    CHECK_EQ(wrong, 0u);

    device->release(transfer);
    device->release(image);
    device->release(target);
    close(device);
}

TEST_CASE("gpu: a multisampled target resolves into a single-sampled one") {
    gpu::Device* device = open();
    CHECK(device->supports_samples(gpu::Format::rgba8_unorm, 1));
    CHECK(!device->supports_samples(gpu::Format::rgba8_unorm, 3));
    // Vulkan, D3D12 and Metal all draw 4 samples to RGBA8.
    REQUIRE(device->supports_samples(gpu::Format::rgba8_unorm, 4));
    gpu::TextureDesc desc{};
    desc.format = gpu::Format::rgba8_unorm;
    desc.usage = gpu::texture_color_target;
    desc.width = width;
    desc.height = height;
    desc.samples = 4;
    gpu::Texture* samples = device->create_texture(desc);
    REQUIRE(samples != nullptr);
    gpu::Texture* resolved = make_texture(*device, gpu::texture_color_target | gpu::texture_sampler, width, height);

    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPassDesc pass{};
    pass.color_count = 1;
    pass.color[0] = {samples, 0,    0,   gpu::LoadOp::clear, gpu::StoreOp::store, {0.0f, 1.0f, 0.0f, 1.0f},
                     nullptr, true, true};
    CHECK(device->begin_render_pass(cmd, pass) == nullptr); // cycles a resolve texture it has not
    pass.color[0].store = gpu::StoreOp::resolve;
    CHECK(device->begin_render_pass(cmd, pass) == nullptr); // resolves into nothing
    pass.color[0].resolve = resolved;
    gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
    REQUIRE(render != nullptr);
    device->end_render_pass(render);
    finish(*device, cmd);

    uint8_t out[width * height * 4];
    gpu::TextureRegion whole{};
    whole.texture = resolved;
    whole.width = width;
    whole.height = height;
    REQUIRE_EQ(gpu::read_texture(*device, whole, out, 0), SL_OK);
    for (uint32_t i = 0; i < width * height; ++i) {
        CHECK_EQ(out[i * 4 + 0], 0);
        CHECK_EQ(out[i * 4 + 1], 255);
        CHECK_EQ(out[i * 4 + 3], 255);
    }
    whole.texture = samples;
    CHECK_EQ(gpu::read_texture(*device, whole, out, 0), SL_ERROR_INVALID_ARGUMENT); // not readable

    device->release(resolved);
    device->release(samples);
    close(device);
}

namespace {

struct Vertex {
    float position[3];
    float color[4];
};

// Twice the signed area of the triangle (a, b, p): positive when p lies left of the edge from a to b.
float edge(const float* a, const float* b, float px, float py) {
    return (b[0] - a[0]) * (py - a[1]) - (b[1] - a[1]) * (px - a[0]);
}

} // namespace

TEST_CASE("gpu: draw a triangle with the built-in shaders") {
    gpu::Device* device = open();
    constexpr uint32_t size = 32;
    gpu::Texture* target = make_texture(*device, gpu::texture_color_target, size, size);

    const sl_shader_blob_set* vertex_set = sl_shader_blob_library_find(&sonar::builtin_shaders, "transform.vert");
    const sl_shader_blob_set* fragment_set = sl_shader_blob_library_find(&sonar::builtin_shaders, "vertex_color.frag");
    REQUIRE(vertex_set != nullptr);
    REQUIRE(fragment_set != nullptr);
    gpu::Shader* vertex = gpu::create_shader(*device, *vertex_set);
    gpu::Shader* fragment = gpu::create_shader(*device, *fragment_set);
    REQUIRE(vertex != nullptr);
    REQUIRE(fragment != nullptr);
    // The stages come from the sets: swapped, the pipeline is refused.
    gpu::GraphicsPipelineDesc desc{};
    desc.vertex = fragment;
    desc.fragment = vertex;
    desc.vertex_layout.buffers[0] = {sizeof(Vertex), false};
    desc.vertex_layout.buffer_count = 1;
    desc.vertex_layout.attributes[0] = {0, 0, gpu::VertexFormat::float3, 0};
    desc.vertex_layout.attributes[1] = {1, 0, gpu::VertexFormat::float4, sizeof(float) * 3};
    desc.vertex_layout.attribute_count = 2;
    desc.color_targets[0].format = gpu::Format::rgba8_unorm;
    desc.color_target_count = 1;
    desc.debug_name = "triangle";
    CHECK(device->create_pipeline(desc) == nullptr);
    desc.vertex = vertex;
    desc.fragment = fragment;
    gpu::GraphicsPipeline* pipeline = device->create_pipeline(desc);
    REQUIRE(pipeline != nullptr);

    // A red, a green and a blue corner in model space. The transform shrinks the triangle and moves it off the
    // centre, so a transform the shader ignored shows.
    const Vertex vertices[3] = {
        {{-1.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f, 1.0f}},
        {{1.0f, -1.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 1.0f}},
        {{-1.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 1.0f}},
    };
    constexpr float scale = 0.75f, move_x = 0.125f, move_y = -0.0625f;
    // Column by column: element (row r, column c) at c * 4 + r.
    const float clip_from_model[16] = {scale, 0, 0, 0, 0, scale, 0, 0, 0, 0, 1, 0, move_x, move_y, 0, 1};
    gpu::Buffer* buffer = device->create_buffer({gpu::buffer_vertex, sizeof vertices, "triangle"});
    REQUIRE(buffer != nullptr);
    gpu::TransferBuffer* transfer = staged(*device, vertices, sizeof vertices);

    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    CHECK(device->upload(copy, transfer, 0, {buffer, 0, sizeof vertices}, false));
    device->end_copy_pass(copy);
    gpu::RenderPassDesc pass{};
    pass.color_count = 1;
    pass.color[0].texture = target;
    pass.color[0].load = gpu::LoadOp::clear;
    pass.color[0].store = gpu::StoreOp::store;
    pass.color[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
    gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
    REQUIRE(render != nullptr);
    device->bind_pipeline(render, pipeline);
    const gpu::BufferBinding binding = {buffer, 0};
    device->bind_vertex_buffers(render, 0, &binding, 1);
    device->push_uniforms(cmd, gpu::ShaderStage::vertex, 0, clip_from_model, sizeof clip_from_model);
    device->draw(render, 3, 1, 0, 0);
    device->end_render_pass(render);
    finish(*device, cmd);

    uint8_t out[size * size * 4];
    gpu::TextureRegion whole{};
    whole.texture = target;
    whole.width = size;
    whole.height = size;
    REQUIRE_EQ(gpu::read_texture(*device, whole, out, 0), SL_OK);

    // Each pixel centre against the transformed triangle, in clip space with y up and row 0 at the top. Outside: the
    // clear color, exactly. Inside: the corners' colors weighted by the centre's barycentric coordinates, to within
    // the rounding to 8 bits. Centres within a hundredth of a pixel of an edge are not checked.
    float corners[3][2];
    for (int i = 0; i < 3; ++i) {
        corners[i][0] = vertices[i].position[0] * scale + move_x;
        corners[i][1] = vertices[i].position[1] * scale + move_y;
    }
    const float area = edge(corners[0], corners[1], corners[2][0], corners[2][1]);
    constexpr float pixel = 2.0f / size;
    uint32_t inside = 0, outside = 0, wrong = 0;
    for (uint32_t y = 0; y < size; ++y)
        for (uint32_t x = 0; x < size; ++x) {
            const float px = (static_cast<float>(x) + 0.5f) * pixel - 1.0f;
            const float py = 1.0f - (static_cast<float>(y) + 0.5f) * pixel;
            const float w[3] = {edge(corners[1], corners[2], px, py) / area,
                                edge(corners[2], corners[0], px, py) / area,
                                edge(corners[0], corners[1], px, py) / area};
            bool near_edge = false, in = true;
            for (int i = 0; i < 3; ++i) {
                // The distance to the edge facing corner i is its weight times that corner's height over it.
                const float* a = corners[(i + 1) % 3];
                const float* b = corners[(i + 2) % 3];
                const float height_over = std::fabs(area) / std::hypot(b[0] - a[0], b[1] - a[1]);
                near_edge = near_edge || std::fabs(w[i]) * height_over < 0.01f * pixel;
                in = in && w[i] > 0.0f;
            }
            if (near_edge)
                continue;
            const uint8_t* texel = out + (y * size + x) * 4;
            if (!in) {
                ++outside;
                if (texel[0] != 0 || texel[1] != 0 || texel[2] != 0 || texel[3] != 255)
                    ++wrong;
                continue;
            }
            ++inside;
            for (uint32_t c = 0; c < 3; ++c) {
                const float expected =
                    255.0f * (w[0] * vertices[0].color[c] + w[1] * vertices[1].color[c] + w[2] * vertices[2].color[c]);
                if (std::fabs(static_cast<float>(texel[c]) - expected) > 1.5f)
                    ++wrong;
            }
            if (texel[3] != 255)
                ++wrong;
        }
    CHECK_EQ(wrong, 0u);
    // The triangle covers 0.75 squared, halved, of the target's 4 square units: about 7 parts in 100.
    CHECK(inside > size * size / 20);
    CHECK(outside > size * size / 2);

    device->release(transfer);
    device->release(buffer);
    device->release(pipeline);
    device->release(fragment);
    device->release(vertex);
    device->release(target);
    close(device);
}

// Draws whose arguments are in a buffer: two unindexed and two indexed, each a triangle of
// its own color in a quadrant of its own.
TEST_CASE("gpu: indirect draws") {
    gpu::Device* device = open();
    constexpr uint32_t size = 32;
    gpu::Texture* target = make_texture(*device, gpu::texture_color_target, size, size);
    gpu::Shader* vertex =
        gpu::create_shader(*device, *sl_shader_blob_library_find(&sonar::builtin_shaders, "transform.vert"));
    gpu::Shader* fragment =
        gpu::create_shader(*device, *sl_shader_blob_library_find(&sonar::builtin_shaders, "vertex_color.frag"));
    REQUIRE(vertex != nullptr);
    REQUIRE(fragment != nullptr);
    gpu::GraphicsPipelineDesc desc{};
    desc.vertex = vertex;
    desc.fragment = fragment;
    desc.vertex_layout.buffers[0] = {sizeof(Vertex), false};
    desc.vertex_layout.buffer_count = 1;
    desc.vertex_layout.attributes[0] = {0, 0, gpu::VertexFormat::float3, 0};
    desc.vertex_layout.attributes[1] = {1, 0, gpu::VertexFormat::float4, sizeof(float) * 3};
    desc.vertex_layout.attribute_count = 2;
    desc.color_targets[0].format = gpu::Format::rgba8_unorm;
    desc.color_target_count = 1;
    desc.debug_name = "indirect";
    gpu::GraphicsPipeline* pipeline = device->create_pipeline(desc);
    REQUIRE(pipeline != nullptr);

    // A triangle about each quadrant's centre: the top left red, the top right green, the bottom left blue and the
    // bottom right white, in clip space with y up.
    constexpr float centres[4][2] = {{-0.5f, 0.5f}, {0.5f, 0.5f}, {-0.5f, -0.5f}, {0.5f, -0.5f}};
    constexpr float colors[4][4] = {{1, 0, 0, 1}, {0, 1, 0, 1}, {0, 0, 1, 1}, {1, 1, 1, 1}};
    Vertex vertices[12];
    for (uint32_t t = 0; t < 4; ++t) {
        const float x = centres[t][0], y = centres[t][1];
        const float corners[3][2] = {{x - 0.4f, y - 0.4f}, {x + 0.4f, y - 0.4f}, {x, y + 0.4f}};
        for (uint32_t i = 0; i < 3; ++i)
            vertices[t * 3 + i] = {{corners[i][0], corners[i][1], 0.0f},
                                   {colors[t][0], colors[t][1], colors[t][2], colors[t][3]}};
    }
    const uint16_t indices[4] = {0, 1, 2, 0}; // the last pads the upload to 4 bytes
    // Two unindexed draws, of vertices 0 to 2 and 3 to 5, then from offset 32 two indexed ones, of the three indices
    // from vertices 6 and 9.
    struct Commands {
        gpu::IndirectDraw draws[2];
        gpu::IndexedIndirectDraw indexed[2];
    };
    static_assert(offsetof(Commands, indexed) == 32);
    const Commands commands{{{3, 1, 0, 0}, {3, 1, 3, 0}}, {{3, 1, 0, 6, 0}, {3, 1, 0, 9, 0}}};
    const float clip_from_model[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    gpu::Buffer* vertex_buffer = device->create_buffer({gpu::buffer_vertex, sizeof vertices, "triangles"});
    gpu::Buffer* index_buffer = device->create_buffer({gpu::buffer_index, sizeof indices, "indices"});
    gpu::Buffer* command_buffer = device->create_buffer({gpu::buffer_indirect, sizeof commands, "commands"});
    REQUIRE(vertex_buffer != nullptr);
    REQUIRE(index_buffer != nullptr);
    REQUIRE(command_buffer != nullptr);
    gpu::TransferBuffer* transfers[3] = {staged(*device, vertices, sizeof vertices),
                                         staged(*device, indices, sizeof indices),
                                         staged(*device, &commands, sizeof commands)};

    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    CHECK(device->upload(copy, transfers[0], 0, {vertex_buffer, 0, sizeof vertices}, false));
    CHECK(device->upload(copy, transfers[1], 0, {index_buffer, 0, sizeof indices}, false));
    CHECK(device->upload(copy, transfers[2], 0, {command_buffer, 0, sizeof commands}, false));
    device->end_copy_pass(copy);
    gpu::RenderPassDesc pass{};
    pass.color_count = 1;
    pass.color[0].texture = target;
    pass.color[0].load = gpu::LoadOp::clear;
    pass.color[0].store = gpu::StoreOp::store;
    pass.color[0].clear = {0.0f, 0.0f, 0.0f, 1.0f};
    gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
    REQUIRE(render != nullptr);
    device->bind_pipeline(render, pipeline);
    const gpu::BufferBinding binding = {vertex_buffer, 0};
    device->bind_vertex_buffers(render, 0, &binding, 1);
    device->bind_index_buffer(render, {index_buffer, 0}, gpu::IndexSize::u16);
    device->push_uniforms(cmd, gpu::ShaderStage::vertex, 0, clip_from_model, sizeof clip_from_model);
    device->draw_indirect(render, command_buffer, 0, 2);
    device->draw_indexed_indirect(render, command_buffer, offsetof(Commands, indexed), 2);
    device->end_render_pass(render);
    finish(*device, cmd);

    uint8_t out[size * size * 4];
    gpu::TextureRegion whole{};
    whole.texture = target;
    whole.width = size;
    whole.height = size;
    REQUIRE_EQ(gpu::read_texture(*device, whole, out, 0), SL_OK);
    // Each triangle's centre, row 0 at the top, then the target's centre, which no triangle covers.
    const auto at = [&](uint32_t x, uint32_t y) { return out + (y * size + x) * 4; };
    for (uint32_t t = 0; t < 4; ++t) {
        const uint8_t* texel = at(t % 2 ? size * 3 / 4 : size / 4, t < 2 ? size / 4 : size * 3 / 4);
        for (uint32_t c = 0; c < 4; ++c)
            CHECK_EQ(texel[c], static_cast<uint8_t>(colors[t][c] * 255.0f));
    }
    const uint8_t* centre = at(size / 2, size / 2);
    CHECK_EQ(centre[0], 0);
    CHECK_EQ(centre[1], 0);
    CHECK_EQ(centre[2], 0);
    CHECK_EQ(centre[3], 255);

    for (gpu::TransferBuffer* transfer : transfers)
        device->release(transfer);
    device->release(command_buffer);
    device->release(index_buffer);
    device->release(vertex_buffer);
    device->release(pipeline);
    device->release(fragment);
    device->release(vertex);
    device->release(target);
    close(device);
}

TEST_CASE("gpu: upload, copy and read back a buffer") {
    gpu::Device* device = open();
    gpu::Buffer* a = device->create_buffer({gpu::buffer_vertex, 256, "a"});
    gpu::Buffer* b = device->create_buffer({gpu::buffer_index | gpu::buffer_graphics_storage, 128, "b"});
    REQUIRE(a != nullptr);
    REQUIRE(b != nullptr);
    CHECK_EQ(device->buffer_desc(a).size, 256u);
    CHECK(device->buffer_desc(a).debug_name == nullptr);

    uint8_t bytes[256];
    for (uint32_t i = 0; i < 256; ++i)
        bytes[i] = static_cast<uint8_t>(i * 7 + 3);
    gpu::TransferBuffer* transfer = staged(*device, bytes, sizeof bytes);
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    CHECK(device->upload(copy, transfer, 0, {a, 0, 256}, false));
    // b: bytes 64..127 of a at offset 32, then the transfer's last 32 bytes at offset 0.
    CHECK(device->copy(copy, {a, 64, 64}, b, 32, false));
    CHECK(device->upload(copy, transfer, 224, {b, 0, 32}, false));
    device->end_copy_pass(copy);
    finish(*device, cmd);

    uint8_t out[256];
    REQUIRE_EQ(gpu::read_buffer(*device, {a, 0, 256}, out), SL_OK);
    CHECK_EQ(std::memcmp(out, bytes, 256), 0);
    REQUIRE_EQ(gpu::read_buffer(*device, {b, 0, 96}, out), SL_OK);
    CHECK_EQ(std::memcmp(out, bytes + 224, 32), 0);
    CHECK_EQ(std::memcmp(out + 32, bytes + 64, 64), 0);
    // An offset read.
    REQUIRE_EQ(gpu::read_buffer(*device, {a, 200, 8}, out), SL_OK);
    CHECK_EQ(std::memcmp(out, bytes + 200, 8), 0);

    device->release(transfer);
    device->release(b);
    device->release(a);
    close(device);
}

TEST_CASE("gpu: fences") {
    gpu::Device* device = open();
    gpu::Fence* fences[3]{};
    for (gpu::Fence*& fence : fences) {
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        fence = device->submit_with_fence(cmd);
        REQUIRE(fence != nullptr);
    }
    CHECK_EQ(device->live_objects(), 3u);
    CHECK(device->wait(fences, 3, false));
    CHECK(device->wait(fences, 3, true));
    for (gpu::Fence* fence : fences) {
        CHECK(device->signaled(fence));
        device->release(fence);
    }
    device->release(static_cast<gpu::Fence*>(nullptr));
    // A cancelled command buffer sends nothing; a plain submit needs no fence.
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    device->cancel(cmd);
    cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    CHECK(device->submit(cmd));
    CHECK(device->wait_idle());
    close(device);
}

TEST_CASE("gpu: bad descriptors are refused") {
    gpu::Device* device = open();

    CHECK(device->create_buffer({0, 16, "no usage"}) == nullptr);
    CHECK(device->create_buffer({gpu::buffer_vertex, 0, "empty"}) == nullptr);
    CHECK(device->create_buffer({0x100, 16, "unknown usage"}) == nullptr);
    CHECK(device->create_transfer_buffer({gpu::TransferUsage::upload, 0, "empty"}) == nullptr);
    CHECK(device->create_transfer_buffer({static_cast<gpu::TransferUsage>(9), 16, "bad usage"}) == nullptr);

    gpu::TextureDesc good{};
    good.format = gpu::Format::rgba8_unorm;
    good.usage = gpu::texture_sampler;
    good.width = 4;
    good.height = 4;
    gpu::TextureDesc bad = good;
    bad.format = gpu::Format::invalid;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.usage = 0;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.width = 0;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.mip_levels = 4; // a 4x4 texture has 3
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.samples = 3;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.type = gpu::TextureType::cube;
    bad.depth_or_layers = 4;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.depth_or_layers = 2; // a 2D texture with layers
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.usage = gpu::texture_color_target | gpu::texture_depth_target;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.format = gpu::Format::d32_float; // a depth format without depth target usage
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.type = gpu::TextureType::tex2d_array; // a depth array past SDL's 255 layers
    bad.format = gpu::Format::d16_unorm;
    bad.usage = gpu::texture_depth_target | gpu::texture_sampler;
    bad.mip_levels = 1;
    bad.depth_or_layers = 256;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.format = gpu::Format::bc1_unorm;
    bad.usage = gpu::texture_color_target;
    CHECK(device->create_texture(bad) == nullptr);
    bad = good;
    bad.type = static_cast<gpu::TextureType>(9);
    CHECK(device->create_texture(bad) == nullptr);

    gpu::SamplerDesc sampler{};
    sampler.min_lod = 2.0f;
    sampler.max_lod = 1.0f;
    CHECK(device->create_sampler(sampler) == nullptr);
    sampler = gpu::SamplerDesc{};
    sampler.max_anisotropy = 32.0f;
    CHECK(device->create_sampler(sampler) == nullptr);
    sampler = gpu::SamplerDesc{};
    sampler.address_u = static_cast<gpu::AddressMode>(7);
    CHECK(device->create_sampler(sampler) == nullptr);
    sampler = gpu::SamplerDesc{};
    gpu::Sampler* fine = device->create_sampler(sampler);
    CHECK(fine != nullptr);
    device->release(fine);

    gpu::ShaderDesc shader{};
    shader.format = device->caps().shader_formats & (0u - device->caps().shader_formats); // its lowest bit
    CHECK(device->create_shader(shader) == nullptr);                                      // no code
    const uint32_t word = 0x07230203; // SPIR-V's magic number, as some bytes to pass
    shader.code = &word;
    shader.code_size = sizeof word;
    shader.format = gpu::shader_all & ~device->caps().shader_formats;
    if (shader.format != 0)
        CHECK(device->create_shader(shader) == nullptr); // a format the device does not take
    shader.format = gpu::shader_spirv | gpu::shader_msl; // two formats
    CHECK(device->create_shader(shader) == nullptr);
    // A compiled shader's set with only a source format, which the sdlgpu backend does not take, and one with no
    // blobs.
    const sl_shader_blob glsl = {SL_SHADER_BLOB_GLSL, "main", reinterpret_cast<const uint8_t*>("void main() {}"), 14};
    sl_shader_blob_set set = {"glsl_only.vert", SL_SHADER_BLOB_VERTEX, {0, 0, 0, 0, 0, 0, {0, 0, 0}, 0}, &glsl, 1};
    CHECK(gpu::create_shader(*device, set) == nullptr);
    set.blob_count = 0;
    CHECK(gpu::create_shader(*device, set) == nullptr);

    gpu::GraphicsPipelineDesc pipeline{};
    CHECK(device->create_pipeline(pipeline) == nullptr); // no shaders

    // Passes and copies with bad attachments and regions.
    gpu::Texture* sampled = make_texture(*device, gpu::texture_sampler, 4, 4);
    gpu::Texture* target = make_texture(*device, gpu::texture_color_target, 4, 4);
    gpu::Texture* small = make_texture(*device, gpu::texture_color_target, 2, 2);
    gpu::Buffer* buffer = device->create_buffer({gpu::buffer_vertex, 64, nullptr});
    REQUIRE(buffer != nullptr);
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPassDesc pass{};
    CHECK(device->begin_render_pass(cmd, pass) == nullptr); // no attachments
    pass.color_count = 1;
    pass.color[0].texture = sampled; // no color target usage
    CHECK(device->begin_render_pass(cmd, pass) == nullptr);
    pass.color[0].texture = target;
    pass.color[0].mip_level = 1;
    CHECK(device->begin_render_pass(cmd, pass) == nullptr);
    pass.color[0].mip_level = 0;
    pass.color[0].cycle = true; // cycling needs a clear
    CHECK(device->begin_render_pass(cmd, pass) == nullptr);
    pass.color[0].cycle = false;
    pass.color_count = 2;
    pass.color[1].texture = small; // a different size
    CHECK(device->begin_render_pass(cmd, pass) == nullptr);
    CHECK(device->begin_render_pass(nullptr, pass) == nullptr);

    gpu::CopyPass* copy = device->begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    gpu::TransferBuffer* up = device->create_transfer_buffer({gpu::TransferUsage::upload, 64, nullptr});
    gpu::TransferBuffer* down = device->create_transfer_buffer({gpu::TransferUsage::download, 64, nullptr});
    REQUIRE(up != nullptr);
    REQUIRE(down != nullptr);
    gpu::TextureRegion region{};
    region.texture = sampled;
    region.width = 4;
    region.height = 4;
    CHECK(device->upload(copy, {up, 0, 0, 0}, region, false));
    CHECK(!device->upload(copy, {down, 0, 0, 0}, region, false)); // not an upload buffer
    CHECK(!device->upload(copy, {up, 4, 0, 0}, region, false));   // past the transfer buffer's end
    CHECK(!device->upload(copy, {up, 0, 2, 0}, region, false));   // rows shorter than the region
    region.x = 1;
    CHECK(!device->upload(copy, {up, 0, 0, 0}, region, false)); // past the texture's edge
    region.x = 0;
    region.layer = 1;
    CHECK(!device->upload(copy, {up, 0, 0, 0}, region, false));
    region.layer = 0;
    region.width = 0;
    CHECK(!device->upload(copy, {up, 0, 0, 0}, region, false));
    region.width = 4;
    CHECK(!device->download(copy, region, {up, 0, 0, 0})); // not a download buffer
    CHECK(!device->upload(copy, up, 8, {buffer, 0, 64}, false));
    CHECK(!device->upload(copy, up, 0, {buffer, 32, 64}, false));
    CHECK(!device->copy(copy, {buffer, 0, 32}, buffer, 16, false)); // overlapping
    CHECK(device->copy(copy, {buffer, 0, 32}, buffer, 32, false));
    gpu::TextureLocation at{};
    at.texture = sampled; // the same level and layer
    CHECK(!device->copy(copy, region, at, false));
    at.texture = small;
    CHECK(!device->copy(copy, region, at, false)); // past the destination's edge
    CHECK(!device->upload(nullptr, up, 0, {buffer, 0, 16}, false));
    device->end_copy_pass(copy);
    device->cancel(cmd);

    // Readbacks of nothing, or of what lies outside the object.
    uint8_t out[64];
    region.width = 5;
    CHECK_EQ(gpu::read_texture(*device, region, out, 0), SL_ERROR_INVALID_ARGUMENT);
    region.width = 4;
    CHECK_EQ(gpu::read_texture(*device, region, out, 8), SL_ERROR_INVALID_ARGUMENT); // rows too short
    CHECK_EQ(gpu::read_texture(*device, region, nullptr, 0), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(gpu::read_buffer(*device, {buffer, 60, 8}, out), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(gpu::read_buffer(*device, {buffer, 0, 0}, out), SL_ERROR_INVALID_ARGUMENT);

    // A window the device has not claimed.
    int not_a_window = 0;
    CHECK_EQ(device->present_modes(&not_a_window), 0u);
    CHECK(!device->set_present_mode(&not_a_window, gpu::present_vsync));
    CHECK(!device->set_frames_in_flight(0));
    CHECK(!device->set_frames_in_flight(4));
    CHECK(device->set_frames_in_flight(2));

    device->release(up);
    device->release(down);
    device->release(buffer);
    device->release(small);
    device->release(target);
    device->release(sampled);
    close(device);
}

TEST_CASE("gpu: two devices, one after the other and at once") {
    gpu::Device* first = open();
    gpu::Device* second = open();
    gpu::Texture* texture = make_texture(*second, gpu::texture_color_target, 1, 1);
    CHECK_EQ(first->live_objects(), 0u);
    CHECK_EQ(second->live_objects(), 1u);
    second->release(texture);
    close(first);
    close(second);
    close(open());
}

// NVIDIA's Vulkan driver sets its compiler up on a device's first compile, unsafely from two threads; the backend
// compiles one pipeline alone as it makes the device (prime_compiler() in src/gpu/sdlgpu/sdlgpu_device.cpp). A new
// device's first pipelines are made here from many threads at once, each a compute shader no cache holds, and each
// pipeline then writes its own value. Without the primer the driver crashed on such a start only now and then.
TEST_CASE("gpu: a new device's first pipelines, made on many threads at once, each work") {
    // `glslc -O --target-env=vulkan1.0` of:
    //     #version 450
    //     layout(local_size_x = 1) in;
    //     layout(std430, set = 1, binding = 0) writeonly buffer Out { uint value; } result;
    //     void main() { result.value = 0x5eed5eedu; }
    // with its constant at word 85.
    static constexpr uint32_t spirv[] = {
        0x07230203, 0x00010000, 0x000d000b, 0x00000012, 0x00000000, 0x00020011, 0x00000001, 0x0006000b, 0x00000001,
        0x4c534c47, 0x6474732e, 0x3035342e, 0x00000000, 0x0003000e, 0x00000000, 0x00000001, 0x0005000f, 0x00000005,
        0x00000004, 0x6e69616d, 0x00000000, 0x00060010, 0x00000004, 0x00000011, 0x00000001, 0x00000001, 0x00000001,
        0x00030047, 0x00000007, 0x00000003, 0x00040048, 0x00000007, 0x00000000, 0x00000019, 0x00050048, 0x00000007,
        0x00000000, 0x00000023, 0x00000000, 0x00030047, 0x00000009, 0x00000019, 0x00040047, 0x00000009, 0x00000021,
        0x00000000, 0x00040047, 0x00000009, 0x00000022, 0x00000001, 0x00040047, 0x00000011, 0x0000000b, 0x00000019,
        0x00020013, 0x00000002, 0x00030021, 0x00000003, 0x00000002, 0x00040015, 0x00000006, 0x00000020, 0x00000000,
        0x0003001e, 0x00000007, 0x00000006, 0x00040020, 0x00000008, 0x00000002, 0x00000007, 0x0004003b, 0x00000008,
        0x00000009, 0x00000002, 0x00040015, 0x0000000a, 0x00000020, 0x00000001, 0x0004002b, 0x0000000a, 0x0000000b,
        0x00000000, 0x0004002b, 0x00000006, 0x0000000c, 0x5eed5eed, 0x00040020, 0x0000000d, 0x00000002, 0x00000006,
        0x00040017, 0x0000000f, 0x00000006, 0x00000003, 0x0004002b, 0x00000006, 0x00000010, 0x00000001, 0x0006002c,
        0x0000000f, 0x00000011, 0x00000010, 0x00000010, 0x00000010, 0x00050036, 0x00000002, 0x00000004, 0x00000000,
        0x00000003, 0x000200f8, 0x00000005, 0x00050041, 0x0000000d, 0x0000000e, 0x00000009, 0x0000000b, 0x0003003e,
        0x0000000e, 0x0000000c, 0x000100fd, 0x00010038,
    };
    constexpr size_t constant = 85;
    REQUIRE_EQ(spirv[constant], 0x5eed5eedu);
    constexpr uint32_t threads = 16;
    constexpr uint32_t per_thread = 2;
    constexpr uint32_t count = threads * per_thread;
    gpu::Device* device = open();
    if (!(device->caps().shader_formats & gpu::shader_spirv)) {
        close(device);
        return;
    }
    // Values no earlier run had, so the driver compiles every pipeline.
    const uint64_t run = static_cast<uint64_t>(std::chrono::steady_clock::now().time_since_epoch().count());
    uint32_t values[count];
    for (uint32_t i = 0; i < count; ++i)
        values[i] = static_cast<uint32_t>(sl_hash_xxh3(&run, sizeof run, i));
    gpu::ComputePipeline* pipelines[count] = {};
    std::atomic<uint32_t> waiting{threads};
    std::thread workers[threads];
    for (uint32_t t = 0; t < threads; ++t)
        workers[t] = std::thread([&, t] {
            // Every thread starts at once.
            waiting.fetch_sub(1, std::memory_order_acq_rel);
            while (waiting.load(std::memory_order_acquire) != 0)
                std::this_thread::yield();
            for (uint32_t k = 0; k < per_thread; ++k) {
                const uint32_t i = t * per_thread + k;
                uint32_t code[std::size(spirv)];
                std::memcpy(code, spirv, sizeof code);
                code[constant] = values[i];
                gpu::ComputePipelineDesc desc{};
                desc.format = gpu::shader_spirv;
                desc.code = code;
                desc.code_size = sizeof code;
                desc.write_storage_buffers = 1;
                desc.threads_x = desc.threads_y = desc.threads_z = 1;
                pipelines[i] = device->create_compute_pipeline(desc);
            }
        });
    for (std::thread& worker : workers)
        worker.join();
    for (uint32_t i = 0; i < count; ++i)
        REQUIRE(pipelines[i] != nullptr);
    CHECK_EQ(device->pipelines_created(), count);

    gpu::Buffer* buffers[count] = {};
    for (gpu::Buffer*& buffer : buffers) {
        buffer = device->create_buffer({gpu::buffer_compute_write, 4, "value"});
        REQUIRE(buffer != nullptr);
    }
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    for (uint32_t i = 0; i < count; ++i) {
        const gpu::WriteBufferBinding binding{buffers[i], false};
        gpu::ComputePass* pass = device->begin_compute_pass(cmd, &binding, 1);
        REQUIRE(pass != nullptr);
        device->bind_pipeline(pass, pipelines[i]);
        device->dispatch(pass, 1, 1, 1);
        device->end_compute_pass(pass);
    }
    finish(*device, cmd);
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t value = 0;
        REQUIRE_EQ(gpu::read_buffer(*device, {buffers[i], 0, 4}, &value), SL_OK);
        CHECK_EQ(value, values[i]);
        device->release(buffers[i]);
        device->release(pipelines[i]);
    }
    close(device);
}

// SDL's Vulkan backend defragments its memory inside a submit: it moves a block's resources to new memory, copies
// their contents there and re-points their handles. sonarlib's SDL fix 0003 (third_party/sdl3/patches) lets it do so
// only while no other command buffer is being recorded. Without it, another command buffer's submit moves targets a
// command buffer still being recorded has cleared, and the clears land in the old memory: the targets read back
// without them. An installed SDL lacks the fix, so the case is built only on SDL built from source.
#if SONAR_TEST_SDL3_FIXES
TEST_CASE("gpu: a command buffer being recorded keeps its writes through other submits") {
    gpu::Device* device = open();
    auto clear = [&](gpu::CommandBuffer* cmd, gpu::Texture* target, float value) {
        gpu::RenderPassDesc pass{};
        pass.color_count = 1;
        pass.color[0].texture = target;
        pass.color[0].load = gpu::LoadOp::clear;
        pass.color[0].store = gpu::StoreOp::store;
        pass.color[0].clear = {value, value, value, 1.0f};
        gpu::RenderPass* render = device->begin_render_pass(cmd, pass);
        REQUIRE(render != nullptr);
        device->end_render_pass(render);
    };
    auto submit_others = [&] {
        for (int i = 0; i < 16; ++i) {
            gpu::CommandBuffer* other = device->acquire_command_buffer();
            REQUIRE(other != nullptr);
            finish(*device, other);
        }
    };

    // Small targets side by side in one block of memory, cleared to black. Releasing every other one leaves holes in
    // the block, so the next new block marks it for defragmentation.
    constexpr uint32_t side = 64;
    constexpr uint32_t count = 8;
    gpu::Texture* targets[count];
    for (gpu::Texture*& target : targets)
        target = make_texture(*device, gpu::texture_color_target | gpu::texture_sampler, side, side);
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    for (uint32_t i = 0; i < count; i += 2)
        clear(cmd, targets[i], 0.0f);
    finish(*device, cmd);
    for (uint32_t i = 1; i < count; i += 2) {
        device->release(targets[i]);
        targets[i] = nullptr;
    }
    CHECK(device->wait_idle());
    submit_others(); // blocks the device marked before are defragmented now

    // Clear the kept targets to white in a command buffer that stays open while others are submitted. A buffer
    // larger than any block needs a new one, which marks the fragmented blocks; each submit may then move one.
    gpu::CommandBuffer* open_cmd = device->acquire_command_buffer();
    REQUIRE(open_cmd != nullptr);
    for (uint32_t i = 0; i < count; i += 2)
        clear(open_cmd, targets[i], 1.0f);
    gpu::Buffer* large = device->create_buffer({gpu::buffer_vertex, 20u << 20, "large"});
    REQUIRE(large != nullptr);
    submit_others();
    finish(*device, open_cmd);

    uint32_t lost = 0;
    static uint8_t out[side * side * 4];
    for (uint32_t i = 0; i < count; i += 2) {
        gpu::TextureRegion whole{};
        whole.texture = targets[i];
        whole.width = side;
        whole.height = side;
        std::memset(out, 0, sizeof out);
        REQUIRE_EQ(gpu::read_texture(*device, whole, out, 0), SL_OK);
        for (const uint8_t byte : out)
            if (byte != 255) {
                ++lost;
                break;
            }
    }
    CHECK_EQ(lost, 0u);

    device->release(large);
    for (gpu::Texture* target : targets)
        if (target)
            device->release(target);
    close(device);
}
#endif

// sonarlib's SDL patch 0004 (third_party/sdl3/patches) gives a Vulkan device asked for one a pipeline cache: every
// pipeline it makes goes through it, its data is copied out, and a later device made with that data and its identity
// takes it, while one given another GPU's or driver's leaves it out. Without the patch, as on an installed SDL, a
// device asked for one is made as before and reports none.
namespace {

// Makes and releases the triangle's pipeline, from the built-in shaders.
bool make_triangle_pipeline(gpu::Device& device) {
    const sl_shader_blob_set* vertex_set = sl_shader_blob_library_find(&sonar::builtin_shaders, "transform.vert");
    const sl_shader_blob_set* fragment_set = sl_shader_blob_library_find(&sonar::builtin_shaders, "vertex_color.frag");
    REQUIRE(vertex_set != nullptr);
    REQUIRE(fragment_set != nullptr);
    gpu::Shader* vertex = gpu::create_shader(device, *vertex_set);
    gpu::Shader* fragment = gpu::create_shader(device, *fragment_set);
    REQUIRE(vertex != nullptr);
    REQUIRE(fragment != nullptr);
    gpu::GraphicsPipelineDesc desc{};
    desc.vertex = vertex;
    desc.fragment = fragment;
    desc.vertex_layout.buffers[0] = {sizeof(Vertex), false};
    desc.vertex_layout.buffer_count = 1;
    desc.vertex_layout.attributes[0] = {0, 0, gpu::VertexFormat::float3, 0};
    desc.vertex_layout.attributes[1] = {1, 0, gpu::VertexFormat::float4, sizeof(float) * 3};
    desc.vertex_layout.attribute_count = 2;
    desc.color_targets[0].format = gpu::Format::rgba8_unorm;
    desc.color_target_count = 1;
    desc.debug_name = "cached triangle";
    gpu::GraphicsPipeline* pipeline = device.create_pipeline(desc);
    const bool made = pipeline != nullptr;
    if (pipeline)
        device.release(pipeline);
    device.release(fragment);
    device.release(vertex);
    return made;
}

gpu::Device* open_cached(const sonar::ByteBuffer* data, const gpu::PipelineCacheId* id) {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.debug = true;
    desc.pipeline_cache = true;
    if (data) {
        desc.pipeline_cache_data = data->data();
        desc.pipeline_cache_size = data->size();
        desc.pipeline_cache_id = id;
    }
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    return device;
}

} // namespace

TEST_CASE("gpu: a pipeline cache keeps a device's pipelines for the next device") {
    gpu::Device* device = open_cached(nullptr, nullptr);
    gpu::PipelineCacheId id{};
    bool used = true;
    sonar::ByteBuffer data;
#if SONAR_TEST_PIPELINE_CACHE
    const bool vulkan = std::strcmp(device->caps().driver, "vulkan") == 0;
    CHECK_EQ(device->caps().pipeline_cache, vulkan);
    if (!vulkan) {
        // Only the Vulkan backend has one so far.
        CHECK(!device->pipeline_cache_id(id, used));
        close(device);
        return;
    }
    REQUIRE(device->pipeline_cache_id(id, used));
    CHECK_EQ(id.format, gpu::pipeline_cache_vulkan);
    CHECK(!used);
    // A new device's cache holds nothing: the pipeline the backend compiles alone on NVIDIA's driver, new to each
    // device, is kept out of it, so two new devices' data are the same.
    REQUIRE(device->pipeline_cache_data(data));
    close(device);
    device = open_cached(nullptr, nullptr);
    sonar::ByteBuffer empty;
    REQUIRE(device->pipeline_cache_data(empty));
    CHECK_EQ(empty.size(), data.size());
    CHECK(std::memcmp(empty.data(), data.data(), data.size()) == 0);
    const uint32_t before = device->pipelines_created();
    REQUIRE(make_triangle_pipeline(*device));
    CHECK_EQ(device->pipelines_created(), before + 1);
    REQUIRE(device->pipeline_cache_data(data));
    // Vulkan's own header, 32 bytes, names the device that wrote it, and the pipeline follows it.
    REQUIRE(data.size() > 32);
    CHECK_EQ(sl_load_le32(data.data() + 8), id.vendor);
    CHECK_EQ(sl_load_le32(data.data() + 12), id.device);
    CHECK(std::memcmp(data.data() + 16, id.cache_uuid, 16) == 0);
    close(device);

    // The next device takes the data, and its cache holds the pipeline made again.
    device = open_cached(&data, &id);
    gpu::PipelineCacheId again{};
    REQUIRE(device->pipeline_cache_id(again, used));
    CHECK(used);
    CHECK(std::memcmp(&again, &id, sizeof id) == 0);
    REQUIRE(make_triangle_pipeline(*device));
    sonar::ByteBuffer kept;
    REQUIRE(device->pipeline_cache_data(kept));
    CHECK(kept.size() > 32);
    close(device);

    // Data of another driver version, or with another GPU's header, is left out: the device starts empty.
    gpu::PipelineCacheId other = id;
    other.driver_version += 1;
    device = open_cached(&data, &other);
    REQUIRE(device->pipeline_cache_id(again, used));
    CHECK(!used);
    REQUIRE(make_triangle_pipeline(*device));
    close(device);
    sonar::ByteBuffer foreign;
    REQUIRE(foreign.assign(data.data(), data.size()));
    sl_store_le32(foreign.data() + 12, id.device ^ 1u);
    device = open_cached(&foreign, &id);
    REQUIRE(device->pipeline_cache_id(again, used));
    CHECK(!used);
    REQUIRE(make_triangle_pipeline(*device));
    close(device);
#else
    CHECK(!device->caps().pipeline_cache);
    CHECK(!device->pipeline_cache_id(id, used));
    CHECK(!used);
    REQUIRE(data.assign("x", 1));
    CHECK(!device->pipeline_cache_data(data));
    CHECK(data.empty());
    // Pipelines are made as without the option.
    const uint32_t before = device->pipelines_created();
    REQUIRE(make_triangle_pipeline(*device));
    CHECK_EQ(device->pipelines_created(), before + 1);
    close(device);
#endif
}
