// SPDX-License-Identifier: GPL-3.0-or-later
// The material IR's builder, validation and describe (material_ir/ir.hpp).
#include <material_ir/ir.hpp>

#include <algorithm>
#include <array>
#include <initializer_list>
#include <span>
#include <utility>

namespace sonar::material_ir {
namespace {

// One check's outcome: pass, or a code and the operand or literal it names.
struct Verdict {
    bool ok = true;
    Code code = Code::out_of_memory;
    uint8_t operand = no_operand;
};
constexpr Verdict pass{};
constexpr Verdict fail(Code code, uint8_t operand = no_operand) { return {false, code, operand}; }
constexpr uint8_t index8(uint32_t k) { return static_cast<uint8_t>(k); }

constexpr Type scalar_type(Scalar scalar, uint32_t rows = 1) { return {scalar, static_cast<uint8_t>(rows), 1}; }

bool is_matrix(Type t) { return t.columns > 1; }
bool any_vector(Type t) { return t.columns == 1 && t.scalar != Scalar::none; }
bool fiu(Type t) {
    return t.columns == 1 && (t.scalar == Scalar::f32 || t.scalar == Scalar::i32 || t.scalar == Scalar::u32);
}
bool iu(Type t) { return t.columns == 1 && (t.scalar == Scalar::i32 || t.scalar == Scalar::u32); }
bool fi(Type t) { return t.columns == 1 && (t.scalar == Scalar::f32 || t.scalar == Scalar::i32); }
bool f(Type t) { return t.columns == 1 && t.scalar == Scalar::f32; }
bool b(Type t) { return t.columns == 1 && t.scalar == Scalar::boolean; }
bool f_vector(Type t) { return f(t) && t.rows >= 2; }
bool integer_scalar(Scalar s) { return s == Scalar::i32 || s == Scalar::u32; }

// rows 1-4; columns 1, or an f32 matrix of 2-4 columns of 2-4 rows.
bool well_formed(Type t) {
    if (t.scalar == Scalar::none || t.scalar > Scalar::f32 || t.rows < 1 || t.rows > 4) {
        return false;
    }
    if (t.columns == 1) {
        return true;
    }
    return t.scalar == Scalar::f32 && t.columns >= 2 && t.columns <= 4 && t.rows >= 2;
}

bool is_output(Op op) {
    switch (op) {
    case Op::color_out:
    case Op::depth_out:
    case Op::coverage_out:
    case Op::position_out:
    case Op::point_size_out:
    case Op::varying_out: return true;
    default: return false;
    }
}
bool makes_no_value(Op op) {
    return is_output(op) || op == Op::discard_if || op == Op::loop_next || op == Op::loop_end || op == Op::if_begin ||
           op == Op::if_end;
}

enum class Stages : uint8_t { both, vertex, fragment };

Stages stages(Op op) {
    switch (op) {
    case Op::varying:
    case Op::frag_coord:
    case Op::front_facing:
    case Op::ddx:
    case Op::ddy:
    case Op::sample:
    case Op::sample_bias:
    case Op::discard_if:
    case Op::color_out:
    case Op::depth_out:
    case Op::coverage_out:
    case Op::ray_blocked:
    case Op::ray_candidates:
    case Op::ray_candidate_barycentrics:
    case Op::ray_candidates_end:
    case Op::ray_nearest_end:
    case Op::ray_nearest_hit_end: return Stages::fragment;
    case Op::attribute:
    case Op::vertex_index:
    case Op::position_out:
    case Op::point_size_out:
    case Op::varying_out: return Stages::vertex;
    default: return Stages::both;
    }
}

struct Counts {
    uint32_t operands_min, operands_max, literals_min, literals_max;
};

// The table's operand and literal counts. The result type is well-formed when this is asked.
Counts counts(Op op, Type result) {
    switch (op) {
    case Op::attribute: return {0, 0, 1, 1};
    case Op::varying: return {0, 0, 2, 2};
    case Op::vertex_index:
    case Op::frag_coord:
    case Op::front_facing: return {0, 0, 0, 0};
    case Op::constant: return {0, 0, result.rows, result.rows};
    case Op::storage_load: return {1, 1, 2, 2};
    case Op::uniform_load: return {1, 1, 1, 1};
    case Op::neg:
    case Op::bit_not:
    case Op::abs:
    case Op::convert:
    case Op::bitcast:
    case Op::is_nan:
    case Op::logical_not:
    case Op::round_even:
    case Op::sqrt:
    case Op::inverse_sqrt:
    case Op::exp2:
    case Op::log2:
    case Op::sin:
    case Op::cos:
    case Op::ddx:
    case Op::ddy:
    case Op::discard_if:
    case Op::depth_out:
    case Op::coverage_out:
    case Op::position_out:
    case Op::point_size_out: return {1, 1, 0, 0};
    case Op::clamp:
    case Op::select:
    case Op::mix: return {3, 3, 0, 0};
    case Op::construct: return is_matrix(result) ? Counts{result.columns, result.columns, 0, 0} : Counts{2, 4, 0, 0};
    case Op::extract: return {1, 1, 1, 1};
    case Op::shuffle: return {1, 2, 2, 4};
    case Op::sample: return {1, 1, 1, 1};
    case Op::sample_bias:
    case Op::sample_level: return {2, 2, 1, 1};
    case Op::sample_grad: return {3, 3, 1, 1};
    case Op::sample_compare:
    case Op::sample_array_level: return {2, 2, 1, 1};
    case Op::ray_blocked:
    case Op::ray_candidates: return {3, 3, 1, 1};
    case Op::ray_candidate_barycentrics: return {1, 1, 0, 0};
    case Op::color_out: return {1, 1, 1, 1};
    case Op::varying_out: return {1, 1, 2, 2};
    case Op::loop_begin:
    case Op::loop_carry:
    case Op::if_begin: return {1, 1, 0, 0};
    case Op::loop_end:
    case Op::if_end: return {0, 0, 0, 0};
    default: return {2, 2, 0, 0}; // the binary operations, loop_next, if_merge, ray_candidates_end and ray_nearest_end
    }
}

using Types = std::array<Type, 4>;

// Operand 0 passes `first`, every other operand is its type, and so is the result.
Verdict same(const Instruction& in, const Types& t, bool (*first)(Type)) {
    if (!first(t[0])) {
        return fail(Code::operand_type, 0);
    }
    for (uint32_t k = 1; k < in.operand_count; ++k) {
        if (!(t[k] == t[0])) {
            return fail(Code::operand_type, index8(k));
        }
    }
    return in.type == t[0] ? pass : fail(Code::result_type);
}

// As same, with a boolean result of the operands' rows.
Verdict compare(const Instruction& in, const Types& t, bool (*first)(Type)) {
    if (!first(t[0])) {
        return fail(Code::operand_type, 0);
    }
    for (uint32_t k = 1; k < in.operand_count; ++k) {
        if (!(t[k] == t[0])) {
            return fail(Code::operand_type, index8(k));
        }
    }
    return in.type == scalar_type(Scalar::boolean, t[0].rows) ? pass : fail(Code::result_type);
}

// Each operand is exactly its expected type, and the result too.
Verdict exactly(const Instruction& in, const Types& t, std::initializer_list<Type> operands, Type result) {
    uint32_t k = 0;
    for (const Type expected : operands) {
        if (!(t[k] == expected)) {
            return fail(Code::operand_type, index8(k));
        }
        ++k;
    }
    return in.type == result ? pass : fail(Code::result_type);
}

constexpr Type f1 = scalar_type(Scalar::f32);
constexpr Type f2 = scalar_type(Scalar::f32, 2);
constexpr Type f3 = scalar_type(Scalar::f32, 3);
constexpr Type f4 = scalar_type(Scalar::f32, 4);
constexpr Type u1 = scalar_type(Scalar::u32);
constexpr Type u2 = scalar_type(Scalar::u32, 2);
constexpr Type u4 = scalar_type(Scalar::u32, 4);
constexpr Type b1 = scalar_type(Scalar::boolean);

// The operand and result types (operand_type, result_type).
Verdict type_rules(const Instruction& in, const Types& t) {
    const Type r = in.type;
    switch (in.op) {
    case Op::attribute:
    case Op::varying: return fiu(r) ? pass : fail(Code::result_type);
    case Op::vertex_index: return r == u1 ? pass : fail(Code::result_type);
    case Op::frag_coord: return r == f4 ? pass : fail(Code::result_type);
    case Op::front_facing: return r == b1 ? pass : fail(Code::result_type);
    case Op::constant: return is_matrix(r) ? fail(Code::result_type) : pass;
    case Op::storage_load: return exactly(in, t, {u1}, scalar_type(Scalar::u32, in.literals[1]));
    case Op::uniform_load: return exactly(in, t, {u1}, u4);
    case Op::add:
    case Op::sub:
    case Op::mul:
    case Op::min:
    case Op::max:
    case Op::clamp:
    case Op::neg: return same(in, t, fiu);
    case Op::div:
    case Op::round_even:
    case Op::sqrt:
    case Op::inverse_sqrt:
    case Op::exp2:
    case Op::log2:
    case Op::sin:
    case Op::cos:
    case Op::mix:
    case Op::ddx:
    case Op::ddy: return same(in, t, f);
    case Op::shl:
    case Op::shr:
        if (!iu(t[0])) {
            return fail(Code::operand_type, 0);
        }
        if (!iu(t[1]) || t[1].rows != t[0].rows) {
            return fail(Code::operand_type, 1);
        }
        return r == t[0] ? pass : fail(Code::result_type);
    case Op::bit_and:
    case Op::bit_or:
    case Op::bit_xor:
    case Op::bit_not: return same(in, t, iu);
    case Op::abs: return same(in, t, fi);
    case Op::convert:
    case Op::bitcast: {
        if (!fiu(t[0])) {
            return fail(Code::operand_type, 0);
        }
        const bool sign_change = integer_scalar(t[0].scalar) && integer_scalar(r.scalar);
        const bool ok =
            fiu(r) && r.rows == t[0].rows && r.scalar != t[0].scalar && (in.op == Op::bitcast || !sign_change);
        return ok ? pass : fail(Code::result_type);
    }
    case Op::eq:
    case Op::ne: return compare(in, t, any_vector);
    case Op::lt:
    case Op::le:
    case Op::gt:
    case Op::ge: return compare(in, t, fiu);
    case Op::is_nan: return compare(in, t, f);
    case Op::logical_and:
    case Op::logical_or:
    case Op::logical_not: return same(in, t, b);
    case Op::select:
        if (!b(t[0])) {
            return fail(Code::operand_type, 0);
        }
        if (!any_vector(t[1]) || t[1].rows != t[0].rows) {
            return fail(Code::operand_type, 1);
        }
        if (!(t[2] == t[1])) {
            return fail(Code::operand_type, 2);
        }
        return r == t[1] ? pass : fail(Code::result_type);
    case Op::construct: {
        if (is_matrix(r)) {
            for (uint32_t k = 0; k < in.operand_count; ++k) {
                if (!(t[k] == scalar_type(Scalar::f32, r.rows))) {
                    return fail(Code::operand_type, index8(k));
                }
            }
            return pass;
        }
        uint32_t rows = 0;
        for (uint32_t k = 0; k < in.operand_count; ++k) {
            if (!any_vector(t[k]) || t[k].scalar != r.scalar) {
                return fail(Code::operand_type, index8(k));
            }
            rows += uint32_t{t[k].rows};
        }
        return rows == r.rows ? pass : fail(Code::result_type);
    }
    case Op::extract:
        if (is_matrix(t[0])) {
            return r == scalar_type(Scalar::f32, t[0].rows) ? pass : fail(Code::result_type);
        }
        if (t[0].rows < 2) {
            return fail(Code::operand_type, 0);
        }
        return r == scalar_type(t[0].scalar) ? pass : fail(Code::result_type);
    case Op::shuffle:
        if (!any_vector(t[0]) || t[0].rows < 2) {
            return fail(Code::operand_type, 0);
        }
        if (in.operand_count == 2 && (!any_vector(t[1]) || t[1].rows < 2 || t[1].scalar != t[0].scalar)) {
            return fail(Code::operand_type, 1);
        }
        return r == scalar_type(t[0].scalar, in.literal_count) ? pass : fail(Code::result_type);
    case Op::dot:
        if (!f_vector(t[0])) {
            return fail(Code::operand_type, 0);
        }
        if (!(t[1] == t[0])) {
            return fail(Code::operand_type, 1);
        }
        return r == f1 ? pass : fail(Code::result_type);
    case Op::vector_times_scalar:
        if (!f_vector(t[0])) {
            return fail(Code::operand_type, 0);
        }
        if (!(t[1] == f1)) {
            return fail(Code::operand_type, 1);
        }
        return r == t[0] ? pass : fail(Code::result_type);
    case Op::vector_times_matrix:
        if (!f_vector(t[0])) {
            return fail(Code::operand_type, 0);
        }
        if (!is_matrix(t[1]) || t[1].rows != t[0].rows) {
            return fail(Code::operand_type, 1);
        }
        return r == scalar_type(Scalar::f32, t[1].columns) ? pass : fail(Code::result_type);
    case Op::sample: return exactly(in, t, {f2}, f4);
    case Op::sample_bias:
    case Op::sample_level: return exactly(in, t, {f2, f1}, f4);
    case Op::sample_grad: return exactly(in, t, {f2, f2, f2}, f4);
    case Op::sample_compare: return exactly(in, t, {f3, f1}, f1);
    case Op::sample_array_level: return exactly(in, t, {f3, f1}, f4);
    case Op::ray_blocked: return exactly(in, t, {f4, f4, u1}, b1);
    case Op::ray_candidates: return exactly(in, t, {f4, f4, u1}, u2);
    case Op::ray_candidate_barycentrics: return exactly(in, t, {u2}, f2);
    case Op::ray_candidates_end: return exactly(in, t, {u2, b1}, b1);
    case Op::ray_nearest_end: return exactly(in, t, {u2, b1}, f1);
    case Op::ray_nearest_hit_end: return exactly(in, t, {u2, b1}, u2);
    case Op::discard_if: return t[0] == b1 ? pass : fail(Code::operand_type, 0);
    case Op::color_out:
    case Op::varying_out: return fiu(t[0]) ? pass : fail(Code::operand_type, 0);
    case Op::depth_out:
    case Op::point_size_out: return t[0] == f1 ? pass : fail(Code::operand_type, 0);
    case Op::coverage_out: return t[0] == u1 ? pass : fail(Code::operand_type, 0);
    case Op::position_out: return t[0] == f4 ? pass : fail(Code::operand_type, 0);
    case Op::loop_begin: return exactly(in, t, {u1}, u1);
    case Op::loop_carry: return same(in, t, any_vector);
    case Op::loop_next:
        if (!any_vector(t[0])) {
            return fail(Code::operand_type, 0);
        }
        return t[1] == t[0] ? pass : fail(Code::operand_type, 1);
    case Op::loop_end: return pass;
    case Op::if_begin: return t[0] == b1 ? pass : fail(Code::operand_type, 0);
    case Op::if_end: return pass;
    case Op::if_merge: return same(in, t, any_vector);
    }
    return fail(Code::unknown_op);
}

// The literals' ranges (literal_out_of_range). Operands are checked and their types well-formed.
Verdict literal_rules(const Instruction& in, const Types& t) {
    const auto& lit = in.literals;
    switch (in.op) {
    case Op::attribute: return lit[0] <= max_location ? pass : fail(Code::literal_out_of_range, 0);
    case Op::varying:
    case Op::varying_out:
        if (lit[0] > max_location) {
            return fail(Code::literal_out_of_range, 0);
        }
        return lit[1] <= static_cast<uint32_t>(Interpolation::flat) ? pass : fail(Code::literal_out_of_range, 1);
    case Op::constant:
        if (in.type.scalar == Scalar::boolean) {
            for (uint32_t k = 0; k < in.literal_count; ++k) {
                if (lit[k] > 1) {
                    return fail(Code::literal_out_of_range, index8(k));
                }
            }
        }
        return pass;
    case Op::storage_load: return lit[1] >= 1 && lit[1] <= 4 ? pass : fail(Code::literal_out_of_range, 1);
    case Op::extract: {
        const uint32_t limit = is_matrix(t[0]) ? t[0].columns : t[0].rows;
        return lit[0] < limit ? pass : fail(Code::literal_out_of_range, 0);
    }
    case Op::shuffle: {
        const uint32_t limit = uint32_t{t[0].rows} + (in.operand_count == 2 ? uint32_t{t[1].rows} : 0u);
        for (uint32_t k = 0; k < in.literal_count; ++k) {
            if (lit[k] >= limit) {
                return fail(Code::literal_out_of_range, index8(k));
            }
        }
        return pass;
    }
    case Op::color_out: return lit[0] <= max_target ? pass : fail(Code::literal_out_of_range, 0);
    default: return pass;
    }
}

bool may_be_exact(const Instruction& in) {
    switch (in.op) {
    case Op::add:
    case Op::sub:
    case Op::mul:
    case Op::div: return in.type.scalar == Scalar::f32;
    case Op::vector_times_scalar:
    case Op::dot:
    case Op::vector_times_matrix: return true;
    default: return false;
    }
}

// What the program has seen so far, for the rules that look across instructions.
struct Seen {
    uint32_t input_locations = 0, output_locations = 0, color_targets = 0;
    bool vertex_index = false, frag_coord = false, front_facing = false, depth = false, position = false;
    bool point_size = false;
    bool coverage = false;
    bool discard = false;
    uint32_t loop = no_instruction; // the open loop's loop_begin
    bool carries = false;           // the instruction before is the open loop's loop_begin or a carry
    uint32_t loops = 0;             // ended, each by its loop_begin and loop_end
    std::array<std::array<uint32_t, 2>, max_loops> ended{};
    uint32_t body = no_instruction; // the open body's ray_candidates
    uint32_t bodies = 0;            // ended, each by its ray_candidates and its end
    std::array<std::array<uint32_t, 2>, max_ray_bodies> ended_bodies{};
    uint32_t if_depth = 0;
    std::array<uint32_t, max_if_depth> if_stack{};
    uint32_t ifs = 0;
    std::array<std::array<uint32_t, 2>, max_ifs> ended_ifs{};
    uint32_t merge_if = no_instruction; // ended_ifs index directly after if_end or if_merge
};

bool claim(uint32_t& mask, uint32_t bit) {
    const uint32_t m = 1u << bit;
    if ((mask & m) != 0) {
        return false;
    }
    mask |= m;
    return true;
}
bool claim(bool& flag) { return !std::exchange(flag, true); }

struct Resources {
    uint32_t textures, storage_buffers, uniform_buffers;
    bool early;
    uint32_t shadow_textures; // a bit for each shadow texture's slot
    uint32_t array_textures;  // a bit for each 2D array texture's slot
    uint32_t ray_scenes;
};

// The loops' and the ray bodies' rules: structure, scope, then what is not in a loop or a body. The instruction's index
// is prior's size.
Verdict loop_rules(const Instruction& in, std::span<const Instruction> prior, Seen& seen) {
    const auto index = static_cast<uint32_t>(prior.size());
    const bool in_body = seen.body != no_instruction;
    const bool in_if = seen.if_depth > 0;
    const bool in_loop = seen.loop != no_instruction || in_body;
    const bool in_control = in_loop || in_if;
    const bool after_carries = std::exchange(seen.carries, false);
    const uint32_t after_if = std::exchange(seen.merge_if, no_instruction);
    // Whether instruction k of the open loop is a loop_next of carry c.
    const auto next_of = [&prior](uint32_t k, uint32_t c) {
        return prior[k].op == Op::loop_next && prior[k].operands[0] == c;
    };
    switch (in.op) {
    case Op::loop_next:
    case Op::loop_end:
    case Op::if_begin:
    case Op::if_end:
    case Op::ray_blocked:
        if (in_body) {
            return fail(Code::loop_structure);
        }
        break;
    case Op::ray_candidates:
        if (in_body || seen.bodies == max_ray_bodies) {
            return fail(Code::loop_structure);
        }
        break;
    case Op::ray_candidate_barycentrics:
    case Op::ray_candidates_end:
    case Op::ray_nearest_end:
    case Op::ray_nearest_hit_end:
        if (!in_body || in.operands[0] != seen.body) {
            return fail(Code::loop_structure, 0);
        }
        break;
    default: break;
    }
    switch (in.op) {
    case Op::loop_begin:
        if (in_control || seen.loops == max_loops) {
            return fail(Code::loop_structure);
        }
        seen.loop = index;
        seen.carries = true;
        break;
    case Op::loop_carry:
        if (!in_loop || in_if || !after_carries) {
            return fail(Code::loop_structure);
        }
        if (in.operands[0] >= seen.loop) {
            return fail(Code::loop_scope, 0);
        }
        seen.carries = true;
        break;
    case Op::loop_next: {
        const uint32_t carry = in.operands[0];
        if (!in_loop || in_if) {
            return fail(Code::loop_structure);
        }
        if (carry <= seen.loop || prior[carry].op != Op::loop_carry) {
            return fail(Code::loop_structure, 0);
        }
        for (uint32_t k = carry + 1; k < index; ++k) {
            if (next_of(k, carry)) {
                return fail(Code::loop_structure, 0);
            }
        }
        break;
    }
    case Op::loop_end:
        if (!in_loop || in_if) {
            return fail(Code::loop_structure);
        }
        for (uint32_t c = seen.loop + 1; c < index && prior[c].op == Op::loop_carry; ++c) {
            bool next = false;
            for (uint32_t k = c + 1; k < index && !next; ++k) {
                next = next_of(k, c);
            }
            if (!next) {
                return fail(Code::loop_structure);
            }
        }
        seen.ended[seen.loops++] = {seen.loop, index};
        seen.loop = no_instruction;
        break;
    case Op::if_begin:
        if (seen.if_depth == max_if_depth || seen.ifs == max_ifs) {
            return fail(Code::loop_structure);
        }
        seen.if_stack[seen.if_depth++] = index;
        break;
    case Op::if_end:
        if (!in_if) {
            return fail(Code::loop_structure);
        }
        seen.merge_if = seen.ifs;
        seen.ended_ifs[seen.ifs++] = {seen.if_stack[--seen.if_depth], index};
        break;
    case Op::if_merge:
        if (after_if == no_instruction) {
            return fail(Code::loop_structure);
        }
        if (in.operands[0] >= seen.ended_ifs[after_if][0]) {
            return fail(Code::loop_scope, 0);
        }
        seen.merge_if = after_if;
        break;
    case Op::ray_candidates: seen.body = index; break;
    default: break;
    }
    for (uint32_t k = 0; k < in.operand_count; ++k) {
        const uint32_t id = in.operands[k];
        for (uint32_t l = 0; l < seen.loops; ++l) {
            if (id >= seen.ended[l][0] && id < seen.ended[l][1] && prior[id].op != Op::loop_carry) {
                return fail(Code::loop_scope, index8(k));
            }
        }
        for (uint32_t l = 0; l < seen.bodies; ++l) {
            if (id >= seen.ended_bodies[l][0] && id < seen.ended_bodies[l][1]) {
                return fail(Code::loop_scope, index8(k));
            }
        }
        for (uint32_t l = 0; l < seen.ifs; ++l) {
            if (in.op == Op::if_merge && k == 1 && l == after_if) {
                continue;
            }
            if (id >= seen.ended_ifs[l][0] && id < seen.ended_ifs[l][1]) {
                return fail(Code::loop_scope, index8(k));
            }
        }
    }
    if (in.op == Op::ray_candidates_end || in.op == Op::ray_nearest_end || in.op == Op::ray_nearest_hit_end) {
        seen.ended_bodies[seen.bodies++] = {seen.body, index};
        seen.body = no_instruction;
        return pass;
    }
    if (in_control) {
        switch (in.op) {
        case Op::discard_if:
        case Op::ddx:
        case Op::ddy:
        case Op::sample:
        case Op::sample_bias: return fail(Code::not_in_loop);
        default: return is_output(in.op) ? fail(Code::not_in_loop) : pass;
        }
    }
    return pass;
}

// The rules after the counts, operands and literals, in their order: stage, types, shift amount, resource,
// exact flag, derivatives after a discard, duplicates, interpolation, early tests with depth, then the loops'.
Verdict rules(const Instruction& in, const Types& t, std::span<const Instruction> prior, Stage stage,
              const Resources& res, Seen& seen) {
    const Stages where = stages(in.op);
    if ((where == Stages::vertex && stage != Stage::vertex) ||
        (where == Stages::fragment && stage != Stage::fragment)) {
        return fail(Code::wrong_stage);
    }
    if (const Verdict v = type_rules(in, t); !v.ok) {
        return v;
    }
    if (in.op == Op::shl || in.op == Op::shr) {
        const Instruction& amount = prior[in.operands[1]];
        if (amount.op == Op::constant) {
            for (uint32_t k = 0; k < amount.literal_count; ++k) {
                if (amount.literals[k] >= 32) {
                    return fail(Code::shift_amount, 1);
                }
            }
        }
    }
    switch (in.op) {
    case Op::storage_load:
        if (in.literals[0] >= res.storage_buffers) {
            return fail(Code::undeclared_resource, 0);
        }
        break;
    case Op::uniform_load:
        if (in.literals[0] >= res.uniform_buffers) {
            return fail(Code::undeclared_resource, 0);
        }
        break;
    case Op::ray_blocked:
    case Op::ray_candidates:
        if (in.literals[0] >= res.ray_scenes) {
            return fail(Code::undeclared_resource, 0);
        }
        break;
    case Op::sample:
    case Op::sample_bias:
    case Op::sample_grad:
    case Op::sample_level:
    case Op::sample_compare:
    case Op::sample_array_level: {
        if (in.literals[0] >= res.textures) {
            return fail(Code::undeclared_resource, 0);
        }
        const bool shadow = in.literals[0] < 32 && (res.shadow_textures >> in.literals[0] & 1u) != 0;
        const bool arr = in.literals[0] < 32 && (res.array_textures >> in.literals[0] & 1u) != 0;
        const bool ok = in.op == Op::sample_compare       ? shadow
                        : in.op == Op::sample_array_level ? arr
                                                          : (!shadow && !arr);
        if (!ok) {
            return fail(Code::texture_kind, 0);
        }
        break;
    }
    default: break;
    }
    if (in.exact && !may_be_exact(in)) {
        return fail(Code::exact_not_arithmetic);
    }
    switch (in.op) {
    case Op::ddx:
    case Op::ddy:
    case Op::sample:
    case Op::sample_bias:
        if (seen.discard) {
            return fail(Code::derivative_after_discard);
        }
        break;
    case Op::discard_if: seen.discard = true; break;
    default: break;
    }
    switch (in.op) {
    case Op::attribute:
    case Op::varying:
        if (!claim(seen.input_locations, in.literals[0])) {
            return fail(Code::duplicate_input, 0);
        }
        break;
    case Op::vertex_index:
        if (!claim(seen.vertex_index)) {
            return fail(Code::duplicate_input);
        }
        break;
    case Op::frag_coord:
        if (!claim(seen.frag_coord)) {
            return fail(Code::duplicate_input);
        }
        break;
    case Op::front_facing:
        if (!claim(seen.front_facing)) {
            return fail(Code::duplicate_input);
        }
        break;
    case Op::color_out:
        if (!claim(seen.color_targets, in.literals[0])) {
            return fail(Code::duplicate_output, 0);
        }
        break;
    case Op::varying_out:
        if (!claim(seen.output_locations, in.literals[0])) {
            return fail(Code::duplicate_output, 0);
        }
        break;
    case Op::depth_out:
        if (!claim(seen.depth)) {
            return fail(Code::duplicate_output);
        }
        break;
    case Op::coverage_out:
        if (!claim(seen.coverage)) {
            return fail(Code::duplicate_output);
        }
        break;
    case Op::position_out:
        if (!claim(seen.position)) {
            return fail(Code::duplicate_output);
        }
        break;
    case Op::point_size_out:
        if (!claim(seen.point_size)) {
            return fail(Code::duplicate_output);
        }
        break;
    default: break;
    }
    if (in.op == Op::varying || in.op == Op::varying_out) {
        const Scalar scalar = in.op == Op::varying ? in.type.scalar : t[0].scalar;
        if (integer_scalar(scalar) && in.literals[1] != static_cast<uint32_t>(Interpolation::flat)) {
            return fail(Code::integer_not_flat, 1);
        }
    }
    if (in.op == Op::depth_out && res.early) {
        return fail(Code::early_tests_with_depth);
    }
    return loop_rules(in, prior, seen);
}

// One instruction, in the order: op, type, counts, operands, literals, rules.
Verdict check(const Instruction& in, std::span<const Instruction> prior, Stage stage, const Resources& res,
              Seen& seen) {
    if (static_cast<uint32_t>(in.op) >= op_count) {
        return fail(Code::unknown_op);
    }
    if (makes_no_value(in.op)) {
        if (!(in.type == no_type)) {
            return fail(Code::result_type);
        }
    } else if (!well_formed(in.type)) {
        return fail(Code::bad_type);
    }
    const Counts c = counts(in.op, in.type);
    if (in.operand_count < c.operands_min || in.operand_count > c.operands_max) {
        return fail(Code::wrong_operand_count);
    }
    if (in.literal_count < c.literals_min || in.literal_count > c.literals_max) {
        return fail(Code::wrong_literal_count);
    }
    Types t{};
    for (uint32_t k = 0; k < in.operand_count; ++k) {
        const uint32_t id = in.operands[k];
        if (id >= prior.size()) {
            return fail(Code::operand_out_of_range, index8(k));
        }
        if (makes_no_value(prior[id].op)) {
            return fail(Code::operand_not_value, index8(k));
        }
        t[k] = prior[id].type;
    }
    if (const Verdict v = literal_rules(in, t); !v.ok) {
        return v;
    }
    return rules(in, t, prior, stage, res, seen);
}

} // namespace

Program::Program(Program&& other) noexcept
    : instructions_(std::move(other.instructions_)), uniform_rows_(other.uniform_rows_), textures_(other.textures_),
      storage_buffers_(other.storage_buffers_), uniform_count_(other.uniform_count_),
      shadow_textures_(other.shadow_textures_), array_textures_(other.array_textures_), ray_scenes_(other.ray_scenes_),
      stage_(other.stage_), early_fragment_tests_(other.early_fragment_tests_), finished_(other.finished_) {
    other.uniform_rows_ = {};
    other.textures_ = other.storage_buffers_ = other.uniform_count_ = other.shadow_textures_ = other.array_textures_ =
        other.ray_scenes_ = 0;
    other.stage_ = Stage::vertex;
    other.early_fragment_tests_ = other.finished_ = false;
}

Program& Program::operator=(Program&& other) noexcept {
    if (this != &other) {
        instructions_ = std::move(other.instructions_);
        uniform_rows_ = std::exchange(other.uniform_rows_, {});
        textures_ = std::exchange(other.textures_, 0);
        storage_buffers_ = std::exchange(other.storage_buffers_, 0);
        uniform_count_ = std::exchange(other.uniform_count_, 0);
        shadow_textures_ = std::exchange(other.shadow_textures_, 0);
        array_textures_ = std::exchange(other.array_textures_, 0);
        ray_scenes_ = std::exchange(other.ray_scenes_, 0);
        stage_ = std::exchange(other.stage_, Stage::vertex);
        early_fragment_tests_ = std::exchange(other.early_fragment_tests_, false);
        finished_ = std::exchange(other.finished_, false);
    }
    return *this;
}

uint32_t Builder::declare_texture() {
    const uint32_t slot = textures_;
    textures_ += textures_ < UINT32_MAX ? 1u : 0u;
    return slot;
}

uint32_t Builder::declare_shadow_texture() {
    const uint32_t slot = declare_texture();
    shadow_textures_ |= slot < 32 ? 1u << slot : 0u;
    return slot;
}

uint32_t Builder::declare_array_texture() {
    const uint32_t slot = declare_texture();
    array_textures_ |= slot < 32 ? 1u << slot : 0u;
    return slot;
}

uint32_t Builder::declare_storage_buffer() {
    const uint32_t slot = storage_buffers_;
    storage_buffers_ += storage_buffers_ < UINT32_MAX ? 1u : 0u;
    return slot;
}

uint32_t Builder::declare_ray_scene() {
    const uint32_t slot = ray_scenes_;
    ray_scenes_ += ray_scenes_ < UINT32_MAX ? 1u : 0u;
    return slot;
}

uint32_t Builder::declare_uniform_buffer(uint32_t rows) {
    const uint32_t slot = uniform_count_;
    if (slot < max_uniform_buffers) {
        uniform_rows_[slot] = rows;
    }
    uniform_count_ += uniform_count_ < UINT32_MAX ? 1u : 0u;
    return slot;
}

void Builder::set_early_fragment_tests() { early_fragment_tests_ = true; }

Value Builder::emit(Op op, Type result, std::span<const Value> operands, std::span<const uint32_t> literals,
                    bool exact) {
    const uint32_t index = count_;
    count_ += count_ < UINT32_MAX ? 1u : 0u;
    if (index >= max_instructions || unstored_ != no_instruction) {
        return {index};
    }
    Instruction in{};
    in.op = op;
    in.exact = exact;
    in.type = result;
    in.operand_count = static_cast<uint8_t>(std::min<size_t>(operands.size(), 255));
    in.literal_count = static_cast<uint8_t>(std::min<size_t>(literals.size(), 255));
    for (size_t k = 0; k < operands.size() && k < in.operands.size(); ++k) {
        in.operands[k] = operands[k].id;
    }
    for (size_t k = 0; k < literals.size() && k < in.literals.size(); ++k) {
        in.literals[k] = literals[k];
    }
    if (!instructions_.push_back(in)) {
        unstored_ = index;
    }
    return {index};
}

sl_result Builder::finish(Program* out, Error* error) && {
    if (out == nullptr) {
        return SL_ERROR_INVALID_ARGUMENT;
    }
    Error ignored{};
    Error& e = error != nullptr ? *error : ignored;
    if (unstored_ != no_instruction) {
        e = {Code::out_of_memory, unstored_, no_operand};
        return SL_ERROR_OUT_OF_MEMORY;
    }
    if (count_ > max_instructions) {
        e = {Code::too_many_instructions, max_instructions, no_operand};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    // The declarations.
    if (textures_ > max_textures) {
        e = {Code::too_many_resources, no_instruction, index8(max_textures)};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (storage_buffers_ > max_storage_buffers) {
        e = {Code::too_many_resources, no_instruction, index8(max_storage_buffers)};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    for (uint32_t slot = 0; slot < uniform_count_ && slot < max_uniform_buffers; ++slot) {
        if (uniform_rows_[slot] < 1 || uniform_rows_[slot] > max_uniform_rows) {
            e = {Code::literal_out_of_range, no_instruction, index8(slot)};
            return SL_ERROR_INVALID_ARGUMENT;
        }
    }
    if (uniform_count_ > max_uniform_buffers) {
        e = {Code::too_many_resources, no_instruction, index8(max_uniform_buffers)};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (ray_scenes_ > max_ray_scenes) {
        e = {Code::too_many_resources, no_instruction, index8(max_ray_scenes)};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if ((early_fragment_tests_ || ray_scenes_ > 0) && stage_ != Stage::fragment) {
        e = {Code::wrong_stage, no_instruction, no_operand};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    // Each instruction, then the program.
    const Resources res{textures_,        storage_buffers_, uniform_count_, early_fragment_tests_,
                        shadow_textures_, array_textures_,  ray_scenes_};
    const std::span<const Instruction> all{instructions_.data(), instructions_.size()};
    Seen seen{};
    for (uint32_t i = 0; i < all.size(); ++i) {
        if (const Verdict v = check(all[i], all.first(i), stage_, res, seen); !v.ok) {
            e = {v.code, i, v.operand};
            return SL_ERROR_INVALID_ARGUMENT;
        }
    }
    if (seen.loop != no_instruction || seen.body != no_instruction || seen.if_depth != 0) {
        const uint32_t at = seen.loop != no_instruction   ? seen.loop
                            : seen.body != no_instruction ? seen.body
                                                          : seen.if_stack[seen.if_depth - 1];
        e = {Code::loop_structure, at, no_operand};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    if (stage_ == Stage::vertex && !seen.position) {
        e = {Code::missing_position, no_instruction, no_operand};
        return SL_ERROR_INVALID_ARGUMENT;
    }
    out->instructions_ = std::move(instructions_);
    out->uniform_rows_ = uniform_rows_;
    out->textures_ = textures_;
    out->shadow_textures_ = shadow_textures_;
    out->array_textures_ = array_textures_;
    out->storage_buffers_ = storage_buffers_;
    out->ray_scenes_ = ray_scenes_;
    out->uniform_count_ = uniform_count_;
    out->stage_ = stage_;
    out->early_fragment_tests_ = early_fragment_tests_;
    out->finished_ = true;
    return SL_OK;
}

const char* describe(Code code) {
    switch (code) {
    case Code::out_of_memory: return "out_of_memory";
    case Code::too_many_instructions: return "too_many_instructions";
    case Code::unknown_op: return "unknown_op";
    case Code::operand_out_of_range: return "operand_out_of_range";
    case Code::operand_not_value: return "operand_not_value";
    case Code::wrong_operand_count: return "wrong_operand_count";
    case Code::wrong_literal_count: return "wrong_literal_count";
    case Code::bad_type: return "bad_type";
    case Code::operand_type: return "operand_type";
    case Code::result_type: return "result_type";
    case Code::literal_out_of_range: return "literal_out_of_range";
    case Code::shift_amount: return "shift_amount";
    case Code::wrong_stage: return "wrong_stage";
    case Code::undeclared_resource: return "undeclared_resource";
    case Code::too_many_resources: return "too_many_resources";
    case Code::duplicate_input: return "duplicate_input";
    case Code::duplicate_output: return "duplicate_output";
    case Code::integer_not_flat: return "integer_not_flat";
    case Code::missing_position: return "missing_position";
    case Code::derivative_after_discard: return "derivative_after_discard";
    case Code::exact_not_arithmetic: return "exact_not_arithmetic";
    case Code::early_tests_with_depth: return "early_tests_with_depth";
    case Code::loop_structure: return "loop_structure";
    case Code::loop_scope: return "loop_scope";
    case Code::not_in_loop: return "not_in_loop";
    case Code::texture_kind: return "texture_kind";
    }
    return "unknown";
}

} // namespace sonar::material_ir
