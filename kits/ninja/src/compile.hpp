// SPDX-License-Identifier: GPL-3.0-or-later
// A compiled model. A chunk model: what the console's draw of an object tree reads (draw_chunk_vertices_cached,
// dispatch_chunk_vertex_list, dispatch_chunk_polygon_list), kept as data, and the core mesh and model its sections
// make. The vertex cache's entries are values: each write to a slot makes a new one, a weighted add chaining onto
// what the slot held, so a strip read takes the value the slot held at that moment. Each value a strip reads becomes
// the sum of its parts, as core's terms draw it: what each node wrote by that node's joint, and what the writes'
// weights leave of 1 by the view joint, which the console's sum in eye space leaves at the eye. A Ginja model keeps
// its nodes here and the rest in its Ginja (ginja.hpp).
#pragma once

#include <sonar/base/vector.hpp>
#include <sonar/kit/ninja/ninja.h>

#include <cstdint>

namespace sonar::ninja {

constexpr uint32_t node_limit = 0x10000;      // nodes in one tree
constexpr uint32_t chunk_limit = 1u << 20;    // chunks in one list, and draw chunks in one polygon list's run
constexpr uint32_t cp_entries = 126;          // the console's cache chunk table
constexpr uint32_t cp_slots = 256;            // what a cache chunk's 8-bit index reaches
constexpr uint32_t dp_depth_limit = 64;       // draw chunks inside draw chunks
constexpr uint32_t section_joint_limit = 256; // UINT8X4 joints, and a term's joint
constexpr uint32_t none = 0xFFFFFFFFu;
constexpr uint32_t hidden_by_several = 0xFFFFFFFEu; // a value whose chain has more than one hidden node's write

// The flags the compiles take.
constexpr uint32_t compile_flags = SL_NINJA_COMPILE_MOTION | SL_NINJA_COMPILE_MODEL | SL_NINJA_COMPILE_ALL_NODES;

// sl_ninja_compile_version: one more whenever a compile of the same tree would make another model (its data, key or
// counts), or the store (store.cpp) would write other bytes, so that the bytes of an earlier kit are compiled again.
constexpr uint32_t compile_version = 5; // 5: where in its lists each strip's state was read (sl_ninja_list_write)

// How a write read its matrix: as stored (correct), or a plain matrix read as a paired one (p) or the reverse (q).
enum class Layout : uint8_t { correct, p, q };

// A vertex chunk's type, which picks the record and its arithmetic.
enum class Kind : uint8_t { colour = 0x23, pos_normal = 0x29, pos_normal_colour = 0x2A, weighted = 0x2C };

// One write to a slot.
struct Term {
    uint32_t node = 0;
    uint32_t prev = none; // the term before it in its value's chain
    float weight = 1.0f;  // a weighted record's s16 / 256; 1 for the others
    float position[3] = {};
    float normal[3] = {};
    Kind kind = Kind::pos_normal;
    Layout layout = Layout::correct;
    bool add = false; // a weighted record whose status is not 0: it adds to the slot
};

// What a slot holds after a write: its chain of terms, last first. Value 0 is a slot never written.
struct Value {
    uint32_t last = none;
    uint32_t count = 0;
    uint32_t slot = 0;
    bool unwritten_base = false; // the chain's first term added to a slot never written
};

// The path a strip chunk takes through the console's draw.
enum class Path : uint8_t {
    plain,          // 0x40: positions and normals (draw_strip_list_pos_nrm)
    plain_env,      // 0x40 with the environment flag: texture coordinates from the normals (draw_strip_pos_normal)
    textured,       // 0x41 and 0x42: positions, normals and coordinates (draw_chunk_textured_strips)
    color_textured, // 0x41 and 0x42 after a colour list: positions, colours and coordinates
                    // (draw_chunk_color_tex_strips)
    env_uv,         // 0x41 and 0x42 with the environment flag: entry + 2's position and normal (draw_triangle_strips)
    ignored,        // another type: nothing drawn, its state kept
};

constexpr bool path_has_uv(Path p) { return p == Path::textured || p == Path::color_textured; }

// Strip bits: what the lists set before the strip, and what the lighting the draw last set leaves.
constexpr uint32_t strip_blend_set = 0x1;      // a blend or material chunk of this tree set the blend bits
constexpr uint32_t strip_material_set = 0x2;   // a material chunk of this tree gave the diffuse colour
constexpr uint32_t strip_material_chunk = 0x4; // a material chunk of this tree was read
constexpr uint32_t strip_has_vc = 0x8;         // the node's vertex list had a colour chunk
constexpr uint32_t strip_lit = 0x10;           // the lighting the draw last set is on
constexpr uint32_t strip_material_vtx = 0x20;  // the lighting the draw last set takes the material from the vertex
constexpr uint32_t strip_first = 0x40;         // the tree's first strip: every state changes
constexpr uint32_t strip_blend_dirty = 0x80;   // a blend or material chunk came since the last strip
constexpr uint32_t strip_cpu = 0x100;          // a section bit: summed by the CPU
constexpr uint32_t strip_no_normal = 0x200;    // a section bit: no normals drawn
// A strip a draw's uv offset moves (sl_ninja_uv_offset): a type 0x41 or 0x42 chunk without user words right after a
// type 8 texture chunk, the strips whose s and t a game's scroll steps in the model on the console.
constexpr uint32_t strip_uv_moves = 0x400;
// The texture chunk clamps s (t) and has its flip bit: the strip mirrors once an offset clears the clamp.
constexpr uint32_t strip_mirror_s = 0x800;
constexpr uint32_t strip_mirror_t = 0x1000;
// The bits a section's strips share.
constexpr uint32_t section_state_bits = strip_blend_set | strip_material_set | strip_material_chunk | strip_has_vc |
                                        strip_lit | strip_material_vtx | strip_cpu | strip_no_normal | strip_uv_moves |
                                        strip_mirror_s | strip_mirror_t;

// A strip chunk's texture coordinate unit: type 0x41's 1 / 256 of a texture, type 0x42's 1 / 4096.
constexpr float uv_scale(uint16_t wire) { return (wire & 0xFFu) == 0x41 ? 1.0f / 256.0f : 1.0f / 4096.0f; }

// A texture chunk's wrap with its clamp cleared, as scroll_chunk_plist_uvs clears it.
constexpr uint8_t unclamped(uint8_t wrap, bool mirror) { return wrap != 0 ? wrap : mirror ? uint8_t{2} : uint8_t{1}; }

// A strip whose normals the draw uses: lit, or a texture generated from them.
constexpr bool needs_normal(Path path, uint32_t bits) {
    return path != Path::color_textured && ((bits & strip_lit) || path == Path::plain_env || path == Path::env_uv);
}

struct Read {
    uint32_t value = 0;
    uint32_t colour = 0;       // the slot's colour word, 0xFFFFFFFF where it had none
    uint32_t colour_value = 0; // which colour write it was, 0 for none
    float s = 0.0f, t = 0.0f;
};

struct Run {
    uint32_t first_read = 0;
    uint32_t count = 0;
};

// Where in a model's polygon lists a chunk was read, which a write of the list reaches (sl_ninja_list_write): the
// list's owner, the first node that draws the model whose polygon list holds it (or the cached part a draw chunk
// runs), and the chunk header's byte offset from the start of that polygon list; none for no chunk.
struct Place {
    uint32_t list = none;
    uint32_t at = 0;
    bool operator==(const Place&) const = default;
};

struct Strip {
    uint32_t node = 0;
    uint16_t wire = 0; // the header as stored
    Path path = Path::ignored;
    uint16_t blend = 0;                             // the last blend bits, header & 0x3F00
    uint8_t material[4] = {0xFF, 0xFF, 0xFF, 0xFF}; // the diffuse colour, RGBA
    int32_t texture = -1;                           // the last texture chunk's index, -1 for none
    uint8_t wrap_s = 1, wrap_t = 1;                 // sl_gx_wrap
    uint32_t bits = 0;
    uint32_t first_run = 0, run_count = 0;
    int32_t section = -1;
    // The node whose polygon list holds the texture chunk, the node that cached the list for one a draw chunk runs;
    // none without a texture chunk. A write to that node's list reaches the strip.
    uint32_t texture_node = none;
    // The chunks a write of the lists reaches the strip through: its own header (none for a model's end), the material
    // chunk it took its diffuse colour from, the chunk that set its blend, and the texture chunk that set its texture;
    // and the material chunk's and the blend chunk's types, which say what follows their headers.
    Place header, material_at, blend_at, texture_at;
    uint8_t material_type = 0, blend_type = 0;
};

// One part of a vertex's sum, as core's terms take it (sl_mesh_term): its joint's transform of its own position and
// normal, times its weight.
struct Part {
    uint32_t joint = 0; // the model's joint: a node's, or the view joint
    float weight = 1.0f;
    float position[3] = {};
    float normal[3] = {};
};

struct Vertex {
    uint32_t value = 0;
    uint8_t colour[4] = {0xFF, 0xFF, 0xFF, 0xFF}; // RGBA
    float uv[2] = {};
    uint32_t first_part = 0, part_count = 0; // its parts in the model's, the vertices' end to end; none on the CPU
};

// A vertex one part of weight 1 draws: one joint's transform of one point.
inline bool rigid(const Part* parts, const Vertex& v) {
    return v.part_count == 1 && parts[v.first_part].weight == 1.0f;
}

struct Section {
    uint32_t node = 0;
    Path path = Path::plain;
    uint16_t wire = 0;
    uint16_t blend = 0;
    uint8_t material[4] = {};
    int32_t texture = -1;
    uint8_t wrap_s = 1, wrap_t = 1;
    uint32_t bits = 0;
    uint32_t texture_node = none; // as its strips'
    uint32_t first_strip = 0, strip_count = 0;
    uint32_t first_vertex = 0, vertex_count = 0;
    uint32_t first_index = 0, index_count = 0; // indices into the section's own vertices
    uint32_t first_joint = 0, joint_count = 0; // into joint_maps: the model's joints the section's parts name
    uint32_t mesh = 0;                         // its mesh in the model's: a CPU section's mesh 0
    uint32_t mesh_first = 0;                   // the first index in the mesh; a CPU section's degenerate triangle
};

// A GPU section with a vertex that is not rigid, which core's terms draw.
bool drawn_by_terms(const sl_ninja_model& model, const Section& section);

// The console's __cvt_fp2unsigned: a float to an unsigned word, as fctiwz and its fix-ups leave it.
uint32_t cvt_fp2unsigned(float value);

// Writes the matrix a write reads when the console's matrix is c.
void layout_matrix(const sl_mat34& c, Layout layout, sl_mat34& out);

// The value's position and normal as the console's cache holds them when node i's matrix is matrices[i]: its terms
// in order, from 0 for a slot never written. False for a value past the model's, or out of memory.
bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3],
              float normal[3]);
