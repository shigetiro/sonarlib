// SPDX-License-Identifier: GPL-3.0-or-later
// The Ginja compile: the tree's walk (walk.hpp), each node's Ginja model read once, then each run (ginja.hpp)
// followed through the models as draw_ginja_model_lists runs them: a model's vertex arrays (set_ginja_vertex_arrays),
// then each record's parameters (apply_ginja_material_params), deduplicated as update_ginja_cached_parameter does
// them and taken as their handlers set GX, then the record's display list, decoded under the vertex state they leave
// and its triangles welded into the mesh of their attributes. A list decoded under one vertex state is decoded once.
#include "ginja.hpp"
#include "read.hpp"
#include "walk.hpp"

#include <sonar/base/hash.hpp>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/sized.h>
#include <sonar/fmt/gx/display_list.h>
#include <sonar/fmt/gx/mesh.h>

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <tuple>

namespace sonar::ninja {
namespace {

constexpr size_t model_size = 0x14;                        // GinjaModel
constexpr size_t array_size = 0x10;                        // GinjaVertexArray
constexpr size_t record_size = 0x10;                       // GinjaDrawRecord
constexpr size_t parameter_size = 8;                       // GinjaParameter
constexpr uint32_t array_limit = 256;                      // vertex arrays in one model's list
constexpr uint32_t parameter_limit = 0x10000;              // parameters in one record
constexpr uint32_t list_size_limit = 1u << 24;             // a display list's bytes
constexpr uint32_t kinds = 11;                             // ginja_parameter_handlers
constexpr uint32_t scratch_small = 4096;                   // vertices one draw command decodes into, at first
constexpr uint32_t scratch_large = 0x10000;                // and after SL_GX_DL_TOO_MANY_VERTICES
constexpr uint32_t va_pos = 9, va_tex0 = 13, va_tex7 = 20; // GX's attribute numbers
constexpr uint32_t pos_bit = 1u << 9, clr0_bit = 1u << 11, clr1_bit = 1u << 12, tex0_bit = 1u << 13;
constexpr uint32_t matrix_index_bits = 0x1FF;    // sl_gx_draw.attributes: PNMTXIDX, TEX0MTXIDX to TEX7MTXIDX
constexpr uint32_t tex1_to_7_bits = 0x7Fu << 14; // and TEX1 to TEX7

// ginja_vertex_component_counts and ginja_vertex_component_types, as GX numbers their entries.
constexpr uint8_t component_counts[9] = {0, 1, 0, 1, 2, 0, 1, 0, 1};
constexpr uint8_t component_types[11] = {0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 5};
constexpr uint32_t nrm_nbt3 = 2;

// The vertex state a run has set: GX's registers, and which of them a parameter, an array or a list wrote.
struct VertexState {
    sl_gx_vertex_state gx{};
    uint32_t formats = 0;    // bit a - 9: attribute a's format fields
    uint32_t arrays = 0;     // bit n: array n's base and stride
    uint32_t descriptor = 0; // 1: the descriptor

