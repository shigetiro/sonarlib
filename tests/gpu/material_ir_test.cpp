// SPDX-License-Identifier: GPL-3.0-or-later
// The material IR's programs drawn on the device: every operation at each scalar kind through the harness,
// frag_coord, front_facing, NaN compares, the exact flag, the fusing probe, derivatives, sampling, discard, loops, the
// vertex stage, bindings, depth and early tests, and shadow textures. SPIR-V on Vulkan; registered again on Linux as
// gpu_material_ir_lavapipe, which fails unless the device is llvmpipe. Needs a GPU the sdlgpu backend can use; without
// one every case fails rather than skips.
#include <gpu/device.hpp>
#include <material_ir/spirv.hpp>

#include "programs.hpp"
#include "sl_test.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>

namespace gpu = sonar::gpu;
using namespace sonar::material_ir;
using namespace sonar::material_ir::test;

static_assert(max_textures == gpu::max_sampler_bindings);
static_assert(max_uniform_buffers == gpu::max_uniform_slots);
static_assert(max_target + 1 == gpu::max_color_targets);

namespace {

// ---- The device -----------------------------------------------------------------------------------------------------

gpu::Device* open() {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.shader_formats = gpu::shader_spirv;
    desc.driver = "vulkan";
    desc.debug = true;
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    static bool printed = false;
    if (!printed) {
        std::printf("device: %s\n", device->caps().device_name);
        printed = true;
    }
    // gpu_material_ir_lavapipe: the device must be the one asked for, so a missing ICD fails instead of skipping.
    const char* wanted = std::getenv("SONAR_GPU_TEST_DEVICE");
    if (wanted != nullptr && wanted[0] != '\0') {
        REQUIRE(std::strstr(device->caps().device_name, wanted) != nullptr);
    }
    return device;
}

// Every object the case created was released.
void close(gpu::Device* device) {
    CHECK_EQ(device->live_objects(), 0u);
    device->destroy();
}

// Submits the command buffer and waits for it.
void finish(gpu::Device& device, gpu::CommandBuffer* cmd) {
    gpu::Fence* fence = device.submit_with_fence(cmd);
    REQUIRE(fence != nullptr);
    CHECK(device.wait(fence));
    device.release(fence);
}

// ---- Programs and pipelines -----------------------------------------------------------------------------------------

Listed scene(const char* name) {
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        if (std::strcmp(listed.kind, "scene") == 0 && std::strcmp(listed.name, name) == 0) {
            return listed;
        }
    }
    std::printf("no scene %s\n", name);
    REQUIRE(false);
    return {};
}

gpu::Shader* compile(gpu::Device& device, const Listed& listed) {
    Program program;
    Error error{};
    const sl_result made = make(listed, &program, &error);
    if (made != SL_OK) {
        std::printf("%s: %s at instruction %u operand %u\n", listed.name, describe(error.code), error.instruction,
                    error.operand);
    }
    REQUIRE_EQ(made, SL_OK);
    Spirv spirv;
    REQUIRE_EQ(write_spirv(program, &spirv), SL_OK);
    gpu::ShaderDesc desc{};
    desc.stage = listed.stage == Stage::vertex ? gpu::ShaderStage::vertex : gpu::ShaderStage::fragment;
    desc.format = gpu::shader_spirv;
    desc.code = spirv.words.data();
    desc.code_size = spirv.words.size() * sizeof(uint32_t);
    desc.entry = "main";
    desc.samplers = spirv.bindings.samplers;
    desc.storage_textures = spirv.bindings.storage_textures;
    desc.storage_buffers = spirv.bindings.storage_buffers;
    desc.uniform_buffers = spirv.bindings.uniform_buffers;
    desc.acceleration_structures = spirv.bindings.acceleration_structures;
    desc.debug_name = listed.name;
    gpu::Shader* shader = device.create_shader(desc);
    if (shader == nullptr) {
        std::printf("%s: the device refused the module\n", listed.name);
    }
    REQUIRE(shader != nullptr);
    return shader;
}

struct Options {
    uint32_t targets = 1;
    gpu::Format format = gpu::Format::r32_uint;
    gpu::Primitive primitive = gpu::Primitive::triangle_list;
    bool depth = false; // a d32_float target, tested
    bool depth_write = false;
    gpu::CompareOp compare = gpu::CompareOp::always;
    bool attributes = false; // the points' two vertex buffers
    uint32_t samples = 1;    // of the targets
    bool clockwise = false;  // the front face's winding
};

gpu::GraphicsPipeline* pipeline(gpu::Device& device, const Listed& vertex, const Listed& fragment,
                                const Options& options) {
    gpu::Shader* vs = compile(device, vertex);
    gpu::Shader* fs = compile(device, fragment);
    gpu::GraphicsPipelineDesc desc{};
    desc.vertex = vs;
    desc.fragment = fs;
    desc.primitive = options.primitive;
    if (options.attributes) {
        desc.vertex_layout.buffers[0] = {8, false};
        desc.vertex_layout.buffers[1] = {4, false};
        desc.vertex_layout.buffer_count = 2;
        desc.vertex_layout.attributes[0] = {0, 0, gpu::VertexFormat::uint2, 0};
        desc.vertex_layout.attributes[1] = {1, 1, gpu::VertexFormat::float1, 0};
        desc.vertex_layout.attribute_count = 2;
    }
    for (uint32_t t = 0; t < options.targets; ++t) {
        desc.color_targets[t].format = options.format;
    }
    desc.color_target_count = options.targets;
    desc.samples = options.samples;
    desc.rasterizer.front_face = options.clockwise ? gpu::FrontFace::clockwise : gpu::FrontFace::counter_clockwise;
    if (options.depth) {
        desc.depth_format = gpu::Format::d32_float;
        desc.depth_stencil.depth_test = true;
        desc.depth_stencil.depth_write = options.depth_write;
        desc.depth_stencil.depth_compare = options.compare;
    }
    desc.debug_name = fragment.name;
    gpu::GraphicsPipeline* made = device.create_pipeline(desc);
    device.release(vs);
    device.release(fs);
    REQUIRE(made != nullptr);
    return made;
}

