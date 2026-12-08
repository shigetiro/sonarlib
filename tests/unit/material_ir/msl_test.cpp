// SPDX-License-Identifier: GPL-3.0-or-later
// material_ir_msl: write_msl across every test program in programs.cpp, checking determinism, balanced braces,
// SDL_GPU Metal resource binding indices, reversed select() operand order, shadow comparison sampling, early fragment
// tests, depth/sample_mask outputs, exact helpers, loops, nested structured ifs, ray rejection and OOM safety.
#include "programs.hpp"

#include <material_ir/msl.hpp>
#include <material_ir/spirv.hpp>

#include <string_view>

namespace sonar::material_ir::test {
namespace {

std::string_view as_view(const Msl& m) { return {m.source.data(), m.source.size()}; }

bool braces_balanced(std::string_view text) {
    int depth = 0;
    for (char c : text) {
        if (c == '{')
            ++depth;
        else if (c == '}') {
            if (--depth < 0)
                return false;
        }
    }
    return depth == 0;
}

} // namespace

TEST_CASE("write_msl covers every test program") {
    LeakCheck leaks;
    uint32_t non_ray = 0;
    uint32_t ray_rejected = 0;
    for (uint32_t i = 0; i < program_count(); ++i) {
        const Listed listed = program(i);
        Program prog;
        Error err{};
        REQUIRE_EQ(make(listed, &prog, &err), SL_OK);
        Msl msl;
        const sl_result r = write_msl(prog, &msl);
        if (prog.ray_scenes() > 0) {
            CHECK_EQ(r, SL_ERROR_UNSUPPORTED);
            ++ray_rejected;
            continue;
        }
        REQUIRE_EQ(r, SL_OK);
        ++non_ray;
        const std::string_view text = as_view(msl);
        CHECK(!text.empty());
        CHECK(text.find("main0(") != std::string_view::npos);
        CHECK(braces_balanced(text));

        // Same program always yields identical source and matches SPIR-V resource binding counts.
        Msl again;
        REQUIRE_EQ(write_msl(prog, &again), SL_OK);
        CHECK_EQ(as_view(again), text);

        Spirv spv;
        REQUIRE_EQ(write_spirv(prog, &spv), SL_OK);
        CHECK_EQ(msl.bindings.samplers, spv.bindings.samplers);
        CHECK_EQ(msl.bindings.storage_textures, spv.bindings.storage_textures);
        CHECK_EQ(msl.bindings.storage_buffers, spv.bindings.storage_buffers);
        CHECK_EQ(msl.bindings.uniform_buffers, spv.bindings.uniform_buffers);
        CHECK_EQ(msl.bindings.acceleration_structures, 0u);
    }
    CHECK(non_ray > 50u);
    CHECK(ray_rejected > 0u);
}

TEST_CASE("write_msl resource slots and semantics") {
    LeakCheck leaks;

    // Resource limits: UBOs at buffer(0..3), storage buffers at buffer(4..11), textures/samplers at 0..15.
    {
        Program prog;
        Error err{};
        Builder b(Stage::fragment);
        limits(b, Stage::fragment);
        REQUIRE_EQ(std::move(b).finish(&prog, &err), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("[[buffer(0)]]") != std::string_view::npos);
        CHECK(s.find("[[buffer(3)]]") != std::string_view::npos);
        CHECK(s.find("[[buffer(4)]]") != std::string_view::npos);
        CHECK(s.find("[[buffer(11)]]") != std::string_view::npos);
        CHECK(s.find("[[texture(15)]]") != std::string_view::npos);
        CHECK(s.find("[[sampler(15)]]") != std::string_view::npos);
    }

    // select(cond, a, b) emits Metal's select(b, a, cond).
    {
        Builder b(Stage::fragment);
        const Value cond = emit(b, Op::constant, B1, {}, {1});
        const Value a = emit(b, Op::constant, U1, {}, {11});
        const Value bv = emit(b, Op::constant, U1, {}, {22});
        const Value sel = emit(b, Op::select, U1, {cond, a, bv});
        emit(b, Op::color_out, no_type, {sel}, {0});
        Program prog;
        REQUIRE_EQ(std::move(b).finish(&prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("select(v2, v1, v0)") != std::string_view::npos);
    }

    // Shadow comparison uses depth2d_array<float> and sample_compare(..., level(0)).
    {
        Program prog;
        REQUIRE_EQ(make(Stage::fragment, shadow_compare, &prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("depth2d_array<float>") != std::string_view::npos);
        CHECK(s.find("sample_compare(") != std::string_view::npos);
        CHECK(s.find("level(0)") != std::string_view::npos);
    }

    // Early fragment tests, depth output, coverage output, exact helpers.
    {
        Builder b(Stage::fragment);
        early_discard(b, true);
        Program prog;
        REQUIRE_EQ(std::move(b).finish(&prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("[[early_fragment_tests]]") != std::string_view::npos);
        CHECK(s.find("discard_fragment();") != std::string_view::npos);
    }
    {
        Program prog;
        REQUIRE_EQ(make(Stage::fragment, depth_write, &prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        CHECK(as_view(msl).find("[[depth(any)]]") != std::string_view::npos);
    }
    {
        Program prog;
        REQUIRE_EQ(make(Stage::fragment, coverage, &prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        CHECK(as_view(msl).find("[[sample_mask]]") != std::string_view::npos);
    }
    {
        Program prog;
        REQUIRE_EQ(make(Stage::fragment, exact_seven, &prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("sl_fadd(") != std::string_view::npos);
        CHECK(s.find("sl_fsub(") != std::string_view::npos);
        CHECK(s.find("sl_fmul(") != std::string_view::npos);
        CHECK(s.find("sl_fdiv(") != std::string_view::npos);
        CHECK(s.find("sl_dot(") != std::string_view::npos);
        CHECK(s.find("sl_vtm(") != std::string_view::npos);
    }

    // Empty fragment program (zprepass): returns void with no main0_out.
    {
        Builder b(Stage::fragment);
        Program prog;
        REQUIRE_EQ(std::move(b).finish(&prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(s.find("fragment void main0()") != std::string_view::npos);
        CHECK(s.find("main0_out") == std::string_view::npos);
    }

    // Nested if_begin / if_end / if_merge.
    {
        Builder b(Stage::fragment);
        const Value c1 = emit(b, Op::constant, B1, {}, {1});
        const Value c2 = emit(b, Op::constant, B1, {}, {1});
        const Value z = emit(b, Op::constant, U1, {}, {0});
        const Value one = emit(b, Op::constant, U1, {}, {1});
        emit(b, Op::if_begin, no_type, {c1});
        emit(b, Op::if_begin, no_type, {c2});
        const Value two = emit(b, Op::add, U1, {one, one});
        emit(b, Op::if_end, no_type);
        const Value inner = emit(b, Op::if_merge, U1, {one, two});
        emit(b, Op::if_end, no_type);
        const Value outer = emit(b, Op::if_merge, U1, {z, inner});
        emit(b, Op::color_out, no_type, {outer}, {0});
        Program prog;
        REQUIRE_EQ(std::move(b).finish(&prog, nullptr), SL_OK);
        Msl msl;
        REQUIRE_EQ(write_msl(prog, &msl), SL_OK);
        const std::string_view s = as_view(msl);
        CHECK(braces_balanced(s));
        CHECK(s.find("if (v0)") != std::string_view::npos);
        CHECK(s.find("if (v1)") != std::string_view::npos);
    }
}

TEST_CASE("write_msl errors and out of memory") {
    LeakCheck leaks;
    Program unfinished;
    Msl msl;
    CHECK_EQ(write_msl(unfinished, &msl), SL_ERROR_INVALID_ARGUMENT);
    Program prog;
    REQUIRE_EQ(make(Stage::fragment, loops, &prog, nullptr), SL_OK);
    CHECK_EQ(write_msl(prog, nullptr), SL_ERROR_INVALID_ARGUMENT);

    for (uint32_t limit = 0; limit < 16; ++limit) {
        Msl out;
        sl_result r = SL_OK;
        {
            FailFrom fail(limit);
            r = write_msl(prog, &out);
            if (!FailFrom::failed)
                break;
        }
        CHECK_EQ(r, SL_ERROR_OUT_OF_MEMORY);
        CHECK(out.source.empty());
    }
}

} // namespace sonar::material_ir::test
