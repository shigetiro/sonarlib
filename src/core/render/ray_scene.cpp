// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/ray_scene.hpp"

#include "render/classes.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace sonar::render {
namespace {

// The ray shader's records (rays_trace.comp.glsl).
struct RayRecord {
    float origin_tmin[4];
    float direction_tmax[4];
};
static_assert(sizeof(RayRecord) == 32 && sizeof(sl_ray) == 32);
struct HitRecord {
    float t;
    uint32_t draw;
    uint32_t primitive;
    uint32_t unused;
    float barycentrics[2];
    float unused2[2];
};
static_assert(sizeof(HitRecord) == 32);

// The most rays one trace dispatches: 65535 groups of 64.
constexpr uint32_t max_rays = 65535u * 64u;
// An instance's custom index has 24 bits.
constexpr uint32_t max_instances = 1u << 24;

const sl_vertex_attribute* ray_position(const Mesh& m) {
    for (uint32_t a = 0; a < m.attribute_count; ++a)
        if (m.attributes[a].semantic == SL_VERTEX_POSITION)
            return shape_position(static_cast<uint32_t>(m.attributes[a].format)) ? &m.attributes[a] : nullptr;
    return nullptr;
}

bool finite_ray(const sl_ray& r) {
    for (int i = 0; i < 3; ++i)
        if (!std::isfinite(r.origin[i]) || !std::isfinite(r.direction[i]))
            return false;
    return std::isfinite(r.t_min) && std::isfinite(r.t_max) && r.t_min >= 0.0f && r.t_min <= r.t_max;
}

} // namespace

uint8_t ray_mask(uint32_t cls, RayCover cover) {
    if (cls == SL_DRAW_CLASS_WATER)
        return SL_RAY_MASK_WATER;
    if (cls != SL_DRAW_CLASS_WORLD && cls != SL_DRAW_CLASS_CHARACTER && cls != SL_DRAW_CLASS_UNKNOWN)
        return 0;
    if (cover == RayCover::blended)
        return SL_RAY_MASK_BLENDED;
    if (cover == RayCover::cutout)
        return SL_RAY_MASK_CUTOUT;
    if (cls == SL_DRAW_CLASS_WORLD)
        return SL_RAY_MASK_WORLD;
    return cls == SL_DRAW_CLASS_CHARACTER ? SL_RAY_MASK_CHARACTER : SL_RAY_MASK_UNKNOWN;
}

bool ray_traceable(const Mesh& m) {
    if (m.primitive != SL_PRIMITIVE_TRIANGLES || !m.vertex_count || m.terms || m.morph_target_count ||
        m.highest_joint != 0)
        return false;
    for (uint32_t a = 0; a < m.attribute_count; ++a)
        if (m.attributes[a].semantic == SL_VERTEX_WEIGHTS)
            return false;
    return ray_position(m) != nullptr;
}

bool ray_positions(const Mesh& m, const void* vertices, const void* indices, Vector<uint8_t>& out,
                   RayPositions& layout) {
    out.clear();
    layout = {};
    const bool indexed = m.index_format != SL_INDEX_NONE;
    if (!ray_traceable(m) || !vertices || (indexed && (!indices || !m.index_count)))
        return false;
    const sl_vertex_attribute* position = ray_position(m);
    const uint32_t format = static_cast<uint32_t>(position->format);
    const uint64_t vertex_count = uint64_t{m.vertex_count} + (indexed ? 1u : 0u);
    const uint64_t vertex_bytes = vertex_count * 12u;
    const uint64_t total = vertex_bytes + (indexed ? uint64_t{m.index_count} * 4u : 0u);
    if (total > UINT32_MAX || !out.resize(static_cast<size_t>(total)))
        return false;
    uint8_t* o = out.data();
    const auto* from = static_cast<const uint8_t*>(vertices);
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();
    const float inactive[3] = {nan, nan, nan};
    for (uint32_t v = 0; v < m.vertex_count; ++v) {
        float q[3];
        if (!read_position(from + size_t{v} * m.vertex_stride + position->offset, format, q))
            std::memcpy(q, inactive, sizeof q);
        std::memcpy(o + size_t{v} * 12u, q, 12);
    }
    if (indexed) {
        std::memcpy(o + size_t{m.vertex_count} * 12u, inactive, 12);
        const auto* in = static_cast<const uint8_t*>(indices);
        uint8_t* to = o + vertex_bytes;
        for (uint32_t i = 0; i < m.index_count; ++i) {
            uint32_t x;
            if (m.index_format == SL_INDEX_U16) {
                uint16_t s;
                std::memcpy(&s, in + size_t{i} * 2u, 2);
                x = s;
            } else {
                std::memcpy(&x, in + size_t{i} * 4u, 4);
            }
            x = std::min(x, m.vertex_count);
            std::memcpy(to + size_t{i} * 4u, &x, 4);
        }
    }
    layout.vertex_count = static_cast<uint32_t>(vertex_count);
    layout.index_count = indexed ? m.index_count : 0;
    layout.index_offset = indexed ? static_cast<uint32_t>(vertex_bytes) : 0;
    return true;
}

