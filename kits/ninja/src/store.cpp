// SPDX-License-Identifier: GPL-3.0-or-later
// The store: a compiled model, chunk or Ginja, as bytes and back (sl_ninja_model_write, sl_ninja_model_read). Every
// field is written by itself, little-endian, floats by their bits, in the order below, so that the bytes hold no
// pointer and no padding and are the same on every host. The read checks every count, index, range and value the
// compiles make before it makes anything from them, then makes the core mesh and model as the compiles do.
//
// The layout, after a 32-byte header (magic, version, size, kind, flags, 0, key) and the counts' 25 words:
//   the nodes: a count, then each node's 18 words;
//   a chunk model: the joint count and the view joint, the terms, the values, the strips, the end state, the sections,
//     the vertices, the parts, the indices and the joint maps, each list a count and then its records;
//   a Ginja model: the snapshots, the three runs' visits, the visit sections, the sections, then the 12 layouts, each
//     its vertex and index counts, its vertices' words and its indices.
// Each record's fields are listed in put() below, in their order; what the compile derives again is not written: the
// sections' mesh and mesh_first, which make_chunk_mesh sets, the texture indices, the Ginja node ids, and the core
// resources.
#include "compile.hpp"
#include "ginja.hpp"

#include <sonar/base/memory.hpp>

#include <cstring>

namespace sonar::ninja {
namespace {

constexpr uint32_t magic = 0x4D4E4C53u; // "SLNM", as its bytes are read little-endian
constexpr uint32_t count_words = 25;    // sl_ninja_model_counts after struct_size
constexpr uint32_t kind_chunk = 0, kind_ginja = 1;
constexpr uint32_t node_bytes = 72, term_bytes = 40, value_bytes = 16, strip_bytes = 76, section_bytes = 60,
                   vertex_bytes = 24, part_bytes = 32, snapshot_bytes = 168, visit_bytes = 24, ginja_section_bytes = 20,
                   node_uv_bytes = 8;
constexpr uint32_t texture_limit = 0x1FFF;   // a texture chunk's index
constexpr uint32_t strip_bits = 0x1FFF;      // strip_* bits
constexpr uint32_t blend_bits = 0x3F00;      // a strip header's blend bits
constexpr uint32_t path_count = 6;           // Path's values
constexpr uint32_t snapshot_set_bits = 0xF;  // snapshot_*
constexpr uint32_t stage_nibble_limit = 8;   // a kind 9 word's channel, map and coordinate nibbles
constexpr uint64_t size_limit = 0xFFFFFFFFu; // the header's size word

uint32_t float_word(float f) {
    uint32_t u;
    std::memcpy(&u, &f, 4);
    return u;
}

float word_float(uint32_t u) {
    float f;
    std::memcpy(&f, &u, 4);
    return f;
}

// A sink that counts the bytes, or writes them when it has a buffer.
class Out {
  public:
    explicit Out(uint8_t* to = nullptr) : to_(to) {}
    uint64_t size() const { return size_; }

    void u8(uint32_t v) {
        if (to_)
            to_[size_] = static_cast<uint8_t>(v);
        ++size_;
    }
    void u16(uint32_t v) {
        u8(v);
        u8(v >> 8);
    }
    void u32(uint32_t v) {
        u16(v);
        u16(v >> 16);
    }
    void i32(int32_t v) { u32(static_cast<uint32_t>(v)); }
    void u64(uint64_t v) {
        u32(static_cast<uint32_t>(v));
        u32(static_cast<uint32_t>(v >> 32));
    }
    void f32(float f) { u32(float_word(f)); }
    void floats(const float* f, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i)
            f32(f[i]);
    }
    void bytes(const uint8_t* b, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i)
            u8(b[i]);
    }
    void count(size_t n) { u32(static_cast<uint32_t>(n)); }

  private:
    uint8_t* to_;
    uint64_t size_ = 0;
};

// A reader that never passes its size: past it, every read gives 0 and the reader is failed.
class In {
  public:
    In(const uint8_t* data, size_t size) : p_(data), size_(size), end_(size) {}
    In(sl_ninja_read_fn read_fn, void* user, size_t size) : p_(buf_), size_(size), read_fn_(read_fn), user_(user) {}
    bool ok() const { return ok_; }
    bool done() const { return ok_ && at() == size_; }
    bool fail() { return ok_ = false; }

