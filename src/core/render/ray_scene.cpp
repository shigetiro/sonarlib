// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/ray_scene.hpp"

#include "render/classes.hpp"
#include "render/hit_records.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/log.h>

#include <algorithm>
#include <bit>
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
struct TraceHit {
    float t;
    uint32_t draw;
    uint32_t primitive;
    uint32_t unused;
    float barycentrics[2];
    float unused2[2];
};
static_assert(sizeof(TraceHit) == 32);

// The most rays one trace dispatches: 65535 groups of 64.
constexpr uint32_t max_rays = 65535u * 64u;
// An instance's custom index has 24 bits.
constexpr uint32_t max_instances = 1u << 24;
// A skinned bottom level is built afresh after this many refits, which loosen it as its vertices move; and released
// once this many builds have not placed it.
constexpr uint32_t max_refits = 120;
constexpr uint64_t skinned_idle = 120;
// The mask bits that name a draw's kind (SL_RAY_MASK_WORLD to BLENDED), which a hit reports.
constexpr uint32_t ray_kinds = 0x3Fu;
// The cut-outs' words at most: 128 MiB, a storage buffer every GPU with ray queries binds whole.
constexpr uint32_t max_cutout_words = 1u << 25;

// Tested cut-outs and blended/emissive draws are non-opaque candidates so ray queries can alpha-test cut-outs and
// accumulate translucent/additive layers in front of opaque geometry without blocking shadow or opaque rays.
uint8_t instance_flags(const RayDraw& r) {
    const bool non_opaque = r.cover == RayCover::cutout || r.cover == RayCover::blended;
    return static_cast<uint8_t>(gpu::instance_cull_disable |
                                (non_opaque ? gpu::instance_force_no_opaque : gpu::instance_force_opaque));
}
// The skinning shader's parameters (rays_skin.comp.glsl).
struct SkinParams {
    uint32_t vertex_count, terms_at, handle_first, handle_count, out_at, transform_count, morph_at, morph_stride;
    uint32_t morph_position, morph_terms, unused0, unused1;
};

const sl_vertex_attribute* ray_position(const Mesh& m) {
    const sl_vertex_attribute* const attrs = mesh_attributes(m);
    if (!attrs)
        return nullptr;
    for (uint32_t a = 0; a < m.attribute_count; ++a)
        if (attrs[a].semantic == SL_VERTEX_POSITION)
            return shape_position(static_cast<uint32_t>(attrs[a].format)) ? &attrs[a] : nullptr;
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
    if (cls == SL_DRAW_CLASS_EFFECT)
        return cover == RayCover::blended ? SL_RAY_MASK_BLENDED : 0;
    if (cls != SL_DRAW_CLASS_WORLD && cls != SL_DRAW_CLASS_CHARACTER && cls != SL_DRAW_CLASS_UNKNOWN)
        return 0;
    if (cover == RayCover::blended)
        return SL_RAY_MASK_BLENDED;
    if (ray_cutout(cover))
        return SL_RAY_MASK_CUTOUT;
    if (cls == SL_DRAW_CLASS_WORLD)
        return SL_RAY_MASK_WORLD;
    return cls == SL_DRAW_CLASS_CHARACTER ? SL_RAY_MASK_CHARACTER : SL_RAY_MASK_UNKNOWN;
}

RayKind ray_kind(const Mesh& m) {
    if (m.primitive != SL_PRIMITIVE_TRIANGLES || !m.vertex_count)
        return RayKind::none;
    if (m.terms)
        return m.term_count ? RayKind::skinned : RayKind::none;
    if (!ray_position(m))
        return RayKind::none;
    const sl_vertex_attribute* const attrs = mesh_attributes(m);
    const sl_vertex_attribute* joints = attrs ? mesh_attribute(attrs, m.attribute_count, SL_VERTEX_JOINTS) : nullptr;
    const sl_vertex_attribute* weights = attrs ? mesh_attribute(attrs, m.attribute_count, SL_VERTEX_WEIGHTS) : nullptr;
    if (weights)
        return joints && joints->format == SL_VERTEX_UINT8X4 && weights_format(weights->format) ? RayKind::skinned
                                                                                                : RayKind::none;
    if (m.highest_joint != 0)
        return joints && joints->format == SL_VERTEX_UINT8X4 ? RayKind::skinned : RayKind::none;
    // A rigid mesh with morph targets is skinned by joint 0, so its positions follow the present's morphs.
    return m.morph_target_count ? RayKind::skinned : RayKind::rigid;
}

bool ray_traceable(const Mesh& m) { return ray_kind(m) == RayKind::rigid; }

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