RayScene::RayScene(gpu::Device& device, uint32_t max_meshes, const sl_shader_blob_set* trace) : device_(device) {
    if (!meshes_.resize(max_meshes)) {
        meshes_.reset();
        return;
    }
    if (trace) {
        trace_ = gpu::create_compute_pipeline(device_, *trace);
        if (!trace_)
            SL_WARN("render", "the GPU sink cannot make its ray shader: rays are not traced");
    }
}

RayScene::~RayScene() {
    for (Traced& t : meshes_)
        drop(t);
    release_retired();
    if (top_)
        device_.release(top_);
    if (trace_)
        device_.release(trace_);
}

RayScene::Traced* RayScene::slot(uint32_t id) {
    const uint32_t i = handle_index(id);
    return id && i < meshes_.size() ? &meshes_[i] : nullptr;
}

bool RayScene::traced(uint32_t id) const {
    const uint32_t i = handle_index(id);
    return id && i < meshes_.size() && meshes_[i].id == id;
}

bool RayScene::make_buffer(Traced& t, size_t size) {
    gpu::BufferDesc desc{};
    desc.usage = gpu::buffer_ray_input;
    desc.size = static_cast<uint32_t>(size);
    desc.debug_name = "ray positions";
    t.buffer = device_.create_buffer(desc);
    if (!t.buffer)
        return false;
    t.bytes = desc.size;
    input_bytes_.fetch_add(size, std::memory_order_relaxed);
    return true;
}

void RayScene::drop(Traced& t, bool retire) {
    std::unique_lock<std::mutex> lock(retire_mutex_, std::defer_lock);
    if (retire)
        lock.lock();
    for (Bottom& b : t.bottoms) {
        if (!b.structure)
            continue;
        if (!retire || !retired_structures_.push_back(b.structure))
            device_.release(b.structure);
        bottom_count_.fetch_sub(1, std::memory_order_relaxed);
    }
    if (t.buffer) {
        if (!retire || !retired_buffers_.push_back(t.buffer))
            device_.release(t.buffer);
        input_bytes_.fetch_sub(t.bytes, std::memory_order_relaxed);
    }
    t.bottoms.reset();
    t.buffer = nullptr;
    t.bytes = 0;
    t.layout = {};
    t.id = 0;
}

bool RayScene::release_retired() {
    std::lock_guard<std::mutex> lock(retire_mutex_);
    const bool any = !retired_structures_.empty() || !retired_buffers_.empty();
    for (gpu::AccelerationStructure* s : retired_structures_)
        device_.release(s);
    for (gpu::Buffer* b : retired_buffers_)
        device_.release(b);
    retired_structures_.clear();
    retired_buffers_.clear();
    return any;
}

void RayScene::missed(const Mesh& mesh) {
    if (missed_logged_)
        return;
    missed_logged_ = true;
    SL_WARN("render", "rays cannot see mesh %s: its positions could not be put on the GPU (logged once)", mesh.name);
}

void RayScene::mesh_destroyed(uint32_t id) {
    Traced* t = slot(id);
    if (t && t->id == id)
        drop(*t, true);
}

gpu::TriangleGeometry RayScene::geometry(const Traced& t, uint32_t first, uint32_t count) const {
    gpu::TriangleGeometry g{};
    g.vertices = t.buffer;
    g.vertex_stride = 12;
    g.opaque = true;
    g.triangle_count = count / 3;
    if (t.layout.index_count) {
        g.vertex_count = t.layout.vertex_count;
        g.indices = t.buffer;
        g.index_offset = t.layout.index_offset + first * 4u;
        g.index_size = gpu::IndexSize::u32;
    } else {
        g.vertex_offset = first * 12u;
        g.vertex_count = count;
    }
    return g;
}