    uint32_t u8() {
        if (!ok_)
            return 0;
        if (pos_ >= end_ && !refill()) {
            fail();
            return 0;
        }
        return p_[pos_++];
    }
    uint32_t u16() {
        if (ok_ && end_ - pos_ >= 2) {
            const uint32_t v = static_cast<uint32_t>(p_[pos_]) | (static_cast<uint32_t>(p_[pos_ + 1]) << 8);
            pos_ += 2;
            return v;
        }
        const uint32_t lo = u8();
        return lo | u8() << 8;
    }
    uint32_t u32() {
        if (ok_ && end_ - pos_ >= 4) {
            uint32_t v;
            std::memcpy(&v, p_ + pos_, 4);
            pos_ += 4;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
            v = ((v & 0x000000FFu) << 24) | ((v & 0x0000FF00u) << 8) | ((v & 0x00FF0000u) >> 8) |
                ((v & 0xFF000000u) >> 24);
#endif
            return v;
        }
        const uint32_t lo = u16();
        return lo | u16() << 16;
    }
    int32_t i32() { return static_cast<int32_t>(u32()); }
    uint64_t u64() {
        const uint64_t lo = u32();
        return lo | static_cast<uint64_t>(u32()) << 32;
    }
    float f32() { return word_float(u32()); }
    void floats(float* f, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i)
            f[i] = f32();
    }
    void bytes(uint8_t* b, uint32_t n) {
        while (n > 0 && ok_) {
            if (pos_ >= end_ && !refill()) {
                fail();
                return;
            }
            const size_t avail = end_ - pos_;
            const size_t take = n < avail ? n : avail;
            std::memcpy(b, p_ + pos_, take);
            pos_ += take;
            b += take;
            n -= static_cast<uint32_t>(take);
        }
    }
    // A list's count, whose records of each bytes must fit in what is left: false, failed, otherwise.
    bool count(uint32_t& n, uint64_t each) {
        n = u32();
        if (ok_ && static_cast<uint64_t>(n) * each > size_ - at())
            fail();
        return ok_;
    }
    // A list read into v: its count, then each record by read.
    template <class T, class Read>
    bool list(Vector<T>& v, uint64_t each, Read&& read) {
        uint32_t n = 0;
        if (!count(n, each))
            return false;
        if (!v.resize(n)) {
            oom_ = true;
            return fail();
        }
        for (uint32_t i = 0; i < n && ok_; ++i)
            read(v[i]);
        return ok_;
    }
    // Whether bytes more are left: false, failed, otherwise.
    bool need(uint64_t bytes) {
        if (ok_ && bytes > size_ - at())
            fail();
        return ok_;
    }
    bool out_of_memory() const { return oom_; }
    void set_out_of_memory() {
        oom_ = true;
        fail();
    }

  private:
    size_t at() const { return buf_off_ + pos_; }
    bool refill() {
        if (!read_fn_)
            return false;
        buf_off_ += pos_;
        pos_ = 0;
        end_ = 0;
        const size_t left = size_ - buf_off_;
        if (left == 0)
            return false;
        const size_t want = left < sizeof(buf_) ? left : sizeof(buf_);
        const size_t got = read_fn_(user_, buf_, want);
        if (got == 0 || got > want)
            return false;
        end_ = got;
        return true;
    }

    const uint8_t* p_;
    size_t size_;
    size_t buf_off_ = 0;
    size_t pos_ = 0;
    size_t end_ = 0;
    sl_ninja_read_fn read_fn_ = nullptr;
    void* user_ = nullptr;
    bool ok_ = true;
    bool oom_ = false;
    uint8_t buf_[4096];
};

// ---- The records, each written and read in one order ----

void put(Out& o, const sl_ninja_model_node& n) {
    o.u32(n.node.flags);
    o.floats(n.node.position, 3);
    for (int32_t a : n.node.angles)
        o.i32(a);
    o.floats(n.node.scale, 3);
    o.floats(n.node.quaternion, 4);
    o.u32(n.address);
    o.u32(n.model);
    o.i32(n.parent);
    o.u32(n.flags);
}
void get(In& in, sl_ninja_model_node& n) {
    n.node.flags = in.u32();
    in.floats(n.node.position, 3);
    for (int32_t& a : n.node.angles)
        a = in.i32();
    in.floats(n.node.scale, 3);
    in.floats(n.node.quaternion, 4);
    n.address = in.u32();
    n.model = in.u32();
    n.parent = in.i32();
    n.flags = in.u32();
}

void put(Out& o, const Term& t) {
    o.u32(t.node);
    o.u32(t.prev);
    o.f32(t.weight);
    o.floats(t.position, 3);
    o.floats(t.normal, 3);
    o.u8(static_cast<uint32_t>(t.kind));
    o.u8(static_cast<uint32_t>(t.layout));
    o.u8(t.add ? 1u : 0u);
    o.u8(0);
}
void get(In& in, Term& t, uint32_t& bad) {
    t.node = in.u32();
    t.prev = in.u32();
    t.weight = in.f32();
    in.floats(t.position, 3);
    in.floats(t.normal, 3);
    const uint32_t kind = in.u8(), layout = in.u8(), add = in.u8(), pad = in.u8();
    t.kind = static_cast<Kind>(kind);
    t.layout = static_cast<Layout>(layout);
    t.add = add != 0;
    bad |= (kind != 0x23 && kind != 0x29 && kind != 0x2A && kind != 0x2C) || layout > 2 || add > 1 || pad != 0;
}

void put(Out& o, const Value& v) {
    o.u32(v.last);
    o.u32(v.count);
    o.u32(v.slot);
    o.u8(v.unwritten_base ? 1u : 0u);
    o.u8(0);
    o.u16(0);
}
void get(In& in, Value& v, uint32_t& bad) {
    v.last = in.u32();
    v.count = in.u32();
    v.slot = in.u32();
    const uint32_t base = in.u8(), pad = in.u8(), pad2 = in.u16();
    v.unwritten_base = base != 0;
    bad |= base > 1 || pad != 0 || pad2 != 0;
}