    bool operator==(const VertexState& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};

// SET_REG_FIELD as the retail SDK builds it: the field cleared and the value ORed in unmasked, so a value wider than
// the field spills into the fields above it.
void set_field(uint32_t& reg, uint32_t size, uint32_t shift, uint32_t value) {
    reg = (reg & ~(((1u << size) - 1u) << shift)) | (value << shift);
}

// GXSetVtxAttrFmt(GX_VTXFMT0, attribute, count, type, frac): SETVAT on format 0's three words. Attributes it has no
// case for set nothing.
void set_vertex_format(sl_gx_vertex_state& s, uint32_t attribute, uint32_t count, uint32_t type, uint32_t frac) {
    uint32_t& a = s.vat_a[0];
    uint32_t& b = s.vat_b[0];
    uint32_t& c = s.vat_c[0];
    switch (attribute) {
    case 9: // POS
        set_field(a, 1, 0, count);
        set_field(a, 3, 1, type);
        set_field(a, 5, 4, frac);
        break;
    case 10: // NRM
        set_field(a, 3, 10, type);
        if (count == nrm_nbt3) {
            set_field(a, 1, 9, 1);
            set_field(a, 1, 31, 1);
        } else {
            set_field(a, 1, 9, count);
            set_field(a, 1, 31, 0);
        }
        break;
    case 11: // CLR0
        set_field(a, 1, 13, count);
        set_field(a, 3, 14, type);
        break;
    case 12: // CLR1
        set_field(a, 1, 17, count);
        set_field(a, 3, 18, type);
        break;
    case 13: // TEX0
        set_field(a, 1, 21, count);
        set_field(a, 3, 22, type);
        set_field(a, 5, 25, frac);
        break;
    case 14:
        set_field(b, 1, 0, count);
        set_field(b, 3, 1, type);
        set_field(b, 5, 4, frac);
        break;
    case 15:
        set_field(b, 1, 9, count);
        set_field(b, 3, 10, type);
        set_field(b, 5, 13, frac);
        break;
    case 16:
        set_field(b, 1, 18, count);
        set_field(b, 3, 19, type);
        set_field(b, 5, 22, frac);
        break;
    case 17:
        set_field(b, 1, 27, count);
        set_field(b, 3, 28, type);
        set_field(c, 5, 0, frac);
        break;
    case 18:
        set_field(c, 1, 5, count);
        set_field(c, 3, 6, type);
        set_field(c, 5, 9, frac);
        break;
    case 19:
        set_field(c, 1, 14, count);
        set_field(c, 3, 15, type);
        set_field(c, 5, 18, frac);
        break;
    case 20:
        set_field(c, 1, 23, count);
        set_field(c, 3, 24, type);
        set_field(c, 5, 27, frac);
        break;
    default: break;
    }
}

// The descriptor's type of attribute a, 9 to 20: NONE, DIRECT, INDEX8 or INDEX16.
uint32_t descriptor_type(const sl_gx_vertex_state& s, uint32_t a) {
    return a < 13 ? (s.vcd_lo >> (9 + 2 * (a - va_pos))) & 3 : (s.vcd_hi >> (2 * (a - 13))) & 3;
}

// The vertex state a draw reads was set in the run: the descriptor, and for each attribute it has, its format and,
// indexed, its array.
bool ready(const VertexState& v) {
    if (!v.descriptor)
        return false;
    for (uint32_t a = va_pos; a <= va_tex7; ++a) {
        const uint32_t type = descriptor_type(v.gx, a);
        const uint32_t bit = 1u << (a - va_pos);
        if (type != 0 && (!(v.formats & bit) || (type >= 2 && !(v.arrays & bit))))
            return false;
    }
    return true;
}

// A draw command buffered until its list decodes whole.
struct Pending {
    sl_gx_primitive primitive = SL_GX_TRIANGLES;
    uint32_t layout = 0;
    uint32_t first = 0; // into the decode's vertices
    uint32_t count = 0;
    uint32_t attributes = 0;
    uint32_t normals = 0;
};

// One decode's callbacks' state.
struct Decode {
    const Reader* read = nullptr;
    VertexState* state = nullptr;
    Vector<sl_gx_vertex>* vertices = nullptr;
    Vector<Pending>* draws = nullptr;
    uint32_t dropped_draws = 0;
    uint32_t dropped_attributes = 0;
    bool list_writes = false;
    bool unset = false;
    bool failed = false; // out of memory
};

const void* decode_memory(void* user, uint32_t address, size_t size) {
    return static_cast<Decode*>(user)->read->bytes(address, size);
}

// A draw command: lines, points, draws without positions and draws that name matrices are left out; what is kept is
// its positions, normals, color 0 and texture coordinates 0, the attributes Ginja's descriptor sets.
int decode_draw(void* user, const sl_gx_draw* draw) {
    Decode& d = *static_cast<Decode*>(user);
    if (draw->format != 0 || !ready(*d.state)) {
        d.unset = true;
        return 1;
    }
    const uint32_t attributes = draw->attributes;
    const bool lines =
        draw->primitive == SL_GX_LINES || draw->primitive == SL_GX_LINE_STRIP || draw->primitive == SL_GX_POINTS;
    if (lines || !(attributes & pos_bit) || (attributes & matrix_index_bits) ||
        (d.state->gx.matrix_index_a & 0x3F) != 0) {
        ++d.dropped_draws;
        return 0;
    }
    if (attributes & (clr1_bit | tex1_to_7_bits))
        ++d.dropped_attributes;
    const uint32_t normals = draw->normals == 3 ? 2u : draw->normals;
    const bool color = (attributes & clr0_bit) != 0;
    const bool texcoord = (attributes & tex0_bit) != 0;
    const auto first = static_cast<uint32_t>(d.vertices->size());
    if (!d.vertices->resize(static_cast<size_t>(first) + draw->vertex_count)) {
        d.failed = true;
        return 1;
    }
    for (uint32_t i = 0; i < draw->vertex_count; ++i) {
        const sl_gx_vertex& from = draw->vertices[i];
        sl_gx_vertex v{};
        std::memcpy(v.position, from.position, sizeof v.position);
        if (normals >= 1)
            std::memcpy(v.normal, from.normal, sizeof v.normal);
        if (normals == 2) {
            std::memcpy(v.binormal, from.binormal, sizeof v.binormal);
            std::memcpy(v.tangent, from.tangent, sizeof v.tangent);
        }
        if (color)
            std::memcpy(v.color[0], from.color[0], sizeof v.color[0]);
        if (texcoord)
            std::memcpy(v.texcoord[0], from.texcoord[0], sizeof v.texcoord[0]);
        (*d.vertices)[first + i] = v;
    }
    Pending p;
    p.primitive = draw->primitive;
    p.layout = normals * 4 + (color ? 2u : 0u) + (texcoord ? 1u : 0u);
    p.first = first;
    p.count = draw->vertex_count;
    p.attributes =
        attributes & (pos_bit | (normals ? 1u << 10 : 0u) | (color ? clr0_bit : 0u) | (texcoord ? tex0_bit : 0u));
    p.normals = draw->normals == 3 ? 3u : normals;
    if (!d.draws->push_back(p)) {
        d.failed = true;
        return 1;
    }
    return 0;
}

int decode_bp(void* user, uint32_t) {
    static_cast<Decode*>(user)->list_writes = true;
    return 0;
}

// A CP write, which the decoder has made: what it set is set for the draws after it.
int decode_cp(void* user, uint32_t reg, uint32_t) {
    Decode& d = *static_cast<Decode*>(user);
    d.list_writes = true;
    VertexState& v = *d.state;
    if (reg == 0x50 || reg == 0x60)
        v.descriptor = 1;
    else if (reg == 0x70)
        v.formats |= 0x01F; // POS, NRM, CLR0, CLR1 and TEX0
    else if (reg == 0x80)
        v.formats |= 0x1E0; // TEX1 to TEX4
    else if (reg == 0x90)
        v.formats |= 0xF00; // TEX4 to TEX7
    else if (reg >= 0xA0 && reg < 0xAC)
        v.arrays |= 1u << (reg - 0xA0);
    return 0;
}

int decode_xf(void* user, uint32_t, const void*, uint32_t) {
    static_cast<Decode*>(user)->list_writes = true;
    return 0;
}

// A model as read.
struct Array {
    uint32_t attribute = 0; // an index into ginja_vertex_attributes
    uint32_t stride = 0;
    uint32_t data = 0;
};

struct Param {
    uint32_t kind = 0;
    uint32_t value = 0;
};

struct Record {
    uint32_t first_param = 0, param_count = 0;
    uint32_t list = 0, size = 0; // the display list, as the record holds it
};

struct Parsed {
    bool readable = false;
    bool vertices = false; // the model's array pointer is not 0
    uint32_t node = 0;     // the first node that draws it: a write to the model is kept under it
    uint32_t first_array = 0, array_count = 0;
    uint32_t first_record[2] = {}, record_count[2] = {};
};

struct DecodeKey {
    uint32_t list = 0, size = 0;
    VertexState state;

