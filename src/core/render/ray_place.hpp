// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
// Which draws the scene's rays see and where (M6 steps 17l.2 and 17l.3), found on the CPU apart from the GPU's objects
// (render/ray_scene.hpp), for unit tests: each draw's mask, which meshes are traced and how, the positions, skins and
// indices their builds read, and the instances of a present's top level.

#include "render/frame.hpp"
#include "render/lights.hpp"
#include "render/sink.hpp"

#include <sonar/base/vector.hpp>
#include <sonar/dev/render.h>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// How a draw's material covers what is behind it. A cut-out keeps its fragments by an alpha test or cutoff
// (render/ray_cutouts.hpp): cutout where its alpha varies over it, so rays test each hit by its alpha there; whole
// where every hit passes as its constant alpha does; unseen where none does, or its alpha is not followed.
enum class RayCover : uint8_t { opaque, cutout, cutout_whole, cutout_unseen, blended };
inline bool ray_cutout(RayCover c) {
    return c == RayCover::cutout || c == RayCover::cutout_whole || c == RayCover::cutout_unseen;
}

// The ray mask of a draw of class cls whose material covers so (SL_RAY_MASK_*): its kind's bit, so a query names the
// kinds it hits by their union. Blended SL_DRAW_CLASS_EFFECT draws (searchlights, holograms, glowing beams, spells)
// take SL_RAY_MASK_BLENDED so reflections see them without casting or occluding shadows; 0 for opaque/cutout effects
// and the classes rays never see (the sky, blob shadows and the HUD). An opaque or cut-out draw whose class casts
// shadows is given SL_RAY_MASK_CASTS_SHADOWS too, and one that occludes (DrawClass::occludes) or casts
// SL_RAY_MASK_OCCLUDES, unless it is an unseen cut-out or a layer (DrawClass::layer, place_ray_draws).
uint8_t ray_mask(uint32_t cls, RayCover cover);

// A traceable mesh's positions as builds read them: vertex_count of three floats, then with indices index_count of
// 32 bits from index_offset. With indices the last vertex is inactive, all NaN, and stands for each index past the
// mesh's vertices; a position that is not finite is inactive too, so its triangles are never hit.
struct RayPositions {
    uint32_t vertex_count = 0;
    uint32_t index_count = 0; // 0: none, the vertices are the triangles three by three
    uint32_t index_offset = 0;
};

// How rays see a retained mesh's ranges. Rigid: triangles placed by their draw's first transform, of a position the
// shapes read, with no weights, every joint 0 and no morph targets. Skinned: triangles with joints past the first or
// weights, and that position, or with terms, or with morph targets, each vertex taken to world space at each present
// by the transforms its joints, weights or terms name, as the mesh's vertex shader takes it, from its positions as the
// present morphs them (RayMorph). None: not triangles, empty, or without such a position or terms.
enum class RayKind : uint8_t { none, rigid, skinned };
RayKind ray_kind(const Mesh& mesh);
// A mesh as placement sees it: how rays see its ranges, and its elements, indices or vertices without them.
struct RayMesh {
    RayKind kind = RayKind::none;
    uint32_t elements = 0;
};
// Whether a mesh is rigid as ray_kind finds it.
bool ray_traceable(const Mesh& mesh);

// A traceable mesh's positions and indices, as RayPositions lays them out, into out. False when the mesh is not
// traceable, its data is NULL, or out of memory.
bool ray_positions(const Mesh& mesh, const void* vertices, const void* indices, Vector<uint8_t>& out,
                   RayPositions& layout);

// A skinned mesh's skin as the skinning shader reads it (rays_skin.comp.glsl), in words: vertex_count + 1 starts, each
// vertex's first term and the next's; then from terms_at the terms, five words each: the joint, the weight's bits and
// the position the joint's transform takes. With indices, index_count of 32 bits follow from index_offset, in bytes,
// one past the mesh's vertices naming the vertex the shader adds past them, all NaN. A joint alone is a term of weight
// 1, a vertex without joints (a rigid mesh with morph targets) joint 0's, each joint of nonzero weight of a weighted
// vertex a term of its weight, and a mesh's terms are as given; a position that is not finite, or a joint's position
// that cannot be read, is all NaN, so the vertex's triangles are never hit. terms: the mesh's terms are the skin's, one
// for one, so a morph's elements are its terms (RayMorph); else its vertices.
struct RaySkin {
    uint32_t vertex_count = 0; // the mesh's; the shader writes one more
    uint32_t term_count = 0;
    uint32_t terms_at = 0;
    uint32_t index_count = 0; // 0: none, the vertices are the triangles three by three
    uint32_t index_offset = 0;
    bool terms = false;
};

// A skinned mesh's skin and indices, as RaySkin lays them out, into out: from its vertices' joints, weights and
// positions, or from term_starts and terms with terms. False when the mesh is not skinned, the data it needs is NULL,
// its terms' starts are out of order, or out of memory.
bool ray_skin(const Mesh& mesh, const void* vertices, const void* indices, const uint32_t* term_starts,
              const sl_mesh_term* terms, Vector<uint8_t>& out, RaySkin& layout);

// Where a skinned draw's mesh is morphed at a present (the sink's morphs of its frame, morph.comp), in words of the
// frame's morphed buffer: its first element at at, the next stride words on, each element's position at word
// position of it; its elements its terms where its skin's are (RaySkin::terms), else its vertices. at none: the draw
// is not morphed, and its terms take their positions as given.
struct RayMorph {
    static constexpr uint32_t none = 0xFFFFFFFFu;
    uint32_t at = none;
    uint32_t stride = 0;
    uint32_t position = 0;
};

