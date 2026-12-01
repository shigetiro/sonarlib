// SPDX-License-Identifier: GPL-3.0-or-later
// The material IR's test programs, shared by material_ir_validate, material_ir_spirv and gpu_material_ir: the smallest
// module, one program per row of the operations table and scalar kind, the GPU test's cases and scenes, and programs at
// each resource limit. Every expected value here is a literal worked by hand; none is computed on the CPU.
#pragma once

#include <material_ir/ir.hpp>

#include <sonar/alloc.h>
#include <sonar/base/alloc.h>
#include <sonar/dev/alloc.h>
#include <sonar/result.h>

#include "sl_test.hpp"

#include <array>
#include <cstdint>
#include <initializer_list>
#include <span>

namespace sonar::material_ir::test {

// ---- Types and emitting ---------------------------------------------------------------------------------------------

constexpr Type vec(Scalar scalar, uint8_t rows) { return {scalar, rows, 1}; }
constexpr Type mat(uint8_t columns, uint8_t rows) { return {Scalar::f32, rows, columns}; }

inline constexpr Type B1 = vec(Scalar::boolean, 1), B2 = vec(Scalar::boolean, 2), B3 = vec(Scalar::boolean, 3),
                      B4 = vec(Scalar::boolean, 4);
inline constexpr Type I1 = vec(Scalar::i32, 1), I2 = vec(Scalar::i32, 2), I3 = vec(Scalar::i32, 3),
                      I4 = vec(Scalar::i32, 4);
inline constexpr Type U1 = vec(Scalar::u32, 1), U2 = vec(Scalar::u32, 2), U3 = vec(Scalar::u32, 3),
                      U4 = vec(Scalar::u32, 4);
inline constexpr Type F1 = vec(Scalar::f32, 1), F2 = vec(Scalar::f32, 2), F3 = vec(Scalar::f32, 3),
                      F4 = vec(Scalar::f32, 4);
inline constexpr Type M22 = mat(2, 2), M34 = mat(3, 4), M44 = mat(4, 4);

// Builder::emit with lists.
Value emit(Builder& b, Op op, Type type, std::initializer_list<Value> operands = {},
           std::initializer_list<uint32_t> literals = {}, bool exact = false);

// The target side and the pixel count.
inline constexpr uint32_t side = 8;
inline constexpr uint32_t pixels = side * side;

// ---- The GPU test's cases -------------------------------------------------------------------------------------------

// How a result is compared: bit for bit, within steps of the correctly rounded value, or within 2^-11.
enum class Check : uint8_t { exact, ulps, absolute };

// One operation drawn by the fragment harness, and written alone as its row's program. Each row of data is the
// operands' components in order, a matrix by columns, then the result's components; a boolean is 0 or 1. Pixel p
// takes row p % rows.
struct Case {
    const char* name;
    Op op;
    Type result;
    uint8_t operand_count;
    std::array<Type, 4> operands;
    uint8_t literal_count;
    std::array<uint32_t, 4> literals;
    Check check;
    std::array<uint32_t, 4> ulps; // Check::ulps: the steps allowed in each row
    std::span<const uint32_t> data;
};

std::span<const Case> cases();
uint32_t words(Type type);
uint32_t operand_words(const Case& c); // in each row
uint32_t result_words(const Case& c);  // in each row
uint32_t rows(const Case& c);

// ---- Programs -------------------------------------------------------------------------------------------------------
// Fragment programs write r32_uint targets unless noted; vertex programs cover the 8 × 8 target.

// 0: constant U [7], 1: color_out [0] (0): the 62 words of spirv_test.cpp's smallest_words.
void smallest(Builder& b);
// The harness: p = y · 8 + x from frag_coord, the case's operands from storage buffer 0 at p · operand_words, its
// operation, and result component c to target c (F and I by bitcast, B by select to 1 or 0).
void harness(Builder& b, const Case& c);
// The case's operation alone, on constants of its first row, written to target 0 (B by select).
void row(Builder& b, const Case& c);
// One triangle at NDC (-1, -1), (3, -1), (-1, 3) and depth z, from vertex_index; with corner nonzero, a smooth F×2
// varying at location 0 of (0, 0), (corner, 0) and (0, corner) at its corners (float bits).
void triangle(Builder& b, uint32_t z, uint32_t corner);
// frag_coord's x and y to targets 0 and 1.
void frag_coord_out(Builder& b);
// front_facing as 1 or 0 to target 0.
void front_facing_out(Builder& b);
// The word at p as F to target 0, an r32_float target.
void float_out(Builder& b);
// ne, eq, lt and is_nan of the words at p · 2 (a NaN) and p · 2 + 1 (1.0) to targets 0 to 3.
void nan_compares(Builder& b);
// a · a + c, a and c the words at p · 2 and p · 2 + 1, both operations marked exact or neither.
void exact_flag(Builder& b, bool marked);
// The fusing probe, on exact_operands' a and c: kind 0 is a · a + c, 1 dot((a, 1), (a, c)), 2 the first component of
// (a, 1) times the 2 × 2 matrix of columns (a, c) and (0, 0), 3 of (a, 1, 0, 0) times the 4 × 4 matrix whose first
// column is (a, c, 0, 0) and the rest 0; every float operation marked exact or none. In a fragment shader the operands
// are the words at p · 2 and p · 2 + 1 and the result goes to target 0; in a vertex shader they are words 0 and 1, the
// vertex is triangle's, and the result goes flat to varying 0, which fusing_out writes.
enum class Fusing : uint32_t { mul_add, dot, matrix2, matrix4 };
inline constexpr uint32_t fusing_kinds = 4;
inline constexpr uint32_t fusing_marked = 4, fusing_vertex = 8; // the arg's bits beside the kind
void fusing(Builder& b, uint32_t arg);
// Varying 0, flat, as F to target 0.
void fusing_out(Builder& b);
// ddx and ddy of the varying at location 0: ddx(u), ddy(u), ddx(v), ddy(v) to targets 0 to 3.
void derivatives(Builder& b);
// A sample of texture 0, read through round_even(clamp(s, 0, 1) · 255), its channels to targets 0 to 3. level and
// grad sample texel centres; implicit and bias sample the varying at location 0.
enum class Sampling : uint32_t { level0, grad0, level1, level2, level3, grad1, grad2, grad3, implicit, bias1, bias2 };
void sampling(Builder& b, Sampling sampling);
// Discards where x ^ y is odd; the survivors write 0xFFFFFFFF.
void discard_checker(Builder& b);
// Two loops one after the other: the first, x times, sums its index and makes p = 3p + 1 from 0; the second, y
// times, counts on from the sum. The count to target 0 and p to target 1.
void loops(Builder& b);
// The vertex stage: a point of size 1 at column vi & 7 and row vi >> 3, with flat varyings: 0 7 · vi + 1; 1 the U×2
// attribute at location 0; 2 storage buffer 0's word vi; 3 component 2 of uniform buffer 0's row vi & 1; 4 the
// alpha of texture 0 at level vi & 3; 5 -(vi & 1) as I; 6 the F attribute at location 1.
void points(Builder& b);
void points_first(Builder& b);  // varyings 0, 1 and 2 to targets 0 to 3
void points_second(Builder& b); // varyings 3 to 6 to targets 0 to 3
// Texture 0 and storage buffers 0 and 1: buffer 0's word p, buffer 1's, and the red channel at level 0.
void bindings_storage(Builder& b);
// Uniform buffers 0 (1 row) and 1 (2 rows) in each stage: the vertex program sends row 0's x of buffer 0 and
// row 1's x of buffer 1 as flat varyings 1 and 2; the fragment program writes its own two, then those.
void bindings_uniform_vertex(Builder& b);
void bindings_uniform_fragment(Builder& b);
// depth_out (frag_coord.x + 0.5) / 16, and 0 to target 0.
void depth_write(Builder& b);
// 1 to target 0.
void mark(Builder& b);
// coverage_out p & 15, and (1, 1, 1, 1) to target 0, an rgba8_unorm target of 4 samples: bit n keeps sample n.
void coverage(Builder& b);
// Discards odd columns and writes 0 to target 0, with early fragment tests or without.
void early_discard(Builder& b, bool early);
// Shadows. shadow_cast: depth_out (frag_coord.x + 0.5) / 16 and no color; shadow_cast_flat (a scene only): nothing
// at all. shadow_compare: discards column 7, then in a loop over layers 0 and 1 of shadow texture 0 adds (layer + 1)
// where 0.21875 ≤ the stored depth at the texel centre; the sum as U to target 0.
void shadow_cast(Builder& b);
void shadow_compare(Builder& b);
// The exact flag on each of its seven operations, and on no other.
void exact_seven(Builder& b);
// 16 textures, 8 storage buffers and 4 uniform buffers of 256 rows.
void limits(Builder& b, Stage stage);

// ---- Every program --------------------------------------------------------------------------------------------------

struct Listed {
    const char* kind; // "harness", "row", "scene" or "limit"
    const char* name;
    Stage stage;
    void (*build)(Builder& b, uint32_t arg);
    uint32_t arg;
    // A row's operation, the scalar of its first operand (of its value for an input, a constant or an output), and
    // its result's scalar.
    Op op;
    Scalar operand, result;
};

// Each case as the harness and as its row, then the rows the cases leave out, the scenes and the limits.
uint32_t program_count();
Listed program(uint32_t n);
// Builds and finishes the program.
sl_result make(const Listed& listed, Program* out, Error* error);
sl_result make(Stage stage, void (*build)(Builder& b), Program* out, Error* error);

// ---- The scenes' values ---------------------------------------------------------------------------------------------

// x + 0.5 as F, for x of 0 to 7.
extern const uint32_t half_texel[side];
// Level 0's red at column x and green at row y: x · 32 and y · 32.
extern const uint8_t level0_steps[side];
inline constexpr uint8_t level0_blue = 200, level0_alpha = 255;
// Levels 1 to 3's one color each.
extern const uint8_t level_colors[3][4];
// The points: 7 · vi + 1; the U×2 and F attributes; storage buffer 0; uniform buffer 0's two rows; the uniform's
// component 2 by vi & 1; the alpha at level vi & 3; -(vi & 1) by vi & 1.
extern const uint32_t point_index[pixels];
extern const uint32_t point_attribute_u2[pixels * 2];
extern const uint32_t point_attribute_f[pixels];
extern const uint32_t point_storage[pixels];
extern const uint32_t point_uniform[8];
extern const uint32_t point_uniform_z[2];
extern const uint32_t point_alpha[4];
extern const uint32_t point_negated[2];
// Storage buffers 0 and 1 of bindings_storage.
extern const uint32_t storage_a[pixels];
extern const uint32_t storage_b[pixels];
// The uniform buffers of bindings_uniform_*: the vertex's slot 0 (1 row) and slot 1 (2 rows), the fragment's.
extern const uint32_t vertex_uniform_0[4];
extern const uint32_t vertex_uniform_1[8];
extern const uint32_t fragment_uniform_0[4];
extern const uint32_t fragment_uniform_1[8];
// What bindings_uniform_fragment writes to targets 0 to 3.
extern const uint32_t uniform_expected[4];
// discard_checker's result at y · 8 + x.
extern const uint32_t checker[pixels];
// float_out's words, by p % 4.
extern const uint32_t float_words[4];
// nan_compares' operands and results.
extern const uint32_t nan_operands[2];
extern const uint32_t nan_expected[4];
// exact_flag's operands, and its marked result.
extern const uint32_t exact_operands[2];
inline constexpr uint32_t exact_marked_result = 0;
// derivatives' results, within 2^-12.
extern const uint32_t derivative_expected[4];
// shadow_compare's result by column, after shadow_cast into layer 0 and 0.28125 into layer 1.
extern const uint32_t shadow_compared[side];
// The depth scene's marks by column: 4 to 7. The early scenes' marks: none after E, the odd columns after C.
extern const uint32_t depth_marks[side];
extern const uint32_t odd_columns[side];
// The coverage scene's resolved channels by p & 15: 255 times the share of the mask's four bits set, within 1.
extern const uint32_t coverage_levels[16];
// Float bits used by the scenes.
inline constexpr uint32_t z_depth_pass = 0x3E900000; // 0.28125
inline constexpr uint32_t f0_21875 = 0x3E600000;
inline constexpr uint32_t z_half = 0x3F000000; // 0.5
inline constexpr uint32_t z_three_quarters = 0x3F400000;
inline constexpr uint32_t corner_two = 0x40000000;  // 2: 1/8 a pixel
inline constexpr uint32_t corner_four = 0x40800000; // 4: 2 texels a pixel

// ---- Allocation checks ----------------------------------------------------------------------------------------------

// Fails the case if the scope allocated through sl_mem without freeing all of it.
struct LeakCheck {
    sl_alloc_stats before = sl_mem_stats();
    ~LeakCheck() {
        const sl_alloc_stats after = sl_mem_stats();
        CHECK_EQ(after.bytes_live, before.bytes_live);
        CHECK_EQ(after.allocations - before.allocations, after.frees - before.frees);
    }
};

// While alive, the first n allocations through sl_mem succeed and every later one fails; frees still reach the
// system allocator.
struct FailFrom {
    static inline uint32_t remaining = 0;
    static inline bool failed = false;
    static void* alloc(void*, size_t size, size_t align) {
        if (remaining == 0) {
            failed = true;
            return nullptr;
        }
        --remaining;
        return sl_allocator_system()->alloc(nullptr, size, align);
    }
    static void release(void*, void* ptr, size_t size, size_t align) {
        sl_allocator_system()->free(nullptr, ptr, size, align);
    }
    const sl_allocator allocator{alloc, release, nullptr};
    explicit FailFrom(uint32_t n) {
        remaining = n;
        failed = false;
        sl_mem_set_allocator(&allocator);
    }
    ~FailFrom() { sl_mem_set_allocator(nullptr); }
    FailFrom(const FailFrom&) = delete;
    FailFrom& operator=(const FailFrom&) = delete;
};

} // namespace sonar::material_ir::test
