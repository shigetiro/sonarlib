// SPDX-License-Identifier: GPL-3.0-or-later
// The chunk compile: an object tree's walk (transform_chunk_object_tree, the motion walks), each node's chunk model
// as draw_chunk_vertices_cached runs it, its vertex list as dispatch_chunk_vertex_list writes the vertex cache, and its
// polygon list as dispatch_chunk_polygon_list draws strips of the cache's entries, read as data in the console's
// order. Then each entry a strip reads becomes a vertex of a core mesh in its writers' space, or is left to the CPU.
#include "compile.hpp"
#include "read.hpp"
#include "walk.hpp"

#include <sonar/base/hash.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/fmt/gx/display_list.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

namespace sonar::ninja {
namespace {

// A single as psq_st and stfs store it after these instructions: a denormal becomes a zero of its sign.
float flush(float v) { return std::fpclassify(v) == FP_SUBNORMAL ? std::copysign(0.0f, v) : v; }

const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};

// The paired loops' point and vector (transform_vertex_pos_normal_ps, the weighted loop): each row a chain of fused
// multiply-adds from the translation, or from the first product.
void paired_point(const sl_mat34& a, const float* p, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = std::fmaf(a.m[r][2], p[2], std::fmaf(a.m[r][1], p[1], std::fmaf(a.m[r][0], p[0], a.m[r][3])));
}
void paired_vector(const sl_mat34& a, const float* n, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = std::fmaf(a.m[r][2], n[2], std::fmaf(a.m[r][1], n[1], a.m[r][0] * n[0]));
}

// The plain point and vector (transform_point_by_current_matrix, rotate_vector_by_current_matrix, PSMTXMultVec): two
// lanes, (m0 x fused with m2 z) + (m1 y fused with m3 times 1 or 0), stored.
void plain_point(const sl_mat34& a, const float* p, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = flush(std::fmaf(a.m[r][2], p[2], a.m[r][0] * p[0]) + std::fmaf(a.m[r][3], 1.0f, a.m[r][1] * p[1]));
}
void plain_vector(const sl_mat34& a, const float* n, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = flush(std::fmaf(a.m[r][2], n[2], a.m[r][0] * n[0]) + std::fmaf(a.m[r][3], 0.0f, a.m[r][1] * n[1]));
}

} // namespace

bool invert(const sl_mat34& a, sl_mat34& out) {
    const auto& e = a.m;
    const float c00 = e[1][1] * e[2][2] - e[1][2] * e[2][1];
    const float c01 = e[1][2] * e[2][0] - e[1][0] * e[2][2];
    const float c02 = e[1][0] * e[2][1] - e[1][1] * e[2][0];
    const float det = e[0][0] * c00 + e[0][1] * c01 + e[0][2] * c02;
    if (!(std::fabs(det) > 0.0f) || !std::isfinite(det))
        return false;
    const float inv = 1.0f / det;
    sl_mat34 r{{{c00 * inv, (e[0][2] * e[2][1] - e[0][1] * e[2][2]) * inv,
                 (e[0][1] * e[1][2] - e[0][2] * e[1][1]) * inv, 0.0f},
                {c01 * inv, (e[0][0] * e[2][2] - e[0][2] * e[2][0]) * inv,
                 (e[0][2] * e[1][0] - e[0][0] * e[1][2]) * inv, 0.0f},
                {c02 * inv, (e[0][1] * e[2][0] - e[0][0] * e[2][1]) * inv,
                 (e[0][0] * e[1][1] - e[0][1] * e[1][0]) * inv, 0.0f}}};
    for (auto& row : r.m) {
        row[3] = -(row[0] * e[0][3] + row[1] * e[1][3] + row[2] * e[2][3]);
        for (float v : row)
            if (!std::isfinite(v))
                return false;
    }
    out = r;
    return true;
}

namespace {

void rest_point(const sl_mat34& b, const float* p, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = b.m[r][0] * p[0] + b.m[r][1] * p[1] + b.m[r][2] * p[2] + b.m[r][3];
}
void rest_vector(const sl_mat34& b, const float* n, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = b.m[r][0] * n[0] + b.m[r][1] * n[1] + b.m[r][2] * n[2];
}

uint64_t float_bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}

// The console's vertex cache: what each slot holds now.
struct Slot {
    uint32_t value = 0;
    uint32_t colour = 0;
    uint32_t colour_value = 0;
};

struct WeldKey {
    uint32_t value;
    uint32_t colour_value;
    uint32_t s;
    uint32_t t;
    bool operator==(const WeldKey&) const = default;
};

// What classify gives a read's value.
struct Class {
    bool done = false;
    bool cpu = false;
    bool mean = false; // several nodes' writes that do not meet at rest, at their weighted mean there, or of more than
                       // four nodes, folded into four: the console's sum at rest, near it in a pose
    Vertex vertex;
};

// The mesh's vertex: 40 bytes without the weights.
struct MeshVertex {
    float position[3];
    float normal[3];
    uint8_t colour[4];
    float uv[2];
    uint8_t joints[4];
    float weights[4];
};
static_assert(offsetof(MeshVertex, weights) == 40 && sizeof(MeshVertex) == 56);
constexpr uint32_t short_vertex = 40;

class Compiler {
  public:
    Compiler(const sl_ninja_source& source, sl_ninja_model& model) : source_(source), read_(source), m_(model) {}

    sl_result run(uint32_t address);

  private:
    sl_result walk(uint32_t root);
    sl_result single(uint32_t address);
    void run_model(uint32_t node, uint32_t address);
    void run_vertex_list(uint32_t node, uint32_t address);
    void write(uint32_t node, uint32_t slot, Term term, const uint32_t* colour);
    void run_polygon_list(uint32_t node, uint32_t address, uint32_t depth);
    uint32_t strip(uint32_t node, uint32_t at, uint16_t header);
    Slot* slot(uint32_t index);

    bool build();
    bool classify_strips();
    const Class* classify(uint32_t value, bool needs_normal);
    bool rest_joint(uint32_t node, uint32_t& joint);
    bool mean(const uint32_t* chain, uint32_t n, const sl_mat34* rest, float position[3], float normal[3]) const;
    void fold(uint32_t* nodes, float* weights, uint32_t& count) const;
    bool make_sections();
    bool add_strip(Section& section, const Strip& strip, HashMap<uint32_t, uint32_t>& local,
                   HashMap<WeldKey, uint32_t>& weld);

    void mix(uint64_t v) { m_.key = hash_combine(m_.key, v); }
    bool fail() {
        failed_ = true;
        return false;
    }

    const sl_ninja_source& source_;
    const Reader read_;
    sl_ninja_model& m_;
    bool failed_ = false;