bool ray_skin(const Mesh& m, const void* vertices, const void* indices, const uint32_t* term_starts,
              const sl_mesh_term* terms, Vector<uint8_t>& out, RaySkin& layout) {
    out.clear();
    layout = {};
    const bool indexed = m.index_format != SL_INDEX_NONE;
    if (ray_kind(m) != RayKind::skinned || (m.terms ? !term_starts || !terms : !vertices) ||
        (indexed && (!indices || !m.index_count)))
        return false;
    const uint32_t vertex_count = m.vertex_count;
    constexpr float nan = std::numeric_limits<float>::quiet_NaN();

    // The terms: as given, or a vertex's joint alone, or each of its joints of nonzero weight.
    const sl_vertex_attribute* const attrs = mesh_attributes(m);
    const sl_vertex_attribute* position = m.terms ? nullptr : ray_position(m);
    const sl_vertex_attribute* joints =
        (m.terms || !attrs) ? nullptr : mesh_attribute(attrs, m.attribute_count, SL_VERTEX_JOINTS);
    const sl_vertex_attribute* weights =
        (m.terms || !attrs) ? nullptr : mesh_attribute(attrs, m.attribute_count, SL_VERTEX_WEIGHTS);
    const auto* from = static_cast<const uint8_t*>(vertices);
    const auto vertex = [&](uint32_t v) { return from + size_t{v} * m.vertex_stride; };
    uint64_t term_count = 0;
    if (m.terms) {
        if (term_starts[0] != 0 || term_starts[vertex_count] != m.term_count)
            return false;
        for (uint32_t v = 0; v < vertex_count; ++v)
            if (term_starts[v + 1] < term_starts[v])
                return false;
        term_count = m.term_count;
    } else if (weights) {
        for (uint32_t v = 0; v < vertex_count; ++v) {
            float w[4];
            vertex_weights(vertex(v) + weights->offset, static_cast<uint32_t>(weights->format), w);
            for (const float x : w)
                term_count += x != 0.0f ? 1u : 0u;
        }
    } else {
        term_count = vertex_count;
    }
    const uint64_t starts_words = uint64_t{vertex_count} + 1u;
    const uint64_t skin_bytes = (starts_words + term_count * 5u) * 4u;
    const uint64_t total = skin_bytes + (indexed ? uint64_t{m.index_count} * 4u : 0u);
    if (total > UINT32_MAX || !out.resize(static_cast<size_t>(total)))
        return false;
    uint8_t* o = out.data();
    const auto word = [o](uint64_t at, uint32_t x) { std::memcpy(o + at * 4u, &x, 4); };
    const auto term = [&](uint64_t at, uint32_t joint, float weight, const float p[3]) {
        word(at, joint);
        std::memcpy(o + (at + 1u) * 4u, &weight, 4);
        float q[3] = {p[0], p[1], p[2]};
        if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[2]))
            q[0] = q[1] = q[2] = nan;
        std::memcpy(o + (at + 2u) * 4u, q, 12);
    };
    uint64_t t = 0;
    for (uint32_t v = 0; v < vertex_count; ++v) {
        word(v, static_cast<uint32_t>(t));
        if (m.terms) {
            for (uint32_t i = term_starts[v]; i < term_starts[v + 1]; ++i, ++t)
                term(starts_words + t * 5u, terms[i].joint, terms[i].weight, terms[i].position);
            continue;
        }
        float p[3];
        if (!read_position(vertex(v) + position->offset, static_cast<uint32_t>(position->format), p))
            p[0] = p[1] = p[2] = nan;
        // Every joint 0 without joints past the first: a rigid mesh with morph targets.
        const uint8_t* j = m.highest_joint != 0 || weights ? vertex(v) + joints->offset : nullptr;
        if (!weights) {
            term(starts_words + t * 5u, j ? j[0] : 0u, 1.0f, p);
            ++t;
            continue;
        }
        float w[4];
        vertex_weights(vertex(v) + weights->offset, static_cast<uint32_t>(weights->format), w);
        for (uint32_t i = 0; i < 4; ++i)
            if (w[i] != 0.0f)
                term(starts_words + t++ * 5u, j[i], w[i], p);
    }
    word(vertex_count, static_cast<uint32_t>(t));
    if (indexed) {
        const auto* in = static_cast<const uint8_t*>(indices);
        uint8_t* to = o + skin_bytes;
        for (uint32_t i = 0; i < m.index_count; ++i) {
            uint32_t x;
            if (m.index_format == SL_INDEX_U16) {
                uint16_t s;
                std::memcpy(&s, in + size_t{i} * 2u, 2);
                x = s;
            } else {
                std::memcpy(&x, in + size_t{i} * 4u, 4);
            }
            x = std::min(x, vertex_count);
            std::memcpy(to + size_t{i} * 4u, &x, 4);
        }
    }
    layout.vertex_count = vertex_count;
    layout.term_count = static_cast<uint32_t>(term_count);
    layout.terms_at = static_cast<uint32_t>(starts_words);
    layout.index_count = indexed ? m.index_count : 0;
    layout.index_offset = indexed ? static_cast<uint32_t>(skin_bytes) : 0;
    layout.terms = m.terms;
    return true;
}

RayScene::RayScene(gpu::Device& device, uint32_t max_meshes, uint32_t max_textures, const sl_shader_blob_set* trace,
                   const sl_shader_blob_set* skin)
    : device_(device), words_(max_cutout_words) {
    if (!meshes_.resize(max_meshes) || !textures_.resize(max_textures)) {
        meshes_.reset();
        return;
    }
    if (trace) {
        trace_ = gpu::create_compute_pipeline(device_, *trace);
        if (!trace_)
            SL_WARN("render", "the GPU sink cannot make its ray shader: rays are not traced");
    }
    if (skin) {
        skin_ = gpu::create_compute_pipeline(device_, *skin);
        if (!skin_)
            SL_WARN("render", "the GPU sink cannot make its ray skinning shader: rays do not see skinned meshes");
    }
}

RayScene::~RayScene() {
    for (Traced& t : meshes_)
        drop(t);
    release_retired();
    for (Skinned& k : skinned_)
        device_.release(k.structure);
    if (top_)
        device_.release(top_);
    if (empty_)
        device_.release(empty_);
    if (effect_quad_blas_)
        device_.release(effect_quad_blas_);
    device_.release(effect_quad_buffer_);
    device_.release(effect_quad_transfer_);
    device_.release(skin_out_);
    device_.release(handle_buffer_);
    device_.release(handle_transfer_);
    device_.release(records_buffer_);
    device_.release(words_buffer_);
    device_.release(records_transfer_);
    device_.release(hits_buffer_);
    device_.release(hits_transfer_);
    if (trace_)
        device_.release(trace_);
    if (skin_)
        device_.release(skin_);
}

RayScene::Traced* RayScene::slot(uint32_t id) {
    const uint32_t i = handle_index(id);
    return id && i < meshes_.size() ? &meshes_[i] : nullptr;
}

RayMesh RayScene::traced(uint32_t id) const {
    const uint32_t i = handle_index(id);
    if (!id || i >= meshes_.size() || meshes_[i].id != id)
        return {};
    const Traced& t = meshes_[i];
    if (t.kind == RayKind::rigid)
        return {t.kind, t.layout.index_count ? t.layout.index_count : t.layout.vertex_count};
    return {t.kind, t.skin.index_count ? t.skin.index_count : t.skin.vertex_count};
}

