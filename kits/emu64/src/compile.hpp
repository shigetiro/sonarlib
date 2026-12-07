// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's compiler: a display list becomes a program, the operations emu64's handlers run for its commands, in order,
// with its static geometry compiled into core models whose vertices keep their model-space values and name the capture
// each is drawn under. The replay (replay.hpp) runs programs; the cache keeps them by (list, G_TEXTURE_GEN at entry).
// Game thread.
#pragma once

#include <sonar/kit/emu64/gfx.h>
#include <sonar/render.h>

#include <sonar/base/hash_map.hpp>
#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>

namespace sonar::emu64 {

inline constexpr uint32_t vertex_entries = 128;      // emu64's vertices[]
inline constexpr uint32_t command_limit = 1u << 20;  // the commands a list reads before it ends with a jump
inline constexpr uint32_t joint_limit = 256;         // a model's joints, as JOINTS UINT8X4 names them
inline constexpr uint32_t texture_gen = 0x00040000u; // G_TEXTURE_GEN
inline constexpr uint32_t transient_limit = 4096;    // the transient programs kept

// A span of memory, [begin, end).
struct Range {
    uintptr_t begin, end;
};

// The static ranges: memory that holds lists and vertices the game does not change, but for ranges it marks written.
class StaticRanges {
  public:
    // Adds [begin, end); false when it is empty or out of memory.
    [[nodiscard]] bool add(uintptr_t begin, uintptr_t end);
    // The range that [begin, end) lies inside, or nullptr: the span is not static.
    const Range* find(uintptr_t begin, uintptr_t end) const;

  private:
    Vector<Range> ranges_;
};

// What an operation runs, as emu64's handler for its command (Behavior, Operations).
enum class Op : uint8_t {
    state,   // the command's words, run by the materials and textures objects
    matrix,  // G_MTX
    pop,     // G_POPMTX
    load,    // a G_VTX whose vertices are compiled
    hole,    // any other G_VTX, read at replay
    draw,    // G_TRI1, G_TRI2's run, G_TRIN, G_TRIN_INDEPEND, G_QUADN, G_QUAD
    cull,    // G_CULLDL
    rect,    // G_TEXRECT and G_FILLRECT
    call,    // G_DL with G_DL_PUSH; ends the program
    jump,    // G_DL with G_DL_NOPUSH, G_BRANCH_Z, or the compiler's own at a range's end or the command limit
    gx_list, // G_DL with any other parameter
    end,     // G_ENDDL
    abort,   // a command byte outside emu64's table
    nothing, // a command emu64 only counts or logs
    owner,   // a G_NOOP of tag SL_EMU64_TAG_OWNER: opens the owner in its w1, or closes the innermost for 0
    part,    // a G_NOOP of tag SL_EMU64_TAG_PART: opens part w1 of the innermost owner
    anchor,  // a G_NOOP of tag SL_EMU64_TAG_ANCHOR: the anchor in its w1, for the draws after it
};

// One operation. The replay reads its command's words from gfx.
struct Operation {
    Op kind;
    uint8_t group;           // a draw's group entry: the vertex setup_1tri_2tri_1quad reads
    uint32_t commands;       // the commands it reads; 0 for the compiler's own jump
    const sl_emu64_gfx* gfx; // its first command; for the compiler's own jump, the command it goes to
    uint32_t span;           // the span its matrix and pop operations bound
    int32_t model;           // a draw's model, or -1: a CPU draw
    uint32_t section;        // a compiled draw's section in its model
    uint32_t first, count;   // a load's index; a draw's faces in Program::faces
};

// A draw's triangle or quad, as the entries it names.
struct Face {
    uint8_t count; // 3 or 4
    uint8_t v[4];
};

// A loaded vertex, as dl_G_VTX keeps it before transforming it: model space.
struct Vertex {
    float position[3];
    float normal[3];
    uint8_t color[4]; // as they lie
    float texcoord[2];
    uint8_t flag; // 0 shared, 1 nonshared
};

// A Vtx at src as dl_G_VTX decodes it under G_TEXTURE_GEN or not, before it transforms a shared one: the compiler's
// loads and the replay's vertex holes both read it so.
Vertex read_vertex(const void* src, bool texture_gen);

// A load: the entries [entry, entry + count) it fills from vertices [first, first + count). The entries it leaves
// out, before entry 0 where v0 wraps, are counted (Counts::past_entries) and not kept.
struct Load {
    uint32_t op;
    uint32_t entry, count, first;
};

enum class CaptureKind : uint8_t {
    current,   // position_mtx_stack[top] and model_view_mtx
    nonshared, // the position and normal matrices the last G_MTX loaded into GX's NONSHARED
};

// A pair of matrices replay takes from emu64's state where operation op runs: the first that uses it in its span.
// A current capture's span is bounded by the matrix and pop operations; a nonshared capture's by the matrix
// operations alone, as G_POPMTX leaves GX's NONSHARED matrices in place.
struct Capture {
    CaptureKind kind;
    uint32_t span;
    uint32_t op;
};

// A model's vertex: POSITION FLOAT3, NORMAL FLOAT3, COLOR UNORM8X4, TEXCOORD FLOAT2, JOINTS UINT8X4.
struct MeshVertex {
    float position[3];
    float normal[3];
    uint8_t color[4];
    float texcoord[2];
    uint8_t joints[4]; // x the joint
};

// An index range of a model's mesh, whose material replay gives at its first draw, operation op.
struct Section {
    uint32_t first, count;
    uint32_t op;
};

// One run of compiled draws, over operations [first_op, end_op).
struct Model {
    uint32_t first_op = 0, end_op = 0;
    Vector<uint32_t> joints; // captures, in order of first use
    Vector<MeshVertex> vertices;
    Vector<uint32_t> indices;
    Vector<Section> sections;
    sl_mesh mesh{};
    sl_model model{};
};

struct Counts {
    uint32_t cpu_draws = 0;
    uint32_t past_entries = 0; // loaded entries at or past 128, not loaded
    uint32_t past_range = 0;   // a static list that ran past its range
    uint32_t past_limit = 0;   // a list that passed command_limit commands
};

// A compiled list. Its models' handles are released with it.
struct Program {
    Program() = default;
    ~Program();
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;

