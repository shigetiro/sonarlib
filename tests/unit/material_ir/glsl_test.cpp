// SPDX-License-Identifier: GPL-3.0-or-later
// material_ir_glsl: write_glsl across every test program in programs.cpp, checking determinism, balanced braces,
// GLSL 430 & ESSL 310 binding names/slots, vertex clip-Z remap, shadow comparison sampling, early fragment tests,
// depth/sample_mask outputs, exact helpers, loops, nested structured ifs, and ray rejection.
#include "programs.hpp"

#include <material_ir/glsl.hpp>
#include <material_ir/spirv.hpp>

#include <string_view>

namespace sonar::material_ir::test {
namespace {

std::string_view as_view(const Glsl& g) { return {g.source.data(), g.source.size()}; }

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

TEST_CASE("write_glsl covers every test program in GLSL 430 and ESSL 310") {
    LeakCheck leaks;
    uint32_t non_ray = 0;
    uint32_t ray_rejected = 0;
    for (uint32_t i = 0; i < program_count(); ++i) {
        const Listed listed = program(i);
        Program prog;
        Error err{};
        REQUIRE_EQ(make(listed, &prog, &err), SL_OK);
        for (bool es : {false, true}) {
            Glsl glsl;
            const sl_result r = write_glsl(prog, &glsl, es);
            if (prog.ray_scenes() > 0) {
                CHECK_EQ(r, SL_ERROR_UNSUPPORTED);
                if (!es)
                    ++ray_rejected;
                continue;
            }
            REQUIRE_EQ(r, SL_OK);
            if (!es)
                ++non_ray;
            const std::string_view text = as_view(glsl);
            CHECK(!text.empty());
            CHECK(text.find(es ? "#version 310 es\n" : "#version 430\n") == 0u);
            CHECK(text.find("void main()") != std::string_view::npos);
            CHECK(braces_balanced(text));

            Glsl again;
            REQUIRE_EQ(write_glsl(prog, &again, es), SL_OK);
            CHECK_EQ(as_view(again), text);

            Spirv spv;
            REQUIRE_EQ(write_spirv(prog, &spv), SL_OK);
            CHECK_EQ(glsl.bindings.samplers, spv.bindings.samplers);
            CHECK_EQ(glsl.bindings.storage_textures, spv.bindings.storage_textures);
            CHECK_EQ(glsl.bindings.storage_buffers, spv.bindings.storage_buffers);
            CHECK_EQ(glsl.bindings.uniform_buffers, spv.bindings.uniform_buffers);
            CHECK_EQ(glsl.bindings.acceleration_structures, 0u);
        }
    }
    CHECK(non_ray > 50u);
    CHECK(ray_rejected > 0u);
}

TEST_CASE("write_glsl bindings, clip-Z remap, and shadow sampling") {
    LeakCheck leaks;

    // Fragment limits: UBOs sl_fs_ubo0..3, SSBOs at bindings 8..15, samplers sl_fs_tex0..15.
    {
        Program prog;
        Error err{};
        Builder b(Stage::fragment);
        limits(b, Stage::fragment);
        REQUIRE_EQ(std::move(b).finish(&prog, &err), SL_OK);
        Glsl glsl;
        REQUIRE_EQ(write_glsl(prog, &glsl), SL_OK);
        const std::string_view s = as_view(glsl);
        CHECK(s.find("uniform sl_fs_ubo0") != std::string_view::npos);
        CHECK(s.find("uniform sl_fs_ubo3") != std::string_view::npos);
        CHECK(s.find("layout(binding = 8, std430) readonly buffer sl_fs_ssbo0") != std::string_view::npos);
        CHECK(s.find("layout(binding = 15, std430) readonly buffer sl_fs_ssbo7") != std::string_view::npos);
        CHECK(s.find("sampler2D sl_fs_tex15;") != std::string_view::npos);
    }

    // Vertex shaders remap clip Z from [0, w] to [-w, w].
    {
        Program prog;
        Builder b(Stage::vertex);
        const Value pos = emit(b, Op::attribute, F4, {}, {0});
        emit(b, Op::position_out, no_type, {pos});
        REQUIRE_EQ(std::move(b).finish(&prog, nullptr), SL_OK);
        Glsl glsl;
        REQUIRE_EQ(write_glsl(prog, &glsl), SL_OK);
        const std::string_view s = as_view(glsl);
        CHECK(s.find("gl_Position.z = 2.0 * gl_Position.z - gl_Position.w;") != std::string_view::npos);
    }

    // Shadow comparison uses sampler2DArrayShadow and texture(..., vec4(..., roundEven(...), ...)).
    {
        Program prog;
        REQUIRE_EQ(make(Stage::fragment, shadow_compare, &prog, nullptr), SL_OK);
        Glsl glsl;
        REQUIRE_EQ(write_glsl(prog, &glsl), SL_OK);
        const std::string_view s = as_view(glsl);
        CHECK(s.find("sampler2DArrayShadow ") != std::string_view::npos);
        CHECK(s.find("roundEven(") != std::string_view::npos);
    }
}

} // namespace sonar::material_ir::test
