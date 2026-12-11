// SPDX-License-Identifier: GPL-3.0-or-later
// The material IR's test programs (programs.hpp). Float values are written as their bits; each name says its value.
#include "programs.hpp"

#include <utility>

namespace sonar::material_ir::test {
namespace {

// ---- Values ---------------------------------------------------------------------------------------------------------

// Floats.
constexpr uint32_t f0_0625 = 0x3D800000, f0_125 = 0x3E000000, f0_25 = 0x3E800000, f0_5 = 0x3F000000, f0_75 = 0x3F400000,
                   f0_875 = 0x3F600000, f1 = 0x3F800000, f1_5 = 0x3FC00000, f2 = 0x40000000, f2_25 = 0x40100000,
                   f2_5 = 0x40200000, f3 = 0x40400000, f3_5 = 0x40600000, f3_75 = 0x40700000, f4 = 0x40800000,
                   f5 = 0x40A00000, f6 = 0x40C00000, f7 = 0x40E00000, f8 = 0x41000000, f9 = 0x41100000,
                   f10 = 0x41200000, f11 = 0x41300000, f12 = 0x41400000, f17 = 0x41880000, f30 = 0x41F00000,
                   f70 = 0x428C0000, f110 = 0x42DC0000, f200_5 = 0x43488000, f255 = 0x437F0000, f1024 = 0x44800000;
constexpr uint32_t fm0_5 = 0xBF000000, fm0_75 = 0xBF400000, fm0_875 = 0xBF600000, fm1 = 0xBF800000, fm1_5 = 0xBFC00000,
                   fm2 = 0xC0000000, fm2_5 = 0xC0200000, fm3 = 0xC0400000;
constexpr uint32_t third = 0x3EAAAAAB;      // 1/3, correctly rounded
constexpr uint32_t root2 = 0x3FB504F3;      // √2
constexpr uint32_t inv_root2 = 0x3F3504F3;  // 1/√2
constexpr uint32_t four_root2 = 0x40B504F3; // 2^2.5
constexpr uint32_t half_pi = 0x3FC90FDB, pi = 0x40490FDB, neg_half_pi = 0xBFC90FDB, sixth_pi = 0x3F060A92;
constexpr uint32_t cos_sixth_pi = 0x3F5DB3D7; // √3/2
constexpr uint32_t qnan = 0x7FC00000;
// Two's complement integers.
constexpr uint32_t m1 = 0xFFFFFFFF, m2 = 0xFFFFFFFE, m3 = 0xFFFFFFFD, m4 = 0xFFFFFFFC, m5 = 0xFFFFFFFB, m7 = 0xFFFFFFF9,
                   m16 = 0xFFFFFFF0, m21 = 0xFFFFFFEB;

constexpr uint32_t smooth = static_cast<uint32_t>(Interpolation::smooth);
constexpr uint32_t flat = static_cast<uint32_t>(Interpolation::flat);

// ---- The cases' rows: operands, then results ------------------------------------------------------------------------

// Arithmetic.
constexpr uint32_t add_u[] = {2, 3, 5, m1, 1, 0};
constexpr uint32_t add_u4[] = {1, 2, 3, 4, 10, 20, 30, 40, 11, 22, 33, 44};
constexpr uint32_t add_i[] = {0x7FFFFFFF, 1, 0x80000000, m3, 5, 2};
constexpr uint32_t add_f[] = {f1_5, f2_25, f3_75, fm1, f0_25, fm0_75};
constexpr uint32_t sub_u[] = {0, 1, m1, 10, 3, 7};
constexpr uint32_t sub_i[] = {3, 5, m2, m3, m5, 2};
constexpr uint32_t sub_f[] = {f1, f0_25, f0_75, f0_5, f2, fm1_5};
constexpr uint32_t mul_u[] = {0x10000, 0x10000, 0, 3, 7, 21};
constexpr uint32_t mul_i[] = {m3, 7, m21, m1, m1, 1};
constexpr uint32_t mul_f[] = {f1_5, f2_5, f3_75, fm0_5, f4, fm2};
constexpr uint32_t div_f[] = {f1, f3, third, f6, f2, f3};
constexpr uint32_t neg_f[] = {f1_5, fm1_5, fm2, f2};
constexpr uint32_t neg_i[] = {5, m5, 0x80000000, 0x80000000};
constexpr uint32_t neg_u[] = {1, m1, 0, 0};
// Integer and bit. shl_u and shr_i shift by a U amount, shl_i and shr_u by an I amount.
constexpr uint32_t shl_u[] = {1, 31, 0x80000000, 3, 4, 0x30};
constexpr uint32_t shl_i[] = {m1, 4, m16, 5, 0, 5};
constexpr uint32_t shr_i[] = {0x80000000, 31, m1, m16, 2, m4};
constexpr uint32_t shr_u[] = {0x80000000, 31, 1, 0xF0, 4, 0xF};
constexpr uint32_t and_u[] = {0xF0F0, 0xFF00, 0xF000};
constexpr uint32_t and_i[] = {m1, 0x1234, 0x1234};
constexpr uint32_t or_u[] = {0xF0F0, 0x0F00, 0xFFF0};
constexpr uint32_t or_i[] = {0x80000000, 1, 0x80000001};
constexpr uint32_t xor_u[] = {0xFF00, 0x0FF0, 0xF0F0};
constexpr uint32_t xor_i[] = {m1, 0xF, m16};
constexpr uint32_t not_u[] = {0, m1, 0x0F0F0F0F, 0xF0F0F0F0};
constexpr uint32_t not_i[] = {0x7FFFFFFF, 0x80000000};
// Min, max, clamp, abs.
constexpr uint32_t min_i[] = {m1, 1, m1};
constexpr uint32_t min_u[] = {m1, 1, 1};
constexpr uint32_t min_f[] = {fm1, f1, fm1};
constexpr uint32_t max_i[] = {m1, 1, 1};
constexpr uint32_t max_u[] = {m1, 1, m1};
constexpr uint32_t max_f[] = {f0_5, f2_5, f2_5};
constexpr uint32_t clamp_i[] = {m5, m2, 3, m2, 7, m2, 3, 3, 1, m2, 3, 1};
constexpr uint32_t clamp_u[] = {m1, 2, 10, 10, 0, 2, 10, 2};
constexpr uint32_t clamp_f[] = {f1_5, 0, f1, f1, fm0_5, 0, f1, 0, f0_25, 0, f1, f0_25};
constexpr uint32_t abs_i[] = {m7, 7, 0x7FFFFFFF, 0x7FFFFFFF};
constexpr uint32_t abs_f[] = {fm2_5, f2_5, f0_75, f0_75};
// Conversions. 16777217 rounds to 16777216 to nearest even and toward zero alike.
constexpr uint32_t convert_f_i[] = {fm2_5, m2, f3_75, 3};
constexpr uint32_t convert_f_u[] = {f3_75, 3, f200_5, 200};
constexpr uint32_t convert_i_f[] = {m3, fm3, 12, f12};
constexpr uint32_t convert_u_f[] = {0x01000001, 0x4B800000, 5, f5};
constexpr uint32_t bitcast_f_u[] = {f1, f1};
constexpr uint32_t bitcast_u_f[] = {pi, pi};
constexpr uint32_t bitcast_f_i[] = {fm2_5, fm2_5};
constexpr uint32_t bitcast_i_f[] = {f0_75, f0_75};
constexpr uint32_t bitcast_i_u[] = {m1, m1};
constexpr uint32_t bitcast_u_i[] = {0x80000000, 0x80000000};
// Compares, logic, select.
constexpr uint32_t eq_b[] = {1, 1, 1, 0, 1, 0, 0, 0, 1};
constexpr uint32_t eq_i[] = {m1, m1, 1, m1, 1, 0};
constexpr uint32_t eq_u[] = {5, 5, 1, 5, 6, 0};
constexpr uint32_t eq_f[] = {f1_5, f1_5, 1, f1_5, f2_5, 0};
constexpr uint32_t ne_b[] = {1, 0, 1, 1, 1, 0};
constexpr uint32_t ne_i[] = {m1, 1, 1, 7, 7, 0};
constexpr uint32_t ne_u[] = {7, 7, 0, 7, 8, 1};
constexpr uint32_t ne_f[] = {f0_5, f0_5, 0, f0_5, f1, 1};
constexpr uint32_t lt_i[] = {m1, 1, 1, 1, m1, 0, 2, 2, 0};
constexpr uint32_t lt_u[] = {m1, 1, 0, 1, m1, 1, 2, 2, 0};
constexpr uint32_t lt_f[] = {fm1, f1, 1, f1, f1, 0, f2, fm1, 0};
constexpr uint32_t le_i[] = {2, 2, 1, 3, 2, 0, m5, 2, 1};
constexpr uint32_t le_u[] = {2, 2, 1, m1, 2, 0, 2, m1, 1};
constexpr uint32_t le_f[] = {f1, f1, 1, f2, f1, 0, fm2, f1, 1};
constexpr uint32_t gt_i[] = {1, m1, 1, m1, 1, 0, 2, 2, 0};
constexpr uint32_t gt_u[] = {m1, 1, 1, 1, m1, 0, 2, 2, 0};
constexpr uint32_t gt_f[] = {f2, f1, 1, f1, f1, 0, fm2, f1, 0};
constexpr uint32_t ge_i[] = {m1, m1, 1, m2, m1, 0, 3, m1, 1};
constexpr uint32_t ge_u[] = {0x80000000, 0x7FFFFFFF, 1, 0, 1, 0, 2, 2, 1};
constexpr uint32_t ge_f[] = {f1, f1, 1, f0_5, f1, 0, f2, fm2, 1};
constexpr uint32_t is_nan_f[] = {f1, 0, qnan, 1, 0, 0};
constexpr uint32_t and_b[] = {1, 1, 1, 1, 0, 0, 0, 1, 0, 0, 0, 0};
constexpr uint32_t or_b[] = {1, 1, 1, 1, 0, 1, 0, 1, 1, 0, 0, 0};
constexpr uint32_t not_b[] = {1, 0, 0, 1};
constexpr uint32_t select_u[] = {1, 5, 9, 5, 0, 5, 9, 9};
constexpr uint32_t select_i[] = {1, m1, 2, m1, 0, m1, 2, 2};
constexpr uint32_t select_f[] = {0, f1_5, f2_5, f2_5, 1, f1_5, f2_5, f1_5};
constexpr uint32_t select_b[] = {1, 1, 0, 1, 0, 1, 0, 0};
constexpr uint32_t select_u2[] = {1, 0, 10, 11, 20, 21, 10, 21};
// Composites and matrices. A matrix is its columns in order.
constexpr uint32_t construct_u[] = {1, 2, 3, 4, 1, 2, 3, 4};
constexpr uint32_t construct_i[] = {m1, 5, m1, 5};
constexpr uint32_t construct_f[] = {f1_5, f2_5, f3_5, f1_5, f2_5, f3_5};
constexpr uint32_t construct_b[] = {1, 0, 1, 0, 1, 0, 1, 0};
constexpr uint32_t extract_u[] = {10, 20, 30, 40, 30};
constexpr uint32_t extract_i[] = {m1, m2, m3, m1};
constexpr uint32_t extract_f[] = {f1_5, f2_5, f2_5};
constexpr uint32_t extract_b[] = {1, 0, 0};
constexpr uint32_t extract_m[] = {f1, f2, f3, f4, f3, f4};
constexpr uint32_t shuffle_u[] = {1, 2, 3, 4, 4, 3, 2, 1};
constexpr uint32_t shuffle_f[] = {f1_5, f2_5, f3_5, f4, f1_5, f4, f2_5};
constexpr uint32_t shuffle_i[] = {m1, m2, m3, m4, m3, m1};
constexpr uint32_t shuffle_b[] = {1, 0, 0, 0, 1};
constexpr uint32_t dot_f4[] = {f1, f2, f3, f4, f5, f6, f7, f8, f70};
constexpr uint32_t dot_f2[] = {f0_5, f2, f4, f0_25, f2_5};
constexpr uint32_t times_scalar[] = {f1, f2, f3, f0_5, f0_5, f1, f1_5};
constexpr uint32_t times_matrix_4[] = {f1, f2, f3, f4,  f1,  f2,  f3,  f4,  f5,  f6,
                                       f7, f8, f9, f10, f11, f12, f30, f70, f110};
constexpr uint32_t times_matrix_2[] = {f1, f2, f3, f4, f5, f6, f11, f17};
// Math. log2, sin and cos are within 2^-11 of these; π's sine and π/2's cosine are near 0.
constexpr uint32_t round_even_f[] = {f2_5, f2, f3_5, f4, fm2_5, fm2, f1_5, f2};
constexpr uint32_t sqrt_f[] = {f4, f2, f2, root2, f0_25, f0_5};
constexpr uint32_t inverse_sqrt_f[] = {f4, f0_5, f0_25, f2, f2, inv_root2};
constexpr uint32_t exp2_f[] = {0, f1, f1, f2, fm1, f0_5, f2_5, four_root2};
constexpr uint32_t log2_f[] = {f1, 0, f2, f1, f0_5, fm1, f8, f3, four_root2, f2_5};
constexpr uint32_t sin_f[] = {0, 0, half_pi, f1, pi, 0, neg_half_pi, fm1, sixth_pi, f0_5};
constexpr uint32_t cos_f[] = {0, f1, half_pi, 0, pi, fm1, neg_half_pi, 0, sixth_pi, cos_sixth_pi};
constexpr uint32_t mix_f[] = {f2, f10, f0_25, f4, 0, f8, f0_5, f4};

constexpr Case make_case(const char* name, Op op, Type result, std::initializer_list<Type> operands,
                         std::span<const uint32_t> data, std::initializer_list<uint32_t> literals = {},
                         Check check = Check::exact, std::array<uint32_t, 4> ulps = {}) {
    Case c{name, op, result, 0, {}, 0, {}, check, ulps, data};
    for (const Type t : operands) {
        c.operands[c.operand_count] = t;
        c.operand_count = static_cast<uint8_t>(c.operand_count + 1);
    }
    for (const uint32_t literal : literals) {
        c.literals[c.literal_count] = literal;
        c.literal_count = static_cast<uint8_t>(c.literal_count + 1);
    }
    return c;
}

// Vulkan's bounds: div 3, sqrt 5, inverse_sqrt 2, exp2 3 + 2|x| at 0, 1, -1 and 2.5.
const Case case_table[] = {
    make_case("add_u", Op::add, U1, {U1, U1}, add_u),
    make_case("add_u4", Op::add, U4, {U4, U4}, add_u4),
    make_case("add_i", Op::add, I1, {I1, I1}, add_i),
    make_case("add_f", Op::add, F1, {F1, F1}, add_f),
    make_case("sub_u", Op::sub, U1, {U1, U1}, sub_u),
    make_case("sub_i", Op::sub, I1, {I1, I1}, sub_i),
    make_case("sub_f", Op::sub, F1, {F1, F1}, sub_f),
    make_case("mul_u", Op::mul, U1, {U1, U1}, mul_u),
    make_case("mul_i", Op::mul, I1, {I1, I1}, mul_i),
    make_case("mul_f", Op::mul, F1, {F1, F1}, mul_f),
    make_case("div_f", Op::div, F1, {F1, F1}, div_f, {}, Check::ulps, {3, 3, 3, 3}),
    make_case("neg_f", Op::neg, F1, {F1}, neg_f),
    make_case("neg_i", Op::neg, I1, {I1}, neg_i),
    make_case("neg_u", Op::neg, U1, {U1}, neg_u),
    make_case("shl_u", Op::shl, U1, {U1, U1}, shl_u),
    make_case("shl_i", Op::shl, I1, {I1, I1}, shl_i),
    make_case("shr_i", Op::shr, I1, {I1, U1}, shr_i),
    make_case("shr_u", Op::shr, U1, {U1, I1}, shr_u),
    make_case("bit_and_u", Op::bit_and, U1, {U1, U1}, and_u),
    make_case("bit_and_i", Op::bit_and, I1, {I1, I1}, and_i),
    make_case("bit_or_u", Op::bit_or, U1, {U1, U1}, or_u),
    make_case("bit_or_i", Op::bit_or, I1, {I1, I1}, or_i),
    make_case("bit_xor_u", Op::bit_xor, U1, {U1, U1}, xor_u),
    make_case("bit_xor_i", Op::bit_xor, I1, {I1, I1}, xor_i),
    make_case("bit_not_u", Op::bit_not, U1, {U1}, not_u),
    make_case("bit_not_i", Op::bit_not, I1, {I1}, not_i),
    make_case("min_i", Op::min, I1, {I1, I1}, min_i),
    make_case("min_u", Op::min, U1, {U1, U1}, min_u),
    make_case("min_f", Op::min, F1, {F1, F1}, min_f),
    make_case("max_i", Op::max, I1, {I1, I1}, max_i),
    make_case("max_u", Op::max, U1, {U1, U1}, max_u),
    make_case("max_f", Op::max, F1, {F1, F1}, max_f),
    make_case("clamp_i", Op::clamp, I1, {I1, I1, I1}, clamp_i),
    make_case("clamp_u", Op::clamp, U1, {U1, U1, U1}, clamp_u),
    make_case("clamp_f", Op::clamp, F1, {F1, F1, F1}, clamp_f),
    make_case("abs_i", Op::abs, I1, {I1}, abs_i),
    make_case("abs_f", Op::abs, F1, {F1}, abs_f),
    make_case("convert_f_i", Op::convert, I1, {F1}, convert_f_i),
    make_case("convert_f_u", Op::convert, U1, {F1}, convert_f_u),
    make_case("convert_i_f", Op::convert, F1, {I1}, convert_i_f),
    make_case("convert_u_f", Op::convert, F1, {U1}, convert_u_f),
    make_case("bitcast_f_u", Op::bitcast, U1, {F1}, bitcast_f_u),
    make_case("bitcast_u_f", Op::bitcast, F1, {U1}, bitcast_u_f),
    make_case("bitcast_f_i", Op::bitcast, I1, {F1}, bitcast_f_i),
    make_case("bitcast_i_f", Op::bitcast, F1, {I1}, bitcast_i_f),
    make_case("bitcast_i_u", Op::bitcast, U1, {I1}, bitcast_i_u),
    make_case("bitcast_u_i", Op::bitcast, I1, {U1}, bitcast_u_i),
    make_case("eq_b", Op::eq, B1, {B1, B1}, eq_b),
    make_case("eq_i", Op::eq, B1, {I1, I1}, eq_i),
    make_case("eq_u", Op::eq, B1, {U1, U1}, eq_u),
    make_case("eq_f", Op::eq, B1, {F1, F1}, eq_f),
    make_case("ne_b", Op::ne, B1, {B1, B1}, ne_b),
    make_case("ne_i", Op::ne, B1, {I1, I1}, ne_i),
    make_case("ne_u", Op::ne, B1, {U1, U1}, ne_u),
    make_case("ne_f", Op::ne, B1, {F1, F1}, ne_f),
    make_case("lt_i", Op::lt, B1, {I1, I1}, lt_i),
    make_case("lt_u", Op::lt, B1, {U1, U1}, lt_u),
    make_case("lt_f", Op::lt, B1, {F1, F1}, lt_f),
    make_case("le_i", Op::le, B1, {I1, I1}, le_i),
    make_case("le_u", Op::le, B1, {U1, U1}, le_u),
    make_case("le_f", Op::le, B1, {F1, F1}, le_f),
    make_case("gt_i", Op::gt, B1, {I1, I1}, gt_i),
    make_case("gt_u", Op::gt, B1, {U1, U1}, gt_u),
    make_case("gt_f", Op::gt, B1, {F1, F1}, gt_f),
    make_case("ge_i", Op::ge, B1, {I1, I1}, ge_i),
    make_case("ge_u", Op::ge, B1, {U1, U1}, ge_u),
    make_case("ge_f", Op::ge, B1, {F1, F1}, ge_f),
    make_case("is_nan_f", Op::is_nan, B1, {F1}, is_nan_f),
    make_case("logical_and", Op::logical_and, B1, {B1, B1}, and_b),
    make_case("logical_or", Op::logical_or, B1, {B1, B1}, or_b),
    make_case("logical_not", Op::logical_not, B1, {B1}, not_b),
    make_case("select_u", Op::select, U1, {B1, U1, U1}, select_u),
    make_case("select_i", Op::select, I1, {B1, I1, I1}, select_i),
    make_case("select_f", Op::select, F1, {B1, F1, F1}, select_f),
    make_case("select_b", Op::select, B1, {B1, B1, B1}, select_b),
    make_case("select_u2", Op::select, U2, {B2, U2, U2}, select_u2),
    make_case("construct_u", Op::construct, U4, {U1, U1, U2}, construct_u),
    make_case("construct_i", Op::construct, I2, {I1, I1}, construct_i),
    make_case("construct_f", Op::construct, F3, {F2, F1}, construct_f),
    make_case("construct_b", Op::construct, B4, {B1, B1, B1, B1}, construct_b),
    make_case("extract_u", Op::extract, U1, {U4}, extract_u, {2}),
    make_case("extract_i", Op::extract, I1, {I3}, extract_i, {0}),
    make_case("extract_f", Op::extract, F1, {F2}, extract_f, {1}),
    make_case("extract_b", Op::extract, B1, {B2}, extract_b, {1}),
    make_case("extract_m", Op::extract, F2, {M22}, extract_m, {1}),
    make_case("shuffle_u", Op::shuffle, U4, {U4}, shuffle_u, {3, 2, 1, 0}),
    make_case("shuffle_f", Op::shuffle, F3, {F2, F2}, shuffle_f, {0, 3, 1}),
    make_case("shuffle_i", Op::shuffle, I2, {I2, I2}, shuffle_i, {2, 0}),
    make_case("shuffle_b", Op::shuffle, B3, {B2}, shuffle_b, {1, 1, 0}),
    make_case("dot_f4", Op::dot, F1, {F4, F4}, dot_f4),
    make_case("dot_f2", Op::dot, F1, {F2, F2}, dot_f2),
    make_case("vector_times_scalar", Op::vector_times_scalar, F3, {F3, F1}, times_scalar),
    make_case("vector_times_matrix_4", Op::vector_times_matrix, F3, {F4, M34}, times_matrix_4),
    make_case("vector_times_matrix_2", Op::vector_times_matrix, F2, {F2, M22}, times_matrix_2),
    make_case("round_even", Op::round_even, F1, {F1}, round_even_f),
    make_case("sqrt", Op::sqrt, F1, {F1}, sqrt_f, {}, Check::ulps, {5, 5, 5, 5}),
    make_case("inverse_sqrt", Op::inverse_sqrt, F1, {F1}, inverse_sqrt_f, {}, Check::ulps, {2, 2, 2, 2}),
    make_case("exp2", Op::exp2, F1, {F1}, exp2_f, {}, Check::ulps, {3, 5, 5, 8}),
    make_case("log2", Op::log2, F1, {F1}, log2_f, {}, Check::absolute),
    make_case("sin", Op::sin, F1, {F1}, sin_f, {}, Check::absolute),
    make_case("cos", Op::cos, F1, {F1}, cos_f, {}, Check::absolute),
    make_case("mix", Op::mix, F1, {F1, F1, F1}, mix_f),
};

// ---- Building blocks ------------------------------------------------------------------------------------------------

Value u32(Builder& b, uint32_t value) { return emit(b, Op::constant, U1, {}, {value}); }
Value f32(Builder& b, uint32_t bits) { return emit(b, Op::constant, F1, {}, {bits}); }

// A constant of every component the same.
Value splat(Builder& b, Type type, uint32_t bits) {
    const std::array<uint32_t, 4> literals{bits, bits, bits, bits};
    return b.emit(Op::constant, type, {}, {literals.data(), type.rows});
}

// One scalar to a r32_uint target: U as it is, F and I by bitcast, B as 1 or 0.
void write(Builder& b, Value value, Scalar scalar, uint32_t target) {
    Value word = value;
    if (scalar == Scalar::boolean) {
        const Value one = u32(b, 1);
        const Value zero = u32(b, 0);
        word = emit(b, Op::select, U1, {value, one, zero});
    } else if (scalar != Scalar::u32) {
        word = emit(b, Op::bitcast, U1, {value});
    }
    emit(b, Op::color_out, no_type, {word}, {target});
}

struct Pixel {
    Value frag_coord, x, y, p;
};

// x, y and p = y · 8 + x from frag_coord.
Pixel pixel(Builder& b) {
    Pixel px{};
    px.frag_coord = emit(b, Op::frag_coord, F4);
    const Value fx = emit(b, Op::extract, F1, {px.frag_coord}, {0});
    px.x = emit(b, Op::convert, U1, {fx});
    const Value fy = emit(b, Op::extract, F1, {px.frag_coord}, {1});
    px.y = emit(b, Op::convert, U1, {fy});
    const Value row = emit(b, Op::mul, U1, {px.y, u32(b, side)});
    px.p = emit(b, Op::add, U1, {row, px.x});
    return px;
}

// An operand of `type` at word base + offset of storage buffer 0: U as loaded, F and I by bitcast, B as nonzero, a
// matrix by its columns.
Value load(Builder& b, Value base, uint32_t offset, Type type) {
    if (type.columns > 1) {
        const Type column = vec(Scalar::f32, type.rows);
        std::array<Value, 4> columns{};
        for (uint32_t j = 0; j < type.columns; ++j) {
            columns[j] = load(b, base, offset + j * type.rows, column);
        }
        return b.emit(Op::construct, type, {columns.data(), type.columns});
    }
    const Value index = offset == 0 ? base : emit(b, Op::add, U1, {base, u32(b, offset)});
    const Type loaded = vec(Scalar::u32, type.rows);
    const Value value = emit(b, Op::storage_load, loaded, {index}, {0, type.rows});
    switch (type.scalar) {
    case Scalar::u32: return value;
    case Scalar::boolean: {
        const Value zero = splat(b, loaded, 0);
        return emit(b, Op::ne, type, {value, zero});
    }
    default: return emit(b, Op::bitcast, type, {value});
    }
}

// A constant of `type` from words, a matrix by its columns.
Value constant(Builder& b, Type type, std::span<const uint32_t> words) {
    if (type.columns > 1) {
        const Type column = vec(Scalar::f32, type.rows);
        std::array<Value, 4> columns{};
        for (uint32_t j = 0; j < type.columns; ++j) {
            columns[j] = b.emit(Op::constant, column, {}, words.subspan(j * type.rows, type.rows));
        }
        return b.emit(Op::construct, type, {columns.data(), type.columns});
    }
    return b.emit(Op::constant, type, {}, words.first(type.rows));
}

// Channel c of a sample, read as unorm8: round_even(clamp(s, 0, 1) · 255) as U.
Value channel(Builder& b, Value sample, uint32_t c) {
    const Value s = emit(b, Op::extract, F1, {sample}, {c});
    const Value lo = f32(b, 0);
    const Value hi = f32(b, f1);
    const Value clamped = emit(b, Op::clamp, F1, {s, lo, hi});
    const Value scaled = emit(b, Op::mul, F1, {clamped, f32(b, f255)});
    const Value rounded = emit(b, Op::round_even, F1, {scaled});
    return emit(b, Op::convert, U1, {rounded});
}

// Texel centres of the 8 × 8 texture: frag_coord.xy / 8.
Value texel_centres(Builder& b, Value frag_coord) {
    const Value xy = emit(b, Op::shuffle, F2, {frag_coord}, {0, 1});
    return emit(b, Op::vector_times_scalar, F2, {xy, f32(b, f0_125)});
}

// position_out (0, 0, 0, 1).
void origin(Builder& b) {
    const Value position = emit(b, Op::constant, F4, {}, {0, 0, 0, f1});
    emit(b, Op::position_out, no_type, {position});
}

// ---- The rows the cases leave out -----------------------------------------------------------------------------------

struct Extra {
    const char* name;
    Op op;
    Stage stage;
    Scalar scalar;
    uint32_t count; // storage_load's
};

constexpr Extra extras[] = {
    {"attribute_f", Op::attribute, Stage::vertex, Scalar::f32, 0},
    {"attribute_i", Op::attribute, Stage::vertex, Scalar::i32, 0},
    {"attribute_u", Op::attribute, Stage::vertex, Scalar::u32, 0},
    {"varying_f", Op::varying, Stage::fragment, Scalar::f32, 0},
    {"varying_i", Op::varying, Stage::fragment, Scalar::i32, 0},
    {"varying_u", Op::varying, Stage::fragment, Scalar::u32, 0},
    {"vertex_index", Op::vertex_index, Stage::vertex, Scalar::u32, 0},
    {"frag_coord", Op::frag_coord, Stage::fragment, Scalar::f32, 0},
    {"constant_b", Op::constant, Stage::fragment, Scalar::boolean, 0},
    {"constant_i", Op::constant, Stage::fragment, Scalar::i32, 0},
    {"constant_u", Op::constant, Stage::fragment, Scalar::u32, 0},
    {"constant_f", Op::constant, Stage::fragment, Scalar::f32, 0},
    {"storage_load_1", Op::storage_load, Stage::fragment, Scalar::u32, 1},
    {"storage_load_4", Op::storage_load, Stage::fragment, Scalar::u32, 4},
    {"uniform_load", Op::uniform_load, Stage::fragment, Scalar::u32, 0},
    {"ddx", Op::ddx, Stage::fragment, Scalar::f32, 0},
    {"ddy", Op::ddy, Stage::fragment, Scalar::f32, 0},
    {"sample", Op::sample, Stage::fragment, Scalar::f32, 0},
    {"sample_bias", Op::sample_bias, Stage::fragment, Scalar::f32, 0},
    {"sample_grad", Op::sample_grad, Stage::fragment, Scalar::f32, 0},
    {"sample_level", Op::sample_level, Stage::fragment, Scalar::f32, 0},
    {"sample_compare", Op::sample_compare, Stage::fragment, Scalar::f32, 0},
    {"sample_array_level", Op::sample_array_level, Stage::fragment, Scalar::f32, 0},
    {"ray_blocked", Op::ray_blocked, Stage::fragment, Scalar::f32, 0},
    {"ray_candidates", Op::ray_candidates, Stage::fragment, Scalar::u32, 0},
    {"ray_candidate_barycentrics", Op::ray_candidate_barycentrics, Stage::fragment, Scalar::f32, 0},
    {"ray_candidates_end", Op::ray_candidates_end, Stage::fragment, Scalar::boolean, 0},
    {"ray_nearest_end", Op::ray_nearest_end, Stage::fragment, Scalar::f32, 0},
    {"ray_nearest_hit_end", Op::ray_nearest_hit_end, Stage::fragment, Scalar::u32, 0},
    {"discard_if", Op::discard_if, Stage::fragment, Scalar::boolean, 0},
    {"color_out_f", Op::color_out, Stage::fragment, Scalar::f32, 0},
    {"color_out_i", Op::color_out, Stage::fragment, Scalar::i32, 0},
    {"color_out_u", Op::color_out, Stage::fragment, Scalar::u32, 0},
    {"depth_out", Op::depth_out, Stage::fragment, Scalar::f32, 0},
    {"coverage_out", Op::coverage_out, Stage::fragment, Scalar::u32, 0},
    {"position_out", Op::position_out, Stage::vertex, Scalar::f32, 0},
    {"point_size_out", Op::point_size_out, Stage::vertex, Scalar::f32, 0},
    {"varying_out_f", Op::varying_out, Stage::vertex, Scalar::f32, 0},
    {"varying_out_i", Op::varying_out, Stage::vertex, Scalar::i32, 0},
    {"varying_out_u", Op::varying_out, Stage::vertex, Scalar::u32, 0},
    {"loop_begin", Op::loop_begin, Stage::fragment, Scalar::u32, 0},
    {"loop_carry", Op::loop_carry, Stage::fragment, Scalar::u32, 0},
    {"loop_next", Op::loop_next, Stage::fragment, Scalar::u32, 0},
    {"loop_end", Op::loop_end, Stage::fragment, Scalar::u32, 0},
    {"if_begin", Op::if_begin, Stage::fragment, Scalar::u32, 0},
    {"if_end", Op::if_end, Stage::fragment, Scalar::u32, 0},
    {"if_merge", Op::if_merge, Stage::fragment, Scalar::u32, 0},
    {"front_facing", Op::front_facing, Stage::fragment, Scalar::boolean, 0},
};
constexpr uint32_t extra_count = sizeof(extras) / sizeof(extras[0]);

// Inputs at location 3, color_out at target 3 and varying_out at location 15: the last of each range. Each row's
// last store is the one spirv_test reads.
void extra_row(Builder& b, uint32_t n) {
    const Extra& e = extras[n];
    const Type pair = vec(e.scalar, 2);
    const uint32_t interpolation = e.scalar == Scalar::f32 ? smooth : flat;
    switch (e.op) {
    case Op::attribute: {
        origin(b);
        const Value a = emit(b, Op::attribute, pair, {}, {3});
        emit(b, Op::varying_out, no_type, {a}, {0, interpolation});
        break;
    }
    case Op::varying: {
        const Value v = emit(b, Op::varying, pair, {}, {3, interpolation});
        emit(b, Op::color_out, no_type, {v}, {0});
        break;
    }
    case Op::vertex_index: {
        origin(b);
        const Value vi = emit(b, Op::vertex_index, U1);
        emit(b, Op::varying_out, no_type, {vi}, {0, flat});
        break;
    }
    case Op::frag_coord: {
        const Value fc = emit(b, Op::frag_coord, F4);
        emit(b, Op::color_out, no_type, {fc}, {0});
        break;
    }
    case Op::front_facing: {
        const Value front = emit(b, Op::front_facing, B1);
        const Value one = u32(b, 1);
        const Value zero = u32(b, 0);
        emit(b, Op::color_out, no_type, {emit(b, Op::select, U1, {front, one, zero})}, {0});
        break;
    }
    case Op::constant: {
        Value c{};
        switch (e.scalar) {
        case Scalar::boolean: {
            const Value flags = emit(b, Op::constant, B2, {}, {1, 0});
            const Value ones = splat(b, U2, 1);
            const Value zeros = splat(b, U2, 0);
            c = emit(b, Op::select, U2, {flags, ones, zeros});
            break;
        }
        case Scalar::i32: c = emit(b, Op::constant, I1, {}, {m7}); break;
        case Scalar::u32: c = emit(b, Op::constant, U3, {}, {1, 2, 3}); break;
        default: c = emit(b, Op::constant, F4, {}, {f0_5, f1, f1_5, f2}); break;
        }
        emit(b, Op::color_out, no_type, {c}, {0});
        break;
    }
    case Op::storage_load: {
        b.declare_storage_buffer();
        const Value index = u32(b, 5);
        const Value words =
            emit(b, Op::storage_load, vec(Scalar::u32, static_cast<uint8_t>(e.count)), {index}, {0, e.count});
        emit(b, Op::color_out, no_type, {words}, {0});
        break;
    }
    case Op::uniform_load: {
        b.declare_uniform_buffer(2);
        const Value row = u32(b, 1);
        const Value words = emit(b, Op::uniform_load, U4, {row}, {0});
        emit(b, Op::color_out, no_type, {words}, {0});
        break;
    }
    case Op::ddx:
    case Op::ddy: {
        const Value v = emit(b, Op::varying, F2, {}, {0, smooth});
        const Value d = emit(b, e.op, F2, {v});
        emit(b, Op::color_out, no_type, {d}, {0});
        break;
    }
    case Op::sample:
    case Op::sample_bias:
    case Op::sample_grad:
    case Op::sample_level: {
        b.declare_texture();
        const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
        Value s{};
        if (e.op == Op::sample) {
            s = emit(b, Op::sample, F4, {uv}, {0});
        } else if (e.op == Op::sample_bias) {
            s = emit(b, Op::sample_bias, F4, {uv, f32(b, f1)}, {0});
        } else if (e.op == Op::sample_grad) {
            const Value dx = emit(b, Op::constant, F2, {}, {f0_25, 0});
            const Value dy = emit(b, Op::constant, F2, {}, {0, f0_25});
            s = emit(b, Op::sample_grad, F4, {uv, dx, dy}, {0});
        } else {
            s = emit(b, Op::sample_level, F4, {uv, f32(b, f2)}, {0});
        }
        emit(b, Op::color_out, no_type, {s}, {0});
        break;
    }
    case Op::sample_compare: {
        // A color texture at slot 0 and the shadow texture at 1, so both kinds are declared.
        b.declare_texture();
        const uint32_t shadow = b.declare_shadow_texture();
        const Value coords = emit(b, Op::varying, F3, {}, {0, smooth});
        const Value s = emit(b, Op::sample_compare, F1, {coords, f32(b, f0_5)}, {shadow});
        emit(b, Op::color_out, no_type, {s}, {0});
        break;
    }
    case Op::sample_array_level: {
        // A color texture at slot 0 and the 2D array texture at 1, so both kinds are declared.
        b.declare_texture();
        const uint32_t arr = b.declare_array_texture();
        const Value coords = emit(b, Op::varying, F3, {}, {0, smooth});
        const Value s = emit(b, Op::sample_array_level, F4, {coords, f32(b, 0)}, {arr});
        emit(b, Op::color_out, no_type, {s}, {0});
        break;
    }
    case Op::ray_blocked: {
        // A texture and a storage buffer first, so the scene binds after both: binding 2.
        b.declare_texture();
        b.declare_storage_buffer();
        const uint32_t scene = b.declare_ray_scene();
        const Value from = emit(b, Op::varying, F4, {}, {0, smooth});
        const Value toward = emit(b, Op::constant, F4, {}, {0, 0, fm1, f2});
        const Value blocked = emit(b, Op::ray_blocked, B1, {from, toward, u32(b, 0xFF)}, {scene});
        const Value lit = emit(b, Op::select, U1, {blocked, u32(b, 0), u32(b, 1)});
        emit(b, Op::color_out, no_type, {lit}, {0});
        break;
    }
    case Op::ray_candidates:
    case Op::ray_candidate_barycentrics:
    case Op::ray_candidates_end: {
        // The body's three rows are one program: a candidate committed where its instance's word of storage buffer 0
        // is not 0 and its first weight is below one half; a hit, opaque or committed, writes 0, none 1.
        b.declare_storage_buffer();
        const uint32_t scene = b.declare_ray_scene();
        const Value from = emit(b, Op::varying, F4, {}, {0, smooth});
        const Value toward = emit(b, Op::constant, F4, {}, {0, 0, fm1, f2});
        const Value candidate = emit(b, Op::ray_candidates, U2, {from, toward, u32(b, 0xFF)}, {scene});
        const Value weights = emit(b, Op::ray_candidate_barycentrics, F2, {candidate});
        const Value word = emit(b, Op::storage_load, U1, {emit(b, Op::extract, U1, {candidate}, {0})}, {0, 1});
        const Value near = emit(b, Op::lt, B1, {emit(b, Op::extract, F1, {weights}, {0}), f32(b, f0_5)});
        const Value commit = emit(b, Op::logical_and, B1, {near, emit(b, Op::ne, B1, {word, u32(b, 0)})});
        const Value blocked = emit(b, Op::ray_candidates_end, B1, {candidate, commit});
        const Value lit = emit(b, Op::select, U1, {blocked, u32(b, 0), u32(b, 1)});
        emit(b, Op::color_out, no_type, {lit}, {0});
        break;
    }
    case Op::ray_nearest_end: {
        // The same body kept to the nearest committed hit: its length along the ray, -1 for none, is written out.
        b.declare_storage_buffer();
        const uint32_t scene = b.declare_ray_scene();
        const Value from = emit(b, Op::varying, F4, {}, {0, smooth});
        const Value toward = emit(b, Op::constant, F4, {}, {0, 0, fm1, f2});
        const Value candidate = emit(b, Op::ray_candidates, U2, {from, toward, u32(b, 0xFF)}, {scene});
        const Value word = emit(b, Op::storage_load, U1, {emit(b, Op::extract, U1, {candidate}, {0})}, {0, 1});
        const Value commit = emit(b, Op::ne, B1, {word, u32(b, 0)});
        const Value nearest = emit(b, Op::ray_nearest_end, F1, {candidate, commit});
        emit(b, Op::color_out, no_type, {nearest}, {0});
        break;
    }
    case Op::ray_nearest_hit_end: {
        b.declare_storage_buffer();
        const uint32_t scene = b.declare_ray_scene();
        const Value from = emit(b, Op::varying, F4, {}, {0, smooth});
        const Value toward = emit(b, Op::constant, F4, {}, {0, 0, fm1, f2});
        const Value candidate = emit(b, Op::ray_candidates, U2, {from, toward, u32(b, 0xFF)}, {scene});
        const Value word = emit(b, Op::storage_load, U1, {emit(b, Op::extract, U1, {candidate}, {0})}, {0, 1});
        const Value commit = emit(b, Op::ne, B1, {word, u32(b, 0)});
        const Value hit_pair = emit(b, Op::ray_nearest_hit_end, U2, {candidate, commit});
        emit(b, Op::color_out, no_type, {emit(b, Op::extract, U1, {hit_pair}, {0})}, {0});
        break;
    }
    case Op::discard_if: {
        const Value v = emit(b, Op::varying, F1, {}, {0, smooth});
        const Value below = emit(b, Op::lt, B1, {v, f32(b, f0_5)});
        emit(b, Op::discard_if, no_type, {below});
        emit(b, Op::color_out, no_type, {u32(b, 1)}, {0});
        break;
    }
    case Op::color_out: {
        const uint32_t second = e.scalar == Scalar::f32 ? f2 : 2;
        const uint32_t first = e.scalar == Scalar::f32 ? f1 : e.scalar == Scalar::i32 ? m1 : 1;
        const Value c = emit(b, Op::constant, pair, {}, {first, second});
        emit(b, Op::color_out, no_type, {c}, {3});
        break;
    }
    case Op::depth_out: emit(b, Op::depth_out, no_type, {f32(b, f0_5)}); break;
    case Op::coverage_out: emit(b, Op::coverage_out, no_type, {u32(b, 5)}); break;
    case Op::position_out: origin(b); break;
    case Op::point_size_out:
        origin(b);
        emit(b, Op::point_size_out, no_type, {f32(b, f1)});
        break;
    case Op::varying_out: {
        origin(b);
        const uint32_t value = e.scalar == Scalar::f32 ? f1_5 : 9;
        const Value c = splat(b, vec(e.scalar, 3), value);
        emit(b, Op::varying_out, no_type, {c}, {15, interpolation});
        break;
    }
    case Op::loop_begin:
    case Op::loop_carry:
    case Op::loop_next:
    case Op::loop_end: {
        // The loop's four rows are one program: s = 0, then s + i for i below 5; s after it, 10, to target 0.
        const Value count = u32(b, 5);
        const Value zero = u32(b, 0);
        const Value i = emit(b, Op::loop_begin, U1, {count});
        const Value sum = emit(b, Op::loop_carry, U1, {zero});
        emit(b, Op::loop_next, no_type, {sum, emit(b, Op::add, U1, {sum, i})});
        emit(b, Op::loop_end, no_type);
        emit(b, Op::color_out, no_type, {sum}, {0});
        break;
    }
    case Op::if_begin:
    case Op::if_end:
    case Op::if_merge: {
        const Value v = emit(b, Op::varying, U1, {}, {0, flat});
        const Value cond = emit(b, Op::gt, B1, {v, u32(b, 0)});
        const Value zero = u32(b, 0);
        emit(b, Op::if_begin, no_type, {cond});
        const Value inc = emit(b, Op::add, U1, {v, u32(b, 1)});
        emit(b, Op::if_end, no_type);
        const Value res = emit(b, Op::if_merge, U1, {zero, inc});
        emit(b, Op::color_out, no_type, {res}, {0});
        break;
    }
    default: break;
    }
}

// ---- The scenes -----------------------------------------------------------------------------------------------------

struct Scene {
    const char* name;
    Stage stage;
    void (*build)(Builder& b, uint32_t arg);
    uint32_t arg;
};

const Scene scenes[] = {
    {"smallest", Stage::fragment, [](Builder& b, uint32_t) { smallest(b); }, 0},
    {"triangle", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, 0, 0); }, 0},
    {"triangle_depth_pass", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, z_depth_pass, 0); }, 0},
    {"triangle_half", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, z_half, 0); }, 0},
    {"triangle_three_quarters", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, z_three_quarters, 0); }, 0},
    {"triangle_corner_two", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, 0, corner_two); }, 0},
    {"triangle_corner_four", Stage::vertex, [](Builder& b, uint32_t) { triangle(b, 0, corner_four); }, 0},
    {"frag_coord_out", Stage::fragment, [](Builder& b, uint32_t) { frag_coord_out(b); }, 0},
    {"front_facing_out", Stage::fragment, [](Builder& b, uint32_t) { front_facing_out(b); }, 0},
    {"float_out", Stage::fragment, [](Builder& b, uint32_t) { float_out(b); }, 0},
    {"nan_compares", Stage::fragment, [](Builder& b, uint32_t) { nan_compares(b); }, 0},
    {"exact_marked", Stage::fragment, [](Builder& b, uint32_t) { exact_flag(b, true); }, 0},
    {"exact_unmarked", Stage::fragment, [](Builder& b, uint32_t) { exact_flag(b, false); }, 0},
    {"derivatives", Stage::fragment, [](Builder& b, uint32_t) { derivatives(b); }, 0},
    {"sampling_level0", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 0},
    {"sampling_grad0", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 1},
    {"sampling_level1", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 2},
    {"sampling_level2", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 3},
    {"sampling_level3", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 4},
    {"sampling_grad1", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 5},
    {"sampling_grad2", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 6},
    {"sampling_grad3", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 7},
    {"sampling_implicit", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 8},
    {"sampling_bias1", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 9},
    {"sampling_bias2", Stage::fragment, [](Builder& b, uint32_t s) { sampling(b, Sampling{s}); }, 10},
    {"discard_checker", Stage::fragment, [](Builder& b, uint32_t) { discard_checker(b); }, 0},
    {"loops", Stage::fragment, [](Builder& b, uint32_t) { loops(b); }, 0},
    {"points", Stage::vertex, [](Builder& b, uint32_t) { points(b); }, 0},
    {"points_first", Stage::fragment, [](Builder& b, uint32_t) { points_first(b); }, 0},
    {"points_second", Stage::fragment, [](Builder& b, uint32_t) { points_second(b); }, 0},
    {"bindings_storage", Stage::fragment, [](Builder& b, uint32_t) { bindings_storage(b); }, 0},
    {"bindings_uniform_vertex", Stage::vertex, [](Builder& b, uint32_t) { bindings_uniform_vertex(b); }, 0},
    {"bindings_uniform_fragment", Stage::fragment, [](Builder& b, uint32_t) { bindings_uniform_fragment(b); }, 0},
    {"depth_write", Stage::fragment, [](Builder& b, uint32_t) { depth_write(b); }, 0},
    {"mark", Stage::fragment, [](Builder& b, uint32_t) { mark(b); }, 0},
    {"coverage", Stage::fragment, [](Builder& b, uint32_t) { coverage(b); }, 0},
    {"early_discard_e", Stage::fragment, [](Builder& b, uint32_t) { early_discard(b, true); }, 0},
    {"early_discard_c", Stage::fragment, [](Builder& b, uint32_t) { early_discard(b, false); }, 0},
    {"shadow_cast", Stage::fragment, [](Builder& b, uint32_t) { shadow_cast(b); }, 0},
    {"shadow_cast_flat", Stage::fragment, [](Builder&, uint32_t) {}, 0},
    {"shadow_compare", Stage::fragment, [](Builder& b, uint32_t) { shadow_compare(b); }, 0},
    {"exact_seven", Stage::fragment, [](Builder& b, uint32_t) { exact_seven(b); }, 0},
    {"fusing_mul_add_marked", Stage::fragment, fusing, uint32_t(Fusing::mul_add) | fusing_marked},
    {"fusing_mul_add_unmarked", Stage::fragment, fusing, uint32_t(Fusing::mul_add)},
    {"fusing_dot_marked", Stage::fragment, fusing, uint32_t(Fusing::dot) | fusing_marked},
    {"fusing_dot_unmarked", Stage::fragment, fusing, uint32_t(Fusing::dot)},
    {"fusing_matrix2_marked", Stage::fragment, fusing, uint32_t(Fusing::matrix2) | fusing_marked},
    {"fusing_matrix2_unmarked", Stage::fragment, fusing, uint32_t(Fusing::matrix2)},
    {"fusing_matrix4_marked", Stage::fragment, fusing, uint32_t(Fusing::matrix4) | fusing_marked},
    {"fusing_matrix4_unmarked", Stage::fragment, fusing, uint32_t(Fusing::matrix4)},
    {"fusing_mul_add_marked_vertex", Stage::vertex, fusing, uint32_t(Fusing::mul_add) | fusing_marked | fusing_vertex},
    {"fusing_mul_add_unmarked_vertex", Stage::vertex, fusing, uint32_t(Fusing::mul_add) | fusing_vertex},
    {"fusing_dot_marked_vertex", Stage::vertex, fusing, uint32_t(Fusing::dot) | fusing_marked | fusing_vertex},
    {"fusing_dot_unmarked_vertex", Stage::vertex, fusing, uint32_t(Fusing::dot) | fusing_vertex},
    {"fusing_matrix2_marked_vertex", Stage::vertex, fusing, uint32_t(Fusing::matrix2) | fusing_marked | fusing_vertex},
    {"fusing_matrix2_unmarked_vertex", Stage::vertex, fusing, uint32_t(Fusing::matrix2) | fusing_vertex},
    {"fusing_matrix4_marked_vertex", Stage::vertex, fusing, uint32_t(Fusing::matrix4) | fusing_marked | fusing_vertex},
    {"fusing_matrix4_unmarked_vertex", Stage::vertex, fusing, uint32_t(Fusing::matrix4) | fusing_vertex},
    {"fusing_out", Stage::fragment, [](Builder& b, uint32_t) { fusing_out(b); }, 0},
};
constexpr uint32_t scene_count = sizeof(scenes) / sizeof(scenes[0]);

