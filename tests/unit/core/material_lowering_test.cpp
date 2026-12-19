// SPDX-License-Identifier: GPL-3.0-or-later
// material_lowering: spirv-val vulkan1.0 accepts every module of the corpus (the hand-made edges with their variants
// and seeded records of random words, material_records.hpp, and every record and variant the synthetic scenes lower,
// tests/data/material_lowering/scenes.txt); one record and variant always give the same bytes; the alpha test folds by
// the table; no lowered instruction is unused; a record's unused generators and channels write no varying; the
// fragment's block words are read once a vertex and passed flat; every F add, sub, mul and div is exact and no dot,
// vector_times_scalar or vector_times_matrix is written; a null out is refused; every failing allocation gives
// SL_ERROR_OUT_OF_MEMORY, leaves the out alone and leaks nothing; and a record and variant's text reads back as them.
// In floats: spirv-val accepts every module of the corpus drawn in floats; a record that fits converts no float to an
// integer in its fragment program, and one that does not lowers to GX's steps' words. With shadows: every record
// lowered with the caster variant and with the receiver's at each level is accepted; a caster writes no color, and
// nothing without an alpha test; a receiver declares the shadow texture after the material's 8 and one uniform buffer,
// and reads the key's mark from the distance row. Weighted: every skinned record lowered with weights, with and
// without motion and as a caster, is accepted, and its vertex program reads four weights by its vertex index from the
// buffer after the others, its fragment program the same as unweighted. With terms: every skinned record lowered with
// terms likewise is accepted, and its vertex program reads its vertex's entry by its vertex index from the buffer after
// the others and sums its terms in one loop, its fragment program the same as without; terms never come with made
// normals.
#include "fs_test_util.hpp"
#include "material_records.hpp"
#include "programs.hpp"
#include "render/shadows.hpp"

#include <material_ir/ir.hpp>
#include <material_ir/spirv.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#ifndef SL_TEST_SPIRV_VAL
#error "SL_TEST_SPIRV_VAL must name spirv-val"
#endif
#ifndef SONAR_TEST_SCENE_RECORDS
#error "SONAR_TEST_SCENE_RECORDS must name tests/data/material_lowering/scenes.txt"
#endif

namespace {

using namespace sonar::render;
using namespace sonar::render::test;
namespace ir = sonar::material_ir;
using ir::Op;
using sonar::material_ir::test::FailFrom;
using sonar::material_ir::test::LeakCheck;
using sonar::test::read_host_file;
using sonar::test::TempDir;
using sonar::test::write_host_file;

std::string describe(const ShaderVariant& v) {
    char text[384];
    std::snprintf(
        text, sizeof text,
        "vertex_inputs 0x%04x inputs 0x%05x combiner %u motion %d depth_color %d particles %d skinned %d "
        "weighted %d terms %d blended %d points %d gradients %d floats %d cover %u lighting %u made_normals %d "
        "relief %d caster %d blocker %d shadows %u smooth_text %d edges %d coverage %u mirrored %d reflects %u "
        "blended_color %d blended_uv %d",
        unsigned{v.vertex_inputs}, unsigned{v.inputs}, unsigned{v.combiner}, v.motion, v.depth_color, v.particles,
        v.skinned, v.weighted, v.terms, v.blended, v.points, v.gradients, v.floats, unsigned{v.cover},
        unsigned{v.lighting}, v.made_normals, v.relief, v.caster, v.blocker, unsigned{v.shadows}, v.smooth_text,
        v.edges, unsigned{v.coverage}, v.mirrored, unsigned{v.reflects}, v.blended_color, v.blended_uv);
    return text;
}

void print_case(const Lowered& c, int before) {
    if (sonar::test::case_failures() != before) {
        std::printf("    in: %s, %s\n", c.name.c_str(), describe(c.variant).c_str());
    }
}

// Lowers c's programs, or fails with the IR's error.
bool lower(const Lowered& c, LoweredPrograms* out) {
    ir::Error error{};
    const sl_result result = lower_programs(c.special, c.variant, out, &error);
    CHECK_EQ(result, SL_OK);
    if (result != SL_OK) {
        std::printf("    the IR refused it: %s at instruction %u operand %u\n", ir::describe(error.code),
                    error.instruction, unsigned{error.operand});
        return false;
    }
    return true;
}

bool makes_value(Op op) {
    switch (op) {
    case Op::discard_if:
    case Op::color_out:
    case Op::depth_out:
    case Op::coverage_out:
    case Op::position_out:
    case Op::point_size_out:
    case Op::varying_out:
    case Op::loop_next:
    case Op::loop_end:
    case Op::if_begin:
    case Op::if_end: return false;
    default: return true;
    }
}

std::string bytes(const ir::Spirv& spirv) {
    return std::string(reinterpret_cast<const char*>(spirv.words.data()), spirv.words.size() * sizeof(uint32_t));
}

std::string quoted(const std::string& text) { return "\"" + text + "\""; }

// The scenes' records, a line each, after the comment lines that start with '#'.
std::vector<Lowered> scenes() {
    std::vector<Lowered> out;
    const std::string text = read_host_file(SONAR_TEST_SCENE_RECORDS);
    REQUIRE(!text.empty());
    size_t line = 0;
    for (size_t begin = 0; begin < text.size();) {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string row = text.substr(begin, end - begin);
        begin = end + 1;
        ++line;
        if (row.empty() || row[0] == '#') {
            continue;
        }
        Lowered c{"scenes.txt line " + std::to_string(line), {}, {}};
        CHECK(parse_native(row.c_str(), &c.special, &c.variant));
        out.push_back(c);
    }
    return out;
}

// The unit's corpus: material_records.hpp's and the scenes'.
std::vector<Lowered> full_corpus() {
    std::vector<Lowered> out = corpus();
    std::vector<Lowered> more = scenes();
    out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    return out;
}

bool same_variant(const ShaderVariant& a, const ShaderVariant& b) {
    return a.vertex_inputs == b.vertex_inputs && a.inputs == b.inputs && a.combiner == b.combiner &&
           a.motion == b.motion && a.depth_color == b.depth_color && a.particles == b.particles &&
           a.skinned == b.skinned && a.weighted == b.weighted && a.terms == b.terms && a.blended == b.blended &&
           a.points == b.points && a.gradients == b.gradients && a.floats == b.floats && a.cover == b.cover &&
           a.lighting == b.lighting && a.made_normals == b.made_normals && a.relief == b.relief &&
           a.caster == b.caster && a.blocker == b.blocker && a.shadows == b.shadows && a.smooth_text == b.smooth_text &&
           a.edges == b.edges && a.coverage == b.coverage && a.mirrored == b.mirrored && a.reflects == b.reflects &&
           a.reflect_rough == b.reflect_rough && a.blended_color == b.blended_color && a.blended_uv == b.blended_uv;
}

// The unit's corpus drawn in floats.
std::vector<Lowered> floats_corpus() {
    std::vector<Lowered> out = full_corpus();
    for (Lowered& c : out) {
        c.variant.floats = true;
    }
    return out;
}

// material_records.hpp's records each marking the cover, its kinds in turn, with and without motion and depth color.
std::vector<Lowered> cover_corpus() {
    std::vector<Lowered> out = corpus();
    for (size_t k = 0; k < out.size(); ++k) {
        out[k].variant.cover = static_cast<uint8_t>(cover_alpha + k % cover_cutout);
        out[k].variant.motion = (k & 1) != 0;
        out[k].variant.depth_color = (k & 2) != 0;
    }
    return out;
}

// The unit's corpus's records that light a channel, lit at each pixel, in GX's steps and in floats in turn, with and
// without motion.
std::vector<Lowered> lighting_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : full_corpus()) {
        if (!lights_channels(c.special) || c.variant.particles) {
            continue;
        }
        c.variant.lighting = lighting_pixels;
        c.variant.floats = (out.size() & 1) != 0;
        c.variant.motion = (out.size() & 2) != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// lighting_corpus()'s records of triangles, retained, lit by made normals: their normal stream taken away.
std::vector<Lowered> made_normals_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : lighting_corpus()) {
        if (c.variant.points || c.variant.blended) {
            continue;
        }
        c.variant.vertex_inputs = static_cast<uint16_t>(c.variant.vertex_inputs & ~0x400u);
        c.variant.made_normals = true;
        c.variant.relief = true;
        out.push_back(std::move(c));
    }
    return out;
}

// The added lights' variant: lighting_corpus()'s records, every fourth pair of triangles, retained, by made normals,
// lit at each pixel and then alone, the console's lighting kept at the vertices (lighting_vertices_added); then with
// made normals the records of triangles, retained, that light no channel but have one, which a world draw receives in,
// in GX's steps and in floats in turn.
std::vector<Lowered> added_corpus() {
    std::vector<Lowered> out;
    for (const Lighting lighting : {lighting_added, lighting_vertices_added}) {
        for (Lowered& c : lighting_corpus()) {
            c.variant.lighting = lighting;
            if ((out.size() & 4) != 0 && !c.variant.points && !c.variant.blended) {
                c.variant.vertex_inputs = static_cast<uint16_t>(c.variant.vertex_inputs & ~0x400u);
                c.variant.made_normals = true;
                c.variant.relief = true;
            }
            out.push_back(std::move(c));
        }
    }
    for (Lowered& c : full_corpus()) {
        if (lights_channels(c.special) || c.special.channel_count == 0 || c.variant.particles || c.variant.points ||
            c.variant.blended) {
            continue;
        }
        c.variant.vertex_inputs = static_cast<uint16_t>(c.variant.vertex_inputs & ~0x400u);
        c.variant.lighting = lighting_added;
        c.variant.made_normals = true;
        c.variant.relief = true;
        c.variant.floats = (out.size() & 1) != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// full_corpus() with lighting_corpus() and made_normals_corpus() after it.
std::vector<Lowered> lit_full_corpus() {
    std::vector<Lowered> out = full_corpus();
    std::vector<Lowered> lit = lighting_corpus();
    out.insert(out.end(), std::make_move_iterator(lit.begin()), std::make_move_iterator(lit.end()));
    std::vector<Lowered> made = made_normals_corpus();
    out.insert(out.end(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
    return out;
}

// The shadow casters' variant: the unit's corpus's records but a particle's and one whose material writes its depth,
// lit at each vertex, without motion, depth color or a cover, as the sink builds them, in GX's steps and in floats in
// turn.
std::vector<Lowered> caster_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : full_corpus()) {
        if (c.variant.particles || c.variant.combiner == combiner_writes_depth) {
            continue;
        }
        c.variant.caster = true;
        c.variant.lighting = lighting_vertices;
        c.variant.made_normals = false;
        c.variant.relief = false;
        c.variant.motion = false;
        c.variant.depth_color = false;
        c.variant.cover = cover_none;
        c.variant.floats = (out.size() & 1) != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// The mirror's variant (17k.1): lit_full_corpus()'s records but a particle's and one whose material writes its depth,
// without motion, depth color, a cover or added lights, as the sink builds them.
std::vector<Lowered> mirror_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : lit_full_corpus()) {
        if (c.variant.particles || c.variant.combiner == combiner_writes_depth) {
            continue;
        }
        c.variant.mirrored = true;
        c.variant.motion = false;
        c.variant.depth_color = false;
        c.variant.cover = cover_none;
        if (c.variant.lighting == lighting_added) {
            c.variant.lighting = lighting_pixels;
        }
        out.push_back(std::move(c));
    }
    return out;
}

// The reflective surface's variant (17k.1): the unit's corpus's records but a particle's and one whose material
// writes its depth, and the receivers', opaque and blended in turn.
std::vector<Lowered> reflects_corpus();

// The weighted variant: lit_full_corpus()'s skinned records, with and without motion in turn, then caster_corpus()'s,
// their meshes with weights.
std::vector<Lowered> weighted_corpus() {
    std::vector<Lowered> out;
    for (std::vector<Lowered> from : {lit_full_corpus(), caster_corpus()}) {
        for (Lowered& c : from) {
            if (!c.variant.skinned) {
                continue;
            }
            c.variant.weighted = true;
            c.variant.motion = !c.variant.caster && (out.size() & 1) != 0;
            out.push_back(std::move(c));
        }
    }
    return out;
}

// The terms' variant: weighted_corpus()'s records with terms in place of weights, never with made normals.
std::vector<Lowered> terms_corpus() {
    std::vector<Lowered> out = weighted_corpus();
    for (Lowered& c : out) {
        c.variant.weighted = false;
        c.variant.terms = true;
        c.variant.made_normals = false;
        c.variant.relief = false;
    }
    return out;
}

// The receivers' variant: lighting_corpus()'s records and added_corpus()'s, then the unit's corpus's meshes that light
// no channel, the prelit ones, lit by vertices as they are and in GX's steps and in floats in turn; each at the levels
// of shadows in turn, rays among them.
std::vector<Lowered> receiver_corpus() {
    std::vector<Lowered> out;
    for (std::vector<Lowered> from : {lighting_corpus(), added_corpus()}) {
        for (Lowered& c : from) {
            c.variant.shadows = static_cast<uint8_t>(1 + out.size() % 4);
            out.push_back(std::move(c));
        }
    }
    for (Lowered& c : full_corpus()) {
        if (lights_channels(c.special) || c.variant.particles) {
            continue;
        }
        c.variant.floats = (out.size() & 1) != 0;
        c.variant.shadows = static_cast<uint8_t>(1 + out.size() % 4);
        out.push_back(std::move(c));
    }
    return out;
}

std::vector<Lowered> reflects_corpus() {
    std::vector<Lowered> out;
    for (std::vector<Lowered> from : {full_corpus(), receiver_corpus()}) {
        for (Lowered& c : from) {
            if (c.variant.particles || c.variant.combiner == combiner_writes_depth) {
                continue;
            }
            c.variant.reflects = static_cast<uint8_t>(1 + out.size() % 2);
            // Sharp and rough in turn, with each blend.
            c.variant.reflect_rough = static_cast<uint8_t>(out.size() / 2 % 2);
            // Every third of the retained triangles that light no channel but have one by made normals, which take
            // their paint's relief, the reflection's too where it is rough and opaque: every other one with the added
            // lights, whose relief it shares, else its face's own.
            if (out.size() % 3 == 0 && c.special.channel_count != 0 && !lights_channels(c.special) &&
                !c.variant.points && !c.variant.blended) {
                c.variant.vertex_inputs = static_cast<uint16_t>(c.variant.vertex_inputs & ~0x400u);
                c.variant.made_normals = true;
                c.variant.relief = true;
                if (out.size() / 12 % 2 == 0) {
                    c.variant.lighting = lighting_added;
                }
            }
            out.push_back(std::move(c));
        }
    }
    return out;
}

// The smoothed text's variant: the unit's corpus's records but the casters', in GX's steps and in floats in turn, every
// third with a cover and every fifth lit at each pixel.
std::vector<Lowered> smooth_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : full_corpus()) {
        if (c.variant.caster) {
            continue;
        }
        c.variant.smooth_text = true;
        c.variant.floats = (out.size() & 1) != 0;
        if (out.size() % 3 == 0) {
            c.variant.cover = cover_color;
        }
        if (out.size() % 5 == 0 && lights_channels(c.special) && !c.variant.particles) {
            c.variant.lighting = lighting_pixels;
        }
        out.push_back(std::move(c));
    }
    return out;
}