    // The draw's state, as the console's globals hold it through one tree.
    Vector<Slot> slots_;
    uint32_t colour_writes_ = 0;
    bool has_vc_ = false;
    bool plain_top_ = false;
    int32_t prev_ = 0;
    int32_t dirty_ = -1;
    bool first_strip_ = true;
    bool blend_dirty_ = false;
    uint16_t blend_ = 0;
    bool blend_set_ = false;
    uint8_t material_[4] = {0xFF, 0xFF, 0xFF, 0xFF};
    bool material_set_ = false;
    bool material_chunk_ = false;
    int32_t texture_ = -1;
    uint8_t wrap_s_ = 1, wrap_t_ = 1;
    bool lit_ = false;
    bool material_vtx_ = false;
    uint32_t cp_[cp_slots] = {};
    bool cp_set_[cp_slots] = {};
    // With SL_NINJA_COMPILE_ALL_NODES, per value: the hidden node whose write is in its chain, none, or several.
    Vector<uint32_t> hidden_writer_;

    // The build's.
    float tolerance_ = 0.0f;
    float normal_tolerance_ = 0.0f;
    Vector<int32_t> rest_joint_of_; // per node: its rest joint's index in rest_joints, -1 none, -2 no inverse
    Vector<uint8_t> scrambled_;     // per value: counted
    Vector<Class> classes_[2];      // per value, without and with a normal needed
    bool needs_view_ = false;
};

sl_result Compiler::run(uint32_t address) {
    mix(m_.flags);
    if (!m_.values.push_back(Value{})) // value 0: a slot never written
        return SL_ERROR_OUT_OF_MEMORY;
    if ((m_.flags & SL_NINJA_COMPILE_ALL_NODES) && !hidden_writer_.push_back(none))
        return SL_ERROR_OUT_OF_MEMORY;
    const sl_result r = m_.flags & SL_NINJA_COMPILE_MODEL ? single(address) : walk(address);
    if (r != SL_OK)
        return r;
    m_.end.blend = blend_;
    std::memcpy(m_.end.material, material_, sizeof m_.end.material);
    m_.end.texture = texture_;
    m_.end.wrap_s = wrap_s_;
    m_.end.wrap_t = wrap_t_;
    m_.end.bits = (blend_set_ ? strip_blend_set : 0u) | (material_set_ ? strip_material_set : 0u) |
                  (material_chunk_ ? strip_material_chunk : 0u);
    if (failed_ || !build())
        return SL_ERROR_OUT_OF_MEMORY;
    return SL_OK;
}

sl_result Compiler::single(uint32_t address) {
    const sl_result r = single_node(source_, address, 8, m_);
    if (r == SL_OK)
        run_model(0, address);
    return r;
}

sl_result Compiler::walk(uint32_t root) {
    return walk_tree(source_, root, m_, [this](uint32_t index, uint32_t model) {
        run_model(index, model);
        return !failed_;
    });
}

// draw_chunk_vertices_cached: the vertex list, then the polygon list, each when its pointer is not 0.
void Compiler::run_model(uint32_t node, uint32_t address) {
    const uint8_t* p = read_.bytes(address, 8);
    if (!p) {
        ++m_.counts.unreadable;
        return;
    }
    m_.nodes[node].flags |= SL_NINJA_MODEL_NODE_DRAWN;
    has_vc_ = false;
    const uint32_t vertices = read_.pointer(p);
    const uint32_t polygons = read_.pointer(p + 4);
    mix(0x564C0000u | (vertices ? 1u : 0u) | (polygons ? 2u : 0u));
    if (vertices)
        run_vertex_list(node, vertices);
    if (polygons && !failed_)
        run_polygon_list(node, polygons, 0);
}

Slot* Compiler::slot(uint32_t index) {
    if (index >= slots_.size() && !slots_.resize(index + 1)) {
        fail();
        return nullptr;
    }
    return &slots_[index];
}

void Compiler::write(uint32_t node, uint32_t index, Term term, const uint32_t* colour) {
    Slot* s = slot(index);
    if (!s)
        return;
    term.node = node;
    Value v;
    v.slot = index;
    v.count = 1;
    if (term.add) {
        if (s->value == 0) {
            v.unwritten_base = true;
            ++m_.counts.unwritten_reads;
        } else {
            const Value& before = m_.values[s->value];
            term.prev = before.last;
            v.count = before.count + 1;
            v.unwritten_base = before.unwritten_base;
        }
    }
    v.last = static_cast<uint32_t>(m_.terms.size());
    if (!m_.terms.push_back(term) || !m_.values.push_back(v)) {
        fail();
        return;
    }
    if (m_.flags & SL_NINJA_COMPILE_ALL_NODES) {
        uint32_t hidden = term.add && s->value != 0 ? hidden_writer_[s->value] : none;
        if (m_.nodes[node].node.flags & SL_NINJA_EVAL_HIDE)
            hidden = hidden == none || hidden == node ? node : hidden_by_several;
        if (!hidden_writer_.push_back(hidden)) {
            fail();
            return;
        }
    }
    s->value = static_cast<uint32_t>(m_.values.size() - 1);
    if (colour) {
        s->colour = *colour;
        s->colour_value = ++colour_writes_;
    }
}

// dispatch_chunk_vertex_list: chunks until one whose low byte is 0xFF, each its type and length word and its offset
// and count word, then count records; the next chunk 4 * (1 + length) bytes on.
void Compiler::run_vertex_list(uint32_t node, uint32_t address) {
    plain_top_ = false;
    for (uint32_t n = 0; n < chunk_limit && !failed_; ++n) {
        const uint8_t* p = read_.bytes(address, 4);
        if (!p) {
            ++m_.counts.unreadable;
            return;
        }
        const uint32_t word = read_.u32(p);
        if ((word & 0xFFu) == 0xFFu) {
            mix(0xFFu);
            return;
        }
        p = read_.bytes(address, 8);
        if (!p) {
            ++m_.counts.unreadable;
            return;
        }
        const uint32_t type = word & 0xFFFFu;
        const uint32_t info = read_.u32(p + 4);
        const uint32_t count = info >> 16;
        const uint32_t offset = info & 0xFFFFu;
        const uint32_t next = address + 4u * (1u + (word >> 16));
        size_t size = 0;
        switch (type & 0xFFu) {
        case static_cast<uint32_t>(Kind::pos_normal): size = 0x18; break;
        case static_cast<uint32_t>(Kind::weighted):
        case static_cast<uint32_t>(Kind::pos_normal_colour): size = 0x1C; break;
        case static_cast<uint32_t>(Kind::colour): size = 0x10; break;
        default:
            ++m_.counts.ignored_vertex_chunks;
            address = next;
            continue;
        }
        mix(type);
        mix(info);
        const auto kind = static_cast<Kind>(type & 0xFFu);
        const uint8_t* records = count ? read_.bytes(address + 8, size * count) : nullptr;
        if (count && !records) {
            ++m_.counts.unreadable;
            return;
        }
        if (kind == Kind::colour)
            has_vc_ = true;
        for (uint32_t i = 0; i < count && !failed_; ++i) {
            const uint8_t* r = records + size * i;
            Term t;
            t.kind = kind;
            for (int c = 0; c < 3; ++c) {
                t.position[c] = read_.f32(r + 4 * c);
                mix(float_bits(t.position[c]));
            }
            if (kind != Kind::colour)
                for (int c = 0; c < 3; ++c) {
                    t.normal[c] = read_.f32(r + 0xC + 4 * c);
                    mix(float_bits(t.normal[c]));
                }
            uint32_t index = offset + i;
            uint32_t colour = 0;
            switch (kind) {
            case Kind::pos_normal:
                t.layout = plain_top_ ? Layout::p : Layout::correct;
                write(node, index, t, nullptr);
                break;
            case Kind::weighted: {
                const int16_t weight = read_.s16(r + 0x18);
                const uint16_t at = read_.u16(r + 0x1A);
                mix(static_cast<uint16_t>(weight));
                mix(at);
                t.weight = static_cast<float>(weight) * (1.0f / 256.0f);
                t.add = (((type & ~0x8000u) >> 8) & 0xFFu) != 0;
                t.layout = plain_top_ ? Layout::p : Layout::correct;
                index = offset + at;
                write(node, index, t, nullptr);
                break;
            }
            case Kind::pos_normal_colour:
                colour = cvt_fp2unsigned(read_.f32(r + 0x18));
                mix(colour);
                t.layout = plain_top_ ? Layout::correct : Layout::q;
                write(node, index, t, &colour);
                break;
            case Kind::colour:
                colour = read_.u32(r + 0xC);
                mix(colour);
                t.normal[1] = 1.0f;
                t.layout = Layout::correct;
                write(node, index, t, &colour);
                break;
            }
        }
        // A colour chunk pops the paired matrix and pushes a plain copy: the chunks after it read that.
        if (kind == Kind::colour)
            plain_top_ = true;
        address = next;
    }
    ++m_.counts.unreadable;
}

