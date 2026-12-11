// SPDX-License-Identifier: GPL-3.0-or-later
// The material IR: a typed program in SSA form, of 73 operations, without branches but for a counted loop and a ray's
// candidates' body, with its resources declared by kind and slot. Core lowers classic materials into it, and the SPIR-V
// writer (material_ir/spirv.hpp) writes it. Nothing of GX, the GPU layer or SDL is named here.
//
// A finished program is made only by Builder::finish, which validates it: every error is reported with its code,
// its instruction and its operand, and a finished Program is valid. Each instruction's result is named by its index.
//
// Memory. emit allocates the instruction list as it grows; finish moves it into the Program and allocates nothing.
// An allocation that fails is recorded and reported by finish, so emit fails nothing.
//
// Threads. A Builder and a Program are plain values: each is safe on any thread for its own objects.
#pragma once

#include <sonar/result.h>
#include <sonar/base/vector.hpp>

#include <array>
#include <cstdint>
#include <span>

namespace sonar::material_ir {

enum class Stage : uint8_t { vertex, fragment };

// B, I, U and F: boolean, i32, u32 and f32.
enum class Scalar : uint8_t { none, boolean, i32, u32, f32 };

// S×n is rows components of one scalar, 1 to 4, with columns 1: a scalar at rows 1, else a vector. M C×R is an f32
// matrix of columns C of rows R, each 2 to 4. {none, 0, 0} is the result of outputs and discard_if.
struct Type {
    Scalar scalar;
    uint8_t rows;
    uint8_t columns;
    friend constexpr bool operator==(Type, Type) = default;
};
inline constexpr Type no_type{Scalar::none, 0, 0};

// An instruction's result: its index in the program.
struct Value {
    uint32_t id;
};

// The operations. "Same" means the operands' type is the result's.
enum class Op : uint8_t {
    // Inputs and constants.
    attribute,    // → F, I or U ×n; vertex. Literals: location 0-15.
    varying,      // → F, I or U ×n; fragment. Literals: location 0-15, Interpolation.
    vertex_index, // → U; vertex. The backend's: with the draw's first vertex, and an indexed one's base vertex where
                  // gpu::Caps::vertex_index_counts_base.
    frag_coord,   // → F×4; fragment.
    constant,     // → B, I, U or F ×n. Literals: one bit pattern per component; B: 0 or 1.
    // Fetches.
    storage_load, // U word index → U×count. Literals: slot, count 1-4.
    uniform_load, // U row → U×4. Literals: slot.
    // Arithmetic.
    add, // same F, I or U ×n
    sub, // same F, I or U ×n
    mul, // same F, I or U ×n
    div, // same F×n
    neg, // F, I or U ×n
    // Integer and bit.
    shl,     // I or U ×n, amount I or U ×n
    shr,     // I or U ×n, amount I or U ×n: arithmetic on I, logical on U
    bit_and, // same I or U ×n
    bit_or,
    bit_xor,
    bit_not, // I or U ×n
    // Min, max, clamp, abs.
    min,   // same F, I or U ×n
    max,   // same F, I or U ×n
    clamp, // x, lo, hi, same F, I or U ×n
    abs,   // F or I ×n
    // Conversions.
    convert, // F, I or U ×n → another of them ×n, not I↔U; float to integer truncates
    bitcast, // F, I or U ×n → another of them ×n
    // Compares, logic, select.
    eq, // same B, I, U or F ×n → B×n
    ne,
    lt, // same I, U or F ×n → B×n
    le,
    gt,
    ge,
    is_nan,      // F×n → B×n
    logical_and, // same B×n
    logical_or,
    logical_not, // B×n
    select,      // B×n, a, b of one type ×n → that type; no matrix
    // Composites and matrices.
    construct,           // 2-4 scalars or vectors of S totalling n → S×n; or C columns F×R → M C×R
    extract,             // S×n → S; M C×R → F×R. Literals: index.
    shuffle,             // one or two vectors of S → S×k. Literals: 2-4 component indexes.
    dot,                 // same F×n, n ≥ 2 → F
    vector_times_scalar, // F×n, n ≥ 2; F → F×n
    vector_times_matrix, // F×R; M C×R → F×C: HLSL's mul(M, v)
    // Math.
    round_even, // F×n
    sqrt,
    inverse_sqrt,
    exp2,
    sin,
    cos,
    mix, // x, y, a, same F×n
    // Derivatives.
    ddx, // F×n; fragment
    ddy,
    // Samples. Literals: the texture's slot.
    sample,       // F×2 → F×4; fragment
    sample_bias,  // F×2, bias F → F×4; fragment
    sample_grad,  // F×2, dx F×2, dy F×2 → F×4
    sample_level, // F×2, level F → F×4
    // Discard.
    discard_if, // B → none; fragment
    // Outputs.
    color_out,      // F, I or U ×n → none; fragment. Literals: target 0-3.
    depth_out,      // F → none; fragment
    position_out,   // F×4 → none; vertex, required
    point_size_out, // F → none; vertex
    varying_out,    // F, I or U ×n → none; vertex. Literals: location 0-15, Interpolation.
    // The loop. Its body is the instructions after loop_begin up to its loop_end; loops do not nest, and what the body
    // makes is read in it alone, but for its carries.
    loop_begin, // U count → U: the iteration's index, from 0 while it is below count
    loop_carry, // S×n → same: the initial value, then each iteration's loop_next; after the loop, its last. Only
                // directly after loop_begin or another loop_carry, its operand made before the loop
    loop_next,  // carry, its type → none: the carry's value in the next iteration; once for each carry
    loop_end,   // → none
    // Math: the depth slices of the added lights' grid are spaced by ratio.
    log2, // F×n
    // A shadow texture's comparison: level 0, so it may stand in a loop or after a discard_if.
    sample_compare,     // F×3 (u, v, layer), reference F → F: the share of the bilinear footprint whose depth passes
                        // the sampler's comparison with the reference. Literals: the shadow texture's slot.
    sample_array_level, // F×3 (u, v, layer), level F → F×4: explicit-LOD read of a 2D array texture (e.g. raw shadow
                        // depth for PCSS blocker search). Literals: the array texture's slot.
    // An output: the fragment's samples in a multisampled target.
    coverage_out, // U → none; fragment: bit n keeps the pixel's sample n, and a clear one leaves it as it was, color
                  // and depth. Without multisampling bit 0 alone counts. With early fragment tests a sample's depth
                  // is written before this
    // An input: the side of its primitive the fragment shows.
    front_facing, // → B; fragment: whether the primitive faces front by the pipeline's winding, a line's or point's
                  // always
    // A ray through the scene's top level, by a ray query: whether it meets an instance's triangle, every one taken
    // as opaque, between its least and greatest lengths. Not in a vertex program, as SDL_GPU binds a top level to
    // fragment and compute shaders only; a device without ray queries takes no program that declares one.
    ray_blocked, // origin and least length F×4, direction and greatest length F×4, mask U → B: an instance whose mask
                 // shares no bit of the mask's low 8 is not met. Literals: the ray scene's slot
    // A ray's candidates, by a ray query: a body, as a loop's, run for each hit between the ray's lengths on a triangle
    // of an instance that is not opaque, in no set order, until a hit is committed. A hit on an opaque instance is
    // committed at once, and the first committed hit ends the query; a body ray_nearest_end ends runs instead for each
    // such hit nearer than the one committed so far, and the nearest committed is kept. A body may stand in a loop; no
    // loop, body or ray_blocked stands in it, and what it makes is read in it alone.
    ray_candidates, // origin and least length F×4, direction and greatest length F×4, mask U → U×2: the candidate's
                    // instance's custom index (24 bits) and its triangle's index in its geometry. The mask as
                    // ray_blocked's. Literals: the ray scene's slot
    ray_candidate_barycentrics, // the open body's ray_candidates → F×2: the candidate's weights of its triangle's
                                // second and third vertices
    ray_candidates_end, // the open body's ray_candidates, commit B → B: the body's end, the candidate committed where
                        // commit is true; once every candidate has run, whether a hit was committed
    ray_nearest_end,    // the open body's ray_candidates, commit B → F: as ray_candidates_end, of a body that keeps the
                        // nearest committed hit; once every candidate has run, its length along the ray, -1 for none
    ray_nearest_hit_end, // the open body's ray_candidates, commit B → U×2: as ray_nearest_end, returning the bitcast
                         // length (or -1.0f) in x and the committed instance's custom index (0 for none) in y
    // A structured if: its body is the instructions after if_begin up to its if_end; ifs may nest up to max_if_depth
    // and may stand inside a loop, not inside a ray_candidates body. What the body makes is read in it alone, except
    // by the if_merges directly after its if_end.
    if_begin, // B cond → none: runs its body where cond is true
    if_end,   // → none: closes the open if_begin
    if_merge, // S×n before, S×n inside → same: directly after if_end or another if_merge; selects `before` (made
              // before the if_begin) when skipped or `inside` (made in or before the body) when taken
};
inline constexpr uint32_t op_count = 78;

enum class Interpolation : uint32_t { smooth, flat };

struct Instruction {
    Op op;
    bool exact; // NoContraction: F add, sub, mul, div, vector_times_scalar, dot and vector_times_matrix only
    Type type;
    uint8_t operand_count, literal_count;
    std::array<uint32_t, 4> operands, literals;
};

// The limits: SDL_GPU's per stage, Vulkan's least uniform buffer range, the instruction count and the loops.
inline constexpr uint32_t max_textures = 16;
inline constexpr uint32_t max_storage_buffers = 8;
inline constexpr uint32_t max_uniform_buffers = 4;
inline constexpr uint32_t max_uniform_rows = 256; // uvec4s: 4096 bytes, what SDL_GPU binds on Vulkan
inline constexpr uint32_t max_instructions = 65536;
inline constexpr uint32_t max_location = 15;
inline constexpr uint32_t max_target = 3;
inline constexpr uint32_t max_loops = 16; // a program's loops, one after another
inline constexpr uint32_t max_if_depth = 4;
inline constexpr uint32_t max_ifs = 64;
inline constexpr uint32_t max_ray_scenes = 1;
inline constexpr uint32_t max_ray_bodies = 16; // a program's ray_candidates bodies, one after another

// The validation errors.
enum class Code : uint8_t {
    out_of_memory,            // an emit could not store its instruction
    too_many_instructions,    // more than 65,536
    unknown_op,               // an Op past the last
    operand_out_of_range,     // an operand that is not an earlier instruction
    operand_not_value,        // an operand that is an output or a discard_if
    wrong_operand_count,      // an operand count other than the table's
    wrong_literal_count,      // a literal count other than the table's
    bad_type,                 // a malformed type, or none where a value is made
    operand_type,             // an operand of a type the operation does not take
    result_type,              // a result type the operands do not give
    literal_out_of_range,     // a location, target, interpolation, count, index, component or bool out of range
    shift_amount,             // a shift whose amount is a constant with a component of 32 or more
    wrong_stage,              // an operation outside its stage; early fragment tests on a vertex program
    undeclared_resource,      // a slot not declared
    too_many_resources,       // a declaration past its kind's limit
    duplicate_input,          // two inputs at one location; vertex_index, frag_coord or front_facing twice
    duplicate_output,         // two outputs at one target or location; a built-in output twice
    integer_not_flat,         // an I or U varying or varying_out not flat
    missing_position,         // a vertex program without position_out
    derivative_after_discard, // ddx, ddy, sample or sample_bias after a discard_if
    exact_not_arithmetic,     // the exact flag on another operation
    early_tests_with_depth,   // early fragment tests and a depth_out
                              // (wrong_stage also: a ray scene declared in a vertex program)
    loop_structure, // a loop_begin in a loop or past max_loops; a loop_carry, loop_next or loop_end outside one; a
                    // loop_carry not directly after loop_begin or a carry; a loop_next not of its loop's carry, or a
                    // second one; a loop_end before every carry's loop_next; a program that ends in a loop. A
                    // ray_candidates in a body or past max_ray_bodies; a ray_candidate_barycentrics,
                    // ray_candidates_end or ray_nearest_end not of the open body; a loop_begin, loop_next, loop_end or
                    // ray_blocked in a body; a program that ends in a body
    loop_scope,     // an operand made in a loop that has ended, but its carries, or in a body that has ended; a
                    // loop_carry's made in its loop
    not_in_loop,    // an output, discard_if, ddx, ddy, sample or sample_bias in a loop or a body
    texture_kind,   // a sample_compare of a texture that is not a shadow texture, or another sample of one that is
};
inline constexpr uint32_t code_count = 26;

inline constexpr uint32_t no_instruction = 0xFFFFFFFF;
inline constexpr uint8_t no_operand = 0xFF;

// instruction: the instruction's index, or no_instruction for a declaration or a program check. operand: the
// operand's or literal's index, or for a declaration the slot; no_operand when none.
struct Error {
    Code code;
    uint32_t instruction;
    uint8_t operand;
};

// The code's name, as in the table. "unknown" for a value past the last.
const char* describe(Code code);

// A validated program. Default-constructed or moved from, it is empty and not finished, and write_spirv refuses it.
class Program {
  public:
    Program() = default;
    Program(Program&& other) noexcept;
    Program& operator=(Program&& other) noexcept;
    Program(const Program&) = delete;
    Program& operator=(const Program&) = delete;