RayScene::Bottom* RayScene::bottom(Traced& t, uint32_t first, uint32_t count, uint32_t& index) {
    for (uint32_t i = 0; i < t.bottoms.size(); ++i) {
        if (t.bottoms[i].first == first && t.bottoms[i].count == count) {
            index = i;
            return t.bottoms[i].failed ? nullptr : &t.bottoms[i];
        }
    }
    const uint64_t end = uint64_t{first} + count;
    Bottom* b = t.bottoms.emplace_back();
    if (!b)
        return nullptr;
    index = static_cast<uint32_t>(t.bottoms.size() - 1);
    b->first = first;
    b->count = count;
    // A range past the mesh's elements is left out, as the sink leaves its draws.
    if (end > (t.layout.index_count ? t.layout.index_count : t.layout.vertex_count)) {
        b->failed = true;
        return nullptr;
    }
    const gpu::TriangleGeometry g = geometry(t, first, count);
    gpu::AccelerationStructureDesc desc{};
    desc.level = gpu::AccelerationLevel::bottom;
    desc.geometries = &g;
    desc.geometry_count = 1;
    desc.debug_name = "ray bottom level";
    b->structure = device_.create_acceleration_structure(desc);
    if (!b->structure) {
        b->failed = true;
        if (!bottom_logged_) {
            bottom_logged_ = true;
            SL_WARN("render",
                    "the GPU cannot make a bottom level for mesh range %u+%u: rays do not see it (logged once)", first,
                    count);
        }
        return nullptr;
    }
    bottom_count_.fetch_add(1, std::memory_order_relaxed);
    return b;
}

bool RayScene::build(gpu::CommandBuffer* cmd) {
    // A top level built with a released mesh's bottom levels is not traced again.
    if (release_retired())
        top_valid_.store(false, std::memory_order_relaxed);
    pending_.clear();
    instances_.clear();
    builds_.clear();
    geometries_.clear();
    top_pending_ = false;
    if (!cmd || draws_.size() > max_instances)
        return false;

    // The draws' bottom levels, each new one built once though drawn many times.
    if (!instances_.reserve(draws_.size()))
        return false;
    for (uint32_t d = 0; d < draws_.size(); ++d) {
        const RayDraw& r = draws_[d];
        Traced* t = slot(r.mesh);
        if (!t || t->id != r.mesh)
            continue;
        uint32_t index = 0;
        Bottom* b = bottom(*t, r.first, r.count, index);
        if (!b)
            continue;
        if (!b->built && !b->pending) {
            if (!pending_.push_back({handle_index(r.mesh), index}))
                break;
            b->pending = true;
        }
        gpu::AccelerationInstance* in = instances_.emplace_back();
        std::memcpy(in->transform, r.transform, sizeof in->transform);
        in->id = d;
        in->mask = r.mask;
        in->flags = gpu::instance_cull_disable | gpu::instance_force_opaque;
        in->bottom = b->structure;
    }

    const auto undo = [this] {
        for (const Pending& p : pending_)
            meshes_[p.slot].bottoms[p.bottom].pending = false;
        pending_.clear();
        return false;
    };
    const uint32_t instance_count = static_cast<uint32_t>(instances_.size());
    if (instance_count > top_capacity_) {
        if (top_)
            device_.release(top_);
        top_ = nullptr;
        top_capacity_ = 0;
        uint32_t capacity = 64;
        while (capacity < instance_count)
            capacity *= 2;
        gpu::AccelerationStructureDesc desc{};
        desc.level = gpu::AccelerationLevel::top;
        desc.flags = gpu::accel_fast_build;
        desc.max_instances = capacity;
        desc.debug_name = "ray top level";
        top_ = device_.create_acceleration_structure(desc);
        if (!top_) {
            SL_WARN("render", "the GPU cannot make a top level of %u instances: rays are not traced", capacity);
            return undo();
        }
        top_capacity_ = capacity;
    }

    if (!geometries_.reserve(pending_.size()) || !builds_.reserve(pending_.size() + 1))
        return undo();
    for (const Pending& p : pending_) {
        const Traced& t = meshes_[p.slot];
        const Bottom& b = t.bottoms[p.bottom];
        const gpu::TriangleGeometry* g = geometries_.emplace_back(geometry(t, b.first, b.count));
        if (!g || !builds_.push_back({b.structure, false, g, 1, nullptr, 0}))
            return undo();
    }
    if (instance_count && !builds_.push_back({top_, false, nullptr, 0, instances_.data(), instance_count}))
        return undo();
    if (!builds_.empty() &&
        !device_.build_acceleration_structures(cmd, builds_.data(), static_cast<uint32_t>(builds_.size())))
        return undo();
    top_pending_ = true;
    return true;
}

