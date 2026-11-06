// emu64's recorder (rendering.md, Retained models): the replay's visitor, which records each task's events into a
// frame as instances, transforms, normal matrices, lights, views and frame meshes. Everything is recorded in world
// space under a view whose camera is emu64's position matrix, V, so that core's view-space values are GX's, and the
// recorder gives every id itself, from the owner markers the frame's own lists hold. Game thread.
#pragma once

#include "replay.hpp"

#include <sonar/base/hash_map.hpp>
#include <sonar/base/math.h>
#include <sonar/base/vector.hpp>
#include <sonar/emu64/material.h>
#include <sonar/emu64/texture.h>
#include <sonar/render.h>

#include <cstdint>
#include <cstring>

namespace sonar::emu64 {

struct RecordCounts {
    uint32_t views_over = 0;     // a view past max_views, whose draws are dropped
    uint32_t stray_closes = 0;   // an owner close with none open
    uint32_t open_owners = 0;    // owners finish() closed
    uint32_t singular_views = 0; // a V that cannot be inverted, replaced by the identity
    uint32_t empty_tiles = 0;    // a G_TEXRECT whose tile has a width or height of 0
    uint32_t refused = 0;        // a zero handle or a refusal from core
    uint32_t instances = 0;      // instances core took
};

// A joint's key: its capture's address and matrices, and V, by their bits, which sonar::Hash hashes as bytes.
struct JointKey {
    uintptr_t address;
    uint32_t bits[36];
};

bool operator==(const JointKey& a, const JointKey& b);

class Recorder final : public Visitor {
  public:
    // On a frame being recorded and the textures the replay's materials set up, which outlive it.
    Recorder(sl_frame* frame, sl_emu64_textures* textures);
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    void instance(const Replay& replay, const Instance& instance) override;
    void cpu_draw(const Replay& replay, const CpuDraw& draw) override;
    void rect(const Replay& replay, const Rect& rect) override;
    void view(const Replay& replay) override;
    void owner(const Replay& replay, uint64_t owner) override;

    // The copy clear (sl_emu64_set_clear): the first view this task adds clears colour and depth to these.
    void set_clear(const sl_vec4& color, float depth);
    // Closes the owners left open, each counted in open_owners.
    void finish();
    const RecordCounts& counts() const { return counts_; }

  private:
    // The frame's scope, then one per open owner: its owner, its counts and its joints' transforms.
    struct Scope {
        uint64_t owner = 0;
        uint32_t instances = 0, transforms = 0, meshes = 0;
        HashMap<JointKey, sl_xform> joints;
    };
    // V, its inverse and its 3x3's inverse, for the V they were worked out from.
    struct Space {
        sl_mat34 from, v, inverse, inverse3;
    };
    enum class Kind : uint8_t { none, world, ndc };
    // What a view was appended from.
    struct ViewKey {
        sl_emu64_projection projection;
        sl_mat34 v;
        Viewport viewport;
        Scissor scissor;
    };

    Scope& scope() { return scopes_[depth_]; }
    uint64_t next_id(uint32_t& count);
    void refresh_space(const Replay& replay);
    bool world_view(const Replay& replay);
    bool ndc_view(const Replay& replay);
    bool append_view(const sl_mat34& camera, const float (&projection)[4][4], uint8_t type, const Viewport& viewport,
                     const Scissor& scissor);
    bool record_lights(const Replay& replay);
    bool texture_xforms(const sl_emu64_draw_material& m, uint64_t id, uint32_t base, sl_xform* out, uint32_t& count);
    void bindings(const sl_emu64_draw_material& m, sl_texture_binding* out, uint32_t& count);
    bool frame_draw(const sl_mesh_desc& mesh, uint64_t id, const sl_emu64_draw_material& m, bool lit);

    sl_frame* frame_;
    sl_emu64_textures* textures_;
    RecordCounts counts_;

    Vector<Scope> scopes_;
    uint32_t depth_ = 0;
    uint32_t lost_ = 0; // opens whose scope did not fit, whose closes are skipped

    Space space_{};
    bool space_set_ = false;

    Kind kind_ = Kind::none;
    bool dirty_ = true;
    ViewKey key_{};
    sl_view view_{};
    // The copy clear, until a view takes it.
    bool clear_pending_ = false;
    sl_vec4 clear_color_{};
    float clear_depth_ = 1.0f;

    // The lights last recorded, and what they were recorded from: the stretch between owner markers (serial_), so
    // an owner's lights take ids of its own.
    uint64_t serial_ = 0, light_serial_ = 0;
    uint32_t light_count_ = 0;
    Light light_from_[7]{};
    sl_mat34 light_v_{};
    bool lights_set_ = false, lights_ok_ = true;
    sl_light lights_[7]{};

    // A draw's scratch.
    Vector<sl_xform> joints_;
    Vector<sl_instance_section> sections_;
    Vector<sl_texture_binding> bindings_;
    Vector<sl_xform> texture_xforms_;
    Vector<unsigned char> vertices_;
};

} // namespace sonar::emu64