gpu::GraphicsPipeline* pipeline(gpu::Device& device, const char* vertex, const char* fragment, const Options& options) {
    return pipeline(device, scene(vertex), scene(fragment), options);
}

// ---- Resources ------------------------------------------------------------------------------------------------------

void upload(gpu::Device& device, gpu::Buffer* buffer, const void* data, uint32_t size) {
    gpu::TransferBuffer* transfer = device.create_transfer_buffer({gpu::TransferUsage::upload, size, "staging"});
    REQUIRE(transfer != nullptr);
    void* mapped = device.map(transfer, false);
    REQUIRE(mapped != nullptr);
    std::memcpy(mapped, data, size);
    device.unmap(transfer);
    gpu::CommandBuffer* cmd = device.acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device.begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    CHECK(device.upload(copy, transfer, 0, {buffer, 0, size}, false));
    device.end_copy_pass(copy);
    finish(device, cmd);
    device.release(transfer);
}

gpu::Buffer* buffer(gpu::Device& device, uint32_t usage, const uint32_t* words, uint32_t count) {
    const auto size = static_cast<uint32_t>(count * sizeof(uint32_t));
    gpu::Buffer* made = device.create_buffer({usage, size, "material_ir"});
    REQUIRE(made != nullptr);
    upload(device, made, words, size);
    return made;
}

gpu::Buffer* storage(gpu::Device& device, const uint32_t* words, uint32_t count) {
    return buffer(device, gpu::buffer_graphics_storage, words, count);
}

// Pixel p's words are `words` at p % `count` words, `count` of them.
gpu::Buffer* storage_repeated(gpu::Device& device, const uint32_t* words, uint32_t count) {
    uint32_t data[pixels * 4];
    REQUIRE(count <= 4);
    for (uint32_t p = 0; p < pixels; ++p) {
        std::memcpy(&data[p * count], words, count * sizeof(uint32_t));
    }
    return storage(device, data, pixels * count);
}

// rgba8_unorm, 8 × 8, 4 levels: level 0's texel (x, y) is (x · 32, y · 32, 200, 255), levels 1 to 3 one color each.
gpu::Texture* mip_texture(gpu::Device& device) {
    gpu::TextureDesc desc{};
    desc.type = gpu::TextureType::tex2d;
    desc.format = gpu::Format::rgba8_unorm;
    desc.usage = gpu::texture_sampler;
    desc.width = side;
    desc.height = side;
    desc.mip_levels = 4;
    desc.debug_name = "mips";
    gpu::Texture* texture = device.create_texture(desc);
    REQUIRE(texture != nullptr);
    uint8_t bytes[(64 + 16 + 4 + 1) * 4];
    uint32_t offset = 0;
    for (uint32_t y = 0; y < side; ++y) {
        for (uint32_t x = 0; x < side; ++x) {
            const uint8_t texel[4] = {level0_steps[x], level0_steps[y], level0_blue, level0_alpha};
            std::memcpy(&bytes[offset], texel, 4);
            offset += 4;
        }
    }
    for (uint32_t level = 1; level < 4; ++level) {
        const uint32_t n = side >> level;
        for (uint32_t k = 0; k < n * n; ++k) {
            std::memcpy(&bytes[offset], level_colors[level - 1], 4);
            offset += 4;
        }
    }
    gpu::TransferBuffer* transfer = device.create_transfer_buffer({gpu::TransferUsage::upload, offset, "mips"});
    REQUIRE(transfer != nullptr);
    void* mapped = device.map(transfer, false);
    REQUIRE(mapped != nullptr);
    std::memcpy(mapped, bytes, offset);
    device.unmap(transfer);
    gpu::CommandBuffer* cmd = device.acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::CopyPass* copy = device.begin_copy_pass(cmd);
    REQUIRE(copy != nullptr);
    offset = 0;
    for (uint32_t level = 0; level < 4; ++level) {
        const uint32_t n = side >> level;
        gpu::TextureTransfer source{transfer, offset, 0, 0};
        gpu::TextureRegion region{texture, level, 0, 0, 0, 0, n, n, 1};
        CHECK(device.upload(copy, source, region, false));
        offset += n * n * 4;
    }
    device.end_copy_pass(copy);
    finish(device, cmd);
    device.release(transfer);
    return texture;
}

// Nearest filtering and mips, repeat, every level.
gpu::Sampler* nearest(gpu::Device& device) {
    gpu::SamplerDesc desc{};
    desc.min_filter = gpu::Filter::nearest;
    desc.mag_filter = gpu::Filter::nearest;
    desc.mipmap_mode = gpu::MipmapMode::nearest;
    desc.address_u = gpu::AddressMode::repeat;
    desc.address_v = gpu::AddressMode::repeat;
    desc.address_w = gpu::AddressMode::repeat;
    desc.debug_name = "nearest";
    gpu::Sampler* sampler = device.create_sampler(desc);
    REQUIRE(sampler != nullptr);
    return sampler;
}