// dispatch_chunk_polygon_list: 16-bit chunks until 0x00FF.
void Compiler::run_polygon_list(uint32_t node, uint32_t address, uint32_t depth) {
    for (uint32_t n = 0; n < chunk_limit && !failed_; ++n) {
        const uint8_t* p = read_.bytes(address, 2);
        if (!p) {
            ++m_.counts.unreadable;
            return;
        }
        const uint16_t header = read_.u16(p);
        if (header == 0x00FFu) {
            mix(0xFFu);
            return;
        }
        const uint32_t at = address;
        address += 2;
        const uint32_t type = header & 0xFFu;
        const uint32_t index = (header >> 8) & 0xFFu;
        mix(header);
        if (type < 8) {
            if (type == 1) { // set_chunk_blend
                blend_ = static_cast<uint16_t>(header & 0x3F00u);
                blend_set_ = true;
                blend_dirty_ = true;
            } else if (type == 4) { // the rest of the list is kept for a draw chunk, and not drawn now
                if (index >= cp_entries)
                    ++m_.counts.cp_overflows;
                cp_[index] = address;
                cp_set_[index] = true;
                return;
            } else if (type == 5) {
                if (!cp_set_[index])
                    ++m_.counts.uncached_draws;
                else if (depth >= dp_depth_limit)
                    ++m_.counts.unreadable;
                else
                    run_polygon_list(node, cp_[index], depth + 1);
            }
            continue;
        }
        if (type < 16) { // apply_chunk_texture_command
            const uint8_t* w = read_.bytes(address, 2);
            if (!w) {
                ++m_.counts.unreadable;
                return;
            }
            const uint16_t word = read_.u16(w);
            address += 2;
            mix(word);
            texture_ = static_cast<int32_t>(word & 0x1FFFu);
            wrap_s_ = header & 0x2000u ? 0 : header & 0x8000u ? 2 : 1;
            wrap_t_ = header & 0x1000u ? 0 : header & 0x4000u ? 2 : 1;
            continue;
        }
        if (type < 64) { // set_chunk_blend, submit_chunk_material_color
            const uint8_t* w = read_.bytes(address, 2);
            if (!w) {
                ++m_.counts.unreadable;
                return;
            }
            const int16_t size = read_.s16(w);
            address += 2;
            mix(static_cast<uint16_t>(size));
            blend_ = static_cast<uint16_t>(header & 0x3F00u);
            blend_set_ = blend_dirty_ = material_chunk_ = true;
            if (type >= 0x38)
                ++m_.counts.volume_chunks;
            if ((type - 0x10u) & 1u) {
                const uint8_t* d = read_.bytes(address, 4);
                if (!d) {
                    ++m_.counts.unreadable;
                    return;
                }
                const uint16_t gb = read_.u16(d);
                const uint16_t ar = read_.u16(d + 2);
                mix(gb);
                mix(ar);
                material_[0] = static_cast<uint8_t>(ar);
                material_[1] = static_cast<uint8_t>(gb >> 8);
                material_[2] = static_cast<uint8_t>(gb);
                material_[3] = static_cast<uint8_t>(ar >> 8);
                material_set_ = true;
            }
            if (size < 0) {
                ++m_.counts.unreadable;
                return;
            }
            address += 2u * static_cast<uint32_t>(size);
            continue;
        }
        address = strip(node, at, header);
        if (address == 0)
            return;
    }
    ++m_.counts.unreadable;
}