void put(Out& o, const Strip& s) {
    o.u32(s.node);
    o.u16(s.wire);
    o.u16(s.blend);
    o.u8(static_cast<uint32_t>(s.path));
    o.u8(s.wrap_s);
    o.u8(s.wrap_t);
    o.u8(0);
    o.bytes(s.material, 4);
    o.i32(s.texture);
    o.u32(s.bits);
    o.u32(s.first_run);
    o.u32(s.run_count);
    o.i32(s.section);
    o.u32(s.texture_node);
    for (const Place* p : {&s.header, &s.material_at, &s.blend_at, &s.texture_at}) {
        o.u32(p->list);
        o.u32(p->at);
    }
    o.u8(s.material_type);
    o.u8(s.blend_type);
    o.u16(0);
}
// A material chunk's type with a diffuse colour, and one that sets the blend: a blend chunk's or a material chunk's.
constexpr bool diffuse_type(uint32_t t) { return t >= 16 && t < 64 && ((t - 16) & 1) != 0; }
constexpr bool blend_type(uint32_t t) { return t == 1 || (t >= 16 && t < 64); }
// Its fields as a compile makes them; the node and section are checked against the model.
void get(In& in, Strip& s, uint32_t& bad) {
    s.node = in.u32();
    s.wire = static_cast<uint16_t>(in.u16());
    s.blend = static_cast<uint16_t>(in.u16());
    const uint32_t path = in.u8();
    s.path = static_cast<Path>(path);
    s.wrap_s = static_cast<uint8_t>(in.u8());
    s.wrap_t = static_cast<uint8_t>(in.u8());
    const uint32_t pad = in.u8();
    in.bytes(s.material, 4);
    s.texture = in.i32();
    s.bits = in.u32();
    s.first_run = in.u32();
    s.run_count = in.u32();
    s.section = in.i32();
    s.texture_node = in.u32();
    for (Place* p : {&s.header, &s.material_at, &s.blend_at, &s.texture_at}) {
        p->list = in.u32();
        p->at = in.u32();
        bad |= p->list == none && p->at != 0;
    }
    s.material_type = static_cast<uint8_t>(in.u8());
    s.blend_type = static_cast<uint8_t>(in.u8());
    const uint32_t pad2 = in.u16();
    bad |= pad2 != 0 || (s.material_at.list == none ? s.material_type != 0 : !diffuse_type(s.material_type)) ||
           (s.blend_at.list == none ? s.blend_type != 0 : !blend_type(s.blend_type));
    bad |= path >= path_count || s.wrap_s > 2 || s.wrap_t > 2 || pad != 0 || (s.blend & ~blend_bits) != 0 ||
           s.texture < -1 || s.texture > static_cast<int32_t>(texture_limit) || (s.bits & ~strip_bits) != 0;
}

void put(Out& o, const Section& s) {
    o.u32(s.node);
    o.u8(static_cast<uint32_t>(s.path));
    o.u8(s.wrap_s);
    o.u8(s.wrap_t);
    o.u8(0);
    o.u16(s.wire);
    o.u16(s.blend);
    o.bytes(s.material, 4);
    o.i32(s.texture);
    o.u32(s.bits);
    for (uint32_t v : {s.first_strip, s.strip_count, s.first_vertex, s.vertex_count, s.first_index, s.index_count,
                       s.first_joint, s.joint_count, s.texture_node})
        o.u32(v);
}
void get(In& in, Section& s, uint32_t& bad) {
    s.node = in.u32();
    const uint32_t path = in.u8();
    s.path = static_cast<Path>(path);
    s.wrap_s = static_cast<uint8_t>(in.u8());
    s.wrap_t = static_cast<uint8_t>(in.u8());
    const uint32_t pad = in.u8();
    s.wire = static_cast<uint16_t>(in.u16());
    s.blend = static_cast<uint16_t>(in.u16());
    in.bytes(s.material, 4);
    s.texture = in.i32();
    s.bits = in.u32();
    for (uint32_t* v : {&s.first_strip, &s.strip_count, &s.first_vertex, &s.vertex_count, &s.first_index,
                        &s.index_count, &s.first_joint, &s.joint_count, &s.texture_node})
        *v = in.u32();
    bad |= path >= static_cast<uint32_t>(Path::ignored) || s.wrap_s > 2 || s.wrap_t > 2 || pad != 0 ||
           (s.blend & ~blend_bits) != 0 || s.texture < -1 || s.texture > static_cast<int32_t>(texture_limit) ||
           (s.bits & ~section_state_bits) != 0 || s.strip_count == 0 || s.index_count % 3 != 0 ||
           s.joint_count > section_joint_limit;
}

void put(Out& o, const Vertex& v) {
    o.u32(v.value);
    o.bytes(v.colour, 4);
    o.floats(v.uv, 2);
    o.u32(v.first_part);
    o.u32(v.part_count);
}
void get(In& in, Vertex& v) {
    v.value = in.u32();
    in.bytes(v.colour, 4);
    in.floats(v.uv, 2);
    v.first_part = in.u32();
    v.part_count = in.u32();
}

void put(Out& o, const Part& p) {
    o.u32(p.joint);
    o.floats(&p.weight, 1);
    o.floats(p.position, 3);
    o.floats(p.normal, 3);
}
void get(In& in, Part& p) {
    p.joint = in.u32();
    in.floats(&p.weight, 1);
    in.floats(p.position, 3);
    in.floats(p.normal, 3);
}