    bool finished() const { return finished_; }
    Stage stage() const { return stage_; }
    std::span<const Instruction> instructions() const { return {instructions_.data(), instructions_.size()}; }
    uint32_t textures() const { return textures_; }
    uint32_t shadow_textures() const { return shadow_textures_; } // a bit for each slot that is a shadow texture
    uint32_t array_textures() const { return array_textures_; }   // a bit for each slot that is a 2D array texture
    uint32_t storage_buffers() const { return storage_buffers_; }
    uint32_t ray_scenes() const { return ray_scenes_; }
    std::span<const uint32_t> uniform_rows() const { return {uniform_rows_.data(), uniform_count_}; } // per slot
    bool early_fragment_tests() const { return early_fragment_tests_; }

  private:
    friend class Builder;
    Vector<Instruction> instructions_;
    std::array<uint32_t, max_uniform_buffers> uniform_rows_{};
    uint32_t textures_ = 0, storage_buffers_ = 0, uniform_count_ = 0;
    uint32_t shadow_textures_ = 0;
    uint32_t array_textures_ = 0;
    uint32_t ray_scenes_ = 0;
    Stage stage_ = Stage::vertex;
    bool early_fragment_tests_ = false;
    bool finished_ = false;
};

class Builder {
  public:
    explicit Builder(Stage stage) : stage_(stage) {}
    Builder(Builder&&) noexcept = default;
    Builder& operator=(Builder&&) noexcept = default;
    Builder(const Builder&) = delete;
    Builder& operator=(const Builder&) = delete;