// The same, its chain of terms gathered in chain, which it reuses.
bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3], float normal[3],
              Vector<uint32_t>& chain);

// A morph's moves of a model's writes at a draw's weights (morph.cpp): write t's position and normal moved by the sum
// of weights[n] times key n's move, deltas[(n * term_count + t) * 6], position then normal; a moved normal made unit
// length again where it is not 0 under normalize.
struct TermMoves {
    const float* deltas = nullptr;
    const uint8_t* moved = nullptr; // per write: 1 where a key moves it
    uint32_t term_count = 0;
    const float* weights = nullptr;
    uint32_t weight_count = 0;
    bool normalize = false;
};
// The same, each write first moved by moves when it is not NULL.
bool evaluate(const sl_ninja_model& model, uint32_t value, const sl_mat34* matrices, float position[3], float normal[3],
              Vector<uint32_t>& chain, const TermMoves* moves);

// The inverse of an affine 3 x 4: false when its 3 x 3 has no finite inverse.
bool invert(const sl_mat34& a, sl_mat34& out);

// Makes a chunk model's core meshes and model from its sections, vertices, parts, indices and joint maps, as the
// compile and the store's read do, setting each section's mesh and mesh_first and listing the textures its strips
// bind: one mesh of the rigid sections' vertices, each by its part's joint, and one of the other GPU sections', each
// by its parts as terms; with the render module stopped, no mesh or model. False when out of memory.
bool make_chunk_mesh(sl_ninja_model& model);
// A chunk model's morph targets (morph.cpp): target by target, each of the model's parts' position delta, three
// floats, and so its normal delta.
struct MeshMorph {
    const float* positions = nullptr;
    const float* normals = nullptr; // NULL: normals not morphed
    uint32_t targets = 0;
    uint32_t flags = 0; // SL_MESH_MORPH_*
};
// Makes the core meshes, as make_chunk_mesh lays them out, into meshes, two at most, and their count, and the core
// model of a chunk model's sections, with morph's targets when it is not NULL, each rigid vertex its part's deltas and
// each term its part's; a mesh whose deltas are all 0 takes none. Writes each section's mesh and mesh_first to placed
// when it is not NULL, the model's sections end to end. With the render module stopped, no mesh or model. False when
// out of memory.
bool make_chunk_core(const sl_ninja_model& model, const MeshMorph* morph, sl_mesh* meshes, uint32_t& mesh_count,
                     sl_model& core, Section* placed);