void put(Out& o, const Snapshot& s) {
    for (uint32_t v : {s.counts, s.blend, s.material, s.texture})
        o.u32(v);
    for (uint32_t v : s.stages)
        o.u32(v);
    for (uint32_t v : s.texgens)
        o.u32(v);
    for (uint32_t v : s.maps)
        o.u32(v);
    for (uint32_t v : s.map_node)
        o.u32(v);
    for (uint32_t v : s.map_record)
        o.u32(v);
    o.u16(s.stage_set);
    o.u8(s.texgen_set);
    o.u8(s.map_set);
    o.u8(s.set);
    o.bytes(s.reserved, 3);
}
// A snapshot as the compile's handlers leave it (ginja.cpp, apply): what no word set is 0, and each word set is one
// the handler takes, at its own stage, coordinate or map.
void get(In& in, Snapshot& s, uint32_t& bad) {
    for (uint32_t* v : {&s.counts, &s.blend, &s.material, &s.texture})
        *v = in.u32();
    for (uint32_t& v : s.stages)
        v = in.u32();
    for (uint32_t& v : s.texgens)
        v = in.u32();
    for (uint32_t& v : s.maps)
        v = in.u32();
    for (uint32_t& v : s.map_node)
        v = in.u32();
    for (uint32_t& v : s.map_record)
        v = in.u32();
    s.stage_set = static_cast<uint16_t>(in.u16());
    s.texgen_set = static_cast<uint8_t>(in.u8());
    s.map_set = static_cast<uint8_t>(in.u8());
    s.set = static_cast<uint8_t>(in.u8());
    in.bytes(s.reserved, 3);
    bad |= (s.set & ~snapshot_set_bits) != 0 || s.reserved[0] != 0 || s.reserved[1] != 0 || s.reserved[2] != 0 ||
           (s.map_set & ~0xFu) != 0;
    bad |= (!(s.set & snapshot_counts) && s.counts != 0) || (!(s.set & snapshot_blend) && s.blend != 0) ||
           (!(s.set & snapshot_material) && s.material != 0) ||
           (!(s.set & snapshot_texture) && (s.texture != 0 || s.map_set != 0));
    for (uint32_t n = 0; n < 16; ++n) {
        const uint32_t w = s.stages[n];
        if (!(s.stage_set & (1u << n)))
            bad |= w != 0;
        else
            bad |= ((w >> 8) & 0xF) > stage_nibble_limit || ((w >> 4) & 0xF) > stage_nibble_limit ||
                   (w & 0xF) > stage_nibble_limit || ((w >> 12) & 0xF) != n;
    }
    for (uint32_t n = 0; n < 8; ++n) {
        const uint32_t w = s.texgens[n];
        if (!(s.texgen_set & (1u << n)))
            bad |= w != 0;
        else
            bad |= !texgen_valid(w) || ((w >> 16) & 0xF) != n;
    }
    for (uint32_t n = 0; n < 4; ++n) {
        const uint32_t w = s.maps[n];
        if (!(s.map_set & (1u << n)))
            bad |= w != 0 || s.map_node[n] != 0 || s.map_record[n] != 0;
        else
            bad |= ((w >> 13) & 3) != n || (s.map_record[n] >> 16) > 1;
    }
}

void put(Out& o, const Visit& v) {
    for (uint32_t x : {v.node, v.snapshot, v.first, v.count})
        o.u32(x);
    o.u8(v.list);
    o.u8(v.uv_frac);
    o.bytes(v.reserved, 2);
    o.u32(v.uv_array);
}
void put(Out& o, const NodeUv& n) {
    o.u32(n.node);
    o.u32(n.array);
}
void get(In& in, Visit& v, uint32_t& bad) {
    for (uint32_t* x : {&v.node, &v.snapshot, &v.first, &v.count})
        *x = in.u32();
    v.list = static_cast<uint8_t>(in.u8());
    v.uv_frac = static_cast<uint8_t>(in.u8());
    in.bytes(v.reserved, 2);
    v.uv_array = in.u32();
    bad |= v.list > 1 || v.reserved[0] != 0 || v.reserved[1] != 0 ||
           (v.uv_array == none ? v.uv_frac != uv_fixed : v.uv_frac > 31);
}

void put(Out& o, const GinjaSection& s) {
    for (uint32_t x : {s.node, s.record, s.layout, s.first_index, s.index_count})
        o.u32(x);
}
void get(In& in, GinjaSection& s, uint32_t& bad) {
    for (uint32_t* x : {&s.node, &s.record, &s.layout, &s.first_index, &s.index_count})
        *x = in.u32();
    bad |= (s.record >> 16) > 1 || s.layout >= ginja_layouts || s.index_count % 3 != 0;
}

template <class T>
void put_list(Out& o, const Vector<T>& v) {
    o.count(v.size());
    for (const T& x : v)
        put(o, x);
}

void put_counts(Out& o, const sl_ninja_model_counts& c) {
    for (uint32_t v : {c.nodes,
                       c.vertices,
                       c.triangles,
                       c.sections,
                       c.cpu_vertices,
                       c.scrambled_vertices,
                       c.unwritten_reads,
                       c.uncolored_reads,
                       c.ignored_vertex_chunks,
                       c.ignored_strip_chunks,
                       c.volume_chunks,
                       c.env_uv_strips,
                       c.cp_overflows,
                       c.uncached_draws,
                       c.unreadable,
                       c.null_reads,
                       c.records,
                       c.bad_parameters,
                       c.unset_vertex_state,
                       c.unset_material_state,
                       c.dropped_draws,
                       c.dropped_attributes,
                       c.list_writes,
                       c.hidden_reads,
                       c.term_vertices})
        o.u32(v);
}
void get_counts(In& in, sl_ninja_model_counts& c) {
    for (uint32_t* v : {&c.nodes,
                        &c.vertices,
                        &c.triangles,
                        &c.sections,
                        &c.cpu_vertices,
                        &c.scrambled_vertices,
                        &c.unwritten_reads,
                        &c.uncolored_reads,
                        &c.ignored_vertex_chunks,
                        &c.ignored_strip_chunks,
                        &c.volume_chunks,
                        &c.env_uv_strips,
                        &c.cp_overflows,
                        &c.uncached_draws,
                        &c.unreadable,
                        &c.null_reads,
                        &c.records,
                        &c.bad_parameters,
                        &c.unset_vertex_state,
                        &c.unset_material_state,
                        &c.dropped_draws,
                        &c.dropped_attributes,
                        &c.list_writes,
                        &c.hidden_reads,
                        &c.term_vertices})
        *v = in.u32();
    c.struct_size = sizeof c;
}
static_assert(sizeof(sl_ninja_model_counts) == 4 * (1 + count_words), "a count the store does not write");

