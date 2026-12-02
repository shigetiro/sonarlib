// SPDX-License-Identifier: GPL-3.0-or-later
// Ray queries on the device (D51, our own SDL_GPU patch): acceleration structures built from indexed and unindexed
// triangles, three instances of them traced by a compute shader and checked hit by hit against a CPU tracer, then
// masks, non-opaque triangles, a refit, the same trace in a fragment shader, and structures released while the GPU
// still uses them. A build without SONAR_SDL3_RAYS, or a device opened without rays, has none: creating a structure
// fails. Runs again on lavapipe as gpu_rays_lavapipe, which fails unless the device is llvmpipe.
#include <gpu/device.hpp>
#include <sonar/shaders/builtin_shaders.hpp>
#include <sonar/shaders/rays_test_shaders.hpp>

#include "sl_test.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace gpu = sonar::gpu;

namespace {

gpu::Device* open(bool rays) {
    gpu::DeviceDesc desc{};
    desc.backend = gpu::Backend::sdlgpu;
    desc.debug = true;
    desc.rays = rays;
    gpu::Device* device = nullptr;
    REQUIRE_EQ(gpu::create_device(desc, &device), SL_OK);
    REQUIRE(device != nullptr);
    // gpu_rays_lavapipe: the device must be the one asked for, so a missing ICD fails instead of skipping.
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

// The rest serves only the cases a build with the patch runs; one without it has nothing to trace.
#if SONAR_TEST_RAYS

// A ray as the shaders read it (trace.glsl).
struct Ray {
    float origin[3];
    float tmin;
    float direction[3];
    float tmax;
};

// A hit as the shaders write it: distance, instance's custom index, primitive, geometry, and the barycentrics of the
// triangle's second and third corners; all -1 for a miss.
struct Hit {
    float t, id, primitive, geometry;
    float b1, b2, unused0, unused1;
};

// The scene: geometry 0, a 5 by 5 grid of positions 16 bytes apart (the fourth float unused) in the plane z = 0
// over [-1, 1]², drawn by 16-bit indices, 32 opaque triangles; geometry 1, a 3 by 3 grid at z = 0.5 over
// [-0.5, 0.5]², unindexed, positions 12 bytes apart, 8 triangles that are not opaque.
constexpr uint32_t grid_positions = 25;
constexpr uint32_t grid_triangles = 32;
constexpr uint32_t small_triangles = 8;

struct Scene {
    std::vector<float> grid;       // 4 floats a position
    std::vector<uint16_t> indices; // 3 a triangle
    std::vector<float> small;      // 3 floats a position, 3 positions a triangle
};

Scene make_scene() {
    Scene s;
    for (uint32_t y = 0; y < 5; ++y)
        for (uint32_t x = 0; x < 5; ++x) {
            const float px = -1.0f + 0.5f * static_cast<float>(x), py = -1.0f + 0.5f * static_cast<float>(y);
            s.grid.insert(s.grid.end(), {px, py, 0.0f, 0.0f});
        }
    for (uint16_t y = 0; y < 4; ++y)
        for (uint16_t x = 0; x < 4; ++x) {
            const uint16_t a = static_cast<uint16_t>(y * 5 + x), b = static_cast<uint16_t>(a + 1),
                           c = static_cast<uint16_t>(a + 5), d = static_cast<uint16_t>(a + 6);
            s.indices.insert(s.indices.end(), {a, b, d, a, d, c});
        }
    for (uint32_t y = 0; y < 2; ++y)
        for (uint32_t x = 0; x < 2; ++x) {
            const float x0 = -0.5f + 0.5f * static_cast<float>(x), y0 = -0.5f + 0.5f * static_cast<float>(y);
            const float x1 = x0 + 0.5f, y1 = y0 + 0.5f;
            s.small.insert(s.small.end(), {x0, y0, 0.5f, x1, y0, 0.5f, x1, y1, 0.5f});
            s.small.insert(s.small.end(), {x0, y0, 0.5f, x1, y1, 0.5f, x0, y1, 0.5f});
        }
    return s;
}

// A triangle of the scene's geometry in its own space.
void triangle(const Scene& s, uint32_t geometry, uint32_t primitive, float (&out)[3][3]) {
    for (uint32_t k = 0; k < 3; ++k) {
        const float* p = geometry == 0 ? &s.grid[size_t{s.indices[primitive * 3 + k]} * 4]
                                       : &s.small[(size_t{primitive} * 3 + k) * 3];
        for (uint32_t i = 0; i < 3; ++i)
            out[k][i] = p[i];
    }
}

gpu::AccelerationInstance instance(const float (&m)[3][4], uint32_t id, uint8_t mask,
                                   gpu::AccelerationStructure* bottom) {
    gpu::AccelerationInstance out{};
    std::memcpy(out.transform, m, sizeof m);
    out.id = id;
    out.mask = mask;
    out.bottom = bottom;
    return out;
}

// The three instances: the scene moved left; turned about y by 0.5, shrunk to 0.75 and raised 0.1; moved right and
// back by one.
void place(gpu::AccelerationStructure* bottom, float right_y, gpu::AccelerationInstance (&out)[3]) {
    const float c = 0.75f * std::cos(0.5f), s = 0.75f * std::sin(0.5f);
    const float left[3][4] = {{1, 0, 0, -2.5f}, {0, 1, 0, 0}, {0, 0, 1, 0}};
    const float turned[3][4] = {{c, 0, s, 0}, {0, 0.75f, 0, 0.1f}, {-s, 0, c, 0}};
    const float right[3][4] = {{1, 0, 0, 2.5f}, {0, 1, 0, right_y}, {0, 0, 1, -1.0f}};
    out[0] = instance(left, 10, 1, bottom);
    out[1] = instance(turned, 20, 2, bottom);
    out[2] = instance(right, 30, 4, bottom);
}

// The rays: a 64 by 16 grid looking down -z from z = 5 across all three instances, a little slanted, off the grid's
// lines; the last row ends at 4, short of every triangle.
constexpr uint32_t ray_width = 64, ray_height = 16, ray_count = ray_width * ray_height;

std::vector<Ray> make_rays() {
    std::vector<Ray> rays(ray_count);
    for (uint32_t y = 0; y < ray_height; ++y)
        for (uint32_t x = 0; x < ray_width; ++x) {
            Ray& r = rays[y * ray_width + x];
            const float fx = (static_cast<float>(x) + 0.37f) / ray_width,
                        fy = (static_cast<float>(y) + 0.41f) / ray_height;
            r.origin[0] = -4.0f + 8.0f * fx;
            r.origin[1] = -1.3f + 2.6f * fy;
            r.origin[2] = 5.0f;
            r.tmin = 0.001f;
            r.direction[0] = 0.03f * (fx - 0.5f);
            r.direction[1] = 0.02f;
            r.direction[2] = -1.0f;
            r.tmax = y == ray_height - 1 ? 4.0f : 100.0f;
        }
    return rays;
}

// The CPU's trace of one ray, as trace.glsl's: the nearest hit of the instances the mask shares a bit with, either
// face; a non-opaque triangle (geometry 1) only on an even primitive. Ambiguous when the ray passes within a hair of
// a triangle's edge, where the GPU may take either side.
struct CpuHit {
    Hit hit;
    bool ambiguous;
};

CpuHit cpu_trace(const Scene& s, const gpu::AccelerationInstance (&instances)[3], const Ray& r, uint32_t mask) {
    constexpr double edge = 1e-4;
    CpuHit out{{-1.0f, -1.0f, -1.0f, -1.0f, -1.0f, -1.0f, 0.0f, 0.0f}, false};
    double nearest = INFINITY;
    for (const gpu::AccelerationInstance& in : instances) {
        if (!(in.mask & mask))
            continue;
        for (uint32_t g = 0; g < 2; ++g) {
            const uint32_t triangles = g == 0 ? grid_triangles : small_triangles;
            for (uint32_t p = 0; p < triangles; ++p) {
                if (g == 1 && (p & 1))
                    continue;
                float local[3][3];
                triangle(s, g, p, local);
                double v[3][3];
                for (uint32_t k = 0; k < 3; ++k)
                    for (uint32_t i = 0; i < 3; ++i)
                        v[k][i] = in.transform[i][0] * local[k][0] + in.transform[i][1] * local[k][1] +
                                  in.transform[i][2] * local[k][2] + in.transform[i][3];
                // Möller and Trumbore.
                const double e1[3] = {v[1][0] - v[0][0], v[1][1] - v[0][1], v[1][2] - v[0][2]};
                const double e2[3] = {v[2][0] - v[0][0], v[2][1] - v[0][1], v[2][2] - v[0][2]};
                const double d[3] = {r.direction[0], r.direction[1], r.direction[2]};
                const double pv[3] = {d[1] * e2[2] - d[2] * e2[1], d[2] * e2[0] - d[0] * e2[2],
                                      d[0] * e2[1] - d[1] * e2[0]};
                const double det = e1[0] * pv[0] + e1[1] * pv[1] + e1[2] * pv[2];
                if (std::fabs(det) < 1e-12)
                    continue;
                const double tv[3] = {r.origin[0] - v[0][0], r.origin[1] - v[0][1], r.origin[2] - v[0][2]};
                const double u = (tv[0] * pv[0] + tv[1] * pv[1] + tv[2] * pv[2]) / det;
                const double qv[3] = {tv[1] * e1[2] - tv[2] * e1[1], tv[2] * e1[0] - tv[0] * e1[2],
                                      tv[0] * e1[1] - tv[1] * e1[0]};
                const double w = (d[0] * qv[0] + d[1] * qv[1] + d[2] * qv[2]) / det;
                const double t = (e2[0] * qv[0] + e2[1] * qv[1] + e2[2] * qv[2]) / det;
                const double least = std::min({u, w, 1.0 - u - w});
                if (std::fabs(least) < edge && t >= r.tmin && t <= r.tmax)
                    out.ambiguous = true;
                if (least < 0.0 || t < r.tmin || t > r.tmax)
                    continue;
                if (std::fabs(t - nearest) < edge)
                    out.ambiguous = true;
                if (t < nearest) {
                    nearest = t;
                    out.hit = {static_cast<float>(t),
                               static_cast<float>(in.id),
                               static_cast<float>(p),
                               static_cast<float>(g),
                               static_cast<float>(u),
                               static_cast<float>(w),
                               0.0f,
                               0.0f};
                }
            }
        }
    }
    return out;
}

// The GPU's hits against the CPU's, ray by ray; ambiguous rays are not compared. Most rays are not ambiguous, and
// some hit each instance whose mask is in the query's.
void check_hits(const Scene& s, const gpu::AccelerationInstance (&instances)[3], const std::vector<Ray>& rays,
                const Hit* hits, uint32_t mask) {
    uint32_t compared = 0, wrong = 0, by_instance[3] = {};
    for (uint32_t i = 0; i < ray_count; ++i) {
        const CpuHit cpu = cpu_trace(s, instances, rays[i], mask);
        if (cpu.ambiguous)
            continue;
        ++compared;
        const Hit& g = hits[i];
        const bool same = cpu.hit.t < 0.0f
                              ? g.t == -1.0f && g.id == -1.0f
                              : g.id == cpu.hit.id && g.primitive == cpu.hit.primitive &&
                                    g.geometry == cpu.hit.geometry &&
                                    std::fabs(g.t - cpu.hit.t) <= 1e-4f * std::max(1.0f, cpu.hit.t) &&
                                    std::fabs(g.b1 - cpu.hit.b1) <= 1e-4f && std::fabs(g.b2 - cpu.hit.b2) <= 1e-4f;
        if (!same && wrong++ < 8)
            std::printf("ray %u: gpu (%g %g %g %g; %g %g), cpu (%g %g %g %g; %g %g)\n", i, g.t, g.id, g.primitive,
                        g.geometry, g.b1, g.b2, cpu.hit.t, cpu.hit.id, cpu.hit.primitive, cpu.hit.geometry, cpu.hit.b1,
                        cpu.hit.b2);
        for (uint32_t k = 0; k < 3; ++k)
            if (cpu.hit.id == static_cast<float>(instances[k].id))
                ++by_instance[k];
    }
    CHECK_EQ(wrong, 0u);
    CHECK(compared >= ray_count * 9 / 10);
    for (uint32_t k = 0; k < 3; ++k) {
        if (instances[k].mask & mask)
            CHECK(by_instance[k] > 0u);
        else
            CHECK_EQ(by_instance[k], 0u);
    }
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

// A buffer with the bytes in it, uploaded in the copy pass.
gpu::Buffer* filled(gpu::Device& device, gpu::CopyPass* copy, uint32_t usage, const void* data, uint32_t size,
                    std::vector<gpu::TransferBuffer*>& transfers) {
    gpu::Buffer* buffer = device.create_buffer({usage, size, "rays_test"});
    REQUIRE(buffer != nullptr);
    gpu::TransferBuffer* transfer = staged(device, data, size);
    CHECK(device.upload(copy, transfer, 0, {buffer, 0, size}, false));
    transfers.push_back(transfer);
    return buffer;
}

void finish(gpu::Device& device, gpu::CommandBuffer* cmd) {
    gpu::Fence* fence = device.submit_with_fence(cmd);
    REQUIRE(fence != nullptr);
    CHECK(device.wait(fence));
    device.release(fence);
}

struct Params {
    uint32_t count, mask, width, unused;
};

// The scene's buffers on the device, its two structures, and the compute pipeline that traces them.
struct Traced {
    gpu::Device* device = nullptr;
    Scene scene = make_scene();
    std::vector<Ray> rays = make_rays();
    gpu::Buffer* grid = nullptr;
    gpu::Buffer* indices = nullptr;
    gpu::Buffer* small = nullptr;
    gpu::Buffer* ray_buffer = nullptr;
    gpu::Buffer* hits = nullptr;
    gpu::AccelerationStructure* bottom = nullptr;
    gpu::AccelerationStructure* top = nullptr;
    gpu::ComputePipeline* trace = nullptr;
    gpu::AccelerationInstance instances[3] = {};

    void geometries(gpu::TriangleGeometry (&out)[2]) const {
        out[0] = {};
        out[0].vertices = grid;
        out[0].vertex_stride = 16;
        out[0].vertex_count = grid_positions;
        out[0].indices = indices;
        out[0].index_size = gpu::IndexSize::u16;
        out[0].opaque = true;
        out[0].triangle_count = grid_triangles;
        out[1] = {};
        out[1].vertices = small;
        out[1].vertex_stride = 12;
        out[1].vertex_count = small_triangles * 3;
        out[1].opaque = false;
        out[1].triangle_count = small_triangles;
    }

    explicit Traced(gpu::Device* d) : device(d) {
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        gpu::CopyPass* copy = device->begin_copy_pass(cmd);
        std::vector<gpu::TransferBuffer*> transfers;
        grid = filled(*device, copy, gpu::buffer_ray_input | gpu::buffer_compute_write, scene.grid.data(),
                      static_cast<uint32_t>(scene.grid.size() * sizeof(float)), transfers);
        indices = filled(*device, copy, gpu::buffer_ray_input, scene.indices.data(),
                         static_cast<uint32_t>(scene.indices.size() * sizeof(uint16_t)), transfers);
        small = filled(*device, copy, gpu::buffer_ray_input, scene.small.data(),
                       static_cast<uint32_t>(scene.small.size() * sizeof(float)), transfers);
        ray_buffer = filled(*device, copy, gpu::buffer_compute_read | gpu::buffer_graphics_storage, rays.data(),
                            ray_count * sizeof(Ray), transfers);
        device->end_copy_pass(copy);

        gpu::TriangleGeometry g[2];
        geometries(g);
        gpu::AccelerationStructureDesc bd{};
        bd.level = gpu::AccelerationLevel::bottom;
        bd.flags = gpu::accel_allow_refit;
        bd.geometries = g;
        bd.geometry_count = 2;
        bd.debug_name = "rays_test bottom";
        bottom = device->create_acceleration_structure(bd);
        REQUIRE(bottom != nullptr);
        gpu::AccelerationStructureDesc td{};
        td.level = gpu::AccelerationLevel::top;
        td.flags = gpu::accel_allow_refit;
        td.max_instances = 3;
        td.debug_name = "rays_test top";
        top = device->create_acceleration_structure(td);
        REQUIRE(top != nullptr);
        place(bottom, 0.0f, instances);
        const gpu::AccelerationBuild builds[2] = {{top, false, nullptr, 0, instances, 3},
                                                  {bottom, false, g, 2, nullptr, 0}};
        // The top level given first: the device builds the bottom levels before it.
        REQUIRE(device->build_acceleration_structures(cmd, builds, 2));
        finish(*device, cmd);
        for (gpu::TransferBuffer* t : transfers)
            device->release(t);

        hits = device->create_buffer({gpu::buffer_compute_write, ray_count * sizeof(Hit), "rays_test hits"});
        REQUIRE(hits != nullptr);
        const sl_shader_blob_set* set = sl_shader_blob_library_find(&sonar::rays_test_shaders, "trace.comp");
        REQUIRE(set != nullptr);
        CHECK_EQ(set->resources.acceleration_structures, 1u);
        trace = gpu::create_compute_pipeline(*device, *set);
        REQUIRE(trace != nullptr);
    }

    // The rays traced by the compute shader with the mask, the hits read back.
    std::vector<Hit> run(uint32_t mask) {
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        const gpu::WriteBufferBinding out{hits, false};
        gpu::ComputePass* pass = device->begin_compute_pass(cmd, &out, 1);
        REQUIRE(pass != nullptr);
        device->bind_pipeline(pass, trace);
        device->bind_storage_buffers(pass, 0, &ray_buffer, 1);
        device->bind_acceleration_structures(pass, 0, &top, 1);
        const Params params{ray_count, mask, ray_width, 0};
        device->push_uniforms(cmd, gpu::ShaderStage::compute, 0, &params, sizeof params);
        device->dispatch(pass, ray_count / 64, 1, 1);
        device->end_compute_pass(pass);
        finish(*device, cmd);
        std::vector<Hit> read(ray_count);
        REQUIRE_EQ(gpu::read_buffer(*device, {hits, 0, ray_count * sizeof(Hit)}, read.data()), SL_OK);
        return read;
    }

    ~Traced() {
        device->release(trace);
        device->release(top);
        device->release(bottom);
        for (gpu::Buffer* b : {grid, indices, small, ray_buffer, hits})
            device->release(b);
    }
};

#endif

} // namespace

TEST_CASE("gpu: a device without rays has no acceleration structures") {
    gpu::Device* device = open(false);
    CHECK(!device->caps().ray_queries);
    gpu::AccelerationStructureDesc td{};
    td.level = gpu::AccelerationLevel::top;
    td.max_instances = 1;
    CHECK(device->create_acceleration_structure(td) == nullptr);
    close(device);
#if !SONAR_TEST_RAYS
    // Nor does any device of a build without the patch.
    device = open(true);
    CHECK(!device->caps().ray_queries);
    CHECK(device->create_acceleration_structure(td) == nullptr);
    close(device);
#endif
}

#if SONAR_TEST_RAYS

TEST_CASE("gpu: rays hit what the CPU's tracer hits") {
    gpu::Device* device = open(true);
    REQUIRE(device->caps().ray_queries);
    {
        Traced t(device);
        // Every instance, then the first and third only: the second's mask shares no bit with the query's.
        std::vector<Hit> hits = t.run(0xff);
        check_hits(t.scene, t.instances, t.rays, hits.data(), 0xff);
        hits = t.run(0x5);
        check_hits(t.scene, t.instances, t.rays, hits.data(), 0x5);
        // The last row ends short of every triangle.
        for (uint32_t x = 0; x < ray_width; ++x)
            CHECK_EQ(hits[(ray_height - 1) * ray_width + x].t, -1.0f);
        // Some rays went through a non-opaque triangle with an odd primitive, untaken, to the grid behind it, and
        // some took one with an even primitive.
        hits = t.run(0xff);
        uint32_t small_hits = 0;
        for (const Hit& h : hits)
            small_hits += h.geometry == 1.0f;
        CHECK(small_hits > 0u);
    }
    close(device);
}

TEST_CASE("gpu: a refit moves the triangles and the instances") {
    gpu::Device* device = open(true);
    REQUIRE(device->caps().ray_queries);
    {
        Traced t(device);
        (void)t.run(0xff);
        // The grid warped by a compute pass, z = 0.3 x y, and the third instance raised 0.2: in the same command
        // buffer, the bottom level refit from the positions the pass wrote, the top level from the moved instances.
        const sl_shader_blob_set* warp_set = sl_shader_blob_library_find(&sonar::rays_test_shaders, "warp.comp");
        REQUIRE(warp_set != nullptr);
        gpu::ComputePipeline* warp = gpu::create_compute_pipeline(*device, *warp_set);
        REQUIRE(warp != nullptr);
        for (uint32_t i = 0; i < grid_positions; ++i)
            t.scene.grid[i * 4 + 2] = 0.3f * t.scene.grid[i * 4] * t.scene.grid[i * 4 + 1];
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        const gpu::WriteBufferBinding moved{t.grid, false};
        gpu::ComputePass* pass = device->begin_compute_pass(cmd, &moved, 1);
        REQUIRE(pass != nullptr);
        device->bind_pipeline(pass, warp);
        const struct {
            uint32_t count;
            float scale;
            uint32_t unused[2];
        } params{grid_positions, 0.3f, {0, 0}};
        device->push_uniforms(cmd, gpu::ShaderStage::compute, 0, &params, sizeof params);
        device->dispatch(pass, 1, 1, 1);
        device->end_compute_pass(pass);
        place(t.bottom, 0.2f, t.instances);
        gpu::TriangleGeometry g[2];
        t.geometries(g);
        const gpu::AccelerationBuild builds[2] = {{t.bottom, true, g, 2, nullptr, 0},
                                                  {t.top, true, nullptr, 0, t.instances, 3}};
        REQUIRE(device->build_acceleration_structures(cmd, builds, 2));
        finish(*device, cmd);
        device->release(warp);
        const std::vector<Hit> hits = t.run(0xff);
        check_hits(t.scene, t.instances, t.rays, hits.data(), 0xff);
    }
    close(device);
}

TEST_CASE("gpu: a fragment shader's rays hit what a compute shader's do") {
    gpu::Device* device = open(true);
    REQUIRE(device->caps().ray_queries);
    {
        Traced t(device);
        const std::vector<Hit> computed = t.run(0x7);

        const sl_shader_blob_set* vertex_set = sl_shader_blob_library_find(&sonar::builtin_shaders, "fullscreen.vert");
        const sl_shader_blob_set* fragment_set = sl_shader_blob_library_find(&sonar::rays_test_shaders, "trace.frag");
        REQUIRE(vertex_set != nullptr);
        REQUIRE(fragment_set != nullptr);
        CHECK_EQ(fragment_set->resources.acceleration_structures, 1u);
        gpu::Shader* vertex = gpu::create_shader(*device, *vertex_set);
        gpu::Shader* fragment = gpu::create_shader(*device, *fragment_set);
        REQUIRE(vertex != nullptr);
        REQUIRE(fragment != nullptr);
        gpu::GraphicsPipelineDesc pd{};
        pd.vertex = vertex;
        pd.fragment = fragment;
        // Two targets: what each ray hit, and where on the triangle.
        pd.color_targets[0].format = gpu::Format::rgba32_float;
        pd.color_targets[1].format = gpu::Format::rgba32_float;
        pd.color_target_count = 2;
        pd.debug_name = "rays_test trace";
        gpu::GraphicsPipeline* pipeline = device->create_pipeline(pd);
        REQUIRE(pipeline != nullptr);
        gpu::TextureDesc td{};
        td.format = gpu::Format::rgba32_float;
        td.usage = gpu::texture_color_target;
        td.width = ray_width;
        td.height = ray_height;
        gpu::Texture* targets[2] = {device->create_texture(td), device->create_texture(td)};
        REQUIRE(targets[0] != nullptr);
        REQUIRE(targets[1] != nullptr);

        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        gpu::RenderPassDesc rd{};
        for (uint32_t k = 0; k < 2; ++k) {
            rd.color[k].texture = targets[k];
            rd.color[k].load = gpu::LoadOp::clear;
            rd.color[k].store = gpu::StoreOp::store;
            rd.color[k].clear = {-3.0f, -3.0f, -3.0f, -3.0f};
        }
        rd.color_count = 2;
        gpu::RenderPass* pass = device->begin_render_pass(cmd, rd);
        REQUIRE(pass != nullptr);
        device->bind_pipeline(pass, pipeline);
        device->bind_storage_buffers(pass, gpu::ShaderStage::fragment, 0, &t.ray_buffer, 1);
        device->bind_acceleration_structures(pass, 0, &t.top, 1);
        const Params params{ray_count, 0x7, ray_width, 0};
        device->push_uniforms(cmd, gpu::ShaderStage::fragment, 0, &params, sizeof params);
        device->draw(pass, 3, 1, 0, 0);
        device->end_render_pass(pass);
        finish(*device, cmd);

        // Each target's texels into its half of the hits.
        std::vector<Hit> drawn(ray_count);
        std::vector<float> texels(size_t{ray_count} * 4);
        for (uint32_t k = 0; k < 2; ++k) {
            REQUIRE_EQ(
                gpu::read_texture(*device, {targets[k], 0, 0, 0, 0, 0, ray_width, ray_height, 0}, texels.data(), 0),
                SL_OK);
            for (uint32_t i = 0; i < ray_count; ++i)
                std::memcpy(reinterpret_cast<float*>(&drawn[i]) + k * 4, &texels[size_t{i} * 4], 4 * sizeof(float));
        }
        // The same hardware's query in either stage: the same hits to the bit but for rounding in the distance.
        uint32_t wrong = 0;
        for (uint32_t i = 0; i < ray_count; ++i) {
            const Hit& a = computed[i];
            const Hit& b = drawn[i];
            const bool same = a.id == b.id && a.primitive == b.primitive && a.geometry == b.geometry &&
                              std::fabs(a.t - b.t) <= 1e-6f * std::max(1.0f, std::fabs(a.t)) &&
                              std::fabs(a.b1 - b.b1) <= 1e-6f && std::fabs(a.b2 - b.b2) <= 1e-6f;
            if (!same && wrong++ < 8)
                std::printf("ray %u: compute (%g %g %g %g; %g %g), fragment (%g %g %g %g; %g %g)\n", i, a.t, a.id,
                            a.primitive, a.geometry, a.b1, a.b2, b.t, b.id, b.primitive, b.geometry, b.b1, b.b2);
        }
        CHECK_EQ(wrong, 0u);

        device->release(targets[0]);
        device->release(targets[1]);
        device->release(pipeline);
        device->release(fragment);
        device->release(vertex);
    }
    close(device);
}

TEST_CASE("gpu: structures released while the GPU still traces them") {
    // Released straight after the submit, before its fence: the device frees them once the work finishes.
    gpu::Device* device = open(true);
    REQUIRE(device->caps().ray_queries);
    {
        Traced t(device);
        gpu::CommandBuffer* cmd = device->acquire_command_buffer();
        REQUIRE(cmd != nullptr);
        const gpu::WriteBufferBinding out{t.hits, false};
        gpu::ComputePass* pass = device->begin_compute_pass(cmd, &out, 1);
        REQUIRE(pass != nullptr);
        device->bind_pipeline(pass, t.trace);
        device->bind_storage_buffers(pass, 0, &t.ray_buffer, 1);
        device->bind_acceleration_structures(pass, 0, &t.top, 1);
        const Params params{ray_count, 0xff, ray_width, 0};
        device->push_uniforms(cmd, gpu::ShaderStage::compute, 0, &params, sizeof params);
        device->dispatch(pass, ray_count / 64, 1, 1);
        device->end_compute_pass(pass);
        gpu::Fence* fence = device->submit_with_fence(cmd);
        REQUIRE(fence != nullptr);
        device->release(t.top);
        device->release(t.bottom);
        t.top = nullptr;
        t.bottom = nullptr;
        CHECK(device->wait(fence));
        device->release(fence);
        std::vector<Hit> hits(ray_count);
        REQUIRE_EQ(gpu::read_buffer(*device, {t.hits, 0, ray_count * sizeof(Hit)}, hits.data()), SL_OK);
        check_hits(t.scene, t.instances, t.rays, hits.data(), 0xff);
    }
    close(device);
}

#endif
