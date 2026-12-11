// SPDX-License-Identifier: GPL-3.0-or-later
// The MSL 2.1 writer (material_ir/msl.hpp).
#include <material_ir/msl.hpp>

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

class MslWriter {
  public:
    explicit MslWriter(const Program& program) : program_(program), instructions_(program.instructions()) {}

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
            put("float");
            put_u32(t.columns);
            put('x');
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
        if (t.rows > 1)
            put_u32(t.rows);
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
            put("as_type<int>(");
            put_hex(bits);
            put(')');
            break;
        case Scalar::f32:
            put("as_type<float>(");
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
    Vector<char> buf_;
    Vector<IfInfo> if_info_;
    std::array<IfInfo, max_if_depth> if_stack_{};
    uint32_t if_depth_ = 0;
    Vector<uint32_t> loop_carries_;
    uint32_t indent_ = 0;
    bool has_in_struct_ = false;
    bool has_out_struct_ = false;
    bool uses_vertex_index_ = false;
    bool uses_frag_coord_ = false;
    bool uses_front_facing_ = false;
    bool any_exact_ = false;
    bool ok_ = true;
};

void MslWriter::emit_exact_helpers() {
    put("template<typename T>\n"
        "[[clang::optnone]] T sl_fadd(T l, T r) { return fma(T(1), l, r); }\n"
        "template<typename T>\n"
        "[[clang::optnone]] T sl_fsub(T l, T r) { return fma(T(-1), r, l); }\n"
        "template<typename T>\n"
        "[[clang::optnone]] T sl_fmul(T l, T r) { return fma(l, r, T(0)); }\n"
        "template<typename T>\n"
        "[[clang::optnone]] T sl_fdiv(T l, T r) { return l / r; }\n"
        "template<typename T, int N>\n"
        "[[clang::optnone]] T sl_dot(vec<T, N> a, vec<T, N> b) {\n"
        "    T s = sl_fmul(a[0], b[0]);\n"
        "    for (int i = 1; i < N; ++i) s = sl_fadd(s, sl_fmul(a[i], b[i]));\n"
        "    return s;\n"
        "}\n"
        "template<typename T, int Cols, int Rows>\n"
        "[[clang::optnone]] vec<T, Cols> sl_vtm(vec<T, Rows> v, matrix<T, Cols, Rows> m) {\n"
        "    vec<T, Cols> r = vec<T, Cols>(0);\n"
        "    for (int c = 0; c < Cols; ++c) r[c] = sl_dot(v, m[c]);\n"
        "    return r;\n"
        "}\n\n");
}