// One strip chunk at at: its header, size and info, then its strips; returns the next chunk's address, 0 to end
// the list.
uint32_t Compiler::strip(uint32_t node, uint32_t at, uint16_t header) {
    const uint8_t* p = read_.bytes(at + 2, 4);
    if (!p) {
        ++m_.counts.unreadable;
        return 0;
    }
    const uint16_t strip_size = read_.u16(p);
    const uint16_t info = read_.u16(p + 2);
    const uint32_t next = at + 4u + 2u * strip_size;
    mix(strip_size);
    mix(info);

    // The state the draw sets: the lighting when the flags' first bit changed, with the colour list's has_vc.
    const int32_t flags = static_cast<int16_t>(header) >> 8;
    const int32_t changed = (flags ^ prev_) | dirty_;
    prev_ = flags;
    dirty_ = 0;
    if (changed & 1) {
        lit_ = !has_vc_ && !(flags & 1);
        material_vtx_ = has_vc_;
    }
    Strip s;
    s.node = node;
    s.wire = header;
    s.blend = blend_;
    std::memcpy(s.material, material_, sizeof s.material);
    s.texture = texture_;
    s.wrap_s = wrap_s_;
    s.wrap_t = wrap_t_;
    s.bits = (blend_set_ ? strip_blend_set : 0u) | (material_set_ ? strip_material_set : 0u) |
             (material_chunk_ ? strip_material_chunk : 0u) | (has_vc_ ? strip_has_vc : 0u) | (lit_ ? strip_lit : 0u) |
             (material_vtx_ ? strip_material_vtx : 0u) | (first_strip_ ? strip_first : 0u) |
             (blend_dirty_ ? strip_blend_dirty : 0u);
    first_strip_ = false;
    blend_dirty_ = false;

    const uint32_t type = header & 0xFFu;
    const bool env = (flags & 0x40) != 0;
    if (type == 0x40)
        s.path = env ? Path::plain_env : Path::plain;
    else if (type == 0x41 || type == 0x42)
        s.path = env ? Path::env_uv : has_vc_ ? Path::color_textured : Path::textured;
    s.first_run = static_cast<uint32_t>(m_.runs.size());
    if (s.path == Path::ignored) {
        ++m_.counts.ignored_strip_chunks;
        if (!m_.strips.push_back(s))
            fail();
        return next;
    }
    if (s.path == Path::env_uv)
        ++m_.counts.env_uv_strips;

    // The strips read within the chunk: idx, then s and t on a textured path, then skip more shorts, each vertex.
    const uint32_t window = strip_size > 0 ? strip_size - 1u : 0u;
    const uint8_t* data = window ? read_.bytes(at + 6, 2u * window) : nullptr;
    const uint32_t skip = (info >> 14) & 3u;
    const uint32_t count = info & 0x3FFFu;
    const bool uv = path_has_uv(s.path);
    const uint32_t stride = (uv ? 3u : 1u) + skip;
    const float scale = type == 0x41 ? 1.0f / 256.0f : 1.0f / 4096.0f;
    const uint32_t offset = s.path == Path::env_uv ? 2u : 0u;
    uint32_t cursor = 0;
    bool hidden_read = false;
    if (count == 0 || (window && !data))
        ++m_.counts.unreadable;
    for (uint32_t c = 0; c < count && (data || !window) && !failed_; ++c) {
        if (cursor + 1 > window) {
            ++m_.counts.unreadable;
            break;
        }
        const int16_t stored = read_.s16(data + 2 * cursor++);
        const uint32_t n = static_cast<uint32_t>(stored < 0 ? -static_cast<int32_t>(stored) : stored);
        // The run's last vertex needs its index, and its coordinates on a textured path, inside the chunk.
        if (n == 0 || (n - 1) * stride + (uv ? 3u : 1u) > window - cursor) {
            ++m_.counts.unreadable;
            break;
        }
        Run run;
        run.first_read = static_cast<uint32_t>(m_.reads.size());
        run.count = n;
        mix(static_cast<uint16_t>(stored));
        bool bad = false;
        bool run_hidden = false;
        for (uint32_t v = 0; v < n; ++v, cursor += stride) {
            const int16_t idx = read_.s16(data + 2 * cursor);
            if (idx < 0) {
                bad = true;
                break;
            }
            mix(static_cast<uint16_t>(idx));
            const uint32_t at_slot = static_cast<uint32_t>(idx) + offset;
            const Slot held = at_slot < slots_.size() ? slots_[at_slot] : Slot{};
            Read r;
            r.value = held.value;
            if (held.value == 0)
                ++m_.counts.unwritten_reads;
            if (!hidden_writer_.empty()) {
                const uint32_t hidden = hidden_writer_[held.value];
                run_hidden = run_hidden || (hidden != none && hidden != node);
            }
            if (s.path == Path::color_textured) {
                if (held.colour_value == 0) {
                    ++m_.counts.uncolored_reads;
                    r.colour = 0xFFFFFFFFu;
                } else {
                    r.colour = held.colour;
                    r.colour_value = held.colour_value;
                }
            }
            if (uv) {
                const int16_t su = read_.s16(data + 2 * (cursor + 1));
                const int16_t tv = read_.s16(data + 2 * (cursor + 2));
                mix(static_cast<uint16_t>(su));
                mix(static_cast<uint16_t>(tv));
                r.s = static_cast<float>(su) * scale;
                r.t = static_cast<float>(tv) * scale;
            }
            if (!m_.reads.push_back(r)) {
                fail();
                return 0;
            }
        }
        if (bad) {
            ++m_.counts.unreadable;
            while (m_.reads.size() > run.first_read)
                m_.reads.pop_back();
            break;
        }
        if (!m_.runs.push_back(run)) {
            fail();
            return 0;
        }
        ++s.run_count;
        hidden_read = hidden_read || run_hidden;
    }
    m_.counts.hidden_reads += hidden_read ? 1u : 0u;
    if (!m_.strips.push_back(s)) {
        fail();
        return 0;
    }
    return next;
}

// ---- The build ----

bool Compiler::build() {
    const uint32_t count = static_cast<uint32_t>(m_.nodes.size());
    m_.counts.nodes = count;
    if (!m_.rest.resize(count) || !rest_joint_of_.resize(count, -1) || !scrambled_.resize(m_.values.size(), 0) ||
        !classes_[0].resize(m_.values.size()) || !classes_[1].resize(m_.values.size()))
        return false;
    sl_ninja_pose(&m_, nullptr, nullptr, m_.rest.data(), count);

    // The tolerances: a 1024th of the rest pose's largest side, and of its largest normal component.
    float lo[3] = {INFINITY, INFINITY, INFINITY}, hi[3] = {-INFINITY, -INFINITY, -INFINITY};
    float normal = 0.0f;
    for (const Term& t : m_.terms) {
        if (t.layout != Layout::correct)
            continue;
        float q[3], n[3];
        rest_point(m_.rest[t.node], t.position, q);
        rest_vector(m_.rest[t.node], t.normal, n);
        for (int c = 0; c < 3; ++c) {
            if (std::isfinite(q[c])) {
                lo[c] = q[c] < lo[c] ? q[c] : lo[c];
                hi[c] = q[c] > hi[c] ? q[c] : hi[c];
            }
            if (t.kind != Kind::colour && std::isfinite(n[c]) && std::fabs(n[c]) > normal)
                normal = std::fabs(n[c]);
        }
    }
    float size = 0.0f;
    for (int c = 0; c < 3; ++c)
        if (hi[c] >= lo[c] && hi[c] - lo[c] > size)
            size = hi[c] - lo[c];
    tolerance_ = size / 1024.0f;
    normal_tolerance_ = normal / 1024.0f;

    if (!classify_strips())
        return false;
    const uint32_t rest = static_cast<uint32_t>(m_.rest_joints.size());
    m_.joint_count = count + rest;
    if (needs_view_)
        m_.view_joint = m_.joint_count++;
    if (!make_sections() || !make_chunk_mesh(m_))
        return false;
    m_.reads.reset();
    m_.runs.reset();
    for (auto& c : classes_)
        c.reset();
    return true;
}

bool needs_normal(const Strip& s) { return needs_normal(s.path, s.bits); }

bool Compiler::rest_joint(uint32_t node, uint32_t& joint) {
    int32_t& r = rest_joint_of_[node];
    if (r == -2)
        return false;
    if (r < 0) {
        sl_mat34 inverse;
        if (!invert(m_.rest[node], inverse)) {
            r = -2;
            return false;
        }
        r = static_cast<int32_t>(m_.rest_joints.size());
        if (!m_.rest_joints.push_back(node) || !m_.rest_inverse.push_back(inverse))
            return fail();
    }
    joint = static_cast<uint32_t>(m_.nodes.size()) + static_cast<uint32_t>(r);
    return true;
}

