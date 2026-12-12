// SPDX-License-Identifier: GPL-3.0-or-later
// The chunk compile: an object tree's walk (transform_chunk_object_tree, the motion walks), each node's chunk model
// as draw_chunk_vertices_cached runs it, its vertex list as dispatch_chunk_vertex_list writes the vertex cache, and its
// polygon list as dispatch_chunk_polygon_list draws strips of the cache's entries, read as data in the console's
// order. Then each entry a strip reads becomes a vertex of a core mesh that sums its writes as the console does, each
// in its writer's space, or is left to the CPU.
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

// What classify gives a read's value: its parts, in the compiler's list, or the CPU.
struct Class {
    bool done = false;
    bool cpu = false;
    uint32_t first = 0, count = 0;
};

// The rigid mesh's vertex: one joint's, of weight 1.
struct RigidVertex {
    float position[3];
    float normal[3];
    uint8_t colour[4];
    float uv[2];
    uint8_t joints[4];
};
static_assert(sizeof(RigidVertex) == 40);

// The terms mesh's vertex, whose terms give its position and normal.
struct TermsVertex {
    float position[3];
    float normal[3];
    uint8_t colour[4];
    float uv[2];
};
static_assert(sizeof(TermsVertex) == 36);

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
    void run_polygon_list(uint32_t node, uint32_t owner, uint32_t base, uint32_t address, uint32_t depth);
    uint32_t strip(uint32_t node, uint32_t at, uint16_t header, bool after_texture, Place place);
    Slot* slot(uint32_t index);

    bool build();
    bool classify_strips();
    const Class* classify(uint32_t value, bool needs_normal);
    bool add_writes(uint32_t at, bool normal);
    bool add_part(const Part& part, bool normal);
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
    uint32_t texture_node_ = none; // the owner of the list that holds the last texture chunk
    uint32_t mirror_ = 0;          // strip_mirror_*: its flip bits under its clamps
    // Where the chunks that set the diffuse colour, the blend and the texture were read, and the first two's types.
    Place material_at_, blend_at_, texture_at_;
    uint8_t material_type_ = 0, blend_type_ = 0;
    bool lit_ = false;
    bool material_vtx_ = false;
    uint32_t cp_[cp_slots] = {};
    uint32_t cp_owner_[cp_slots] = {};        // the node whose list each cached part is in
    uint32_t cp_base_[cp_slots] = {};         // the start of that node's polygon list
    HashMap<uint32_t, uint32_t> model_owner_; // a model's address to the first node that draws it
    bool cp_set_[cp_slots] = {};
    // With SL_NINJA_COMPILE_ALL_NODES, per value: the hidden node whose write is in its chain, none, or several.
    Vector<uint32_t> hidden_writer_;

    // The build's.
    Vector<uint8_t> scrambled_; // per value: counted
    Vector<Class> classes_[2];  // per value, without and with a normal needed
    Vector<Part> class_parts_;  // the classes' parts, each class's together
    Vector<uint32_t> chain_;    // the value classify takes: its terms, last first
    uint32_t view_ = 0;         // the view joint: the one after the nodes'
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
    m_.end.texture_node = texture_node_;
    m_.end.material_at = material_at_;
    m_.end.blend_at = blend_at_;
    m_.end.texture_at = texture_at_;
    m_.end.material_type = material_type_;
    m_.end.blend_type = blend_type_;
    m_.end.bits = (blend_set_ ? strip_blend_set : 0u) | (material_set_ ? strip_material_set : 0u) |
                  (material_chunk_ ? strip_material_chunk : 0u) | mirror_;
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
    // A write to a model reaches every node that draws it: its lists are kept under the first.
    const auto owner = model_owner_.try_emplace(address, node);
    if (!owner.value) {
        failed_ = true;
        return;
    }
    if (polygons && !failed_)
        run_polygon_list(node, *owner.value, polygons, polygons, 0);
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

