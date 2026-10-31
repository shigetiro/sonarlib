// Resources as the render module keeps them, and the sink interface frames go to (render.h, Sinks).
//
// A sink is where frames end: the null sink checks and hashes them; the GPU sink also mirrors resources into device
// objects and draws resolved frames. The renderer calls a sink from two threads, never at once for the same call:
// resource calls and submitted() on the game thread, present() and read_pixels() on the main thread.
#pragma once

#include "render/frame.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

constexpr uint32_t debug_name_max = 32; // including the NUL

// Bytes of one attribute of an sl_vertex_format; 0 for an unknown format.
inline uint32_t vertex_format_size(uint32_t format) {
    switch (format) {
    case SL_VERTEX_FLOAT1: return 4;
    case SL_VERTEX_FLOAT2: return 8;
    case SL_VERTEX_FLOAT3: return 12;
    case SL_VERTEX_FLOAT4: return 16;
    case SL_VERTEX_UNORM8X4:
    case SL_VERTEX_UINT8X4:
    case SL_VERTEX_SNORM16X2: return 4;
    case SL_VERTEX_SNORM16X4: return 8;
    }
    return 0;
}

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

    // Game thread. Destroyed only once no frame the sink may still see refers to the resource. A mesh's data, when
    // not null, is read during the call only: vertex_count * vertex_stride bytes of vertices, and index_count
    // indices of index_format.
    virtual void mesh_created(uint32_t id, const Mesh& mesh, const void* vertices, const void* indices) = 0;
    virtual void mesh_destroyed(uint32_t id) = 0;
    virtual void material_created(uint32_t id, const Material& material) = 0;
    virtual void material_destroyed(uint32_t id) = 0;

    // Game thread, at sl_frame_submit, after the frame's derived data is ready and before the presenter can see
    // it. Checks the frame and sets frame.problems, frame.draw_ok, and frame.hash when hashing is on.
    virtual void submitted(Frame& frame, const Resources& resources) = 0;

    // Main thread: present the resolved frame, resolved from `current`. Draws that failed the checks at submit are
    // skipped: their handles may name resources the game thread is replacing.
    virtual void present(const sl_resolved_frame& frame, const Frame& current) = 0;
    // Main thread: sl_render_read_pixels, with its arguments checked.
    virtual sl_result read_pixels(void* out, uint32_t row_bytes) {
        (void)out;
        (void)row_bytes;
        return SL_ERROR_UNSUPPORTED;
    }
    // Any thread: fills the sink's own fields of out, which the renderer filled before.
    virtual void stats(sl_render_stats& out) const { (void)out; }
};

} // namespace sonar::render