// The weighted mean of a chain's n writes, oldest first, each in its node's space, or at rest by the nodes' rest
// matrices: false when their weights add up to 0 or the mean is not finite.
bool Compiler::mean(const uint32_t* chain, uint32_t n, const sl_mat34* rest, float position[3], float normal[3]) const {
    float p[3] = {}, q[3] = {};
    float total = 0.0f;
    for (uint32_t i = n; i-- > 0;) {
        const Term& t = m_.terms[chain[i]];
        float a[3], b[3];
        if (rest) {
            rest_point(rest[t.node], t.position, a);
            rest_vector(rest[t.node], t.normal, b);
        } else {
            std::memcpy(a, t.position, sizeof a);
            std::memcpy(b, t.normal, sizeof b);
        }
        for (int k = 0; k < 3; ++k) {
            p[k] += t.weight * a[k];
            q[k] += t.weight * b[k];
        }
        total += t.weight;
    }
    if (!(std::fabs(total) > 0.0f))
        return false;
    for (int k = 0; k < 3; ++k) {
        position[k] = p[k] / total;
        normal[k] = q[k] / total;
        if (!std::isfinite(position[k]) || !std::isfinite(normal[k]))
            return false;
    }
    return true;
}

// Folds a vertex's nodes into four: the lightest, the first of equals, gives its weight to the nearest of its ancestors
// left, or else to the heaviest left, the first of equals, until four are left. The sum of the weights stays.
void Compiler::fold(uint32_t* nodes, float* weights, uint32_t& count) const {
    while (count > 4) {
        uint32_t light = 0;
        for (uint32_t k = 1; k < count; ++k)
            if (std::fabs(weights[k]) < std::fabs(weights[light]))
                light = k;
        uint32_t into = count;
        int32_t parent = m_.nodes[nodes[light]].parent;
        for (size_t steps = 0; parent >= 0 && into == count && steps < m_.nodes.size(); ++steps) {
            for (uint32_t k = 0; k < count; ++k)
                if (k != light && nodes[k] == static_cast<uint32_t>(parent))
                    into = k;
            parent = m_.nodes[static_cast<uint32_t>(parent)].parent;
        }
        if (into == count) {
            into = light == 0 ? 1 : 0;
            for (uint32_t k = 0; k < count; ++k)
                if (k != light && std::fabs(weights[k]) > std::fabs(weights[into]))
                    into = k;
        }
        weights[into] += weights[light];
        for (uint32_t k = light; k + 1 < count; ++k) {
            nodes[k] = nodes[k + 1];
            weights[k] = weights[k + 1];
        }
        --count;
    }
}

// The vertex a value draws as, or cpu: one node's record in its space, or up to four nodes' at rest, blended.
const Class* Compiler::classify(uint32_t value, bool normal) {
    Class& c = classes_[normal ? 1 : 0][value];
    if (c.done)
        return &c;
    c.done = true;
    Vertex& v = c.vertex;
    v.value = value;
    if (value == 0) { // a slot never written: the cache's zeros, in eye space
        v.place = Place::view;
        v.joint_count = 1;
        v.weights[0] = 1.0f;
        needs_view_ = true;
        return &c;
    }
    const Value& val = m_.values[value];
    if (val.count > 64) { // more than any blend core draws, and more than four nodes in all likelihood
        c.cpu = true;
        return &c;
    }
    uint32_t chain[64];
    uint32_t n = 0;
    for (uint32_t i = val.last; i != none && n < 64; i = m_.terms[i].prev)
        chain[n++] = i;
    bool scrambled = false;
    bool eye_normal = false;
    for (uint32_t i = 0; i < n; ++i) {
        const Term& t = m_.terms[chain[i]];
        scrambled = scrambled || t.layout != Layout::correct;
        eye_normal = eye_normal || t.kind == Kind::colour;
    }
    if (scrambled) {
        if (!scrambled_[value]) {
            scrambled_[value] = 1;
            ++m_.counts.scrambled_vertices;
        }
        c.cpu = true;
        return &c;
    }
    if (eye_normal && normal) {
        c.cpu = true;
        return &c;
    }

    // The nodes, each with its weights summed: core blends one position by each node's joint.
    uint32_t nodes[64] = {};
    float weights[64] = {};
    uint32_t distinct = 0;
    for (uint32_t i = n; i-- > 0;) {
        const Term& t = m_.terms[chain[i]];
        uint32_t k = 0;
        while (k < distinct && nodes[k] != t.node)
            ++k;
        if (k == distinct)
            nodes[distinct++] = t.node;
        weights[k] += t.weight;
    }
    // More than the four nodes core blends: the lightest folds its weight into the nearest of its ancestors that stays,
    // or else into the heaviest that stays, until four are left, but under SL_NINJA_COMPILE_EXACT_BLEND the CPU sums
    // it.
    const bool folded = distinct > 4;
    if (folded) {
        if (m_.flags & SL_NINJA_COMPILE_EXACT_BLEND) {
            c.cpu = true;
            return &c;
        }
        fold(nodes, weights, distinct);
    }
    const Term& first = m_.terms[chain[n - 1]];
    if (distinct == 1) {
        // One node: its record in its space where every write to it agrees, or else the writes' weighted mean there,
        // which, weighted by their sum, is the console's sum in every pose.
        bool agree = true;
        for (uint32_t i = 0; agree && i + 1 < n; ++i) {
            const Term& t = m_.terms[chain[i]];
            for (int k = 0; k < 3; ++k)
                if (std::fabs(t.position[k] - first.position[k]) > tolerance_ ||
                    (normal && std::fabs(t.normal[k] - first.normal[k]) > normal_tolerance_))
                    agree = false;
        }
        v.place = Place::node;
        if (agree) {
            std::memcpy(v.position, first.position, sizeof v.position);
            std::memcpy(v.normal, first.normal, sizeof v.normal);
        } else if (!mean(chain, n, nullptr, v.position, v.normal)) {
            c.cpu = true;
            return &c;
        }
        if (eye_normal)
            v.normal[0] = v.normal[1] = v.normal[2] = 0.0f;
        v.joints[0] = first.node;
        v.weights[0] = weights[0];
        v.joint_count = 1;
        return &c;
    }

    // Several nodes, each drawn by its joint over its rest matrix: at the point the writes meet at rest, or else, but
    // under SL_NINJA_COMPILE_EXACT_BLEND, at their weighted mean there, which the CPU sums with the flag. Every joint
    // is the identity at rest, so a fold moves no vertex there.
    float q[3], qn[3];
    rest_point(m_.rest[first.node], first.position, q);
    rest_vector(m_.rest[first.node], first.normal, qn);
    bool meet = true;
    for (uint32_t i = 0; meet && i + 1 < n; ++i) {
        const Term& t = m_.terms[chain[i]];
        float p[3], pn[3];
        rest_point(m_.rest[t.node], t.position, p);
        rest_vector(m_.rest[t.node], t.normal, pn);
        for (int k = 0; k < 3; ++k)
            if (!(std::fabs(p[k] - q[k]) <= tolerance_) || (normal && !(std::fabs(pn[k] - qn[k]) <= normal_tolerance_)))
                meet = false;
    }
    if (!meet) {
        if ((m_.flags & SL_NINJA_COMPILE_EXACT_BLEND) || !mean(chain, n, m_.rest.data(), q, qn)) {
            c.cpu = true;
            return &c;
        }
        c.mean = true;
    }
    c.mean = c.mean || folded;
    for (uint32_t k = 0; k < distinct; ++k) {
        uint32_t joint = 0;
        if (!rest_joint(nodes[k], joint)) {
            c.cpu = true;
            return failed_ ? nullptr : &c;
        }
        v.joints[k] = joint;
        v.weights[k] = weights[k];
    }
    v.place = Place::rest;
    std::memcpy(v.position, q, sizeof v.position);
    if (!eye_normal)
        std::memcpy(v.normal, qn, sizeof v.normal);
    v.joint_count = distinct;
    return &c;
}