// dispatch_chunk_polygon_list: 16-bit chunks until 0x00FF. node draws the list; owner is the first node that draws
// the model whose polygon list the chunks are in, which a write to that list is kept under, and base that list's start.
void Compiler::run_polygon_list(uint32_t node, uint32_t owner, uint32_t base, uint32_t address, uint32_t depth) {
    bool after_texture = false; // the chunk before was a type 8 texture chunk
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
        const Place place{owner, at - base};
        address += 2;
        const uint32_t type = header & 0xFFu;
        const uint32_t index = (header >> 8) & 0xFFu;
        mix(header);
        const bool follows = after_texture;
        after_texture = type == 8;
        if (type < 8) {
            if (type == 1) { // set_chunk_blend
                blend_ = static_cast<uint16_t>(header & 0x3F00u);
                blend_set_ = true;
                blend_dirty_ = true;
                blend_at_ = place;
                blend_type_ = 1;
            } else if (type == 4) { // the rest of the list is kept for a draw chunk, and not drawn now
                if (index >= cp_entries)
                    ++m_.counts.cp_overflows;
                cp_[index] = address;
                cp_owner_[index] = owner;
                cp_base_[index] = base;
                cp_set_[index] = true;
                return;
            } else if (type == 5) {
                if (!cp_set_[index])
                    ++m_.counts.uncached_draws;
                else if (depth >= dp_depth_limit)
                    ++m_.counts.unreadable;
                else
                    run_polygon_list(node, cp_owner_[index], cp_base_[index], cp_[index], depth + 1);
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
            texture_node_ = type == 8 ? owner : none; // the write passes over the other types
            texture_at_ = place;
            mirror_ = ((header & 0xA000u) == 0xA000u ? strip_mirror_s : 0u) |
                      ((header & 0x5000u) == 0x5000u ? strip_mirror_t : 0u);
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
            blend_at_ = place;
            blend_type_ = static_cast<uint8_t>(type);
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
                material_at_ = place;
                material_type_ = static_cast<uint8_t>(type);
            }
            if (size < 0) {
                ++m_.counts.unreadable;
                return;
            }
            address += 2u * static_cast<uint32_t>(size);
            continue;
        }
        address = strip(node, at, header, follows, place);
        if (address == 0)
            return;
    }
    ++m_.counts.unreadable;
}

// One strip chunk at at: its header, size and info, then its strips; returns the next chunk's address, 0 to end
// the list.
uint32_t Compiler::strip(uint32_t node, uint32_t at, uint16_t header, bool after_texture, Place place) {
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
    s.texture_node = texture_node_;
    s.header = place;
    s.material_at = material_at_;
    s.blend_at = blend_at_;
    s.texture_at = texture_at_;
    s.material_type = material_type_;
    s.blend_type = blend_type_;
    s.bits = (blend_set_ ? strip_blend_set : 0u) | (material_set_ ? strip_material_set : 0u) |
             (material_chunk_ ? strip_material_chunk : 0u) | (has_vc_ ? strip_has_vc : 0u) | (lit_ ? strip_lit : 0u) |
             (material_vtx_ ? strip_material_vtx : 0u) | (first_strip_ ? strip_first : 0u) |
             (blend_dirty_ ? strip_blend_dirty : 0u) | mirror_;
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
    const float scale = uv_scale(header);
    const uint32_t offset = s.path == Path::env_uv ? 2u : 0u;
    // scroll_chunk_plist_uvs steps an index, s and t per vertex of the chunk after a texture chunk: these alone.
    if (after_texture && (type == 0x41 || type == 0x42) && skip == 0)
        s.bits |= strip_uv_moves;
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
    view_ = count;
    if (!scrambled_.resize(m_.values.size(), 0) || !classes_[0].resize(m_.values.size()) ||
        !classes_[1].resize(m_.values.size()))
        return false;
    if (!classify_strips())
        return false;
    m_.joint_count = count;
    if (needs_view_)
        m_.view_joint = m_.joint_count++;
    if (!make_sections() || !make_chunk_mesh(m_))
        return false;
    m_.reads.reset();
    m_.runs.reset();
    for (auto& c : classes_)
        c.reset();
    class_parts_.reset();
    chain_.reset();
    return true;
}