bool RayScene::make_buffer(Traced& t, size_t size, RayKind kind) {
    gpu::BufferDesc desc{};
    desc.usage = kind == RayKind::skinned ? gpu::buffer_compute_read | gpu::buffer_ray_input : gpu::buffer_ray_input;
    desc.size = static_cast<uint32_t>(size);
    desc.debug_name = kind == RayKind::skinned ? "ray skin" : "ray positions";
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
    if (t.cutout.attributes != hit_none) {
        const std::lock_guard<std::mutex> words(cutout_mutex_);
        words_.free(t.cutout.attributes, t.cutout_words);
        cutout_words_.store(words_.used(), std::memory_order_relaxed);
    }
    t.cutout = {};
    t.cutout_words = 0;
    t.bottoms.reset();
    t.buffer = nullptr;
    t.bytes = 0;
    t.kind = RayKind::none;
    t.layout = {};
    t.skin = {};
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

void RayScene::put_attributes(Traced& t, const Mesh& mesh, const void* vertices, const void* indices) {
    Vector<uint8_t> bytes;
    HitAttributes layout;
    if (!hit_attributes(mesh, vertices, indices, bytes, layout))
        return;
    // Its vertices, one more of coordinates 0 and alpha 255 for an index clamped past them, then its indices.
    const uint64_t vertex_words = (uint64_t{layout.vertex_count} + 1u) * (hit_vertex_bytes / 4u);
    const uint64_t count = vertex_words + layout.index_count;
    Vector<uint32_t> words;
    if (count > max_cutout_words || !words.resize(static_cast<size_t>(count)))
        return;
    const size_t vertex_bytes = size_t{layout.vertex_count} * hit_vertex_bytes;
    std::memcpy(words.data(), bytes.data(), vertex_bytes);
    uint32_t* extra = words.data() + vertex_bytes / 4u;
    std::memset(extra, 0, hit_vertex_bytes);
    extra[5] = 0xFFFFFFFFu;
    if (layout.index_count)
        std::memcpy(words.data() + vertex_words, bytes.data() + layout.index_offset, size_t{layout.index_count} * 4u);
    CutoutMesh c;
    c.solid = cutout_solid_vertices(bytes, layout.vertex_count);
    const sl_vertex_attribute* attrs = mesh_attributes(mesh);
    c.color0 = mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_COLOR) != nullptr;
    c.color1 = mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_COLOR1) != nullptr;
    c.uv = mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_TEXCOORD) != nullptr;
    const std::lock_guard<std::mutex> lock(cutout_mutex_);
    c.attributes = words_.put(words.data(), static_cast<uint32_t>(count));
    if (c.attributes == hit_none)
        return;
    c.indices = layout.index_count ? c.attributes + static_cast<uint32_t>(vertex_words) : hit_none;
    t.cutout = c;
    t.cutout_words = static_cast<uint32_t>(count);
    cutout_words_.store(words_.used(), std::memory_order_relaxed);
}

RayScene::CutoutMesh RayScene::cutout_mesh(uint32_t id) const {
    const uint32_t i = handle_index(id);
    if (!id || i >= meshes_.size() || meshes_[i].id != id)
        return {};
    return meshes_[i].cutout;
}

RayScene::CutoutTexture RayScene::cutout_texture(uint32_t id) const {
    const uint32_t i = handle_index(id);
    if (!id || i >= textures_.size() || textures_[i].id != id)
        return {};
    return textures_[i];
}

void RayScene::texture_created(uint32_t id, const Texture& texture, const void* data) {
    Vector<uint32_t> words;
    CutoutMask mask;
    if (!cutout_mask(texture, data, words, mask))
        mask = {}; // unknown
    texture_mask(id, texture.width, texture.height, mask, words.data());
}

void RayScene::texture_mask(uint32_t id, uint32_t width, uint32_t height, const CutoutMask& mask,
                            const uint32_t* words) {
    const uint32_t i = handle_index(id);
    if (!id || i >= textures_.size())
        return;
    texture_destroyed(textures_[i].id);
    CutoutTexture made;
    made.width = width;
    made.height = height;
    made.mask = mask;
    if (made.mask.kind == CutoutMaskKind::mask) {
        const std::lock_guard<std::mutex> lock(cutout_mutex_);
        made.at = words_.put(words, cutout_mask_words(made.mask));
        if (made.at == hit_none)
            made.mask = {};
        cutout_words_.store(words_.used(), std::memory_order_relaxed);
    }
    made.id = id;
    textures_[i] = made;
}

void RayScene::texture_destroyed(uint32_t id) {
    const uint32_t i = handle_index(id);
    if (!id || i >= textures_.size() || textures_[i].id != id)
        return;
    CutoutTexture& t = textures_[i];
    if (t.at != hit_none) {
        const std::lock_guard<std::mutex> lock(cutout_mutex_);
        words_.free(t.at, cutout_mask_words(t.mask));
        cutout_words_.store(words_.used(), std::memory_order_relaxed);
    }
    t = {};
}

void RayScene::unsee_cutouts() {
    for (RayDraw& r : draws_) {
        if (r.cover == RayCover::cutout) {
            r.cover = RayCover::cutout_unseen;
            r.mask = static_cast<uint8_t>(r.mask & ~(SL_RAY_MASK_CASTS_SHADOWS | SL_RAY_MASK_OCCLUDES));
        }
    }
    records_.clear();
}

uint32_t RayScene::order_cutouts() {
    ordered_.clear();
    uint32_t n = 0;
    for (uint32_t d = 0; d < draws_.size(); ++d) {
        if (draws_[d].cover == RayCover::cutout) {
            draws_[n++] = draws_[d];
        } else if (!ordered_.push_back(draws_[d])) {
            // The tested ones moved so far are kept apart from the rest no more: none is tested.
            for (uint32_t k = 0; k < ordered_.size(); ++k)
                draws_[n + k] = ordered_[k];
            unsee_cutouts();
            return 0;
        }
    }
    for (uint32_t k = 0; k < ordered_.size(); ++k)
        draws_[n + k] = ordered_[k];
    if (!records_.resize(n)) {
        unsee_cutouts();
        return 0;
    }
    return n;
}

