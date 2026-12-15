// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's recorder: the replay's visitor, which records each task's events into a frame as instances, transforms,
// normal matrices, lights, views and frame meshes. Everything is recorded in world space under a view whose camera is
// emu64's position matrix, V, so that core's view-space values are GX's, and the recorder gives every id itself, from
// the owner and part markers the frame's own lists hold. Game thread.
#pragma once

#include "material.h"
#include "replay.hpp"
#include "texture.h"

#include <sonar/base/hash_map.hpp>
#include <sonar/math.h>
#include <sonar/base/vector.hpp>
#include <sonar/fmt/gx/copy.h>
#include <sonar/render.h>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sonar::emu64 {

struct RecordCounts {
    uint32_t views_over = 0;     // a view past max_views, whose draws are dropped
    uint32_t stray_closes = 0;   // an owner close with none open
    uint32_t stray_parts = 0;    // a part marker outside every owner, or with w1 from 2^24
    uint32_t stray_anchors = 0;  // an anchor marker whose w1 is no anchor, with or without the kit's bit
    uint32_t open_owners = 0;    // owners and parts finish() closed
    uint32_t singular_views = 0; // a V that cannot be inverted, replaced by the identity
    uint32_t empty_tiles = 0;    // a G_TEXRECT whose tile has a width or height of 0
    uint32_t refused = 0;        // a zero handle or a refusal from core, and a GX list refused
    uint32_t instances = 0;      // instances core took
};

// A joint's key: its capture's address and matrices, and V, by their bits, which sonar::Hash hashes as bytes.
struct JointKey {
    uintptr_t address;
    uint32_t bits[36];
};

bool operator==(const JointKey& a, const JointKey& b);

// The next of a scope's count, which stops at end, so that it cannot wrap back into its range.
uint32_t take(uint32_t& count, uint64_t end);
// The id of a scope's ordinal below end: SL_ID(owner, ordinal) inside an owner (owned), 0 outside every owner.
// Inside an owner an ordinal from end takes no id: false, counted in refused, for an id of 0 there would take the
// next of the owner's own ordinals (sl_owner_begin), one the kit gives another transform.
bool ordinal_id(bool owned, uint64_t owner, uint64_t ordinal, uint64_t end, uint64_t& id, uint32_t& refused);

class Recorder final : public Visitor {
  public:
    // A copy a GX list holds, and the host address of the memory it writes.
    struct ListCopy {
        sl_gx_copy copy;
        const void* texels;
    };

    // On a frame being recorded and the textures the replay's materials set up, which outlive it, with the counts of
    // the task's views (sl_view_ids) the kit keeps from task to task; with none, the recorder makes its own.
    Recorder(sl_frame* frame, sl_emu64_textures* textures, sl_view_ids* view_ids = nullptr);
    ~Recorder();
    Recorder(const Recorder&) = delete;
    Recorder& operator=(const Recorder&) = delete;

    void instance(const Replay& replay, const Instance& instance) override;
    void cpu_draw(const Replay& replay, const CpuDraw& draw) override;
    void rect(const Replay& replay, const Rect& rect) override;
    void gx_list(const Replay& replay, const GxList& list) override;
    void view(const Replay& replay) override;
    void owner(const Replay& replay, uint64_t owner) override;
    void part(const Replay& replay, uint32_t part) override;
    void anchor(const Replay& replay, uint32_t anchor) override;
    float cull_widening(const Replay& replay) override;

    // The copy clear (sl_emu64_set_clear): a view of the whole display before the first view this task adds clears
    // colour and depth to these.
    void set_clear(const sl_vec4& color, float depth);
    // The display's widening (sl_render_get_widening), taken once as the task begins: G_CULLDL tests a list's volume
    // against it where the list draws into the scene's view under a mark of the center's column. 1 until set,
    // emu64's test.
    void set_widening(float widening);
    // The memory a GX list's copies write (sl_emu64_set_memory): size bytes at a GameCube address, or NULL out of
    // reach. Until it is set, every list is refused.
    void set_memory(const void* (*memory)(void* user, uint32_t address, size_t size), void* user);
    // Every light this task records snaps (sl_emu64_snap_lights).
    void set_snap_lights() { snap_lights_ = true; }
    // Closes the owners and parts left open, each counted in open_owners.
    void finish();
    const RecordCounts& counts() const { return counts_; }