bool needs_normal(const Strip& s) { return needs_normal(s.path, s.bits); }

// A colour write's normal is not its node's: (0, 1, 0) in eye space.
const float* node_normal(const Term& t) {
    static const float zero[3] = {};
    return t.kind == Kind::colour ? zero : t.normal;
}

// Adds a part to the class being made, its normal left out where no normal is needed, and none of weight 0.
bool Compiler::add_part(const Part& part, bool normal) {
    if (part.weight == 0.0f)
        return true;
    if (!class_parts_.push_back(part))
        return fail();
    if (!normal) {
        float* n = class_parts_.back().normal;
        n[0] = n[1] = n[2] = 0.0f;
    }
    needs_view_ = needs_view_ || part.joint == view_;
    return true;
}

// Adds the parts of the writes of chain_[at]'s node, at and after it: one part of their weights' sum where they are
// all at one point and normal, or, where their weights share a sign, at their weighted mean in its space, which,
// weighted by their sum, is the node's transform of each point times its weight, summed; else a part each.
bool Compiler::add_writes(uint32_t at, bool normal) {
    const Term& first = m_.terms[chain_[at]];
    bool same = true, one_sign = true;
    float sum = 0.0f;
    double p[3] = {}, q[3] = {};
    for (uint32_t k = at + 1; k-- > 0;) {
        const Term& t = m_.terms[chain_[k]];
        if (t.node != first.node)
            continue;
        sum += t.weight;
        same = same && std::memcmp(t.position, first.position, sizeof t.position) == 0 &&
               (!normal || std::memcmp(node_normal(t), node_normal(first), sizeof t.normal) == 0);
        one_sign = one_sign && t.weight != 0.0f && (t.weight > 0.0f) == (first.weight > 0.0f);
        for (int c = 0; c < 3; ++c) {
            p[c] += static_cast<double>(t.weight) * t.position[c];
            q[c] += static_cast<double>(t.weight) * node_normal(t)[c];
        }
    }
    Part part;
    part.joint = first.node;
    part.weight = sum;
    if (same) {
        std::memcpy(part.position, first.position, sizeof part.position);
        std::memcpy(part.normal, node_normal(first), sizeof part.normal);
        return add_part(part, normal);
    }
    if (one_sign) {
        bool finite = true;
        for (int c = 0; c < 3; ++c) {
            part.position[c] = static_cast<float>(p[c] / sum);
            part.normal[c] = static_cast<float>(q[c] / sum);
            finite = finite && std::isfinite(part.position[c]) && std::isfinite(part.normal[c]);
        }
        if (finite)
            return add_part(part, normal);
    }
    for (uint32_t k = at + 1; k-- > 0;) {
        const Term& t = m_.terms[chain_[k]];
        if (t.node != first.node)
            continue;
        part.weight = t.weight;
        std::memcpy(part.position, t.position, sizeof part.position);
        std::memcpy(part.normal, node_normal(t), sizeof part.normal);
        if (!add_part(part, normal))
            return false;
    }
    return true;
}

