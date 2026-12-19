// SPDX-License-Identifier: GPL-3.0-or-later
// The null render sink: no GPU device. It checks each submitted frame, logs the first problems it finds and counts all
// of them, and can hash the frame.
//
// Checks, per frame:
//   - every draw's mesh, material and textures are alive and were not released before the frame began, or its mesh
//     is one of the frame's own;
//   - every texture binding's sampler has known wrap modes and filters, and finite levels and bias;
//   - every draw's range lies inside its mesh, and is not empty;
//   - every draw of a mesh with joints has more transforms than the mesh's highest joint;
//   - every view renders to SL_TARGET_MAIN, with a viewport of no negative size;
//   - every copy's texture is alive, a copy target and large enough, and its source lies inside the main target,
//     at least 2 x 2 for a half copy, and has finite clear values;
//   - every transform and camera holds finite values;
//   - owners balance: no sl_owner_end without a begin, none left open, none nested past max_owner_depth;
//   - no transform id, and no frame mesh id, appears twice.
//
// The hash (hash_frame) covers what the game recorded, in recording order: counts, then views, transforms, draws with
// their texture bindings and combiner parameters, copies, frame meshes with their vertices' attribute values and their
// indices, snaps and forgets; then, each only in a frame that has them, so that a frame's hash does not depend on what
// it does not use, the draws' instances, the normal matrices, and the owner snaps (sl_owner_snap), their count and
// their sorted owners. Each value is written little-endian at its own size, floats by their bits, handles by their ids,
// and nothing else: no padding, no pointers, no serials. The same frame hashes the same on every host.
#pragma once

#include "render/sink.hpp"

#include <sonar/dev/render.h>
#include <sonar/hash.h>
#include <sonar/base/memory.hpp>

#include <cstdint>

namespace sonar::render {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier: holds alignas(64) sl_hash_state
#endif
class NullSink final : public RenderSink {
  public:
    // The main target is width x height pixels.
    NullSink(bool hash, uint32_t width, uint32_t height) : hash_(hash), width_(width), height_(height) {}

    void destroy() override { mem_delete(this); }
    void mesh_created(uint32_t, const Mesh&, const void*, const void*, const uint32_t*, const sl_mesh_term*,
                      const float*, const float*) override {}
    void mesh_destroyed(uint32_t) override {}
    void material_created(uint32_t, const Material&) override {}
    void material_destroyed(uint32_t) override {}
    void texture_created(uint32_t, const Texture&, const void*) override {}
    void texture_destroyed(uint32_t) override {}
    void submitted(Frame& frame, const Resources& resources) override;
    void present(const sl_resolved_frame&, const Frame&, const Frame*, const Pairing*) override {}

  private:
    bool hash_;
    uint32_t width_, height_;
    uint32_t logged_frames_ = 0; // frames whose problems were logged
    sl_hash_state state_;
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

// The frame's hash, as above, using `state` as scratch. Game thread.
uint64_t hash_frame(const Frame& frame, sl_hash_state& state);

} // namespace sonar::render