// A layout's vertices word by word: the color's 4 bytes as they are, every other word a float's bits.
void put_layout(Out& o, uint32_t layout, const Vector<uint8_t>& vertices, const Vector<uint32_t>& indices) {
    const uint32_t stride = ginja_stride(layout);
    const bool color = (layout & 2) != 0;
    o.count(vertices.size() / stride);
    o.count(indices.size());
    for (size_t at = 0; at < vertices.size(); at += 4) {
        if (color && at % stride == ginja_color_offset(layout)) {
            o.bytes(vertices.data() + at, 4);
        } else {
            uint32_t w;
            std::memcpy(&w, vertices.data() + at, 4);
            o.u32(w);
        }
    }
    for (uint32_t i : indices)
        o.u32(i);
}

void put_model(Out& o, const sl_ninja_model& m, uint32_t size) {
    o.u32(magic);
    o.u32(compile_version);
    o.u32(size);
    o.u32(m.ginja ? kind_ginja : kind_chunk);
    o.u32(m.flags);
    o.u32(0);
    o.u64(m.key);
    put_counts(o, m.counts);
    put_list(o, m.nodes);
    if (const Ginja* g = m.ginja) {
        put_list(o, g->snapshots);
        for (const Vector<Visit>& visits : g->visits)
            put_list(o, visits);
        o.count(g->visit_sections.size());
        for (uint32_t s : g->visit_sections)
            o.u32(s);
        put_list(o, g->sections);
        put_list(o, g->node_uvs);
        o.u32(g->uv_arrays);
        for (uint32_t l = 0; l < ginja_layouts; ++l) {
            if (g->layouts)
                put_layout(o, l, g->layouts->layout_vertices[l], g->layouts->layout_indices[l]);
            else {
                static const Vector<uint8_t> empty_v;
                static const Vector<uint32_t> empty_i;
                put_layout(o, l, empty_v, empty_i);
            }
        }
        return;
    }
    o.u32(m.joint_count);
    o.u32(m.view_joint);
    put_list(o, m.terms);
    put_list(o, m.values);
    put_list(o, m.strips);
    put(o, m.end);
    put_list(o, m.sections);
    put_list(o, m.vertices);
    put_list(o, m.parts);
    o.count(m.indices.size());
    for (uint32_t i : m.indices)
        o.u32(i);
    o.count(m.joint_maps.size());
    for (uint32_t j : m.joint_maps)
        o.u32(j);
}

bool read_words(In& in, Vector<uint32_t>& v) {
    return in.list(v, 4, [&](uint32_t& w) { w = in.u32(); });
}

// ---- The checks, after the bytes are read: each index in range, each range inside its list, each count the sum ----

bool check_nodes(const sl_ninja_model& m) {
    const auto n = static_cast<uint32_t>(m.nodes.size());
    if (n == 0 || n > node_limit || m.counts.nodes != n || ((m.flags & SL_NINJA_COMPILE_MODEL) && n != 1))
        return false;
    for (uint32_t i = 0; i < n; ++i) {
        const sl_ninja_model_node& node = m.nodes[i];
        if (node.parent < -1 || node.parent >= static_cast<int32_t>(i) || (node.flags & ~SL_NINJA_MODEL_NODE_DRAWN))
            return false;
    }
    return true;
}