// ---- Drawing --------------------------------------------------------------------------------------------------------

struct Push {
    gpu::ShaderStage stage;
    uint32_t slot;
    const uint32_t* data;
    uint32_t size; // bytes
};

struct Draw {
    gpu::GraphicsPipeline* pipeline = nullptr;
    uint32_t vertices = 3, first_vertex = 0;
    gpu::TextureSamplerBinding vertex_sampler{}, fragment_sampler{}; // texture null: none
    gpu::Buffer* vertex_storage = nullptr;
    gpu::Buffer* fragment_storage[2]{};
    uint32_t fragment_storage_count = 0;
    gpu::BufferBinding vertex_buffers[2]{};
    uint32_t vertex_buffer_count = 0;
    Push pushes[4]{};
    uint32_t push_count = 0;
};

using Image = uint32_t[pixels];

// Draws into `count` fresh 8 × 8 targets cleared to 0, and a d32_float target cleared to 1 when `depth`, then reads
// each color target back into out[t].
void render(gpu::Device& device, std::span<const Draw> draws, uint32_t count, gpu::Format format, bool depth,
            Image* out) {
    gpu::Texture* targets[gpu::max_color_targets]{};
    gpu::RenderPassDesc pass_desc{};
    for (uint32_t t = 0; t < count; ++t) {
        gpu::TextureDesc desc{};
        desc.type = gpu::TextureType::tex2d;
        desc.format = format;
        desc.usage = gpu::texture_color_target | gpu::texture_sampler;
        desc.width = side;
        desc.height = side;
        desc.debug_name = "target";
        targets[t] = device.create_texture(desc);
        REQUIRE(targets[t] != nullptr);
        pass_desc.color[t].texture = targets[t];
        pass_desc.color[t].load = gpu::LoadOp::clear;
        pass_desc.color[t].store = gpu::StoreOp::store;
        pass_desc.color[t].clear = {0, 0, 0, 0};
    }
    pass_desc.color_count = count;
    gpu::Texture* depth_target = nullptr;
    if (depth) {
        gpu::TextureDesc desc{};
        desc.type = gpu::TextureType::tex2d;
        desc.format = gpu::Format::d32_float;
        desc.usage = gpu::texture_depth_target;
        desc.width = side;
        desc.height = side;
        desc.debug_name = "depth";
        depth_target = device.create_texture(desc);
        REQUIRE(depth_target != nullptr);
        pass_desc.depth.texture = depth_target;
        pass_desc.depth.load = gpu::LoadOp::clear;
        pass_desc.depth.store = gpu::StoreOp::dont_care;
        pass_desc.depth.stencil_load = gpu::LoadOp::dont_care;
        pass_desc.depth.stencil_store = gpu::StoreOp::dont_care;
        pass_desc.depth.clear_depth = 1;
    }
    gpu::CommandBuffer* cmd = device.acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPass* pass = device.begin_render_pass(cmd, pass_desc);
    REQUIRE(pass != nullptr);
    device.set_viewport(pass, {0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1});
    for (const Draw& draw : draws) {
        device.bind_pipeline(pass, draw.pipeline);
        if (draw.vertex_buffer_count != 0) {
            device.bind_vertex_buffers(pass, 0, draw.vertex_buffers, draw.vertex_buffer_count);
        }
        if (draw.vertex_sampler.texture != nullptr) {
            device.bind_samplers(pass, gpu::ShaderStage::vertex, 0, &draw.vertex_sampler, 1);
        }
        if (draw.fragment_sampler.texture != nullptr) {
            device.bind_samplers(pass, gpu::ShaderStage::fragment, 0, &draw.fragment_sampler, 1);
        }
        if (draw.vertex_storage != nullptr) {
            device.bind_storage_buffers(pass, gpu::ShaderStage::vertex, 0, &draw.vertex_storage, 1);
        }
        if (draw.fragment_storage_count != 0) {
            device.bind_storage_buffers(pass, gpu::ShaderStage::fragment, 0, draw.fragment_storage,
                                        draw.fragment_storage_count);
        }
        for (uint32_t k = 0; k < draw.push_count; ++k) {
            const Push& push = draw.pushes[k];
            device.push_uniforms(cmd, push.stage, push.slot, push.data, push.size);
        }
        device.draw(pass, draw.vertices, 1, draw.first_vertex, 0);
    }
    device.end_render_pass(pass);
    finish(device, cmd);
    for (uint32_t t = 0; t < count; ++t) {
        gpu::TextureRegion region{targets[t], 0, 0, 0, 0, 0, side, side, 1};
        CHECK_EQ(gpu::read_texture(device, region, out[t], 0), SL_OK);
        device.release(targets[t]);
    }
    device.release(depth_target);
}

void render(gpu::Device& device, const Draw& draw, uint32_t count, Image* out,
            gpu::Format format = gpu::Format::r32_uint) {
    render(device, std::span<const Draw>(&draw, 1), count, format, false, out);
}

// ---- Comparing ------------------------------------------------------------------------------------------------------

float as_float(uint32_t word) {
    float f;
    std::memcpy(&f, &word, sizeof f);
    return f;
}

// A float's place in the order of floats, so two floats' distance is the representable steps between them.
int64_t ordered(uint32_t word) {
    const auto magnitude = static_cast<int64_t>(word & 0x7FFFFFFFu);
    return (word & 0x80000000u) != 0 ? -magnitude : magnitude;
}