const Scene limit_programs[] = {
    {"limits_vertex", Stage::vertex, [](Builder& b, uint32_t) { limits(b, Stage::vertex); }, 0},
    {"limits_fragment", Stage::fragment, [](Builder& b, uint32_t) { limits(b, Stage::fragment); }, 0},
};
constexpr uint32_t limit_count = sizeof(limit_programs) / sizeof(limit_programs[0]);

} // namespace

// ---- Emitting and the cases -----------------------------------------------------------------------------------------

Value emit(Builder& b, Op op, Type type, std::initializer_list<Value> operands,
           std::initializer_list<uint32_t> literals, bool exact) {
    return b.emit(op, type, {operands.begin(), operands.size()}, {literals.begin(), literals.size()}, exact);
}

std::span<const Case> cases() { return case_table; }

uint32_t words(Type type) { return uint32_t{type.rows} * uint32_t{type.columns}; }

uint32_t operand_words(const Case& c) {
    uint32_t n = 0;
    for (uint32_t k = 0; k < c.operand_count; ++k) {
        n += words(c.operands[k]);
    }
    return n;
}

uint32_t result_words(const Case& c) { return words(c.result); }

uint32_t rows(const Case& c) { return static_cast<uint32_t>(c.data.size()) / (operand_words(c) + result_words(c)); }