// Classifies every read, and marks a strip the CPU sums when any of its vertices needs it, or it needs more joints
// than a section holds.
bool Compiler::classify_strips() {
    HashMap<uint32_t, uint8_t> joints;
    for (Strip& s : m_.strips) {
        if (s.path == Path::ignored || s.run_count == 0)
            continue;
        if (s.path == Path::color_textured)
            s.bits |= strip_no_normal;
        const bool normal = needs_normal(s);
        bool cpu = false;
        joints.clear();
        // Every read is classified, so that the counts cover each.
        for (uint32_t r = 0; r < s.run_count; ++r) {
            const Run& run = m_.runs[s.first_run + r];
            for (uint32_t i = 0; i < run.count; ++i) {
                const Class* c = classify(m_.reads[run.first_read + i].value, normal);
                if (!c)
                    return false;
                cpu = cpu || c->cpu;
                for (uint32_t k = 0; !cpu && k < c->vertex.joint_count; ++k)
                    if (c->vertex.place != Place::view && !joints.try_emplace(c->vertex.joints[k], uint8_t{1}).value)
                        return false;
            }
        }
        // The view joint, which a never-written slot takes, is one more.
        if (cpu || joints.size() + 1 > section_joint_limit) {
            s.bits |= strip_cpu;
            needs_view_ = true;
        }
    }
    return true;
}

bool same_section(const Section& a, const Strip& s) {
    return a.node == s.node && a.path == s.path && a.wire == s.wire && a.blend == s.blend &&
           std::memcmp(a.material, s.material, sizeof a.material) == 0 && a.texture == s.texture &&
           a.wrap_s == s.wrap_s && a.wrap_t == s.wrap_t && a.bits == (s.bits & section_state_bits);
}

// Appends a strip's runs to section: its vertices welded, each run's triangles in GX's winding, those of two equal
// vertices left out. False when the section's joints would pass a section's, leaving section as it was.
bool Compiler::add_strip(Section& section, const Strip& strip, HashMap<uint32_t, uint32_t>& local,
                         HashMap<WeldKey, uint32_t>& weld) {
    const bool cpu = (strip.bits & strip_cpu) != 0;
    const bool normal = needs_normal(strip);
    if (!cpu) {
        // Joints this strip adds to the section's map, checked before anything is written.
        HashMap<uint32_t, uint8_t> added;
        for (uint32_t r = 0; r < strip.run_count; ++r) {
            const Run& run = m_.runs[strip.first_run + r];
            for (uint32_t i = 0; i < run.count; ++i) {
                const Vertex& v = classes_[normal ? 1 : 0][m_.reads[run.first_read + i].value].vertex;
                for (uint32_t k = 0; k < v.joint_count; ++k) {
                    const uint32_t joint = v.place == Place::view ? m_.view_joint : v.joints[k];
                    if (!local.contains(joint) && !added.try_emplace(joint, uint8_t{1}).value)
                        return fail();
                }
            }
        }
        if (local.size() + added.size() > section_joint_limit)
            return false;
    }

    Vector<uint32_t> welded, triangles;
    for (uint32_t r = 0; r < strip.run_count; ++r) {
        const Run& run = m_.runs[strip.first_run + r];
        welded.clear();
        for (uint32_t i = 0; i < run.count; ++i) {
            const Read& read = m_.reads[run.first_read + i];
            WeldKey key{read.value, 0, 0, 0};
            if (strip.path == Path::color_textured)
                key.colour_value = read.colour_value;
            if (path_has_uv(strip.path)) {
                key.s = static_cast<uint32_t>(float_bits(read.s));
                key.t = static_cast<uint32_t>(float_bits(read.t));
            }
            const auto found = weld.try_emplace(key, section.vertex_count);
            if (!found.value)
                return fail();
            if (found.inserted) {
                Vertex v;
                if (cpu) {
                    v.value = read.value;
                    v.place = Place::cpu;
                    v.joints[0] = m_.view_joint;
                    v.weights[0] = 1.0f;
                    v.joint_count = 1;
                } else {
                    const Class& from = classes_[normal ? 1 : 0][read.value];
                    v = from.vertex;
                    m_.counts.mean_vertices += from.mean ? 1u : 0u;
                    if (v.place == Place::view)
                        v.joints[0] = m_.view_joint;
                    if (!normal)
                        v.normal[0] = v.normal[1] = v.normal[2] = 0.0f;
                }
                for (uint32_t k = 0; k < v.joint_count; ++k) {
                    const auto slot = local.try_emplace(v.joints[k], static_cast<uint32_t>(local.size()));
                    if (!slot.value)
                        return fail();
                    if (slot.inserted && !m_.joint_maps.push_back(v.joints[k]))
                        return fail();
                    v.local_joints[k] = static_cast<uint8_t>(*slot.value);
                }
                if (strip.path == Path::color_textured) {
                    v.colour[0] = static_cast<uint8_t>(read.colour >> 16);
                    v.colour[1] = static_cast<uint8_t>(read.colour >> 8);
                    v.colour[2] = static_cast<uint8_t>(read.colour);
                    v.colour[3] = static_cast<uint8_t>(read.colour >> 24);
                }
                v.uv[0] = read.s;
                v.uv[1] = read.t;
                if (!m_.vertices.push_back(v))
                    return fail();
                ++section.vertex_count;
            }
            if (!welded.push_back(*found.value))
                return fail();
        }
        const uint32_t indices = sl_gx_triangulate_count(SL_GX_TRIANGLE_STRIP, run.count);
        if (!triangles.resize(indices))
            return fail();
        sl_gx_triangulate(SL_GX_TRIANGLE_STRIP, run.count, 0, triangles.data(), indices);
        for (uint32_t i = 0; i + 2 < indices; i += 3) {
            const uint32_t a = welded[triangles[i]], b = welded[triangles[i + 1]], c = welded[triangles[i + 2]];
            if (a == b || b == c || a == c)
                continue;
            if (!m_.indices.push_back(a) || !m_.indices.push_back(b) || !m_.indices.push_back(c))
                return fail();
            section.index_count += 3;
        }
    }
    section.joint_count = static_cast<uint32_t>(local.size());
    ++section.strip_count;
    return true;
}