    const sl_emu64_gfx* list = nullptr;
    bool texture_gen = false; // G_TEXTURE_GEN at entry
    bool transient = false;   // its list is not static
    Vector<Operation> operations;
    Vector<Face> faces;
    Vector<Vertex> vertices; // the loads'
    Vector<Load> loads;
    Vector<Capture> captures;
    Vector<uint32_t> capture_order; // the captures in the order of the operations they are taken at
    Vector<Model> models;
    Vector<Range> ranges; // what a static program read: its commands, then each load's vertices
    uintptr_t end = 0;    // past the last command read, a peeked one included
    uint64_t hash = 0;    // of ranges
    uint64_t generation = 0;
    uint64_t serial = 0; // the cache's compiles counted from 1 when it was compiled, so programs sort by compile order
    Counts counts;
};

// Compiles list, at its first command, under G_TEXTURE_GEN at entry, into an empty program. False when out of
// memory.
[[nodiscard]] bool compile(Program& program, const StaticRanges& ranges, const sl_emu64_gfx* list, bool texture_gen);

// The hash of a program's ranges, as compile computes it.
uint64_t hash_ranges(const Program& program);

// The programs, kept by (list, G_TEXTURE_GEN at entry). A program found stays valid until the next find, begin_task,
// mark_written or the cache's end. The key of a program dropped by a write or a changed hash is kept until it compiles
// again, which recompiled() counts.
//
// A transient program is kept with the commands its compile read, by their words, from the list's first to its end,
// and which of their second words it read: a draw's commands' and G_GEOMETRYMODE's. Every other second word its
// replay reads from the list itself as it runs. A find of its key takes it while each command's first word is the
// same, and its second word where the compile read it, and compiles again when one differs: its compile read nothing
// else, as its every G_VTX is a hole and it makes no model. begin_task drops each one no find took in the two tasks
// before, and keeping one past transient_limit drops all of them first.
//
// The cache also remembers the static lists' G_SETCOMBINE commands that have run, by address, whatever program ran
// them: emu64 writes its rewrite over such a command where it runs (replace_combine_to_tev), and a later run reads
// the rewrite. A write over a remembered command, or a changed hash of a program that read it, forgets it.
class ProgramCache {
  public:
    explicit ProgramCache(const StaticRanges& ranges) : ranges_(ranges) {}
    ~ProgramCache();
    ProgramCache(const ProgramCache&) = delete;
    ProgramCache& operator=(const ProgramCache&) = delete;