// ---- Programs -------------------------------------------------------------------------------------------------------

void smallest(Builder& b) {
    const Value seven = emit(b, Op::constant, U1, {}, {7});
    emit(b, Op::color_out, no_type, {seven}, {0});
}

void harness(Builder& b, const Case& c) {
    b.declare_storage_buffer();
    const Pixel px = pixel(b);
    const Value base = emit(b, Op::mul, U1, {px.p, u32(b, operand_words(c))});
    std::array<Value, 4> operands{};
    uint32_t offset = 0;
    for (uint32_t k = 0; k < c.operand_count; ++k) {
        operands[k] = load(b, base, offset, c.operands[k]);
        offset += words(c.operands[k]);
    }
    const Value result =
        b.emit(c.op, c.result, {operands.data(), c.operand_count}, {c.literals.data(), c.literal_count});
    const Type component = vec(c.result.scalar, 1);
    for (uint32_t j = 0; j < c.result.rows; ++j) {
        const Value v = c.result.rows == 1 ? result : emit(b, Op::extract, component, {result}, {j});
        write(b, v, c.result.scalar, j);
    }
}

void row(Builder& b, const Case& c) {
    std::array<Value, 4> operands{};
    uint32_t offset = 0;
    for (uint32_t k = 0; k < c.operand_count; ++k) {
        operands[k] = constant(b, c.operands[k], c.data.subspan(offset));
        offset += words(c.operands[k]);
    }
    Value result = b.emit(c.op, c.result, {operands.data(), c.operand_count}, {c.literals.data(), c.literal_count});
    if (c.result.scalar == Scalar::boolean) {
        const Type word = vec(Scalar::u32, c.result.rows);
        const Value ones = splat(b, word, 1);
        const Value zeros = splat(b, word, 0);
        result = emit(b, Op::select, word, {result, ones, zeros});
    }
    emit(b, Op::color_out, no_type, {result}, {0});
}