// The edges' variant: the unit's corpus's records but the casters', every other one's text smoothed and every third
// in floats.
std::vector<Lowered> edges_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : full_corpus()) {
        if (c.variant.caster) {
            continue;
        }
        c.variant.edges = true;
        c.variant.smooth_text = (out.size() & 1) != 0;
        c.variant.floats = out.size() % 3 == 0;
        out.push_back(std::move(c));
    }
    return out;
}

// The blended colors' variant (a 2D frame mesh's, SL_DRAW_SMOOTH_2D): the unit's corpus's blended meshes with color 0
// and no color 1, then a modulated record on such a layout with and without motion, every other one in floats.
std::vector<Lowered> blended_color_corpus() {
    std::vector<Lowered> from = full_corpus();
    for (const bool motion : {false, true}) {
        const Specialization s = modulated();
        from.push_back({"a 2D mesh", s, variant_of(s, 0x0101, combiner_plain, motion, false, Draw::blended)});
    }
    std::vector<Lowered> out;
    for (Lowered& c : from) {
        const ShaderVariant& v = c.variant;
        if (!v.blended || v.points || v.particles || v.skinned || (v.vertex_inputs & 0x300) != 0x100) {
            continue;
        }
        c.variant.blended_color = true;
        c.variant.floats = (out.size() & 1) != 0;
        out.push_back(std::move(c));
    }
    return out;
}

// The blended coordinates' variant (such a 2D frame mesh's that has texture coordinates 0 and none 1): the blended
// colors' corpus's records on such a layout.
std::vector<Lowered> blended_uv_corpus() {
    std::vector<Lowered> out;
    for (Lowered& c : blended_color_corpus()) {
        if ((c.variant.vertex_inputs & 0x3) == 0x1) {
            c.variant.blended_uv = true;
            out.push_back(std::move(c));
        }
    }
    return out;
}

// The coverage's variant: the unit's corpus's records whose cutouts are smoothed but the casters' and the early depth
// draws', then one stage under each kind of edge with and without the cutoff; their sample counts 2, 4, 8 and 16 in
// turn, every other one in floats and every third with its edges.
std::vector<Lowered> coverage_corpus() {
    std::vector<Lowered> from = full_corpus();
    const uint32_t tests[] = {
        0,
        alpha_test(SL_ALPHA_COMPARE_GREATER, SL_ALPHA_COMPARE_ALWAYS, SL_AOP_AND),
        alpha_test(SL_ALPHA_COMPARE_ALWAYS, SL_ALPHA_COMPARE_GEQUAL, SL_AOP_AND),
        alpha_test(SL_ALPHA_COMPARE_GEQUAL, SL_ALPHA_COMPARE_GREATER, SL_AOP_AND),
        alpha_test(SL_ALPHA_COMPARE_GREATER, SL_ALPHA_COMPARE_GEQUAL, SL_AOP_OR),
        alpha_test(SL_ALPHA_COMPARE_GEQUAL, SL_ALPHA_COMPARE_NEVER, SL_AOP_OR),
        alpha_test(SL_ALPHA_COMPARE_NEVER, SL_ALPHA_COMPARE_GREATER, SL_AOP_OR),
    };
    for (const uint32_t test : tests) {
        for (const uint32_t cutoff : {0u, 2u}) {
            Specialization s = modulated();
            s.constants[special_alpha_test] = test;
            s.constants[special_flags] |= cutoff;
            from.push_back({"an edge", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)});
        }
    }
    std::vector<Lowered> out;
    for (Lowered& c : from) {
        if (c.variant.caster || c.variant.combiner == combiner_early_depth || !smooths_cutouts(c.special)) {
            continue;
        }
        c.variant.coverage = static_cast<uint8_t>(2u << (out.size() % 4));
        c.variant.floats = (out.size() & 1) != 0;
        c.variant.edges = out.size() % 3 == 0;
        out.push_back(std::move(c));
    }
    return out;
}

TEST_CASE("spirv-val accepts every module of the corpus") {
    std::vector<Lowered> cases = full_corpus();
    REQUIRE(cases.size() > corpus().size()); // the scenes' records were read
    std::vector<Lowered> floats = floats_corpus();
    cases.insert(cases.end(), std::make_move_iterator(floats.begin()), std::make_move_iterator(floats.end()));
    std::vector<Lowered> covers = cover_corpus();
    cases.insert(cases.end(), std::make_move_iterator(covers.begin()), std::make_move_iterator(covers.end()));
    std::vector<Lowered> lit = lighting_corpus();
    REQUIRE(!lit.empty());
    cases.insert(cases.end(), std::make_move_iterator(lit.begin()), std::make_move_iterator(lit.end()));
    std::vector<Lowered> made = made_normals_corpus();
    REQUIRE(!made.empty());
    cases.insert(cases.end(), std::make_move_iterator(made.begin()), std::make_move_iterator(made.end()));
    std::vector<Lowered> added = added_corpus();
    REQUIRE(!added.empty());
    cases.insert(cases.end(), std::make_move_iterator(added.begin()), std::make_move_iterator(added.end()));
    std::vector<Lowered> casters = caster_corpus();
    REQUIRE(!casters.empty());
    cases.insert(cases.end(), std::make_move_iterator(casters.begin()), std::make_move_iterator(casters.end()));
    std::vector<Lowered> receivers = receiver_corpus();
    REQUIRE(!receivers.empty());
    cases.insert(cases.end(), std::make_move_iterator(receivers.begin()), std::make_move_iterator(receivers.end()));
    std::vector<Lowered> weighted = weighted_corpus();
    REQUIRE(!weighted.empty());
    cases.insert(cases.end(), std::make_move_iterator(weighted.begin()), std::make_move_iterator(weighted.end()));
    std::vector<Lowered> termed = terms_corpus();
    REQUIRE(!termed.empty());
    cases.insert(cases.end(), std::make_move_iterator(termed.begin()), std::make_move_iterator(termed.end()));
    std::vector<Lowered> smooth = smooth_corpus();
    REQUIRE(!smooth.empty());
    cases.insert(cases.end(), std::make_move_iterator(smooth.begin()), std::make_move_iterator(smooth.end()));
    std::vector<Lowered> edged = edges_corpus();
    REQUIRE(!edged.empty());
    cases.insert(cases.end(), std::make_move_iterator(edged.begin()), std::make_move_iterator(edged.end()));
    std::vector<Lowered> covered = coverage_corpus();
    REQUIRE(covered.size() >= 13); // the thirteen stages under an edge, and the corpus's records with one
    cases.insert(cases.end(), std::make_move_iterator(covered.begin()), std::make_move_iterator(covered.end()));
    std::vector<Lowered> mirrored = mirror_corpus();
    REQUIRE(!mirrored.empty());
    cases.insert(cases.end(), std::make_move_iterator(mirrored.begin()), std::make_move_iterator(mirrored.end()));
    std::vector<Lowered> reflecting = reflects_corpus();
    REQUIRE(!reflecting.empty());
    cases.insert(cases.end(), std::make_move_iterator(reflecting.begin()), std::make_move_iterator(reflecting.end()));
    std::vector<Lowered> blended = blended_color_corpus();
    REQUIRE(blended.size() >= 2); // the two 2D meshes
    cases.insert(cases.end(), std::make_move_iterator(blended.begin()), std::make_move_iterator(blended.end()));
    std::vector<Lowered> blended_uvs = blended_uv_corpus();
    REQUIRE(blended_uvs.size() >= 2); // the two 2D meshes
    cases.insert(cases.end(), std::make_move_iterator(blended_uvs.begin()), std::make_move_iterator(blended_uvs.end()));
    // Many variants write the same module: each is checked once, named by its first record.
    std::map<std::string, std::string> modules;
    for (const Lowered& c : cases) {
        const int before = sonar::test::case_failures();
        LoweredShaders shaders;
        ir::Error error{};
        const sl_result result = lower_material(c.special, c.variant, &shaders, &error);
        CHECK_EQ(result, SL_OK);
        if (result != SL_OK) {
            std::printf("    the IR refused it: %s at instruction %u operand %u\n", ir::describe(error.code),
                        error.instruction, unsigned{error.operand});
        } else {
            CHECK(!shaders.vertex.words.empty());
            CHECK(!shaders.fragment.words.empty());
            const std::string label = c.name + ", " + describe(c.variant);
            modules.emplace(bytes(shaders.vertex), label + ", vertex");
            modules.emplace(bytes(shaders.fragment), label + ", fragment");
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            break;
        }
    }
    std::printf("  %zu lowerings, %zu distinct modules\n", cases.size(), modules.size());
    const TempDir tmp("material_lowering");
    uint32_t n = 0;
    for (const auto& [code, label] : modules) {
        const std::string file = tmp / ("m" + std::to_string(n) + ".spv").c_str();
        const std::string out = tmp / ("m" + std::to_string(n) + ".out").c_str();
        ++n;
        write_host_file(file, code);
        const std::string command =
            quoted(SL_TEST_SPIRV_VAL) + " --target-env vulkan1.0 " + quoted(file) + " > " + quoted(out) + " 2>&1";
        const int status = sonar::test::run_shell_command(command);
        CHECK_EQ(status, 0);
        if (status != 0) {
            std::printf("    %s:\n%s\n", label.c_str(), read_host_file(out).c_str());
            break;
        }
    }
}

TEST_CASE("one record and variant always give the same bytes") {
    for (const Lowered& c : edges()) {
        const int before = sonar::test::case_failures();
        LoweredShaders first, second;
        REQUIRE_EQ(lower_material(c.special, c.variant, &first, nullptr), SL_OK);
        // Another record between, so nothing of the first lowering is left to reuse.
        LoweredShaders other;
        REQUIRE_EQ(lower_material(rich(), c.variant, &other, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(c.special, c.variant, &second, nullptr), SL_OK);
        CHECK(bytes(first.vertex) == bytes(second.vertex));
        CHECK(bytes(first.fragment) == bytes(second.fragment));
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            break;
        }
    }
}

// The alpha test's folding: compare 0 is false, 7 true, the others variable; the operation folds by the table; a test
// that passes writes no discard, one that fails discard_if(true), any other discard_if(!passes).
enum class Fold { pass, fail, variable };

Fold folded(uint32_t comp) { return comp == 0 ? Fold::fail : comp == 7 ? Fold::pass : Fold::variable; }

Fold folded(uint32_t op, Fold a, Fold b) {
    const bool constants = a != Fold::variable && b != Fold::variable;
    switch (op) {
    case 0: // AND
        return a == Fold::fail || b == Fold::fail ? Fold::fail : constants ? Fold::pass : Fold::variable;
    case 1: // OR
        return a == Fold::pass || b == Fold::pass ? Fold::pass : constants ? Fold::fail : Fold::variable;
    case 2: // XOR
        return !constants ? Fold::variable : a != b ? Fold::pass : Fold::fail;
    default: // XNOR
        return !constants ? Fold::variable : a == b ? Fold::pass : Fold::fail;
    }
}

TEST_CASE("the edges' variant writes another vertex program and the same fragment program") {
    uint32_t cases = 0;
    for (const Lowered& c : edges_corpus()) {
        const int before = sonar::test::case_failures();
        ShaderVariant plain = c.variant;
        plain.edges = false;
        LoweredShaders edged, unedged;
        REQUIRE_EQ(lower_material(c.special, c.variant, &edged, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(c.special, plain, &unedged, nullptr), SL_OK);
        CHECK(bytes(edged.vertex) != bytes(unedged.vertex));
        CHECK(bytes(edged.fragment) == bytes(unedged.fragment));
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            break;
        }
        ++cases;
    }
    CHECK(cases > 0);
}

TEST_CASE("the blended colors' variant writes another vertex program and the same fragment program") {
    // Where the plain program reads color 0 (location 1), the blended one reads the previous color too (location 3)
    // and is another program; where nothing reads color 0 (a caster, or channels lit from their registers), it is the
    // same program.
    uint32_t cases = 0, reading = 0;
    const auto attributes = [](const ir::Program& p) {
        std::set<uint32_t> out;
        for (const ir::Instruction& in : p.instructions()) {
            if (in.op == Op::attribute) {
                out.insert(in.literals[0]);
            }
        }
        return out;
    };
    for (const Lowered& c : blended_color_corpus()) {
        const int before = sonar::test::case_failures();
        const Lowered plain{c.name, c.special, [&] {
                                ShaderVariant v = c.variant;
                                v.blended_color = false;
                                return v;
                            }()};
        LoweredPrograms colored_programs, plain_programs;
        if (!lower(c, &colored_programs) || !lower(plain, &plain_programs)) {
            print_case(c, before);
            break;
        }
        const bool reads = attributes(plain_programs.vertex).count(1) != 0;
        CHECK((attributes(colored_programs.vertex).count(3) != 0) == reads);
        LoweredShaders colored, uncolored;
        REQUIRE_EQ(lower_material(c.special, c.variant, &colored, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(c.special, plain.variant, &uncolored, nullptr), SL_OK);
        CHECK((bytes(colored.vertex) != bytes(uncolored.vertex)) == reads);
        CHECK(bytes(colored.fragment) == bytes(uncolored.fragment));
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            break;
        }
        ++cases;
        reading += reads ? 1 : 0;
    }
    CHECK(cases > 0);
    CHECK(reading >= 2);
}

TEST_CASE("the blended coordinates' variant writes another vertex program and the same fragment program") {
    // Against the blended colors' program: where that reads coordinates 0 (location 2), this one reads the previous
    // ones too (location 4); where that reads coordinates 1 the mesh lacks (location 4, bound to the position), this
    // one reads the position itself. Either is another program; where neither is read, it is the same program.
    uint32_t cases = 0, reading = 0;
    const auto attributes = [](const ir::Program& p) {
        std::set<uint32_t> out;
        for (const ir::Instruction& in : p.instructions()) {
            if (in.op == Op::attribute) {
                out.insert(in.literals[0]);
            }
        }
        return out;
    };
    for (const Lowered& c : blended_uv_corpus()) {
        const int before = sonar::test::case_failures();
        const Lowered plain{c.name, c.special, [&] {
                                ShaderVariant v = c.variant;
                                v.blended_uv = false;
                                return v;
                            }()};
        LoweredPrograms uv_programs, plain_programs;
        if (!lower(c, &uv_programs) || !lower(plain, &plain_programs)) {
            print_case(c, before);
            break;
        }
        const std::set<uint32_t> read = attributes(plain_programs.vertex);
        const bool reads = read.count(2) != 0;
        CHECK((attributes(uv_programs.vertex).count(4) != 0) == reads);
        LoweredShaders blended, unblended;
        REQUIRE_EQ(lower_material(c.special, c.variant, &blended, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(c.special, plain.variant, &unblended, nullptr), SL_OK);
        CHECK((bytes(blended.vertex) != bytes(unblended.vertex)) == (reads || read.count(4) != 0));
        CHECK(bytes(blended.fragment) == bytes(unblended.fragment));
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            break;
        }
        ++cases;
        reading += reads ? 1 : 0;
    }
    CHECK(cases > 0);
    CHECK(reading >= 2);
}

