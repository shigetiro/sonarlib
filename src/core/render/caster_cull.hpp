// SPDX-License-Identifier: GPL-3.0-or-later
// The shadow pass's cull of casters by cascade: a box in the world that a draw's vertices stay within at any alpha the
// GPU's blend between ticks may show (blend_pass.hlsli), and whether such a box can reach a cascade's map. A draw
// whose box cannot leaves the map as it was, so the cull changes no texel. Apart from the sink so unit tests reach it.
//
// Threads: any; a Sweeper and a MeshBounds are each used by one thread at a time.
#pragma once

#include "render/frame.hpp"
#include "render/sink.hpp"

#include <sonar/base/math.hpp>
#include <sonar/base/vector.hpp>
#include <sonar/render.h>

#include <cstdint>

namespace sonar::render {

// A box in the world, and g: a bound on each component of |W| (|p|, 1) for each point p of what the box holds and
// each transform W that took it there, which the GPU's rounding of its light position grows with. bounded false:
// none is known, and the draw is kept in every cascade.
struct CullBox {
    float lo[3] = {};
    float hi[3] = {};
    float g = 0.0f;
    bool bounded = false;
};

// A box while it is made, in doubles: empty until a point or a box is added.
struct SweepBox {
    double lo[3] = {};
    double hi[3] = {};
    double g = 0.0;
    bool empty = true;
};

// The box of local points from lo to hi, g the largest of their components' magnitudes; empty where lo is above hi.
SweepBox local_box(const float (&lo)[3], const float (&hi)[3]);
// The box w takes a box to, and g's bound through it.
SweepBox place_box(const sl_mat34& w, const SweepBox& box);
// Adds b to into: the box around both.
void merge_box(SweepBox& into, const SweepBox& b);
// A piece of what a transform does between ticks: a place, w exact (m0); or a turn, a blend from a to c as
// blend_pass.hlsli blends them, translation and scale lerped and rotation slerped between their blend_rotations along
// the shorter arc: m0 and m1 are T_a + R(q_a) S_a and T_c + R(q_a) S_c, and e the most the rotation leaves R(q_a) by,
// in the 2-norm.
struct SweepPiece {
    bool turn = false;
    double m0[3][4] = {};
    double m1[3][4] = {};
    double t_lo[3] = {}, t_hi[3] = {}, s_max[3] = {};
    double e = 0.0;
};
SweepPiece place_piece(const sl_mat34& w);
SweepPiece turn_piece(const Trs& a, const Trs& c);
// The box a piece takes a box to, at any alpha.
SweepBox apply_piece(const SweepPiece& piece, const SweepBox& box);
// The box a box takes at any alpha of a blend from a to c: apply_piece of turn_piece.
SweepBox turn_box(const Trs& a, const Trs& c, const SweepBox& box);
// The box of a sum of up to most_terms weighted points of box, each vertex's weights summing to sum_lo to sum_hi and
// their magnitudes to at most sum_abs.
SweepBox weigh_box(const SweepBox& box, double sum_lo, double sum_hi, double sum_abs, uint32_t most_terms);
// The box as the cull reads it: widened by a share of g for the rounding of what made it, and to floats. Not bounded
// when empty or not finite.
CullBox finish_box(const SweepBox& box);

// A mesh's local box, as mesh.hlsli places its vertices. Without joints or terms, its positions'. With joints
// (SL_VERTEX_JOINTS), each joint's box of the positions it moves (with weights, of nonzero weight), and with terms
// each term joint's of its terms' positions of nonzero weight; then the sums of each vertex's weights, from sum_lo to
// sum_hi, their magnitudes' to at most sum_abs, and the most terms a vertex sums. boxed false: no box is known.
struct MeshBounds {
    bool boxed = false;
    float lo[3] = {};
    float hi[3] = {};
    Vector<float> joints;       // 6 a joint, its lo then its hi: lo above hi where it moves none
    Vector<float> morph_deltas; // 6 a morph target, its lo then its hi position delta across all elements
    bool weighed = false;       // with weights or terms: the sums below apply
    float sum_lo = 1.0f, sum_hi = 1.0f, sum_abs = 1.0f;
    uint32_t most_terms = 1;
};

// A mesh's bounds from its data as RenderSink::mesh_created has it; false, out not boxed, when they cannot be known:
// NULL data, a position format that cannot be read, or a value that is not finite.
bool mesh_bounds(const Mesh& mesh, const void* vertices, const uint32_t* term_starts, const sl_mesh_term* terms,
                 MeshBounds& out, const float* morph_positions = nullptr);

// The boxes a pair's transforms take boxes to at any alpha of the GPU's blend between ticks (GpuSink::pack_inputs,
// blend_pass.hlsli): a transform's own world, its blend from its previous, a looping motion's held pose or parts, and
// a joint's local blend under its root's. take copies what of the pairing the blend reads, as the pair's inputs are
// packed; the frames must live while sweep is called for the pair. Each transform's pieces are made at its first sweep.
class Sweeper {
  public:
    // Takes a new pair. False, holding none, when out of memory.
    bool take(const Frame& current, const Frame* previous, const Pairing& pairing);
    // The pair's frames again, the same pair at a later present, which may be other copies of them.
    void retake(const Frame& current, const Frame* previous);
    // Whether it holds the pair of these serials.
    bool holds(uint64_t serial, uint64_t previous_serial) const {
        return held_ && serial_ == serial && previous_serial_ == previous_serial;
    }
    // The box current transform i takes box to at any alpha; false when it cannot be bounded.
    bool sweep(uint32_t i, const SweepBox& box, SweepBox& out);
    void clear() { held_ = false; }