void triangle(Builder& b, uint32_t z, uint32_t corner) {
    const Value vi = emit(b, Op::vertex_index, U1);
    const Value first = emit(b, Op::eq, B1, {vi, u32(b, 1)});
    const Value second = emit(b, Op::eq, B1, {vi, u32(b, 2)});
    const Value three = f32(b, f3);
    const Value minus_one = f32(b, fm1);
    const Value x = emit(b, Op::select, F1, {first, three, minus_one});
    const Value y = emit(b, Op::select, F1, {second, three, minus_one});
    const Value depth = f32(b, z);
    const Value w = f32(b, f1);
    const Value position = emit(b, Op::construct, F4, {x, y, depth, w});
    emit(b, Op::position_out, no_type, {position});
    if (corner != 0) {
        const Value k = f32(b, corner);
        const Value zero = f32(b, 0);
        const Value u = emit(b, Op::select, F1, {first, k, zero});
        const Value v = emit(b, Op::select, F1, {second, k, zero});
        const Value uv = emit(b, Op::construct, F2, {u, v});
        emit(b, Op::varying_out, no_type, {uv}, {0, smooth});
    }
}

void frag_coord_out(Builder& b) {
    const Value fc = emit(b, Op::frag_coord, F4);
    for (uint32_t c = 0; c < 2; ++c) {
        write(b, emit(b, Op::extract, F1, {fc}, {c}), Scalar::f32, c);
    }
}