bool check_chunk(const sl_ninja_model& m) {
    const auto nodes = static_cast<uint32_t>(m.nodes.size());
    if (m.view_joint != none ? m.view_joint != nodes || m.joint_count != nodes + 1 : m.joint_count != nodes)
        return false;
    // Per joint, whether the section being checked maps it.
    Vector<uint8_t> mapped;
    if (!mapped.resize(m.joint_count, uint8_t{0}))
        return false;

    // The terms' chains, each its prev's and one more: a value's count is its chain's length.
    const auto terms = static_cast<uint32_t>(m.terms.size());
    Vector<uint32_t> length;
    if (!length.resize(terms))
        return false;
    for (uint32_t i = 0; i < terms; ++i) {
        const Term& t = m.terms[i];
        if (t.node >= nodes || (t.prev != none && t.prev >= i))
            return false;
        length[i] = t.prev == none ? 1u : length[t.prev] + 1u;
    }
    const auto values = static_cast<uint32_t>(m.values.size());
    if (values == 0)
        return false;
    const Value& zero = m.values[0];
    if (zero.last != none || zero.count != 0 || zero.slot != 0 || zero.unwritten_base)
        return false;
    for (uint32_t i = 1; i < values; ++i) {
        const Value& v = m.values[i];
        if (v.last >= terms || v.count != length[v.last])
            return false;
    }

    // The strips and sections: each section's strips one run of the strips, each naming it, and every other strip
    // naming none; the sections' vertices, indices and joint maps the lists' in order, end to end.
    const auto strips = static_cast<uint32_t>(m.strips.size());
    const auto sections = static_cast<uint32_t>(m.sections.size());
    const auto listed = [&](const Strip& s) {
        for (const Place* p : {&s.header, &s.material_at, &s.blend_at, &s.texture_at})
            if (p->list != none && p->list >= nodes)
                return false;
        return true;
    };
    for (const Strip& s : m.strips)
        if (s.node >= nodes || s.section < -1 || s.section >= static_cast<int32_t>(sections) ||
            (s.texture_node != none && s.texture_node >= nodes) || s.header.list == none || !listed(s))
            return false;
    if (m.end.node >= nodes || m.end.section != -1 || (m.end.texture_node != none && m.end.texture_node >= nodes) ||
        m.end.header.list != none || !listed(m.end))
        return false;
    uint64_t next_strip = 0, vertex = 0, index = 0, joint = 0, part = 0;
    uint32_t triangles = 0, cpu = 0, termed = 0;
    for (uint32_t k = 0; k < sections; ++k) {
        const Section& s = m.sections[k];
        if (s.node >= nodes || s.first_strip < next_strip ||
            (static_cast<uint64_t>(s.first_strip) < strips && s.texture_node != m.strips[s.first_strip].texture_node) ||
            static_cast<uint64_t>(s.first_strip) + s.strip_count > strips || s.first_vertex != vertex ||
            s.first_index != index || s.first_joint != joint)
            return false;
        for (uint64_t i = next_strip; i < s.first_strip; ++i)
            if (m.strips[i].section != -1)
                return false;
        for (uint32_t i = 0; i < s.strip_count; ++i)
            if (m.strips[s.first_strip + i].section != static_cast<int32_t>(k))
                return false;
        next_strip = static_cast<uint64_t>(s.first_strip) + s.strip_count;
        vertex += s.vertex_count;
        index += s.index_count;
        joint += s.joint_count;
        if (vertex > m.vertices.size() || index > m.indices.size() || joint > m.joint_maps.size())
            return false;
        for (uint32_t i = 0; i < s.index_count; ++i)
            if (m.indices[s.first_index + i] >= s.vertex_count)
                return false;
        // Its joint map: distinct joints; a CPU section's the view joint alone.
        const bool on_cpu = (s.bits & strip_cpu) != 0;
        bool ok = !on_cpu || s.joint_count <= 1;
        for (uint32_t i = 0; ok && i < s.joint_count; ++i) {
            const uint32_t j = m.joint_maps[s.first_joint + i];
            ok = j < m.joint_count && !mapped[j] && (!on_cpu || j == m.view_joint);
            if (ok)
                mapped[j] = 1;
        }
        // Its vertices' parts: the parts list's in order, end to end, at least one for each GPU vertex and none for
        // a CPU one, each part's joint in the section's map.
        for (uint32_t i = 0; ok && i < s.vertex_count; ++i) {
            const Vertex& v = m.vertices[s.first_vertex + i];
            ok = v.value < values && v.first_part == part && (on_cpu ? v.part_count == 0 : v.part_count != 0) &&
                 part + v.part_count <= m.parts.size();
            for (uint32_t q = 0; ok && q < v.part_count; ++q) {
                const uint32_t j = m.parts[v.first_part + q].joint;
                ok = j < m.joint_count && mapped[j];
            }
            if (ok) {
                part += v.part_count;
                termed += !on_cpu && !rigid(m.parts.data(), v) ? 1u : 0u;
            }
        }
        for (uint32_t i = 0; i < s.joint_count; ++i) {
            const uint32_t j = m.joint_maps[s.first_joint + i];
            if (j < m.joint_count)
                mapped[j] = 0;
        }
        if (!ok)
            return false;
        triangles += s.index_count / 3;
        cpu += on_cpu ? s.vertex_count : 0u;
    }
    for (uint64_t i = next_strip; i < strips; ++i)
        if (m.strips[i].section != -1)
            return false;
    return vertex == m.vertices.size() && index == m.indices.size() && joint == m.joint_maps.size() &&
           part == m.parts.size() && m.counts.sections == sections && m.counts.vertices == vertex &&
           m.counts.triangles == triangles && m.counts.cpu_vertices == cpu && m.counts.term_vertices == termed;
}