TEST_CASE("the alpha test folds by the table") {
    uint32_t counts[3] = {};
    for (uint32_t op = 0; op < 4; ++op) {
        for (uint32_t comp0 = 0; comp0 < 8; ++comp0) {
            for (uint32_t comp1 = 0; comp1 < 8; ++comp1) {
                const int before = sonar::test::case_failures();
                Specialization s = modulated();
                s.constants[special_alpha_test] = alpha_test(comp0, comp1, op);
                const Lowered c{"alpha test", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
                LoweredPrograms programs;
                if (!lower(c, &programs)) {
                    print_case(c, before);
                    return;
                }
                const auto code = programs.fragment.instructions();
                std::vector<ir::Instruction> discards;
                for (const ir::Instruction& in : code) {
                    if (in.op == Op::discard_if) {
                        discards.push_back(in);
                    }
                }
                const Fold expected = folded(op, folded(comp0), folded(comp1));
                ++counts[static_cast<uint32_t>(expected)];
                if (expected == Fold::pass) {
                    CHECK_EQ(discards.size(), size_t{0});
                } else {
                    REQUIRE_EQ(discards.size(), size_t{1});
                    const ir::Instruction& condition = code[discards[0].operands[0]];
                    if (expected == Fold::fail) {
                        CHECK(condition.op == Op::constant);
                        CHECK_EQ(condition.literals[0], 1u);
                    } else {
                        CHECK(condition.op != Op::constant);
                    }
                }
                if (sonar::test::case_failures() != before) {
                    std::printf("    in: compares %u and %u, op %u\n", comp0, comp1, op);
                    return;
                }
            }
        }
    }
    // Pass: AND 1, OR 15, XOR 2, XNOR 2; fail: AND 15, OR 1, XOR 2, XNOR 2; the rest variable.
    CHECK_EQ(counts[0], 20u);
    CHECK_EQ(counts[1], 20u);
    CHECK_EQ(counts[2], 4u * 64u - 40u);

    // A test that is off writes none, whatever its compares.
    Specialization s = modulated();
    s.constants[special_alpha_test] = alpha_test(1, 2, 0) & ~(1u << 24);
    LoweredPrograms programs;
    REQUIRE_EQ(
        lower_programs(s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh), &programs, nullptr),
        SL_OK);
    for (const ir::Instruction& in : programs.fragment.instructions()) {
        CHECK(in.op != Op::discard_if);
    }
}

// A cutout's edge by the table: an alpha test is a threshold where each compare is GREATER or GEQUAL, or one is and
// the other is what its operation ignores (ALWAYS under AND, NEVER under OR); it is none where it always passes; and
// any other test is not an edge, so the draw keeps its discards.
enum class Edge { none, threshold, other };

Edge edged(uint32_t op, uint32_t comp0, uint32_t comp1) {
    const auto over = [](uint32_t comp) { return comp == 4 || comp == 6; };
    if (op == 0) {
        if (comp0 == 7 && comp1 == 7) {
            return Edge::none;
        }
        return (over(comp0) || comp0 == 7) && (over(comp1) || comp1 == 7) ? Edge::threshold : Edge::other;
    }
    if (op == 1) {
        if (comp0 == 7 || comp1 == 7) {
            return Edge::none;
        }
        return (over(comp0) || over(comp1)) && (over(comp0) || comp0 == 0) && (over(comp1) || comp1 == 0)
                   ? Edge::threshold
                   : Edge::other;
    }
    return Edge::other;
}

// GX's compare of an alpha with a reference.
bool compared(uint32_t comp, int a, int reference) {
    switch (comp) {
    case 0: return false;
    case 1: return a < reference;
    case 2: return a == reference;
    case 3: return a <= reference;
    case 4: return a > reference;
    case 5: return a != reference;
    case 6: return a >= reference;
    default: return true;
    }
}

// What a fragment program writes of its coverage.
struct Covers {
    size_t outs = 0, discards = 0, variable_discards = 0;
    bool differences_first = false; // a ddx and a ddy stand ahead of the first discard
    bool out_last = false;          // the coverage's output stands after every discard
};

Covers covers_of(const ir::Program& p) {
    Covers c;
    const auto code = p.instructions();
    size_t first_discard = code.size(), last_discard = 0, out = 0, ddx = code.size(), ddy = code.size();
    for (size_t i = 0; i < code.size(); ++i) {
        if (code[i].op == Op::discard_if) {
            ++c.discards;
            c.variable_discards += code[code[i].operands[0]].op != Op::constant;
            first_discard = std::min(first_discard, i);
            last_discard = i;
        } else if (code[i].op == Op::coverage_out) {
            ++c.outs;
            out = i;
        } else if (code[i].op == Op::ddx) {
            ddx = std::min(ddx, i);
        } else if (code[i].op == Op::ddy) {
            ddy = std::min(ddy, i);
        }
    }
    c.differences_first = ddx < first_discard && ddy < first_discard;
    c.out_last = c.outs != 0 && out > last_discard;
    return c;
}