  private:
    // The frame's scope, then one per open owner or part: its owner, its counts, its joints' transforms, and the
    // markers inside it that opened nothing, whose closes it skips.
    struct Scope {
        uint64_t owner = 0;
        bool part = false;
        uint32_t instances = 0, transforms = 0, meshes = 0;
        uint32_t matrices = 0; // its instances' texture matrices so far, 2 a section
        uint32_t skips = 0;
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
    Scope& owner_scope();
    bool id_of(const Scope& s, uint64_t ordinal, uint64_t end, uint64_t& id);
    void open(uint64_t owner, bool part);
    void refresh_space(const Replay& replay);
    bool world_view(const Replay& replay);
    bool ndc_view(const Replay& replay, uint32_t mark);
    static bool describe(const sl_mat34& camera, const float (&projection)[4][4], uint8_t type,
                         const Viewport& viewport, const Scissor& scissor, sl_view_desc& d);
    bool append_view(const sl_mat34& camera, const float (&projection)[4][4], uint8_t type, const Viewport& viewport,
                     const Scissor& scissor, uint32_t mark);
    enum class ViewClass : uint8_t { clear, copy, scene, other };
    bool add_view(sl_view_desc& d, ViewClass c, sl_view& out);
    bool clear_view();
    bool copy_view(sl_view& out);
    void record_copy(const ListCopy& copy);
    bool whole_frame(const Replay& replay, float x0, float y0, float x1, float y1) const;
    bool record_lights(const Replay& replay);
    bool texture_xforms(const sl_emu64_draw_material& m, uint64_t first, uint64_t end, sl_xform* out, uint32_t& count);
    bool frame_draw(const sl_mesh_desc& mesh, uint64_t id, uint32_t ordinal, const sl_emu64_draw_material& m, bool lit,
                    sl_anchor anchor, const sl_emu64_gfx* gfx);

    sl_frame* frame_;
    sl_emu64_textures* textures_;
    RecordCounts counts_;

    Vector<Scope> scopes_;
    uint32_t depth_ = 0;

    Space space_{};
    bool space_set_ = false;

    Kind kind_ = Kind::none;
    bool dirty_ = true;
    ViewKey key_{};
    sl_view view_{};
    // The mark: the word of the task's last anchor marker, an anchor with or without SL_EMU64_ANCHOR_FRAME, and 0,
    // the center, until one. Each draw recorded carries its anchor, and a 2D view takes it.
    uint32_t mark_ = 0;
    // The mark view_ was added under, and whether view_ is the scene's, stretched by its shape, which no mark
    // touches and a new one does not end.
    uint32_t view_mark_ = 0;
    bool view_scene_ = false;
    float widening_ = 1.0f;
    // The task's views by kind (add_view), begun under the kit's owner when the task starts.
    sl_view_ids* own_view_ids_;
    sl_view_ids* view_ids_;
    // The copy clear, until its view is added.
    bool clear_pending_ = false;
    sl_vec4 clear_color_{};
    float clear_depth_ = 1.0f;
    // The memory a list's copies write, and the copies of the list being decoded.
    const void* (*memory_)(void* user, uint32_t address, size_t size) = nullptr;
    void* memory_user_ = nullptr;
    Vector<ListCopy> list_copies_;

    // The lights last recorded, and what they were recorded from: the stretch between owner markers (serial_), so
    // an owner's lights take ids of its own. Part markers start no stretch: a part's draws use its owner's lights.
    uint64_t serial_ = 0, light_serial_ = 0;
    uint32_t light_count_ = 0;
    Light light_from_[7]{};
    sl_mat34 light_v_{};
    bool lights_set_ = false, lights_ok_ = true, snap_lights_ = false;
    sl_light lights_[7]{};

    // A draw's scratch.
    Vector<sl_xform> joints_;
    Vector<sl_instance_section> sections_;
    Vector<sl_xform> texture_xforms_;
    Vector<unsigned char> vertices_;
};

} // namespace sonar::emu64