void front_facing_out(Builder& b) { write(b, emit(b, Op::front_facing, B1), Scalar::boolean, 0); }

void float_out(Builder& b) {
    b.declare_storage_buffer();
    const Pixel px = pixel(b);
    const Value word = emit(b, Op::storage_load, U1, {px.p}, {0, 1});
    const Value value = emit(b, Op::bitcast, F1, {word});
    emit(b, Op::color_out, no_type, {value}, {0});
}

void nan_compares(Builder& b) {
    b.declare_storage_buffer();
    const Pixel px = pixel(b);
    const Value base = emit(b, Op::mul, U1, {px.p, u32(b, 2)});
    const Value a = load(b, base, 0, F1);
    const Value c = load(b, base, 1, F1);
    write(b, emit(b, Op::ne, B1, {a, c}), Scalar::boolean, 0);
    write(b, emit(b, Op::eq, B1, {a, c}), Scalar::boolean, 1);
    write(b, emit(b, Op::lt, B1, {a, c}), Scalar::boolean, 2);
    write(b, emit(b, Op::is_nan, B1, {a}), Scalar::boolean, 3);
}

void exact_flag(Builder& b, bool marked) {
    b.declare_storage_buffer();
    const Pixel px = pixel(b);
    const Value base = emit(b, Op::mul, U1, {px.p, u32(b, 2)});
    const Value a = load(b, base, 0, F1);
    const Value c = load(b, base, 1, F1);
    const Value square = emit(b, Op::mul, F1, {a, a}, {}, marked);
    const Value sum = emit(b, Op::add, F1, {square, c}, {}, marked);
    write(b, sum, Scalar::f32, 0);
}