// The parts a value draws as, or the CPU. The console sums a slot's writes in eye space: each its node's matrix's
// transform of its point times its weight, a write that sets the slot of weight 1. Core sums the parts in world space,
// each its joint's transform, the view's inverse times the node's matrix, and the view then takes the sum to the eye,
// which adds the view's translation once where the console's writes add it times their weights' sum: what that leaves
// of 1 is a part of the view joint, at the eye. Each node's writes are one part where that is exact. A colour write's
// normal, (0, 1, 0) in eye space, is the view joint's too. Only writes that read their matrix scrambled are the CPU's.
const Class* Compiler::classify(uint32_t value, bool normal) {
    Class& c = classes_[normal ? 1 : 0][value];
    if (c.done)
        return &c;
    c.done = true;
    c.first = static_cast<uint32_t>(class_parts_.size());
    Part view;
    view.joint = view_;
    if (value == 0) { // a slot never written: the cache's zeros, in eye space
        if (!add_part(view, normal))
            return nullptr;
        c.count = 1;
        return &c;
    }
    const Value& val = m_.values[value];
    chain_.clear();
    for (uint32_t i = val.last; i != none; i = m_.terms[i].prev)
        if (!chain_.push_back(i)) {
            fail();
            return nullptr;
        }
    for (uint32_t t : chain_)
        if (m_.terms[t].layout != Layout::correct) {
            if (!scrambled_[value]) {
                scrambled_[value] = 1;
                ++m_.counts.scrambled_vertices;
            }
            c.cpu = true;
            return &c;
        }

    // Each node's writes, in the order the nodes first wrote, oldest first.
    const auto n = static_cast<uint32_t>(chain_.size());
    float total = 0.0f;
    for (uint32_t i = n; i-- > 0;) {
        const Term& t = m_.terms[chain_[i]];
        total += t.weight;
        bool seen = false;
        for (uint32_t k = i + 1; k < n && !seen; ++k)
            seen = m_.terms[chain_[k]].node == t.node;
        if (!seen && !add_writes(i, normal))
            return nullptr;
    }
    if (normal && m_.terms[chain_[n - 1]].kind == Kind::colour) {
        Part up = view;
        up.normal[1] = 1.0f;
        view.weight = -total; // with up's 1, what the weights leave of 1
        if (!add_part(up, normal) || !add_part(view, normal))
            return nullptr;
    } else {
        view.weight = 1.0f - total;
        if (!add_part(view, normal))
            return nullptr;
    }
    c.count = static_cast<uint32_t>(class_parts_.size()) - c.first;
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
                for (uint32_t k = 0; !cpu && k < c->count; ++k)
                    if (!joints.try_emplace(class_parts_[c->first + k].joint, uint8_t{1}).value)
                        return false;
            }
        }
        if (cpu || joints.size() > section_joint_limit) {
            s.bits |= strip_cpu;
            needs_view_ = true; // which draws the CPU's sums, in eye space
        }
    }
    return true;
}

bool same_section(const Section& a, const Strip& s) {
    return a.node == s.node && a.path == s.path && a.wire == s.wire && a.blend == s.blend &&
           std::memcmp(a.material, s.material, sizeof a.material) == 0 && a.texture == s.texture &&
           a.wrap_s == s.wrap_s && a.wrap_t == s.wrap_t && a.bits == (s.bits & section_state_bits) &&
           a.texture_node == s.texture_node;
}

