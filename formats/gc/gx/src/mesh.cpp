// SPDX-License-Identifier: GPL-3.0-or-later
// GX mesh building (mesh.h): each draw is triangulated against its own vertices, and each vertex an index uses is
// welded in through a map from the vertex's hash to its index.
#include <sonar/fmt/gx/mesh.h>

#include <sonar/hash.h>
#include <sonar/base/hash_map.hpp>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstring>

namespace {

// The bytes that make two vertices the same: every field, and none of the struct's trailing padding.
constexpr size_t vertex_bytes = offsetof(sl_gx_vertex, texture_matrix) + sizeof(sl_gx_vertex::texture_matrix);
static_assert(offsetof(sl_gx_vertex, color) == sizeof(float) * 28, "sl_gx_vertex has padding between its floats");
static_assert(offsetof(sl_gx_vertex, position_matrix) == offsetof(sl_gx_vertex, color) + 8 &&
                  offsetof(sl_gx_vertex, texture_matrix) == offsetof(sl_gx_vertex, position_matrix) + 1,
              "sl_gx_vertex has padding between its bytes");

constexpr uint32_t unwelded = UINT32_MAX;

uint64_t vertex_hash(const sl_gx_vertex& v) { return sl_hash_xxh3(&v, vertex_bytes, 0); }

bool same(const sl_gx_vertex& a, const sl_gx_vertex& b) { return std::memcmp(&a, &b, vertex_bytes) == 0; }

int primitive_class(sl_gx_primitive primitive) {
    switch (primitive) {
    case SL_GX_QUADS:
    case SL_GX_QUADS2:
    case SL_GX_TRIANGLES:
    case SL_GX_TRIANGLE_STRIP:
    case SL_GX_TRIANGLE_FAN: return SL_GX_MESH_TRIANGLES;
    case SL_GX_LINES:
    case SL_GX_LINE_STRIP: return SL_GX_MESH_LINES;
    case SL_GX_POINTS: return SL_GX_MESH_POINTS;
    }
    return -1;
}

} // namespace

struct sl_gx_mesh_builder {
    sonar::Vector<sl_gx_vertex> vertices;
    sonar::Vector<uint32_t> indices[SL_GX_MESH_PRIMITIVE_COUNT];
    // A vertex's hash to the first vertex with it. Vertices whose hash another vertex already has (a collision,
    // not a weld) are kept unwelded rather than chained: correct, and too rare to cost anything.
    sonar::HashMap<uint64_t, uint32_t> welds;
    uint32_t attributes = 0;
    uint32_t normals = 0;
    // Per draw: its triangulated indices, and each of its vertices' welded index.
    sonar::Vector<uint32_t> primitives;
    sonar::Vector<uint32_t> remap;

    // The welded index of the draw's vertex, or unwelded when out of memory.
    uint32_t weld(const sl_gx_vertex& v) {
        const uint64_t hash = vertex_hash(v);
        const uint32_t* existing = welds.find(hash);
        if (existing && same(vertices[*existing], v))
            return *existing;
        if (vertices.size() >= unwelded)
            return unwelded;
        const auto index = static_cast<uint32_t>(vertices.size());
        if (!vertices.push_back(v))
            return unwelded;
        if (!existing && !welds.insert(hash, index).value) {
            vertices.pop_back();
            return unwelded;
        }
        return index;
    }

    // Undoes a failed add: drops the vertices from first on, and their welds.
    void roll_back(size_t first, const size_t (&index_counts)[SL_GX_MESH_PRIMITIVE_COUNT]) {
        for (size_t i = first; i < vertices.size(); ++i) {
            const uint64_t hash = vertex_hash(vertices[i]);
            if (const uint32_t* index = welds.find(hash); index && *index == i)
                welds.erase(hash);
        }
        (void)vertices.resize(first);
        for (int p = 0; p < SL_GX_MESH_PRIMITIVE_COUNT; ++p)
            (void)indices[p].resize(index_counts[p]);
    }

    bool add(const sl_gx_draw& draw) {
        const int p = primitive_class(draw.primitive);
        if (p < 0 || (draw.vertex_count && !draw.vertices))
            return false;
        const uint32_t count = sl_gx_triangulate_count(draw.primitive, draw.vertex_count);
        if (!primitives.resize(count) || !remap.resize(draw.vertex_count))
            return false;
        for (uint32_t i = 0; i < draw.vertex_count; ++i)
            remap[i] = unwelded;
        if (count)
            sl_gx_triangulate(draw.primitive, draw.vertex_count, 0, primitives.data(), count);

        const size_t first = vertices.size();
        size_t index_counts[SL_GX_MESH_PRIMITIVE_COUNT];
        for (int q = 0; q < SL_GX_MESH_PRIMITIVE_COUNT; ++q)
            index_counts[q] = indices[q].size();
        sonar::Vector<uint32_t>& out = indices[p];
        if (out.size() + count > unwelded || !out.reserve(out.size() + count))
            return false;

        const uint32_t corners = p == SL_GX_MESH_TRIANGLES ? 3 : p == SL_GX_MESH_LINES ? 2 : 1;
        for (uint32_t k = 0; k < count; k += corners) {
            uint32_t welded[3];
            for (uint32_t c = 0; c < corners; ++c) {
                uint32_t& r = remap[primitives[k + c]];
                if (r == unwelded)
                    r = weld(draw.vertices[primitives[k + c]]);
                if (r == unwelded) {
                    roll_back(first, index_counts);
                    return false;
                }
                welded[c] = r;
            }
            if (corners == 3 && (welded[0] == welded[1] || welded[1] == welded[2] || welded[0] == welded[2]))
                continue;
            for (uint32_t c = 0; c < corners; ++c)
                (void)out.push_back(welded[c]); // reserved above
        }
        attributes |= draw.attributes;
        if (draw.normals > normals)
            normals = draw.normals;
        return true;
    }

    void clear() {
        vertices.clear();
        for (auto& list : indices)
            list.clear();
        welds.clear();
        attributes = 0;
        normals = 0;
    }
};

sl_gx_mesh_builder* sl_gx_mesh_builder_create(void) { return sonar::mem_new<sl_gx_mesh_builder>(); }

void sl_gx_mesh_builder_destroy(sl_gx_mesh_builder* builder) { sonar::mem_delete(builder); }

void sl_gx_mesh_builder_clear(sl_gx_mesh_builder* builder) {
    if (builder)
        builder->clear();
}

int sl_gx_mesh_builder_add(sl_gx_mesh_builder* builder, const sl_gx_draw* draw) {
    return builder && draw && builder->add(*draw) ? 1 : 0;
}

uint32_t sl_gx_mesh_builder_vertices(const sl_gx_mesh_builder* builder, const sl_gx_vertex** vertices) {
    if (vertices)
        *vertices = builder ? builder->vertices.data() : nullptr;
    return builder ? static_cast<uint32_t>(builder->vertices.size()) : 0;
}

uint32_t sl_gx_mesh_builder_indices(const sl_gx_mesh_builder* builder, sl_gx_mesh_primitive primitive,
                                    const uint32_t** indices) {
    const bool valid = builder && static_cast<uint32_t>(primitive) < SL_GX_MESH_PRIMITIVE_COUNT;
    if (indices)
        *indices = valid ? builder->indices[primitive].data() : nullptr;
    return valid ? static_cast<uint32_t>(builder->indices[primitive].size()) : 0;
}

uint32_t sl_gx_mesh_builder_attributes(const sl_gx_mesh_builder* builder, uint32_t* normals) {
    if (normals)
        *normals = builder ? builder->normals : 0;
    return builder ? builder->attributes : 0;
}