struct Mismatches {
    const char* name;
    uint32_t count = 0;
    void note(uint32_t p, uint32_t target, uint32_t got, uint32_t expected) {
        if (count < 4) {
            std::printf("%s: pixel %u target %u: 0x%08X, expected 0x%08X\n", name, p, target, got, expected);
        }
        ++count;
    }
    ~Mismatches() { CHECK_EQ(count, 0u); }
};

void expect_exact(const char* name, const Image& image, uint32_t target, const uint32_t* expected) {
    Mismatches m{name};
    for (uint32_t p = 0; p < pixels; ++p) {
        if (image[p] != expected[p]) {
            m.note(p, target, image[p], expected[p]);
        }
    }
}

void expect_all(const char* name, const Image& image, uint32_t target, uint32_t expected) {
    Mismatches m{name};
    for (uint32_t p = 0; p < pixels; ++p) {
        if (image[p] != expected) {
            m.note(p, target, image[p], expected);
        }
    }
}

void expect_near(const char* name, const Image& image, uint32_t target, uint32_t expected, float tolerance) {
    Mismatches m{name};
    for (uint32_t p = 0; p < pixels; ++p) {
        if (!(std::fabs(as_float(image[p]) - as_float(expected)) <= tolerance)) {
            m.note(p, target, image[p], expected);
        }
    }
}

} // namespace

// ---- The harness ----------------------------------------------------------------------------------------------------

TEST_CASE("smallest") {
    gpu::Device* device = open();
    // The operand buffer reads back as uploaded.
    uint32_t words[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        words[p] = 0x5A5A0000u + p;
    }
    gpu::Buffer* operands = storage(*device, words, pixels);
    uint32_t back[pixels]{};
    CHECK_EQ(gpu::read_buffer(*device, {operands, 0, sizeof words}, back), SL_OK);
    CHECK(std::memcmp(back, words, sizeof words) == 0);
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "smallest", {});
    Image out[1];
    render(*device, draw, 1, out);
    expect_all("smallest", out[0], 0, 7);
    device->release(draw.pipeline);
    device->release(operands);
    close(device);
}

TEST_CASE("every_case") {
    gpu::Device* device = open();
    const Listed vertex = scene("triangle");
    uint32_t drawn = 0;
    for (uint32_t n = 0; n < program_count(); ++n) {
        const Listed listed = program(n);
        if (std::strcmp(listed.kind, "harness") != 0) {
            continue;
        }
        const Case& c = cases()[listed.arg];
        const uint32_t in = operand_words(c);
        const uint32_t results = result_words(c);
        const uint32_t stride = in + results;
        REQUIRE(results >= 1 && results <= gpu::max_color_targets);
        REQUIRE(in >= 1 && in <= 16);
        uint32_t words[pixels * 16];
        for (uint32_t p = 0; p < pixels; ++p) {
            const uint32_t r = p % rows(c);
            std::memcpy(&words[p * in], &c.data[r * stride], in * sizeof(uint32_t));
        }
        Draw draw;
        draw.pipeline = pipeline(*device, vertex, listed, {results});
        gpu::Buffer* operands = storage(*device, words, pixels * in);
        draw.fragment_storage[0] = operands;
        draw.fragment_storage_count = 1;
        Image out[gpu::max_color_targets];
        render(*device, draw, results, out);
        Mismatches m{c.name};
        for (uint32_t p = 0; p < pixels; ++p) {
            const uint32_t r = p % rows(c);
            for (uint32_t j = 0; j < results; ++j) {
                const uint32_t got = out[j][p];
                const uint32_t expected = c.data[r * stride + in + j];
                bool ok = got == expected;
                if (c.check == Check::ulps) {
                    const int64_t steps = ordered(got) - ordered(expected);
                    ok = (steps < 0 ? -steps : steps) <= static_cast<int64_t>(c.ulps[r]);
                } else if (c.check == Check::absolute) {
                    ok = std::fabs(as_float(got) - as_float(expected)) <= 0x1p-11f;
                }
                if (!ok) {
                    m.note(p, j, got, expected);
                }
            }
        }
        device->release(draw.pipeline);
        device->release(operands);
        ++drawn;
    }
    std::printf("cases drawn: %u\n", drawn);
    CHECK_EQ(drawn, static_cast<uint32_t>(cases().size()));
    close(device);
}

TEST_CASE("frag_coord") {
    gpu::Device* device = open();
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "frag_coord_out", {2});
    Image out[2];
    render(*device, draw, 2, out);
    uint32_t xs[pixels], ys[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        xs[p] = half_texel[p % side];
        ys[p] = half_texel[p / side];
    }
    expect_exact("frag_coord x", out[0], 0, xs);
    expect_exact("frag_coord y", out[1], 1, ys);
    device->release(draw.pipeline);
    close(device);
}

// The triangle winds counter-clockwise: its front where the pipeline's front face is that winding, else its back.
TEST_CASE("front_facing") {
    gpu::Device* device = open();
    for (const bool clockwise : {false, true}) {
        Draw draw;
        Options options;
        options.clockwise = clockwise;
        draw.pipeline = pipeline(*device, "triangle", "front_facing_out", options);
        Image out[1];
        render(*device, draw, 1, out);
        expect_all(clockwise ? "front_facing, clockwise fronts" : "front_facing", out[0], 0, clockwise ? 0u : 1u);
        device->release(draw.pipeline);
    }
    close(device);
}