void MslWriter::emit_expr(uint32_t index) {
    const Instruction& in = instructions_[index];
    const auto op_type = [&](uint32_t k) { return instructions_[in.operands[k]].type; };
    switch (in.op) {
    case Op::attribute:
        put("in.a");
        put_u32(in.literals[0]);
        break;
    case Op::varying:
        put("in.v");
        put_u32(in.literals[0]);
        break;
    case Op::vertex_index: put("gl_VertexIndex"); break;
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
            put('[');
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
                put('[');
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
    case Op::shr: {
        put('(');
        put_val(in.operands[0]);
        put(in.op == Op::shl ? " << " : " >> ");
        if (op_type(1).scalar != in.type.scalar) {
            put_type(in.type);
            put('(');
            put_val(in.operands[1]);
            put(')');
        } else {
            put_val(in.operands[1]);
        }
        put(')');
        break;
    }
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
    case Op::bitcast:
        put("as_type<");
        put_type(in.type);
        put(">(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::eq:
    case Op::ne:
    case Op::lt:
    case Op::le:
    case Op::gt:
    case Op::ge: {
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
            put("select(");
            put_type(in.type);
            put("(false), ");
            put_val(in.operands[1]);
            put(", ");
            put_val(in.operands[0]);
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
            put("select(");
            put_val(in.operands[1]);
            put(", ");
            put_type(in.type);
            put("(true), ");
            put_val(in.operands[0]);
            put(')');
        }
        break;
    case Op::logical_not:
        if (in.type.rows == 1) {
            put("(!");
            put_val(in.operands[0]);
            put(')');
        } else {
            put("select(");
            put_type(in.type);
            put("(true), ");
            put_type(in.type);
            put("(false), ");
            put_val(in.operands[0]);
            put(')');
        }
        break;
    case Op::select:
        // Metal's select(false_val, true_val, cond) has the opposite operand order from IR select(cond, a, b).
        put("select(");
        put_val(in.operands[2]);
        put(", ");
        put_val(in.operands[1]);
        put(", ");
        put_val(in.operands[0]);
        put(')');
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
            put("sl_vtm(");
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
    case Op::round_even:
        put("rint(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sqrt:
        put("sqrt(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::inverse_sqrt:
        put("rsqrt(");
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
        put("dfdx(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::ddy:
        put("dfdy(");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sample:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(')');
        break;
    case Op::sample_bias:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", bias(");
        put_val(in.operands[1]);
        put("))");
        break;
    case Op::sample_grad:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", gradient2d(");
        put_val(in.operands[1]);
        put(", ");
        put_val(in.operands[2]);
        put("))");
        break;
    case Op::sample_level:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(", level(");
        put_val(in.operands[1]);
        put("))");
        break;
    case Op::sample_compare:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample_compare(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(".xy, uint(rint(");
        put_val(in.operands[0]);
        put(".z)), ");
        put_val(in.operands[1]);
        put(", level(0))");
        break;
    case Op::sample_array_level:
        put("sl_t");
        put_u32(in.literals[0]);
        put(".sample(sl_s");
        put_u32(in.literals[0]);
        put(", ");
        put_val(in.operands[0]);
        put(".xy, uint(rint(");
        put_val(in.operands[0]);
        put(".z)), level(");
        put_val(in.operands[1]);
        put("))");
        break;
    default: break;
    }
}

void MslWriter::emit_body() {
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        const Instruction& in = instructions_[i];
        switch (in.op) {
        case Op::discard_if:
            put_indent();
            put("if (");
            put_val(in.operands[0]);
            put(") { discard_fragment(); }\n");
            break;
        case Op::color_out:
            put_indent();
            put("out.c");
            put_u32(in.literals[0]);
            put(" = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::depth_out:
            put_indent();
            put("out.gl_FragDepth = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::coverage_out:
            put_indent();
            put("out.gl_SampleMask = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::position_out:
            put_indent();
            put("out.gl_Position = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::point_size_out:
            put_indent();
            put("out.gl_PointSize = ");
            put_val(in.operands[0]);
            put(";\n");
            break;
        case Op::varying_out:
            put_indent();
            put("out.v");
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
        case Op::loop_carry: break; // declared before the loop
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
        case Op::if_merge: break; // declared before if_begin and updated at if_end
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

bool MslWriter::write(Vector<char>* out) {
    if (!if_info_.resize(instructions_.size(), {}))
        return false;

    // Pre-scan instructions for interface structs, built-ins, exact helpers, and if_begin -> if_merge ranges.
    std::array<uint32_t, max_if_depth> open_ifs{};
    uint32_t open_depth = 0;
    for (uint32_t i = 0; i < instructions_.size(); ++i) {
        const Instruction& in = instructions_[i];
        if (in.exact)
            any_exact_ = true;
        switch (in.op) {
        case Op::attribute:
        case Op::varying: has_in_struct_ = true; break;
        case Op::vertex_index: uses_vertex_index_ = true; break;
        case Op::frag_coord: uses_frag_coord_ = true; break;
        case Op::front_facing: uses_front_facing_ = true; break;
        case Op::color_out:
        case Op::depth_out:
        case Op::coverage_out:
        case Op::position_out:
        case Op::point_size_out:
        case Op::varying_out: has_out_struct_ = true; break;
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

    put("#include <metal_stdlib>\n"
        "#include <simd/simd.h>\n"
        "using namespace metal;\n\n");

    if (any_exact_)
        emit_exact_helpers();

    // Uniform buffer structs.
    const std::span<const uint32_t> uniform_rows = program_.uniform_rows();
    for (uint32_t slot = 0; slot < uniform_rows.size(); ++slot) {
        put("struct sl_ubo_");
        put_u32(slot);
        put(" { uint4 rows[");
        put_u32(uniform_rows[slot]);
        put("]; };\n");
    }
    if (!uniform_rows.empty())
        put('\n');

    // Stage input struct.
    const bool fragment = program_.stage() == Stage::fragment;
    if (has_in_struct_) {
        put("struct main0_in {\n");
        for (const Instruction& in : instructions_) {
            if (in.op == Op::attribute) {
                put("    ");
                put_type(in.type);
                put(" a");
                put_u32(in.literals[0]);
                put(" [[attribute(");
                put_u32(in.literals[0]);
                put(")]];\n");
            } else if (in.op == Op::varying) {
                put("    ");
                put_type(in.type);
                put(" v");
                put_u32(in.literals[0]);
                put(" [[user(locn");
                put_u32(in.literals[0]);
                put(")");
                // Integral inputs are implicitly flat in MSL; decorate float flat varyings explicitly.
                if (in.literals[1] == static_cast<uint32_t>(Interpolation::flat) && in.type.scalar == Scalar::f32)
                    put(", flat");
                put("]];\n");
            }
        }
        put("};\n\n");
    }

    // Stage output struct.
    if (has_out_struct_) {
        put("struct main0_out {\n");
        for (const Instruction& in : instructions_) {
            switch (in.op) {
            case Op::position_out: put("    float4 gl_Position [[position]];\n"); break;
            case Op::point_size_out: put("    float gl_PointSize [[point_size]];\n"); break;
            case Op::varying_out:
                put("    ");
                put_type(instructions_[in.operands[0]].type);
                put(" v");
                put_u32(in.literals[0]);
                put(" [[user(locn");
                put_u32(in.literals[0]);
                put(")]];\n");
                break;
            case Op::color_out:
                put("    ");
                put_type(instructions_[in.operands[0]].type);
                put(" c");
                put_u32(in.literals[0]);
                put(" [[color(");
                put_u32(in.literals[0]);
                put(")]];\n");
                break;
            case Op::depth_out: put("    float gl_FragDepth [[depth(any)]];\n"); break;
            case Op::coverage_out: put("    uint gl_SampleMask [[sample_mask]];\n"); break;
            default: break;
            }
        }
        put("};\n\n");
    }

    // Entry point signature.
    if (fragment && program_.early_fragment_tests())
        put("[[early_fragment_tests]] ");
    put(fragment ? "fragment " : "vertex ");
    put(has_out_struct_ ? "main0_out " : "void ");
    put(msl_entry_point);
    put('(');

    bool first_param = true;
    auto comma = [&]() {
        if (!first_param)
            put(", ");
        first_param = false;
    };
    if (has_in_struct_) {
        comma();
        put("main0_in in [[stage_in]]");
    }
    if (uses_vertex_index_) {
        comma();
        put("uint gl_VertexIndex [[vertex_id]]");
    }
    if (uses_frag_coord_) {
        comma();
        put("float4 gl_FragCoord [[position]]");
    }
    if (uses_front_facing_) {
        comma();
        put("bool gl_FrontFacing [[front_facing]]");
    }
    // SDL_GPU Metal buffer binding order: uniform buffers at [0 .. U-1], then storage buffers at [U .. U+S-1].
    const uint32_t ubo_count = static_cast<uint32_t>(uniform_rows.size());
    for (uint32_t slot = 0; slot < ubo_count; ++slot) {
        comma();
        put("constant sl_ubo_");
        put_u32(slot);
        put("& sl_u");
        put_u32(slot);
        put(" [[buffer(");
        put_u32(slot);
        put(")]]");
    }
    for (uint32_t slot = 0; slot < program_.storage_buffers(); ++slot) {
        comma();
        put("const device uint* sl_sb");
        put_u32(slot);
        put(" [[buffer(");
        put_u32(ubo_count + slot);
        put(")]]");
    }
    // Sampled textures: [[texture(n)]] and [[sampler(n)]].
    const uint32_t shadows = program_.shadow_textures();
    const uint32_t arrays = program_.array_textures();
    for (uint32_t slot = 0; slot < program_.textures(); ++slot) {
        comma();
        put(((shadows >> slot) & 1u) != 0  ? "depth2d_array<float> sl_t"
            : ((arrays >> slot) & 1u) != 0 ? "texture2d_array<float> sl_t"
                                           : "texture2d<float> sl_t");
        put_u32(slot);
        put(" [[texture(");
        put_u32(slot);
        put(")]]");
    }
    for (uint32_t slot = 0; slot < program_.textures(); ++slot) {
        comma();
        put("sampler sl_s");
        put_u32(slot);
        put(" [[sampler(");
        put_u32(slot);
        put(")]]");
    }
    put(") {\n");

    indent_ = 1;
    if (has_out_struct_) {
        put_indent();
        put("main0_out out = {};\n");
    }
    emit_body();
    if (has_out_struct_) {
        put_indent();
        put("return out;\n");
    }
    put("}\n");

    if (!ok_)
        return false;
    *out = std::move(buf_);
    return true;
}

} // namespace

sl_result write_msl(const Program& program, Msl* out) {
    if (out == nullptr || !program.finished())
        return SL_ERROR_INVALID_ARGUMENT;
    if (program.ray_scenes() > 0)
        return SL_ERROR_UNSUPPORTED;
    Vector<char> source;
    {
        MslWriter writer(program);
        if (!writer.write(&source))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    out->source = std::move(source);
    out->bindings = {program.textures(), 0, program.storage_buffers(),
                     static_cast<uint32_t>(program.uniform_rows().size()), 0};
    return SL_OK;
}

} // namespace sonar::material_ir