bool RayScene::upload_cutouts(gpu::CommandBuffer* cmd) {
    const uint64_t record_bytes = uint64_t{records_.size()} * sizeof(CutoutRecord);
    if (record_bytes > (1u << 30))
        return false;
    // The records' buffer, made at the first build so receivers always have one to read.
    if (!records_buffer_ || record_bytes > records_capacity_) {
        device_.release(records_buffer_);
        records_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(record_bytes), 4u << 10));
        records_buffer_ =
            device_.create_buffer({gpu::buffer_graphics_storage, records_capacity_, "ray cut-out records"});
        if (!records_buffer_) {
            records_capacity_ = 0;
            return false;
        }
    }
    const std::lock_guard<std::mutex> lock(cutout_mutex_);
    const uint32_t capacity = static_cast<uint32_t>(words_.words().size()) * 4u;
    if (!words_buffer_ || capacity > words_capacity_) {
        device_.release(words_buffer_);
        words_capacity_ = std::bit_ceil(std::max<uint32_t>(capacity, 64u << 10));
        words_buffer_ = device_.create_buffer({gpu::buffer_graphics_storage, words_capacity_, "ray cut-out words"});
        words_whole_ = true;
        if (!words_buffer_) {
            words_capacity_ = 0;
            return false;
        }
    }
    uint32_t first = words_.written_first(), end = words_.written_end();
    if (words_whole_) {
        first = 0;
        end = static_cast<uint32_t>(words_.words().size());
    }
    const uint64_t word_bytes = uint64_t{end - first} * 4u, bytes = record_bytes + word_bytes;
    if (!bytes)
        return true;
    if (bytes > records_transfer_capacity_) {
        device_.release(records_transfer_);
        records_transfer_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(bytes), 64u << 10));
        records_transfer_ = device_.create_transfer_buffer(
            {gpu::TransferUsage::upload, records_transfer_capacity_, "ray cut-out records and words"});
        if (!records_transfer_) {
            records_transfer_capacity_ = 0;
            return false;
        }
    }
    auto* to = static_cast<uint8_t*>(device_.map(records_transfer_, true));
    if (!to)
        return false;
    std::memcpy(to, records_.data(), static_cast<size_t>(record_bytes));
    if (word_bytes)
        std::memcpy(to + record_bytes, words_.words().data() + first, static_cast<size_t>(word_bytes));
    device_.unmap(records_transfer_);
    gpu::CopyPass* copy = device_.begin_copy_pass(cmd);
    if (!copy)
        return false;
    bool uploaded = true;
    if (record_bytes)
        uploaded =
            device_.upload(copy, records_transfer_, 0, {records_buffer_, 0, static_cast<uint32_t>(record_bytes)}, true);
    // The words in place, the rest kept.
    if (uploaded && word_bytes)
        uploaded = device_.upload(copy, records_transfer_, static_cast<uint32_t>(record_bytes),
                                  {words_buffer_, first * 4u, static_cast<uint32_t>(word_bytes)}, false);
    device_.end_copy_pass(copy);
    if (!uploaded)
        return false;
    words_.clear_written();
    words_whole_ = false;
    return true;
}

bool RayScene::upload_hits(gpu::CommandBuffer* cmd) {
    const uint64_t bytes = uint64_t{hits_.size()} * sizeof(HitRecord);
    if (bytes > (1u << 30))
        return false;
    // Made at the first build that wants them, so the pass always has one to read.
    if (!hits_buffer_ || bytes > hits_capacity_) {
        device_.release(hits_buffer_);
        hits_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(bytes), 4u << 10));
        hits_buffer_ = device_.create_buffer({gpu::buffer_graphics_storage, hits_capacity_, "ray hit records"});
        if (!hits_buffer_) {
            hits_capacity_ = 0;
            return false;
        }
    }
    if (!bytes)
        return true;
    if (bytes > hits_transfer_capacity_) {
        device_.release(hits_transfer_);
        hits_transfer_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(bytes), 16u << 10));
        hits_transfer_ =
            device_.create_transfer_buffer({gpu::TransferUsage::upload, hits_transfer_capacity_, "ray hit records"});
        if (!hits_transfer_) {
            hits_transfer_capacity_ = 0;
            return false;
        }
    }
    void* to = device_.map(hits_transfer_, true);
    if (!to)
        return false;
    std::memcpy(to, hits_.data(), static_cast<size_t>(bytes));
    device_.unmap(hits_transfer_);
    gpu::CopyPass* copy = device_.begin_copy_pass(cmd);
    if (!copy)
        return false;
    const bool uploaded =
        device_.upload(copy, hits_transfer_, 0, {hits_buffer_, 0, static_cast<uint32_t>(bytes)}, true);
    device_.end_copy_pass(copy);
    return uploaded;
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

gpu::TriangleGeometry RayScene::skinned_geometry(const Traced& t, uint32_t first, uint32_t count,
                                                 uint32_t out_at) const {
    gpu::TriangleGeometry g{};
    g.vertices = skin_out_;
    g.vertex_offset = out_at * 4u;
    g.vertex_stride = 12;
    g.opaque = true;
    g.triangle_count = count / 3;
    if (t.skin.index_count) {
        g.vertex_count = t.skin.vertex_count + 1;
        g.indices = t.buffer;
        g.index_offset = t.skin.index_offset + first * 4u;
        g.index_size = gpu::IndexSize::u32;
    } else {
        g.vertex_offset += first * 12u;
        g.vertex_count = count;
    }
    return g;
}

void RayScene::sweep_skinned() {
    for (uint32_t i = 0; i < skinned_.size();) {
        Skinned& k = skinned_[i];
        if (k.pending || serial_ - k.used <= skinned_idle) {
            ++i;
            continue;
        }
        device_.release(k.structure);
        skinned_count_.fetch_sub(1, std::memory_order_relaxed);
        bottom_count_.fetch_sub(1, std::memory_order_relaxed);
        k = skinned_[skinned_.size() - 1];
        skinned_.pop_back();
    }
}