void fusing(Builder& b, uint32_t arg) {
    const auto kind = static_cast<Fusing>(arg & 3u);
    const bool marked = (arg & fusing_marked) != 0;
    const bool vertex = (arg & fusing_vertex) != 0;
    b.declare_storage_buffer();
    Value base{};
    if (vertex) {
        triangle(b, 0, 0);
        base = u32(b, 0);
    } else {
        base = emit(b, Op::mul, U1, {pixel(b).p, u32(b, 2)});
    }
    const Value a = load(b, base, 0, F1);
    const Value c = load(b, base, 1, F1);
    const Value one = f32(b, f1);
    const Value zero = f32(b, 0);
    Value result{};
    switch (kind) {
    case Fusing::mul_add:
        result = emit(b, Op::add, F1, {emit(b, Op::mul, F1, {a, a}, {}, marked), c}, {}, marked);
        break;
    case Fusing::dot:
        result = emit(b, Op::dot, F1, {emit(b, Op::construct, F2, {a, one}), emit(b, Op::construct, F2, {a, c})}, {},
                      marked);
        break;
    case Fusing::matrix2: {
        const Value m = emit(b, Op::construct, M22, {emit(b, Op::construct, F2, {a, c}), splat(b, F2, 0)});
        const Value v = emit(b, Op::construct, F2, {a, one});
        result = emit(b, Op::extract, F1, {emit(b, Op::vector_times_matrix, F2, {v, m}, {}, marked)}, {0});
        break;
    }
    case Fusing::matrix4: {
        const Value rest = splat(b, F4, 0);
        const Value m = emit(b, Op::construct, M44, {emit(b, Op::construct, F4, {a, c, zero, zero}), rest, rest, rest});
        const Value v = emit(b, Op::construct, F4, {a, one, zero, zero});
        result = emit(b, Op::extract, F1, {emit(b, Op::vector_times_matrix, F4, {v, m}, {}, marked)}, {0});
        break;
    }
    }
    if (vertex) {
        emit(b, Op::varying_out, no_type, {result}, {0, flat});
    } else {
        write(b, result, Scalar::f32, 0);
    }
}

void fusing_out(Builder& b) { write(b, emit(b, Op::varying, F1, {}, {0, flat}), Scalar::f32, 0); }

void derivatives(Builder& b) {
    const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
    const Value u = emit(b, Op::extract, F1, {uv}, {0});
    const Value v = emit(b, Op::extract, F1, {uv}, {1});
    write(b, emit(b, Op::ddx, F1, {u}), Scalar::f32, 0);
    write(b, emit(b, Op::ddy, F1, {u}), Scalar::f32, 1);
    write(b, emit(b, Op::ddx, F1, {v}), Scalar::f32, 2);
    write(b, emit(b, Op::ddy, F1, {v}), Scalar::f32, 3);
}

void sampling(Builder& b, Sampling sampling) {
    b.declare_texture();
    Value s{};
    switch (sampling) {
    case Sampling::implicit:
    case Sampling::bias1:
    case Sampling::bias2: {
        const Value uv = emit(b, Op::varying, F2, {}, {0, smooth});
        if (sampling == Sampling::implicit) {
            s = emit(b, Op::sample, F4, {uv}, {0});
        } else {
            const Value bias = f32(b, sampling == Sampling::bias1 ? f1 : f2);
            s = emit(b, Op::sample_bias, F4, {uv, bias}, {0});
        }
        break;
    }
    default: {
        const Value fc = emit(b, Op::frag_coord, F4);
        const Value uv = texel_centres(b, fc);
        uint32_t level = 0, gradient = 0; // gradient: 2^L / 8, or 0
        switch (sampling) {
        case Sampling::level1: level = f1; break;
        case Sampling::level2: level = f2; break;
        case Sampling::level3: level = f3; break;
        case Sampling::grad1: gradient = f0_25; break;
        case Sampling::grad2: gradient = f0_5; break;
        case Sampling::grad3: gradient = f1; break;
        default: break;
        }
        const bool grad = sampling == Sampling::grad0 || sampling == Sampling::grad1 || sampling == Sampling::grad2 ||
                          sampling == Sampling::grad3;
        if (grad) {
            const Value dx = emit(b, Op::constant, F2, {}, {gradient, 0});
            const Value dy = emit(b, Op::constant, F2, {}, {0, gradient});
            s = emit(b, Op::sample_grad, F4, {uv, dx, dy}, {0});
        } else {
            s = emit(b, Op::sample_level, F4, {uv, f32(b, level)}, {0});
        }
        break;
    }
    }
    for (uint32_t c = 0; c < 4; ++c) {
        emit(b, Op::color_out, no_type, {channel(b, s, c)}, {c});
    }
}

void discard_checker(Builder& b) {
    const Pixel px = pixel(b);
    const Value parity = emit(b, Op::bit_xor, U1, {px.x, px.y});
    const Value odd = emit(b, Op::bit_and, U1, {parity, u32(b, 1)});
    const Value discard = emit(b, Op::ne, B1, {odd, u32(b, 0)});
    emit(b, Op::discard_if, no_type, {discard});
    emit(b, Op::color_out, no_type, {u32(b, 0xFFFFFFFF)}, {0});
}

void loops(Builder& b) {
    const Pixel px = pixel(b);
    const Value zero = u32(b, 0);
    const Value i = emit(b, Op::loop_begin, U1, {px.x});
    const Value sum = emit(b, Op::loop_carry, U1, {zero});
    const Value power = emit(b, Op::loop_carry, U1, {zero});
    const Value tripled = emit(b, Op::mul, U1, {power, u32(b, 3)});
    emit(b, Op::loop_next, no_type, {power, emit(b, Op::add, U1, {tripled, u32(b, 1)})});
    emit(b, Op::loop_next, no_type, {sum, emit(b, Op::add, U1, {sum, i})});
    emit(b, Op::loop_end, no_type);
    emit(b, Op::loop_begin, U1, {px.y});
    const Value counted = emit(b, Op::loop_carry, U1, {sum});
    emit(b, Op::loop_next, no_type, {counted, emit(b, Op::add, U1, {counted, u32(b, 1)})});
    emit(b, Op::loop_end, no_type);
    emit(b, Op::color_out, no_type, {counted}, {0});
    emit(b, Op::color_out, no_type, {power}, {1});
}

void points(Builder& b) {
    b.declare_texture();
    b.declare_storage_buffer();
    b.declare_uniform_buffer(2);
    const Value vi = emit(b, Op::vertex_index, U1);
    const Value one = u32(b, 1);
    // The pixel centre of column vi & 7 and row vi >> 3: x = column / 4 - 0.875, y = 0.875 - row / 4.
    const Value column = emit(b, Op::convert, F1, {emit(b, Op::bit_and, U1, {vi, u32(b, 7)})});
    const Value line = emit(b, Op::convert, F1, {emit(b, Op::shr, U1, {vi, u32(b, 3)})});
    const Value quarter = f32(b, f0_25);
    const Value x = emit(b, Op::add, F1, {emit(b, Op::mul, F1, {column, quarter}), f32(b, fm0_875)});
    const Value y = emit(b, Op::sub, F1, {f32(b, f0_875), emit(b, Op::mul, F1, {line, quarter})});
    const Value depth = f32(b, 0);
    const Value w = f32(b, f1);
    emit(b, Op::position_out, no_type, {emit(b, Op::construct, F4, {x, y, depth, w})});
    emit(b, Op::point_size_out, no_type, {f32(b, f1)});
    // 0: 7 · vi + 1.
    const Value index = emit(b, Op::add, U1, {emit(b, Op::mul, U1, {vi, u32(b, 7)}), one});
    emit(b, Op::varying_out, no_type, {index}, {0, flat});
    // 1: the U×2 attribute at location 0.
    emit(b, Op::varying_out, no_type, {emit(b, Op::attribute, U2, {}, {0})}, {1, flat});
    // 2: storage buffer 0's word vi.
    emit(b, Op::varying_out, no_type, {emit(b, Op::storage_load, U1, {vi}, {0, 1})}, {2, flat});
    // 3: component 2 of uniform buffer 0's row vi & 1.
    const Value parity = emit(b, Op::bit_and, U1, {vi, one});
    const Value uniform = emit(b, Op::uniform_load, U4, {parity}, {0});
    emit(b, Op::varying_out, no_type, {emit(b, Op::extract, U1, {uniform}, {2})}, {3, flat});
    // 4: the alpha of texture 0 at level vi & 3.
    const Value level = emit(b, Op::convert, F1, {emit(b, Op::bit_and, U1, {vi, u32(b, 3)})});
    const Value s = emit(b, Op::sample_level, F4, {splat(b, F2, f0_5), level}, {0});
    emit(b, Op::varying_out, no_type, {channel(b, s, 3)}, {4, flat});
    // 5: -(vi & 1) as I.
    const Value negated = emit(b, Op::neg, I1, {emit(b, Op::bitcast, I1, {parity})});
    emit(b, Op::varying_out, no_type, {negated}, {5, flat});
    // 6: the F attribute at location 1.
    emit(b, Op::varying_out, no_type, {emit(b, Op::attribute, F1, {}, {1})}, {6, flat});
}