// Strips a write of the lists reaches alike: their colour, blend and texture read from the same chunks.
bool same_places(const Strip& a, const Strip& b) {
    return a.material_at == b.material_at && a.blend_at == b.blend_at && a.texture_at == b.texture_at;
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
                const Class& c = classes_[normal ? 1 : 0][m_.reads[run.first_read + i].value];
                for (uint32_t k = 0; k < c.count; ++k) {
                    const uint32_t joint = class_parts_[c.first + k].joint;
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
                v.value = read.value;
                const auto map = [&](uint32_t joint) {
                    const auto slot = local.try_emplace(joint, static_cast<uint32_t>(local.size()));
                    return slot.value && (!slot.inserted || m_.joint_maps.push_back(joint));
                };
                v.first_part = static_cast<uint32_t>(m_.parts.size()); // a CPU vertex's none start there too
                if (cpu) {                                             // drawn by the view joint
                    if (!map(m_.view_joint))
                        return fail();
                } else {
                    const Class& from = classes_[normal ? 1 : 0][read.value];
                    v.part_count = from.count;
                    for (uint32_t k = 0; k < from.count; ++k) {
                        const Part& part = class_parts_[from.first + k];
                        if (!map(part.joint) || !m_.parts.push_back(part))
                            return fail();
                    }
                    m_.counts.term_vertices += rigid(m_.parts.data(), v) ? 0u : 1u;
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
        if (!open || !same_section(*open, s) || !same_places(m_.strips[open->first_strip], s) ||
            open->first_strip + open->strip_count != i || !add_strip(*open, s, local, weld)) {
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
            next.texture_node = s.texture_node;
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

bool drawn_by_terms(const sl_ninja_model& m, const Section& s) {
    if (s.bits & strip_cpu)
        return false;
    for (uint32_t i = 0; i < s.vertex_count; ++i)
        if (!rigid(m.parts.data(), m.vertices[s.first_vertex + i]))
            return true;
    return false;
}

namespace {

// A mesh's indices as the desc takes them: 16 bits where its vertices allow.
void set_indices(sl_mesh_desc& desc, const Vector<uint32_t>& indices, Vector<uint16_t>& narrow) {
    desc.index_count = static_cast<uint32_t>(indices.size());
    if (desc.vertex_count <= 65536) {
        for (size_t i = 0; i < indices.size(); ++i)
            narrow[i] = static_cast<uint16_t>(indices[i]);
        desc.index_format = SL_INDEX_U16;
        desc.indices = narrow.data();
    } else {
        desc.index_format = SL_INDEX_U32;
        desc.indices = indices.data();
    }
}

} // namespace

// The core meshes of the GPU sections' vertices, and the model: the rigid sections' mesh, each vertex its one part's
// joint's, and the other GPU sections' mesh, each vertex the sum of its parts as terms. A CPU section draws a
// degenerate triangle of the first mesh until an instance gives its frame mesh. First the list indices the strips
// bind (sl_ninja_model_textures).
bool make_chunk_mesh(sl_ninja_model& m) {
    m.textures.clear();
    for (const Strip& s : m.strips)
        if (s.texture >= 0 && !m.textures.push_back(static_cast<uint32_t>(s.texture)))
            return false;
    sort_textures(m.textures);
    if (m.sections.empty())
        return true;
    return make_chunk_core(m, nullptr, m.meshes, m.mesh_count, m.model, m.sections.data());
}

bool make_chunk_core(const sl_ninja_model& m, const MeshMorph* morph, sl_mesh* meshes, uint32_t& made_count,
                     sl_model& core, Section* placed) {
    made_count = 0;
    core = sl_model{};
    if (m.sections.empty())
        return true;
    // [0] the rigid sections', [1] the terms'.
    uint32_t vertex_counts[2] = {}, index_counts[2] = {}, term_count = 0;
    bool any_cpu = false;
    for (const Section& s : m.sections) {
        if (s.bits & strip_cpu) {
            any_cpu = true;
            continue;
        }
        const int k = drawn_by_terms(m, s) ? 1 : 0;
        vertex_counts[k] += s.vertex_count;
        index_counts[k] += s.index_count;
        for (uint32_t i = 0; k && i < s.vertex_count; ++i)
            term_count += m.vertices[s.first_vertex + i].part_count;
    }
    // Each kind's mesh: the rigid one first. With no GPU vertex, a rigid one of three at the origin.
    uint32_t mesh_of[2] = {none, none};
    uint32_t mesh_count = 0;
    for (int k = 0; k < 2; ++k)
        if (vertex_counts[k] != 0)
            mesh_of[k] = mesh_count++;
    if (mesh_count == 0) {
        mesh_of[0] = mesh_count++;
        vertex_counts[0] = 3;
    }
    const int first_kind = mesh_of[0] == 0 ? 0 : 1;

    Vector<RigidVertex> rigid_vertices;
    Vector<TermsVertex> terms_vertices;
    Vector<uint32_t> starts, local, section_mesh, section_first;
    Vector<sl_mesh_term> terms;
    Vector<uint32_t> indices[2];
    if (!rigid_vertices.reserve(vertex_counts[0]) || !terms_vertices.reserve(vertex_counts[1]) ||
        !starts.reserve(vertex_counts[1] + 1u) || !terms.reserve(term_count) ||
        !indices[0].reserve(index_counts[0] + 3u) || !indices[1].reserve(index_counts[1] + 3u) ||
        !local.resize(m.joint_count, none) || !section_mesh.resize(m.sections.size(), 0u) ||
        !section_first.resize(m.sections.size(), 0u))
        return false;
    // A morph's targets of each mesh: its rigid vertices' deltas, each its part's, and its terms', each its part's.
    const uint32_t targets = morph ? morph->targets : 0u;
    const size_t part_total = m.parts.size();
    const uint32_t elements[2] = {vertex_counts[0], term_count};
    Vector<float> deltas[2][2]; // [kind][positions, normals]
    for (int k = 0; k < 2 && targets; ++k)
        if (!deltas[k][0].resize(size_t{targets} * elements[k] * 3, 0.0f) ||
            (morph->normals && !deltas[k][1].resize(size_t{targets} * elements[k] * 3, 0.0f)))
            return false;
    const auto gather = [&](int k, uint32_t element, uint32_t part) {
        for (uint32_t t = 0; t < targets; ++t) {
            const size_t from = (t * part_total + part) * 3, to = (size_t{t} * elements[k] + element) * 3;
            std::memcpy(deltas[k][0].data() + to, morph->positions + from, sizeof(float) * 3);
            if (morph->normals)
                std::memcpy(deltas[k][1].data() + to, morph->normals + from, sizeof(float) * 3);
        }
    };
    for (size_t at = 0; at < m.sections.size(); ++at) {
        const Section& s = m.sections[at];
        if (s.bits & strip_cpu)
            continue;
        const int k = drawn_by_terms(m, s) ? 1 : 0;
        section_mesh[at] = mesh_of[k];
        section_first[at] = static_cast<uint32_t>(indices[k].size());
        const auto base = static_cast<uint32_t>(k ? terms_vertices.size() : rigid_vertices.size());
        for (uint32_t j = 0; j < s.joint_count; ++j)
            local[m.joint_maps[s.first_joint + j]] = j;
        for (uint32_t i = 0; i < s.vertex_count; ++i) {
            const Vertex& v = m.vertices[s.first_vertex + i];
            const Part* parts = m.parts.data() + v.first_part;
            if (k == 0) {
                RigidVertex rv{};
                std::memcpy(rv.position, parts[0].position, sizeof rv.position);
                std::memcpy(rv.normal, parts[0].normal, sizeof rv.normal);
                std::memcpy(rv.colour, v.colour, sizeof rv.colour);
                std::memcpy(rv.uv, v.uv, sizeof rv.uv);
                rv.joints[0] = static_cast<uint8_t>(local[parts[0].joint]);
                if (targets)
                    gather(0, static_cast<uint32_t>(rigid_vertices.size()), v.first_part);
                if (!rigid_vertices.push_back(rv))
                    return false;
                continue;
            }
            // The first part's point and normal, which the terms replace.
            TermsVertex tv{};
            if (v.part_count != 0) {
                std::memcpy(tv.position, parts[0].position, sizeof tv.position);
                std::memcpy(tv.normal, parts[0].normal, sizeof tv.normal);
            }
            std::memcpy(tv.colour, v.colour, sizeof tv.colour);
            std::memcpy(tv.uv, v.uv, sizeof tv.uv);
            if (!terms_vertices.push_back(tv) || !starts.push_back(static_cast<uint32_t>(terms.size())))
                return false;
            for (uint32_t p = 0; p < v.part_count; ++p) {
                sl_mesh_term t{};
                t.joint = local[parts[p].joint];
                t.weight = parts[p].weight;
                std::memcpy(t.position, parts[p].position, sizeof t.position);
                std::memcpy(t.normal, parts[p].normal, sizeof t.normal);
                if (targets)
                    gather(1, static_cast<uint32_t>(terms.size()), v.first_part + p);
                if (!terms.push_back(t))
                    return false;
            }
        }
        for (uint32_t j = 0; j < s.joint_count; ++j)
            local[m.joint_maps[s.first_joint + j]] = none;
        for (uint32_t i = 0; i < s.index_count; ++i)
            if (!indices[k].push_back(base + m.indices[s.first_index + i]))
                return false;
    }
    if (rigid_vertices.empty() && mesh_of[0] != none && !rigid_vertices.resize(3, RigidVertex{}))
        return false;
    if (!starts.empty() && !starts.push_back(static_cast<uint32_t>(terms.size())))
        return false;
    // A degenerate triangle: the CPU sections', in the first mesh, and a mesh's own where it has no triangle.
    for (int k = 0; k < 2; ++k) {
        if (mesh_of[k] == none || (!(any_cpu && k == first_kind) && !indices[k].empty()))
            continue;
        const auto degenerate = static_cast<uint32_t>(indices[k].size());
        for (int i = 0; i < 3; ++i)
            if (!indices[k].push_back(0u))
                return false;
        if (any_cpu && k == first_kind)
            for (size_t at = 0; at < m.sections.size(); ++at)
                if (m.sections[at].bits & strip_cpu) {
                    section_mesh[at] = 0;
                    section_first[at] = degenerate;
                }
    }
    if (placed)
        for (size_t at = 0; at < m.sections.size(); ++at) {
            placed[at].mesh = section_mesh[at];
            placed[at].mesh_first = section_first[at];
        }

    static const sl_vertex_attribute rigid_attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(RigidVertex, position)},
        {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(RigidVertex, normal)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(RigidVertex, colour)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(RigidVertex, uv)},
        {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, offsetof(RigidVertex, joints)},
    };
    static const sl_vertex_attribute terms_attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(TermsVertex, position)},
        {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(TermsVertex, normal)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(TermsVertex, colour)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(TermsVertex, uv)},
    };
    Vector<uint16_t> narrow;
    if (!narrow.resize(std::max(indices[0].size(), indices[1].size())))
        return false;
    const auto release = [&] {
        for (uint32_t i = 0; i < made_count; ++i)
            sl_mesh_release(meshes[i]);
        made_count = 0;
    };
    for (int k = 0; k < 2; ++k) {
        if (mesh_of[k] == none)
            continue;
        sl_mesh_desc mesh{};
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.debug_name = k ? (targets ? "ninja chunk morph terms" : "ninja chunk model terms")
                            : (targets ? "ninja chunk morph" : "ninja chunk model");
        if (k == 0) {
            mesh.vertex_count = static_cast<uint32_t>(rigid_vertices.size());
            mesh.vertex_stride = sizeof(RigidVertex);
            mesh.attributes = rigid_attributes;
            mesh.attribute_count = 5;
            mesh.vertices = rigid_vertices.data();
        } else {
            mesh.vertex_count = static_cast<uint32_t>(terms_vertices.size());
            mesh.vertex_stride = sizeof(TermsVertex);
            mesh.attributes = terms_attributes;
            mesh.attribute_count = 4;
            mesh.vertices = terms_vertices.data();
            mesh.term_starts = starts.data();
            mesh.terms = terms.empty() ? nullptr : terms.data();
            mesh.term_count = static_cast<uint32_t>(terms.size());
        }
        // A mesh whose deltas are all 0 takes no targets, and its draws' weights are ignored.
        bool moves = false;
        for (int c = 0; c < 2 && !moves; ++c)
            for (size_t i = 0; i < deltas[k][c].size() && !moves; ++i)
                moves = deltas[k][c][i] != 0.0f;
        if (moves) {
            mesh.morph_positions = deltas[k][0].data();
            mesh.morph_normals = deltas[k][1].empty() ? nullptr : deltas[k][1].data();
            mesh.morph_target_count = targets;
            mesh.morph_flags = morph->flags;
        }
        set_indices(mesh, indices[k], narrow);
        const sl_mesh made = sl_mesh_create(&mesh);
        if (made.id == 0) { // the render module is stopped, or pool/memory exhausted
            release();
            return sl_render_is_initialized() ? false : true;
        }
        meshes[mesh_of[k]] = made;
        made_count = mesh_of[k] + 1 > made_count ? mesh_of[k] + 1 : made_count;
    }

    Vector<sl_model_section> sections;
    if (!sections.resize(m.sections.size())) {
        release();
        return false;
    }
    for (size_t i = 0; i < m.sections.size(); ++i) {
        const Section& from = m.sections[i];
        sl_model_section& s = sections[i];
        const bool cpu = (from.bits & strip_cpu) != 0;
        s.mesh = section_mesh[i];
        s.range = sl_range{section_first[i], cpu ? 3u : from.index_count};
        s.joints = m.joint_maps.data() + from.first_joint;
        s.joint_count = from.joint_count;
        s.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        s.cls = SL_DRAW_CLASS_UNKNOWN;
    }
    sl_model_desc model{};
    model.meshes = meshes;
    model.mesh_count = made_count;
    model.sections = sections.data();
    model.section_count = static_cast<uint32_t>(sections.size());
    model.joint_count = m.joint_count;
    model.debug_name = targets ? "ninja chunk morph" : "ninja chunk model";
    core = sl_model_create(&model);
    if (core.id == 0 && sl_render_is_initialized()) {
        for (uint32_t i = 0; i < made_count; ++i)
            sl_mesh_release(meshes[i]);
        made_count = 0;
        return false;
    }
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
    return evaluate(model, value, matrices, position, normal, chain, nullptr);
}