void RayScene::submitted(bool ok) {
    for (const Pending& p : pending_) {
        Bottom& b = meshes_[p.slot].bottoms[p.bottom];
        b.pending = false;
        b.built = b.built || ok;
    }
    pending_.clear();
    if (!top_pending_)
        return;
    top_pending_ = false;
    if (ok)
        built_.swap(draws_);
    top_valid_.store(ok, std::memory_order_relaxed);
}

sl_result RayScene::trace(const sl_ray* rays, uint32_t count, uint32_t mask, sl_ray_hit* hits) {
    if (!trace_)
        return SL_ERROR_UNSUPPORTED;
    if ((count && (!rays || !hits)) || count > max_rays)
        return SL_ERROR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i)
        if (!finite_ray(rays[i]))
            return SL_ERROR_INVALID_ARGUMENT;
    if (!top_valid_.load(std::memory_order_relaxed))
        return SL_ERROR_NOT_FOUND;
    for (uint32_t i = 0; i < count; ++i)
        hits[i] = sl_ray_hit{-1.0f, 0, 0, 0, {0.0f, 0.0f}};
    if (!count || built_.empty() || !(mask & 0xFFu))
        return SL_OK;

    const uint32_t bytes = count * static_cast<uint32_t>(sizeof(RayRecord));
    gpu::Buffer* ray_buffer = device_.create_buffer({gpu::buffer_compute_read, bytes, "traced rays"});
    gpu::Buffer* hit_buffer = device_.create_buffer({gpu::buffer_compute_write, bytes, "ray hits"});
    gpu::TransferBuffer* up = device_.create_transfer_buffer({gpu::TransferUsage::upload, bytes, "traced rays"});
    gpu::TransferBuffer* down = device_.create_transfer_buffer({gpu::TransferUsage::download, bytes, "ray hits"});
    sl_result result = SL_ERROR_OUT_OF_MEMORY;
    gpu::CommandBuffer* cmd = nullptr;
    gpu::Fence* fence = nullptr;
    if (ray_buffer && hit_buffer && up && down) {
        if (void* to = device_.map(up, false)) {
            std::memcpy(to, rays, bytes); // sl_ray is RayRecord, field for field
            device_.unmap(up);
            cmd = device_.acquire_command_buffer();
        }
    }
    if (cmd) {
        gpu::CopyPass* copy = device_.begin_copy_pass(cmd);
        bool ok = copy && device_.upload(copy, up, 0, {ray_buffer, 0, bytes}, false);
        if (copy)
            device_.end_copy_pass(copy);
        const gpu::WriteBufferBinding written{hit_buffer, false};
        gpu::ComputePass* pass = ok ? device_.begin_compute_pass(cmd, &written, 1) : nullptr;
        if (pass) {
            device_.bind_pipeline(pass, trace_);
            device_.bind_storage_buffers(pass, 0, &ray_buffer, 1);
            device_.bind_acceleration_structures(pass, 0, &top_, 1);
            const uint32_t params[4] = {count, mask & 0xFFu, 0, 0};
            device_.push_uniforms(cmd, gpu::ShaderStage::compute, 0, params, sizeof params);
            device_.dispatch(pass, (count + 63) / 64, 1, 1);
            device_.end_compute_pass(pass);
            copy = device_.begin_copy_pass(cmd);
            ok = copy && device_.download(copy, {hit_buffer, 0, bytes}, down, 0);
            if (copy)
                device_.end_copy_pass(copy);
        } else {
            ok = false;
        }
        if (ok) {
            fence = device_.submit_with_fence(cmd);
        } else {
            device_.cancel(cmd);
            result = SL_ERROR_IO;
        }
    }
    if (fence) {
        if (device_.wait(fence)) {
            if (const void* from = device_.map(down, false)) {
                const auto* records = static_cast<const HitRecord*>(from);
                for (uint32_t i = 0; i < count; ++i) {
                    const HitRecord& h = records[i];
                    if (h.t < 0.0f || h.draw >= built_.size())
                        continue;
                    const RayDraw& r = built_[h.draw];
                    hits[i] = sl_ray_hit{h.t, r.draw, h.primitive, r.mask, {h.barycentrics[0], h.barycentrics[1]}};
                }
                device_.unmap(down);
                result = SL_OK;
            }
        } else {
            result = SL_ERROR_IO;
        }
        device_.release(fence);
    }
    if (ray_buffer)
        device_.release(ray_buffer);
    if (hit_buffer)
        device_.release(hit_buffer);
    if (up)
        device_.release(up);
    if (down)
        device_.release(down);
    return result;
}

} // namespace sonar::render
