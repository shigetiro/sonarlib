// Normals made for a mesh the game draws without them (rendering.md, Classic materials, Made normals; step 17i).
//
// A vertex's own normal is the sum of its triangles' normals, each weighted by its angle at the vertex. It then adds
// the own normals of the other vertices at its exact position that lie within 60 degrees of its own, and is
// normalized: a mesh split at a crease, as GameCube meshes are where their normals or colors change, keeps the
// crease, and a seam of texture coordinates is smoothed. A skinned mesh's are in its bind pose.
//
// Threads: any; it keeps no state.
#pragma once

#include "render/sink.hpp"

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::render {

// Most vertices at one position whose own normals are compared with each other; past it, a degenerate mesh, each
// keeps its own.
constexpr uint32_t made_normals_most_shared = 4096;

// The made normals of a mesh of triangles, three floats a vertex in out, each of length 1, or 0 for a vertex of no
// triangle with an area. False, with out empty, for a mesh of lines, points or particles, without vertices or a
// position it can read (FLOAT2 to FLOAT4, SNORM16X2 or SNORM16X4), or when memory runs out. Indices past the
// vertices, and a last triangle left short, are passed by.
[[nodiscard]] bool make_normals(const Mesh& mesh, const void* vertices, const void* indices, Vector<float>& out);

} // namespace sonar::render
