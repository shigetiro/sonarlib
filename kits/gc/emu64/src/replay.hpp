// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's replay: a task's display list runs through the programs the compiler (compile.hpp) makes, keeping the state
// emu64's handlers keep beside the materials and textures objects, and gives a visitor each model's instance with its
// joints' matrices and its sections' materials, each draw worked out on the CPU, each rectangle, each GX list, each
// view change and each owner marker, which the recorder (record.hpp) records into a frame. Game thread.
#pragma once

#include "compile.hpp"
#include "material.h"
#include "texture.h"

#include <sonar/math.h>
#include <sonar/base/vector.hpp>
#include <sonar/kit/emu64/gfx.h>

#include <cstdint>

namespace sonar::emu64 {

inline constexpr uint32_t matrix_stack = 10;          // MTX_STACK_SIZE
inline constexpr uint32_t list_stack = 18;            // DL_MAX_STACK_LEVEL
inline constexpr uint32_t light_slots = 8;            // NUM_LIGHTS
inline constexpr uint32_t segment_count = 16;         // EMU64_NUM_SEGMENTS
inline constexpr uint32_t operation_bound = 1u << 22; // the operations a task runs before it ends

// One of emu64's lights, as G_MW_LIGHTCOL and G_MOVEMEM leave it; its alpha stays 0.
struct Light {
    uint8_t color[4];
    float position[3];
    float kc, k1, kq;
};

// GXSetViewport's arguments, as G_MV_VIEWPORT computes them.
struct Viewport {
    float left, top, width, height, nearz, farz;
};

// GXSetScissor's arguments, which G_SETSCISSOR gives as x0, y0, x1 and y1.
struct Scissor {
    uint32_t left, top, width, height;
};

// A joint's matrices: its capture's position matrix, and its normal matrix, whose column 3 is 0. address is the
// G_MTX's, after seg2k0: for a current capture, the model-view G_MTX that last set the stack's level, kept per level
// so a pop gives back the level below's; for a nonshared capture, the G_MTX that last loaded GX's NONSHARED; 0 where
// none has since reset.
struct JointMatrices {
    sl_mat34 position, normal;
    uintptr_t address;
};

// A draw's textures: binding n of emu64's tile n for each bit n of its material's textures, the zero binding for the
// slots between, and count one past the last bound.
struct TileBindings {
    sl_texture_binding bindings[8];
    uint32_t count;
};

// The tiles of textures as they stand, bound for material m.
void bind_tiles(sl_emu64_textures* textures, const sl_emu64_draw_material& m, TileBindings& out);

// A model's instance: its joints' matrices, in Model::joints order, and its sections' materials and textures, each
// taken at the section's first draw.
struct Instance {
    const Program* program;
    uint32_t model;
    const JointMatrices* joints;
    uint32_t joint_count;
    const sl_emu64_draw_material* sections;
    const TileBindings* textures; // one for each section
    uint32_t section_count;
};

// A CPU draw's vertex, after GX's matrix: the identity for a shared group, the NONSHARED pair for a nonshared one.
struct CpuVertex {
    float position[3];
    float normal[3];
    uint8_t color[4]; // as they lie
    float texcoord[2];
};

// A CPU draw: its triangles' vertices, three each, a quad as (v0, v1, v2) and (v0, v2, v3), and its operation's
// command.
struct CpuDraw {
    const CpuVertex* vertices;
    uint32_t count;
    const sl_emu64_draw_material* material;
    const sl_emu64_gfx* gfx;
};

// A rectangle: G_TEXRECT's three commands or G_FILLRECT's one.
struct Rect {
    const sl_emu64_gfx* commands;
    uint32_t count;
    const sl_emu64_draw_material* material;
};

// A G_DL emu64 hands to GXCallDisplayList.
struct GxList {
    const void* address;
    uint32_t length;
};

struct ReplayCounts {
    uint32_t low_addresses = 0;  // seg2k0 below 0x03000000
    uint32_t list_overflows = 0; // a call past 18 levels
    uint32_t pops_below = 0;     // a G_POPMTX below 0
    uint32_t aborts = 0;
    uint32_t bounds = 0; // a task that reached operation_bound
    uint32_t gx_lists = 0;
    uint32_t past_entries = 0; // a load's, hole's or cull's entry at or past 128
    uint32_t holes = 0;        // vertex hole operations run
    uint32_t cpu_draws = 0;    // draws worked out on the CPU
    uint32_t unremembered = 0; // a static G_SETCOMBINE the cache could not remember, out of memory
};

class Replay;

// What a run gives, in the order the list runs. Each event's pointers are valid during the call; the visitor must
// not change the program cache while a run calls it. The recorder (record.hpp) is the one that records a frame.
class Visitor {
  public:
    virtual ~Visitor() = default;
    virtual void instance(const Replay& replay, const Instance& instance);
    virtual void cpu_draw(const Replay& replay, const CpuDraw& draw);
    virtual void rect(const Replay& replay, const Rect& rect);
    virtual void gx_list(const Replay& replay, const GxList& list);
    virtual void view(const Replay& replay); // after a projection G_MTX, G_MV_VIEWPORT and G_SETSCISSOR
    virtual void owner(const Replay& replay, uint64_t owner);   // an owner marker: its w1, 0 closing
    virtual void part(const Replay& replay, uint32_t part);     // a part marker: its w1, any past 2^32 - 1 as 2^32 - 1
    virtual void anchor(const Replay& replay, uint32_t anchor); // an anchor marker: its w1, clamped as a part's
    // What G_CULLDL tests a clip x over w against, in place of emu64's 1: asked at each G_CULLDL, for the view the
    // list's draws would go into. 1 unless the visitor shows that view wider than the game's frame.
    virtual float cull_widening(const Replay& replay);
};

class Replay {
  public:
    // On materials, its textures and a cache, which outlive it; reset.
    Replay(sl_emu64_materials* materials, sl_emu64_textures* textures, ProgramCache& cache);
    Replay(const Replay&) = delete;
    Replay& operator=(const Replay&) = delete;