    // The program for list under texture_gen, compiled when there is none; nullptr when out of memory.
    Program* find(const sl_emu64_gfx* list, bool texture_gen);
    // Drops each program that read memory in [begin, end), in the order they were compiled, and forgets the commands
    // remembered in it. The order releases their models' handles, which later compiles take again first in, first
    // out, so it keeps those handles, and frame hashes, from depending on where the host places the lists.
    void mark_written(uintptr_t begin, uintptr_t end);
    // Whether the G_SETCOMBINE at command has run.
    bool remembered(const sl_emu64_gfx* command) const;
    // Remembers that the G_SETCOMBINE at command has run, if it is not already; false when out of memory.
    [[nodiscard]] bool remember(const sl_emu64_gfx* command);
    // Hashes every program's ranges again at its next find, which compiles again one whose hash changed.
    void rehash() {
        ++generation_;
        invalidate_fast();
    }
    // Under validation, find hashes a kept program's ranges at every find, not once per generation.
    void set_validate(bool on) {
        validate_ = on;
        if (on)
            invalidate_fast();
    }
    // A task starts: drops each transient program no find took in the two tasks before.
    void begin_task();

    size_t size() const { return programs_.size(); }    // kept programs
    uint32_t compiled() const { return compiled_; }     // programs compiled, transient ones included
    uint32_t changed() const { return changed_; }       // programs whose hash changed
    uint32_t recompiled() const { return recompiled_; } // compiles of a key dropped by a write or a changed hash
    uint32_t transients() const { return transients_; } // transient programs found, kept or compiled
    size_t transients_kept() const { return transient_programs_.size(); }
    size_t remembered_count() const { return remembered_.size(); }

  private:
    // A transient program kept, with the commands its compile read, which of their second words it read, and the
    // last task that found it.
    struct Transient {
        Program* program = nullptr;
        Vector<sl_emu64_gfx> commands;
        Vector<uint8_t> second_read; // per command: 1 where the compile read its w1
        uint64_t task = 0;
    };

    // Drops every program in the map's order: for the cache's end and for running out of memory.
    void drop_all();
    void forget(uintptr_t begin, uintptr_t end);
    // Keeps a transient program just compiled; false when out of memory, and it is not kept.
    bool keep(uint64_t key, Program* program);
    void drop_transient(uint64_t key);
    void drop_transients();

    struct FastSlot {
        uint64_t key = 0;
        Program* program = nullptr;
    };
    static constexpr size_t fast_slots = 64;
    void invalidate_fast() {
        for (FastSlot& s : fast_)
            s.program = nullptr;
    }

    const StaticRanges& ranges_;
    HashMap<uint64_t, Program*> programs_;
    FastSlot fast_[fast_slots]{};
    HashMap<uint64_t, uint8_t> dropped_;    // the keys dropped and not compiled since
    HashMap<uint64_t, uint8_t> remembered_; // the G_SETCOMBINE commands run, by address
    HashMap<uint64_t, Transient*> transient_programs_;
    Program* transient_ = nullptr; // one not kept, for want of memory, until the next find
    uint64_t task_ = 0;
    uint64_t generation_ = 0;
    uint64_t serial_ = 0; // the last program's Program::serial
    bool validate_ = false;
    uint32_t compiled_ = 0, changed_ = 0, recompiled_ = 0, transients_ = 0;
};

} // namespace sonar::emu64