  private:
    // A transform's pieces from first: direct ones, its world's; then a joint's local ones, which its root's direct
    // pieces take to the world. state 0: not made; 1: made; 2: not bounded.
    struct Motion {
        uint32_t first = 0;
        uint32_t root = 0;
        uint8_t direct = 0, local = 0, state = 0;
    };
    bool motion(uint32_t i);
    bool add_place(const sl_mat34& w);
    bool add_turn(const Trs& a, const Trs& c);

    const Frame* current_ = nullptr;
    const Frame* previous_ = nullptr;
    uint64_t serial_ = 0, previous_serial_ = 0;
    bool held_ = false;
    uint32_t count_ = 0;
    Vector<uint32_t> match_;
    Vector<uint8_t> relative_;
    Vector<uint8_t> hold_;
    Vector<uint32_t> restart_at_; // into restarts_, where hold_ is 2
    Vector<Restart> restarts_;
    Vector<uint32_t> shift_at_; // into shifts_, the last for the transform; UINT32_MAX for none
    Vector<WrapShift> shifts_;
    Vector<Motion> motions_;
    Vector<SweepPiece> pieces_;
};

// A cascade's cull for a view: the light's clip of a world point (the caster matrix times the view's clip from the
// world, both as the GPU has them, in doubles), and each axis's margin, scale times a box's g plus fixed, for the
// GPU's rounding, and across the map a texel of the side given: the smaller of the map's and the blocker map's. With
// depth clamping a point nearer than the map's near plane still draws, at its near depth.
struct CascadeCull {
    double rows[3][4] = {};
    double scale[3] = {};
    double fixed[3] = {};
    bool clamp = false;
};

// The cull of caster matrix `matrix`, as caster_matrix made it from world_clip, for a map of `side` texels a side;
// false, out as it was, when either holds a value that is not finite or side is 0.
bool cascade_cull(const sl_mat44& world_clip, const float (&matrix)[4][4], bool depth_clamp, uint32_t side,
                  CascadeCull& out);
// Whether what box holds can draw into the cascade's map: true for a box not bounded, and for any that is not finite.
bool cascade_reaches(const CascadeCull& cull, const CullBox& box);
// Conservative light-clip NDC bounds [x_lo, x_hi] and [y_lo, y_hi] of a box that reached cascade `cull`; returns
// false when the box is unbounded or non-finite (meaning it may cover the entire cascade).
bool cascade_ndc_bounds(const CascadeCull& cull, const CullBox& box, double (&x_ndc)[2], double (&y_ndc)[2]);

} // namespace sonar::render
