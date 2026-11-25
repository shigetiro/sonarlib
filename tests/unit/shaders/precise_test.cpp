// SPDX-License-Identifier: GPL-3.0-or-later
// The built-in shaders' exact float paths: in the SPIR-V of every mesh and particle vertex shader, every combiner
// fragment shader and the blend's four compute shaders, each float add, subtract, multiply, divide and
// vector-times-scalar is decorated NoContraction, and no dot product, matrix product or fma is left, as drivers fuse
// those even when they are marked; the combiner fragments and the blend write no FMix.
#include <sonar/shaders/builtin_shaders.hpp>

#include "sl_test.hpp"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <set>
#include <string_view>
#include <vector>

namespace {

// SPIR-V's opcodes and the GLSL.std.450 instructions the test reads (the SPIR-V and GLSL.std.450 specifications).
constexpr uint32_t op_ext_inst_import = 11, op_ext_inst = 12, op_decorate = 71, op_fadd = 129, op_fsub = 131,
                   op_fmul = 133, op_fdiv = 136, op_vector_times_scalar = 142, op_matrix_times_scalar = 143,
                   op_vector_times_matrix = 144, op_matrix_times_vector = 145, op_matrix_times_matrix = 146,
                   op_dot = 148;
constexpr uint32_t decoration_no_contraction = 42;
constexpr uint32_t glsl_fmix = 46, glsl_fma = 50;

// One instruction: its opcode and its words from its first, in the module's words.
struct Inst {
    uint32_t opcode;
    const uint32_t* words;
    uint32_t count;
};

std::vector<Inst> instructions(const std::vector<uint32_t>& w) {
    std::vector<Inst> out;
    REQUIRE(w.size() > 5);
    REQUIRE_EQ(w[0], 0x07230203u);
    for (size_t k = 5; k < w.size();) {
        const uint32_t count = w[k] >> 16;
        REQUIRE(count != 0);
        REQUIRE(k + count <= w.size());
        out.push_back({w[k] & 0xFFFFu, &w[k], count});
        k += count;
    }
    return out;
}

bool covered(std::string_view name) {
    const auto starts = [&](std::string_view p) { return name.substr(0, p.size()) == p; };
    const auto ends = [&](std::string_view s) {
        return name.size() >= s.size() && name.substr(name.size() - s.size()) == s;
    };
    return (starts("mesh_combiner") && ends(".frag")) || (starts("mesh") && ends(".vert")) ||
           (starts("particles") && ends(".vert")) || (starts("blend") && ends(".comp"));
}

// One shader's float operations, marked and not, and the instructions it must not hold.
struct Counts {
    uint32_t marked = 0, unmarked = 0, products = 0, fmix = 0, fma = 0;
};

Counts count(const sl_shader_blob& blob) {
    std::vector<uint32_t> words(blob.size / 4);
    std::memcpy(words.data(), blob.data, words.size() * 4);
    const std::vector<Inst> insts = instructions(words);
    std::set<uint32_t> no_contraction, glsl;
    for (const Inst& in : insts) {
        if (in.opcode == op_decorate && in.count >= 3 && in.words[2] == decoration_no_contraction) {
            no_contraction.insert(in.words[1]);
        }
        if (in.opcode == op_ext_inst_import && in.count >= 3 &&
            std::strcmp(reinterpret_cast<const char*>(&in.words[2]), "GLSL.std.450") == 0) {
            glsl.insert(in.words[1]);
        }
    }
    Counts c;
    for (const Inst& in : insts) {
        switch (in.opcode) {
        case op_fadd:
        case op_fsub:
        case op_fmul:
        case op_fdiv:
        case op_vector_times_scalar: (no_contraction.count(in.words[2]) != 0 ? c.marked : c.unmarked) += 1; break;
        case op_dot:
        case op_matrix_times_scalar:
        case op_vector_times_matrix:
        case op_matrix_times_vector:
        case op_matrix_times_matrix: c.products += 1; break;
        case op_ext_inst:
            if (in.count >= 5 && glsl.count(in.words[3]) != 0) {
                c.fmix += in.words[4] == glsl_fmix ? 1 : 0;
                c.fma += in.words[4] == glsl_fma ? 1 : 0;
            }
            break;
        default: break;
        }
    }
    return c;
}

} // namespace

TEST_CASE("every float operation of the mesh, particle, combiner and blend shaders is exact") {
    uint32_t shaders = 0, marked = 0;
    for (uint32_t n = 0; n < sonar::builtin_shaders.count; ++n) {
        const sl_shader_blob_set* set = sonar::builtin_shaders.sets[n];
        if (!covered(set->name)) {
            continue;
        }
        const sl_shader_blob* blob = sl_shader_blob_set_find(set, SL_SHADER_BLOB_SPIRV);
        REQUIRE(blob != nullptr);
        const Counts c = count(*blob);
        const std::string_view name = set->name;
        const bool no_mix = (name.substr(0, 13) == "mesh_combiner" && set->stage == SL_SHADER_BLOB_FRAGMENT) ||
                            (name.substr(0, 5) == "blend" && set->stage == SL_SHADER_BLOB_COMPUTE);
        if (c.unmarked != 0 || c.products != 0 || c.fma != 0 || (no_mix && c.fmix != 0)) {
            std::printf("%s: %u unmarked, %u dot or matrix products, %u fma, %u FMix\n", set->name, c.unmarked,
                        c.products, c.fma, c.fmix);
        }
        CHECK_EQ(c.unmarked, 0u);
        CHECK_EQ(c.products, 0u);
        CHECK_EQ(c.fma, 0u);
        if (no_mix) {
            CHECK_EQ(c.fmix, 0u);
        }
        marked += c.marked;
        ++shaders;
    }
    // 50 mesh and 4 particle vertex shaders, 12 combiner fragments and the blend's four, with motion vectors and
    // without, so a renamed one is not missed.
    std::printf("shaders %u, marked operations %u\n", shaders, marked);
    CHECK_EQ(shaders, 70u);
    CHECK(marked > 0u);
}