bool Compiler::make_sections() {
    HashMap<uint32_t, uint32_t> local;
    HashMap<WeldKey, uint32_t> weld;
    Section* open = nullptr;
    for (uint32_t i = 0; i < m_.strips.size(); ++i) {
        Strip& s = m_.strips[i];
        if (s.path == Path::ignored || s.run_count == 0)
            continue;
        if (!open || !same_section(*open, s) || open->first_strip + open->strip_count != i ||
            !add_strip(*open, s, local, weld)) {
            if (failed_)
                return false;
            Section next;
            next.node = s.node;
            next.path = s.path;
            next.wire = s.wire;
            next.blend = s.blend;
            std::memcpy(next.material, s.material, sizeof next.material);
            next.texture = s.texture;
            next.wrap_s = s.wrap_s;
            next.wrap_t = s.wrap_t;
            next.bits = s.bits & section_state_bits;
            next.first_strip = i;
            next.first_vertex = static_cast<uint32_t>(m_.vertices.size());
            next.first_index = static_cast<uint32_t>(m_.indices.size());
            next.first_joint = static_cast<uint32_t>(m_.joint_maps.size());
            if (!m_.sections.push_back(next))
                return false;
            open = &m_.sections.back();
            local.clear();
            weld.clear();
            if (!add_strip(*open, s, local, weld))
                return false; // a strip fits an empty section: only memory fails here
        }
        s.section = static_cast<int32_t>(m_.sections.size() - 1);
    }
    for (const Section& s : m_.sections) {
        m_.counts.vertices += s.vertex_count;
        m_.counts.triangles += s.index_count / 3;
        if (s.bits & strip_cpu)
            m_.counts.cpu_vertices += s.vertex_count;
    }
    m_.counts.sections = static_cast<uint32_t>(m_.sections.size());
    return true;
}

} // namespace

void sort_textures(Vector<uint32_t>& indices) {
    std::sort(indices.begin(), indices.end());
    const size_t kept = static_cast<size_t>(std::unique(indices.begin(), indices.end()) - indices.begin());
    (void)indices.resize(kept); // shrinking allocates nothing
}

// The core mesh of the GPU sections' vertices, and the model: a CPU section draws a degenerate triangle until an
// instance gives its frame mesh. First the list indices the strips bind (sl_ninja_model_textures).
bool make_chunk_mesh(sl_ninja_model& m) {
    m.textures.clear();
    for (const Strip& s : m.strips)
        if (s.texture >= 0 && !m.textures.push_back(static_cast<uint32_t>(s.texture)))
            return false;
    sort_textures(m.textures);
    if (m.sections.empty())
        return true;
    bool weighted = false;
    uint32_t gpu_vertices = 0, gpu_indices = 0;
    bool any_cpu = false;
    for (const Section& s : m.sections) {
        if (s.bits & strip_cpu) {
            any_cpu = true;
            continue;
        }
        gpu_vertices += s.vertex_count;
        gpu_indices += s.index_count;
        for (uint32_t i = 0; i < s.vertex_count; ++i) {
            const Vertex& v = m.vertices[s.first_vertex + i];
            weighted = weighted || v.joint_count != 1 || v.weights[0] != 1.0f;
        }
    }
    const uint32_t stride = weighted ? sizeof(MeshVertex) : short_vertex;
    const uint32_t placeholder = gpu_vertices == 0 ? 3u : 0u;
    Vector<uint8_t> bytes;
    Vector<uint32_t> indices;
    if (!bytes.resize(static_cast<size_t>(gpu_vertices + placeholder) * stride, uint8_t{0}) ||
        !indices.reserve(gpu_indices + (any_cpu ? 3u : 0u)))
        return false;
    uint32_t base = 0;
    for (Section& s : m.sections) {
        if (s.bits & strip_cpu)
            continue;
        s.mesh_first = static_cast<uint32_t>(indices.size());
        for (uint32_t i = 0; i < s.vertex_count; ++i) {
            const Vertex& v = m.vertices[s.first_vertex + i];
            MeshVertex mv{};
            std::memcpy(mv.position, v.position, sizeof mv.position);
            std::memcpy(mv.normal, v.normal, sizeof mv.normal);
            std::memcpy(mv.colour, v.colour, sizeof mv.colour);
            std::memcpy(mv.uv, v.uv, sizeof mv.uv);
            for (uint32_t k = 0; k < v.joint_count; ++k) {
                mv.joints[k] = v.local_joints[k];
                mv.weights[k] = v.weights[k];
            }
            std::memcpy(bytes.data() + static_cast<size_t>(base + i) * stride, &mv, stride);
        }
        for (uint32_t i = 0; i < s.index_count; ++i)
            if (!indices.push_back(base + m.indices[s.first_index + i]))
                return false;
        base += s.vertex_count;
    }
    if (any_cpu) {
        const auto degenerate = static_cast<uint32_t>(indices.size());
        for (int i = 0; i < 3; ++i)
            if (!indices.push_back(0u))
                return false;
        for (Section& s : m.sections)
            if (s.bits & strip_cpu)
                s.mesh_first = degenerate;
    }
    m.vertex_size = stride;

    const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(MeshVertex, position)},
        {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(MeshVertex, normal)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(MeshVertex, colour)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(MeshVertex, uv)},
        {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, offsetof(MeshVertex, joints)},
        {SL_VERTEX_WEIGHTS, SL_VERTEX_FLOAT4, offsetof(MeshVertex, weights)},
    };
    sl_mesh_desc mesh{};
    mesh.vertex_count = gpu_vertices + placeholder;
    mesh.vertex_stride = stride;
    mesh.attributes = attributes;
    mesh.attribute_count = weighted ? 6u : 5u;
    mesh.index_count = static_cast<uint32_t>(indices.size());
    mesh.primitive = SL_PRIMITIVE_TRIANGLES;
    mesh.vertices = bytes.data();
    mesh.debug_name = "ninja chunk model";
    Vector<uint16_t> narrow;
    if (mesh.vertex_count <= 65536) {
        if (!narrow.resize(indices.size()))
            return false;
        for (size_t i = 0; i < indices.size(); ++i)
            narrow[i] = static_cast<uint16_t>(indices[i]);
        mesh.index_format = SL_INDEX_U16;
        mesh.indices = narrow.data();
    } else {
        mesh.index_format = SL_INDEX_U32;
        mesh.indices = indices.data();
    }
    m.mesh = sl_mesh_create(&mesh);
    if (m.mesh.id == 0) // the render module is stopped
        return true;

    Vector<sl_model_section> sections;
    if (!sections.resize(m.sections.size()))
        return false;
    for (size_t i = 0; i < m.sections.size(); ++i) {
        const Section& from = m.sections[i];
        sl_model_section& s = sections[i];
        const bool cpu = (from.bits & strip_cpu) != 0;
        s.range = sl_range{from.mesh_first, cpu ? 3u : from.index_count};
        s.joints = m.joint_maps.data() + from.first_joint;
        s.joint_count = from.joint_count;
        s.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        s.cls = SL_DRAW_CLASS_UNKNOWN;
    }
    sl_model_desc model{};
    model.meshes = &m.mesh;
    model.mesh_count = 1;
    model.sections = sections.data();
    model.section_count = static_cast<uint32_t>(sections.size());
    model.joint_count = m.joint_count;
    model.debug_name = "ninja chunk model";
    m.model = sl_model_create(&model);
    return true;
}

