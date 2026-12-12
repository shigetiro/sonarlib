// SPDX-License-Identifier: GPL-3.0-or-later
// A compiled Ginja model (sl_ninja_compile_ginja). Each of the console's draws that runs other records is a run,
// followed once as data: both lists or the primary, the secondary alone, and the shadow pass's primary. Each record a
// run reaches is a visit: the material state its parameters and those of the records before it in the run left (a
// snapshot of Ginja's cache, of which the GX state the parameters set is a function), and the sections its display
// list drew under the vertex state they and the models' arrays set. A section is the triangles of one record's draws
// with one set of attributes, welded in the space of its node: one core model section, of the mesh of that set.
#pragma once

#include "compile.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/kit/ninja/ninja.h>

#include <cstdint>

namespace sonar::ninja {

// The runs, each the records one of the console's draws runs.
enum class GinjaRun : uint8_t {
    both,      // SL_NINJA_LISTS_PRIMARY, alone or with the secondary: each model's primary, then its secondary records
    secondary, // SL_NINJA_LISTS_SECONDARY alone: each model's secondary records
    shadow,    // SL_NINJA_GINJA_SHADOW with SL_NINJA_LISTS_PRIMARY: each model's primary records
};
constexpr uint32_t ginja_runs = 3;

// The attribute sets a section's mesh has: normals none, one or three (binormals and tangents), color 0 or not,
// texture coordinates 0 or not, numbered normals * 4 + color * 2 + coordinates.
constexpr uint32_t ginja_layouts = 12;

// A layout's vertex in its mesh: the position, the normals, color 0's 4 bytes, texture coordinates 0, all floats but
// the color.
constexpr uint32_t ginja_normal_bytes(uint32_t layout) { return layout / 4 == 2 ? 36u : layout / 4 == 1 ? 12u : 0u; }
constexpr uint32_t ginja_stride(uint32_t layout) {
    return 12u + ginja_normal_bytes(layout) + ((layout & 2) ? 4u : 0u) + ((layout & 1) ? 8u : 0u);
}
// The color's offset in it, when the layout has one.
constexpr uint32_t ginja_color_offset(uint32_t layout) { return 12u + ginja_normal_bytes(layout); }

// Snapshot::set bits: a parameter of the kind ran in the run before the record's draw, its own included.
constexpr uint8_t snapshot_counts = 0x1;   // kind 2: the channel, generator and stage counts, and the channels
constexpr uint8_t snapshot_blend = 0x2;    // kind 4: the blend word
constexpr uint8_t snapshot_material = 0x4; // kind 5: the material colour
constexpr uint8_t snapshot_texture = 0x8;  // kind 8: a texture

// What Ginja's cache and the GX state its handlers set hold where a record's display list is called. Every handler
// sets GX from its word alone (and the draw's flags), so the last word of each kind is the state; a word the console
// would misread is not taken.
struct Snapshot {
    uint32_t counts = 0;      // the last kind 2 word: channels f & 3, generators (f >> 4) & 0xF, stages (f >> 16) & 0xF
    uint32_t blend = 0;       // the last kind 4 word, as stored
    uint32_t material = 0;    // the last kind 5 word, RGBA
    uint32_t texture = 0;     // the last kind 8 word: the cache's texture
    uint32_t stages[16] = {}; // per TEV stage, the last kind 9 word that set it
    uint32_t texgens[8] = {}; // per texture coordinate, the last kind 10 word that set it
    uint32_t maps[4] = {};    // per texture map, the last kind 8 word that bound it
    // Per texture map, the record whose kind 8 parameter it holds, the last the run met for the map, one Ginja's cache
    // passed over as equal too: the first node that draws its model, and its list << 16 | its index in the list. A
    // write to that record's texture parameters is what the map draws with (sl_ninja_texture_write).
    uint32_t map_node[4] = {};
    uint32_t map_record[4] = {};
    uint16_t stage_set = 0; // bit n: stages[n] was set
    uint8_t texgen_set = 0; // bit n: texgens[n] was set
    uint8_t map_set = 0;    // bit n: maps[n] was set
    uint8_t set = 0;        // snapshot_*
    uint8_t reserved[3] = {};