TEST_CASE("float_out") {
    gpu::Device* device = open();
    uint32_t words[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        words[p] = float_words[p % 4];
    }
    Draw draw;
    Options options;
    options.format = gpu::Format::r32_float;
    draw.pipeline = pipeline(*device, "triangle", "float_out", options);
    gpu::Buffer* values = storage(*device, words, pixels);
    draw.fragment_storage[0] = values;
    draw.fragment_storage_count = 1;
    Image out[1];
    render(*device, draw, 1, out, gpu::Format::r32_float);
    expect_exact("float_out", out[0], 0, words);
    device->release(draw.pipeline);
    device->release(values);
    close(device);
}

// ne, eq, lt and is_nan of the NaN 0x7FC00000 and 1, printed per driver.
TEST_CASE("nan_compares") {
    gpu::Device* device = open();
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "nan_compares", {4});
    gpu::Buffer* values = storage_repeated(*device, nan_operands, 2);
    draw.fragment_storage[0] = values;
    draw.fragment_storage_count = 1;
    Image out[4];
    render(*device, draw, 4, out);
    std::printf("NaN compares on %s: ne %u eq %u lt %u is_nan %u\n", device->caps().device_name, out[0][0], out[1][0],
                out[2][0], out[3][0]);
    for (uint32_t j = 0; j < 4; ++j) {
        expect_all("nan_compares", out[j], j, nan_expected[j]);
    }
    device->release(draw.pipeline);
    device->release(values);
    close(device);
}

// a · a + c: 0 when both are marked exact; unmarked, printed for the fusing probe and not checked.
TEST_CASE("exact_flag") {
    gpu::Device* device = open();
    gpu::Buffer* values = storage_repeated(*device, exact_operands, 2);
    for (const bool marked : {true, false}) {
        Draw draw;
        draw.pipeline = pipeline(*device, "triangle", marked ? "exact_marked" : "exact_unmarked", {});
        draw.fragment_storage[0] = values;
        draw.fragment_storage_count = 1;
        Image out[1];
        render(*device, draw, 1, out);
        if (marked) {
            expect_all("exact_marked", out[0], 0, exact_marked_result);
        } else {
            bool same = true;
            for (uint32_t p = 1; p < pixels; ++p) {
                same = same && out[0][p] == out[0][0];
            }
            std::printf("exact flag unmarked on %s: 0x%08X (%a)%s\n", device->caps().device_name, out[0][0],
                        static_cast<double>(as_float(out[0][0])), same ? "" : ", not the same at every pixel");
        }
        device->release(draw.pipeline);
    }
    device->release(values);
    close(device);
}

// The fusing probe: each kind marked and unmarked, in the fragment stage and in the vertex stage. A marked
// a · a + c must be 0, as unfused arithmetic gives; the dot, which NVIDIA fuses marked, the matrix products, which
// lavapipe fuses marked, and the unmarked are printed.
TEST_CASE("fusing") {
    static const char* const kinds[fusing_kinds] = {"mul_add", "dot", "matrix2", "matrix4"};
    gpu::Device* device = open();
    gpu::Buffer* per_pixel = storage_repeated(*device, exact_operands, 2);
    gpu::Buffer* once = storage(*device, exact_operands, 2);
    for (uint32_t kind = 0; kind < fusing_kinds; ++kind) {
        for (const bool vertex : {false, true}) {
            for (const bool marked : {true, false}) {
                char name[64];
                std::snprintf(name, sizeof name, "fusing_%s_%s%s", kinds[kind], marked ? "marked" : "unmarked",
                              vertex ? "_vertex" : "");
                Draw draw;
                if (vertex) {
                    draw.pipeline = pipeline(*device, name, "fusing_out", {});
                    draw.vertex_storage = once;
                } else {
                    draw.pipeline = pipeline(*device, "triangle", name, {});
                    draw.fragment_storage[0] = per_pixel;
                    draw.fragment_storage_count = 1;
                }
                Image out[1];
                render(*device, draw, 1, out);
                const bool checked = marked && kind == static_cast<uint32_t>(Fusing::mul_add);
                if (checked) {
                    expect_all(name, out[0], 0, exact_marked_result);
                } else {
                    bool same = true;
                    for (uint32_t p = 1; p < pixels; ++p) {
                        same = same && out[0][p] == out[0][0];
                    }
                    std::printf("%s on %s: 0x%08X (%a)%s\n", name, device->caps().device_name, out[0][0],
                                static_cast<double>(as_float(out[0][0])), same ? "" : ", not the same at every pixel");
                }
                device->release(draw.pipeline);
            }
        }
    }
    device->release(per_pixel);
    device->release(once);
    close(device);
}

TEST_CASE("derivatives") {
    gpu::Device* device = open();
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle_corner_two", "derivatives", {4});
    Image out[4];
    render(*device, draw, 4, out);
    for (uint32_t j = 0; j < 4; ++j) {
        expect_near("derivatives", out[j], j, derivative_expected[j], 0x1p-12f);
    }
    device->release(draw.pipeline);
    close(device);
}

// ---- Sampling and discard -------------------------------------------------------------------------------------------