TEST_CASE("with coverage, a threshold's alpha test and the cutoff write the samples of their edge, by the table") {
    // The table's thresholds are GX's test: half a step over a GREATER's reference and half a step under a GEQUAL's,
    // the higher of two under AND and the lower under OR, pass every alpha over them and no other.
    const int references[][2] = {{0, 0}, {31, 31}, {31, 128}, {128, 31}, {255, 0}, {0, 255}, {255, 255}};
    uint32_t counts[3] = {};
    for (uint32_t op = 0; op < 4; ++op) {
        for (uint32_t comp0 = 0; comp0 < 8; ++comp0) {
            for (uint32_t comp1 = 0; comp1 < 8; ++comp1) {
                const Edge edge = edged(op, comp0, comp1);
                ++counts[static_cast<uint32_t>(edge)];
                if (edge == Edge::other) {
                    continue;
                }
                for (const auto& reference : references) {
                    const auto threshold = [&](uint32_t comp, int r) { return comp == 4 ? r + 0.5 : r - 0.5; };
                    const bool first = comp0 == 4 || comp0 == 6, second = comp1 == 4 || comp1 == 6;
                    const double t0 = threshold(comp0, reference[0]), t1 = threshold(comp1, reference[1]);
                    const double t = edge == Edge::none ? -1.0
                                     : first && second  ? (op == 0 ? std::max(t0, t1) : std::min(t0, t1))
                                     : first            ? t0
                                                        : t1;
                    bool same = true;
                    for (int a = 0; a < 256; ++a) {
                        const bool x = compared(comp0, a, reference[0]), y = compared(comp1, a, reference[1]);
                        same = same && (op == 0 ? x && y : x || y) == (a > t);
                    }
                    CHECK(same);
                    if (!same) {
                        std::printf("    in: compares %u and %u, op %u, references %d and %d\n", comp0, comp1, op,
                                    reference[0], reference[1]);
                        return;
                    }
                }
            }
        }
    }
    // AND: two thresholds 4, one beside ALWAYS 4; OR: two 4, one beside NEVER 4. None: AND 1, OR 15.
    CHECK_EQ(counts[static_cast<uint32_t>(Edge::threshold)], 16u);
    CHECK_EQ(counts[static_cast<uint32_t>(Edge::none)], 16u);

    uint32_t smoothed = 0;
    for (uint32_t op = 0; op < 4; ++op) {
        for (uint32_t comp0 = 0; comp0 < 8; ++comp0) {
            for (uint32_t comp1 = 0; comp1 < 8; ++comp1) {
                for (const uint32_t cutoff : {0u, 2u}) {
                    for (const bool floats : {false, true}) {
                        const int before = sonar::test::case_failures();
                        Specialization s = modulated();
                        s.constants[special_alpha_test] = alpha_test(comp0, comp1, op);
                        s.constants[special_flags] |= cutoff;
                        ShaderVariant plain = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
                        plain.floats = floats;
                        ShaderVariant covered = plain;
                        covered.coverage = 4;
                        const Edge edge = edged(op, comp0, comp1);
                        const bool smooths = edge == Edge::threshold || (edge == Edge::none && cutoff != 0);
                        CHECK_EQ(smooths_cutouts(s), smooths);
                        LoweredShaders with, without;
                        REQUIRE_EQ(lower_material(s, covered, &with, nullptr), SL_OK);
                        REQUIRE_EQ(lower_material(s, plain, &without, nullptr), SL_OK);
                        // A draw that is not smoothed keeps both its modules. A smoothed one's fragment program
                        // changes, and its vertex program where the threshold's arithmetic, the same over a draw,
                        // is hoisted into it.
                        CHECK_EQ(bytes(with.fragment) == bytes(without.fragment), !smooths);
                        if (!smooths) {
                            CHECK(bytes(with.vertex) == bytes(without.vertex));
                        }
                        LoweredPrograms programs;
                        REQUIRE_EQ(lower_programs(s, covered, &programs, nullptr), SL_OK);
                        const Covers c = covers_of(programs.fragment);
                        if (smooths) {
                            // One discard, where no sample is left, in place of the test's and the cutoff's.
                            CHECK_EQ(c.outs, size_t{1});
                            CHECK_EQ(c.discards, size_t{1});
                            CHECK_EQ(c.variable_discards, size_t{1});
                            CHECK(c.differences_first);
                            CHECK(c.out_last);
                            ++smoothed;
                        } else {
                            CHECK_EQ(c.outs, size_t{0});
                        }
                        if (sonar::test::case_failures() != before) {
                            std::printf("    in: compares %u and %u, op %u, cutoff %u, floats %d\n", comp0, comp1, op,
                                        cutoff, floats);
                            return;
                        }
                    }
                }
            }
        }
    }
    // The 16 thresholds with and without the cutoff, and the 16 tests that always pass with it; each in both steps.
    CHECK_EQ(smoothed, (16u * 2u + 16u) * 2u);

    // A test that is off is none: the cutoff alone is smoothed, and nothing without it.
    Specialization off = modulated();
    off.constants[special_alpha_test] = alpha_test(1, 2, 0) & ~(1u << 24);
    CHECK(!smooths_cutouts(off));
    off.constants[special_flags] |= 2;
    CHECK(smooths_cutouts(off));
    ShaderVariant variant = variant_of(off, full_layout, combiner_plain, false, false, Draw::mesh);
    variant.coverage = 8;
    LoweredPrograms programs;
    REQUIRE_EQ(lower_programs(off, variant, &programs, nullptr), SL_OK);
    CHECK_EQ(covers_of(programs.fragment).outs, size_t{1});
    CHECK_EQ(covers_of(programs.fragment).discards, size_t{1});

    // The count is the target's samples, 2, 4, 8 or 16, and each writes another module.
    std::set<std::string> modules;
    for (const uint32_t count : {0u, 2u, 4u, 8u, 16u}) {
        variant.coverage = static_cast<uint8_t>(count);
        LoweredShaders shaders;
        REQUIRE_EQ(lower_material(off, variant, &shaders, nullptr), SL_OK);
        modules.insert(bytes(shaders.fragment));
    }
    CHECK_EQ(modules.size(), size_t{5});
    for (const uint32_t count : {1u, 3u, 5u, 6u, 12u, 32u, 64u}) {
        variant.coverage = static_cast<uint8_t>(count);
        CHECK_EQ(lower_programs(off, variant, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
    }
    // Never a caster's, which writes no color, nor a draw's whose depth is tested ahead of its fragment program.
    variant.coverage = 4;
    variant.caster = true;
    CHECK_EQ(lower_programs(off, variant, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
    variant.coverage = 0;
    CHECK_EQ(lower_programs(off, variant, &programs, nullptr), SL_OK);
    const Specialization opaque = modulated();
    ShaderVariant early = variant_of(opaque, full_layout, combiner_early_depth, false, false, Draw::mesh);
    CHECK_EQ(lower_programs(opaque, early, &programs, nullptr), SL_OK);
    early.coverage = 4;
    CHECK_EQ(lower_programs(opaque, early, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("no lowered instruction is unused") {
    std::vector<Lowered> cases = lit_full_corpus();
    std::vector<Lowered> casters = caster_corpus();
    cases.insert(cases.end(), std::make_move_iterator(casters.begin()), std::make_move_iterator(casters.end()));
    std::vector<Lowered> receivers = receiver_corpus();
    cases.insert(cases.end(), std::make_move_iterator(receivers.begin()), std::make_move_iterator(receivers.end()));
    std::vector<Lowered> weighted = weighted_corpus();
    cases.insert(cases.end(), std::make_move_iterator(weighted.begin()), std::make_move_iterator(weighted.end()));
    std::vector<Lowered> termed = terms_corpus();
    cases.insert(cases.end(), std::make_move_iterator(termed.begin()), std::make_move_iterator(termed.end()));
    std::vector<Lowered> covered = coverage_corpus();
    cases.insert(cases.end(), std::make_move_iterator(covered.begin()), std::make_move_iterator(covered.end()));
    std::vector<Lowered> mirrored = mirror_corpus();
    cases.insert(cases.end(), std::make_move_iterator(mirrored.begin()), std::make_move_iterator(mirrored.end()));
    std::vector<Lowered> reflecting = reflects_corpus();
    cases.insert(cases.end(), std::make_move_iterator(reflecting.begin()), std::make_move_iterator(reflecting.end()));
    std::vector<Lowered> blended = blended_color_corpus();
    cases.insert(cases.end(), std::make_move_iterator(blended.begin()), std::make_move_iterator(blended.end()));
    std::vector<Lowered> blended_uvs = blended_uv_corpus();
    cases.insert(cases.end(), std::make_move_iterator(blended_uvs.begin()), std::make_move_iterator(blended_uvs.end()));
    for (const Lowered& c : cases) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        for (const ir::Program* p : {&programs.vertex, &programs.fragment}) {
            const auto code = p->instructions();
            std::vector<bool> read(code.size(), false);
            for (const ir::Instruction& in : code) {
                for (uint32_t k = 0; k < in.operand_count; ++k) {
                    read[in.operands[k]] = true;
                }
            }
            // A loop's index is its structure, whether its body reads it or not.
            for (size_t i = 0; i < code.size(); ++i) {
                if (makes_value(code[i].op) && code[i].op != Op::loop_begin && !read[i]) {
                    CHECK(read[i]);
                    std::printf("    instruction %zu, op %u, is unused\n", i, unsigned(code[i].op));
                    break;
                }
            }
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
}

// The locations a program writes or reads.
std::set<uint32_t> varyings(const ir::Program& p, Op op) {
    std::set<uint32_t> out;
    for (const ir::Instruction& in : p.instructions()) {
        if (in.op == op) {
            out.insert(in.literals[0]);
        }
    }
    return out;
}

// The locations a program writes or reads, each with its interpolation.
std::map<uint32_t, uint32_t> interpolations(const ir::Program& p, Op op) {
    std::map<uint32_t, uint32_t> out;
    for (const ir::Instruction& in : p.instructions()) {
        if (in.op == op) {
            out[in.literals[0]] = in.literals[1];
        }
    }
    return out;
}

TEST_CASE("unused generators and channels write no varying") {
    // Three generators and two lit channels, but the one stage reads coordinate set 0 and color 0 alone.
    Specialization s = modulated();
    s.texgen_count = 3;
    s.projected = 0x6;
    s.texgens[0] = texgen(0, 5);
    s.texgens[1] = texgen(0, 6, 1);
    s.texgens[2] = texgen(1, 0, 0, 0, 0, 2);
    s.channel_count = 2;
    for (uint32_t c = 0; c < 4; ++c) {
        s.channels[c] = channel(1, 1, 0, 1, 2, 0xFF);
    }
    for (const ShaderVariant& v : every_variant(s, full_layout)) {
        const Lowered c{"unused", s, v};
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        // Particles take their color and coordinates from their own vertex; a mesh's are the generators' and
        // channels'. Either way only color 0 (location 0) and set 0 (1) are interpolated, with the motion's
        // positions (10, 11); the rest are flat, the record's row and the values the same over a draw.
        std::set<uint32_t> expected{0, 1};
        if (v.motion) {
            expected.insert({10, 11});
        }
        std::set<uint32_t> smooth;
        for (const auto& [location, interpolation] : interpolations(programs.fragment, Op::varying)) {
            if (interpolation != static_cast<uint32_t>(ir::Interpolation::flat)) {
                smooth.insert(location);
            }
        }
        CHECK(smooth == expected);
        CHECK(varyings(programs.fragment, Op::varying) == varyings(programs.vertex, Op::varying_out));
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
}

TEST_CASE("a fragment's block words are read once a vertex and passed flat") {
    // The values the same over a draw that the fragment program reads, the block's words and what is computed from them
    // alone, are computed by the vertex program and passed flat. So the fragment program loads no word at an index the
    // same over a draw, unless every location it may read is taken.
    size_t passed = 0;
    for (const Lowered& c : lit_full_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        const std::map<uint32_t, uint32_t> read = interpolations(programs.fragment, Op::varying);
        CHECK(read == interpolations(programs.vertex, Op::varying_out));
        const auto& code = programs.fragment.instructions();
        std::vector<uint8_t> same(code.size());
        size_t loads = 0;
        for (size_t i = 0; i < code.size(); ++i) {
            const ir::Instruction& in = code[i];
            bool s = in.op == Op::constant ||
                     (in.op == Op::varying && in.literals[1] == static_cast<uint32_t>(ir::Interpolation::flat));
            if (in.op == Op::add || in.op == Op::sub || in.op == Op::mul || in.op == Op::shl || in.op == Op::shr ||
                in.op == Op::bit_and || in.op == Op::bit_or || in.op == Op::convert || in.op == Op::bitcast ||
                in.op == Op::extract || in.op == Op::construct || in.op == Op::storage_load) {
                s = true;
                for (uint32_t k = 0; k < in.operand_count; ++k) {
                    s = s && same[in.operands[k]] != 0;
                }
            }
            if (in.op == Op::storage_load && s) {
                ++loads;
            }
            same[i] = s ? 1 : 0;
        }
        bool full = true;
        for (uint32_t l = 0; l < 15; ++l) {
            full = full && read.count(l) != 0;
        }
        CHECK(loads == 0 || full);
        for (const auto& [location, interpolation] : read) {
            if (location != 12 && interpolation == static_cast<uint32_t>(ir::Interpolation::flat)) {
                ++passed;
                break;
            }
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    CHECK(passed > 0);
}

TEST_CASE("lit at each pixel, the fragment reads the light rows from the base in location 12") {
    // The variant's location 12 is the block's row and the light rows' base, flat, in both programs; what of the rows
    // the fragment still loads, not hoisted to the vertex, it loads from that base. The vertex program passes the eye's
    // position and normal in 13 and 14, smooth, where the channels read them.
    size_t from_base = 0, eye = 0;
    for (const Lowered& c : lighting_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        const auto& code = programs.fragment.instructions();
        std::vector<uint8_t> based(code.size());
        bool loads = false, position = false, normal = false;
        for (size_t i = 0; i < code.size(); ++i) {
            const ir::Instruction& in = code[i];
            if (in.op == Op::varying && in.literals[0] == 12) {
                CHECK(in.type.scalar == ir::Scalar::u32);
                CHECK_EQ(in.type.rows, 2u);
                CHECK_EQ(in.literals[1], static_cast<uint32_t>(ir::Interpolation::flat));
            }
            // Where the channels read neither, the hoist may take the two, flat.
            if (in.op == Op::varying && (in.literals[0] == 13 || in.literals[0] == 14) &&
                in.literals[1] == static_cast<uint32_t>(ir::Interpolation::smooth)) {
                CHECK(in.type.scalar == ir::Scalar::f32);
                CHECK_EQ(in.type.rows, 3u);
                (in.literals[0] == 13 ? position : normal) = true;
            }
            bool b = in.op == Op::extract && code[in.operands[0]].op == Op::varying &&
                     code[in.operands[0]].literals[0] == 12 && in.literals[0] == 1;
            for (uint32_t k = 0; k < in.operand_count && !b && in.op != Op::storage_load; ++k) {
                b = based[in.operands[k]] != 0;
            }
            if (in.op == Op::storage_load) {
                b = based[in.operands[0]] != 0;
                loads = loads || b;
            }
            based[i] = b ? 1 : 0;
        }
        const auto& vertex = programs.vertex.instructions();
        for (const ir::Instruction& in : vertex) {
            if (in.op == Op::varying_out && in.literals[0] == 12) {
                CHECK(vertex[in.operands[0]].type.scalar == ir::Scalar::u32);
                CHECK_EQ(vertex[in.operands[0]].type.rows, 2u);
            }
        }
        from_base += loads ? 1 : 0;
        eye += position && normal ? 1 : 0;
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  %zu of the lit records load light rows from the base, %zu read the eye's position and normal\n",
                from_base, eye);
    CHECK(from_base > 0);
    CHECK(eye > 0);
    // A record that lights no channel, and a particle, draw the same programs either way.
    size_t unlit = 0;
    for (const Lowered& c : full_corpus()) {
        if (lights_channels(c.special) && !c.variant.particles) {
            continue;
        }
        ++unlit;
        Lowered pixels = c;
        pixels.variant.lighting = lighting_pixels;
        LoweredShaders a, b;
        REQUIRE_EQ(lower_material(c.special, c.variant, &a, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(pixels.special, pixels.variant, &b, nullptr), SL_OK);
        CHECK(bytes(a.vertex) == bytes(b.vertex));
        CHECK(bytes(a.fragment) == bytes(b.fragment));
    }
    CHECK(unlit > 0);
}

TEST_CASE("with added lights, location 12 takes the view's row, and the fragment loops over its cell's lights") {
    // Location 12 is the block's row, the light rows' base and the view's row, flat, in both programs; the fragment
    // reads the lights buffer at storage slot 1, in one loop, where what the lights add is shown: none where the colors
    // they add to are not read. A record that has no channel, and a particle, draw the programs they draw per vertex;
    // one that has a channel and lights none receives them prelit, by its normals, or its face's where it has none.
    size_t lit = 0, unlit = 0, looped = 0;
    for (const Lowered& c : added_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        bool row = false, buffer = false;
        uint32_t loops = 0;
        for (const ir::Instruction& in : programs.fragment.instructions()) {
            if (in.op == Op::varying && in.literals[0] == 12) {
                CHECK(in.type.scalar == ir::Scalar::u32);
                CHECK_EQ(in.type.rows, 3u);
                CHECK_EQ(in.literals[1], static_cast<uint32_t>(ir::Interpolation::flat));
                row = true;
            }
            buffer = buffer || (in.op == Op::storage_load && in.literals[0] == 1);
            loops += in.op == Op::loop_begin ? 1u : 0u;
        }
        CHECK(loops <= 1u);
        CHECK(loops == 0 || (row && buffer));
        looped += loops;
        for (const ir::Instruction& in : programs.vertex.instructions()) {
            CHECK(in.op != Op::loop_begin);
            if (in.op == Op::varying_out && in.literals[0] == 12) {
                CHECK(programs.vertex.instructions()[in.operands[0]].type.scalar == ir::Scalar::u32);
                CHECK_EQ(programs.vertex.instructions()[in.operands[0]].type.rows, 3u);
            }
        }
        (lights_channels(c.special) ? lit : unlit) += 1;
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  added lights: %zu lit records, %zu that light no channel, by made normals; %zu loop\n", lit, unlit,
                looped);
    CHECK(lit > 0);
    CHECK(unlit > 0);
    CHECK(looped > 0);
    size_t same = 0, prelit = 0, by_face = 0;
    for (const Lowered& c : full_corpus()) {
        if (lights_channels(c.special) && !c.variant.particles) {
            continue;
        }
        Lowered added = c;
        added.variant.lighting = lighting_added;
        LoweredShaders a, b;
        REQUIRE_EQ(lower_material(c.special, c.variant, &a, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(added.special, added.variant, &b, nullptr), SL_OK);
        if (!c.variant.particles && c.special.channel_count != 0) {
            ++prelit;
            by_face += (c.variant.vertex_inputs & 0x400) == 0 ? 1u : 0u;
            CHECK(bytes(a.fragment) != bytes(b.fragment));
            continue;
        }
        ++same;
        CHECK(bytes(a.vertex) == bytes(b.vertex));
        CHECK(bytes(a.fragment) == bytes(b.fragment));
    }
    std::printf("  %zu records the same with the lights added, %zu prelit that receive them, %zu by their faces\n",
                same, prelit, by_face);
    CHECK(same > 0);
    CHECK(by_face > 0);
}

TEST_CASE("made normals light as a normal stream does, and no generator reads them") {
    // The made normals are at location 12, three floats, read for the lighting alone. A record whose generators read no
    // normal writes the same vertex program by made normals as by its own normal stream; one whose generators do reads
    // the stream's normal as zero by made normals. The made normals' fragment program alone reads the side of its
    // triangle the pixel shows, once, to turn them where it shows the back: a stream's normals are as the game gave
    // them.
    size_t same = 0, generated = 0, unread = 0, read = 0, turned = 0;
    const auto facing_reads = [](const ir::Program& p) {
        size_t reads = 0;
        for (const ir::Instruction& in : p.instructions()) {
            reads += in.op == Op::front_facing;
        }
        return reads;
    };
    const auto reads_of_12 = [](const LoweredPrograms& programs) {
        size_t reads = 0;
        for (const ir::Instruction& in : programs.vertex.instructions()) {
            if (in.op == Op::attribute && in.literals[0] == 12) {
                CHECK(in.type.scalar == ir::Scalar::f32);
                CHECK_EQ(in.type.rows, 3u);
                ++reads;
            }
        }
        return reads;
    };
    for (const Lowered& made : made_normals_corpus()) {
        const int before = sonar::test::case_failures();
        bool reads_normal = false;
        for (uint32_t n = 0; n < std::min(made.special.texgen_count, uint32_t{SL_COMBINER_MAX_TEXGENS}); ++n) {
            reads_normal =
                reads_normal || ((made.special.texgens[n] & 3) == 0 && (made.special.texgens[n] >> 2 & 15) == 1);
        }
        LoweredPrograms programs;
        if (!lower(made, &programs)) {
            print_case(made, before);
            return;
        }
        // Read once where the lighting reads a normal, as the stream's is; a lit channel of no diffuse function and
        // no attenuation reads none.
        const size_t reads = reads_of_12(programs);
        CHECK(reads <= 1u);
        read += reads;
        Lowered stream = made;
        stream.variant.vertex_inputs = static_cast<uint16_t>(stream.variant.vertex_inputs | 0x400u);
        stream.variant.made_normals = false;
        stream.variant.relief = false;
        LoweredPrograms by_stream;
        REQUIRE(lower(stream, &by_stream));
        if (!reads_normal) {
            CHECK_EQ(reads, reads_of_12(by_stream));
        }
        const size_t turns = facing_reads(programs.fragment);
        CHECK(turns <= 1u);
        CHECK_EQ(facing_reads(by_stream.fragment), 0u);
        turned += turns;
        LoweredShaders a, b;
        REQUIRE_EQ(lower_material(made.special, made.variant, &a, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(stream.special, stream.variant, &b, nullptr), SL_OK);
        const bool equal = bytes(a.vertex) == bytes(b.vertex);
        if (reads_normal) {
            ++generated;
        } else {
            CHECK(equal);
            ++same;
        }
        // Without the stream or made normals, nothing reads location 12.
        Lowered none = made;
        none.variant.made_normals = false;
        none.variant.relief = false;
        if (lower(none, &programs)) {
            for (const ir::Instruction& in : programs.vertex.instructions()) {
                CHECK(!(in.op == Op::attribute && in.literals[0] == 12));
            }
            ++unread;
        }
        print_case(made, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  made normals: %zu records the same as by a normal stream, %zu whose generators read it, %zu reading "
                "the made normals, %zu turning them by the pixel's side\n",
                same, generated, read, turned);
    CHECK(same > 0);
    CHECK(read > 0);
    CHECK(unread > 0);
    CHECK(turned > 0);
}

TEST_CASE("the map's made normals take its paint's relief, a lit record's none") {
    // With the added lights, a prelit record's made normals tilt by its paint's relief, which reads its paint three
    // times more, here and a texel on along each axis, or not at all where no stage reads the mesh's coordinates; a
    // record that lights a channel, as the game lights characters, reads none more than by a normal stream.
    const auto samples = [](const ir::Program& p) {
        size_t n = 0;
        for (const ir::Instruction& in : p.instructions()) {
            n += in.op == Op::sample_bias ? 1u : 0u;
        }
        return n;
    };
    const auto loads = [](const ir::Program& p) {
        size_t n = 0;
        for (const ir::Instruction& in : p.instructions()) {
            n += in.op == Op::storage_load ? 1u : 0u;
        }
        return n;
    };
    size_t relief = 0, flat = 0, lit = 0;
    for (const Lowered& made : added_corpus()) {
        if (!made.variant.made_normals) {
            continue;
        }
        const int before = sonar::test::case_failures();
        Lowered stream = made;
        stream.variant.vertex_inputs = static_cast<uint16_t>(stream.variant.vertex_inputs | 0x400u);
        stream.variant.made_normals = false;
        stream.variant.relief = false;
        LoweredPrograms a, b;
        REQUIRE(lower(made, &a));
        REQUIRE(lower(stream, &b));
        const size_t by_made = samples(a.fragment), by_stream = samples(b.fragment);
        if (lights_channels(made.special)) {
            CHECK_EQ(by_made, by_stream);
            ++lit;
        } else {
            CHECK((by_made == by_stream || by_made == by_stream + 3));
            relief += by_made == by_stream + 3 ? 1u : 0u;
            flat += by_made == by_stream ? 1u : 0u;
        }
        print_case(made, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  relief: %zu prelit records with their paint's, %zu with none, %zu lit records\n", relief, flat, lit);
    CHECK(lit > 0);
    // The map's own record: its paint at the mesh's first coordinates times its vertex color, its channel unlit. Its
    // relief reads the paint three times more; from a generator of positions, which no paint is laid by, it reads none,
    // lit by its channel, as a character is, none, and drawn blended, as a glow or a screen is, none.
    const auto map_record = [&](uint32_t source, uint32_t lit_channel, bool opaque = true) {
        Specialization s = modulated();
        s.texgen_count = 1;
        s.texgens[0] = texgen(0, source);
        s.channel_count = 1;
        s.channels[0] = channel(lit_channel, 1, 1, 2, 2, lit_channel);
        Lowered made{
            "map", s,
            variant_of(s, static_cast<uint16_t>(full_layout & ~0x400u), combiner_plain, false, false, Draw::mesh)};
        made.variant.lighting = lighting_added;
        made.variant.made_normals = true;
        made.variant.relief = opaque;
        Lowered stream = made;
        stream.variant.vertex_inputs = full_layout;
        stream.variant.made_normals = false;
        stream.variant.relief = false;
        LoweredPrograms a, b;
        REQUIRE(lower(made, &a));
        REQUIRE(lower(stream, &b));
        return std::array{samples(a.fragment), samples(b.fragment), loads(a.fragment), loads(b.fragment)};
    };
    // Where its paint tilts its normal, its baked light takes the relief too, by the world's up and key direction in
    // the view's lights-buffer header: five central-difference + cavity samples, one up-row load, and two key-light
    // header loads for key specular on every opaque relief-enabled draw and every color-lit draw (blended prelit
    // layers take none).
    const auto painted = map_record(5, 0);
    CHECK_EQ(painted[0], painted[1] + 5);
    CHECK_EQ(painted[2], painted[3] + 3);
    const auto placed = map_record(0, 0);
    CHECK_EQ(placed[0], placed[1]);
    CHECK_EQ(placed[2], placed[3] + 2);
    const auto lit_map = map_record(5, 1);
    CHECK_EQ(lit_map[0], lit_map[1]);
    CHECK_EQ(lit_map[2], lit_map[3]);
    const auto layer = map_record(5, 0, false);
    CHECK_EQ(layer[0], layer[1]);
    CHECK_EQ(layer[2], layer[3]);
}

// How many of a program's loads may read a light's distance row's fourth component, the key light's mark: a load of the
// records at an index that adds 4 * (2 + 5 * i + 4) + 3 to a base, as to the light block's for light i.
size_t key_mark_loads(const ir::Program& p) {
    const auto code = p.instructions();
    size_t out = 0;
    for (const ir::Instruction& in : code) {
        if (in.op != Op::storage_load || in.literals[0] != 0 || code[in.operands[0]].op != Op::add) {
            continue;
        }
        const ir::Instruction& index = code[in.operands[0]];
        for (uint32_t k = 0; k < 2; ++k) {
            const ir::Instruction& v = code[index.operands[k]];
            if (v.op == Op::constant && v.literals[0] >= 27 && v.literals[0] < 27 + 8 * 20 &&
                (v.literals[0] - 27) % 20 == 0) {
                ++out;
                break;
            }
        }
    }
    return out;
}

TEST_CASE("a caster writes no color, and a receiver reads its maps after the material's textures") {
    const auto count_of = [](const ir::Program& p, Op op) {
        size_t n = 0;
        for (const ir::Instruction& in : p.instructions()) {
            n += in.op == op ? 1u : 0u;
        }
        return n;
    };
    // A caster's fragment program has no output, its alpha test's discards alone (GX's and the material's cutoff), and
    // none without one; its vertex program reads the light's clip from the four rows of uniform slot 0.
    size_t tested = 0, empty = 0;
    for (const Lowered& c : caster_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        size_t discards = 0;
        for (const ir::Instruction& in : programs.fragment.instructions()) {
            CHECK(in.op != Op::color_out);
            CHECK(in.op != Op::depth_out);
            discards += in.op == Op::discard_if ? 1u : 0u;
        }
        if (discards == 0) {
            CHECK(programs.fragment.instructions().empty());
            ++empty;
        } else {
            ++tested;
        }
        // Neither GX's alpha test nor the material's cutoff.
        if ((c.special.constants[special_alpha_test] >> 24) == 0 && (c.special.constants[special_flags] & 2) == 0) {
            CHECK_EQ(discards, size_t{0});
        }
        CHECK(programs.fragment.uniform_rows().empty());
        CHECK_EQ(programs.vertex.uniform_rows().size(), size_t{1});
        if (programs.vertex.uniform_rows().size() == 1) {
            CHECK_EQ(programs.vertex.uniform_rows()[0], 4u);
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  casters: %zu discard by their alpha test, %zu write no instruction\n", tested, empty);
    CHECK(tested > 0);
    CHECK(empty > 0);
    // A particle's caster, and one whose material writes its depth, are refused.
    for (const Lowered& c : full_corpus()) {
        if (!c.variant.particles && c.variant.combiner != combiner_writes_depth) {
            continue;
        }
        ShaderVariant v = c.variant;
        v.caster = true;
        LoweredPrograms programs;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
    }

    // A blocker's (the prelit world drawn into the blocker map) is a caster's with one discard more: it keeps a
    // fragment only beyond the nearest caster in the last map, which it reads at slot 8 through one uniform row.
    size_t blockers = 0;
    for (const Lowered& c : caster_corpus()) {
        const int before = sonar::test::case_failures();
        Lowered b = c;
        b.variant.blocker = true;
        LoweredPrograms programs, caster;
        if (!lower(b, &programs) || !lower(c, &caster)) {
            print_case(b, before);
            return;
        }
        const ir::Program& f = programs.fragment;
        for (const ir::Instruction& in : f.instructions()) {
            CHECK(in.op != Op::color_out);
            CHECK(in.op != Op::depth_out);
            if (in.op == Op::sample_compare) {
                CHECK_EQ(in.literals[0], 8u);
            }
        }
        CHECK_EQ(count_of(f, Op::sample_compare), size_t{1});
        CHECK_EQ(count_of(f, Op::discard_if), count_of(caster.fragment, Op::discard_if) + 1);
        CHECK_EQ(f.textures(), 9u);
        CHECK_EQ(f.shadow_textures(), 1u << 8);
        REQUIRE_EQ(f.uniform_rows().size(), size_t{1});
        CHECK_EQ(f.uniform_rows()[0], static_cast<uint32_t>(sizeof(sonar::render::BlockerRow) / 16));
        REQUIRE_EQ(programs.vertex.uniform_rows().size(), size_t{1});
        CHECK_EQ(programs.vertex.uniform_rows()[0], 4u);
        ++blockers;
        print_case(b, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    CHECK(blockers > 0);
    // A blocker that is not a caster is refused.
    {
        const Lowered c = caster_corpus().front();
        ShaderVariant v = c.variant;
        v.caster = false;
        v.blocker = true;
        LoweredPrograms programs;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
    }

    // A receiver's fragment program declares the material's 8 textures, read or not, and the shadow texture after
    // them, which each comparison samples, and one uniform buffer of the block's rows. One that lights a channel
    // reads the key's mark where it compares, which the same record without shadows does not read. A prelit one
    // compares always, and its fragment program reads no mark more: it takes its surface's normal from one derivative
    // each way of its eye position, which, lit by vertices, it makes from the clip x, y and w its vertex program writes
    // at location 13, smooth; the same record without shadows reads no smooth varying there, and the same others that
    // are not flat (the flat ones are the hoist's, which has more to carry). One whose material writes a constant or
    // its value inverted reads nothing more than without shadows, and neither does one in floats whose color is 0
    // whatever its pixel, as a stage's rasterized color is for a mesh that has none: its share folds away.
    size_t compared = 0, marked = 0, ambient_only = 0, by_added = 0, prelit = 0, by_clip = 0, unshaded = 0, black = 0;
    // Whether the color a fragment program writes has red, green and blue of 0 whatever its pixel.
    const auto writes_black = [](const ir::Program& p) {
        const std::span<const ir::Instruction> code = p.instructions();
        const auto zero = [&code](const auto& self, uint32_t v, uint32_t k) -> bool {
            const ir::Instruction& in = code[v];
            if (in.op == Op::constant) {
                return std::bit_cast<float>(in.literals[in.literal_count == 1 ? 0u : k]) == 0.0f;
            }
            if (in.op == Op::extract) {
                return self(self, in.operands[0], in.literals[0]);
            }
            if (in.op != Op::construct) {
                return false;
            }
            for (uint32_t o = 0; o < in.operand_count; ++o) {
                const uint32_t rows = code[in.operands[o]].type.rows;
                if (k < rows) {
                    return self(self, in.operands[o], k);
                }
                k -= rows;
            }
            return false;
        };
        for (const ir::Instruction& in : code) {
            if (in.op == Op::color_out && in.literals[0] == 0) {
                return zero(zero, in.operands[0], 0) && zero(zero, in.operands[0], 1) && zero(zero, in.operands[0], 2);
            }
        }
        return false;
    };
    // The locations a fragment program reads that are not flat.
    const auto unflat = [](const ir::Program& p) {
        std::set<uint32_t> out;
        for (const ir::Instruction& in : p.instructions()) {
            if (in.op == Op::varying && in.literals[1] != static_cast<uint32_t>(ir::Interpolation::flat)) {
                out.insert(in.literals[0]);
            }
        }
        return out;
    };
    const auto smooth_13 = [](const ir::Program& p, Op op) {
        for (const ir::Instruction& in : p.instructions()) {
            if (in.op == op && in.literals[0] == 13 &&
                (op == Op::varying_out || in.literals[1] == static_cast<uint32_t>(ir::Interpolation::smooth))) {
                return true;
            }
        }
        return false;
    };
    for (const Lowered& c : receiver_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs, plain;
        Lowered off = c;
        off.variant.shadows = 0;
        if (!lower(c, &programs) || !lower(off, &plain)) {
            print_case(c, before);
            return;
        }
        const ir::Program& f = programs.fragment;
        // The maps at 8 and the blocker map at 9, the textures before them declared; or at rays the scene of rays and
        // no shadow texture. Either reads the same block. A shadowed one compares with the maps, and with the blocker
        // map at its point and the last filter's four corners, or traces rays (compares, for what follows).
        const bool rays = c.variant.shadows == sonar::render::shadow_rays;
        if (rays) {
            CHECK_EQ(f.shadow_textures(), 0u);
            CHECK_EQ(f.ray_scenes(), 1u);
            CHECK_EQ(count_of(f, Op::sample_compare), 0u);
        } else {
            const bool pcss = c.variant.shadows >= 2;
            CHECK_EQ(f.textures(), pcss ? 13u : 10u);
            CHECK_EQ(f.shadow_textures(), 1u << 8 | 1u << 9);
            CHECK_EQ(f.array_textures(), pcss ? 1u << 12 : 0u);
            CHECK_EQ(f.ray_scenes(), 0u);
        }
        REQUIRE_EQ(f.uniform_rows().size(), size_t{1});
        CHECK_EQ(f.uniform_rows()[0], static_cast<uint32_t>(sizeof(sonar::render::ShadowUniforms) / 16));
        bool compares = false;
        size_t blocker_reads = 0;
        for (const ir::Instruction& in : f.instructions()) {
            if (in.op == Op::sample_compare) {
                CHECK((in.literals[0] == 8u || in.literals[0] == 9u));
                blocker_reads += in.literals[0] == 9u ? 1u : 0u;
                compares = true;
            }
            // A ray's candidates: its casters, cut-outs met where their alpha passes.
            if (in.op == Op::ray_blocked || in.op == Op::ray_candidates) {
                CHECK(rays);
                CHECK_EQ(in.literals[0], 0u);
                compares = true;
            }
        }
        // Each shadowed tap compares with the blocker map on its own coordinates (4 outer + 4 cascade blend + 2 looped
        // adaptive roof occlusion taps at low; plus 5 probe checks and 2 adaptive PCF stage loops at medium/high).
        const size_t expected_blockers = c.variant.shadows >= 2 ? 13u : 10u;
        CHECK(rays || !compares || blocker_reads == expected_blockers);
        CHECK(blocker_reads < count_of(f, Op::sample_compare) || blocker_reads == 0);
        // Other blocks' words may sit at the same offsets from their bases: the loads the plain record makes there.
        const size_t marks = key_mark_loads(programs.vertex) + key_mark_loads(f);
        const size_t others = key_mark_loads(plain.vertex) + key_mark_loads(plain.fragment);
        const bool writes_value = ((c.special.constants[special_fog] >> 13) & 3) == SL_COMBINER_WRITE_VALUE;
        if (lights_channels(c.special)) {
            // A lit color channel takes the shadow on the key's share of its lights, which reads the key's mark, and
            // on its ambient light under the sky (ShadowUniforms::info), which reads none: a channel lit by its
            // ambient alone compares with no mark.
            bool lit_color = false;
            for (uint32_t j = 0; j < std::min(c.special.channel_count, 2u); ++j) {
                lit_color = lit_color || (c.special.channels[j] & 1) != 0;
            }
            // At rays the added lights trace rays of their own wherever they light, a channel the game leaves unlit
            // among them: a record that compares so, with no mark and no lit color, does not without them.
            bool added_rays = false;
            if (rays && compares && marks == others && !lit_color &&
                (c.variant.lighting == lighting_added || c.variant.lighting == lighting_vertices_added)) {
                Lowered bare = c;
                bare.variant.lighting = c.variant.lighting == lighting_added ? lighting_pixels : lighting_vertices;
                LoweredPrograms unadded;
                REQUIRE(lower(bare, &unadded));
                added_rays = count_of(unadded.fragment, Op::ray_candidates) == 0 &&
                             count_of(unadded.fragment, Op::ray_blocked) == 0;
            }
            CHECK(marks >= others);
            CHECK(compares || marks == others);
            CHECK(!compares || marks > others || lit_color || added_rays);
            ambient_only += compares && marks == others && !added_rays ? 1u : 0u;
            by_added += added_rays ? 1u : 0u;
            // Its key light's shadow turns with its face (facing_visibility), whose three derivatives it takes, or
            // shares with the added lights where they light by the face (lit_by_face): a fragment that reads no key
            // mark of its own takes the ambient light's shadow alone, which does not turn.
            const size_t derivatives = count_of(f, Op::ddx), plain_derivatives = count_of(plain.fragment, Op::ddx);
            const bool keyed = key_mark_loads(f) > key_mark_loads(plain.fragment);
            CHECK((derivatives == plain_derivatives + 3 ||
                   (derivatives == plain_derivatives && (derivatives >= 3 || !keyed))));
        } else if (!writes_value) {
            // A constant has no color to shade, and an inverted one would come out lighter: neither is shadowed.
            CHECK(!compares);
            CHECK_EQ(marks, others);
            CHECK_EQ(count_of(f, Op::ddx), count_of(plain.fragment, Op::ddx));
            CHECK(varyings(f, Op::varying) == varyings(plain.fragment, Op::varying));
            ++unshaded;
        } else if (c.variant.floats && writes_black(plain.fragment)) {
            CHECK(!compares);
            CHECK_EQ(marks, others);
            CHECK_EQ(count_of(f, Op::ddx), count_of(plain.fragment, Op::ddx));
            CHECK(varyings(f, Op::varying) == varyings(plain.fragment, Op::varying));
            CHECK(varyings(programs.vertex, Op::varying_out) == varyings(plain.vertex, Op::varying_out));
            ++black;
        } else {
            // Its vertex program may make an eye position it did not make before, from its record's rows, and may
            // carry less of the hoist, which has one location fewer where the fragment program reads location 13:
            // the two programs' loads together may be fewer than the plain record's.
            CHECK(compares);
            CHECK_EQ(key_mark_loads(f), key_mark_loads(plain.fragment));
            CHECK_EQ(count_of(f, Op::ddx), count_of(plain.fragment, Op::ddx) + 1);
            CHECK_EQ(count_of(f, Op::ddy), count_of(plain.fragment, Op::ddy) + 1);
            CHECK(interpolations(f, Op::varying) == interpolations(programs.vertex, Op::varying_out));
            ++prelit;
            if (!smooth_13(plain.fragment, Op::varying)) {
                CHECK(smooth_13(f, Op::varying));
                CHECK(smooth_13(programs.vertex, Op::varying_out));
                std::set<uint32_t> expected = unflat(plain.fragment);
                expected.insert(13);
                CHECK(unflat(f) == expected);
                ++by_clip;
            }
        }
        compared += compares ? 1u : 0u;
        marked += lights_channels(c.special) && marks > others ? 1u : 0u;
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  receivers: %zu compare with the maps, %zu read the key's mark, %zu lit by their ambient alone, %zu "
                "by the added lights' rays alone, %zu prelit, %zu of them by their clip position, %zu with no color to "
                "shade, %zu whose color is 0\n",
                compared, marked, ambient_only, by_added, prelit, by_clip, unshaded, black);
    CHECK(compared > 0);
    CHECK(marked > 0);
    CHECK(prelit > by_clip);
    CHECK(by_clip > 0);
    CHECK(unshaded > 0);
    CHECK(black > 0);
}

TEST_CASE("the mirror's vertex program reads its five rows, and a reflective surface the mirror after the maps") {
    // The mirror's: one uniform block of the matrix's four rows and the depth range's, at vertex slot 0, and the
    // fragment program's color its one output; no block of the fragment's.
    size_t mirrors = 0;
    for (const Lowered& c : mirror_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        REQUIRE_EQ(programs.vertex.uniform_rows().size(), size_t{1});
        CHECK_EQ(programs.vertex.uniform_rows()[0], sonar::render::mirror_vertex_rows);
        CHECK(programs.fragment.uniform_rows().empty());
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
        ++mirrors;
    }
    // A reflective surface's: the material's 8 textures, the maps' and the blocker map's slots, the mirror at 10 and
    // the march's result at 11, which one level-0 sample each reads; one fragment block of the shadows' rows and the
    // mirror's after them, whether it receives or not.
    size_t surfaces = 0;
    for (const Lowered& c : reflects_corpus()) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        const ir::Program& f = programs.fragment;
        const bool maps = c.variant.shadows != 0 && c.variant.shadows != sonar::render::shadow_rays;
        const bool pcss = maps && c.variant.shadows >= 2;
        CHECK_EQ(f.textures(), pcss ? 13u : 12u);
        CHECK_EQ(f.shadow_textures(), maps ? 1u << 8 | 1u << 9 : 0u);
        CHECK_EQ(f.array_textures(), pcss ? 1u << 12 : 0u);
        CHECK_EQ(f.ray_scenes(), c.variant.shadows == sonar::render::shadow_rays ? 1u : 0u);
        REQUIRE_EQ(f.uniform_rows().size(), size_t{1});
        CHECK_EQ(f.uniform_rows()[0],
                 static_cast<uint32_t>(
                     (sizeof(sonar::render::ShadowUniforms) + sizeof(sonar::render::ReflectUniforms)) / 16));
        size_t mirror_reads = 0, march_reads = 0;
        for (const ir::Instruction& in : f.instructions()) {
            mirror_reads += in.op == Op::sample_level && in.literals[0] == sonar::render::reflect_texture_slot;
            march_reads += in.op == Op::sample_level && in.literals[0] == sonar::render::march_result_slot;
        }
        CHECK_EQ(mirror_reads, size_t{1});
        CHECK_EQ(march_reads, size_t{1});
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
        ++surfaces;
    }
    // The same as the march's surfaces, unlit and unshadowed (gpu_sink.cpp, surface_key): two outputs, the eye
    // position at 0 and the face at 1, no texture past the material's, the same block, and the discards it had.
    size_t marched = 0;
    for (const Lowered& from : reflects_corpus()) {
        Lowered shading = from;
        shading.variant.shadows = 0;
        shading.variant.lighting = 0;
        shading.variant.made_normals = false;
        shading.variant.relief = false;
        shading.variant.smooth_text = false;
        shading.variant.coverage = 0;
        shading.variant.motion = false;
        shading.variant.depth_color = false;
        shading.variant.cover = cover_none;
        Lowered c = shading;
        c.variant.reflects = sonar::render::reflects_surface;
        const int before = sonar::test::case_failures();
        LoweredPrograms programs, shaded;
        if (!lower(c, &programs) || !lower(shading, &shaded)) {
            print_case(c, before);
            return;
        }
        const ir::Program& f = programs.fragment;
        CHECK(f.textures() <= SL_DRAW_MAX_TEXTURES);
        REQUIRE_EQ(f.uniform_rows().size(), size_t{1});
        CHECK_EQ(f.uniform_rows()[0], shaded.fragment.uniform_rows()[0]);
        std::set<uint32_t> targets;
        size_t discards = 0, shaded_discards = 0;
        for (const ir::Instruction& in : f.instructions()) {
            if (in.op == Op::color_out) {
                targets.insert(in.literals[0]);
            }
            discards += in.op == Op::discard_if;
        }
        for (const ir::Instruction& in : shaded.fragment.instructions()) {
            shaded_discards += in.op == Op::discard_if;
        }
        CHECK((targets == std::set<uint32_t>{0u, 1u}));
        CHECK_EQ(discards, shaded_discards);
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
        ++marched;
    }
    std::printf("  %zu mirrored, %zu reflective, %zu marched surfaces\n", mirrors, surfaces, marched);
    CHECK(marched > 0);
    // A particle's or a caster's of either, and a mirror's that reflects or moves, are refused.
    for (const Lowered& c : full_corpus()) {
        ShaderVariant v = c.variant;
        LoweredPrograms programs;
        if (v.particles) {
            v.mirrored = true;
            CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
            v.mirrored = false;
            v.reflects = 1;
            CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
            continue;
        }
        v.mirrored = true;
        v.reflects = 1;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        v.reflects = 0;
        v.motion = true;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        v = c.variant;
        v.reflects = 4;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        // A surface for the march that moves.
        v.reflects = sonar::render::reflects_surface;
        v.motion = true;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        v.motion = false;
        // A step of roughness past the table's, or without a blend of the mirror.
        v.reflects = 1;
        v.reflect_rough = sonar::render::reflect_rough_steps;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        v.reflects = 0;
        v.reflect_rough = 1;
        CHECK_EQ(lower_programs(c.special, v, &programs, nullptr), SL_ERROR_INVALID_ARGUMENT);
        break;
    }
}

TEST_CASE("a weighted vertex program reads four weights by its vertex index at storage buffer 3, or 4 with motion") {
    // Beside the same variant unweighted: one storage buffer more, the one vertex index and the one load of four words
    // from the last buffer, and the same fragment program.
    size_t moving = 0, still = 0, casters = 0;
    for (const Lowered& c : weighted_corpus()) {
        const int before = sonar::test::case_failures();
        Lowered rigid = c;
        rigid.variant.weighted = false;
        LoweredPrograms a, b;
        if (!lower(c, &a) || !lower(rigid, &b)) {
            print_case(c, before);
            return;
        }
        const uint32_t slot = c.variant.motion ? 4u : 3u;
        CHECK_EQ(a.vertex.storage_buffers(), slot + 1);
        CHECK_EQ(a.vertex.storage_buffers(), b.vertex.storage_buffers() + 1);
        size_t indices = 0, loads = 0;
        for (const ir::Instruction& in : a.vertex.instructions()) {
            indices += in.op == Op::vertex_index ? 1 : 0;
            if (in.op == Op::storage_load && in.literals[0] == slot) {
                CHECK_EQ(in.literals[1], 4u);
                ++loads;
            }
        }
        CHECK_EQ(indices, 1u);
        CHECK_EQ(loads, 1u);
        for (const ir::Instruction& in : b.vertex.instructions()) {
            CHECK(in.op != Op::vertex_index);
        }
        LoweredShaders x, y;
        REQUIRE_EQ(lower_material(c.special, c.variant, &x, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(rigid.special, rigid.variant, &y, nullptr), SL_OK);
        CHECK(bytes(x.vertex) != bytes(y.vertex));
        CHECK(bytes(x.fragment) == bytes(y.fragment));
        (c.variant.caster ? casters : c.variant.motion ? moving : still) += 1;
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  %zu weighted with motion, %zu without, %zu casters\n", moving, still, casters);
    CHECK(moving > 0);
    CHECK(still > 0);
    CHECK(casters > 0);
}

TEST_CASE("a vertex program with terms reads its vertex's entry by its vertex index at storage buffer 3, or 4 with "
          "motion, and sums its terms in one loop") {
    // Beside the same variant rigid: one storage buffer more, the one vertex index, one loop, the load of the entry's
    // two words and in the loop the loads of a term's two rows of four from the last buffer, and the same fragment
    // program.
    size_t moving = 0, still = 0, casters = 0;
    for (const Lowered& c : terms_corpus()) {
        const int before = sonar::test::case_failures();
        Lowered rigid = c;
        rigid.variant.terms = false;
        LoweredPrograms a, b;
        if (!lower(c, &a) || !lower(rigid, &b)) {
            print_case(c, before);
            return;
        }
        const uint32_t slot = c.variant.motion ? 4u : 3u;
        CHECK_EQ(a.vertex.storage_buffers(), slot + 1);
        CHECK_EQ(a.vertex.storage_buffers(), b.vertex.storage_buffers() + 1);
        size_t indices = 0, loops = 0, entries = 0, rows = 0, carries = 0, nexts = 0;
        bool inside = false;
        for (const ir::Instruction& in : a.vertex.instructions()) {
            indices += in.op == Op::vertex_index ? 1 : 0;
            loops += in.op == Op::loop_begin ? 1 : 0;
            carries += in.op == Op::loop_carry ? 1 : 0;
            nexts += in.op == Op::loop_next ? 1 : 0;
            inside = in.op == Op::loop_begin ? true : in.op == Op::loop_end ? false : inside;
            if (in.op == Op::storage_load && in.literals[0] == slot) {
                CHECK_EQ(in.literals[1], inside ? 4u : 2u);
                (inside ? rows : entries) += 1;
            }
        }
        CHECK_EQ(indices, 1u);
        CHECK_EQ(loops, 1u);
        CHECK_EQ(entries, 1u);
        CHECK_EQ(rows, 2u);
        // The position's sum, and the normal's, binormal's, tangent's and where the last present showed the vertex
        // where the variant has them.
        CHECK(carries >= 1);
        CHECK_EQ(nexts, carries);
        for (const ir::Instruction& in : b.vertex.instructions()) {
            CHECK(in.op != Op::vertex_index);
            CHECK(in.op != Op::loop_begin);
        }
        LoweredShaders x, y;
        REQUIRE_EQ(lower_material(c.special, c.variant, &x, nullptr), SL_OK);
        REQUIRE_EQ(lower_material(rigid.special, rigid.variant, &y, nullptr), SL_OK);
        CHECK(bytes(x.vertex) != bytes(y.vertex));
        CHECK(bytes(x.fragment) == bytes(y.fragment));
        (c.variant.caster ? casters : c.variant.motion ? moving : still) += 1;
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  %zu with terms with motion, %zu without, %zu casters\n", moving, still, casters);
    CHECK(moving > 0);
    CHECK(still > 0);
    CHECK(casters > 0);
}

TEST_CASE("every float add, sub, mul and div is exact, and no dot or matrix product is written") {
    std::vector<Lowered> cases = lit_full_corpus();
    std::vector<Lowered> weighted = weighted_corpus();
    cases.insert(cases.end(), std::make_move_iterator(weighted.begin()), std::make_move_iterator(weighted.end()));
    std::vector<Lowered> termed = terms_corpus();
    cases.insert(cases.end(), std::make_move_iterator(termed.begin()), std::make_move_iterator(termed.end()));
    for (const Lowered& c : cases) {
        const int before = sonar::test::case_failures();
        LoweredPrograms programs;
        if (!lower(c, &programs)) {
            print_case(c, before);
            return;
        }
        // In floats nothing is held to the same bits.
        const bool floats = c.variant.floats && floats_fit(c.special);
        for (const ir::Program* p : {&programs.vertex, &programs.fragment}) {
            for (const ir::Instruction& in : p->instructions()) {
                CHECK(in.op != Op::dot && in.op != Op::vector_times_matrix && in.op != Op::vector_times_scalar);
                const bool arithmetic = in.op == Op::add || in.op == Op::sub || in.op == Op::mul || in.op == Op::div;
                if (arithmetic && in.type.scalar == ir::Scalar::f32 && !floats) {
                    CHECK(in.exact);
                }
            }
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
}

// A record that fits converts no float to an integer in its fragment program, but for the index into the fog's range
// table, which is not a step of GX's.
TEST_CASE("in floats, a record that fits converts no float to an integer, and one that does not is GX's steps") {
    uint32_t fit = 0, exact = 0;
    std::vector<Lowered> cases = floats_corpus();
    for (Lowered& c : lighting_corpus()) {
        c.variant.floats = true;
        cases.push_back(std::move(c));
    }
    for (const Lowered& c : cases) {
        const int before = sonar::test::case_failures();
        if (floats_fit(c.special)) {
            ++fit;
            LoweredPrograms programs;
            if (!lower(c, &programs)) {
                print_case(c, before);
                return;
            }
            const std::span<const ir::Instruction> code = programs.fragment.instructions();
            uint32_t converts = 0;
            for (const ir::Instruction& in : code) {
                converts += in.op == Op::convert && code[in.operands[0]].type.scalar == ir::Scalar::f32 &&
                            in.type.scalar != ir::Scalar::f32;
            }
            const uint32_t fog = c.special.constants[special_fog];
            CHECK_EQ(converts, (fog & 7) != 0 && (fog & 16) != 0 ? 1u : 0u);
        } else {
            ++exact;
            Lowered steps = c;
            steps.variant.floats = false;
            LoweredShaders a, b;
            REQUIRE_EQ(lower_material(c.special, c.variant, &a, nullptr), SL_OK);
            REQUIRE_EQ(lower_material(steps.special, steps.variant, &b, nullptr), SL_OK);
            CHECK(bytes(a.vertex) == bytes(b.vertex));
            CHECK(bytes(a.fragment) == bytes(b.fragment));
        }
        print_case(c, before);
        if (sonar::test::case_failures() != before) {
            return;
        }
    }
    std::printf("  %u records in floats, %u in GX's steps\n", fit, exact);
    CHECK(fit > 0);
    CHECK(exact > 0);
}

TEST_CASE("a null out is refused") {
    const Specialization s = modulated();
    const ShaderVariant v = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    CHECK_EQ(lower_material(s, v, nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(lower_programs(s, v, nullptr, nullptr), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("every failing allocation gives out of memory and leaks nothing") {
    // The largest variant of the richest record, and the smallest.
    const Specialization big = rich();
    const Specialization small{};
    const std::pair<const Specialization*, ShaderVariant> cases[] = {
        {&big, variant_of(big, full_layout, combiner_writes_depth, true, true, Draw::skinned)},
        {&big, variant_of(big, full_layout, combiner_plain, true, true, Draw::particles)},
        {&small, variant_of(small, 0, combiner_plain, false, false, Draw::mesh)},
    };
    for (const auto& [special, variant] : cases) {
        bool lowered = false;
        uint32_t tries = 0;
        for (uint32_t k = 0; !lowered && k < 100000; ++k) {
            const int before = sonar::test::case_failures();
            {
                const LeakCheck leaks;
                LoweredShaders out;
                const FailFrom fail(k);
                const sl_result result = lower_material(*special, variant, &out, nullptr);
                if (FailFrom::failed) {
                    CHECK_EQ(result, SL_ERROR_OUT_OF_MEMORY);
                    CHECK(out.vertex.words.empty());
                    CHECK(out.fragment.words.empty());
                } else {
                    CHECK_EQ(result, SL_OK);
                    lowered = true;
                }
            }
            ++tries;
            if (sonar::test::case_failures() != before) {
                std::printf("    failing allocation %u, %s\n", k, describe(variant).c_str());
                return;
            }
        }
        CHECK(lowered);
        std::printf("  %u allocations for %s\n", tries - 1, describe(variant).c_str());
    }
}

} // namespace

TEST_CASE("a record and variant's text reads back as them") {
    std::vector<Lowered> cases = lit_full_corpus();
    std::vector<Lowered> covers = cover_corpus();
    cases.insert(cases.end(), std::make_move_iterator(covers.begin()), std::make_move_iterator(covers.end()));
    // The lighting fields beside a cover, and made normals alone.
    for (size_t k = 0; k < covers.size(); k += 3) {
        Lowered c = covers[k];
        c.variant.lighting = lighting_pixels;
        c.variant.made_normals = (k & 4) != 0;
        cases.push_back(c);
        c.variant.lighting = lighting_vertices;
        c.variant.made_normals = true;
        c.variant.cover = cover_none;
        cases.push_back(c);
    }
    std::vector<Lowered> casters = caster_corpus();
    cases.insert(cases.end(), std::make_move_iterator(casters.begin()), std::make_move_iterator(casters.end()));
    std::vector<Lowered> receivers = receiver_corpus();
    cases.insert(cases.end(), std::make_move_iterator(receivers.begin()), std::make_move_iterator(receivers.end()));
    std::vector<Lowered> weighted = weighted_corpus();
    cases.insert(cases.end(), std::make_move_iterator(weighted.begin()), std::make_move_iterator(weighted.end()));
    std::vector<Lowered> termed = terms_corpus();
    cases.insert(cases.end(), std::make_move_iterator(termed.begin()), std::make_move_iterator(termed.end()));
    std::vector<Lowered> smooth = smooth_corpus();
    cases.insert(cases.end(), std::make_move_iterator(smooth.begin()), std::make_move_iterator(smooth.end()));
    std::vector<Lowered> edged = edges_corpus();
    cases.insert(cases.end(), std::make_move_iterator(edged.begin()), std::make_move_iterator(edged.end()));
    std::vector<Lowered> covered = coverage_corpus();
    cases.insert(cases.end(), std::make_move_iterator(covered.begin()), std::make_move_iterator(covered.end()));
    std::vector<Lowered> mirrored = mirror_corpus();
    cases.insert(cases.end(), std::make_move_iterator(mirrored.begin()), std::make_move_iterator(mirrored.end()));
    std::vector<Lowered> reflecting = reflects_corpus();
    cases.insert(cases.end(), std::make_move_iterator(reflecting.begin()), std::make_move_iterator(reflecting.end()));
    std::vector<Lowered> blended = blended_color_corpus();
    cases.insert(cases.end(), std::make_move_iterator(blended.begin()), std::make_move_iterator(blended.end()));
    std::vector<Lowered> blended_uvs = blended_uv_corpus();
    cases.insert(cases.end(), std::make_move_iterator(blended_uvs.begin()), std::make_move_iterator(blended_uvs.end()));
    for (const Lowered& c : cases) {
        char text[native_text_size];
        format_native(c.special, c.variant, text);
        Specialization special;
        ShaderVariant variant{};
        CHECK(parse_native(text, &special, &variant));
        CHECK(special == c.special);
        CHECK(same_variant(variant, c.variant));
    }
    // Leading and trailing spaces are taken; anything else that is not the text is refused.
    const Lowered c = corpus().front();
    char text[native_text_size];
    format_native(c.special, c.variant, text);
    Specialization special;
    ShaderVariant variant{};
    CHECK(parse_native((std::string("  ") + text + " \r\n").c_str(), &special, &variant));
    CHECK(!parse_native("", &special, &variant));
    CHECK(!parse_native(std::string(text).substr(0, 8 * record_words - 1).c_str(), &special, &variant));
    // A caster's field is 2 for a blocker, and no more.
    {
        ShaderVariant blocker = c.variant;
        blocker.caster = true;
        blocker.blocker = true;
        char blocker_text[native_text_size];
        format_native(c.special, blocker, blocker_text);
        REQUIRE(parse_native(blocker_text, &special, &variant));
        CHECK(variant.caster);
        CHECK(variant.blocker);
    }
    // A twelfth field is the cover, which is never cover_none there; a thirteenth is refused.
    CHECK(!parse_native((std::string(text) + " 1 1").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 7").c_str(), &special, &variant));
    REQUIRE(parse_native((std::string(text) + " 3").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    REQUIRE(parse_native((std::string(text) + " 6").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_cutout);
    REQUIRE(parse_native(text, &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    // Blended 2 is the blended colors' variant, refused with particles, joints or points.
    const Specialization flat = modulated();
    ShaderVariant colored = variant_of(flat, 0x0101, combiner_plain, false, false, Draw::blended);
    colored.blended_color = true;
    char colored_text[native_text_size];
    format_native(flat, colored, colored_text);
    REQUIRE(parse_native(colored_text, &special, &variant));
    CHECK(variant.blended);
    CHECK(variant.blended_color);
    // Blended 3 the blended coordinates' variant too.
    colored.blended_uv = true;
    format_native(flat, colored, colored_text);
    REQUIRE(parse_native(colored_text, &special, &variant));
    CHECK(variant.blended_color);
    CHECK(variant.blended_uv);
    colored.points = true;
    format_native(flat, colored, colored_text);
    CHECK(!parse_native(colored_text, &special, &variant));
    // Three fields are the cover, cover_none among them, the lighting and made normals, one of the two not 0; a
    // fourteenth is refused.
    REQUIRE(parse_native((std::string(text) + " 0 1 0").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    CHECK_EQ(variant.lighting, lighting_pixels);
    CHECK(!variant.made_normals);
    REQUIRE(parse_native((std::string(text) + " 3 0 1").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    CHECK_EQ(variant.lighting, lighting_vertices);
    CHECK(variant.made_normals);
    CHECK(!parse_native((std::string(text) + " 0 0 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 3 0 0").c_str(), &special, &variant));
    REQUIRE(parse_native((std::string(text) + " 0 2 1").c_str(), &special, &variant));
    CHECK_EQ(variant.lighting, lighting_added);
    CHECK(variant.made_normals);
    REQUIRE(parse_native((std::string(text) + " 0 3 0").c_str(), &special, &variant));
    CHECK_EQ(variant.lighting, lighting_vertices_added);
    CHECK(!parse_native((std::string(text) + " 0 4 0").c_str(), &special, &variant));
    CHECK(!variant.relief);
    // Made normals of 2 take their relief; 3 is refused.
    REQUIRE(parse_native((std::string(text) + " 0 2 2").c_str(), &special, &variant));
    CHECK(variant.made_normals);
    CHECK(variant.relief);
    CHECK(!parse_native((std::string(text) + " 0 1 3").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 7 1 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 1 0 1").c_str(), &special, &variant));
    // Five fields add the caster and the shadows, one of the two not 0; a seventeenth is refused.
    REQUIRE(parse_native((std::string(text) + " 0 0 0 1 0").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    CHECK_EQ(variant.lighting, lighting_vertices);
    CHECK(variant.caster);
    CHECK_EQ(variant.shadows, 0u);
    REQUIRE(parse_native((std::string(text) + " 3 1 1 0 3").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    CHECK_EQ(variant.lighting, lighting_pixels);
    CHECK(variant.made_normals);
    CHECK(!variant.caster);
    CHECK_EQ(variant.shadows, 3u);
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 1 0 0 0").c_str(), &special, &variant));
    // A caster of 2 is a blocker, and one of 3 is refused.
    REQUIRE(parse_native((std::string(text) + " 0 0 0 2 0").c_str(), &special, &variant));
    CHECK(variant.caster);
    CHECK(variant.blocker);
    CHECK(!parse_native((std::string(text) + " 0 0 0 3 0").c_str(), &special, &variant));
    REQUIRE(parse_native((std::string(text) + " 0 0 0 0 4").c_str(), &special, &variant));
    CHECK_EQ(variant.shadows, sonar::render::shadow_rays);
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 5").c_str(), &special, &variant));
    // Six fields add the smoothed text, which is then 1, after the five.
    REQUIRE(parse_native((std::string(text) + " 0 0 0 0 0 1").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    CHECK_EQ(variant.lighting, lighting_vertices);
    CHECK(!variant.made_normals);
    CHECK(!variant.caster);
    CHECK_EQ(variant.shadows, 0u);
    CHECK(variant.smooth_text);
    REQUIRE(parse_native((std::string(text) + " 3 1 1 0 2 1").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    CHECK_EQ(variant.shadows, 2u);
    CHECK(variant.smooth_text);
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 1 0 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 1 0 2").c_str(), &special, &variant));
    // Seven fields add the edges, which are then 1, after the six, the smoothed text 0 or 1.
    REQUIRE(parse_native((std::string(text) + " 0 0 0 0 0 0 1").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    CHECK(!variant.caster);
    CHECK(!variant.smooth_text);
    CHECK(variant.edges);
    REQUIRE(parse_native((std::string(text) + " 3 1 1 0 2 1 1").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    CHECK_EQ(variant.shadows, 2u);
    CHECK(variant.smooth_text);
    CHECK(variant.edges);
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 1 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 2 1").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 2").c_str(), &special, &variant));
    // Eight fields add the coverage, which is then 2, 4, 8 or 16, after the seven, the edges 0 or 1; a twentieth is
    // refused.
    REQUIRE(parse_native((std::string(text) + " 0 0 0 0 0 0 0 4").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_none);
    CHECK(!variant.smooth_text);
    CHECK(!variant.edges);
    CHECK_EQ(variant.coverage, 4u);
    REQUIRE(parse_native((std::string(text) + " 3 1 1 0 2 1 1 10").c_str(), &special, &variant));
    CHECK_EQ(variant.cover, cover_color);
    CHECK_EQ(variant.shadows, 2u);
    CHECK(variant.smooth_text);
    CHECK(variant.edges);
    CHECK_EQ(variant.coverage, 16u);
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 1 0").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 1 1").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 1 3").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 1 20").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 2 4").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 2 0 4").c_str(), &special, &variant));
    CHECK(!parse_native((std::string(text) + " 0 0 0 0 0 0 1 4 1").c_str(), &special, &variant));
    // The seventh field is the skinning: 0 rigid, 1 by a joint, 2 by weights, 3 by terms, which never come with made
    // normals; 4 is refused.
    const auto skinning = [&](const char* to) {
        std::string row = text;
        size_t at = 8 * record_words;
        for (int f = 0; f < 6; ++f) {
            at = row.find(' ', at + 1);
        }
        const size_t end = row.find(' ', at + 1);
        return row.replace(at + 1, end - at - 1, to);
    };
    for (const char* to : {"0", "1", "2", "3"}) {
        REQUIRE(parse_native(skinning(to).c_str(), &special, &variant));
        CHECK_EQ(variant.skinned, to[0] != '0');
        CHECK_EQ(variant.weighted, to[0] == '2');
        CHECK_EQ(variant.terms, to[0] == '3');
    }
    CHECK(!parse_native(skinning("4").c_str(), &special, &variant));
    CHECK(parse_native((skinning("2") + " 0 0 1").c_str(), &special, &variant));
    CHECK(!parse_native((skinning("3") + " 0 0 1").c_str(), &special, &variant));
    CHECK(parse_native((skinning("3") + " 0 1 0").c_str(), &special, &variant));
    REQUIRE(parse_native(text, &special, &variant));
    CHECK_EQ(variant.lighting, lighting_vertices);
    CHECK(!variant.made_normals);
    CHECK(!variant.caster);
    CHECK_EQ(variant.shadows, 0u);
    CHECK(!variant.smooth_text);
    CHECK(!variant.edges);
    CHECK_EQ(variant.coverage, 0u);
    std::string upper = text;
    for (char& ch : upper) {
        ch = ch >= 'a' && ch <= 'f' ? static_cast<char>(ch - 'a' + 'A') : ch;
    }
    CHECK(upper == text || !parse_native(upper.c_str(), &special, &variant));
    std::string flag = text;
    flag.back() = '2'; // floats, a bool
    CHECK(!parse_native(flag.c_str(), &special, &variant));
}

TEST_CASE("a cover's mark is the fragment's last output, after its color, motion and depth color") {
    for (const Lowered& c : cover_corpus()) {
        for (const uint8_t cover : {uint8_t{cover_none}, c.variant.cover}) {
            Lowered v = c;
            v.variant.cover = cover;
            LoweredPrograms programs;
            if (!lower(v, &programs)) {
                break;
            }
            std::vector<uint32_t> targets;
            for (const ir::Instruction& in : programs.fragment.instructions()) {
                if (in.op == Op::color_out) {
                    targets.push_back(in.literals[0]);
                }
            }
            const uint32_t expected = 1u + v.variant.motion + v.variant.depth_color + (cover != cover_none);
            CHECK_EQ(targets.size(), expected);
            for (uint32_t t = 0; t < targets.size() && t < expected; ++t) {
                CHECK_EQ(targets[t], t);
            }
        }
    }
}

TEST_CASE("a read nothing moves samples implicitly, and a moved one or a gradients draw's with its gradients") {
    // The implicit samples and those with gradients in s's fragment program, drawn with or without the gradients.
    const auto samples = [](const Specialization& s, bool gradients) {
        Lowered c{"samples", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
        c.variant.gradients = gradients;
        LoweredPrograms programs;
        std::array<int, 2> out{-1, -1};
        if (lower(c, &programs)) {
            out = {0, 0};
            for (const ir::Instruction& in : programs.fragment.instructions()) {
                out[0] += in.op == Op::sample_bias;
                out[1] += in.op == Op::sample_grad;
            }
        }
        return out;
    };
    // modulated()'s stage with its indirect use; with `lookups`, lookup 0 of map 1 at coordinate set 1.
    const auto staged = [](uint32_t use, uint32_t channel = 4, bool lookups = false) {
        Specialization s = modulated();
        set_stages(&s, {{unit(15, 8, 10, 15), unit(7, 4, 5, 7), misc(0, 0, channel), use}});
        if (lookups) {
            s.constants[special_indirect_count] = 1;
            s.constants[special_indirects] = indirect(1, 1);
        }
        return s;
    };
    using Counts = std::array<int, 2>;
    // Nothing moves the stage: no indirect use; a matrix numbered 0, or of kind 3, with a lookup; a lookup past the
    // count. The lookup is read only for the bump alpha, which channel 7 takes, implicitly as the stage is.
    CHECK((samples(modulated(), false) == Counts{1, 0}));
    CHECK((samples(staged(indirect_use(0, 0, 0, 0, 0 | 1 << 2), 4, true), false) == Counts{1, 0}));
    CHECK((samples(staged(indirect_use(0, 0, 0, 0, 1 | 3 << 2), 4, true), false) == Counts{1, 0}));
    CHECK((samples(staged(indirect_use(1, 0, 0, 0, 1), 4, true), false) == Counts{1, 0}));
    CHECK((samples(staged(indirect_use(0, 0, 0, 1), 7, true), false) == Counts{2, 0}));
    // Each move: an offset by matrix 1, S1 and T1, whose lookup stays implicit; a wrap of s, of t; the previous
    // stage's coordinates added.
    for (const uint32_t matrix : {1u, 1u | 1u << 2, 1u | 2u << 2})
        CHECK((samples(staged(indirect_use(0, 0, 0, 0, matrix), 4, true), false) == Counts{1, 1}));
    CHECK((samples(staged(indirect_use(1, 0, 0, 0, 0, 5)), false) == Counts{0, 1}));
    CHECK((samples(staged(indirect_use(1, 0, 0, 0, 0, 0, 6)), false) == Counts{0, 1}));
    CHECK((samples(staged(indirect_use(1, 0, 0, 0, 0, 0, 0, 1)), false) == Counts{0, 1}));
    // A draw whose bias passes the guard reads everything with its gradients.
    CHECK((samples(modulated(), true) == Counts{0, 1}));
    CHECK((samples(staged(indirect_use(0, 0, 0, 1), 7, true), true) == Counts{0, 2}));
    CHECK((samples(staged(indirect_use(0, 0, 0, 0, 1), 4, true), true) == Counts{0, 2}));
}

TEST_CASE("the scenes' records write back as their lines, with the text unsmoothed") {
    const std::string text = read_host_file(SONAR_TEST_SCENE_RECORDS);
    REQUIRE(!text.empty());
    uint32_t rows = 0;
    for (size_t begin = 0; begin < text.size();) {
        size_t end = text.find('\n', begin);
        if (end == std::string::npos) {
            end = text.size();
        }
        const std::string row = text.substr(begin, end - begin);
        begin = end + 1;
        if (row.empty() || row[0] == '#') {
            continue;
        }
        Specialization special;
        ShaderVariant variant{};
        REQUIRE(parse_native(row.c_str(), &special, &variant));
        CHECK(!variant.smooth_text);
        char back[native_text_size];
        format_native(special, variant, back);
        CHECK(row == back);
        ++rows;
    }
    CHECK(rows > 0);
}

TEST_CASE("smoothed text reads each map sixteen times at level 0, and its indirect lookups as before") {
    // The implicit samples, those with gradients and those at a level in s's fragment program.
    const auto samples = [](const Specialization& s, bool gradients, bool floats, bool smooth) {
        Lowered c{"samples", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
        c.variant.gradients = gradients;
        c.variant.floats = floats;
        c.variant.smooth_text = smooth;
        LoweredPrograms programs;
        std::array<int, 3> out{-1, -1, -1};
        if (lower(c, &programs)) {
            out = {0, 0, 0};
            for (const ir::Instruction& in : programs.fragment.instructions()) {
                out[0] += in.op == Op::sample_bias || in.op == Op::sample;
                out[1] += in.op == Op::sample_grad;
                out[2] += in.op == Op::sample_level;
            }
        }
        return out;
    };
    // modulated()'s stage, its bump alpha from lookup 0 of map 1 at coordinate set 1 and then moved by matrix 1.
    const auto staged = [](uint32_t use) {
        Specialization s = modulated();
        set_stages(&s, {{unit(15, 8, 10, 15), unit(7, 4, 5, 7), misc(0, 0, 7), use}});
        s.constants[special_indirect_count] = 1;
        s.constants[special_indirects] = indirect(1, 1);
        return s;
    };
    using Counts = std::array<int, 3>;
    for (const bool floats : {false, true}) {
        CHECK((samples(modulated(), false, floats, false) == Counts{1, 0, 0}));
        CHECK((samples(modulated(), false, floats, true) == Counts{0, 0, 16}));
        CHECK((samples(modulated(), true, floats, true) == Counts{0, 0, 16}));
        const Specialization bumped = staged(indirect_use(0, 0, 0, 1));
        CHECK((samples(bumped, false, floats, true) == Counts{1, 0, 16}));
        CHECK((samples(bumped, true, floats, true) == Counts{0, 1, 16}));
        const Specialization moved = staged(indirect_use(0, 0, 0, 1, 1));
        CHECK((samples(moved, false, floats, false)[2] == 0));
        CHECK((samples(moved, false, floats, true) == Counts{1, 0, 16}));
    }
}

TEST_CASE("soft_particle variants lower cleanly and sample reflect_texture_slot") {
    for (uint8_t mode : {uint8_t{1}, uint8_t{2}}) {
        for (uint8_t lighting : {uint8_t{0}, static_cast<uint8_t>(lighting_added)}) {
            Specialization s = modulated();
            if (lighting != 0) {
                s.channel_count = 1;
                s.channels[0] = channel(1, 1, 1, 2, 2, 1);
            }
            Lowered c{"soft_particle", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
            c.variant.lighting = lighting;
            c.variant.soft_particle = mode;
            LoweredPrograms programs;
            REQUIRE(lower(c, &programs));
            const ir::Program& f = programs.fragment;
            CHECK(f.textures() >= sonar::render::reflect_texture_slot + 1);
            size_t depth_reads = 0;
            for (const ir::Instruction& in : f.instructions()) {
                depth_reads += in.op == Op::sample_level && in.literals[0] == sonar::render::reflect_texture_slot;
            }
            CHECK_EQ(depth_reads, size_t{1});
        }
    }
}

TEST_CASE("improved_effects variants lower cleanly across emissive, volumetric, subtractive, and streak archetypes") {
    for (uint8_t fx : {uint8_t{1}, uint8_t{2}, uint8_t{3}}) {
        for (bool subtractive : {false, true}) {
            for (bool use_lights : {false, true}) {
                if (use_lights && subtractive)
                    continue;
                for (uint8_t soft : {uint8_t{0}, uint8_t{1}, uint8_t{2}}) {
                    for (bool use_floats : {false, true}) {
                        for (bool hdr : {false, true}) {
                            if (hdr && subtractive)
                                continue;
                            Specialization s = modulated();
                            if (fx == 1) {
                                // Also exercise alpha test to verify pre-discard derivatives never violate SPIR-V
                                // rules.
                                s.constants[special_alpha_test] = (1u << 24) | 4u | (4u << 3) | (0u << 6) | (16u << 8);
                            }
                            Lowered c{"improved_fx", s,
                                      variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
                            c.variant.floats = use_floats;
                            c.variant.effect_fx = fx;
                            c.variant.effect_lights = use_lights;
                            c.variant.effect_subtractive = subtractive;
                            c.variant.effect_hdr = hdr;
                            c.variant.soft_particle = soft;
                            LoweredPrograms programs;
                            REQUIRE(lower(c, &programs));
                            const ir::Program& f = programs.fragment;
                            CHECK_EQ(f.storage_buffers(), (use_lights && hdr) ? 2u : 1u);
                            if (soft != 0 && hdr)
                                CHECK(f.textures() >= sonar::render::reflect_texture_slot + 1);
                            if (hdr)
                                CHECK(f.textures() >= sonar::render::march_result_slot + 1);
                            // Verify SPIR-V compiles and passes spirv-val via lower_material.
                            LoweredShaders shaders;
                            ir::Error err{};
                            REQUIRE_EQ(lower_material(c.special, c.variant, &shaders, &err), SL_OK);
                            CHECK(!shaders.vertex.words.empty());
                            CHECK(!shaders.fragment.words.empty());
                        }
                    }
                }
            }
        }
    }
    // Invalid combinations are rejected.
    Specialization s = modulated();
    ShaderVariant bad = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    bad.effect_fx = 4;
    LoweredPrograms out;
    ir::Error err{};
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 0;
    bad.effect_lights = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_lights = false;
    bad.effect_subtractive = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 2;
    bad.effect_lights = true;
    bad.effect_subtractive = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 1;
    bad.effect_lights = false;
    bad.effect_subtractive = false;
    bad.caster = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    bad.effect_hdr = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 1;
    bad.effect_subtractive = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_subtractive = false;
    bad.motion = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.motion = false;
    bad.cover = sonar::render::cover_color;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
}

TEST_CASE("effect_shadows and sky enhancement variants lower and pass spirv-val") {
    for (uint8_t fx : {uint8_t{1}, uint8_t{2}, uint8_t{3}}) {
        for (uint8_t esh : {uint8_t{0}, uint8_t{1}, uint8_t{2}}) {
            for (bool use_lights : {false, true}) {
                Specialization s = modulated();
                Lowered c{"effect_shadows", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
                c.variant.floats = true;
                c.variant.effect_fx = fx;
                c.variant.effect_lights = use_lights;
                c.variant.effect_shadows = esh;
                c.variant.effect_hdr = true;
                c.variant.soft_particle = 1;
                LoweredPrograms programs;
                REQUIRE(lower(c, &programs));
                const ir::Program& f = programs.fragment;
                if (esh == 2) {
                    // Decoupled 3D froxel RT visibility volume: effect fragment shader samples shadow_texture_slot as
                    // a plain 2D texture rather than tracing per-fragment rays.
                    CHECK_EQ(f.ray_scenes(), 0u);
                    CHECK_EQ(f.shadow_textures(), 0u);
                    CHECK_EQ(f.storage_buffers(), use_lights ? 2u : 1u);
                    size_t vol_reads = 0;
                    for (const ir::Instruction& in : f.instructions()) {
                        vol_reads += in.op == Op::sample_level && in.literals[0] == 8u;
                    }
                    CHECK_EQ(vol_reads, size_t{6});
                } else if (esh == 1) {
                    CHECK_EQ(f.ray_scenes(), 0u);
                    CHECK_EQ(f.shadow_textures(), 1u << 8 | 1u << 9);
                    CHECK_EQ(f.storage_buffers(), use_lights ? 2u : 1u);
                } else {
                    CHECK_EQ(f.ray_scenes(), 0u);
                    CHECK_EQ(f.shadow_textures(), 0u);
                    CHECK_EQ(f.storage_buffers(), use_lights ? 2u : 1u);
                }
                CHECK(f.textures() >= sonar::render::march_result_slot + 1);
                LoweredShaders shaders;
                ir::Error err{};
                REQUIRE_EQ(lower_material(c.special, c.variant, &shaders, &err), SL_OK);
                CHECK(!shaders.vertex.words.empty());
                CHECK(!shaders.fragment.words.empty());
            }
        }
    }
    for (bool sky_hd : {false, true}) {
        for (bool alpha_tested : {false, true}) {
            Specialization s = modulated();
            if (alpha_tested) {
                // Exercise alpha-tested skybox draws to verify enhance_sky() never emits derivatives after discard_if.
                s.constants[special_alpha_test] = (1u << 24) | 4u | (4u << 3) | (0u << 6) | (16u << 8);
            }
            Lowered c{"sky_enhance", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
            c.variant.floats = true;
            c.variant.sky = true;
            c.variant.sky_hd = sky_hd;
            LoweredPrograms programs;
            REQUIRE(lower(c, &programs));
            LoweredShaders shaders;
            ir::Error err{};
            REQUIRE_EQ(lower_material(c.special, c.variant, &shaders, &err), SL_OK);
            CHECK(!shaders.vertex.words.empty());
            CHECK(!shaders.fragment.words.empty());
        }
    }
    for (uint8_t premul : {uint8_t{1}, uint8_t{2}}) {
        for (uint8_t esh : {uint8_t{0}, uint8_t{2}}) {
            Specialization s = modulated();
            Lowered c{"effect_premul", s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)};
            c.variant.floats = true;
            c.variant.effect_fx = 1;
            c.variant.effect_premul = premul;
            c.variant.effect_shadows = esh;
            c.variant.effect_hdr = true;
            c.variant.soft_particle = 1;
            LoweredPrograms programs;
            REQUIRE(lower(c, &programs));
            LoweredShaders shaders;
            ir::Error err{};
            REQUIRE_EQ(lower_material(c.special, c.variant, &shaders, &err), SL_OK);
            CHECK(!shaders.vertex.words.empty());
            CHECK(!shaders.fragment.words.empty());
        }
    }
    // Invalid effect_shadows, effect_premul, and sky combinations are rejected.
    Specialization s = modulated();
    ShaderVariant bad = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    LoweredPrograms out;
    ir::Error err{};
    bad.effect_premul = 3;
    bad.effect_fx = 1;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_premul = 1;
    bad.effect_fx = 0;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 1;
    bad.effect_subtractive = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    bad.effect_shadows = 3;
    bad.effect_fx = 1;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_shadows = 1;
    bad.effect_fx = 0;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.effect_fx = 2;
    bad.effect_subtractive = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad = variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh);
    bad.sky_hd = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.sky = true;
    bad.sky_hd = false;
    bad.made_normals = true;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
    bad.made_normals = false;
    bad.shadows = 1;
    CHECK_EQ(lower_programs(s, bad, &out, &err), SL_ERROR_INVALID_ARGUMENT);
}