uint32_t cvt_fp2unsigned(float value) {
    const double d = static_cast<double>(value);
    if (d < 0.0)
        return 0;
    if (std::isnan(d) || d >= 4294967296.0)
        return 0xFFFFFFFFu;
    if (d < 2147483648.0)
        return static_cast<uint32_t>(static_cast<int32_t>(d));
    return static_cast<uint32_t>(static_cast<int32_t>(d - 2147483648.0)) + 0x80000000u;
}

void layout_matrix(const sl_mat34& c, Layout layout, sl_mat34& out) {
    sl_mat34 r = c;
    for (int row = 0; row < 3; ++row)
        for (int col = 0; col < 4; ++col) {
            if (layout == Layout::p) { // the plain matrix's words, read as the paired layout's columns
                const int k = 3 * col + row;
                r.m[row][col] = c.m[k / 4][k % 4];
            } else if (layout == Layout::q) { // the paired layout's words, read as plain rows
                const int k = 4 * row + col;
                r.m[row][col] = c.m[k % 3][k / 3];
            }
        }
    out = r;
}

bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3],
              float normal[3]) {
    Vector<uint32_t> chain;
    return evaluate(model, value, matrices, position, normal, chain);
}

bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3], float normal[3],
              Vector<uint32_t>& chain) {
    for (int c = 0; c < 3; ++c)
        position[c] = normal[c] = 0.0f;
    if (value >= model.values.size())
        return false;
    if (value == 0)
        return true;
    const Value& v = model.values[value];
    chain.clear();
    if (!chain.reserve(v.count))
        return false;
    for (uint32_t i = v.last; i != none; i = model.terms[i].prev)
        if (!chain.push_back(i))
            return false;
    for (size_t i = chain.size(); i-- > 0;) {
        const Term& t = model.terms[chain[i]];
        sl_mat34 a;
        layout_matrix(matrices[t.node], t.layout, a);
        float p[3], n[3];
        switch (t.kind) {
        case Kind::pos_normal:
            paired_point(a, t.position, p);
            paired_vector(a, t.normal, n);
            for (int c = 0; c < 3; ++c) {
                position[c] = flush(p[c]);
                normal[c] = flush(n[c]);
            }
            break;
        case Kind::weighted:
            paired_point(a, t.position, p);
            paired_vector(a, t.normal, n);
            for (int c = 0; c < 3; ++c) {
                position[c] = flush(t.add ? std::fmaf(p[c], t.weight, position[c]) : p[c] * t.weight);
                normal[c] = flush(t.add ? std::fmaf(n[c], t.weight, normal[c]) : n[c] * t.weight);
            }
            break;
        case Kind::pos_normal_colour:
            plain_point(a, t.position, position);
            plain_vector(a, t.normal, normal);
            break;
        case Kind::colour:
            plain_point(a, t.position, position);
            normal[0] = 0.0f;
            normal[1] = 1.0f;
            normal[2] = 0.0f;
            break;
        }
    }
    return true;
}

} // namespace sonar::ninja

sl_ninja_model::~sl_ninja_model() {
    sonar::ninja::destroy_ginja(ginja);
    sl_model_release(model);
    sl_mesh_release(mesh);
}

using sonar::ninja::Compiler;

sl_result sl_ninja_compile_chunk(const sl_ninja_source* source, uint32_t address, uint32_t flags,
                                 sl_ninja_model** out) {
    if (!out)
        return SL_ERROR_INVALID_ARGUMENT;
    *out = nullptr;
    sl_ninja_source scratch;
    if (!source || !(source = SL_SIZED_READ(sl_ninja_source, source, &scratch)) || address == 0 ||
        (flags & ~sonar::ninja::compile_flags) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    auto* model = sonar::mem_new<sl_ninja_model>();
    if (!model)
        return SL_ERROR_OUT_OF_MEMORY;
    model->flags = flags;
    model->counts.struct_size = sizeof model->counts;
    const sl_result r = Compiler(*source, *model).run(address);
    if (r != SL_OK) {
        sonar::mem_delete(model);
        return r;
    }
    *out = model;
    return SL_OK;
}

void sl_ninja_model_release(sl_ninja_model* model) {
    if (model)
        sonar::mem_delete(model);
}

uint64_t sl_ninja_model_key(const sl_ninja_model* model) { return model ? model->key : 0; }

uint32_t sl_ninja_model_textures(const sl_ninja_model* model, const uint32_t** out) {
    if (out)
        *out = nullptr;
    if (!model)
        return 0;
    if (out && !model->textures.empty())
        *out = model->textures.data();
    return static_cast<uint32_t>(model->textures.size());
}

uint32_t sl_ninja_model_nodes(const sl_ninja_model* model, const sl_ninja_model_node** out) {
    if (out)
        *out = nullptr;
    if (!model)
        return 0;
    if (out && !model->nodes.empty())
        *out = model->nodes.data();
    return static_cast<uint32_t>(model->nodes.size());
}

sl_result sl_ninja_model_get_counts(const sl_ninja_model* model, sl_ninja_model_counts* out) {
    if (!model || !out || !SL_SIZED_CHECK(sl_ninja_model_counts, out))
        return SL_ERROR_INVALID_ARGUMENT;
    SL_SIZED_WRITE(sl_ninja_model_counts, out, model->counts);
    return SL_OK;
}

uint32_t sl_ninja_pose(const sl_ninja_model* model, const sl_ninja_node* nodes, const sl_mat34* root, sl_mat34* out,
                       uint32_t capacity) {
    if (!model)
        return 0;
    const auto count = static_cast<uint32_t>(model->nodes.size());
    if (!out)
        return count;
    const sl_mat34 base = root ? *root : sonar::ninja::identity;
    sl_mat34 saved = sonar::ninja::identity;
    const uint32_t keep = SL_NINJA_EVAL_ZXY_ANG | SL_NINJA_EVAL_QUATERNION;
    for (uint32_t i = 0; i < count && i < capacity; ++i) {
        const int32_t parent = model->nodes[i].parent;
        const sl_mat34* from = parent >= 0 ? &out[parent] : &base;
        if (model->flags & SL_NINJA_COMPILE_MODEL) {
            out[i] = *from;
            continue;
        }
        sl_ninja_node node = nodes ? nodes[i] : model->nodes[i].node;
        if (model->flags & SL_NINJA_COMPILE_MOTION) {
            node.flags &= keep;
            sl_ninja_node_transform(&node, from, nullptr, &out[i]);
        } else {
            sl_ninja_node_transform(&node, from, &saved, &out[i]);
        }
    }
    return count;
}