    bool operator==(const Snapshot&) const = default;
};

constexpr uint8_t uv_fixed = 0xFF;

// A record its run reached, in the run's order.
struct Visit {
    uint32_t node = 0;
    uint32_t snapshot = 0; // into Ginja::snapshots
    uint32_t first = 0;    // into Ginja::visit_sections: its sections, the core model's
    uint32_t count = 0;
    uint8_t list = 0; // 0 the primary, 1 the secondary
    // What a write of texture coordinates moves (scroll_ginja_mesh_uvs): the fraction bits of the coordinates 0 the
    // record reads by index as 16-bit pairs, and their array's number among those the model's records so read;
    // uv_fixed and none for other coordinates, which no write the kit draws reaches.
    uint8_t uv_frac = uv_fixed;
    uint8_t reserved[2] = {};
    uint32_t uv_array = none;
};

// An array a model lists as texture coordinates 0 or 1, which a write to that model steps: once for each time the
// model lists it.
struct NodeUv {
    uint32_t node = 0;  // the first node that draws the model
    uint32_t array = 0; // a Visit::uv_array
};

// A core model section.
struct GinjaSection {
    uint32_t node = 0;
    uint32_t record = 0; // list << 16 | the record's index in it: with node, the draw order
    uint32_t layout = 0;
    uint32_t first_index = 0; // in its layout's mesh
    uint32_t index_count = 0;
};

struct GinjaLayouts {
    Vector<uint8_t> layout_vertices[ginja_layouts];
    Vector<uint32_t> layout_indices[ginja_layouts];
};

struct Ginja {
    Vector<Snapshot> snapshots;
    Vector<Visit> visits[ginja_runs];
    Vector<uint32_t> visit_sections;
    Vector<GinjaSection> sections;
    Vector<uint32_t> node_ids; // node_ids[i] = i: each section's one joint
    Vector<NodeUv> node_uvs;   // in the nodes' order
    uint32_t uv_arrays = 0;    // the arrays Visit::uv_array numbers
    // Per layout, empty for one no section draws with: its mesh's vertices as the mesh holds them, ginja_stride bytes
    // each, and its triangles' indices into them. Held in a separate allocation so low-RAM consoles can drop all 24
    // Vectors (~288 B/model) immediately after core meshes are uploaded.
    GinjaLayouts* layouts = nullptr;
    sl_mesh meshes[ginja_layouts] = {};
    uint32_t mesh_count = 0;
    sl_model model{};
};

// The kind 2 word's counts as GX can take them: at most 2 channels, 8 generators and at least one stage.
constexpr bool counts_valid(uint32_t word) {
    return (word & 3) != 3 && ((word >> 4) & 0xF) <= 8 && ((word >> 16) & 0xF) != 0;
}

// The GX texture generator source of a kind 10 word, GXTexGenSrc: POS 0, NRM 1, BINRM 2, TANGENT 3, TEX0 to TEX7 4
// to 11, TEXCOORD0 to TEXCOORD6 12 to 18, COLOR0 19, COLOR1 20.
constexpr uint32_t texgen_func(uint32_t word) { return (word >> 12) & 0xF; }
constexpr uint32_t texgen_source(uint32_t word) { return (word >> 4) & 0xFF; }

// A kind 10 word GXSetTexCoordGen2 takes as it is meant: a coordinate GX has, a matrix the table has, and a source
// the function reads; an emboss (functions 2 to 9) reads an earlier coordinate.
constexpr bool texgen_valid(uint32_t word) {
    const uint32_t coord = (word >> 16) & 0xF;
    const uint32_t func = texgen_func(word);
    const uint32_t src = texgen_source(word);
    if (coord >= 8 || (word & 0xF) > 10)
        return false;
    if (func >= 2 && func <= 9)
        return src >= 12 && src <= 18 && src - 12 < coord;
    return src <= 11 || src == 19 || src == 20;
}

} // namespace sonar::ninja
