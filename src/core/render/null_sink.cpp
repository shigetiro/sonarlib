// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/null_sink.hpp"

#include "render/place.hpp"

#include <sonar/dev/render.h>
#include <sonar/endian.h>
#include <sonar/log.h>

#include <bit>
#include <cinttypes>
#include <cmath>
#include <cstring>

namespace sonar::render {
namespace {

static_assert(sizeof(sl_draw_class) == sizeof(uint32_t));

// The encoding's version, as the hash's seed: change it with the encoding.
constexpr uint64_t hash_seed = 0x736c6672616d6539ull; // "slframe9"

// Problems logged per frame, and frames whose problems are logged at all; the stats count every one.
constexpr uint32_t max_logged_problems = 4;
constexpr uint32_t max_logged_frames = 32;

// Buffers little-endian values into the hash state.
class Writer {
  public:
    explicit Writer(sl_hash_state& state) : state_(state) {}
    Writer(const Writer&) = delete;
    Writer& operator=(const Writer&) = delete;

    void u16(uint16_t v) {
        reserve(2);
        sl_store_le16(buffer_ + size_, v);
        size_ += 2;
    }
    void u32(uint32_t v) {
        reserve(4);
        sl_store_le32(buffer_ + size_, v);
        size_ += 4;
    }
    void u64(uint64_t v) {
        reserve(8);
        sl_store_le64(buffer_ + size_, v);
        size_ += 8;
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void f32(float v) {
        uint32_t bits;
        std::memcpy(&bits, &v, 4);
        u32(bits);
    }
    void raw_bytes(const void* src, size_t n) {
        if (n == 0)
            return;
        if (size_ + n <= sizeof buffer_) {
            std::memcpy(buffer_ + size_, src, n);
            size_ += n;
            return;
        }
        flush();
        if (n >= sizeof buffer_) {
            sl_hash_update(&state_, src, n);
        } else {
            std::memcpy(buffer_, src, n);
            size_ = n;
        }
    }
    void floats(const float* v, size_t count) {
        if constexpr (std::endian::native == std::endian::little) {
            raw_bytes(v, count * sizeof(float));
        } else {
            for (size_t i = 0; i < count; ++i)
                f32(v[i]);
        }
    }
    void u16s(const void* v, size_t count) {
        if constexpr (std::endian::native == std::endian::little) {
            raw_bytes(v, count * 2);
        } else {
            const auto* p = static_cast<const unsigned char*>(v);
            for (size_t i = 0; i < count; ++i) {
                uint16_t val;
                std::memcpy(&val, p + i * 2, 2);
                u16(val);
            }
        }
    }
    void u32s(const void* v, size_t count) {
        if constexpr (std::endian::native == std::endian::little) {
            raw_bytes(v, count * 4);
        } else {
            const auto* p = static_cast<const unsigned char*>(v);
            for (size_t i = 0; i < count; ++i) {
                uint32_t val;
                std::memcpy(&val, p + i * 4, 4);
                u32(val);
            }
        }
    }
    void u64s(const uint64_t* v, size_t count) {
        if constexpr (std::endian::native == std::endian::little) {
            raw_bytes(v, count * 8);
        } else {
            for (size_t i = 0; i < count; ++i)
                u64(v[i]);
        }
    }
    void flush() {
        if (size_)
            sl_hash_update(&state_, buffer_, size_);
        size_ = 0;
    }
    // Reserves space for up to `n` bytes (n <= sizeof buffer_) and returns a write cursor; call commit() after.
    unsigned char* begin_batch(size_t n) {
        reserve(n);
        return buffer_ + size_;
    }
    void commit(const unsigned char* end) { size_ = static_cast<size_t>(end - buffer_); }

  private:
    void reserve(size_t n) {
        if (size_ + n > sizeof buffer_)
            flush();
    }

    sl_hash_state& state_;
    unsigned char buffer_[4096];
    size_t size_ = 0;
};

// A frame mesh's vertices by value, attribute by attribute, so the hash is the same on hosts of either byte order;
// bytes no attribute covers are left out. A particle set's, field by field.
void write_vertices(Writer& w, const sl_mesh_desc& m) {
    if (raw(m.primitive) == SL_PRIMITIVE_PARTICLES) {
        if constexpr (std::endian::native == std::endian::little && sizeof(sl_particle) == 48 &&
                      offsetof(sl_particle, position) == 8 && offsetof(sl_particle, rotation) == 20 &&
                      offsetof(sl_particle, size) == 24 && offsetof(sl_particle, color) == 32) {
            w.raw_bytes(m.vertices, size_t{m.vertex_count} * sizeof(sl_particle));
            return;
        }
        const auto* particles = static_cast<const sl_particle*>(m.vertices);
        for (uint32_t i = 0; i < m.vertex_count; ++i) {
            const sl_particle& p = particles[i];
            w.u64(p.id);
            for (const float value : {p.position.x, p.position.y, p.position.z, p.rotation, p.size.x, p.size.y,
                                      p.color.x, p.color.y, p.color.z, p.color.w})
                w.f32(value);
        }
        return;
    }
    if constexpr (std::endian::native == std::endian::little) {
        uint32_t offset = 0;
        bool packed = m.vertex_stride > 0;
        for (uint32_t a = 0; packed && a < m.attribute_count; ++a) {
            const uint32_t sz = vertex_format_size(raw(m.attributes[a].format));
            if (m.attributes[a].offset != offset || sz == 0)
                packed = false;
            else
                offset += sz;
        }
        if (packed && offset == m.vertex_stride) {
            w.raw_bytes(m.vertices, size_t{m.vertex_count} * m.vertex_stride);
            return;
        }
    }
    const auto* vertex = static_cast<const unsigned char*>(m.vertices);
    for (uint32_t v = 0; v < m.vertex_count; ++v, vertex += m.vertex_stride)
        for (uint32_t a = 0; a < m.attribute_count; ++a) {
            const unsigned char* at = vertex + m.attributes[a].offset;
            const uint32_t format = raw(m.attributes[a].format);
            if constexpr (std::endian::native == std::endian::little) {
                w.raw_bytes(at, vertex_format_size(format));
                continue;
            }
            switch (format) {
            case SL_VERTEX_UNORM8X4:
            case SL_VERTEX_UINT8X4:
                w.u32(uint32_t{at[0]} | uint32_t{at[1]} << 8 | uint32_t{at[2]} << 16 | uint32_t{at[3]} << 24);
                break;
            case SL_VERTEX_SNORM16X2:
            case SL_VERTEX_SNORM16X4:
                for (uint32_t n = 0; n < vertex_format_size(format) / 2; ++n) {
                    uint16_t value;
                    std::memcpy(&value, at + n * 2, 2);
                    w.u16(value);
                }
                break;
            default: // the floats
                for (uint32_t n = 0; n < vertex_format_size(format) / 4; ++n) {
                    float value;
                    std::memcpy(&value, at + n * 4, 4);
                    w.f32(value);
                }
            }
        }
}

void write_indices(Writer& w, const sl_mesh_desc& m) {
    if (!m.indices || m.index_count == 0)
        return;
    if (raw(m.index_format) == SL_INDEX_U32)
        w.u32s(m.indices, m.index_count);
    else
        w.u16s(m.indices, m.index_count);
}

bool finite(const float* v, size_t count) {
    for (size_t i = 0; i < count; ++i)
        if (!std::isfinite(v[i]))
            return false;
    return true;
}

bool valid_sampler(const sl_sampler_desc& s) {
    return raw(s.wrap_u) <= SL_WRAP_MIRROR && raw(s.wrap_v) <= SL_WRAP_MIRROR &&
           raw(s.min_filter) <= SL_FILTER_NEAREST && raw(s.mag_filter) <= SL_FILTER_NEAREST &&
           raw(s.mip_filter) <= SL_FILTER_NEAREST && std::isfinite(s.min_lod) && std::isfinite(s.max_lod) &&
           std::isfinite(s.lod_bias);
}

// Counts problems and says which to log.
class Problems {
  public:
    explicit Problems(bool log) : log_(log) {}
    // Counts one; true when it should be logged.
    bool add() { return ++count_ <= max_logged_problems && log_; }
    uint32_t count() const { return count_; }