// Sorts a model's texture indices and leaves each once.
void sort_textures(Vector<uint32_t>& indices);

// A compiled Ginja model's records, meshes and core model (ginja.hpp), which a Ginja compile hangs on its model.
struct Ginja;
// Releases it and its core resources; NULL is ignored.
void destroy_ginja(Ginja* ginja);
// Makes a Ginja model's core meshes, one per layout that has indices, and model from its layouts and sections, as the
// compile and the store's read do, listing the textures its records' parameters bind; with the render module stopped,
// no meshes or model. False when out of memory.
bool make_ginja_meshes(sl_ninja_model& model);

} // namespace sonar::ninja

struct sl_ninja_model {
    uint32_t flags = 0;
    uint64_t key = 0;
    sl_ninja_model_counts counts{};
    sonar::Vector<sl_ninja_model_node> nodes;
    sonar::Vector<uint32_t> textures; // the list indices its strips or records bind, each once, ascending
    uint32_t joint_count = 0;         // the core model's: the nodes', then the view joint
    uint32_t view_joint = sonar::ninja::none;
    sonar::Vector<sonar::ninja::Term> terms;
    sonar::Vector<sonar::ninja::Value> values;
    sonar::Vector<sonar::ninja::Strip> strips;
    sonar::Vector<sonar::ninja::Run> runs;   // emptied once the sections are made
    sonar::Vector<sonar::ninja::Read> reads; // emptied once the sections are made
    sonar::Vector<sonar::ninja::Section> sections;
    sonar::Vector<sonar::ninja::Vertex> vertices;
    sonar::Vector<sonar::ninja::Part> parts;
    sonar::Vector<uint32_t> indices;
    sonar::Vector<uint32_t> joint_maps;
    sonar::ninja::Strip end; // the state the lists leave: its blend, material, texture and wraps, and their set bits
    sl_mesh meshes[2] = {};  // the rigid sections' mesh, then the terms', or either alone
    uint32_t mesh_count = 0;
    sl_model model{};
    sonar::ninja::Ginja* ginja = nullptr; // a Ginja compile's, which uses none of the chunk fields but nodes

    sl_ninja_model() = default;
    sl_ninja_model(const sl_ninja_model&) = delete;
    sl_ninja_model& operator=(const sl_ninja_model&) = delete;
    ~sl_ninja_model();
};