RayScene::Skinned* RayScene::skinned(const RayDraw& r, const gpu::TriangleGeometry& g, uint32_t& index) {
    const uint32_t skeleton = handles_[r.handle_first];
    uint32_t free = UINT32_MAX;
    for (uint32_t i = 0; i < skinned_.size(); ++i) {
        const Skinned& k = skinned_[i];
        if (k.used == serial_ || k.mesh != r.mesh || k.first != r.first || k.count != r.count)
            continue;
        if (k.skeleton == skeleton) {
            free = i;
            break;
        }
        if (free == UINT32_MAX)
            free = i;
    }
    if (free == UINT32_MAX) {
        Skinned* k = skinned_.emplace_back();
        if (!k)
            return nullptr;
        gpu::AccelerationStructureDesc desc{};
        desc.level = gpu::AccelerationLevel::bottom;
        desc.flags = gpu::accel_allow_refit;
        desc.geometries = &g;
        desc.geometry_count = 1;
        desc.debug_name = "ray skinned bottom level";
        k->structure = device_.create_acceleration_structure(desc);
        if (!k->structure) {
            skinned_.pop_back();
            if (!bottom_logged_) {
                bottom_logged_ = true;
                SL_WARN("render",
                        "the GPU cannot make a bottom level for skinned mesh range %u+%u: rays do not see it (logged "
                        "once)",
                        r.first, r.count);
            }
            return nullptr;
        }
        k->mesh = r.mesh;
        k->first = r.first;
        k->count = r.count;
        skinned_count_.fetch_add(1, std::memory_order_relaxed);
        bottom_count_.fetch_add(1, std::memory_order_relaxed);
        free = static_cast<uint32_t>(skinned_.size() - 1);
    }
    Skinned& k = skinned_[free];
    k.used = serial_;
    k.skeleton = skeleton;
    index = free;
    return &k;
}

bool RayScene::skin(gpu::CommandBuffer* cmd, gpu::Buffer* transforms, uint32_t transform_count, gpu::Buffer* morphed) {
    // The positions' and the handles' buffers, grown to the build's.
    uint64_t floats = 0;
    for (const SkinOutput& o : outputs_)
        floats = std::max<uint64_t>(floats, uint64_t{o.out_at} + (uint64_t{slot(o.mesh)->skin.vertex_count} + 1u) * 3u);
    const uint64_t out_bytes = floats * 4u, handle_bytes = uint64_t{handles_.size()} * 4u;
    if (out_bytes > (1u << 31) || handle_bytes > (1u << 31))
        return false;
    if (out_bytes > skin_out_capacity_) {
        device_.release(skin_out_);
        skin_out_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(out_bytes), 64u << 10));
        skin_out_ =
            device_.create_buffer({gpu::buffer_compute_write | gpu::buffer_ray_input | gpu::buffer_graphics_storage,
                                   skin_out_capacity_, "ray skinned positions"});
        if (!skin_out_) {
            skin_out_capacity_ = 0;
            return false;
        }
    }
    if (handle_bytes > handle_capacity_) {
        device_.release(handle_buffer_);
        device_.release(handle_transfer_);
        handle_capacity_ = std::bit_ceil(std::max<uint32_t>(static_cast<uint32_t>(handle_bytes), 4u << 10));
        handle_buffer_ = device_.create_buffer({gpu::buffer_compute_read, handle_capacity_, "ray skinned handles"});
        handle_transfer_ =
            device_.create_transfer_buffer({gpu::TransferUsage::upload, handle_capacity_, "ray skinned handles"});
        if (!handle_buffer_ || !handle_transfer_) {
            device_.release(handle_buffer_);
            device_.release(handle_transfer_);
            handle_buffer_ = nullptr;
            handle_transfer_ = nullptr;
            handle_capacity_ = 0;
            return false;
        }
    }

    // The handles up, then each output skinned.
    void* to = device_.map(handle_transfer_, true);
    if (!to)
        return false;
    std::memcpy(to, handles_.data(), static_cast<size_t>(handle_bytes));
    device_.unmap(handle_transfer_);
    gpu::CopyPass* copy = device_.begin_copy_pass(cmd);
    if (!copy)
        return false;
    const bool uploaded =
        device_.upload(copy, handle_transfer_, 0, {handle_buffer_, 0, static_cast<uint32_t>(handle_bytes)}, true);
    device_.end_copy_pass(copy);
    if (!uploaded)
        return false;
    gpu::DebugGroup group(device_, cmd, "ray_skin_compute");
    const gpu::WriteBufferBinding written{skin_out_, true};
    gpu::ComputePass* pass = device_.begin_compute_pass(cmd, &written, 1);
    if (!pass)
        return false;
    device_.bind_pipeline(pass, skin_);
    for (const SkinOutput& o : outputs_) {
        const Traced& t = *slot(o.mesh);
        // An output not morphed binds its skin in the morphs' place, which the shader does not read then.
        const bool morph = morphed && o.morph.at != RayMorph::none;
        gpu::Buffer* const buffers[4] = {t.buffer, transforms, handle_buffer_, morph ? morphed : t.buffer};
        device_.bind_storage_buffers(pass, 0, buffers, 4);
        const SkinParams params{t.skin.vertex_count,
                                t.skin.terms_at,
                                o.handle_first,
                                o.handle_count,
                                o.out_at,
                                transform_count,
                                morph ? o.morph.at : RayMorph::none,
                                o.morph.stride,
                                o.morph.position,
                                t.skin.terms ? 1u : 0u,
                                0,
                                0};
        device_.push_uniforms(cmd, gpu::ShaderStage::compute, 0, &params, sizeof params);
        device_.dispatch(pass, (t.skin.vertex_count + 1 + 63) / 64, 1, 1);
    }
    device_.end_compute_pass(pass);
    return true;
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

gpu::TriangleGeometry RayScene::effect_quad_geometry() const {
    gpu::TriangleGeometry g{};
    g.vertices = effect_quad_buffer_;
    g.vertex_stride = 12;
    g.vertex_count = 18;
    g.triangle_count = 6;
    g.opaque = true;
    return g;
}