// One instance of a present's top level: a draw of a traced mesh's range, placed.
struct RayDraw {
    float transform[3][4]; // its first transform as the present blends it, rows; a skinned draw's is identity
    uint32_t draw;         // its index in the current frame
    uint32_t mesh;         // its mesh's handle
    uint32_t first;        // its range, in the mesh's elements: indices, or vertices without them
    uint32_t count;
    // A skinned draw's transforms' handles, as its joints name them, at handle_first in place_ray_draws' handles;
    // handle_count 0 for a rigid draw.
    uint32_t handle_first;
    uint32_t handle_count;
    uint8_t mask; // ray_mask, with SL_RAY_MASK_CASTS_SHADOWS where it casts and SL_RAY_MASK_OCCLUDES where it occludes
    RayCover cover;
    RayMorph morph; // a skinned draw's, set by the sink after placing
};

// The current frame's draws rays see at a present: each draw the sink drew of a traced mesh (traced(handle), its
// RayMesh) in a view of the world from the main camera (lights_view) with a mask. A rigid draw is placed by its first
// transform blended from previous as the presenter blends it, or as the resolved frame holds it when pairing is null
// (presented_world); a skinned draw's transforms' handles are added to handles, and the skinning shader takes its
// vertices to world space by them as the present blends them. cover(desc) gives its material's cover. A range of
// count 0 reaches the mesh's last element, as the sink draws it. A range of fewer than three elements, or not a
// multiple of three, and a skinned draw without transforms are left out. False when out of memory.
template <class Traced, class Cover>
bool place_ray_draws(const sl_resolved_frame& frame, const Frame& current, const Frame* previous,
                     const Pairing* pairing, Traced&& traced, Cover&& cover, Vector<RayDraw>& out,
                     Vector<uint32_t>& handles) {
    out.clear();
    handles.clear();
    for (uint32_t d = 0; d < current.draw_count; ++d) {
        if (d >= current.draw_ok.size() || !current.draw_ok[d])
            continue;
        const sl_resolved_draw& draw = current.draws[d];
        const sl_draw_desc& desc = draw.desc;
        const uint32_t v = draw.view.id - 1;
        if (v >= current.view_count || !lights_view(current.views[v]))
            continue;
        const RayMesh mesh = traced(desc.mesh.id);
        const RayKind kind = mesh.kind;
        if (kind == RayKind::none || (kind == RayKind::skinned && (!desc.xform_count || !desc.xforms)))
            continue;
        const uint32_t first = desc.range.first;
        const uint32_t count =
            desc.range.count ? desc.range.count : (first < mesh.elements ? mesh.elements - first : 0u);
        if (count < 3 || count % 3 != 0)
            continue;
        const auto cls =
            d < current.classes.size() ? uint32_t{current.classes[d].cls} : static_cast<uint32_t>(desc.cls);
        const RayCover covered = cover(desc);
        uint8_t mask = ray_mask(cls, covered);
        if (!mask)
            continue;
        // An opaque caster's shadow is traced (SL_SHADOWS_RAYS), and a cut-out's where its alpha passes; a blended
        // one's would be its whole triangles'.
        // The added lights' rays stop at it where it occludes, as they do at every caster. A layer laid on a surface
        // (DrawClass::layer) does neither: the surface under it stops them.
        if ((covered == RayCover::opaque || covered == RayCover::cutout || covered == RayCover::cutout_whole) &&
            d < current.classes.size() && !current.classes[d].layer) {
            const DrawClass& c = current.classes[d];
            if (c.flags & SL_DRAW_CASTS_SHADOWS) {
                mask = static_cast<uint8_t>(mask | SL_RAY_MASK_CASTS_SHADOWS);
                if (cls == SL_DRAW_CLASS_CHARACTER || c.sky_casts)
                    mask = static_cast<uint8_t>(mask | SL_RAY_MASK_CHARACTER);
            }
            // Local added-light occlusion stays on world/architectural geometry so walls, floors, ceilings, and
            // counters stop light bleed without low floor strips or held weapons casting stretched secondary
            // character shadows on top of the scene's key shadow.
            if (c.occludes && cls != SL_DRAW_CLASS_CHARACTER)
                mask = static_cast<uint8_t>(mask | SL_RAY_MASK_OCCLUDES);
        }
        RayDraw* r = out.emplace_back();
        if (!r)
            return false;
        r->handle_first = 0;
        r->handle_count = 0;
        if (kind == RayKind::skinned) {
            r->handle_first = static_cast<uint32_t>(handles.size());
            r->handle_count = desc.xform_count;
            for (uint32_t x = 0; x < desc.xform_count; ++x)
                if (!handles.push_back(desc.xforms[x].id))
                    return false;
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    r->transform[i][j] = i == j ? 1.0f : 0.0f;
        } else {
            const uint32_t xform =
                desc.xform_count && desc.xforms && desc.xforms[0].id >= 1 ? desc.xforms[0].id - 1 : UINT32_MAX;
            const Mat34 world = presented_world(frame, current, previous, pairing, xform);
            for (int i = 0; i < 3; ++i)
                for (int j = 0; j < 4; ++j)
                    r->transform[i][j] = world.m[i][j];
        }
        r->draw = d;
        r->mesh = desc.mesh.id;
        r->first = first;
        r->count = count;
        r->mask = mask;
        r->cover = covered;
        r->morph = RayMorph{};
    }
    return true;
}

} // namespace sonar::render
