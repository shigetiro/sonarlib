// Resources as the render module keeps them, and the sink interface frames go to (render.h, Sinks).
//
// A sink is where frames end: the null sink checks and hashes them; a GPU sink (M2) will mirror resources into
// device objects and draw resolved frames. The renderer calls a sink from two threads, never at once for the same
// call: resource calls and submitted() on the game thread, present() on the main thread.
#pragma once

#include "render/frame.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

constexpr uint32_t debug_name_max = 32; // including the NUL

struct Mesh {
    uint32_t vertex_count = 0;
    uint32_t vertex_stride = 0;
    uint32_t index_count = 0;
    sl_index_format index_format = SL_INDEX_NONE;
    sl_primitive primitive = SL_PRIMITIVE_TRIANGLES;
    uint32_t attribute_count = 0;
    sl_vertex_attribute attributes[SL_MESH_MAX_ATTRIBUTES] = {};
    char name[debug_name_max] = {};
    // Once released, frames up to last_serial, the last frame begun at the release, may still draw it.
    bool released = false;
    uint64_t last_serial = 0;

    // What ranges count: indices, or vertices for an unindexed mesh.
    uint32_t element_count() const { return index_format == SL_INDEX_NONE ? vertex_count : index_count; }
};

struct Material {
    sl_blend blend = SL_BLEND_OPAQUE;
    sl_cull cull = SL_CULL_BACK;
    uint32_t flags = 0;
    float alpha_cutoff = 0.0f;
    char name[debug_name_max] = {};
    bool released = false;
    uint64_t last_serial = 0;
};

// The game thread's resource tables.
struct Resources {
    HandlePool<Mesh, 256> meshes;
    HandlePool<Material, 256> materials;

    // The resource a frame of `serial` may use: alive, and not released before that frame began. nullptr for a
    // zero, stale or released handle.
    const Mesh* mesh(uint32_t id, uint64_t serial) const {
        const Mesh* m = meshes.get(id);
        return m && (!m->released || serial <= m->last_serial) ? m : nullptr;
    }
    const Material* material(uint32_t id, uint64_t serial) const {
        const Material* m = materials.get(id);
        return m && (!m->released || serial <= m->last_serial) ? m : nullptr;
    }
};

class RenderSink {
  public:
    virtual ~RenderSink() = default;

    // Destroys and frees the sink, which mem_new made: mem_delete needs the dynamic type. Main thread.
    virtual void destroy() = 0;

    // Game thread. Destroyed only once no frame the sink may still see refers to the resource.
    virtual void mesh_created(uint32_t id, const Mesh& mesh) = 0;
    virtual void mesh_destroyed(uint32_t id) = 0;
    virtual void material_created(uint32_t id, const Material& material) = 0;
    virtual void material_destroyed(uint32_t id) = 0;

    // Game thread, at sl_frame_submit, after the frame's derived data is ready and before the presenter can see
    // it. Checks the frame and sets frame.problems, and frame.hash when hashing is on.
    virtual void submitted(Frame& frame, const Resources& resources) = 0;

    // Main thread: present the resolved frame.
    virtual void present(const sl_resolved_frame& frame) = 0;
};

} // namespace sonar::render