TEST_CASE("sampling") {
    gpu::Device* device = open();
    gpu::Texture* texture = mip_texture(*device);
    gpu::Sampler* sampler = nearest(*device);
    struct Expectation {
        const char* vertex;
        const char* fragment;
        uint32_t level; // 0: level 0's pattern
    };
    const Expectation expectations[] = {
        {"triangle", "sampling_level0", 0},
        {"triangle", "sampling_grad0", 0},
        {"triangle", "sampling_level1", 1},
        {"triangle", "sampling_level2", 2},
        {"triangle", "sampling_level3", 3},
        {"triangle", "sampling_grad1", 1},
        {"triangle", "sampling_grad2", 2},
        {"triangle", "sampling_grad3", 3},
        {"triangle_corner_four", "sampling_implicit", 1},
        {"triangle_corner_four", "sampling_bias1", 2},
        {"triangle_corner_four", "sampling_bias2", 3},
    };
    for (const Expectation& e : expectations) {
        Draw draw;
        draw.pipeline = pipeline(*device, e.vertex, e.fragment, {4});
        draw.fragment_sampler = {texture, sampler};
        Image out[4];
        render(*device, draw, 4, out);
        for (uint32_t j = 0; j < 4; ++j) {
            uint32_t expected[pixels];
            for (uint32_t p = 0; p < pixels; ++p) {
                if (e.level == 0) {
                    const uint32_t level0[4] = {level0_steps[p % side], level0_steps[p / side], level0_blue,
                                                level0_alpha};
                    expected[p] = level0[j];
                } else {
                    expected[p] = level_colors[e.level - 1][j];
                }
            }
            expect_exact(e.fragment, out[j], j, expected);
        }
        device->release(draw.pipeline);
    }
    device->release(sampler);
    device->release(texture);
    close(device);
}

TEST_CASE("discard") {
    gpu::Device* device = open();
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "discard_checker", {});
    Image out[1];
    render(*device, draw, 1, out);
    expect_exact("discard_checker", out[0], 0, checker);
    device->release(draw.pipeline);
    close(device);
}

// Loops: x times, then y times. Column x's sum and 3p + 1, worked by hand; the count adds the row.
TEST_CASE("loops") {
    constexpr uint32_t sums[side] = {0, 0, 1, 3, 6, 10, 15, 21};
    constexpr uint32_t powers[side] = {0, 1, 4, 13, 40, 121, 364, 1093};
    gpu::Device* device = open();
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "loops", {2});
    Image out[2];
    render(*device, draw, 2, out);
    uint32_t counted[pixels], power[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        counted[p] = sums[p % side] + p / side;
        power[p] = powers[p % side];
    }
    expect_exact("loops count", out[0], 0, counted);
    expect_exact("loops power", out[1], 1, power);
    device->release(draw.pipeline);
    close(device);
}

// ---- The vertex stage and bindings ----------------------------------------------------------------------------------

TEST_CASE("vertex_stage") {
    gpu::Device* device = open();
    gpu::Texture* texture = mip_texture(*device);
    gpu::Sampler* sampler = nearest(*device);
    gpu::Buffer* attribute_u2 = buffer(*device, gpu::buffer_vertex, point_attribute_u2, pixels * 2);
    gpu::Buffer* attribute_f = buffer(*device, gpu::buffer_vertex, point_attribute_f, pixels);
    gpu::Buffer* values = storage(*device, point_storage, pixels);
    Options options;
    options.targets = 4;
    options.primitive = gpu::Primitive::point_list;
    options.attributes = true;
    uint32_t expected[2][4][pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        expected[0][0][p] = point_index[p];
        expected[0][1][p] = point_attribute_u2[2 * p];
        expected[0][2][p] = point_attribute_u2[2 * p + 1];
        expected[0][3][p] = point_storage[p];
        expected[1][0][p] = point_uniform_z[p & 1];
        expected[1][1][p] = point_alpha[p & 3];
        expected[1][2][p] = point_negated[p & 1];
        expected[1][3][p] = point_attribute_f[p];
    }
    const char* fragments[2] = {"points_first", "points_second"};
    for (uint32_t half = 0; half < 2; ++half) {
        Draw draw;
        draw.pipeline = pipeline(*device, "points", fragments[half], options);
        draw.vertices = pixels;
        draw.vertex_sampler = {texture, sampler};
        draw.vertex_storage = values;
        draw.vertex_buffers[0] = {attribute_u2, 0};
        draw.vertex_buffers[1] = {attribute_f, 0};
        draw.vertex_buffer_count = 2;
        draw.pushes[0] = {gpu::ShaderStage::vertex, 0, point_uniform, sizeof point_uniform};
        draw.push_count = 1;
        Image out[4];
        render(*device, draw, 4, out);
        for (uint32_t j = 0; j < 4; ++j) {
            expect_exact(fragments[half], out[j], j, expected[half][j]);
        }
        if (half == 0) {
            // From first vertex 8: row 1 only, with vi from 8.
            draw.vertices = side;
            draw.first_vertex = side;
            render(*device, draw, 4, out);
            for (uint32_t j = 0; j < 4; ++j) {
                uint32_t row1[pixels]{};
                std::memcpy(&row1[side], &expected[0][j][side], side * sizeof(uint32_t));
                expect_exact("points from first vertex 8", out[j], j, row1);
            }
        }
        device->release(draw.pipeline);
    }
    device->release(values);
    device->release(attribute_f);
    device->release(attribute_u2);
    device->release(sampler);
    device->release(texture);
    close(device);
}

