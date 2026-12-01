// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// The scene's ray structures (M6 step 17l.2), with SL_RENDER_RAY_SCENE on a device with ray queries: each rigid
// retained mesh's positions decoded once at its creation, a bottom level for each of its ranges a frame draws, built
// once, and at each present a top level of the frame's draws of the world in views from the main camera, each placed
// as that present blends its transform (render/ray_place.hpp). RayScene holds the GPU's objects, which the GPU sink
// builds in its command buffers.

#include "render/ray_place.hpp"
#include "render/sink.hpp"

#include <gpu/device.hpp>

#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>

namespace sonar::render {

// The GPU's side: a ray-input buffer for each traced mesh, a bottom level for each of its ranges drawn, and the top
// level of the latest present that drew. Made by the GPU sink at init with SL_RENDER_RAY_SCENE where the device has
// ray queries. Threads as the sink's mesh mirrors: mesh_created and mesh_destroyed on the game thread, which destroys
// a mesh only once no frame the sink may still draw refers to it; the rest on the main thread.
class RayScene {
  public:
    // trace is the sink's tracing shader (rays_trace.comp), or null where the build made none: then trace() is
    // SL_ERROR_UNSUPPORTED.
    RayScene(gpu::Device& device, uint32_t max_meshes, const sl_shader_blob_set* trace);
    ~RayScene();
    RayScene(const RayScene&) = delete;
    RayScene& operator=(const RayScene&) = delete;

    // False when out of memory at construction.
    bool ok() const { return !meshes_.empty(); }

    // A retained mesh made: a traceable one's positions decoded into a new ray-input buffer, which stage(id, buffer,
    // bytes, size) copies to the GPU before the next command buffer the sink records. A mesh rays do not see is left
    // untraced; one whose buffer could not be made or staged too, logged.
    template <class Stage>
    void mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices, Stage&& stage) {
        Traced* t = slot(id);
        if (!t || !ray_traceable(mesh) || !vertices || (mesh.index_format != SL_INDEX_NONE && !indices))
            return;
        Vector<uint8_t> bytes;
        RayPositions layout;
        if (!ray_positions(mesh, vertices, indices, bytes, layout) || !make_buffer(*t, bytes.size()) ||
            !stage(id, t->buffer, bytes.data(), static_cast<uint32_t>(bytes.size()))) {
            missed(mesh);
            drop(*t);
            return;
        }
        t->layout = layout;
        t->id = id;
    }
    // A retained mesh destroyed: its buffer and bottom levels released at the next build, which leaves them out of the
    // top level, and freed once the GPU is done with them.
    void mesh_destroyed(uint32_t id);
    // Whether a mesh's ranges are traced. Main thread.
    bool traced(uint32_t id) const;

    // The draws of the next build, placed at a present (place_ray_draws).
    Vector<RayDraw>& draws() { return draws_; }

    // Records the builds of the draws' new bottom levels and of a top level over the draws in cmd, outside any pass,
    // after the copies that staged their meshes. A draw whose bottom level cannot be made is left out, logged once.
    // Then submitted(cmd's submission) once cmd is submitted or cancelled. False, with nothing recorded, when the
    // top level could not be made or the builds not recorded: nothing is traced until a build succeeds.
    bool build(gpu::CommandBuffer* cmd);
    // After build: whether its command buffer was submitted. The levels it built count as built from here, the top
    // level the one traced; a cancelled build's are built again by the next.
    void submitted(bool ok);

    // sl_render_trace_rays against the latest top level submitted, waiting for the GPU: SL_ERROR_NOT_FOUND before
    // one is.
    sl_result trace(const sl_ray* rays, uint32_t count, uint32_t mask, sl_ray_hit* hits);

    // For the proof: bottom levels made, the bytes of the ray-input buffers, and the instances of the top level
    // traced.
    uint32_t bottom_count() const { return bottom_count_.load(std::memory_order_relaxed); }
    uint64_t input_bytes() const { return input_bytes_.load(std::memory_order_relaxed); }
    uint32_t instance_count() const {
        return top_valid_.load(std::memory_order_relaxed) ? static_cast<uint32_t>(built_.size()) : 0;
    }

  private:
    struct Bottom {
        uint32_t first = 0, count = 0;
        gpu::AccelerationStructure* structure = nullptr;
        bool built = false;
        bool pending = false; // in the build recorded and not yet submitted
        bool failed = false;  // could not be made: its draws are left out
    };
    struct Traced {
        uint32_t id = 0; // its mesh's handle while traced; 0: none
        gpu::Buffer* buffer = nullptr;
        uint32_t bytes = 0;
        RayPositions layout;
        Vector<Bottom> bottoms;
    };
    struct Pending {
        uint32_t slot, bottom;
    };

    Traced* slot(uint32_t id);
    bool make_buffer(Traced& t, size_t size);
    // Its buffer and bottom levels released, or retired for the next build to release where retire.
    void drop(Traced& t, bool retire = false);
    bool release_retired(); // whether there were any
    void missed(const Mesh& mesh);
    // The bottom level of a traced mesh's range, made when it is new; null when it cannot be.
    Bottom* bottom(Traced& t, uint32_t first, uint32_t count, uint32_t& index);
    gpu::TriangleGeometry geometry(const Traced& t, uint32_t first, uint32_t count) const;

    gpu::Device& device_;
    gpu::ComputePipeline* trace_ = nullptr;
    Vector<Traced> meshes_; // by handle index
    Vector<RayDraw> draws_;
    Vector<RayDraw> built_; // the draws of the top level traced, by instance
    Vector<gpu::AccelerationInstance> instances_;
    Vector<gpu::AccelerationBuild> builds_;
    Vector<gpu::TriangleGeometry> geometries_;
    Vector<Pending> pending_;         // the bottom levels the last build recorded
    Vector<uint32_t> instance_draws_; // the last build's instances' draws, as indices in draws_
    gpu::AccelerationStructure* top_ = nullptr;
    uint32_t top_capacity_ = 0;
    bool top_pending_ = false;
    std::atomic<bool> top_valid_{false};
    std::mutex retire_mutex_; // guards retired_ between mesh_destroyed and build
    Vector<gpu::Buffer*> retired_buffers_;
    Vector<gpu::AccelerationStructure*> retired_structures_;
    bool missed_logged_ = false;
    bool bottom_logged_ = false;
    std::atomic<uint32_t> bottom_count_{0};
    std::atomic<uint64_t> input_bytes_{0};
};

} // namespace sonar::render
