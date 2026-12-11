// SPDX-License-Identifier: GPL-3.0-or-later
// The GLSL 430 / ESSL 310 writer (material_ir/glsl.hpp).
#include <material_ir/glsl.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>

namespace sonar::material_ir {
namespace {

constexpr char comp_char[4] = {'x', 'y', 'z', 'w'};

struct IfInfo {
    uint32_t merge_first = 0;
    uint32_t merge_end = 0;
};

class GlslWriter {
  public:
    GlslWriter(const Program& program, bool es) : program_(program), instructions_(program.instructions()), es_(es) {}

    bool write(Vector<char>* out);

  private:
    void put(const char* s, size_t n) {
        if (!ok_ || n == 0)
            return;
        if (buf_.size() + n > buf_.capacity()) {
            size_t cap = buf_.capacity() ? buf_.capacity() : 1024;
            while (cap < buf_.size() + n)
                cap *= 2;
            if (!buf_.reserve(cap)) {
                ok_ = false;
                return;
            }
        }
        for (size_t i = 0; i < n; ++i) {
            if (!buf_.push_back(s[i])) {
                ok_ = false;
                return;
            }
        }
    }
    void put(const char* s) { put(s, std::strlen(s)); }
    void put(char c) { put(&c, 1); }

    void put_u32(uint32_t v) {
        char tmp[16];
        const int n = std::snprintf(tmp, sizeof tmp, "%u", v);
        if (n > 0)
            put(tmp, static_cast<size_t>(n));
    }

    void put_hex(uint32_t v) {
        char tmp[16];
        const int n = std::snprintf(tmp, sizeof tmp, "0x%08xu", v);
        if (n > 0)
            put(tmp, static_cast<size_t>(n));
    }

    void put_indent() {
        for (uint32_t i = 0; i < indent_; ++i)
            put("    ");
    }

    void put_type(Type t) {
        if (t.columns > 1) {
            put("mat");
            put_u32(t.columns);
            if (t.columns != t.rows) {
                put('x');
                put_u32(t.rows);
            }
            return;
        }
        if (t.rows > 1) {
            switch (t.scalar) {
            case Scalar::boolean: put("bvec"); break;
            case Scalar::i32: put("ivec"); break;
            case Scalar::u32: put("uvec"); break;
            case Scalar::f32: put("vec"); break;
            case Scalar::none: put("void"); return;
            }
            put_u32(t.rows);
            return;
        }
        switch (t.scalar) {
        case Scalar::boolean: put("bool"); break;
        case Scalar::i32: put("int"); break;
        case Scalar::u32: put("uint"); break;
        case Scalar::f32: put("float"); break;
        case Scalar::none: put("void"); break;
        }
    }

    void put_val(uint32_t id) {
        put('v');
        put_u32(id);
    }

    void put_scalar_const(Scalar scalar, uint32_t bits) {
        switch (scalar) {
        case Scalar::boolean: put(bits != 0 ? "true" : "false"); break;
        case Scalar::u32: put_hex(bits); break;
        case Scalar::i32:
            put("int(");
            put_hex(bits);
            put(')');
            break;
        case Scalar::f32:
            put("uintBitsToFloat(");
            put_hex(bits);
            put(')');
            break;
        case Scalar::none: break;
        }
    }

    void emit_exact_helpers();
    void emit_expr(uint32_t index);
    void emit_body();