bool check_ginja(const sl_ninja_model& m) {
    const Ginja& g = *m.ginja;
    const auto nodes = static_cast<uint32_t>(m.nodes.size());
    const auto sections = static_cast<uint32_t>(g.sections.size());
    for (const Vector<Visit>& visits : g.visits)
        for (const Visit& v : visits)
            if (v.node >= nodes || v.snapshot >= g.snapshots.size() ||
                static_cast<uint64_t>(v.first) + v.count > g.visit_sections.size() ||
                (v.uv_array != none && v.uv_array >= g.uv_arrays))
                return false;
    for (const Snapshot& s : g.snapshots)
        for (uint32_t n = 0; n < 4; ++n)
            if ((s.map_set & (1u << n)) && s.map_node[n] >= nodes)
                return false;
    for (size_t i = 0; i < g.node_uvs.size(); ++i)
        if (g.node_uvs[i].node >= nodes || g.node_uvs[i].array >= g.uv_arrays ||
            (i > 0 && g.node_uvs[i].node < g.node_uvs[i - 1].node))
            return false;
    for (uint32_t s : g.visit_sections)
        if (s >= sections)
            return false;
    uint32_t vertices = 0;
    if (!g.layouts)
        return false;
    for (uint32_t l = 0; l < ginja_layouts; ++l) {
        const auto count = static_cast<uint32_t>(g.layouts->layout_vertices[l].size() / ginja_stride(l));
        const Vector<uint32_t>& indices = g.layouts->layout_indices[l];
        if (indices.size() % 3 != 0 || (indices.empty() && count != 0))
            return false;
        for (uint32_t i : indices)
            if (i >= count)
                return false;
        vertices += count;
    }
    uint32_t triangles = 0;
    for (uint32_t k = 0; k < sections; ++k) {
        const GinjaSection& s = g.sections[k];
        if (s.node >= nodes || g.layouts->layout_indices[s.layout].empty() ||
            static_cast<uint64_t>(s.first_index) + s.index_count > g.layouts->layout_indices[s.layout].size())
            return false;
        if (k > 0) { // sorted, each once (sort_sections)
            const GinjaSection& p = g.sections[k - 1];
            const uint32_t a[5] = {p.node, p.record, p.layout, p.first_index, p.index_count};
            const uint32_t b[5] = {s.node, s.record, s.layout, s.first_index, s.index_count};
            int order = 0;
            for (int i = 0; i < 5 && order == 0; ++i)
                order = a[i] < b[i] ? -1 : a[i] > b[i] ? 1 : 0;
            if (order >= 0)
                return false;
        }
        triangles += s.index_count / 3;
    }
    return m.counts.sections == sections && m.counts.triangles == triangles && m.counts.vertices == vertices &&
           m.counts.hidden_reads == 0 && m.counts.term_vertices == 0;
}

// Reads the body after the header into m: false when the bytes are not a whole model.
bool read_body(In& in, sl_ninja_model& m) {
    get_counts(in, m.counts);
    in.list(m.nodes, node_bytes, [&](sl_ninja_model_node& n) { get(in, n); });
    uint32_t bad = 0;
    if (Ginja* g = m.ginja) {
        in.list(g->snapshots, snapshot_bytes, [&](Snapshot& s) { get(in, s, bad); });
        for (Vector<Visit>& visits : g->visits)
            in.list(visits, visit_bytes, [&](Visit& v) { get(in, v, bad); });
        read_words(in, g->visit_sections);
        in.list(g->sections, ginja_section_bytes, [&](GinjaSection& s) { get(in, s, bad); });
        in.list(g->node_uvs, node_uv_bytes, [&](NodeUv& n) {
            n.node = in.u32();
            n.array = in.u32();
        });
        g->uv_arrays = in.u32();
        g->layouts = sonar::mem_new<GinjaLayouts>();
        if (!g->layouts) {
            in.set_out_of_memory();
            return false;
        }
        for (uint32_t l = 0; l < ginja_layouts && in.ok(); ++l) {
            const uint32_t stride = ginja_stride(l);
            uint32_t vertices = 0, indices = 0;
            if (!in.count(vertices, stride) || !in.count(indices, 4))
                break;
            Vector<uint8_t>& bytes = g->layouts->layout_vertices[l];
            if (!bytes.resize(static_cast<size_t>(vertices) * stride)) {
                in.set_out_of_memory();
                break;
            }
            const bool color = (l & 2) != 0;
            for (size_t at = 0; at < bytes.size() && in.ok(); at += 4) {
                if (color && at % stride == ginja_color_offset(l)) {
                    in.bytes(bytes.data() + at, 4);
                } else {
                    const uint32_t w = in.u32();
                    std::memcpy(bytes.data() + at, &w, 4);
                }
            }
            Vector<uint32_t>& list = g->layouts->layout_indices[l];
            if (in.ok() && !list.resize(indices)) {
                in.set_out_of_memory();
                break;
            }
            for (uint32_t i = 0; i < indices && in.ok(); ++i)
                list[i] = in.u32();
        }
        if (!in.done() || bad)
            return false;
        if (!g->node_ids.resize(m.nodes.size())) {
            in.set_out_of_memory();
            return false;
        }
        for (size_t i = 0; i < m.nodes.size(); ++i)
            g->node_ids[i] = static_cast<uint32_t>(i);
        return check_nodes(m) && check_ginja(m);
    }
    m.joint_count = in.u32();
    m.view_joint = in.u32();
    in.list(m.terms, term_bytes, [&](Term& t) { get(in, t, bad); });
    in.list(m.values, value_bytes, [&](Value& v) { get(in, v, bad); });
    in.list(m.strips, strip_bytes, [&](Strip& s) { get(in, s, bad); });
    get(in, m.end, bad);
    in.list(m.sections, section_bytes, [&](Section& s) { get(in, s, bad); });
    in.list(m.vertices, vertex_bytes, [&](Vertex& v) { get(in, v); });
    in.list(m.parts, part_bytes, [&](Part& p) { get(in, p); });
    read_words(in, m.indices);
    read_words(in, m.joint_maps);
    if (!in.done() || bad)
        return false;
    return check_nodes(m) && check_chunk(m);
}

} // namespace
} // namespace sonar::ninja

uint32_t sl_ninja_compile_version(void) { return sonar::ninja::compile_version; }

