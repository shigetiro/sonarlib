// The null render sink (rendering.md, Null render sink): no GPU device. It checks each submitted frame, logs the
// first problems it finds and counts all of them, and can hash the frame.
//
// Checks, per frame:
//   - every draw's mesh, material and textures are alive and were not released before the frame began;
//   - every texture binding's sampler has known wrap modes and filters, and finite levels and bias;
//   - every draw's range lies inside its mesh, and is not empty;
//   - every view renders to SL_TARGET_MAIN, with a viewport of no negative size;
//   - every transform and camera holds finite values;
//   - owners balance: no sl_owner_end without a begin, none left open, none nested past max_owner_depth;
//   - no transform id appears twice.
//
// The hash (hash_frame) covers what the game recorded, in recording order: counts, then views, transforms, draws
// with their texture bindings and combiner parameters, snaps and forgets. Each value is written little-endian at its
// own size, floats by their bits (decisions.md D27), handles by their ids, and nothing else: no padding, no pointers,
// no serials. The same frame hashes the same on every host.
#pragma once

#include "render/sink.hpp"

#include <sonar/base/hash.h>
#include <sonar/base/memory.hpp>

#include <cstdint>

namespace sonar::render {

class NullSink final : public RenderSink {
  public:
    explicit NullSink(bool hash) : hash_(hash) {}

    void destroy() override { mem_delete(this); }
    void mesh_created(uint32_t, const Mesh&, const void*, const void*) override {}
    void mesh_destroyed(uint32_t) override {}
    void material_created(uint32_t, const Material&) override {}
    void material_destroyed(uint32_t) override {}
    void texture_created(uint32_t, const Texture&, const void*) override {}
    void texture_destroyed(uint32_t) override {}
    void submitted(Frame& frame, const Resources& resources) override;
    void present(const sl_resolved_frame&, const Frame&) override {}

  private:
    bool hash_;
    uint32_t logged_frames_ = 0; // frames whose problems were logged
    sl_hash_state state_;
};

// The frame's hash, as above, using `state` as scratch. Game thread.
uint64_t hash_frame(const Frame& frame, sl_hash_state& state);

} // namespace sonar::render