    bool operator==(const DecodeKey& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};

struct Piece {
    uint32_t layout = 0, first_index = 0, index_count = 0;
};

struct Decoded {
    uint32_t first_piece = 0, piece_count = 0;
    VertexState post;
    uint32_t dropped_draws = 0, dropped_attributes = 0;
    bool unset = false, unreadable = false, list_writes = false;
};

struct SectionKey {
    GinjaSection section;

    bool operator==(const SectionKey& o) const { return std::memcmp(this, &o, sizeof *this) == 0; }
};

// What a run holds through its draw: Ginja's cache of parameters and the GX state they set.
struct RunState {
    uint32_t params[kinds] = {};
    uint32_t dirty[kinds] = {};
    Snapshot snapshot;
    VertexState vertex;
    // The record whose parameters apply: the first node that draws its model, and its list << 16 | index.
    uint32_t node = 0, record = 0;

    RunState() {
        for (uint32_t& d : dirty)
            d = 0xFFFFFFFFu;
    }
};

class GinjaCompiler {
  public:
    GinjaCompiler(const sl_ninja_source& source, sl_ninja_model& m, Ginja& g)
        : source_(source), read_(source), m_(m), g_(g) {}
    ~GinjaCompiler() {
        for (sl_gx_mesh_builder* b : builders_)
            sl_gx_mesh_builder_destroy(b);
    }
    GinjaCompiler(const GinjaCompiler&) = delete;
    GinjaCompiler& operator=(const GinjaCompiler&) = delete;

    sl_result run(uint32_t address);

  private:
    struct Draw {
        uint32_t node;
        uint32_t parsed;
    };

    bool parse(uint32_t node, uint32_t address);
    bool parse_list(uint32_t address, uint32_t count, Parsed& p, uint32_t list);
    bool follow(GinjaRun run);
    void apply(RunState& s, const Param& p, bool count);
    bool record(RunState& s, GinjaRun run, const Draw& draw, uint32_t list, uint32_t index);
    bool decode(const Record& r, VertexState& v, uint32_t& result);
    bool sort_sections();
    bool build();
    bool fail() {
        failed_ = true;
        return false;
    }
    void mix(uint64_t v) { mix_key(m_, v); }
    void mix_bytes(const void* data, size_t size) { mix(hash_bytes(data, size)); }

    const sl_ninja_source& source_;
    const Reader read_;
    sl_ninja_model& m_;
    Ginja& g_;
    bool failed_ = false;

    Vector<Draw> draws_;
    Vector<Parsed> parsed_;
    HashMap<uint32_t, uint32_t> parsed_at_; // a model's address to its index in parsed_
    Vector<Array> arrays_;
    Vector<Param> params_;
    Vector<Record> records_;