    const Program& program_;
    std::span<const Instruction> instructions_;
    bool es_ = false;
    Vector<char> buf_;
    Vector<IfInfo> if_info_;
    std::array<IfInfo, max_if_depth> if_stack_{};
    uint32_t if_depth_ = 0;
    Vector<uint32_t> loop_carries_;
    uint32_t indent_ = 0;
    bool any_exact_ = false;
    bool uses_coverage_ = false;
    bool ok_ = true;
};

void GlslWriter::emit_exact_helpers() {
    // GLSL `precise` forbids FMA contraction and algebraic reassociation on the result.
    static constexpr const char* types[] = {"float", "vec2", "vec3", "vec4"};
    for (const char* t : types) {
        put(t);
        put(" sl_fadd(");
        put(t);
        put(" l, ");
        put(t);
        put(" r) { precise ");
        put(t);
        put(" s = l + r; return s; }\n");
        put(t);
        put(" sl_fsub(");
        put(t);
        put(" l, ");
        put(t);
        put(" r) { precise ");
        put(t);
        put(" s = l - r; return s; }\n");
        put(t);
        put(" sl_fmul(");
        put(t);
        put(" l, ");
        put(t);
        put(" r) { precise ");
        put(t);
        put(" s = l * r; return s; }\n");
        put(t);
        put(" sl_fdiv(");
        put(t);
        put(" l, ");
        put(t);
        put(" r) { precise ");
        put(t);
        put(" s = l / r; return s; }\n");
    }
    put("float sl_dot(vec2 a, vec2 b) { return sl_fadd(sl_fmul(a.x, b.x), sl_fmul(a.y, b.y)); }\n"
        "float sl_dot(vec3 a, vec3 b) { return sl_fadd(sl_fadd(sl_fmul(a.x, b.x), sl_fmul(a.y, b.y)), "
        "sl_fmul(a.z, b.z)); }\n"
        "float sl_dot(vec4 a, vec4 b) { return sl_fadd(sl_fadd(sl_fadd(sl_fmul(a.x, b.x), sl_fmul(a.y, b.y)), "
        "sl_fmul(a.z, b.z)), sl_fmul(a.w, b.w)); }\n\n");
}

void GlslWriter::emit_expr(uint32_t index) {
    const Instruction& in = instructions_[index];
    const auto op_type = [&](uint32_t k) { return instructions_[in.operands[k]].type; };
    const char* tex_prefix = program_.stage() == Stage::fragment ? "sl_fs_tex" : "sl_vs_tex";
    switch (in.op) {
    case Op::attribute:
        put("sl_in");
        put_u32(in.literals[0]);
        break;
    case Op::varying:
        put("sl_varying");
        put_u32(in.literals[0]);
        break;
    case Op::vertex_index: put("uint(gl_VertexID)"); break;
    case Op::frag_coord: put("gl_FragCoord"); break;
    case Op::front_facing: put("gl_FrontFacing"); break;
    case Op::constant:
        if (in.type.rows == 1) {
            put_scalar_const(in.type.scalar, in.literals[0]);
        } else {
            put_type(in.type);
            put('(');
            for (uint32_t k = 0; k < in.literal_count; ++k) {
                if (k > 0)
                    put(", ");
                put_scalar_const(in.type.scalar, in.literals[k]);
            }
            put(')');
        }
        break;
    case Op::storage_load: {
        const uint32_t slot = in.literals[0];
        const uint32_t count = in.literals[1];
        if (count == 1) {
            put("sl_sb");
            put_u32(slot);
            put(".data[");
            put_val(in.operands[0]);
            put(']');
        } else {
            put_type(in.type);
            put('(');
            for (uint32_t k = 0; k < count; ++k) {
                if (k > 0)
                    put(", ");
                put("sl_sb");
                put_u32(slot);
                put(".data[");
                put_val(in.operands[0]);
                if (k > 0) {
                    put(" + ");
                    put_u32(k);
                    put('u');
                }
                put(']');
            }
            put(')');
        }
        break;
    }
    case Op::uniform_load:
        put("sl_u");
        put_u32(in.literals[0]);
        put(".rows[");
        put_val(in.operands[0]);
        put(']');
        break;
    case Op::add:
        if (in.exact) {
            put("sl_fadd(");
            put_val(in.operands[0]);
            put(", ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" + ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::sub:
        if (in.exact) {
            put("sl_fsub(");
            put_val(in.operands[0]);
            put(", ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" - ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::mul:
        if (in.exact) {
            put("sl_fmul(");
            put_val(in.operands[0]);
            put(", ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" * ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::div:
        if (in.exact) {
            put("sl_fdiv(");
            put_val(in.operands[0]);
            put(", ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" / ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::neg:
        if (in.type.scalar == Scalar::u32) {
            put('(');
            put_type(in.type);
            put("(0u) - ");
            put_val(in.operands[0]);
            put(')');
        } else {
            put("(-");
            put_val(in.operands[0]);
            put(')');
        }
        break;
    case Op::shl:
    case Op::shr:
        put('(');
        put_val(in.operands[0]);
        put(in.op == Op::shl ? " << " : " >> ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::bit_and:
        put('(');
        put_val(in.operands[0]);
        put(" & ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::bit_or:
        put('(');
        put_val(in.operands[0]);
        put(" | ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::bit_xor:
        put('(');
        put_val(in.operands[0]);
        put(" ^ ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::bit_not:
        put("(~");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::min:
        put("min(");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::max:
        put("max(");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::clamp:
        put("clamp(");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(", ");
        put_val(in.operands[2]);
        put(')');
        break;
    case Op::abs:
        put("abs(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::convert:
        put_type(in.type);
        put('(');
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::bitcast: {
        const Scalar from = op_type(0).scalar;
        const Scalar to = in.type.scalar;
        if (from == to) {
            put_val(in.operands[0]);
        } else if (to == Scalar::f32 && from == Scalar::u32) {
            put("uintBitsToFloat(");
            put_val(in.operands[0]);
            put(')');
        } else if (to == Scalar::f32 && from == Scalar::i32) {
            put("intBitsToFloat(");
            put_val(in.operands[0]);
            put(')');
        } else if (to == Scalar::u32 && from == Scalar::f32) {
            put("floatBitsToUint(");
            put_val(in.operands[0]);
            put(')');
        } else if (to == Scalar::i32 && from == Scalar::f32) {
            put("floatBitsToInt(");
            put_val(in.operands[0]);
            put(')');
        } else {
            put_type(in.type);
            put('(');
            put_val(in.operands[0]);
            put(')');
        }
        break;
    }
    case Op::eq:
    case Op::ne:
    case Op::lt:
    case Op::le:
    case Op::gt:
    case Op::ge: {
        if (op_type(0).rows == 1) {
            const char* sym = in.op == Op::eq   ? " == "
                              : in.op == Op::ne ? " != "
                              : in.op == Op::lt ? " < "
                              : in.op == Op::le ? " <= "
                              : in.op == Op::gt ? " > "
                                                : " >= ";
            put('(');
            put_val(in.operands[0]);
            put(sym);
            put_val(in.operands[1]);
            put(')');
        } else {
            const char* fn = in.op == Op::eq   ? "equal("
                             : in.op == Op::ne ? "notEqual("
                             : in.op == Op::lt ? "lessThan("
                             : in.op == Op::le ? "lessThanEqual("
                             : in.op == Op::gt ? "greaterThan("
                                               : "greaterThanEqual(";
            put(fn);
            put_val(in.operands[0]);
            put(", ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    }
    case Op::is_nan:
        put("isnan(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::logical_and:
        if (in.type.rows == 1) {
            put('(');
            put_val(in.operands[0]);
            put(" && ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put_type(in.type);
            put('(');
            for (uint32_t k = 0; k < in.type.rows; ++k) {
                if (k > 0)
                    put(", ");
                put_val(in.operands[0]);
                put('.');
                put(comp_char[k]);
                put(" && ");
                put_val(in.operands[1]);
                put('.');
                put(comp_char[k]);
            }
            put(')');
        }
        break;
    case Op::logical_or:
        if (in.type.rows == 1) {
            put('(');
            put_val(in.operands[0]);
            put(" || ");
            put_val(in.operands[1]);
            put(')');
        } else {
            put_type(in.type);
            put('(');
            for (uint32_t k = 0; k < in.type.rows; ++k) {
                if (k > 0)
                    put(", ");
                put_val(in.operands[0]);
                put('.');
                put(comp_char[k]);
                put(" || ");
                put_val(in.operands[1]);
                put('.');
                put(comp_char[k]);
            }
            put(')');
        }
        break;
    case Op::logical_not:
        if (in.type.rows == 1) {
            put("(!");
            put_val(in.operands[0]);
            put(')');
        } else {
            put("not(");
            put_val(in.operands[0]);
            put(')');
        }
        break;
    case Op::select:
        if (op_type(0).rows == 1) {
            put('(');
            put_val(in.operands[0]);
            put(" ? ");
            put_val(in.operands[1]);
            put(" : ");
            put_val(in.operands[2]);
            put(')');
        } else if (in.type.scalar == Scalar::f32) {
            // GLSL mix(false_val, true_val, bvec) selects component-wise on float vectors in GLSL 430 / ESSL 310.
            put("mix(");
            put_val(in.operands[2]);
            put(", ");
            put_val(in.operands[1]);
            put(", ");
            put_val(in.operands[0]);
            put(')');
        } else {
            // GLSL 430 / ESSL 310 lack integer/bool overloads of mix(..., bvec); expand component-wise.
            put_type(in.type);
            put('(');
            for (uint32_t k = 0; k < in.type.rows; ++k) {
                if (k > 0)
                    put(", ");
                put_val(in.operands[0]);
                put('.');
                put(comp_char[k]);
                put(" ? ");
                put_val(in.operands[1]);
                put('.');
                put(comp_char[k]);
                put(" : ");
                put_val(in.operands[2]);
                put('.');
                put(comp_char[k]);
            }
            put(')');
        }
        break;
    case Op::construct:
        put_type(in.type);
        put('(');
        for (uint32_t k = 0; k < in.operand_count; ++k) {
            if (k > 0)
                put(", ");
            put_val(in.operands[k]);
        }
        put(')');
        break;
    case Op::extract: {
        const Type src = op_type(0);
        put_val(in.operands[0]);
        if (src.columns > 1) {
            put('[');
            put_u32(in.literals[0]);
            put(']');
        } else {
            put('.');
            put(comp_char[in.literals[0]]);
        }
        break;
    }
    case Op::shuffle: {
        const uint32_t len0 = op_type(0).rows;
        put_type(in.type);
        put('(');
        for (uint32_t k = 0; k < in.literal_count; ++k) {
            if (k > 0)
                put(", ");
            const uint32_t idx = in.literals[k];
            if (idx < len0) {
                put_val(in.operands[0]);
                put('.');
                put(comp_char[idx]);
            } else {
                put_val(in.operands[in.operand_count - 1u]);
                put('.');
                put(comp_char[idx - len0]);
            }
        }
        put(')');
        break;
    }
    case Op::dot:
        put(in.exact ? "sl_dot(" : "dot(");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::vector_times_scalar:
        if (in.exact) {
            put("sl_fmul(");
            put_val(in.operands[0]);
            put(", ");
            put_type(in.type);
            put('(');
            put_val(in.operands[1]);
            put("))");
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" * ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::vector_times_matrix:
        if (in.exact) {
            const uint32_t cols = op_type(1).columns;
            put_type(in.type);
            put('(');
            for (uint32_t c = 0; c < cols; ++c) {
                if (c > 0)
                    put(", ");
                put("sl_dot(");
                put_val(in.operands[0]);
                put(", ");
                put_val(in.operands[1]);
                put('[');
                put_u32(c);
                put("])");
            }
            put(')');
        } else {
            put('(');
            put_val(in.operands[0]);
            put(" * ");
            put_val(in.operands[1]);
            put(')');
        }
        break;
    case Op::round_even:
        put("roundEven(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sqrt:
        put("sqrt(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::inverse_sqrt:
        put("inversesqrt(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::exp2:
        put("exp2(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::log2:
        put("log2(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sin:
        put("sin(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::cos:
        put("cos(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::mix:
        put("mix(");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(", ");
        put_val(in.operands[2]);
        put(')');
        break;
    case Op::ddx:
        put("dFdx(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::ddy:
        put("dFdy(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sample:
        put("texture(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sample_bias:
        put("texture(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::sample_grad:
        put("textureGrad(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(", ");
        put_val(in.operands[2]);
        put(')');
        break;
    case Op::sample_level:
        put("textureLod(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", ");
        put_val(in.operands[1]);
        put(')');
        break;
    case Op::sample_compare:
        put("texture(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", vec4(");
        put_val(in.operands[0]);
        put(".xy, roundEven(");
        put_val(in.operands[0]);
        put(".z), ");
        put_val(in.operands[1]);
        put("))");
        break;
    case Op::sample_array_level:
        put("textureLod(");
        put(tex_prefix);
        put_u32(in.literals[0]);
        put(", vec3(");
        put_val(in.operands[0]);
        put(".xy, roundEven(");
        put_val(in.operands[0]);
        put(".z)), ");
        put_val(in.operands[1]);
        put(')');
        break;
    default: break;
    }
}

void GlslWriter::emit_body() {
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        const Instruction& in = instructions_[i];
        switch (in.op) {
        case Op::discard_if:
            put_indent();
            put("if (");
            put_val(in.operands[0]);
            put(") { discard; }\n");
            break;
        case Op::color_out:
            put_indent();
            put("sl_out");
            put_u32(in.literals[0]);
            put(" = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::depth_out:
            put_indent();
            put("gl_FragDepth = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::coverage_out:
            put_indent();
            put("gl_SampleMask[0] = int(");
            put_val(in.operands[0]);
            put(");\n");
            break;
        case Op::position_out:
            put_indent();
            put("gl_Position = ");
            put_val(in.operands[0]);
            put(";\n");
            put_indent();
            put("gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;\n");
            break;
        case Op::point_size_out:
            put_indent();
            put("gl_PointSize = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::varying_out:
            put_indent();
            put("sl_varying");
            put_u32(in.literals[0]);
            put(" = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::loop_begin: {
            loop_carries_.clear();
            for (uint32_t k = i + 1; k < instructions_.size() && instructions_[k].op == Op::loop_carry; ++k) {
                const Instruction& carry = instructions_[k];
                put_indent();
                put_type(carry.type);
                put(' ');
                put_val(k);
                put(" = ");
                put_val(carry.operands[0]);
                put(";\n");
            }
            put_indent();
            put("for (uint ");
            put_val(i);
            put(" = 0u; ");
            put_val(i);
            put(" < ");
            put_val(in.operands[0]);
            put("; ++");
            put_val(i);
            put(") {\n");
            ++indent_;
            break;
        }
        case Op::loop_carry: break;
        case Op::loop_next: {
            const uint32_t carry = in.operands[0];
            put_indent();
            put_type(instructions_[carry].type);
            put(" n");
            put_u32(carry);
            put(" = ");
            put_val(in.operands[1]);
            put(";\n");
            if (!loop_carries_.push_back(carry))
                ok_ = false;
            break;
        }
        case Op::loop_end:
            for (const uint32_t carry : loop_carries_) {
                put_indent();
                put_val(carry);
                put(" = n");
                put_u32(carry);
                put(";\n");
            }
            loop_carries_.clear();
            --indent_;
            put_indent();
            put("}\n");
            break;
        case Op::if_begin: {
            const IfInfo info = if_info_[i];
            for (uint32_t m = info.merge_first; m < info.merge_end; ++m) {
                const Instruction& merge = instructions_[m];
                put_indent();
                put_type(merge.type);
                put(' ');
                put_val(m);
                put(" = ");
                put_val(merge.operands[0]);
                put(";\n");
            }
            put_indent();
            put("if (");
            put_val(in.operands[0]);
            put(") {\n");
            ++indent_;
            if_stack_[if_depth_++] = info;
            break;
        }
        case Op::if_end: {
            const IfInfo info = if_stack_[--if_depth_];
            for (uint32_t m = info.merge_first; m < info.merge_end; ++m) {
                const Instruction& merge = instructions_[m];
                put_indent();
                put_val(m);
                put(" = ");
                put_val(merge.operands[1]);
                put(";\n");
            }
            --indent_;
            put_indent();
            put("}\n");
            break;
        }
        case Op::if_merge: break;
        default:
            put_indent();
            put_type(in.type);
            put(' ');
            put_val(i);
            put(" = ");
            emit_expr(i);
            put(";\n");
            break;
        }
    }
}

bool GlslWriter::write(Vector<char>* out) {
    if (!if_info_.resize(instructions_.size(), {}))
        return false;

    std::array<uint32_t, max_if_depth> open_ifs{};
    uint32_t open_depth = 0;
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        const Instruction& in = instructions_[i];
        if (in.exact)
            any_exact_ = true;
        switch (in.op) {
        case Op::coverage_out: uses_coverage_ = true; break;
        case Op::if_begin: open_ifs[open_depth++] = i; break;
        case Op::if_end: {
            const uint32_t begin = open_ifs[--open_depth];
            uint32_t m = i + 1;
            while (m < instructions_.size() && instructions_[m].op == Op::if_merge)
                ++m;
            if_info_[begin] = {i + 1, m};
            break;
        }
        default: break;
        }
    }

    const bool fragment = program_.stage() == Stage::fragment;
    const char* prefix = fragment ? "sl_fs_" : "sl_vs_";
    const uint32_t ssbo_base = fragment ? 8u : 0u;

    if (es_) {
        put("#version 310 es\n");
        if (uses_coverage_)
            put("#extension GL_OES_sample_variables : require\n");
        if (fragment)
            put("precision highp float;\nprecision highp int;\n");
    } else {
        put("#version 430\n");
    }
    if (fragment && program_.early_fragment_tests())
        put("layout(early_fragment_tests) in;\n");
    put('\n');

    if (any_exact_)
        emit_exact_helpers();

    // Uniform blocks: sl_vs_ubo<n> / sl_fs_ubo<n> bound by name in gl_device.cpp.
    const std::span<const uint32_t> uniform_rows = program_.uniform_rows();
    for (uint32_t slot = 0; slot < uniform_rows.size(); ++slot) {
        put("layout(std140) uniform ");
        put(prefix);
        put("ubo");
        put_u32(slot);
        put(" { uvec4 rows[");
        put_u32(uniform_rows[slot]);
        put("]; } sl_u");
        put_u32(slot);
        put(";\n");
    }

    // Storage buffers: explicit binding matching gl_device.cpp (vertex 0..7, fragment 8..15).
    for (uint32_t slot = 0; slot < program_.storage_buffers(); ++slot) {
        put("layout(binding = ");
        put_u32(ssbo_base + slot);
        put(", std430) readonly buffer ");
        put(prefix);
        put("ssbo");
        put_u32(slot);
        put(" { uint data[]; } sl_sb");
        put_u32(slot);
        put(";\n");
    }

    // Sampled textures: sl_vs_tex<n> / sl_fs_tex<n> bound by name in gl_device.cpp.
    const uint32_t shadows = program_.shadow_textures();
    const uint32_t arrays = program_.array_textures();
    for (uint32_t slot = 0; slot < program_.textures(); ++slot) {
        put("uniform ");
        if (es_)
            put("highp ");
        put(((shadows >> slot) & 1u) != 0  ? "sampler2DArrayShadow "
            : ((arrays >> slot) & 1u) != 0 ? "sampler2DArray "
                                           : "sampler2D ");
        put(prefix);
        put("tex");
        put_u32(slot);
        put(";\n");
    }

    // Stage inputs and outputs.
    for (const Instruction& in : instructions_) {
        switch (in.op) {
        case Op::attribute:
            put("layout(location = ");
            put_u32(in.literals[0]);
            put(") in ");
            put_type(in.type);
            put(" sl_in");
            put_u32(in.literals[0]);
            put(";\n");
            break;
        case Op::varying:
            put("layout(location = ");
            put_u32(in.literals[0]);
            put(") ");
            if (in.literals[1] == static_cast<uint32_t>(Interpolation::flat))
                put("flat ");
            put("in ");
            put_type(in.type);
            put(" sl_varying");
            put_u32(in.literals[0]);
            put(";\n");
            break;
        case Op::varying_out:
            put("layout(location = ");
            put_u32(in.literals[0]);
            put(") ");
            if (in.literals[1] == static_cast<uint32_t>(Interpolation::flat))
                put("flat ");
            put("out ");
            put_type(instructions_[in.operands[0]].type);
            put(" sl_varying");
            put_u32(in.literals[0]);
            put(";\n");
            break;
        case Op::color_out:
            put("layout(location = ");
            put_u32(in.literals[0]);
            put(") out ");
            put_type(instructions_[in.operands[0]].type);
            put(" sl_out");
            put_u32(in.literals[0]);
            put(";\n");
            break;
        default: break;
        }
    }

    put("\nvoid main() {\n");
    indent_ = 1;
    emit_body();
    put("}\n");

    if (!ok_)
        return false;
    *out = std::move(buf_);
    return true;
}

} // namespace

sl_result write_glsl(const Program& program, Glsl* out, bool es) {
    if (out == nullptr || !program.finished())
        return SL_ERROR_INVALID_ARGUMENT;
    if (program.ray_scenes() > 0)
        return SL_ERROR_UNSUPPORTED;
    Vector<char> source;
    {
        GlslWriter writer(program, es);
        if (!writer.write(&source))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    out->source = std::move(source);
    out->bindings = {program.textures(), 0, program.storage_buffers(),
                     static_cast<uint32_t>(program.uniform_rows().size()), 0};
    return SL_OK;
}

} // namespace sonar::material_ir