    // Each returns its slot: 0, 1, ... of its kind. Past the kind's limit, finish reports too_many_resources.
    uint32_t declare_texture();
    // A depth texture array read only by sample_compare, through a comparison sampler; its slot is among the
    // textures'.
    uint32_t declare_shadow_texture();
    // A 2D texture array read only by sample_array_level, through a regular sampler; its slot is among the textures'.
    uint32_t declare_array_texture();
    uint32_t declare_storage_buffer();
    // A top level read by ray_blocked and ray_candidates: a fragment program's, bound after its storage buffers.
    uint32_t declare_ray_scene();
    uint32_t declare_uniform_buffer(uint32_t rows); // rows: 1-256 uvec4s; the caller pushes at least rows * 16 bytes
    void set_early_fragment_tests();

    // Appends an instruction and returns its index. Fails nothing: an allocation that fails, and an instruction past
    // 65,536, are recorded (and the instruction not stored) for finish to report. Operands and literals past 4 are
    // counted, not stored, for finish to report.
    Value emit(Op op, Type result, std::span<const Value> operands = {}, std::span<const uint32_t> literals = {},
               bool exact = false);

    // Validates the program. SL_OK: *out holds it. SL_ERROR_INVALID_ARGUMENT: the first error, in *error when it is
    // not null (and a null out). SL_ERROR_OUT_OF_MEMORY: an emit could not store its instruction. *out is unchanged
    // unless SL_OK. Allocates nothing.
    [[nodiscard]] sl_result finish(Program* out, Error* error) &&;

  private:
    Vector<Instruction> instructions_;
    std::array<uint32_t, max_uniform_buffers> uniform_rows_{};
    uint32_t count_ = 0;                 // emitted, stored or not
    uint32_t unstored_ = no_instruction; // the first instruction an allocation failed for
    uint32_t textures_ = 0, storage_buffers_ = 0, uniform_count_ = 0;
    uint32_t shadow_textures_ = 0;
    uint32_t array_textures_ = 0;
    uint32_t ray_scenes_ = 0;
    Stage stage_;
    bool early_fragment_tests_ = false;
};

} // namespace sonar::material_ir