void points_first(Builder& b) {
    const Value index = emit(b, Op::varying, U1, {}, {0, flat});
    const Value attribute = emit(b, Op::varying, U2, {}, {1, flat});
    const Value storage = emit(b, Op::varying, U1, {}, {2, flat});
    write(b, index, Scalar::u32, 0);
    write(b, emit(b, Op::extract, U1, {attribute}, {0}), Scalar::u32, 1);
    write(b, emit(b, Op::extract, U1, {attribute}, {1}), Scalar::u32, 2);
    write(b, storage, Scalar::u32, 3);
}

void points_second(Builder& b) {
    const Value uniform = emit(b, Op::varying, U1, {}, {3, flat});
    const Value alpha = emit(b, Op::varying, U1, {}, {4, flat});
    const Value negated = emit(b, Op::varying, I1, {}, {5, flat});
    const Value attribute = emit(b, Op::varying, F1, {}, {6, flat});
    write(b, uniform, Scalar::u32, 0);
    write(b, alpha, Scalar::u32, 1);
    write(b, negated, Scalar::i32, 2);
    write(b, attribute, Scalar::f32, 3);
}

void bindings_storage(Builder& b) {
    b.declare_texture();
    b.declare_storage_buffer();
    b.declare_storage_buffer();
    const Pixel px = pixel(b);
    write(b, emit(b, Op::storage_load, U1, {px.p}, {0, 1}), Scalar::u32, 0);
    write(b, emit(b, Op::storage_load, U1, {px.p}, {1, 1}), Scalar::u32, 1);
    const Value uv = texel_centres(b, px.frag_coord);
    const Value s = emit(b, Op::sample_level, F4, {uv, f32(b, 0)}, {0});
    write(b, channel(b, s, 0), Scalar::u32, 2);
}

void bindings_uniform_vertex(Builder& b) {
    b.declare_uniform_buffer(1);
    b.declare_uniform_buffer(2);
    triangle(b, 0, 0);
    const Value first = emit(b, Op::uniform_load, U4, {u32(b, 0)}, {0});
    const Value second = emit(b, Op::uniform_load, U4, {u32(b, 1)}, {1});
    emit(b, Op::varying_out, no_type, {emit(b, Op::extract, U1, {first}, {0})}, {1, flat});
    emit(b, Op::varying_out, no_type, {emit(b, Op::extract, U1, {second}, {0})}, {2, flat});
}

void bindings_uniform_fragment(Builder& b) {
    b.declare_uniform_buffer(1);
    b.declare_uniform_buffer(2);
    const Value first = emit(b, Op::uniform_load, U4, {u32(b, 0)}, {0});
    const Value second = emit(b, Op::uniform_load, U4, {u32(b, 1)}, {1});
    write(b, emit(b, Op::extract, U1, {first}, {0}), Scalar::u32, 0);
    write(b, emit(b, Op::extract, U1, {second}, {0}), Scalar::u32, 1);
    write(b, emit(b, Op::varying, U1, {}, {1, flat}), Scalar::u32, 2);
    write(b, emit(b, Op::varying, U1, {}, {2, flat}), Scalar::u32, 3);
}

void depth_write(Builder& b) {
    const Value fc = emit(b, Op::frag_coord, F4);
    const Value x = emit(b, Op::extract, F1, {fc}, {0});
    const Value shifted = emit(b, Op::add, F1, {x, f32(b, f0_5)});
    emit(b, Op::depth_out, no_type, {emit(b, Op::mul, F1, {shifted, f32(b, f0_0625)})});
    emit(b, Op::color_out, no_type, {u32(b, 0)}, {0});
}

void mark(Builder& b) { emit(b, Op::color_out, no_type, {u32(b, 1)}, {0}); }

void coverage(Builder& b) {
    const Pixel px = pixel(b);
    const Value mask = emit(b, Op::bit_and, U1, {px.p, u32(b, 15)});
    emit(b, Op::coverage_out, no_type, {mask});
    emit(b, Op::color_out, no_type, {splat(b, F4, f1)}, {0});
}

void early_discard(Builder& b, bool early) {
    if (early) {
        b.set_early_fragment_tests();
    }
    const Pixel px = pixel(b);
    const Value odd = emit(b, Op::bit_and, U1, {px.x, u32(b, 1)});
    emit(b, Op::discard_if, no_type, {emit(b, Op::ne, B1, {odd, u32(b, 0)})});
    emit(b, Op::color_out, no_type, {u32(b, 0)}, {0});
}

void shadow_cast(Builder& b) {
    const Value fc = emit(b, Op::frag_coord, F4);
    const Value x = emit(b, Op::extract, F1, {fc}, {0});
    const Value shifted = emit(b, Op::add, F1, {x, f32(b, f0_5)});
    emit(b, Op::depth_out, no_type, {emit(b, Op::mul, F1, {shifted, f32(b, f0_0625)})});
}

void shadow_compare(Builder& b) {
    const uint32_t shadow = b.declare_shadow_texture();
    const Pixel px = pixel(b);
    emit(b, Op::discard_if, no_type, {emit(b, Op::eq, B1, {px.x, u32(b, side - 1)})});
    const Value uv = texel_centres(b, px.frag_coord);
    const Value u = emit(b, Op::extract, F1, {uv}, {0});
    const Value v = emit(b, Op::extract, F1, {uv}, {1});
    const Value reference = f32(b, f0_21875);
    const Value zero = f32(b, 0);
    const Value i = emit(b, Op::loop_begin, U1, {u32(b, 2)});
    const Value sum = emit(b, Op::loop_carry, F1, {zero});
    const Value layer = emit(b, Op::convert, F1, {i});
    const Value coords = emit(b, Op::construct, F3, {u, v, layer});
    const Value passed = emit(b, Op::sample_compare, F1, {coords, reference}, {shadow});
    const Value weight = emit(b, Op::add, F1, {layer, f32(b, f1)});
    emit(b, Op::loop_next, no_type, {sum, emit(b, Op::add, F1, {sum, emit(b, Op::mul, F1, {passed, weight})})});
    emit(b, Op::loop_end, no_type);
    emit(b, Op::color_out, no_type, {emit(b, Op::convert, U1, {sum})}, {0});
}

void exact_seven(Builder& b) {
    const Value a = f32(b, f1_5);
    const Value c = f32(b, f2_5);
    const Value v = emit(b, Op::constant, F2, {}, {f1, f2});
    const Value w = emit(b, Op::constant, F2, {}, {f3, f4});
    const Value m = emit(b, Op::construct, M22, {v, w});
    const Value sum = emit(b, Op::add, F1, {a, c}, {}, true);
    emit(b, Op::sub, F1, {a, c}, {}, true);
    emit(b, Op::mul, F1, {a, c}, {}, true);
    emit(b, Op::div, F1, {a, c}, {}, true);
    const Value scaled = emit(b, Op::vector_times_scalar, F2, {v, a}, {}, true);
    emit(b, Op::dot, F1, {v, w}, {}, true);
    const Value product = emit(b, Op::vector_times_matrix, F2, {v, m}, {}, true);
    const Value unmarked = emit(b, Op::add, F1, {a, c});
    emit(b, Op::color_out, no_type, {sum}, {0});
    emit(b, Op::color_out, no_type, {scaled}, {1});
    emit(b, Op::color_out, no_type, {product}, {2});
    emit(b, Op::color_out, no_type, {unmarked}, {3});
}

void limits(Builder& b, Stage stage) {
    for (uint32_t k = 0; k < max_textures; ++k) {
        b.declare_texture();
    }
    for (uint32_t k = 0; k < max_storage_buffers; ++k) {
        b.declare_storage_buffer();
    }
    for (uint32_t k = 0; k < max_uniform_buffers; ++k) {
        b.declare_uniform_buffer(max_uniform_rows);
    }
    const Value s = emit(b, Op::sample_level, F4, {splat(b, F2, f0_5), f32(b, 0)}, {max_textures - 1});
    const Value word = emit(b, Op::storage_load, U1, {u32(b, 0)}, {max_storage_buffers - 1, 1});
    const Value row = emit(b, Op::uniform_load, U4, {u32(b, max_uniform_rows - 1)}, {max_uniform_buffers - 1});
    if (stage == Stage::vertex) {
        emit(b, Op::position_out, no_type, {s});
        emit(b, Op::varying_out, no_type, {word}, {0, flat});
        emit(b, Op::varying_out, no_type, {row}, {1, flat});
    } else {
        emit(b, Op::color_out, no_type, {s}, {0});
        emit(b, Op::color_out, no_type, {word}, {1});
        emit(b, Op::color_out, no_type, {row}, {2});
    }
}

// ---- Every program --------------------------------------------------------------------------------------------------

uint32_t program_count() { return 2 * static_cast<uint32_t>(cases().size()) + extra_count + scene_count + limit_count; }

Listed program(uint32_t n) {
    const auto all = cases();
    const auto count = static_cast<uint32_t>(all.size());
    if (n < 2 * count) {
        const Case& c = all[n % count];
        Listed listed{"harness", c.name, Stage::fragment,      [](Builder& b, uint32_t k) { harness(b, cases()[k]); },
                      n % count, c.op,   c.operands[0].scalar, c.result.scalar};
        if (n >= count) {
            listed.kind = "row";
            listed.build = [](Builder& b, uint32_t k) { row(b, cases()[k]); };
        }
        return listed;
    }
    n -= 2 * count;
    if (n < extra_count) {
        const Extra& e = extras[n];
        return {"row", e.name, e.stage, extra_row, n, e.op, e.scalar, e.scalar};
    }
    n -= extra_count;
    const bool scene = n < scene_count;
    const Scene& s = scene ? scenes[n] : limit_programs[n - scene_count];
    return {scene ? "scene" : "limit", s.name, s.stage, s.build, s.arg, Op::constant, Scalar::none, Scalar::none};
}

sl_result make(const Listed& listed, Program* out, Error* error) {
    Builder b(listed.stage);
    listed.build(b, listed.arg);
    return std::move(b).finish(out, error);
}

sl_result make(Stage stage, void (*build)(Builder& b), Program* out, Error* error) {
    Builder b(stage);
    build(b);
    return std::move(b).finish(out, error);
}

// ---- The scenes' values ---------------------------------------------------------------------------------------------

const uint32_t half_texel[side] = {0x3F000000, 0x3FC00000, 0x40200000, 0x40600000,
                                   0x40900000, 0x40B00000, 0x40D00000, 0x40F00000};
const uint8_t level0_steps[side] = {0, 32, 64, 96, 128, 160, 192, 224};
const uint8_t level_colors[3][4] = {{10, 20, 30, 40}, {50, 60, 70, 80}, {90, 100, 110, 120}};