    HashMap<Snapshot, uint32_t> snapshot_at_;
    HashMap<uint32_t, uint32_t> uv_array_at_; // an array's address to its Visit::uv_array
    HashMap<DecodeKey, uint32_t> decoded_at_;
    Vector<Decoded> decoded_;
    Vector<Piece> pieces_;
    HashMap<SectionKey, uint32_t> section_at_;
    sl_gx_mesh_builder* builders_[ginja_layouts] = {};
    Vector<sl_gx_vertex> scratch_;
    Vector<sl_gx_vertex> vertices_;
    Vector<Pending> pending_;
};

sl_result GinjaCompiler::run(uint32_t address) {
    mix(m_.flags);
    sl_result r;
    if (m_.flags & SL_NINJA_COMPILE_MODEL) {
        r = single_node(source_, address, model_size, m_);
        if (r == SL_OK && !parse(0, address))
            r = SL_ERROR_OUT_OF_MEMORY;
    } else {
        r = walk_tree(source_, address, m_, [this](uint32_t node, uint32_t model) { return parse(node, model); });
    }
    if (r != SL_OK)
        return r;
    if (!g_.node_ids.resize(m_.nodes.size()))
        return SL_ERROR_OUT_OF_MEMORY;
    for (size_t i = 0; i < m_.nodes.size(); ++i)
        g_.node_ids[i] = static_cast<uint32_t>(i);
    // The first run counts what the models hold: it runs every record of both lists.
    for (const GinjaRun run : {GinjaRun::both, GinjaRun::secondary, GinjaRun::shadow})
        if (!follow(run))
            return SL_ERROR_OUT_OF_MEMORY;
    // What a write of a model's texture coordinates steps: the arrays the model lists as coordinates 0 or 1
    // (ginja_vertex_attributes' 5 and 6), of those a record reads. Kept under the first node that draws the model.
    for (const Draw& draw : draws_) {
        const Parsed& p = parsed_[draw.parsed];
        for (uint32_t i = 0; p.node == draw.node && p.readable && p.vertices && i < p.array_count; ++i) {
            const Array& a = arrays_[p.first_array + i];
            const uint32_t* id = a.attribute == 5 || a.attribute == 6 ? uv_array_at_.find(a.data) : nullptr;
            if (id && !g_.node_uvs.push_back(NodeUv{draw.node, *id}))
                return SL_ERROR_OUT_OF_MEMORY;
        }
    }
    if (!sort_sections() || !build() || failed_)
        return SL_ERROR_OUT_OF_MEMORY;
    m_.counts.nodes = static_cast<uint32_t>(m_.nodes.size());
    return SL_OK;
}

// Reads the model at address once, for every node that draws it.
bool GinjaCompiler::parse(uint32_t node, uint32_t address) {
    const auto at = parsed_at_.try_emplace(address, static_cast<uint32_t>(parsed_.size()));
    if (!at.value)
        return fail();
    if (at.inserted) {
        Parsed p;
        p.node = node;
        if (const uint8_t* b = read_.bytes(address, model_size)) {
            p.readable = true;
            const uint32_t vertices = read_.pointer(b);
            p.vertices = vertices != 0;
            p.first_array = static_cast<uint32_t>(arrays_.size());
            if (vertices) {
                uint32_t i = 0;
                for (; i < array_limit; ++i) {
                    const uint8_t* e = read_.bytes(vertices + static_cast<uint32_t>(i * array_size), array_size);
                    if (!e) {
                        ++m_.counts.unreadable;
                        break;
                    }
                    if (e[0] == 0xFF)
                        break;
                    if (!arrays_.push_back(Array{e[0], e[1], read_.pointer(e + 8)}))
                        return fail();
                }
                if (i == array_limit)
                    ++m_.counts.unreadable;
            }
            p.array_count = static_cast<uint32_t>(arrays_.size()) - p.first_array;
            if (!parse_list(read_.pointer(b + 8), read_.u16(b + 0x10), p, 0) ||
                !parse_list(read_.pointer(b + 0xC), read_.u16(b + 0x12), p, 1))
                return false;
            mix(0x474A0000u | (p.vertices ? 1u : 0u));
            mix_bytes(arrays_.data() + p.first_array, p.array_count * sizeof(Array));
        } else {
            ++m_.counts.unreadable;
        }
        if (!parsed_.push_back(p))
            return fail();
    }
    const uint32_t index = *at.value;
    if (parsed_[index].readable)
        m_.nodes[node].flags |= SL_NINJA_MODEL_NODE_DRAWN;
    if (!draws_.push_back(Draw{node, index}))
        return fail();
    return true;
}

// A list of count records at address. A record whose parameters cannot be read is left out.
bool GinjaCompiler::parse_list(uint32_t address, uint32_t count, Parsed& p, uint32_t list) {
    p.first_record[list] = static_cast<uint32_t>(records_.size());
    if (count != 0) {
        const uint8_t* b = read_.bytes(address, count * record_size);
        if (!b) {
            ++m_.counts.unreadable;
            count = 0;
        }
        for (uint32_t i = 0; i < count; ++i, b += record_size) {
            Record r;
            const uint32_t params = read_.pointer(b);
            const uint32_t n = read_.u32(b + 4);
            r.list = read_.pointer(b + 8);
            r.size = read_.u32(b + 0xC);
            const uint8_t* q = n == 0                ? nullptr
                               : n > parameter_limit ? nullptr
                                                     : read_.bytes(params, n * parameter_size);
            if (n != 0 && !q) {
                ++m_.counts.unreadable;
                continue;
            }
            r.first_param = static_cast<uint32_t>(params_.size());
            r.param_count = n;
            for (uint32_t k = 0; k < n; ++k, q += parameter_size) {
                const Param param{q[0], read_.u32(q + 4)};
                if (!params_.push_back(param))
                    return fail();
                mix(static_cast<uint64_t>(param.kind) << 32 | param.value);
            }
            mix(static_cast<uint64_t>(r.size) << 32 | n);
            if (!records_.push_back(r))
                return fail();
        }
    }
    p.record_count[list] = static_cast<uint32_t>(records_.size()) - p.first_record[list];
    return true;
}

// update_ginja_cached_parameter, then the kind's handler when the word changed or the kind is dirty.
void GinjaCompiler::apply(RunState& s, const Param& p, bool count) {
    const uint32_t bad = count ? 1u : 0u;
    if (p.kind >= kinds) {
        m_.counts.bad_parameters += bad;
        return;
    }
    const uint32_t k = p.kind, v = p.value;
    const uint32_t changed = (v ^ s.params[k]) | s.dirty[k];
    s.params[k] = v;
    s.dirty[k] = 0;
    Snapshot& n = s.snapshot;
    if (k == 8) { // the map holds this parameter's word, whether its handler ran or the cache passed over it
        const uint32_t map = (v >> 13) & 3;
        n.map_node[map] = s.node;
        n.map_record[map] = s.record;
    }
    if (changed == 0)
        return;
    switch (k) {
    case 0: { // ginja_set_vertex_format
        const uint32_t attribute = (v >> 16) & 0xFF, cnt = (v >> 12) & 0xF, type = (v >> 8) & 0xF;
        if (attribute > 13 || cnt > 8 || type > 10) {
            m_.counts.bad_parameters += bad;
            break;
        }
        if (attribute >= 1 && attribute <= 12) {
            set_vertex_format(s.vertex.gx, va_pos + attribute - 1, component_counts[cnt], component_types[type],
                              v & 0xFF);
            s.vertex.formats |= 1u << (attribute - 1);
        }
        break;
    }
    case 1: { // set_ginja_indexed_vtx_desc: GXClearVtxDesc leaves the position direct
        sl_gx_vertex_state& gx = s.vertex.gx;
        gx.vcd_lo = 1u << 9;
        gx.vcd_hi = 0;
        set_field(gx.vcd_lo, 2, 9, (v >> 2) & 3);
        set_field(gx.vcd_lo, 2, 11, (v >> 4) & 3);
        set_field(gx.vcd_lo, 2, 13, (v >> 6) & 3);
        set_field(gx.vcd_hi, 2, 0, (v >> 10) & 3);
        s.vertex.descriptor = 1;
        break;
    }
    case 2: // set_ginja_channel_counts
        if (changed & 0xF0)
            s.dirty[10] = 0xFFFFFFFFu;
        if (changed & 0xF0000)
            s.dirty[9] = 0xFFFFFFFFu;
        if (!counts_valid(v))
            m_.counts.bad_parameters += bad;
        n.counts = v;
        n.set |= snapshot_counts;
        break;
    case 3: // a handler of NULL
        m_.counts.bad_parameters += bad;
        break;
    case 4:
        n.blend = v;
        n.set |= snapshot_blend;
        break;
    case 5:
        n.material = v;
        n.set |= snapshot_material;
        break;
    case 8: {
        const uint32_t map = (v >> 13) & 3;
        n.texture = v;
        n.maps[map] = v;
        n.map_set = static_cast<uint8_t>(n.map_set | 1u << map);
        n.set |= snapshot_texture;
        break;
    }
    case 9: { // set_ginja_tev_order: ginja_texcoord_ids, ginja_texmap_ids and GX's channel table have 9 entries
        if (((v >> 8) & 0xF) > 8 || ((v >> 4) & 0xF) > 8 || (v & 0xF) > 8) {
            m_.counts.bad_parameters += bad;
            break;
        }
        const uint32_t stage = (v >> 12) & 0xF;
        n.stages[stage] = v;
        n.stage_set = static_cast<uint16_t>(n.stage_set | 1u << stage);
        break;
    }
    case 10: {
        if (!texgen_valid(v)) {
            m_.counts.bad_parameters += bad;
            break;
        }
        const uint32_t coord = (v >> 16) & 0xF;
        n.texgens[coord] = v;
        n.texgen_set = static_cast<uint8_t>(n.texgen_set | 1u << coord);
        break;
    }
    default: // 6 and 7: colours no draw reads
        break;
    }
}

bool GinjaCompiler::follow(GinjaRun run) {
    const bool count = run == GinjaRun::both;
    RunState s;
    for (const Draw& draw : draws_) {
        const Parsed& p = parsed_[draw.parsed];
        if (!p.readable)
            continue;
        if (count)
            m_.counts.records += p.record_count[0] + p.record_count[1];
        if (p.vertices) {
            for (uint32_t i = 0; i < p.array_count; ++i) {
                const Array& a = arrays_[p.first_array + i];
                // ginja_vertex_attributes: 1 to 12 are POS to TEX7; GXSetArray of PNMTXIDX or GX_VA_NULL writes
                // registers past the arrays', and past 13 the table is read past its end.
                if (a.attribute < 1 || a.attribute > 12) {
                    m_.counts.bad_parameters += count ? 1u : 0u;
                    continue;
                }
                s.vertex.gx.array_base[a.attribute - 1] = a.data;
                s.vertex.gx.array_stride[a.attribute - 1] = a.stride;
                s.vertex.arrays |= 1u << (a.attribute - 1);
            }
        }
        for (uint32_t list = 0; list < 2; ++list) {
            if ((run == GinjaRun::secondary && list == 0) || (run == GinjaRun::shadow && list == 1))
                continue;
            for (uint32_t i = 0; i < p.record_count[list]; ++i)
                if (!record(s, run, draw, list, i))
                    return false;
        }
    }
    return !failed_;
}

// One record: its parameters, its snapshot, its list's sections, and its visit.
bool GinjaCompiler::record(RunState& s, GinjaRun run, const Draw& draw, uint32_t list, uint32_t index) {
    const bool count = run == GinjaRun::both;
    const Parsed& p = parsed_[draw.parsed];
    const Record r = records_[p.first_record[list] + index];
    s.node = p.node;
    s.record = list << 16 | index;
    for (uint32_t k = 0; k < r.param_count; ++k)
        apply(s, params_[r.first_param + k], count);

    // The coordinates 0 a write would step: 16-bit pairs (GX_TEX_ST of GX_U16 or GX_S16) read by index.
    uint32_t uv_array = none;
    uint8_t uv_frac = uv_fixed;
    {
        const sl_gx_vertex_state& gx = s.vertex.gx;
        const uint32_t vat = gx.vat_a[0], type = (vat >> 22) & 7;
        if (ready(s.vertex) && descriptor_type(gx, va_tex0) >= 2 && ((vat >> 21) & 1) != 0 &&
            (type == 2 || type == 3)) {
            const auto at = uv_array_at_.try_emplace(gx.array_base[va_tex0 - va_pos], g_.uv_arrays);
            if (!at.value)
                return fail();
            if (at.inserted)
                ++g_.uv_arrays;
            uv_array = *at.value;
            uv_frac = static_cast<uint8_t>((vat >> 25) & 0x1F);
        }
    }

    const auto snap = snapshot_at_.try_emplace(s.snapshot, static_cast<uint32_t>(g_.snapshots.size()));
    if (!snap.value)
        return fail();
    if (snap.inserted && !g_.snapshots.push_back(s.snapshot))
        return fail();

    uint32_t result = 0;
    if (!decode(r, s.vertex, result))
        return false;
    const Decoded& d = decoded_[result];
    if (count) {
        m_.counts.unset_vertex_state += d.unset ? 1u : 0u;
        m_.counts.unreadable += d.unreadable ? 1u : 0u;
        m_.counts.dropped_draws += d.dropped_draws;
        m_.counts.dropped_attributes += d.dropped_attributes;
        m_.counts.list_writes += d.list_writes ? 1u : 0u;
        if (d.piece_count != 0) {
            const Snapshot& n = s.snapshot;
            const uint32_t stages = (n.counts >> 16) & 0xF, texgens = (n.counts >> 4) & 0xF;
            const uint32_t stage_mask = (1u << stages) - 1u, texgen_mask = (1u << std::min(texgens, 8u)) - 1u;
            if (!(n.set & snapshot_counts) || (n.stage_set & stage_mask) != stage_mask ||
                (n.texgen_set & texgen_mask) != texgen_mask)
                ++m_.counts.unset_material_state;
        }
    }

    Visit visit;
    visit.node = draw.node;
    visit.snapshot = *snap.value;
    visit.first = static_cast<uint32_t>(g_.visit_sections.size());
    visit.count = d.piece_count;
    visit.list = static_cast<uint8_t>(list);
    if (d.piece_count != 0) {
        visit.uv_array = uv_array;
        visit.uv_frac = uv_frac;
    }
    for (uint32_t i = 0; i < d.piece_count; ++i) {
        const Piece& piece = pieces_[d.first_piece + i];
        SectionKey key;
        key.section.node = draw.node;
        key.section.record = list << 16 | index;
        key.section.layout = piece.layout;
        key.section.first_index = piece.first_index;
        key.section.index_count = piece.index_count;
        const auto at = section_at_.try_emplace(key, static_cast<uint32_t>(g_.sections.size()));
        if (!at.value || (at.inserted && !g_.sections.push_back(key.section)) ||
            !g_.visit_sections.push_back(*at.value))
            return fail();
    }
    if (!g_.visits[static_cast<uint32_t>(run)].push_back(visit))
        return fail();
    return true;
}

// GXCallDisplayList(r.list, r.size) under v, which the list's own writes update: its triangles welded into the
// builders of their layouts, each layout's a piece. The GPU rounds the address and size down to 32 bytes.
bool GinjaCompiler::decode(const Record& r, VertexState& v, uint32_t& result) {
    DecodeKey key;
    key.list = r.list;
    key.size = r.size;
    key.state = v;
    if (const uint32_t* hit = decoded_at_.find(key)) {
        result = *hit;
        v = decoded_[*hit].post;
        return true;
    }
    Decoded out;
    out.first_piece = static_cast<uint32_t>(pieces_.size());
    const uint32_t address = r.list & ~31u, size = r.size & ~31u;
    const uint8_t* bytes = nullptr;
    if (size == 0) {
        // nothing to draw
    } else if (!ready(v)) {
        out.unset = true;
    } else if (size > list_size_limit || !(bytes = read_.bytes(address, size))) {
        out.unreadable = true;
    } else {
        const VertexState start = v;
        Decode d;
        sl_gx_dl_callbacks callbacks{};
        callbacks.struct_size = sizeof callbacks;
        callbacks.user = &d;
        callbacks.memory = decode_memory;
        callbacks.draw = decode_draw;
        callbacks.bp = decode_bp;
        callbacks.cp = decode_cp;
        callbacks.xf = decode_xf;
        uint32_t scratch = scratch_small;
        sl_gx_dl_result decoded;
        for (;;) {
            v = start;
            vertices_.clear();
            pending_.clear();
            d = Decode{};
            d.read = &read_;
            d.state = &v;
            d.vertices = &vertices_;
            d.draws = &pending_;
            if (scratch_.size() < scratch && !scratch_.resize(scratch))
                return fail();
            decoded = sl_gx_dl_decode(bytes, size, &v.gx, &callbacks, scratch_.data(), scratch, nullptr);
            if (decoded != SL_GX_DL_TOO_MANY_VERTICES || scratch == scratch_large)
                break;
            scratch = scratch_large;
        }
        if (d.failed)
            return fail();
        if (d.unset) {
            out.unset = true;
        } else if (decoded != SL_GX_DL_OK) {
            out.unreadable = true;
        } else {
            out.dropped_draws = d.dropped_draws;
            out.dropped_attributes = d.dropped_attributes;
            out.list_writes = d.list_writes;
            uint32_t before[ginja_layouts];
            for (uint32_t l = 0; l < ginja_layouts; ++l)
                before[l] = sl_gx_mesh_builder_indices(builders_[l], SL_GX_MESH_TRIANGLES, nullptr);
            for (const Pending& p : pending_) {
                sl_gx_mesh_builder*& b = builders_[p.layout];
                if (!b && !(b = sl_gx_mesh_builder_create()))
                    return fail();
                sl_gx_draw draw{};
                draw.primitive = p.primitive;
                draw.attributes = p.attributes;
                draw.normals = p.normals;
                draw.vertex_count = p.count;
                draw.vertices = vertices_.data() + p.first;
                if (!sl_gx_mesh_builder_add(b, &draw))
                    return fail();
            }
            for (uint32_t l = 0; l < ginja_layouts; ++l) {
                const uint32_t after = sl_gx_mesh_builder_indices(builders_[l], SL_GX_MESH_TRIANGLES, nullptr);
                if (after > before[l] && !pieces_.push_back(Piece{l, before[l], after - before[l]}))
                    return fail();
            }
        }
    }
    out.piece_count = static_cast<uint32_t>(pieces_.size()) - out.first_piece;
    out.post = v;
    result = static_cast<uint32_t>(decoded_.size());
    if (!decoded_.push_back(out) || !decoded_at_.try_emplace(key, result).value)
        return fail();
    return true;
}

// The sections in draw order, by node, list and record: every run's order.
bool GinjaCompiler::sort_sections() {
    const size_t n = g_.sections.size();
    Vector<uint32_t> order, rank;
    Vector<GinjaSection> sorted;
    if (!order.resize(n) || !rank.resize(n) || !sorted.resize(n))
        return fail();
    for (size_t i = 0; i < n; ++i)
        order[i] = static_cast<uint32_t>(i);
    const auto tuple = [](const GinjaSection& s) {
        return std::make_tuple(s.node, s.record, s.layout, s.first_index, s.index_count);
    };
    std::sort(order.begin(), order.end(),
              [&](uint32_t a, uint32_t b) { return tuple(g_.sections[a]) < tuple(g_.sections[b]); });
    for (size_t i = 0; i < n; ++i) {
        rank[order[i]] = static_cast<uint32_t>(i);
        sorted[i] = g_.sections[order[i]];
    }
    for (uint32_t& s : g_.visit_sections)
        s = rank[s];
    g_.sections.swap(sorted);
    return true;
}

// The layouts' meshes and the core model, and what goes into the key from them.
bool GinjaCompiler::build() {
    mix(g_.sections.size());
    mix_bytes(g_.sections.data(), g_.sections.size() * sizeof(GinjaSection));
    mix_bytes(g_.snapshots.data(), g_.snapshots.size() * sizeof(Snapshot));
    mix_bytes(g_.visit_sections.data(), g_.visit_sections.size() * sizeof(uint32_t));
    for (const Vector<Visit>& visits : g_.visits) {
        mix(visits.size());
        mix_bytes(visits.data(), visits.size() * sizeof(Visit));
    }
    for (const GinjaSection& s : g_.sections)
        m_.counts.triangles += s.index_count / 3;
    m_.counts.sections = static_cast<uint32_t>(g_.sections.size());
    if (g_.sections.empty())
        return true;

    for (uint32_t l = 0; l < ginja_layouts; ++l) {
        const sl_gx_vertex* from = nullptr;
        const uint32_t* indices = nullptr;
        const uint32_t vertex_count = sl_gx_mesh_builder_vertices(builders_[l], &from);
        const uint32_t index_count = sl_gx_mesh_builder_indices(builders_[l], SL_GX_MESH_TRIANGLES, &indices);
        if (index_count == 0)
            continue;
        m_.counts.vertices += vertex_count;
        const uint32_t normals = l / 4;
        const bool color = (l & 2) != 0, texcoord = (l & 1) != 0;
        const uint32_t stride = ginja_stride(l);
        Vector<uint8_t>& bytes = g_.layout_vertices[l];
        if (!bytes.resize(static_cast<size_t>(vertex_count) * stride, uint8_t{0}) ||
            !g_.layout_indices[l].resize(index_count))
            return fail();
        std::memcpy(g_.layout_indices[l].data(), indices, static_cast<size_t>(index_count) * sizeof(uint32_t));
        for (uint32_t i = 0; i < vertex_count; ++i) {
            uint8_t* to = bytes.data() + static_cast<size_t>(i) * stride;
            const sl_gx_vertex& v = from[i];
            const auto put = [&](const void* data, size_t size) {
                std::memcpy(to, data, size);
                to += size;
            };
            put(v.position, sizeof v.position);
            if (normals >= 1)
                put(v.normal, sizeof v.normal);
            if (normals == 2) {
                put(v.binormal, sizeof v.binormal);
                put(v.tangent, sizeof v.tangent);
            }
            if (color)
                put(v.color[0], sizeof v.color[0]);
            if (texcoord)
                put(v.texcoord[0], sizeof v.texcoord[0]);
        }
        mix(l);
        mix_bytes(bytes.data(), bytes.size());
        mix_bytes(indices, static_cast<size_t>(index_count) * sizeof(uint32_t));
    }
    return make_ginja_meshes(m_) || fail();
}

} // namespace

bool make_ginja_meshes(sl_ninja_model& m) {
    Ginja& g = *m.ginja;
    // The list indices the records' texture parameters bind, as the draw's cache and maps read them
    // (sl_ninja_model_textures).
    m.textures.clear();
    for (const Snapshot& n : g.snapshots) {
        if ((n.set & snapshot_texture) && !m.textures.push_back(n.texture & 0x1FFFu))
            return false;
        for (uint32_t map = 0; map < 4; ++map)
            if ((n.map_set & (1u << map)) && !m.textures.push_back(n.maps[map] & 0x1FFFu))
                return false;
    }
    sort_textures(m.textures);
    if (g.sections.empty())
        return true;
    uint32_t mesh_of[ginja_layouts] = {};
    for (uint32_t l = 0; l < ginja_layouts; ++l) {
        const Vector<uint32_t>& indices = g.layout_indices[l];
        if (indices.empty())
            continue;
        const uint32_t normals = l / 4;
        const bool color = (l & 2) != 0, texcoord = (l & 1) != 0;
        sl_vertex_attribute attributes[6];
        uint32_t attribute_count = 0;
        uint32_t stride = 0;
        const auto add = [&](uint32_t semantic, uint32_t format, uint32_t size) {
            attributes[attribute_count++] = sl_vertex_attribute{static_cast<sl_vertex_semantic>(semantic),
                                                                static_cast<sl_vertex_format>(format), stride};
            stride += size;
        };
        add(SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 12);
        if (normals >= 1)
            add(SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 12);
        if (normals == 2) {
            add(SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 12);
            add(SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 12);
        }
        if (color)
            add(SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 4);
        if (texcoord)
            add(SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 8);
        const auto vertex_count = static_cast<uint32_t>(g.layout_vertices[l].size() / stride);
        const auto index_count = static_cast<uint32_t>(indices.size());

        sl_mesh_desc mesh{};
        mesh.vertex_count = vertex_count;
        mesh.vertex_stride = stride;
        mesh.attributes = attributes;
        mesh.attribute_count = attribute_count;
        mesh.index_count = index_count;
        mesh.primitive = SL_PRIMITIVE_TRIANGLES;
        mesh.vertices = g.layout_vertices[l].data();
        mesh.debug_name = "ginja model";
        Vector<uint16_t> narrow;
        if (vertex_count <= 65536) {
            if (!narrow.resize(index_count))
                return false;
            for (uint32_t i = 0; i < index_count; ++i)
                narrow[i] = static_cast<uint16_t>(indices[i]);
            mesh.index_format = SL_INDEX_U16;
            mesh.indices = narrow.data();
        } else {
            mesh.index_format = SL_INDEX_U32;
            mesh.indices = indices.data();
        }
        const sl_mesh created = sl_mesh_create(&mesh);
        if (created.id == 0) { // the render module is stopped
            for (uint32_t i = 0; i < g.mesh_count; ++i)
                sl_mesh_release(g.meshes[i]);
            g.mesh_count = 0;
            return true;
        }
        mesh_of[l] = g.mesh_count;
        g.meshes[g.mesh_count++] = created;
    }

    Vector<sl_model_section> sections;
    if (!sections.resize(g.sections.size()))
        return false;
    for (size_t i = 0; i < g.sections.size(); ++i) {
        const GinjaSection& from = g.sections[i];
        sl_model_section& s = sections[i];
        s.mesh = mesh_of[from.layout];
        s.range = sl_range{from.first_index, from.index_count};
        s.joints = g.node_ids.data() + from.node;
        s.joint_count = 1;
        s.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        s.cls = SL_DRAW_CLASS_UNKNOWN;
    }
    sl_model_desc model{};
    model.meshes = g.meshes;
    model.mesh_count = g.mesh_count;
    model.sections = sections.data();
    model.section_count = static_cast<uint32_t>(sections.size());
    model.joint_count = static_cast<uint32_t>(m.nodes.size());
    model.debug_name = "ginja model";
    g.model = sl_model_create(&model);
    return true;
}

void destroy_ginja(Ginja* ginja) {
    if (!ginja)
        return;
    sl_model_release(ginja->model);
    for (uint32_t i = 0; i < ginja->mesh_count; ++i)
        sl_mesh_release(ginja->meshes[i]);
    mem_delete(ginja);
}

} // namespace sonar::ninja

sl_result sl_ninja_compile_ginja(const sl_ninja_source* source, uint32_t address, uint32_t flags,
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
    model->ginja = sonar::mem_new<sonar::ninja::Ginja>();
    if (!model->ginja) {
        sonar::mem_delete(model);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    const sl_result r = sonar::ninja::GinjaCompiler(*source, *model, *model->ginja).run(address);
    if (r != SL_OK) {
        sonar::mem_delete(model);
        return r;
    }
    *out = model;
    return SL_OK;
}