// Write t's position and normal moved by moves' weights times its keys' moves, its normal made unit length again
// under normalize, as a blend that normalizes its sums writes it.
static void move_term(const TermMoves& moves, uint32_t t, const Term& term, float position[3], float normal[3]) {
    std::memcpy(position, term.position, sizeof term.position);
    std::memcpy(normal, term.normal, sizeof term.normal);
    if (t >= moves.term_count || !moves.moved[t])
        return;
    bool turned = false; // a key of nonzero weight turns the normal, as the core morph's NORMALIZE asks
    for (uint32_t n = 0; n < moves.weight_count; ++n) {
        const float w = moves.weights[n];
        if (w == 0.0f)
            continue;
        const float* d = moves.deltas + (static_cast<size_t>(n) * moves.term_count + t) * 6;
        turned = turned || d[3] != 0.0f || d[4] != 0.0f || d[5] != 0.0f;
        for (int c = 0; c < 3; ++c) {
            position[c] += w * d[c];
            normal[c] += w * d[3 + c];
        }
    }
    if (moves.normalize && turned) {
        const float length = std::sqrt(normal[0] * normal[0] + normal[1] * normal[1] + normal[2] * normal[2]);
        if (length > 0.0f)
            for (int c = 0; c < 3; ++c)
                normal[c] /= length;
    }
}

bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3], float normal[3],
              Vector<uint32_t>& chain, const TermMoves* moves) {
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
        float tp[3], tn[3];
        const float* at = t.position;
        const float* turned = t.normal;
        if (moves) {
            move_term(*moves, chain[i], t, tp, tn);
            at = tp;
            turned = tn;
        }
        switch (t.kind) {
        case Kind::pos_normal:
            paired_point(a, at, p);
            paired_vector(a, turned, n);
            for (int c = 0; c < 3; ++c) {
                position[c] = flush(p[c]);
                normal[c] = flush(n[c]);
            }
            break;
        case Kind::weighted:
            paired_point(a, at, p);
            paired_vector(a, turned, n);
            for (int c = 0; c < 3; ++c) {
                position[c] = flush(t.add ? std::fmaf(p[c], t.weight, position[c]) : p[c] * t.weight);
                normal[c] = flush(t.add ? std::fmaf(n[c], t.weight, normal[c]) : n[c] * t.weight);
            }
            break;
        case Kind::pos_normal_colour:
            plain_point(a, at, position);
            plain_vector(a, turned, normal);
            break;
        case Kind::colour:
            plain_point(a, at, position);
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
    for (uint32_t i = 0; i < mesh_count; ++i)
        sl_mesh_release(meshes[i]);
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