size_t sl_ninja_model_write(const sl_ninja_model* model, void* out, size_t capacity) {
    using sonar::ninja::Out;
    if (!model)
        return 0;
    Out count;
    sonar::ninja::put_model(count, *model, 0);
    const uint64_t size = count.size();
    if (size > sonar::ninja::size_limit || size > SIZE_MAX)
        return 0;
    if (out && capacity >= size) {
        Out to(static_cast<uint8_t*>(out));
        sonar::ninja::put_model(to, *model, static_cast<uint32_t>(size));
    }
    return static_cast<size_t>(size);
}

namespace {

sl_result model_read_from_in(sonar::ninja::In& in, size_t size, void (*release_raw)(void*), void* release_ctx,
                             bool create_meshes, sl_ninja_model** out) {
    using namespace sonar::ninja;
    auto do_release = [&]() {
        if (release_raw)
            release_raw(release_ctx);
    };
    const uint32_t m = in.u32(), version = in.u32();
    if (!in.ok() || m != magic) {
        do_release();
        return SL_ERROR_IO;
    }
    if (version != compile_version) {
        do_release();
        return SL_ERROR_VERSION_MISMATCH;
    }
    const uint32_t total = in.u32(), kind = in.u32(), flags = in.u32(), reserved = in.u32();
    const uint64_t key = in.u64();
    if (!in.ok() || total != size || kind > kind_ginja || (flags & ~compile_flags) != 0 || reserved != 0) {
        do_release();
        return SL_ERROR_IO;
    }

    auto* model = sonar::mem_new<sl_ninja_model>();
    if (!model) {
        do_release();
        return SL_ERROR_OUT_OF_MEMORY;
    }
    model->flags = flags;
    model->key = key;
    if (kind == kind_ginja && !(model->ginja = sonar::mem_new<Ginja>())) {
        sonar::mem_delete(model);
        do_release();
        return SL_ERROR_OUT_OF_MEMORY;
    }
    if (!read_body(in, *model)) {
        sonar::mem_delete(model);
        do_release();
        return in.out_of_memory() ? SL_ERROR_OUT_OF_MEMORY : SL_ERROR_IO;
    }
    // Free raw serialized bytes BEFORE allocating core GPU meshes so peak transient RAM never doubles.
    do_release();
    if (!create_meshes) {
        if (!model->ginja) {
            model->vertices = sonar::Vector<Vertex>();
            model->parts = sonar::Vector<Part>();
            model->indices = sonar::Vector<uint32_t>();
            model->sections = sonar::Vector<Section>();
        }
        *out = model;
        return SL_OK;
    }
    if (!(model->ginja ? make_ginja_meshes(*model) : make_chunk_mesh(*model))) {
        sonar::mem_delete(model);
        return SL_ERROR_OUT_OF_MEMORY;
    }
#if defined(SL_PLATFORM_CONSOLE)
    if (model->ginja && model->ginja->layouts) {
        sonar::mem_delete(model->ginja->layouts);
        model->ginja->layouts = nullptr;
    }
#endif
#if defined(SL_PLATFORM_DREAMCAST)
    if (model->ginja)
        model->ginja->visits[static_cast<uint32_t>(GinjaRun::shadow)] = sonar::Vector<Visit>();
#endif
    *out = model;
    return SL_OK;
}

sl_result model_read_impl(void* data, size_t size, void (*free_fn)(void*), bool create_meshes, sl_ninja_model** out) {
    struct ReleaseCtx {
        void* data;
        void (*free_fn)(void*);
    } ctx{data, free_fn};
    auto release_fn = [](void* p) {
        auto* c = static_cast<ReleaseCtx*>(p);
        if (c->free_fn && c->data) {
            c->free_fn(c->data);
            c->data = nullptr;
        }
    };
    if (!out) {
        release_fn(&ctx);
        return SL_ERROR_INVALID_ARGUMENT;
    }
    *out = nullptr;
    if (!data) {
        release_fn(&ctx);
        return SL_ERROR_INVALID_ARGUMENT;
    }
    sonar::ninja::In in(static_cast<const uint8_t*>(data), size);
    return model_read_from_in(in, size, release_fn, &ctx, create_meshes, out);
}

} // namespace

sl_result sl_ninja_model_read(const void* data, size_t size, sl_ninja_model** out) {
    return model_read_impl(const_cast<void*>(data), size, nullptr, true, out);
}

sl_result sl_ninja_model_read_owned(void* data, size_t size, void (*free_fn)(void*), sl_ninja_model** out) {
    return model_read_impl(data, size, free_fn, true, out);
}

sl_result sl_ninja_model_read_stream(sl_ninja_read_fn read_fn, void* user, size_t size, sl_ninja_model** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    if (!read_fn)
        return SL_ERROR_INVALID_ARGUMENT;
    sonar::ninja::In in(read_fn, user, size);
    return model_read_from_in(in, size, nullptr, nullptr, true, out);
}

sl_result sl_ninja_model_read_source_only(void* data, size_t size, void (*free_fn)(void*), sl_ninja_model** out) {
    return model_read_impl(data, size, free_fn, false, out);
}

void sl_ninja_model_release_source(sl_ninja_model* model) {
    if (!model || model->ginja)
        return;
    for (const sonar::ninja::Section& s : model->sections) {
        if ((s.bits & sonar::ninja::strip_cpu) != 0)
            return;
    }
    model->terms = sonar::Vector<sonar::ninja::Term>();
    model->values = sonar::Vector<sonar::ninja::Value>();
    model->vertices = sonar::Vector<sonar::ninja::Vertex>();
    model->parts = sonar::Vector<sonar::ninja::Part>();
    model->indices = sonar::Vector<uint32_t>();
}
