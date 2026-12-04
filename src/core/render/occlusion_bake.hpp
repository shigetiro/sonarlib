// SPDX-License-Identifier: GPL-3.0-or-later
// The still world's ambient occlusion, baked on the CPU: its triangles in world space in a bounding volume hierarchy,
// and each vertex's share of the open sky over its triangles, from rays cast over their surfaces.
//
// A vertex's occlusion is the mean of the occlusion at points spread over its triangles, each point's weighted by its
// share of the vertex (its barycentric weight): the value that, interpolated across the triangles as a vertex color
// is, comes nearest the occlusion over their surface, so that a large triangle with one corner in a crease is not
// darkened all over by it. A point's occlusion is the mean over rays cast from it into the hemisphere its side of the
// triangle faces, cosine-weighted, of 1 - t / radius for a ray that hits a triangle at a distance t within the radius;
// a triangle sampled on both sides takes, at each point, the side less occluded. Points and rays follow fixed
// sequences, so that a bake of the same triangles gives the same values.
//
// Threads: any; a scene is read by any number of bakes at once once built.
#pragma once

#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::render {

// Triangles in world space, as nine floats each, in a bounding volume hierarchy for rays.
class OcclusionScene {
  public:
    // Builds the hierarchy over count triangles. False when out of memory; a scene of no triangles is hit by none.
    [[nodiscard]] bool build(const float* triangles, uint32_t count);
    // The distance to the nearest triangle a ray from o along the unit direction d hits before tmax, or tmax.
    float nearest(const float (&o)[3], const float (&d)[3], float tmax) const;
    uint32_t triangle_count() const { return static_cast<uint32_t>(triangles_.size() / 9); }

  private:
    struct Node {
        float lo[3];
        uint32_t first; // a leaf's first triangle, or an inner node's first child; the second is the next node
        float hi[3];
        uint32_t count; // a leaf's triangles; 0 for an inner node
    };
    Vector<Node> nodes_;
    Vector<float> triangles_; // each a vertex and its two edges from it, in the leaves' order
};

// How a bake samples.
struct OcclusionBake {
    float radius = 15.0f;      // world units: the farthest a ray finds what occludes
    uint32_t rays = 32;        // a point's rays, each side
    float spacing = 5.0f;      // world units between a triangle's points
    uint32_t most_points = 64; // a triangle's points at most
    float lift = 0.25f;        // world units a point's rays start above its triangle, past a decal laid on it
};

// The sides of a triangle a bake samples: the side its winding faces (its front, counter-clockwise), the other, or
// both.
enum OcclusionSide : uint8_t { occlusion_front = 1, occlusion_back = 2, occlusion_both = 3 };

// What a bake did, for measures.
struct OcclusionStats {
    uint64_t points = 0;
    uint64_t rays = 0;
    // Over the points, by area: the occlusion's sum and sum of squares, and the squared differences between each
    // point's occlusion and its vertices' interpolated; for the share of the occlusion's variance the vertices hold.
    double area = 0.0, sum = 0.0, sum_squares = 0.0, residual = 0.0;
    double occluded_area = 0.0; // the points' area occluded more than a tenth
};

// Each vertex's openness, 1 - its occlusion, 0 to 1, into out (vertex_count floats): of positions (three floats a
// vertex, world space) and triangle_count triangles of three vertex indices each and their sides, against the scene,
// which holds them and what lies around them. A vertex of no triangle with an area is 1. stats, when given, adds the
// measures of this bake. False when out of memory.
[[nodiscard]] bool bake_occlusion(const OcclusionScene& scene, const float* positions, uint32_t vertex_count,
                                  const uint32_t* triangles, const uint8_t* sides, uint32_t triangle_count,
                                  const OcclusionBake& how, float* out, OcclusionStats* stats = nullptr);

} // namespace sonar::render