  private:
    bool log_;
    uint32_t count_ = 0;
};

} // namespace

uint64_t hash_frame(const Frame& f, sl_hash_state& state) {
    sl_hash_reset(&state, hash_seed);
    Writer w(state);
    w.u32(f.view_count);
    w.u32(f.xform_count);
    w.u32(f.draw_count);
    w.u32(f.snap_count);
    w.u32(f.forget_count);
    w.u32(f.copy_count);
    w.u32(f.mesh_count);
    w.u32(f.light_count);
    w.u32(f.snap_all ? 1 : 0);
    for (uint32_t i = 0; i < f.view_count; ++i) {
        const sl_view_desc& v = f.views[i];
        w.u32(v.target);
        w.floats(&v.camera.view.m[0][0], 12);
        w.floats(&v.camera.projection.m[0][0], 16);
        w.f32(v.viewport.x);
        w.f32(v.viewport.y);
        w.f32(v.viewport.width);
        w.f32(v.viewport.height);
        w.f32(v.viewport.min_depth);
        w.f32(v.viewport.max_depth);
        w.i32(v.scissor.x);
        w.i32(v.scissor.y);
        w.u32(v.scissor.width);
        w.u32(v.scissor.height);
        w.u64(v.id);
        w.u32(v.flags);
        w.f32(v.clear_color.x);
        w.f32(v.clear_color.y);
        w.f32(v.clear_color.z);
        w.f32(v.clear_color.w);
        w.f32(v.clear_depth);
        w.u32(raw(v.anchor));
        // A view's own UI scale, offset and tile only where it has one, so a frame without keeps its hash.
        if (v.ui_scale || v.ui_offset_x || v.ui_offset_y) {
            w.u32(v.ui_scale);
            w.i32(v.ui_offset_x);
            w.i32(v.ui_offset_y);
        }
        if (v.tile.x || v.tile.y || v.tile.width || v.tile.height) {
            w.i32(v.tile.x);
            w.i32(v.tile.y);
            w.u32(v.tile.width);
            w.u32(v.tile.height);
        }
        w.u32(f.cut[i]);
    }
    for (uint32_t i = 0; i < f.xform_count; ++i) {
        const XformRecord& x = f.xforms[i];
        if constexpr (std::endian::native == std::endian::little) {
            unsigned char* p = w.begin_batch(64);
            sl_store_le64(p, x.id);
            sl_store_le32(p + 8, x.flags);
            sl_store_le32(p + 12, x.root);
            std::memcpy(p + 16, &x.world.m[0][0], 48);
            w.commit(p + 64);
        } else {
            w.u64(x.id);
            w.u32(x.flags);
            w.u32(x.root);
            w.floats(&x.world.m[0][0], 12);
        }
    }
    for (uint32_t i = 0; i < f.light_count; ++i) {
        const sl_light_desc& l = f.lights[i];
        w.u32(l.xform.id);
        w.u32(uint32_t{l.color[0]} | uint32_t{l.color[1]} << 8 | uint32_t{l.color[2]} << 16 |
              uint32_t{l.color[3]} << 24);
        w.floats(l.angle_attenuation, 3);
        w.floats(l.distance_attenuation, 3);
    }
    constexpr bool le_packed_binding =
        std::endian::native == std::endian::little && sizeof(sl_texture_binding) == 36 &&
        offsetof(sl_texture_binding, texture) == 0 && offsetof(sl_texture_binding, sampler) == 4 &&
        offsetof(sl_sampler_desc, wrap_u) == 0 && offsetof(sl_sampler_desc, wrap_v) == 4 &&
        offsetof(sl_sampler_desc, min_filter) == 8 && offsetof(sl_sampler_desc, mag_filter) == 12 &&
        offsetof(sl_sampler_desc, mip_filter) == 16 && offsetof(sl_sampler_desc, min_lod) == 20 &&
        offsetof(sl_sampler_desc, max_lod) == 24 && offsetof(sl_sampler_desc, lod_bias) == 28;
    constexpr bool le_packed_params =
        std::endian::native == std::endian::little && offsetof(sl_combiner_params, registers) == 0 &&
        offsetof(sl_combiner_params, konst) == 32 && offsetof(sl_combiner_params, fog_a) == 64 &&
        offsetof(sl_combiner_params, fog_c) == 68 && offsetof(sl_combiner_params, fog_b_magnitude) == 72 &&
        offsetof(sl_combiner_params, fog_range_k) == 76 && offsetof(sl_combiner_params, fog_range_center) == 96 &&
        offsetof(sl_combiner_params, fog_color) == 98 && offsetof(sl_combiner_params, fog_b_shift) == 101 &&
        offsetof(sl_combiner_params, ind_matrix) == 104 && offsetof(sl_combiner_params, ind_scale_exp) == 140 &&
        offsetof(sl_combiner_params, texcoord_size) == 144 && offsetof(sl_combiner_params, depth_bias) == 176 &&
        offsetof(sl_combiner_params, ambient) == 180 && offsetof(sl_combiner_params, material) == 188;
    for (uint32_t i = 0; i < f.draw_count; ++i) {
        const sl_resolved_draw& d = f.draws[i];
        static_assert(sizeof(sl_xform) == 4 && sizeof(sl_light) == 4);
        if constexpr (std::endian::native == std::endian::little) {
            unsigned char* p = w.begin_batch(24);
            sl_store_le32(p, d.view.id);
            sl_store_le32(p + 4, d.desc.mesh.id);
            sl_store_le32(p + 8, d.desc.range.first);
            sl_store_le32(p + 12, d.desc.range.count);
            sl_store_le32(p + 16, d.desc.material.id);
            sl_store_le32(p + 20, d.desc.xform_count);
            w.commit(p + 24);
        } else {
            w.u32(d.view.id);
            w.u32(d.desc.mesh.id);
            w.u32(d.desc.range.first);
            w.u32(d.desc.range.count);
            w.u32(d.desc.material.id);
            w.u32(d.desc.xform_count);
        }
        w.u32s(d.desc.xforms, d.desc.xform_count);
        if constexpr (std::endian::native == std::endian::little) {
            unsigned char* p = w.begin_batch(32);
            std::memcpy(p, &d.desc.color, 16);
            sl_store_le32(p + 16, raw(d.desc.cls));
            sl_store_le32(p + 20, d.desc.flags);
            sl_store_le32(p + 24, raw(d.desc.anchor));
            sl_store_le32(p + 28, d.desc.texture_count);
            w.commit(p + 32);
        } else {
            w.f32(d.desc.color.x);
            w.f32(d.desc.color.y);
            w.f32(d.desc.color.z);
            w.f32(d.desc.color.w);
            w.u32(raw(d.desc.cls)); // as its bits: a C caller may store any value
            w.u32(d.desc.flags);
            w.u32(raw(d.desc.anchor));
            w.u32(d.desc.texture_count);
        }
        if constexpr (le_packed_binding) {
            w.raw_bytes(d.desc.textures, sizeof(sl_texture_binding) * d.desc.texture_count);
        } else {
            for (uint32_t t = 0; t < d.desc.texture_count; ++t) {
                const sl_texture_binding& b = d.desc.textures[t];
                w.u32(b.texture.id);
                w.u32(raw(b.sampler.wrap_u));
                w.u32(raw(b.sampler.wrap_v));
                w.u32(raw(b.sampler.min_filter));
                w.u32(raw(b.sampler.mag_filter));
                w.u32(raw(b.sampler.mip_filter));
                w.f32(b.sampler.min_lod);
                w.f32(b.sampler.max_lod);
                w.f32(b.sampler.lod_bias);
            }
        }
        const sl_combiner_params* params = d.desc.combiner_params;
        if constexpr (le_packed_params) {
            if (params) {
                unsigned char* p = w.begin_batch(198);
                sl_store_le32(p, 1);
                std::memcpy(p + 4, params, 102);
                std::memcpy(p + 106, params->ind_matrix, 36);
                sl_store_le32(p + 142, uint32_t{static_cast<uint8_t>(params->ind_scale_exp[0])} |
                                           uint32_t{static_cast<uint8_t>(params->ind_scale_exp[1])} << 8 |
                                           uint32_t{static_cast<uint8_t>(params->ind_scale_exp[2])} << 16);
                std::memcpy(p + 146, params->texcoord_size, 36);
                std::memcpy(p + 182, params->ambient[0], 4);
                std::memcpy(p + 186, params->material[0], 4);
                std::memcpy(p + 190, params->ambient[1], 4);
                std::memcpy(p + 194, params->material[1], 4);
                w.commit(p + 198);
            } else {
                w.u32(0);
            }
        } else {
            w.u32(params ? 1 : 0); // NULL draws as zeros, but it is what was recorded
            if (params) {
                w.u16s(params->registers, 16);
                w.u16s(params->konst, 16);
                w.f32(params->fog_a);
                w.f32(params->fog_c);
                w.u32(params->fog_b_magnitude);
                w.u16s(params->fog_range_k, 10);
                w.u16(static_cast<uint16_t>(params->fog_range_center));
                w.u32(uint32_t{params->fog_color[0]} | uint32_t{params->fog_color[1]} << 8 |
                      uint32_t{params->fog_color[2]} << 16 | uint32_t{params->fog_b_shift} << 24);
                w.u16s(params->ind_matrix, 18);
                w.u32(uint32_t{static_cast<uint8_t>(params->ind_scale_exp[0])} |
                      uint32_t{static_cast<uint8_t>(params->ind_scale_exp[1])} << 8 |
                      uint32_t{static_cast<uint8_t>(params->ind_scale_exp[2])} << 16);
                w.u16s(params->texcoord_size, 16);
                w.u32(params->depth_bias);
                for (int n = 0; n < 2; ++n)
                    for (const uint8_t* color : {params->ambient[n], params->material[n]})
                        w.u32(uint32_t{color[0]} | uint32_t{color[1]} << 8 | uint32_t{color[2]} << 16 |
                              uint32_t{color[3]} << 24);
            }
        }
        w.u32(d.desc.texture_xform_count);
        w.u32s(d.desc.texture_xforms, d.desc.texture_xform_count);
        w.u32(d.desc.light_count);
        w.u32s(d.desc.lights, d.desc.light_count);
        // Its unseen mark only where it has one (sl_frame_unseen), so a frame without keeps its hash.
        if (f.unseen[i])
            w.u32(1);
    }
    for (uint32_t i = 0; i < f.copy_count; ++i) {
        const sl_copy_desc& c = f.copies[i];
        w.u32(c.view.id);
        w.i32(c.source.x);
        w.i32(c.source.y);
        w.u32(c.source.width);
        w.u32(c.source.height);
        w.u32(c.texture.id);
        w.u32(raw(c.format));
        w.u32(c.flags);
        w.u32(uint32_t{c.filter[0]} | uint32_t{c.filter[1]} << 8 | uint32_t{c.filter[2]} << 16);
        w.f32(c.gamma);
        w.f32(c.clear_color.x);
        w.f32(c.clear_color.y);
        w.f32(c.clear_color.z);
        w.f32(c.clear_color.w);
        w.f32(c.clear_depth);
    }
    for (uint32_t i = 0; i < f.mesh_count; ++i) {
        const sl_mesh_desc& m = f.mesh_descs[i];
        w.u64(f.mesh_ids[i]);
        w.u32(m.vertex_count);
        w.u32(m.vertex_stride);
        w.u32(m.attribute_count);
        for (uint32_t a = 0; a < m.attribute_count; ++a) {
            w.u32(raw(m.attributes[a].semantic));
            w.u32(raw(m.attributes[a].format));
            w.u32(m.attributes[a].offset);
        }
        w.u32(m.index_count);
        w.u32(raw(m.index_format));
        w.u32(raw(m.primitive));
        write_vertices(w, m);
        write_indices(w, m);
    }
    // Sorted at submit, so the order they were given in does not count.
    w.u64s(f.snaps.data(), f.snap_count);
    w.u64s(f.forgets.data(), f.forget_count);
    // Only a frame with instance draws has this, so the hash of a frame without them does not depend on instancing.
    for (uint32_t d = 0; f.instance_draws && !f.draw_instances.empty() && d < f.draw_count; ++d) {
        const DrawInstance& from = f.draw_instances[d];
        w.u64(from.id);
        w.u32(from.model);
        w.u32(from.section);
    }
    // Only a frame that sets a normal matrix has this, so the hash of a frame without one does not depend on them.
    for (uint32_t i = 0; f.normal_count && i < f.xform_count; ++i) {
        w.u32(f.has_normal[i]);
        if (f.has_normal[i])
            w.floats(&f.normals[i].m[0][0], 12);
    }
    // Only a frame with owner snaps has this, sorted at submit, so the hash of a frame without them does not depend on
    // them.
    if (f.owner_snap_count) {
        w.u32(f.owner_snap_count);
        w.u64s(f.owner_snaps.data(), f.owner_snap_count);
    }
    // Only a frame with morph weights has this, so the hash of a frame without them does not depend on them.
    for (uint32_t d = 0; f.morph_weight_count && d < f.draw_count; ++d) {
        w.u32(f.draws[d].desc.morph_weight_count);
        w.floats(f.draws[d].desc.morph_weights, f.draws[d].desc.morph_weight_count);
    }
    // Only a frame that sets a motion phase has this, so the hash of a frame without one does not depend on them.
    for (uint32_t i = 0; f.phase_count && i < f.xform_count; ++i) {
        w.floats(&f.phases[i].at, 1);
        w.floats(&f.phases[i].period, 1);
    }
    w.flush();
    return sl_hash_digest(&state);
}

void NullSink::submitted(Frame& f, const Resources& resources) {
    const unsigned long long serial = f.serial;
    Problems p(logged_frames_ < max_logged_frames);

    if (f.owner_underflows && p.add())
        SL_WARN("render", "frame %llu: %u sl_owner_end calls without a begin", serial, f.owner_underflows);
    if (f.owner_depth && p.add())
        SL_WARN("render", "frame %llu: %u owners left open", serial, f.owner_depth);
    if (f.owner_overflows && p.add())
        SL_WARN("render", "frame %llu: owners nested past max_owner_depth %u times", serial, f.owner_overflows);

    for (uint32_t i = 0; i < f.view_count; ++i) {
        const sl_view_desc& v = f.views[i];
        if (v.target > SL_TARGET_LAYER && p.add())
            SL_WARN("render", "frame %llu: view %u renders to unknown target %u", serial, i + 1, v.target);
        if (!anchor_valid(raw(v.anchor)) && p.add())
            SL_WARN("render", "frame %llu: view %u has unknown anchor %u", serial, i + 1, raw(v.anchor));
        if ((v.flags & SL_VIEW_EDGES) && !(v.flags & SL_VIEW_2D) && p.add())
            SL_WARN("render", "frame %llu: view %u is SL_VIEW_EDGES without SL_VIEW_2D", serial, i + 1);
        if ((v.flags & (SL_VIEW_2D | SL_VIEW_OVER_SCENE)) == (SL_VIEW_2D | SL_VIEW_OVER_SCENE) && p.add())
            SL_WARN("render", "frame %llu: view %u is both SL_VIEW_2D and SL_VIEW_OVER_SCENE", serial, i + 1);
        if (!view_ui_scale_valid(v.ui_scale) && p.add())
            SL_WARN("render", "frame %llu: view %u has an unknown UI scale %u", serial, i + 1, v.ui_scale);
        const bool scaled = (v.flags & SL_VIEW_2D) && anchor_column(raw(v.anchor)) != SL_ANCHOR_STRETCH;
        if (!scaled &&
            (v.ui_scale || v.ui_offset_x || v.ui_offset_y || v.tile.x || v.tile.y || v.tile.width || v.tile.height) &&
            p.add())
            SL_WARN("render",
                    "frame %llu: view %u has a UI scale, offset or tile but is no placed view of the game's 2D", serial,
                    i + 1);
        if (!(v.viewport.width >= 0.0f && v.viewport.height >= 0.0f) && p.add())
            SL_WARN("render", "frame %llu: view %u has a negative or invalid viewport size", serial, i + 1);
        if ((!finite(&v.camera.view.m[0][0], 12) || !finite(&v.camera.projection.m[0][0], 16)) && p.add())
            SL_WARN("render", "frame %llu: view %u has a camera that is not finite", serial, i + 1);
    }
    for (uint32_t i = 0; i < f.xform_count; ++i)
        if (!finite(&f.xforms[i].world.m[0][0], 12) && p.add())
            SL_WARN("render", "frame %llu: transform %u (id %016" PRIx64 ") is not finite", serial, i + 1,
                    f.xforms[i].id);

    for (uint32_t i = 0; i < f.draw_count; ++i) {
        const sl_draw_desc& d = f.draws[i].desc;
        // A frame mesh is one of the frame's own.
        const bool own = is_frame_mesh(d.mesh.id);
        const Mesh* mesh = own ? nullptr : resources.mesh(d.mesh.id, f.serial);
        bool ok = own ? d.mesh.id <= f.mesh_count : mesh != nullptr;
        if (!ok) {
            if (own && p.add())
                SL_WARN("render", "frame %llu: draw %u uses frame mesh %u, which the frame does not have", serial, i,
                        d.mesh.id);
            else if (!own && p.add())
                SL_WARN("render", "frame %llu: draw %u uses mesh %08x, which is %s", serial, i, d.mesh.id,
                        resources.meshes.valid(d.mesh.id) ? "released" : "stale or invalid");
        } else {
            const uint64_t total = own ? element_count(f.mesh_descs[d.mesh.id - 1]) : mesh->element_count();
            const uint64_t first = d.range.first;
            const uint64_t count = d.range.count ? d.range.count : (first < total ? total - first : 0);
            ok = count != 0 && first + count <= total;
            if (!ok && p.add())
                SL_WARN("render", "frame %llu: draw %u range %u+%u is outside mesh \"%s\" (%llu)", serial, i,
                        d.range.first, d.range.count, own ? "frame mesh" : mesh->name,
                        static_cast<unsigned long long>(total));
            // A mesh with joints or terms needs a transform for each joint its vertices name: a model's section
            // drawn from its own mesh, each its range's vertices name, by its own joint map.
            const bool joints = mesh && mesh->has_joints;
            const uint32_t section_joint =
                !f.draw_instances.empty() ? f.draw_instances[i].highest_joint : DrawInstance::mesh_joints;
            const uint32_t highest =
                mesh && section_joint == DrawInstance::mesh_joints ? mesh->highest_joint : section_joint;
            if (joints && d.xform_count <= highest) {
                ok = false;
                if (p.add())
                    SL_WARN("render", "frame %llu: draw %u has %u transforms for mesh \"%s\", whose joints reach %u",
                            serial, i, d.xform_count, mesh->name, highest);
            }
        }
        if (!resources.material(d.material.id, f.serial)) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: draw %u uses material %08x, which is %s", serial, i, d.material.id,
                        resources.materials.valid(d.material.id) ? "released" : "stale or invalid");
        }
        for (uint32_t t = 0; t < d.texture_count; ++t) {
            const sl_texture_binding& b = d.textures[t];
            if (!b.texture.id)
                continue; // an empty slot
            if (!resources.texture(b.texture.id, f.serial)) {
                ok = false;
                if (p.add())
                    SL_WARN("render", "frame %llu: draw %u binds texture %08x in slot %u, which is %s", serial, i,
                            b.texture.id, t, resources.textures.valid(b.texture.id) ? "released" : "stale or invalid");
            }
            if (!valid_sampler(b.sampler)) {
                ok = false;
                if (p.add())
                    SL_WARN("render",
                            "frame %llu: draw %u samples slot %u with an unknown wrap or filter, or a level "
                            "or bias that is not finite",
                            serial, i, t);
            }
        }
        if (!anchor_valid(raw(d.anchor))) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: draw %u has unknown anchor %u", serial, i, raw(d.anchor));
        }
        if (const sl_combiner_params* params = d.combiner_params;
            params && !(std::isfinite(params->fog_a) && std::isfinite(params->fog_c))) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: draw %u has fog values that are not finite", serial, i);
        }
        f.draw_ok[i] = ok;
    }

    for (uint32_t i = 0; i < f.copy_count; ++i) {
        const sl_copy_desc& c = f.copies[i];
        const Texture* texture = resources.texture(c.texture.id, f.serial);
        bool ok = texture && (texture->flags & SL_TEXTURE_COPY_TARGET);
        if (!ok && p.add())
            SL_WARN("render", "frame %llu: copy %u writes texture %08x, which is %s", serial, i, c.texture.id,
                    texture                                  ? "not a copy target"
                    : resources.textures.valid(c.texture.id) ? "released"
                                                             : "stale or invalid");
        const bool whole = c.source.width == 0;
        const int64_t x = whole ? 0 : c.source.x, y = whole ? 0 : c.source.y;
        const uint32_t w = whole ? width_ : c.source.width, h = whole ? height_ : c.source.height;
        const bool half = (c.flags & SL_COPY_FLAG_HALF) != 0;
        const char* problem = nullptr;
        // The rows inside the main target; the columns may lie past the frame's sides while one is inside, for a
        // copy of a wider display's.
        if (y < 0 || y + h > height_ || x >= int64_t{width_} || x + w <= 0)
            problem = "outside the main target";
        else if (h == 0 || (half && (w < 2 || h < 2)))
            problem = "empty or too small to halve";
        if (problem) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: copy %u reads %lld, %lld, %u x %u, which is %s", serial, i,
                        static_cast<long long>(x), static_cast<long long>(y), w, h, problem);
        } else if (texture && ok && ((half ? w / 2 : w) > texture->width || (half ? h / 2 : h) > texture->height)) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: copy %u is larger than texture \"%s\" (%u x %u)", serial, i,
                        texture->name, texture->width, texture->height);
        }
        if (!finite(&c.clear_color.x, 4) || !std::isfinite(c.clear_depth)) {
            ok = false;
            if (p.add())
                SL_WARN("render", "frame %llu: copy %u has clear values that are not finite", serial, i);
        }
        f.copy_ok[i] = ok;
    }

    f.problems = p.count();
    if (p.count() && logged_frames_ < max_logged_frames) {
        if (p.count() > max_logged_problems)
            SL_WARN("render", "frame %llu: %u more problems", serial, p.count() - max_logged_problems);
        if (++logged_frames_ == max_logged_frames)
            SL_WARN("render", "further frames' problems are counted, not logged (sl_render_get_stats)");
    }
    if (hash_)
        f.hash = hash_frame(f, state_);
}

} // namespace sonar::render