bool RayScene::ensure_effect_quad(gpu::CommandBuffer* cmd) {
    // 3 orthogonal unit quads spanning [-1, 1]^2 (XY at z=0, YZ at x=0, XZ at y=0): 6 triangles, 18 vertices.
    struct QuadVert {
        float p[3];
        float uv[2];
    };
    static constexpr QuadVert k_verts[18] = {
        // Plane 0: XY (normal +Z)
        {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f}},
        {{1.0f, -1.0f, 0.0f}, {1.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
        {{-1.0f, -1.0f, 0.0f}, {0.0f, 0.0f}},
        {{1.0f, 1.0f, 0.0f}, {1.0f, 1.0f}},
        {{-1.0f, 1.0f, 0.0f}, {0.0f, 1.0f}},
        // Plane 1: YZ (normal +X)
        {{0.0f, -1.0f, -1.0f}, {0.0f, 0.0f}},
        {{0.0f, -1.0f, 1.0f}, {1.0f, 0.0f}},
        {{0.0f, 1.0f, 1.0f}, {1.0f, 1.0f}},
        {{0.0f, -1.0f, -1.0f}, {0.0f, 0.0f}},
        {{0.0f, 1.0f, 1.0f}, {1.0f, 1.0f}},
        {{0.0f, 1.0f, -1.0f}, {0.0f, 1.0f}},
        // Plane 2: XZ (normal +Y)
        {{-1.0f, 0.0f, -1.0f}, {0.0f, 0.0f}},
        {{1.0f, 0.0f, -1.0f}, {1.0f, 0.0f}},
        {{1.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
        {{-1.0f, 0.0f, -1.0f}, {0.0f, 0.0f}},
        {{1.0f, 0.0f, 1.0f}, {1.0f, 1.0f}},
        {{-1.0f, 0.0f, 1.0f}, {0.0f, 1.0f}},
    };
    constexpr uint32_t k_pos_bytes = 18u * 12u;
    if (effect_quad_attr_ == hit_none) {
        uint32_t words[18u * (hit_vertex_bytes / 4u)];
        for (uint32_t i = 0; i < 18u; ++i) {
            uint32_t* w = words + i * (hit_vertex_bytes / 4u);
            std::memcpy(w, k_verts[i].p, 12);
            std::memcpy(w + 3, k_verts[i].uv, 8);
            w[5] = 0xFFFFFFFFu;
        }
        const std::lock_guard<std::mutex> lock(cutout_mutex_);
        effect_quad_attr_ = words_.put(words, 18u * (hit_vertex_bytes / 4u));
        if (effect_quad_attr_ == hit_none)
            return false;
        cutout_words_.store(words_.used(), std::memory_order_relaxed);
    }
    if (!effect_quad_buffer_) {
        effect_quad_buffer_ = device_.create_buffer({gpu::buffer_ray_input, k_pos_bytes, "ray effect proxy positions"});
        if (!effect_quad_buffer_)
            return false;
    }
    if (!effect_quad_built_) {
        if (!effect_quad_transfer_) {
            effect_quad_transfer_ =
                device_.create_transfer_buffer({gpu::TransferUsage::upload, k_pos_bytes, "ray effect proxy positions"});
            if (!effect_quad_transfer_)
                return false;
        }
        auto* to = static_cast<float*>(device_.map(effect_quad_transfer_, true));
        if (!to)
            return false;
        for (uint32_t i = 0; i < 18u; ++i)
            std::memcpy(to + i * 3u, k_verts[i].p, 12);
        device_.unmap(effect_quad_transfer_);
        gpu::CopyPass* copy = device_.begin_copy_pass(cmd);
        if (!copy)
            return false;
        const bool uploaded =
            device_.upload(copy, effect_quad_transfer_, 0, {effect_quad_buffer_, 0, k_pos_bytes}, false);
        device_.end_copy_pass(copy);
        if (!uploaded)
            return false;
    }
    if (!effect_quad_blas_) {
        const gpu::TriangleGeometry g = effect_quad_geometry();
        gpu::AccelerationStructureDesc desc{};
        desc.level = gpu::AccelerationLevel::bottom;
        desc.geometries = &g;
        desc.geometry_count = 1;
        desc.debug_name = "ray effect proxy bottom level";
        effect_quad_blas_ = device_.create_acceleration_structure(desc);
        if (!effect_quad_blas_)
            return false;
    }
    return true;
}

bool RayScene::build(gpu::CommandBuffer* cmd, gpu::Buffer* transforms, uint32_t transform_count, gpu::Buffer* morphed) {
    // A top level built with a released mesh's bottom levels is not traced again.
    if (release_retired())
        top_valid_.store(false, std::memory_order_relaxed);
    ++serial_;
    sweep_skinned();
    pending_.clear();
    skinned_pending_.clear();
    instances_.clear();
    builds_.clear();
    geometries_.clear();
    outputs_.clear();
    skin_draws_.clear();
    top_pending_ = false;
    empty_pending_ = false;
    effect_quad_pending_ = false;
    hits_built_ = false;
    if (!cmd || uint64_t{draws_.size()} + effect_proxies_.size() > max_instances)
        return false;

    // The draws' bottom levels, each new rigid one built once though drawn many times; the skinned draws' outputs,
    // one for each mesh, list of handles and morph.
    if (!instances_.reserve(draws_.size() + effect_proxies_.size()))
        return false;
    uint64_t out_at = 0;
    for (uint32_t d = 0; d < draws_.size(); ++d) {
        const RayDraw& r = draws_[d];
        if (!r.mask)
            continue;
        Traced* t = slot(r.mesh);
        if (!t || t->id != r.mesh)
            continue;
        if (t->kind == RayKind::skinned) {
            const RaySkin& k = t->skin;
            if (!transforms || !transform_count || !r.handle_count || (r.count / 3) == 0 ||
                uint64_t{r.first} + r.count > (k.index_count ? k.index_count : k.vertex_count) ||
                (uint64_t{k.vertex_count} + 64u) / 64u > 65535u)
                continue;
            const RayMorph morph = morphed ? r.morph : RayMorph{};
            uint32_t o = 0;
            for (; o < outputs_.size(); ++o) {
                const SkinOutput& x = outputs_[o];
                if (x.mesh == r.mesh && x.handle_count == r.handle_count && x.morph.at == morph.at &&
                    std::memcmp(&handles_[x.handle_first], &handles_[r.handle_first], size_t{r.handle_count} * 4u) == 0)
                    break;
            }
            if (o == outputs_.size()) {
                if (out_at > UINT32_MAX ||
                    !outputs_.push_back({r.mesh, r.handle_first, r.handle_count, static_cast<uint32_t>(out_at), morph}))
                    continue;
                out_at += (uint64_t{k.vertex_count} + 1u) * 3u;
            }
            if (!skin_draws_.push_back({d, o}))
                break;
            continue;
        }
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
        // Low 22 bits: draw index (up to 4M draws); bit 23: casts shadows; bit 22: character caster.
        in->id = (d & 0x3FFFFFu) | ((r.mask & SL_RAY_MASK_CASTS_SHADOWS) ? (1u << 23) : 0u) |
                 ((r.mask & SL_RAY_MASK_CHARACTER) ? (1u << 22) : 0u);
        in->mask = r.mask;
        in->flags = instance_flags(r);
        in->bottom = b->structure;
    }

    // The skinned draws' positions, then their bottom levels, refit to them or built afresh.
    if (!skin_draws_.empty() && !skin(cmd, transforms, transform_count, morphed)) {
        if (!skin_logged_) {
            skin_logged_ = true;
            SL_WARN("render",
                    "the GPU sink could not skin meshes for rays: rays do not see skinned draws (logged once)");
        }
        skin_draws_.clear();
    }
    if (!skinned_pending_.reserve(skin_draws_.size()))
        skin_draws_.clear();
    for (const SkinDraw& s : skin_draws_) {
        const RayDraw& r = draws_[s.draw];
        const gpu::TriangleGeometry g = skinned_geometry(*slot(r.mesh), r.first, r.count, outputs_[s.output].out_at);
        uint32_t index = 0;
        Skinned* k = skinned(r, g, index);
        if (!k)
            continue;
        k->pending = true;
        k->full = !k->built || k->refits >= max_refits;
        if (!skinned_pending_.push_back({index, outputs_[s.output].out_at})) {
            k->pending = false;
            break;
        }
        gpu::AccelerationInstance* in = instances_.emplace_back();
        std::memcpy(in->transform, r.transform, sizeof in->transform);
        in->id = (s.draw & 0x3FFFFFu) | ((r.mask & SL_RAY_MASK_CASTS_SHADOWS) ? (1u << 23) : 0u) |
                 ((r.mask & SL_RAY_MASK_CHARACTER) ? (1u << 22) : 0u);
        in->mask = r.mask;
        in->flags = instance_flags(r);
        in->bottom = k->structure;
    }

    // Dynamic emissive effect crossed-quad proxies: strictly SL_RAY_MASK_BLENDED (0x20), never casting or occluding
    // shadows, sharing the single static unit crossed-quad BLAS.
    uint32_t proxies_added = 0;
    const uint32_t proxy_base = static_cast<uint32_t>(draws_.size());
    if (!effect_proxies_.empty() && proxy_base + effect_proxies_.size() <= (1u << 22) && ensure_effect_quad(cmd)) {
        if (!effect_quad_built_)
            effect_quad_pending_ = true;
        for (uint32_t p = 0; p < effect_proxies_.size(); ++p) {
            const EffectProxy& ep = effect_proxies_[p];
            gpu::AccelerationInstance* in = instances_.emplace_back();
            if (!in)
                break;
            std::memcpy(in->transform, ep.transform, sizeof in->transform);
            in->id = (proxy_base + p) & 0x3FFFFFu;
            in->mask = SL_RAY_MASK_BLENDED;
            in->flags = static_cast<uint8_t>(gpu::instance_cull_disable | gpu::instance_force_no_opaque);
            in->bottom = effect_quad_blas_;
            ++proxies_added;
        }
    }

    const auto undo = [this] {
        for (const Pending& p : pending_)
            meshes_[p.slot].bottoms[p.bottom].pending = false;
        for (const SkinPending& p : skinned_pending_)
            skinned_[p.skinned].pending = false;
        pending_.clear();
        skinned_pending_.clear();
        effect_quad_pending_ = false;
        return false;
    };
    const uint32_t instance_count = static_cast<uint32_t>(instances_.size());
    if (!top_ || instance_count > top_capacity_) {
        // The top level traced until now is gone: none is until this build is submitted.
        if (top_)
            device_.release(top_);
        top_valid_.store(false, std::memory_order_relaxed);
        top_ = nullptr;
        top_capacity_ = 0;
        uint32_t capacity = 64;
        while (capacity < instance_count)
            capacity *= 2;
        gpu::AccelerationStructureDesc desc{};
        desc.level = gpu::AccelerationLevel::top;
        desc.flags = 0; // prefer fast trace: rays spend ~15x more time traversing TLAS than building it
        desc.max_instances = capacity;
        desc.debug_name = "ray top level";
        top_ = device_.create_acceleration_structure(desc);
        if (!top_) {
            SL_WARN("render", "the GPU cannot make a top level of %u instances: rays are not traced", capacity);
            return undo();
        }
        top_capacity_ = capacity;
    }

    // The top level of no instances, made and built once.
    if (!empty_ && !empty_ready_.load(std::memory_order_relaxed) && !make_empty())
        return undo();

    const size_t bottoms = pending_.size() + skinned_pending_.size() + (effect_quad_pending_ ? 1u : 0u);
    if (!geometries_.reserve(bottoms) || !builds_.reserve(bottoms + 2))
        return undo();
    if (effect_quad_pending_) {
        const gpu::TriangleGeometry* g = geometries_.emplace_back(effect_quad_geometry());
        if (!g || !builds_.push_back({effect_quad_blas_, false, g, 1, nullptr, 0}))
            return undo();
    }
    for (const Pending& p : pending_) {
        const Traced& t = meshes_[p.slot];
        const Bottom& b = t.bottoms[p.bottom];
        const gpu::TriangleGeometry* g = geometries_.emplace_back(geometry(t, b.first, b.count));
        if (!g || !builds_.push_back({b.structure, false, g, 1, nullptr, 0}))
            return undo();
    }
    for (const SkinPending& p : skinned_pending_) {
        const Skinned& k = skinned_[p.skinned];
        const gpu::TriangleGeometry* g =
            geometries_.emplace_back(skinned_geometry(*slot(k.mesh), k.first, k.count, p.out_at));
        if (!g || !builds_.push_back({k.structure, !k.full, g, 1, nullptr, 0}))
            return undo();
    }
    // The top level is built even of no instances, so a shader reads this present's draws, none included.
    if (!builds_.push_back({top_, false, nullptr, 0, instances_.data(), instance_count}))
        return undo();
    const bool empty = !empty_ready_.load(std::memory_order_relaxed);
    if (empty && !builds_.push_back({empty_, false, nullptr, 0, nullptr, 0}))
        return undo();
    // The hit records, by the draws' places, with the skinned draws' positions as skinned above, followed by any
    // dynamic emissive effect crossed-quad proxy records.
    if (hits_wanted_ && hits_.size() == draws_.size()) {
        for (const SkinDraw& s : skin_draws_)
            hits_[s.draw].positions = outputs_[s.output].out_at;
        bool proxy_hits_ok = true;
        for (uint32_t p = 0; p < proxies_added; ++p) {
            HitRecord hr = effect_proxies_[p].hit;
            hr.attributes = effect_quad_attr_;
            hr.indices = hit_none;
            hr.first = 0;
            hr.positions = hit_none;
            if (!hits_.push_back(hr)) {
                proxy_hits_ok = false;
                break;
            }
        }
        hits_built_ = proxy_hits_ok && upload_hits(cmd);
        if (!hits_built_ && !hits_logged_) {
            hits_logged_ = true;
            SL_WARN("render", "the GPU sink could not copy the draws' hit records: reflections by rays are drawn from "
                              "the screen (logged once)");
        }
    }
    // The cut-outs' records and words, which this top level's instances name. Where they could not be copied, no
    // tested cut-out casts: its record would be another draw's.
    if (!upload_cutouts(cmd)) {
        if (!cutout_logged_) {
            cutout_logged_ = true;
            SL_WARN("render", "the GPU sink could not copy the cut-outs for rays: cut-outs cast no ray shadows "
                              "(logged once)");
        }
        for (gpu::AccelerationInstance& in : instances_)
            if ((in.id & 0x3FFFFFu) < draws_.size() && draws_[in.id & 0x3FFFFFu].cover == RayCover::cutout) {
                in.mask = static_cast<uint8_t>(in.mask & ~(SL_RAY_MASK_CASTS_SHADOWS | SL_RAY_MASK_OCCLUDES));
                in.id &= ~(1u << 23);
            }
    }
    {
        gpu::DebugGroup group(device_, cmd, "ray_accel_build");
        if (!device_.build_acceleration_structures(cmd, builds_.data(), static_cast<uint32_t>(builds_.size()))) {
            // The records copied are this build's, which the top level traced until now does not match.
            top_valid_.store(false, std::memory_order_relaxed);
            hits_built_ = false;
            return undo();
        }
    }
    top_pending_ = true;
    empty_pending_ = empty;
    return true;
}

bool RayScene::make_empty() {
    gpu::AccelerationStructureDesc desc{};
    desc.level = gpu::AccelerationLevel::top;
    desc.flags = gpu::accel_fast_build;
    desc.max_instances = 1;
    desc.debug_name = "ray empty top level";
    empty_ = device_.create_acceleration_structure(desc);
    if (!empty_)
        SL_WARN("render", "the GPU cannot make an empty top level: rays are not traced");
    return empty_ != nullptr;
}

bool RayScene::build_empty(gpu::CommandBuffer* cmd) {
    if (!cmd || serial_ || empty_ready_.load(std::memory_order_relaxed) || (!empty_ && !make_empty()))
        return false;
    const gpu::AccelerationBuild build{empty_, false, nullptr, 0, nullptr, 0};
    if (!device_.build_acceleration_structures(cmd, &build, 1))
        return false;
    empty_pending_ = true;
    return true;
}

gpu::AccelerationStructure* RayScene::shader_top() const {
    if (top_pending_ || top_valid_.load(std::memory_order_relaxed))
        return top_;
    return empty_ready_.load(std::memory_order_relaxed) || empty_pending_ ? empty_ : nullptr;
}

void RayScene::submitted(bool ok) {
    for (const Pending& p : pending_) {
        Bottom& b = meshes_[p.slot].bottoms[p.bottom];
        b.pending = false;
        b.built = b.built || ok;
    }
    pending_.clear();
    // A cancelled refit leaves its bottom level as its last build made it.
    for (const SkinPending& p : skinned_pending_) {
        Skinned& k = skinned_[p.skinned];
        k.pending = false;
        if (ok && k.full) {
            k.built = true;
            k.refits = 0;
        } else if (ok) {
            ++k.refits;
        }
    }
    skinned_pending_.clear();
    if (empty_pending_ && ok)
        empty_ready_.store(true, std::memory_order_release);
    empty_pending_ = false;
    if (effect_quad_pending_ && ok)
        effect_quad_built_ = true;
    effect_quad_pending_ = false;
    if (!top_pending_)
        return;
    top_pending_ = false;
    if (ok) {
        built_.swap(draws_);
        built_proxies_.swap(effect_proxies_);
    }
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
    if (!count || (built_.empty() && built_proxies_.empty()) || !(mask & 0xFFu))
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
                const auto* records = static_cast<const TraceHit*>(from);
                for (uint32_t i = 0; i < count; ++i) {
                    const TraceHit& h = records[i];
                    if (h.t < 0.0f)
                        continue;
                    if (h.draw < built_.size()) {
                        const RayDraw& r = built_[h.draw];
                        hits[i] = sl_ray_hit{
                            h.t, r.draw, h.primitive, r.mask & ray_kinds, {h.barycentrics[0], h.barycentrics[1]}};
                    } else if (h.draw - built_.size() < built_proxies_.size()) {
                        const EffectProxy& ep = built_proxies_[h.draw - built_.size()];
                        hits[i] = sl_ray_hit{
                            h.t, ep.draw, h.primitive, SL_RAY_MASK_BLENDED, {h.barycentrics[0], h.barycentrics[1]}};
                    }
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
