// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Which draws the scene's rays see and where (M6 step 17l.2), found on the CPU apart from the GPU's objects
// (render/ray_scene.hpp), for unit tests: each draw's mask, which meshes are traced, the positions and indices their
// builds read, and the instances of a present's top level.

#include "render/frame.hpp"
#include "render/lights.hpp"
#include "render/sink.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// How a draw's material covers what is behind it.
enum class RayCover : uint8_t { opaque, cutout, blended };

// The ray mask of a draw of class cls whose material covers so (SL_RAY_MASK_*): one bit, so a query names the kinds
// it hits by their union. 0 for the classes rays never see: the sky, effects, blob shadows and the HUD.
uint8_t ray_mask(uint32_t cls, RayCover cover);

// A traceable mesh's positions as builds read them: vertex_count of three floats, then with indices index_count of
// 32 bits from index_offset. With indices the last vertex is inactive, all NaN, and stands for each index past the
// mesh's vertices; a position that is not finite is inactive too, so its triangles are never hit.
struct RayPositions {
    uint32_t vertex_count = 0;
    uint32_t index_count = 0; // 0: none, the vertices are the triangles three by three
    uint32_t index_offset = 0;
};

// Whether rays see a retained mesh's ranges: triangles placed by one transform, of a position the shapes read, with
// no joints, weights, terms or morph targets, whose vertices move on the GPU (17l.3).
bool ray_traceable(const Mesh& mesh);

// A traceable mesh's positions and indices, as RayPositions lays them out, into out. False when the mesh is not
// traceable, its data is NULL, or out of memory.
bool ray_positions(const Mesh& mesh, const void* vertices, const void* indices, Vector<uint8_t>& out,
                   RayPositions& layout);

// One instance of a present's top level: a draw of a traced mesh's range, placed.
struct RayDraw {
    float transform[3][4]; // its first transform as the present blends it, rows
    uint32_t draw;         // its index in the current frame
    uint32_t mesh;         // its mesh's handle
    uint32_t first;        // its range, in the mesh's elements: indices, or vertices without them
    uint32_t count;
    uint8_t mask; // ray_mask
};

// The current frame's draws rays see at a present: each draw the sink drew of a traced mesh (traced(handle)) in a
// view of the world from the main camera (lights_view) with a mask, by its first transform blended from previous as
// the presenter blends it, or as the resolved frame holds it when pairing is null (presented_world). cover(desc)
// gives its material's cover. A range of fewer than three elements, or not a multiple of three, is left out. False
// when out of memory.
template <class Traced, class Cover>
bool place_ray_draws(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                     const Pairing* pairing, Traced&& traced, Cover&& cover, Vector<RayDraw>& out) {
    out.clear();
    for (uint32_t d = 0; d < current.draw_count; ++d) {
        if (d >= current.draw_ok.size() || !current.draw_ok[d])
            continue;
        const sl_resolved_draw& draw = current.draws[d];
        const sl_draw_desc& desc = draw.desc;
        const uint32_t v = draw.view.id - 1;
        if (v >= current.view_count || !lights_view(current.views[v]) || !traced(desc.mesh.id))
            continue;
        if (desc.range.count < 3 || desc.range.count % 3 != 0)
            continue;
        const auto cls =
            d < current.classes.size() ? uint32_t{current.classes[d].cls} : static_cast<uint32_t>(desc.cls);
        const uint8_t mask = ray_mask(cls, cover(desc));
        if (!mask)
            continue;
        const uint32_t xform =
            desc.xform_count && desc.xforms && desc.xforms[0].id >= 1 ? desc.xforms[0].id - 1 : UINT32_MAX;
        const Mat34 world = presented_world(frame, current, previous, pairing, xform);
        RayDraw* r = out.emplace_back();
        if (!r)
            return false;
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 4; ++j)
                r->transform[i][j] = world.m[i][j];
        r->draw = d;
        r->mesh = desc.mesh.id;
        r->first = desc.range.first;
        r->count = desc.range.count;
        r->mask = mask;
    }
    return true;
}

} // namespace sonar::render