TEST_CASE("bindings") {
    gpu::Device* device = open();
    gpu::Texture* texture = mip_texture(*device);
    gpu::Sampler* sampler = nearest(*device);
    gpu::Buffer* a = storage(*device, storage_a, pixels);
    gpu::Buffer* b = storage(*device, storage_b, pixels);
    {
        // One texture and two storage buffers in the fragment stage: storage binding T + n.
        Draw draw;
        draw.pipeline = pipeline(*device, "triangle", "bindings_storage", {3});
        draw.fragment_sampler = {texture, sampler};
        draw.fragment_storage[0] = a;
        draw.fragment_storage[1] = b;
        draw.fragment_storage_count = 2;
        Image out[3];
        render(*device, draw, 3, out);
        uint32_t red[pixels];
        for (uint32_t p = 0; p < pixels; ++p) {
            red[p] = level0_steps[p % side];
        }
        expect_exact("bindings_storage a", out[0], 0, storage_a);
        expect_exact("bindings_storage b", out[1], 1, storage_b);
        expect_exact("bindings_storage texture", out[2], 2, red);
        device->release(draw.pipeline);
    }
    {
        // Two uniform slots in each stage.
        Draw draw;
        draw.pipeline = pipeline(*device, "bindings_uniform_vertex", "bindings_uniform_fragment", {4});
        draw.pushes[0] = {gpu::ShaderStage::vertex, 0, vertex_uniform_0, sizeof vertex_uniform_0};
        draw.pushes[1] = {gpu::ShaderStage::vertex, 1, vertex_uniform_1, sizeof vertex_uniform_1};
        draw.pushes[2] = {gpu::ShaderStage::fragment, 0, fragment_uniform_0, sizeof fragment_uniform_0};
        draw.pushes[3] = {gpu::ShaderStage::fragment, 1, fragment_uniform_1, sizeof fragment_uniform_1};
        draw.push_count = 4;
        Image out[4];
        render(*device, draw, 4, out);
        for (uint32_t j = 0; j < 4; ++j) {
            expect_all("bindings_uniform", out[j], j, uniform_expected[j]);
        }
        device->release(draw.pipeline);
    }
    device->release(b);
    device->release(a);
    device->release(sampler);
    device->release(texture);
    close(device);
}

// ---- Depth and early tests ------------------------------------------------------------------------------------------

TEST_CASE("depth") {
    gpu::Device* device = open();
    Options write_options;
    write_options.depth = true;
    write_options.depth_write = true;
    write_options.compare = gpu::CompareOp::always;
    Options mark_options;
    mark_options.depth = true;
    mark_options.compare = gpu::CompareOp::less;
    Draw draws[2];
    draws[0].pipeline = pipeline(*device, "triangle", "depth_write", write_options);
    draws[1].pipeline = pipeline(*device, "triangle_depth_pass", "mark", mark_options);
    Image out[1];
    render(*device, draws, 1, gpu::Format::r32_uint, true, out);
    uint32_t expected[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        expected[p] = depth_marks[p % side];
    }
    expect_exact("depth", out[0], 0, expected);
    device->release(draws[1].pipeline);
    device->release(draws[0].pipeline);
    close(device);
}

// E's discarded fragments kept their depth, so the pass at 0.75 marks nothing; after C it marks the odd columns.
TEST_CASE("early_tests") {
    gpu::Device* device = open();
    Options discard_options;
    discard_options.depth = true;
    discard_options.depth_write = true;
    discard_options.compare = gpu::CompareOp::less;
    Options mark_options;
    mark_options.depth = true;
    mark_options.compare = gpu::CompareOp::less;
    for (const bool early : {true, false}) {
        Draw draws[2];
        draws[0].pipeline =
            pipeline(*device, "triangle_half", early ? "early_discard_e" : "early_discard_c", discard_options);
        draws[1].pipeline = pipeline(*device, "triangle_three_quarters", "mark", mark_options);
        Image out[1];
        render(*device, draws, 1, gpu::Format::r32_uint, true, out);
        uint32_t expected[pixels];
        for (uint32_t p = 0; p < pixels; ++p) {
            expected[p] = early ? 0 : odd_columns[p % side];
        }
        expect_exact(early ? "early tests E" : "early tests C", out[0], 0, expected);
        device->release(draws[1].pipeline);
        device->release(draws[0].pipeline);
    }
    close(device);
}

// ---- Shadow textures ------------------------------------------------------------------------------------------------

// ---- Coverage -------------------------------------------------------------------------------------------------------

// coverage_out keeps the samples its bits name: each pixel of a target of 4 samples, cleared to 0, takes white in the
// samples of the mask p & 15, and resolves to the share of its four samples the mask kept.
TEST_CASE("coverage") {
    gpu::Device* device = open();
    // Vulkan, D3D12 and Metal all draw 4 samples to RGBA8.
    REQUIRE(device->supports_samples(gpu::Format::rgba8_unorm, 4));
    Options options;
    options.format = gpu::Format::rgba8_unorm;
    options.samples = 4;
    gpu::GraphicsPipeline* made = pipeline(*device, "triangle", "coverage", options);
    gpu::TextureDesc desc{};
    desc.type = gpu::TextureType::tex2d;
    desc.format = gpu::Format::rgba8_unorm;
    desc.usage = gpu::texture_color_target;
    desc.width = side;
    desc.height = side;
    desc.samples = 4;
    desc.debug_name = "samples";
    gpu::Texture* samples = device->create_texture(desc);
    REQUIRE(samples != nullptr);
    desc.usage = gpu::texture_color_target | gpu::texture_sampler;
    desc.samples = 1;
    desc.debug_name = "resolved";
    gpu::Texture* resolved = device->create_texture(desc);
    REQUIRE(resolved != nullptr);
    gpu::RenderPassDesc pass_desc{};
    pass_desc.color_count = 1;
    pass_desc.color[0].texture = samples;
    pass_desc.color[0].load = gpu::LoadOp::clear;
    pass_desc.color[0].store = gpu::StoreOp::resolve;
    pass_desc.color[0].clear = {0, 0, 0, 0};
    pass_desc.color[0].resolve = resolved;
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    gpu::RenderPass* pass = device->begin_render_pass(cmd, pass_desc);
    REQUIRE(pass != nullptr);
    device->set_viewport(pass, {0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1});
    device->bind_pipeline(pass, made);
    device->draw(pass, 3, 1, 0, 0);
    device->end_render_pass(pass);
    finish(*device, cmd);
    Image out;
    gpu::TextureRegion region{resolved, 0, 0, 0, 0, 0, side, side, 1};
    REQUIRE_EQ(gpu::read_texture(*device, region, out, 0), SL_OK);
    uint32_t wrong = 0;
    for (uint32_t p = 0; p < pixels; ++p) {
        const uint32_t level = coverage_levels[p & 15];
        for (uint32_t channel = 0; channel < 4; ++channel) {
            const uint32_t got = (out[p] >> (8 * channel)) & 0xFF;
            if (got + 1 < level || got > level + 1) {
                if (wrong++ == 0) {
                    std::printf("coverage: pixel %u channel %u is %u, not within 1 of %u\n", p, channel, got, level);
                }
            }
        }
    }
    CHECK_EQ(wrong, 0u);
    device->release(resolved);
    device->release(samples);
    device->release(made);
    close(device);
}