const uint32_t point_index[pixels] = {
    1,     8,     0xF,   0x16,  0x1D,  0x24,  0x2B,  0x32,  0x39,  0x40,  0x47,  0x4E,  0x55,  0x5C,  0x63,  0x6A,
    0x71,  0x78,  0x7F,  0x86,  0x8D,  0x94,  0x9B,  0xA2,  0xA9,  0xB0,  0xB7,  0xBE,  0xC5,  0xCC,  0xD3,  0xDA,
    0xE1,  0xE8,  0xEF,  0xF6,  0xFD,  0x104, 0x10B, 0x112, 0x119, 0x120, 0x127, 0x12E, 0x135, 0x13C, 0x143, 0x14A,
    0x151, 0x158, 0x15F, 0x166, 0x16D, 0x174, 0x17B, 0x182, 0x189, 0x190, 0x197, 0x19E, 0x1A5, 0x1AC, 0x1B3, 0x1BA,
};
const uint32_t point_attribute_u2[pixels * 2] = {
    0x1000, 0xFFFF0000, 0x1003, 0xFFFF0001, 0x1006, 0xFFFF0002, 0x1009, 0xFFFF0003, 0x100C, 0xFFFF0004,
    0x100F, 0xFFFF0005, 0x1012, 0xFFFF0006, 0x1015, 0xFFFF0007, 0x1018, 0xFFFF0008, 0x101B, 0xFFFF0009,
    0x101E, 0xFFFF000A, 0x1021, 0xFFFF000B, 0x1024, 0xFFFF000C, 0x1027, 0xFFFF000D, 0x102A, 0xFFFF000E,
    0x102D, 0xFFFF000F, 0x1030, 0xFFFF0010, 0x1033, 0xFFFF0011, 0x1036, 0xFFFF0012, 0x1039, 0xFFFF0013,
    0x103C, 0xFFFF0014, 0x103F, 0xFFFF0015, 0x1042, 0xFFFF0016, 0x1045, 0xFFFF0017, 0x1048, 0xFFFF0018,
    0x104B, 0xFFFF0019, 0x104E, 0xFFFF001A, 0x1051, 0xFFFF001B, 0x1054, 0xFFFF001C, 0x1057, 0xFFFF001D,
    0x105A, 0xFFFF001E, 0x105D, 0xFFFF001F, 0x1060, 0xFFFF0020, 0x1063, 0xFFFF0021, 0x1066, 0xFFFF0022,
    0x1069, 0xFFFF0023, 0x106C, 0xFFFF0024, 0x106F, 0xFFFF0025, 0x1072, 0xFFFF0026, 0x1075, 0xFFFF0027,
    0x1078, 0xFFFF0028, 0x107B, 0xFFFF0029, 0x107E, 0xFFFF002A, 0x1081, 0xFFFF002B, 0x1084, 0xFFFF002C,
    0x1087, 0xFFFF002D, 0x108A, 0xFFFF002E, 0x108D, 0xFFFF002F, 0x1090, 0xFFFF0030, 0x1093, 0xFFFF0031,
    0x1096, 0xFFFF0032, 0x1099, 0xFFFF0033, 0x109C, 0xFFFF0034, 0x109F, 0xFFFF0035, 0x10A2, 0xFFFF0036,
    0x10A5, 0xFFFF0037, 0x10A8, 0xFFFF0038, 0x10AB, 0xFFFF0039, 0x10AE, 0xFFFF003A, 0x10B1, 0xFFFF003B,
    0x10B4, 0xFFFF003C, 0x10B7, 0xFFFF003D, 0x10BA, 0xFFFF003E, 0x10BD, 0xFFFF003F,
};
// vi / 4 - 4.
const uint32_t point_attribute_f[pixels] = {
    0xC0800000, 0xC0700000, 0xC0600000, 0xC0500000, 0xC0400000, 0xC0300000, 0xC0200000, 0xC0100000,
    0xC0000000, 0xBFE00000, 0xBFC00000, 0xBFA00000, 0xBF800000, 0xBF400000, 0xBF000000, 0xBE800000,
    0,          0x3E800000, 0x3F000000, 0x3F400000, 0x3F800000, 0x3FA00000, 0x3FC00000, 0x3FE00000,
    0x40000000, 0x40100000, 0x40200000, 0x40300000, 0x40400000, 0x40500000, 0x40600000, 0x40700000,
    0x40800000, 0x40880000, 0x40900000, 0x40980000, 0x40A00000, 0x40A80000, 0x40B00000, 0x40B80000,
    0x40C00000, 0x40C80000, 0x40D00000, 0x40D80000, 0x40E00000, 0x40E80000, 0x40F00000, 0x40F80000,
    0x41000000, 0x41040000, 0x41080000, 0x410C0000, 0x41100000, 0x41140000, 0x41180000, 0x411C0000,
    0x41200000, 0x41240000, 0x41280000, 0x412C0000, 0x41300000, 0x41340000, 0x41380000, 0x413C0000,
};
const uint32_t point_storage[pixels] = {
    0xC0DE0000, 0xC0DE0005, 0xC0DE000A, 0xC0DE000F, 0xC0DE0014, 0xC0DE0019, 0xC0DE001E, 0xC0DE0023,
    0xC0DE0028, 0xC0DE002D, 0xC0DE0032, 0xC0DE0037, 0xC0DE003C, 0xC0DE0041, 0xC0DE0046, 0xC0DE004B,
    0xC0DE0050, 0xC0DE0055, 0xC0DE005A, 0xC0DE005F, 0xC0DE0064, 0xC0DE0069, 0xC0DE006E, 0xC0DE0073,
    0xC0DE0078, 0xC0DE007D, 0xC0DE0082, 0xC0DE0087, 0xC0DE008C, 0xC0DE0091, 0xC0DE0096, 0xC0DE009B,
    0xC0DE00A0, 0xC0DE00A5, 0xC0DE00AA, 0xC0DE00AF, 0xC0DE00B4, 0xC0DE00B9, 0xC0DE00BE, 0xC0DE00C3,
    0xC0DE00C8, 0xC0DE00CD, 0xC0DE00D2, 0xC0DE00D7, 0xC0DE00DC, 0xC0DE00E1, 0xC0DE00E6, 0xC0DE00EB,
    0xC0DE00F0, 0xC0DE00F5, 0xC0DE00FA, 0xC0DE00FF, 0xC0DE0104, 0xC0DE0109, 0xC0DE010E, 0xC0DE0113,
    0xC0DE0118, 0xC0DE011D, 0xC0DE0122, 0xC0DE0127, 0xC0DE012C, 0xC0DE0131, 0xC0DE0136, 0xC0DE013B,
};
const uint32_t point_uniform[8] = {0x10, 0x11, 0x12, 0x13, 0x20, 0x21, 0x22, 0x23};
const uint32_t point_uniform_z[2] = {0x12, 0x22};
const uint32_t point_alpha[4] = {255, 40, 80, 120};
const uint32_t point_negated[2] = {0, 0xFFFFFFFF};

const uint32_t storage_a[pixels] = {
    0x5A000000, 0x5A000001, 0x5A000002, 0x5A000003, 0x5A000004, 0x5A000005, 0x5A000006, 0x5A000007,
    0x5A000008, 0x5A000009, 0x5A00000A, 0x5A00000B, 0x5A00000C, 0x5A00000D, 0x5A00000E, 0x5A00000F,
    0x5A000010, 0x5A000011, 0x5A000012, 0x5A000013, 0x5A000014, 0x5A000015, 0x5A000016, 0x5A000017,
    0x5A000018, 0x5A000019, 0x5A00001A, 0x5A00001B, 0x5A00001C, 0x5A00001D, 0x5A00001E, 0x5A00001F,
    0x5A000020, 0x5A000021, 0x5A000022, 0x5A000023, 0x5A000024, 0x5A000025, 0x5A000026, 0x5A000027,
    0x5A000028, 0x5A000029, 0x5A00002A, 0x5A00002B, 0x5A00002C, 0x5A00002D, 0x5A00002E, 0x5A00002F,
    0x5A000030, 0x5A000031, 0x5A000032, 0x5A000033, 0x5A000034, 0x5A000035, 0x5A000036, 0x5A000037,
    0x5A000038, 0x5A000039, 0x5A00003A, 0x5A00003B, 0x5A00003C, 0x5A00003D, 0x5A00003E, 0x5A00003F,
};
const uint32_t storage_b[pixels] = {
    0xA5000000, 0xA5000007, 0xA500000E, 0xA5000015, 0xA500001C, 0xA5000023, 0xA500002A, 0xA5000031,
    0xA5000038, 0xA500003F, 0xA5000046, 0xA500004D, 0xA5000054, 0xA500005B, 0xA5000062, 0xA5000069,
    0xA5000070, 0xA5000077, 0xA500007E, 0xA5000085, 0xA500008C, 0xA5000093, 0xA500009A, 0xA50000A1,
    0xA50000A8, 0xA50000AF, 0xA50000B6, 0xA50000BD, 0xA50000C4, 0xA50000CB, 0xA50000D2, 0xA50000D9,
    0xA50000E0, 0xA50000E7, 0xA50000EE, 0xA50000F5, 0xA50000FC, 0xA5000103, 0xA500010A, 0xA5000111,
    0xA5000118, 0xA500011F, 0xA5000126, 0xA500012D, 0xA5000134, 0xA500013B, 0xA5000142, 0xA5000149,
    0xA5000150, 0xA5000157, 0xA500015E, 0xA5000165, 0xA500016C, 0xA5000173, 0xA500017A, 0xA5000181,
    0xA5000188, 0xA500018F, 0xA5000196, 0xA500019D, 0xA50001A4, 0xA50001AB, 0xA50001B2, 0xA50001B9,
};

const uint32_t vertex_uniform_0[4] = {0xA0, 0xA1, 0xA2, 0xA3};
const uint32_t vertex_uniform_1[8] = {0xB0, 0xB1, 0xB2, 0xB3, 0xB4, 0xB5, 0xB6, 0xB7};
const uint32_t fragment_uniform_0[4] = {0xC0, 0xC1, 0xC2, 0xC3};
const uint32_t fragment_uniform_1[8] = {0xD0, 0xD1, 0xD2, 0xD3, 0xD4, 0xD5, 0xD6, 0xD7};
const uint32_t uniform_expected[4] = {0xC0, 0xD4, 0xA0, 0xB4};

const uint32_t checker[pixels] = {
    0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,
    0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF,
    0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,
    0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF,
    0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,
    0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF,
    0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,
    0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF, 0,          0xFFFFFFFF,
};

const uint32_t float_words[4] = {f1, fm2_5, f0_75, f1024};
const uint32_t nan_operands[2] = {qnan, f1};
const uint32_t nan_expected[4] = {1, 0, 0, 1};
// 1 + 2^-12, and -(1 + 2^-11): the product rounds to 1 + 2^-11 under either mode, a fused sum is 2^-24.
const uint32_t exact_operands[2] = {0x3F800800, 0xBF801000};
const uint32_t derivative_expected[4] = {0x3E000000, 0, 0, 0xBE000000};
const uint32_t shadow_compared[side] = {2, 2, 2, 3, 3, 3, 3, 0};
const uint32_t depth_marks[side] = {0, 0, 0, 0, 1, 1, 1, 1};
const uint32_t odd_columns[side] = {0, 1, 0, 1, 0, 1, 0, 1};
const uint32_t coverage_levels[16] = {0, 64, 64, 128, 64, 128, 128, 191, 64, 128, 128, 191, 128, 191, 191, 255};

} // namespace sonar::material_ir::test