    // emu64_init's part for the replay's state. The NONSHARED matrices keep their values.
    void reset();
    // Runs a task from list, as emu64_taskstart_r. False when out of memory, which ends the task.
    [[nodiscard]] bool run(const sl_emu64_gfx* list, Visitor& visitor);

    sl_emu64_projection projection() const;
    const sl_mat34& position_mtx() const { return position_mtx_; }
    const Viewport& viewport() const { return viewport_; }
    const Scissor& scissor() const { return scissor_; }
    const Light* lights() const { return lights_; } // light_slots of them
    uint8_t light_count() const { return light_count_; }
    const ReplayCounts& counts() const { return counts_; }
    const sl_emu64_materials& materials() const { return *materials_; }

  private:
    struct Entry {
        Vertex v;       // as worked out to its first pending step
        uint16_t flag;  // MTX_NONSHARED and G_CULLDL's flags
        uint32_t first; // its pending steps, oldest first: index + 1, or 0
        uint32_t last;
    };
    struct Pair {
        sl_mat34 position, normal;
    };
    struct Step {
        uint32_t pair;
        uint32_t next; // index + 1, or 0
        bool normal_only;
    };
    enum class Next : uint8_t { next, done, failed };

    uintptr_t seg2k0(uintptr_t address);
    Next run_program(const Program& program, const sl_emu64_gfx*& at);
    Next pop_or_end(const sl_emu64_gfx*& at);
    void state(const sl_emu64_gfx& gfx, bool in_static);
    void set_combine(const sl_emu64_gfx& gfx, bool in_static);
    void moveword(const sl_emu64_gfx& gfx);
    void movemem(const sl_emu64_gfx& gfx);
    void matrix(const sl_emu64_gfx& gfx);
    void pop(const sl_emu64_gfx& gfx);
    bool load(const Program& program, const Operation& op);
    bool hole(const Operation& op);
    bool draw(const Program& program, uint32_t index);
    bool cpu_draw(const Program& program, const Operation& op);
    bool cull(const Operation& op, bool& culled);
    void rect(const Operation& op);
    void set_lights();
    const sl_emu64_draw_material& material(uint32_t draw, uint32_t tile);

    bool fill(uint32_t entry, const Vertex& v);
    bool move(Entry& e, bool using_nonshared);
    bool push_step(Entry& e, bool normal_only);
    void work_out(Entry& e);
    void flush();
    bool texgen() const;

    sl_emu64_materials* materials_;
    sl_emu64_textures* textures_;
    ProgramCache& cache_;
    Visitor* visitor_ = nullptr;

    sl_mat34 model_view_[matrix_stack], position_stack_[matrix_stack];
    int top_ = 0;
    uintptr_t address_stack_[matrix_stack]; // each level's model-view G_MTX (JointMatrices::address)
    uintptr_t nonshared_address_ = 0;       // the G_MTX that last loaded NONSHARED
    sl_mat34 position_mtx_, model_view_mtx_;
    bool position_identity_ = true;
    float projection_mtx_[4][4];
    float near_ = 0.0f, far_ = 0.0f;
    uint8_t projection_type_ = 0;
    sl_mat34 nonshared_position_, nonshared_normal_;
    Entry entries_[vertex_entries];
    uintptr_t segments_[segment_count];
    uintptr_t rdp_half_1_ = 0;
    uint32_t geometry_mode_ = 0, othermode_high_ = 0, othermode_low_ = 0;
    Light lights_[light_slots];
    uint8_t light_count_ = 0;
    Viewport viewport_{};
    Scissor scissor_{};
    const sl_emu64_gfx* lists_[list_stack];
    int level_ = 0;
    sl_emu64_draw_material last_{};
    ReplayCounts counts_;
    uint32_t operations_ = 0;

    Vector<Pair> pairs_;
    Vector<Step> steps_;
    uint32_t pair_ = 0; // the current pair's index + 1, or 0 after a matrix or pop

    // A program run's scratch.
    Vector<JointMatrices> snapshots_;
    Vector<JointMatrices> joints_;
    Vector<sl_emu64_draw_material> sections_;
    Vector<TileBindings> section_textures_;
    Vector<CpuVertex> cpu_;
};

} // namespace sonar::emu64