// Shadow textures: a D16 2D array of two layers, each cleared to 0 and drawn in its own pass without a
// color target, layer 0 by shadow_cast and layer 1 at z 0.28125; then shadow_compare reads both through a comparison
// sampler, in a loop and after a discard.
TEST_CASE("shadow_compare") {
    gpu::Device* device = open();
    gpu::TextureDesc shadow_desc{};
    shadow_desc.type = gpu::TextureType::tex2d_array;
    shadow_desc.format = gpu::Format::d16_unorm;
    shadow_desc.usage = gpu::texture_depth_target | gpu::texture_sampler;
    shadow_desc.width = side;
    shadow_desc.height = side;
    shadow_desc.depth_or_layers = 2;
    shadow_desc.debug_name = "shadow";
    gpu::Texture* shadow = device->create_texture(shadow_desc);
    REQUIRE(shadow != nullptr);
    const char* const casters[2][2] = {{"triangle", "shadow_cast"}, {"triangle_depth_pass", "shadow_cast_flat"}};
    for (uint32_t layer = 0; layer < 2; ++layer) {
        gpu::Shader* vs = compile(*device, scene(casters[layer][0]));
        gpu::Shader* fs = compile(*device, scene(casters[layer][1]));
        gpu::GraphicsPipelineDesc desc{};
        desc.vertex = vs;
        desc.fragment = fs;
        desc.depth_format = gpu::Format::d16_unorm;
        desc.depth_stencil.depth_test = true;
        desc.depth_stencil.depth_write = true;
        desc.depth_stencil.depth_compare = gpu::CompareOp::always;
        desc.debug_name = casters[layer][1];
        gpu::GraphicsPipeline* caster = device->create_pipeline(desc);
        device->release(vs);
        device->release(fs);
        REQUIRE(caster != nullptr);
        gpu::RenderPassDesc pass_desc{};
        pass_desc.depth.texture = shadow;
        pass_desc.depth.load = gpu::LoadOp::clear;
        pass_desc.depth.store = gpu::StoreOp::store;
        pass_desc.depth.stencil_load = gpu::LoadOp::dont_care;
        pass_desc.depth.stencil_store = gpu::StoreOp::dont_care;
        pass_desc.depth.clear_depth = 0;
        pass_desc.depth.layer = layer;
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        gpu::RenderPass* pass = device->begin_render_pass(cmd, pass_desc);
        REQUIRE(pass != nullptr);
        device->set_viewport(pass, {0, 0, static_cast<float>(side), static_cast<float>(side), 0, 1});
        device->bind_pipeline(pass, caster);
        device->draw(pass, 3, 1, 0, 0);
        device->end_render_pass(pass);
        finish(*device, cmd);
        device->release(caster);
    }
    gpu::SamplerDesc sampler_desc{};
    sampler_desc.min_filter = gpu::Filter::nearest;
    sampler_desc.mag_filter = gpu::Filter::nearest;
    sampler_desc.mipmap_mode = gpu::MipmapMode::nearest;
    sampler_desc.address_u = gpu::AddressMode::clamp_to_edge;
    sampler_desc.address_v = gpu::AddressMode::clamp_to_edge;
    sampler_desc.address_w = gpu::AddressMode::clamp_to_edge;
    sampler_desc.compare = true;
    sampler_desc.compare_op = gpu::CompareOp::less_equal;
    sampler_desc.debug_name = "shadow";
    gpu::Sampler* sampler = device->create_sampler(sampler_desc);
    REQUIRE(sampler != nullptr);
    Draw draw;
    draw.pipeline = pipeline(*device, "triangle", "shadow_compare", {});
    draw.fragment_sampler = {shadow, sampler};
    Image out[1];
    render(*device, draw, 1, out);
    uint32_t expected[pixels];
    for (uint32_t p = 0; p < pixels; ++p) {
        expected[p] = shadow_compared[p % side];
    }
    expect_exact("shadow_compare", out[0], 0, expected);
    // A layer past the texture's is refused.
    gpu::RenderPassDesc outside{};
    outside.depth = {
        shadow, gpu::LoadOp::clear, gpu::StoreOp::store, gpu::LoadOp::dont_care, gpu::StoreOp::dont_care, 0, 0, false,
        2};
    gpu::CommandBuffer* cmd = device->acquire_command_buffer();
    REQUIRE(cmd != nullptr);
    CHECK(device->begin_render_pass(cmd, outside) == nullptr);
    device->cancel(cmd);
    device->release(draw.pipeline);
    device->release(sampler);
    device->release(shadow);
    close(device);
}
