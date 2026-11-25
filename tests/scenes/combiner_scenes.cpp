// SPDX-License-Identifier: GPL-3.0-or-later
// The combiner scenes: classic materials whose fragment color comes from their combiner's stages, which the GPU
// sink runs with the GameCube's integer arithmetic. Each case is a flat 16-pixel square in a grid of 20-pixel cells,
// eight to a row from the top left, so every pixel of a square is the same integer result; the comment on each cell
// gives the red, green, blue and alpha it must come to, worked out from the inputs.
#include "scene.hpp"

#include <cstdint>
#include <vector>

using namespace sonar::scenes;

namespace {

const sl_vec4 white{1, 1, 1, 1};

// Pixels from the target's top left to clip space.
float clip_x(float px) { return px / (static_cast<float>(width) * 0.5f) - 1.0f; }
float clip_y(float py) { return 1.0f - py / (static_cast<float>(height) * 0.5f); }

sl_vec4 bytes(int r, int g, int b, int a) {
    return {static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f, static_cast<float>(b) / 255.0f,
            static_cast<float>(a) / 255.0f};
}

// A vertex with both colors and two sets of texture coordinates.
struct CombinerVertex {
    float x, y, z;
    sl_vec4 color0, color1;
    float u0, v0, u1, v1;
};

const sl_vertex_attribute combiner_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},   {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
    {SL_VERTEX_COLOR1, SL_VERTEX_FLOAT4, 28},    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 44},
    {SL_VERTEX_TEXCOORD1, SL_VERTEX_FLOAT2, 52},
};

// The swap tables every scene uses: the identity, blue and red exchanged, alpha everywhere but in alpha, which takes
// red, and green, blue and red rotated.
constexpr uint8_t swaps[4][4] = {{0, 1, 2, 3}, {2, 1, 0, 3}, {3, 3, 3, 0}, {1, 2, 0, 3}};

sl_combiner_unit unit(uint8_t a, uint8_t b, uint8_t c, uint8_t d, uint8_t op = SL_TEV_ADD, uint8_t bias = SL_TB_ZERO,
                      uint8_t scale = SL_CS_SCALE_1, uint8_t clamp = 1, uint8_t dest = SL_TEVPREV) {
    return {a, b, c, d, op, bias, scale, clamp, dest};
}

// An alpha unit that reads its konst selection, 255 unless the stage chooses another.
const sl_combiner_unit alpha_from_konst = unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_KONST);

// A stage of no texture and no rasterized color, whose KONST inputs read K0's color and 255.
sl_combiner_stage stage(sl_combiner_unit color, sl_combiner_unit alpha = alpha_from_konst) {
    sl_combiner_stage s{};
    s.color = color;
    s.alpha = alpha;
    s.texture = SL_COMBINER_NO_TEXTURE;
    s.channel = SL_COLOR_ZERO;
    s.konst_color = SL_KCSEL_K0;
    s.konst_alpha = SL_KCSEL_1;
    return s;
}

void set(int16_t (&out)[4], int r, int g, int b, int a = 255) {
    out[0] = static_cast<int16_t>(r);
    out[1] = static_cast<int16_t>(g);
    out[2] = static_cast<int16_t>(b);
    out[3] = static_cast<int16_t>(a);
}

struct Cell {
    sl_combiner_desc combiner{};
    sl_combiner_params params{};
    sl_vec4 color0 = white, color1 = white;
    float uv0[2] = {0.25f, 0.5f}, uv1[2] = {0.75f, 0.5f};
    float alpha_cutoff = 0.0f;
    sl_blend blend = SL_BLEND_OPAQUE; // over the clear color
    sl_blend_equation equation{};
    uint32_t flags = 0; // SL_MATERIAL_*
    bool empty = false; // leaves the cell to the clear color

    Cell& add(const sl_combiner_stage& s) {
        combiner.stages[combiner.stage_count++] = s;
        return *this;
    }
    Cell& reg(int index, int r, int g, int b, int a = 255) {
        set(params.registers[index], r, g, b, a);
        return *this;
    }
    Cell& konst(int index, int r, int g, int b, int a = 255) {
        set(params.konst[index], r, g, b, a);
        return *this;
    }
};

Cell cell(const sl_combiner_stage& s) {
    Cell c;
    for (int t = 0; t < 4; ++t)
        for (int ch = 0; ch < 4; ++ch)
            c.combiner.swap[t][ch] = swaps[t][ch];
    c.add(s);
    return c;
}

// Cell i's 16-pixel square, its top left 2 pixels into the cell.
sl_mesh cell_mesh(int index, const Cell& c) {
    const float x = static_cast<float>(index % 8 * 20 + 2), y = static_cast<float>(index / 8 * 20 + 2);
    const float x0 = clip_x(x), x1 = clip_x(x + 16), y0 = clip_y(y + 16), y1 = clip_y(y);
    const auto vertex = [&](float vx, float vy) {
        return CombinerVertex{vx, vy, 0.5f, c.color0, c.color1, c.uv0[0], c.uv0[1], c.uv1[0], c.uv1[1]};
    };
    const CombinerVertex vertices[] = {vertex(x0, y0), vertex(x1, y0), vertex(x1, y1), vertex(x0, y1)};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(CombinerVertex);
    desc.attributes = combiner_attributes;
    desc.attribute_count = 5;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices;
    desc.indices = indices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_material combiner_material(const Cell& c) {
    sl_material_desc desc{};
    desc.alpha_cutoff = c.alpha_cutoff;
    desc.blend = c.blend;
    desc.blend_equation = c.equation;
    desc.flags = c.flags;
    desc.combiner = &c.combiner;
    const sl_material m = sl_material_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

sl_texture_binding bind(sl_texture texture) {
    sl_texture_binding b{};
    b.texture = texture;
    b.sampler.wrap_u = b.sampler.wrap_v = SL_WRAP_CLAMP;
    b.sampler.min_filter = b.sampler.mag_filter = b.sampler.mip_filter = SL_FILTER_NEAREST;
    return b;
}

void draw_combined(sl_frame* frame, sl_view view, sl_mesh mesh, sl_material material, const sl_combiner_params* params,
                   const std::vector<sl_texture_binding>& textures) {
    sl_draw_desc desc{};
    desc.mesh = mesh;
    desc.material = material;
    desc.color = white;
    desc.textures = textures.empty() ? nullptr : textures.data();
    desc.texture_count = static_cast<uint32_t>(textures.size());
    desc.combiner_params = params;
    REQUIRE_EQ(sl_frame_draw(frame, view, &desc), SL_OK);
}

// Draws every cell over a clear color of 51, 77, 102, 255 in one frame, each binding the textures given.
void draw_cells(const std::vector<Cell>& cells, const std::vector<sl_texture_binding>& textures = {}) {
    std::vector<sl_mesh> meshes(cells.size(), sl_mesh{0});
    std::vector<sl_material> materials(cells.size(), sl_material{0});
    for (size_t i = 0; i < cells.size(); ++i)
        if (!cells[i].empty) {
            meshes[i] = cell_mesh(static_cast<int>(i), cells[i]);
            materials[i] = combiner_material(cells[i]);
        }
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < cells.size(); ++i)
            if (!cells[i].empty)
                draw_combined(f, v, meshes[i], materials[i], &cells[i].params, textures);
    });
}

} // namespace

// One stage of each kind of arithmetic on registers REG0 to REG2 as a, b, c and d. Rows 1 and 2 are the regular op:
// the lerp's rounding, subtraction, the bias, the scales, halving and the 11-bit registers, then the same without the
// clamp, where the result wraps to its low 8 bits. Rows 3 and 4 are the comparisons.
SCENE(combiner_arithmetic, 0) {
    const uint8_t C0 = SL_CC_C0, C1 = SL_CC_C1, C2 = SL_CC_C2, A0 = SL_CA_A0, A1 = SL_CA_A1, A2 = SL_CA_A2;
    const uint8_t zero = SL_CC_ZERO, one = SL_CC_ONE, half = SL_CC_HALF, azero = SL_CA_ZERO;
    std::vector<Cell> cells;
    // 99, 150, 128, 255: lerp(C0, C1, 128 / 255), as (a * 256 + (b - a) * 129 + 128) / 256.
    cells.push_back(cell(stage(unit(C0, C1, half, zero))).reg(1, 200, 100, 0).reg(2, 0, 200, 255));
    // 140, 0, 30, 255: C0 - C1, clamped at 0.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_SUB))).reg(1, 200, 100, 50).reg(2, 60, 150, 20));
    // 164, 44, 60, 255: (C0 - 128 + C1) * 2.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_ADD, SL_TB_SUBHALF, SL_CS_SCALE_2)))
                        .reg(1, 200, 150, 128)
                        .reg(2, 10, 0, 30));
    // 120, 160, 200, 255: lerp(C0, C1, 64 / 255) * 4, a quarter of the way from 20, 40, 60 to 60, 40, 20.
    cells.push_back(cell(stage(unit(C0, C1, C2, zero, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_4)))
                        .reg(1, 20, 40, 60)
                        .reg(2, 60, 40, 20)
                        .reg(3, 64, 64, 64));
    // 255, 75, 0, 255: (C0 + C1) / 2, rounded down.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_DIVIDE_2)))
                        .reg(1, 255, 100, 1)
                        .reg(2, 255, 51, 0));
    // 191, 191, 191, 65: a subtraction's lerp rounds with 127 and an addition's with 128, so 128 * 129 = 16512 is 64
    // taken from 255 but 65 added to 0. The alpha's c is the konst fraction 1/2, 128.
    {
        sl_combiner_stage s = stage(unit(zero, C1, half, one, SL_TEV_SUB), unit(azero, A1, SL_CA_KONST, azero));
        s.konst_alpha = SL_KCSEL_1_2;
        cells.push_back(cell(s).reg(2, 128, 128, 128, 128));
    }
    // 255, 0, 255, 255: d keeps all 11 bits but b only its low 8, so 300 - 44 clamps to 255, -1 - 0 to 0 and
    // 256 - 0 to 255.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_SUB))).reg(1, 300, -1, 256).reg(2, 300, 0, 0));
    // 0, 0, 100, 255: a register's starting value is its low 11 bits, signed: 2047 is -1, 1224 is -824 and 2148
    // is 100.
    cells.push_back(cell(stage(unit(zero, zero, zero, C0))).reg(1, 2047, 1224, 2148));

    // 44, 254, 15, 255: C0 + C1 unclamped is 300, 510 and 15.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 0)))
                        .reg(1, 200, 255, 10)
                        .reg(2, 100, 255, 5));
    // 246, 56, 50, 255: C0 - C1 unclamped is -10, -200 and 50.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_SUB, SL_TB_ZERO, SL_CS_SCALE_1, 0)))
                        .reg(1, 10, 0, 100)
                        .reg(2, 20, 200, 50));
    // 255, 4, 184, 255: (C0 + 128 + C1) * 4 is 2552, held at 1023, then 516 and 952.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_ADD, SL_TB_ADDHALF, SL_CS_SCALE_4, 0)))
                        .reg(1, 255, 1, 100)
                        .reg(2, 255, 0, 10));
    // 0, 32, 252, 255: (C0 - 128 - C1) * 4 is -1532, held at -1024, then 288 and -516.
    cells.push_back(cell(stage(unit(zero, C1, one, C0, SL_TEV_SUB, SL_TB_SUBHALF, SL_CS_SCALE_4, 0)))
                        .reg(1, 0, 200, 0)
                        .reg(2, 255, 0, 1));
    // 1, 2, 3, 236: an alpha unit unclamped, 10 - 30.
    cells.push_back(cell(stage(unit(zero, zero, zero, C0), unit(azero, A1, SL_CA_KONST, A0, SL_TEV_SUB, 0, 0, 0)))
                        .reg(1, 1, 2, 3, 10)
                        .reg(2, 0, 0, 0, 30));
    Cell blank;
    blank.empty = true;
    cells.resize(16, blank);

    const auto compare = [&](uint8_t op, uint8_t d, uint8_t alpha_op = SL_TEV_ADD, uint8_t alpha_d = SL_CA_KONST) {
        return stage(unit(C0, C1, C2, d, op),
                     alpha_op == SL_TEV_ADD ? alpha_from_konst : unit(A0, A1, A2, alpha_d, alpha_op));
    };
    const uint8_t konst = SL_CC_KONST;
    // 10, 20, 30, 33: R8_GT compares the reds, 100 > 99, and so does its alpha, which takes A2 although A0 < A1.
    cells.push_back(cell(compare(SL_TEV_COMP_R8_GT, zero, SL_TEV_COMP_R8_GT, azero))
                        .reg(1, 100, 0, 0, 0)
                        .reg(2, 99, 255, 255, 200)
                        .reg(3, 10, 20, 30, 33));
    // 250, 150, 100, 255: R8_EQ, 5 = 5, so K0 + C2.
    cells.push_back(cell(compare(SL_TEV_COMP_R8_EQ, konst))
                        .reg(1, 5, 1, 2)
                        .reg(2, 5, 3, 4)
                        .reg(3, 200, 100, 50)
                        .konst(0, 50, 50, 50));
    // 60, 120, 180, 255: GR16_GT, 0 + 2 * 256 > 255 + 1 * 256, though red alone is not greater.
    cells.push_back(cell(compare(SL_TEV_COMP_GR16_GT, zero)).reg(1, 0, 2, 0).reg(2, 255, 1, 9).reg(3, 60, 120, 180));
    // 40, 40, 40, 64: GR16_GT the other way round, 511 > 512, so d alone: K0, and an alpha of the konst fraction 1/4.
    {
        sl_combiner_stage s = compare(SL_TEV_COMP_GR16_GT, konst, SL_TEV_COMP_GR16_GT, SL_CA_KONST);
        s.konst_alpha = SL_KCSEL_1_4;
        cells.push_back(cell(s).reg(1, 255, 1, 0).reg(2, 0, 2, 0).reg(3, 255, 255, 255).konst(0, 40, 40, 40));
    }
    // 255, 0, 128, 255: GR16_EQ, which leaves blue out.
    cells.push_back(cell(compare(SL_TEV_COMP_GR16_EQ, zero)).reg(1, 7, 9, 1).reg(2, 7, 9, 200).reg(3, 255, 0, 128));
    // 0, 255, 0, 255: BGR24_GT, 2 * 65536 > 255 + 255 * 256 + 65536.
    cells.push_back(cell(compare(SL_TEV_COMP_BGR24_GT, zero)).reg(1, 0, 0, 2).reg(2, 255, 255, 1).reg(3, 0, 255, 0));
    // 90, 90, 90, 255: BGR24_EQ with the blues apart, so K0.
    cells.push_back(cell(compare(SL_TEV_COMP_BGR24_EQ, konst))
                        .reg(1, 1, 2, 3)
                        .reg(2, 1, 2, 4)
                        .reg(3, 255, 255, 255)
                        .konst(0, 90, 90, 90));
    // 110, 10, 10, 77: RGB8_GT channel by channel, red alone greater, plus K0; A8_GT, 200 > 100, so A2.
    cells.push_back(cell(compare(SL_TEV_COMP_RGB8_GT, konst, SL_TEV_COMP_A8_GT, azero))
                        .reg(1, 10, 20, 30, 200)
                        .reg(2, 5, 20, 40, 100)
                        .reg(3, 100, 150, 200, 77)
                        .konst(0, 10, 10, 10));
    // 0, 150, 200, 199: RGB8_EQ, green and blue equal; A8_EQ, 50 = 50, so the konst alpha K0.a + A2.
    {
        sl_combiner_stage s = compare(SL_TEV_COMP_RGB8_EQ, zero, SL_TEV_COMP_A8_EQ, SL_CA_KONST);
        s.konst_alpha = SL_KCSEL_K0_A;
        cells.push_back(
            cell(s).reg(1, 10, 20, 30, 50).reg(2, 5, 20, 30, 50).reg(3, 100, 150, 200, 99).konst(0, 0, 0, 0, 100));
    }
    // 0, 0, 255, 255: a comparison's a and b are 8 bits too, so 261 = 5.
    cells.push_back(cell(compare(SL_TEV_COMP_R8_EQ, zero)).reg(1, 261, 0, 0).reg(2, 5, 0, 0).reg(3, 0, 0, 255));
    // 44, 0, 0, 100: so is c, 300 as 44; A8_GT, 100 > 200 failing, gives d, A0.
    cells.push_back(cell(compare(SL_TEV_COMP_R8_GT, zero, SL_TEV_COMP_A8_GT, A0))
                        .reg(1, 1, 0, 0, 100)
                        .reg(2, 0, 0, 0, 200)
                        .reg(3, 300, 0, 0, 255));
    draw_cells(cells);
}

// Each konst selection as d. Row 1: the fractions 1 to 1/8 in color and alpha alike. Row 2: K0 to K3 whole, then one
// channel of one konst in every channel, the selections that read 0, a konst color as c, which is 8 bits, and as d,
// which is 11.
SCENE(combiner_konst, 0) {
    const sl_combiner_unit color = unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_KONST);
    const auto selected = [&](uint8_t konst_color, uint8_t konst_alpha) {
        sl_combiner_stage s = stage(color);
        s.konst_color = konst_color;
        s.konst_alpha = konst_alpha;
        return cell(s)
            .konst(0, 250, 10, 20, 200)
            .konst(1, 30, 240, 40, 150)
            .konst(2, 50, 60, 230, 100)
            .konst(3, 220, 210, 70, 50);
    };
    std::vector<Cell> cells;
    // 255, 223, 191, 159, 128, 96, 64 and 32 in every channel.
    for (uint8_t sel = SL_KCSEL_1; sel <= SL_KCSEL_1_8; ++sel)
        cells.push_back(selected(sel, sel));
    cells.push_back(selected(SL_KCSEL_K0, SL_KCSEL_K0_A));   // 250, 10, 20, 200
    cells.push_back(selected(SL_KCSEL_K1, SL_KCSEL_K1_A));   // 30, 240, 40, 150
    cells.push_back(selected(SL_KCSEL_K2, SL_KCSEL_K2_A));   // 50, 60, 230, 100
    cells.push_back(selected(SL_KCSEL_K3, SL_KCSEL_K3_A));   // 220, 210, 70, 50
    cells.push_back(selected(SL_KCSEL_K1_R, SL_KCSEL_K2_G)); // 30, 30, 30, 60
    cells.push_back(selected(SL_KCSEL_K2_B, SL_KCSEL_K3_B)); // 230, 230, 230, 70
    cells.push_back(selected(SL_KCSEL_K3_A, SL_KCSEL_K0_R)); // 50, 50, 50, 250
    cells.push_back(selected(SL_KCSEL_K0_G, SL_KCSEL_K1_A)); // 10, 10, 10, 150
    cells.push_back(selected(8, SL_KCSEL_K2_A));             // 0, 0, 0, 100
    cells.push_back(selected(SL_KCSEL_K2, SL_KCSEL_K0));     // 50, 60, 230, 0
    // 64, 128, 0, 255: lerp(0, 255, c) with c K0's low 8 bits, 64, 128 and 0.
    cells.push_back(cell(stage(unit(SL_CC_ZERO, SL_CC_ONE, SL_CC_KONST, SL_CC_ZERO))).konst(0, 320, 128, 0));
    // 108, 128, 138, 255: K0 + 128, with K0 -20, 0 and 2058, whose low 11 bits are 10.
    cells.push_back(cell(stage(unit(SL_CC_ZERO, SL_CC_ONE, SL_CC_HALF, SL_CC_KONST))).konst(0, -20, 0, 2058));
    draw_cells(cells);
}

// Several stages: registers carried from one to the next, the output in registers other than PREV, two textures
// through swap tables, the rasterized colors, the texture of a stage that reads none, of a slot the draw does not
// bind or of one it binds with the zero handle, sixteen stages, and the alpha cutoff on the output's low 8 bits.
SCENE(combiner_stages, 0) {
    const uint8_t zero = SL_CC_ZERO, one = SL_CC_ONE, azero = SL_CA_ZERO;
    std::vector<Cell> cells;
    // 205, 105, 55, 90: K0 to REG1 and K0.a to REG0; REG1 * 2 to REG2 and A0 + A0 * 128 / 255 = 90 to PREV; then
    // REG2 + PREV's starting 5, 5, 5, and APREV.
    {
        sl_combiner_stage s0 = stage(unit(zero, zero, zero, SL_CC_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVREG1),
                                     unit(azero, azero, azero, SL_CA_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVREG0));
        s0.konst_alpha = SL_KCSEL_K0_A;
        sl_combiner_stage s1 = stage(unit(zero, SL_CC_C1, one, SL_CC_C1, SL_TEV_ADD, 0, 0, 1, SL_TEVREG2),
                                     unit(azero, SL_CA_A0, SL_CA_KONST, SL_CA_A0));
        s1.konst_alpha = SL_KCSEL_1_2;
        const sl_combiner_stage s2 =
            stage(unit(zero, SL_CC_CPREV, one, SL_CC_C2), unit(azero, azero, azero, SL_CA_APREV));
        cells.push_back(cell(s0).add(s1).add(s2).reg(0, 5, 5, 5, 0).konst(0, 100, 50, 25, 60));
    }
    // 70, 80, 90, 110: one stage whose color goes to REG1 and alpha to REG2, which are what draws, not PREV.
    {
        sl_combiner_stage s = stage(unit(zero, zero, zero, SL_CC_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVREG1),
                                    unit(azero, azero, azero, SL_CA_KONST, SL_TEV_ADD, 0, 0, 1, SL_TEVREG2));
        s.konst_alpha = SL_KCSEL_K0_A;
        cells.push_back(cell(s).reg(0, 1, 2, 3, 4).konst(0, 70, 80, 90, 110));
    }
    // 90, 140, 240, 245: texture 0's 200, 100, 50, 255 through swap table 1 is 50, 100, 200, 255. Texture 1 at the
    // second coordinates, its right texel's 10, 20, 30, 40, through table 2 is 40, 40, 40, 10, added to the color and
    // taken from the alpha.
    {
        sl_combiner_stage s0 = stage(unit(zero, zero, zero, SL_CC_TEXC), unit(azero, azero, azero, SL_CA_TEXA));
        s0.texture = 0;
        s0.tex_swap = 1;
        sl_combiner_stage s1 = stage(unit(zero, SL_CC_TEXC, one, SL_CC_CPREV),
                                     unit(azero, SL_CA_TEXA, SL_CA_KONST, SL_CA_APREV, SL_TEV_SUB));
        s1.texture = 1;
        s1.texcoord = 1;
        s1.tex_swap = 2;
        cells.push_back(cell(s0).add(s1));
    }
    // 102, 204, 51, 153: color 0's 51, 102, 204, 153 through swap table 3.
    {
        sl_combiner_stage s = stage(unit(zero, zero, zero, SL_CC_RASC), unit(azero, azero, azero, SL_CA_RASA));
        s.channel = SL_COLOR0A0;
        s.ras_swap = 3;
        Cell c = cell(s);
        c.color0 = bytes(51, 102, 204, 153);
        cells.push_back(c);
    }
    // 17, 34, 68, 85: color 1.
    {
        sl_combiner_stage s = stage(unit(zero, zero, zero, SL_CC_RASC), unit(azero, azero, azero, SL_CA_RASA));
        s.channel = SL_COLOR1A1;
        Cell c = cell(s);
        c.color1 = bytes(17, 34, 68, 85);
        cells.push_back(c);
    }
    // 101, 100, 0, 51: texture 0 times color 0, 128, 255, 0 and 51, as (t * (c + c / 128) + 128) / 256: 128 counts
    // as 129.
    {
        sl_combiner_stage s =
            stage(unit(zero, SL_CC_TEXC, SL_CC_RASC, zero), unit(azero, SL_CA_TEXA, SL_CA_RASA, azero));
        s.texture = 0;
        s.channel = SL_COLOR0A0;
        Cell c = cell(s);
        c.color0 = bytes(128, 255, 0, 51);
        cells.push_back(c);
    }
    // 128, 128, 128, 64: a stage of no texture reads 255, here times the konst fractions 1/2 and 1/4.
    {
        sl_combiner_stage s =
            stage(unit(zero, SL_CC_TEXC, SL_CC_HALF, zero), unit(azero, SL_CA_TEXA, SL_CA_KONST, azero));
        s.konst_alpha = SL_KCSEL_1_4;
        cells.push_back(cell(s));
    }
    // 96, 96, 96, 255: texture 3, which the draw does not bind, reads 255 too, here times 3/8 in color.
    {
        sl_combiner_stage s = stage(unit(zero, SL_CC_TEXC, SL_CC_KONST, zero), unit(azero, azero, azero, SL_CA_TEXA));
        s.texture = 3;
        s.konst_color = SL_KCSEL_3_8;
        cells.push_back(cell(s));
    }

    // 128, 128, 128, 0: the zero channel's color and alpha are 0 although the mesh has color 0, so lerp(0, K0, 128)
    // with K0 white, and an alpha of 0.
    {
        sl_combiner_stage s =
            stage(unit(SL_CC_RASC, SL_CC_KONST, SL_CC_HALF, zero), unit(azero, azero, azero, SL_CA_RASA));
        s.channel = SL_COLOR_ZERO;
        cells.push_back(cell(s).konst(0, 255, 255, 255));
    }
    // 16, 32, 48, 64: sixteen stages, each adding K0, 1, 2, 3 and 4, to PREV.
    {
        sl_combiner_stage s =
            stage(unit(SL_CC_KONST, zero, zero, SL_CC_CPREV), unit(SL_CA_KONST, azero, azero, SL_CA_APREV));
        s.konst_alpha = SL_KCSEL_K0_A;
        Cell c = cell(s);
        while (c.combiner.stage_count < SL_COMBINER_MAX_STAGES)
            c.add(s);
        cells.push_back(c.reg(0, 0, 0, 0, 0).konst(0, 1, 2, 3, 4));
    }
    // 255, 128, 0, 200: K0 with a cutoff of 0.5, which an alpha of 200 passes.
    // 51, 77, 102, 255: the same with an alpha of 100, which the cutoff discards, leaving the clear color.
    // 10, 200, 10, 44: K0.a unclamped is 300, whose low 8 bits, 44, pass a cutoff of 0.1.
    {
        sl_combiner_stage s =
            stage(unit(zero, zero, zero, SL_CC_KONST), unit(azero, azero, azero, SL_CA_KONST, SL_TEV_ADD, 0, 0, 0));
        s.konst_alpha = SL_KCSEL_K0_A;
        Cell kept = cell(s).konst(0, 255, 128, 0, 200), cut = cell(s).konst(0, 255, 128, 0, 100),
             wrapped = cell(s).konst(0, 10, 200, 10, 300);
        kept.alpha_cutoff = cut.alpha_cutoff = 0.5f;
        wrapped.alpha_cutoff = 0.1f;
        cells.push_back(kept);
        cells.push_back(cut);
        cells.push_back(wrapped);
    }
    // 159, 159, 159, 255: texture 2, which the draw binds with the zero handle, reads 255 as well, times 5/8, 159.
    {
        sl_combiner_stage s = stage(unit(zero, SL_CC_TEXC, SL_CC_KONST, zero), unit(azero, azero, azero, SL_CA_TEXA));
        s.texture = 2;
        s.konst_color = SL_KCSEL_5_8;
        cells.push_back(cell(s));
    }

    // Texture 0 is one texel; texture 1 is two, black on the left, which the first coordinates would read; slot 2 is
    // empty.
    const uint8_t one_texel[] = {200, 100, 50, 255};
    const uint8_t two_texels[] = {0, 0, 0, 0, 10, 20, 30, 40};
    const std::vector<sl_texture_binding> textures = {bind(texture(1, 1, SL_TEXTURE_RGBA8, one_texel)),
                                                      bind(texture(2, 1, SL_TEXTURE_RGBA8, two_texels)),
                                                      bind(sl_texture{0})};
    draw_cells(cells, textures);
}

// The alpha test on C0, 200, 100, 50, with REG0's alpha: a cell it fails is left to the clear color. Row 1: each
// comparison of 128 with 128 and ALWAYS, combined by AND, so EQUAL, LEQUAL, GEQUAL and ALWAYS keep theirs. Row 2: the
// same with 129, which GREATER, NEQUAL, GEQUAL and ALWAYS keep. Row 3: the ops, the test on the output's low 8 bits,
// and the test and the alpha cutoff together.
SCENE(combiner_alpha_test, 0) {
    const uint8_t zero = SL_CC_ZERO, azero = SL_CA_ZERO;
    const auto tested = [&](int alpha, uint8_t comp0, int ref0, uint8_t op, uint8_t comp1, int ref1) {
        Cell c = cell(stage(unit(zero, zero, zero, SL_CC_C0),
                            unit(azero, azero, azero, SL_CA_A0, SL_TEV_ADD, SL_TB_ZERO, SL_CS_SCALE_1, 0)))
                     .reg(1, 200, 100, 50, alpha);
        c.combiner.alpha_test = 1;
        c.combiner.alpha_comp[0] = comp0;
        c.combiner.alpha_ref[0] = static_cast<uint8_t>(ref0);
        c.combiner.alpha_op = op;
        c.combiner.alpha_comp[1] = comp1;
        c.combiner.alpha_ref[1] = static_cast<uint8_t>(ref1);
        return c;
    };
    std::vector<Cell> cells;
    for (int alpha : {128, 129})
        for (uint8_t comp = SL_ALPHA_COMPARE_NEVER; comp <= SL_ALPHA_COMPARE_ALWAYS; ++comp)
            cells.push_back(tested(alpha, comp, 128, SL_AOP_AND, SL_ALPHA_COMPARE_ALWAYS, 0));
    // 100 is above 50 and below 150.
    cells.push_back(tested(100, SL_ALPHA_COMPARE_GREATER, 50, SL_AOP_AND, SL_ALPHA_COMPARE_LESS, 150));    // kept
    cells.push_back(tested(100, SL_ALPHA_COMPARE_GREATER, 150, SL_AOP_OR, SL_ALPHA_COMPARE_LESS, 50));     // failed
    cells.push_back(tested(100, SL_ALPHA_COMPARE_GREATER, 50, SL_AOP_XOR, SL_ALPHA_COMPARE_LESS, 150));    // failed
    cells.push_back(tested(100, SL_ALPHA_COMPARE_GREATER, 50, SL_AOP_XOR, SL_ALPHA_COMPARE_GREATER, 150)); // kept
    cells.push_back(tested(100, SL_ALPHA_COMPARE_LESS, 50, SL_AOP_XNOR, SL_ALPHA_COMPARE_GREATER, 150));   // kept
    cells.push_back(tested(100, SL_ALPHA_COMPARE_LESS, 50, SL_AOP_XNOR, SL_ALPHA_COMPARE_LESS, 150));      // failed
    // 200, 100, 50, 44: alpha 300, unclamped, is 44 in its low 8 bits, below 50.
    cells.push_back(tested(300, SL_ALPHA_COMPARE_LESS, 50, SL_AOP_AND, SL_ALPHA_COMPARE_ALWAYS, 0));
    // Failed: the test keeps 100, but the alpha cutoff of 0.5 does not.
    {
        Cell c = tested(100, SL_ALPHA_COMPARE_ALWAYS, 0, SL_AOP_AND, SL_ALPHA_COMPARE_ALWAYS, 0);
        c.alpha_cutoff = 0.5f;
        cells.push_back(c);
    }
    draw_cells(cells);
}

// Fog on C0, 200, 100, 50, toward 0, 255, 128, at a depth of 0.5, z 8388608. Row 1, orthographic: LINEAR with a of 1,
// then with c of 0.25, then with a of 4; EXP, EXP2, REVEXP and REVEXP2; and NONE, which leaves C0. Row 2,
// perspective: LINEAR and EXP with b 0x800000 shifted by 1, a distance of 4a; LINEAR with b 0x900000 unshifted, 16a,
// less c; and the alpha, which fog leaves. Row 3, the range adjustment, with the center far to the left so every
// pixel reads the table's edge entry: an edge of 4095 64ths, which barely moves the distance, then an edge of 64,
// which multiplies it more than twice, and a center on the cell with a center entry of 4095.
SCENE(combiner_fog, 0) {
    const auto fogged = [](uint8_t fog, float a, float c = 0.0f) {
        Cell cl = cell(stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0),
                             unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0)))
                      .reg(1, 200, 100, 50, 255);
        cl.combiner.fog = fog;
        cl.params.fog_a = a;
        cl.params.fog_c = c;
        cl.params.fog_b_magnitude = 0x800000;
        cl.params.fog_b_shift = 1;
        cl.params.fog_color[0] = 0;
        cl.params.fog_color[1] = 255;
        cl.params.fog_color[2] = 128;
        for (uint16_t& k : cl.params.fog_range_k)
            k = 64;
        return cl;
    };
    const uint8_t ortho = SL_FOG_ORTHO;
    std::vector<Cell> cells;
    cells.push_back(fogged(SL_FOG_LINEAR | ortho, 1.0f));        // 100, 177, 89, 255
    cells.push_back(fogged(SL_FOG_LINEAR | ortho, 1.0f, 0.25f)); // 150, 138, 69, 255
    cells.push_back(fogged(SL_FOG_LINEAR | ortho, 4.0f));        // 0, 255, 128, 255
    cells.push_back(fogged(SL_FOG_EXP | ortho, 0.25f));          // 100, 177, 89, 255
    cells.push_back(fogged(SL_FOG_EXP2 | ortho, 0.75f));         // 91, 184, 92, 255
    cells.push_back(fogged(SL_FOG_REVEXP | ortho, 1.5f));        // 150, 138, 69, 255
    cells.push_back(fogged(SL_FOG_REVEXP2 | ortho, 1.75f));      // 16, 242, 121, 255
    cells.push_back(fogged(SL_FOG_NONE | ortho, 1.0f));          // 200, 100, 50, 255
    cells.push_back(fogged(SL_FOG_LINEAR, 0.1875f));             // 50, 216, 108, 255
    cells.push_back(fogged(SL_FOG_EXP, 0.0625f));                // 50, 216, 108, 255
    {
        Cell c = fogged(SL_FOG_LINEAR, 0.03125f, 0.1f); // 120, 161, 81, 255
        c.params.fog_b_magnitude = 0x900000;
        c.params.fog_b_shift = 0;
        cells.push_back(c);
    }
    {
        Cell c = fogged(SL_FOG_LINEAR | ortho, 1.0f); // 100, 177, 89, 128
        c.reg(1, 200, 100, 50, 128);
        cells.push_back(c);
    }
    Cell blank;
    blank.empty = true;
    cells.resize(16, blank);
    {
        Cell c = fogged(SL_FOG_LINEAR | ortho, 1.0f); // 99, 178, 89, 255: f of 128.9
        c.combiner.fog_range = 1;
        c.params.fog_range_center = -600;
        c.params.fog_range_k[0] = 4095;
        cells.push_back(c);
    }
    {
        Cell c = fogged(SL_FOG_LINEAR | ortho, 1.0f); // 0, 255, 128, 255
        c.combiner.fog_range = 1;
        c.params.fog_range_center = -600;
        cells.push_back(c);
    }
    {
        Cell c = fogged(SL_FOG_LINEAR | ortho, 1.0f); // 100, 177, 89, 255
        c.combiner.fog_range = 1;
        c.params.fog_range_center = 50; // cell 18's center
        c.params.fog_range_k[9] = 4095;
        cells.push_back(c);
    }
    draw_cells(cells);
}

SCENE_SCALED(combiner_fog, 2, 0)

// Indirect texturing, which offsets a stage's coordinates in 128ths of a texel by what a lookup reads: texture 0 is
// 4 by 2, red, green, blue and 200, 100, 50 over yellow, cyan, magenta and gray, read from texel 0's center at 64,
// 64 unless the cell says otherwise. Lookup textures 1 and 2 are one texel of s (alpha) 64, t (blue) 99 and u (green)
// 32, and of s 200, t 0 and u 7; texture 3 is two, of s 64 then 128. Row 1, the matrices: matrix 0's 16 times s, 8
// times too much, one texel right; s biased by -128 against -32, two; matrix 1's u at 16 in both rows, scaled up by
// 1, a texel right and down; matrix 2 moving down only; ITF_5's s of 8 at 384, three right; ITF_3's s of 2 biased to
// 3, at 640, 240 right; the S matrix, the coordinates times s over 256 scaled up by 3, and the T matrix from texel 1,
// times t scaled up by 1. Row 2: wrapping to 0, so only the offset moves it; a 32-texel coordinate span wrapped at
// 16; a second stage adding its offset to the first's and its color to theirs; lookup 3 at texel 1 and, with its s
// coordinate shifted down by 1, at texel 0; and the bump alpha, which the rasterized color reads: s of 200 kept to
// 5 bits, 200, then repeated in the low 3, 206, and ITF_5's u of 7 shifted up by 5, 224. Row 3: t of 99, 96, then
// 99 again.
SCENE(combiner_indirect, 0) {
    const sl_combiner_unit color_tex = unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC);
    const sl_combiner_unit alpha_tex = unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA);
    const auto offset = [&](uint8_t texture, uint8_t matrix, uint8_t format = SL_ITF_8, uint8_t bias = SL_ITB_NONE) {
        sl_combiner_stage s = stage(color_tex, alpha_tex);
        s.texture = 0;
        s.texcoord = 0;
        s.indirect.format = format;
        s.indirect.bias = bias;
        s.indirect.matrix = matrix;
        Cell c = cell(s);
        c.uv0[0] = 0.125f;
        c.uv0[1] = 0.25f;
        c.combiner.indirect_count = 1;
        c.combiner.indirects[0] = {texture, 1, 0, 0};
        return c;
    };
    const auto bumped = [&](uint8_t texture, uint8_t alpha, uint8_t format, uint8_t channel) {
        sl_combiner_stage s = stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC),
                                    unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA));
        s.channel = channel;
        s.indirect.format = format;
        s.indirect.bump_alpha = alpha;
        Cell c = cell(s);
        c.combiner.indirect_count = 1;
        c.combiner.indirects[0] = {texture, 1, 0, 0};
        return c;
    };
    const auto row = [](Cell& c, int m, int r, int s, int t, int u) {
        c.params.ind_matrix[m][r][0] = static_cast<int16_t>(s);
        c.params.ind_matrix[m][r][1] = static_cast<int16_t>(t);
        c.params.ind_matrix[m][r][2] = static_cast<int16_t>(u);
    };
    std::vector<Cell> cells;
    {
        Cell c = offset(1, SL_ITM_0); // 0, 255, 0, 255: 128 right
        row(c, 0, 0, 16, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_0, SL_ITF_8, SL_ITB_S); // 0, 0, 255, 255: -64 at -32, 256 right
        row(c, 0, 0, -32, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_1); // 0, 255, 255, 255: 64 right and down, scaled to 128
        row(c, 1, 0, 0, 0, 16);
        row(c, 1, 1, 0, 0, 16);
        c.params.ind_scale_exp[1] = 1;
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_2); // 255, 255, 0, 255: 128 down
        row(c, 2, 1, 16, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_0, SL_ITF_5); // 200, 100, 50, 255: 384 right
        row(c, 0, 0, 384, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_0, SL_ITF_3, SL_ITB_S); // 0, 0, 255, 255: 240 right, to 304
        row(c, 0, 0, 640, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_S0); // 0, 255, 255, 255: 64 * 64 / 256, 16, scaled to 128 right and down
        c.params.ind_scale_exp[0] = 3;
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_T0); // 0, 0, 255, 255: from 192, 64, right by 148 and down by 48, to 340, 112
        c.uv0[0] = 0.375f;
        c.params.ind_scale_exp[0] = 1;
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_0); // 0, 255, 0, 255: texel 3 wrapped to 0, then 192 right
        c.uv0[0] = 0.875f;
        c.combiner.stages[0].indirect.wrap_s = SL_ITW_0;
        row(c, 0, 0, 24, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_OFF); // 255, 0, 0, 255: 2112 of a 32-texel span wrapped to 64
        c.uv0[0] = 0.515625f;
        c.combiner.stages[0].indirect.wrap_s = SL_ITW_16;
        c.params.texcoord_size[0][0] = 32;
        cells.push_back(c);
    }
    {
        Cell c = offset(1, SL_ITM_0); // 0, 255, 255, 255: green at 192, then blue at 192 + 128
        row(c, 0, 0, 16, 0, 0);
        sl_combiner_stage s = c.combiner.stages[0];
        s.color = unit(SL_CC_TEXC, SL_CC_ZERO, SL_CC_ZERO, SL_CC_CPREV);
        s.indirect.wrap_s = s.indirect.wrap_t = SL_ITW_0;
        s.indirect.add_prev = 1;
        c.add(s);
        cells.push_back(c);
    }
    {
        Cell c = offset(3, SL_ITM_0); // 0, 0, 255, 255: s of 128, 256 right
        row(c, 0, 0, 16, 0, 0);
        cells.push_back(c);
    }
    {
        Cell c = offset(3, SL_ITM_0); // 0, 255, 0, 255: s of 64, 128 right
        row(c, 0, 0, 16, 0, 0);
        c.combiner.indirects[0].scale_s = 1;
        cells.push_back(c);
    }
    cells.push_back(bumped(2, SL_ITBA_S, SL_ITF_8, SL_ALPHA_BUMP));  // 200, 200, 200, 200
    cells.push_back(bumped(2, SL_ITBA_S, SL_ITF_8, SL_ALPHA_BUMPN)); // 206, 206, 206, 206
    cells.push_back(bumped(2, SL_ITBA_U, SL_ITF_5, SL_ALPHA_BUMP));  // 224, 224, 224, 224
    cells.push_back(bumped(1, SL_ITBA_T, SL_ITF_8, SL_ALPHA_BUMP));  // 96, 96, 96, 96
    cells.push_back(bumped(1, SL_ITBA_T, SL_ITF_8, SL_ALPHA_BUMPN)); // 99, 99, 99, 99

    const uint8_t target[] = {255, 0,   0, 255, 0, 255, 0,   255, 0,   0, 255, 255, 200, 100, 50,  255,
                              255, 255, 0, 255, 0, 255, 255, 255, 255, 0, 255, 255, 128, 128, 128, 255};
    const uint8_t first[] = {0, 32, 99, 64}, second[] = {0, 7, 0, 200}, pair[] = {0, 0, 0, 64, 0, 0, 0, 128};
    const std::vector<sl_texture_binding> textures = {
        bind(texture(4, 2, SL_TEXTURE_RGBA8, target)), bind(texture(1, 1, SL_TEXTURE_RGBA8, first)),
        bind(texture(1, 1, SL_TEXTURE_RGBA8, second)), bind(texture(2, 1, SL_TEXTURE_RGBA8, pair))};
    draw_cells(cells, textures);
}

// The level a combiner's stage samples, from a 64 x 64 texture whose seven levels are each one color: red, green,
// blue, yellow, magenta, cyan, white. Each square maps the whole texture, coordinates 0 to 1 in both sets. Row 1, the
// level by size: drawn at 64, 32, 16, 8 and 4 pixels, levels 0 to 4. Row 2, 16-pixel squares, level 2 by size, at
// the biases 1 (yellow), -1 (green), 2 (magenta), then beyond the guard of 2, where the draw samples every read by
// gradients, 3 (cyan) and -3 (level -1, red). Row 3, at 32 pixels, level 1 by size: two textures, biases 0 and 3,
// green plus half of magenta, 128, 255, 128; a stage wrapping every 16 texels over a span of 64, green with no seam,
// placed at odd pixels so the wrap falls inside a 2 x 2 quad; and a stage an indirect offset moves by 2 more texels
// each pixel right, green, the level of its coordinate before the move. Its lookup is 32 x 1, s 8 times the texel.
SCENE(combiner_lod, 0) {
    const int colors[7][3] = {{255, 0, 0},   {0, 255, 0},   {0, 0, 255},    {255, 255, 0},
                              {255, 0, 255}, {0, 255, 255}, {255, 255, 255}};
    std::vector<uint8_t> texels;
    for (uint32_t level = 0, side = 64; level < 7; ++level, side /= 2)
        for (uint32_t i = 0; i < side * side; ++i)
            texels.insert(texels.end(), {static_cast<uint8_t>(colors[level][0]), static_cast<uint8_t>(colors[level][1]),
                                         static_cast<uint8_t>(colors[level][2]), 255});
    const sl_texture levels = texture(64, 64, SL_TEXTURE_RGBA8, texels.data(), 7);
    std::vector<uint8_t> ramp;
    for (int i = 0; i < 32; ++i)
        ramp.insert(ramp.end(), {0, 0, 0, static_cast<uint8_t>(8 * i)});
    const sl_texture lookup = texture(32, 1, SL_TEXTURE_RGBA8, ramp.data());

    const auto square = [](float x, float y, float side) {
        const float x0 = clip_x(x), x1 = clip_x(x + side), y0 = clip_y(y + side), y1 = clip_y(y);
        const auto vertex = [](float vx, float vy, float u, float v) {
            return CombinerVertex{vx, vy, 0.5f, white, white, u, v, u, v};
        };
        const CombinerVertex vertices[] = {vertex(x0, y0, 0, 1), vertex(x1, y0, 1, 1), vertex(x1, y1, 1, 0),
                                           vertex(x0, y1, 0, 0)};
        const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
        sl_mesh_desc desc{};
        desc.vertex_count = 4;
        desc.vertex_stride = sizeof(CombinerVertex);
        desc.attributes = combiner_attributes;
        desc.attribute_count = 5;
        desc.index_count = 6;
        desc.index_format = SL_INDEX_U16;
        desc.vertices = vertices;
        desc.indices = indices;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    const auto read = [](uint8_t texture, sl_combiner_unit color) {
        sl_combiner_stage s = stage(color);
        s.texture = texture;
        s.texcoord = 0;
        return s;
    };
    const auto bound = [&](float bias) {
        sl_texture_binding b = bind(levels);
        b.sampler.lod_bias = bias;
        return b;
    };
    struct Square {
        float x, y, side;
        Cell cell;
        std::vector<sl_texture_binding> textures;
    };
    const sl_combiner_unit color_tex = unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC);
    const Cell plain = cell(read(0, color_tex));
    std::vector<Square> squares;
    const float row1[][2] = {{2, 64}, {70, 32}, {106, 16}, {126, 8}, {138, 4}};
    for (const auto& [x, side] : row1)
        squares.push_back({x, 2, side, plain, {bound(0)}});
    const float row2[][2] = {{70, 1}, {88, -1}, {106, 2}, {124, 3}, {142, -3}};
    for (const auto& [x, bias] : row2)
        squares.push_back({x, 40, 16, plain, {bound(bias)}});
    {
        Cell c = plain;
        c.add(read(1, unit(SL_CC_ZERO, SL_CC_TEXC, SL_CC_HALF, SL_CC_CPREV)));
        squares.push_back({2, 72, 32, c, {bound(0), bound(3)}});
    }
    {
        Cell c = plain;
        c.combiner.stages[0].indirect.wrap_s = c.combiner.stages[0].indirect.wrap_t = SL_ITW_16;
        squares.push_back({39, 73, 32, c, {bound(0)}});
    }
    {
        Cell c = plain;
        c.combiner.stages[0].indirect.matrix = SL_ITM_0;
        c.combiner.indirect_count = 1;
        c.combiner.indirects[0] = {1, 1, 0, 0};
        c.params.ind_matrix[0][0][0] = 16; // s * 16 >> 3, 2 * s, scaled up by 4: 256 i, 2 texels a pixel
        c.params.ind_scale_exp[0] = 4;
        squares.push_back({76, 72, 32, c, {bound(0), bind(lookup)}});
    }

    std::vector<sl_mesh> meshes;
    std::vector<sl_material> materials;
    for (const Square& s : squares) {
        meshes.push_back(square(s.x, s.y, s.side));
        materials.push_back(combiner_material(s.cell));
    }
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < squares.size(); ++i)
            draw_combined(f, v, meshes[i], materials[i], &squares[i].cell.params, squares[i].textures);
    });
}

// A row of single-pixel points whose combiner passes color 0 through: a point list on the combiner's pipeline,
// whose mesh has no second color and no texture coordinates. Point i is 30 * i in red, 255 - 30 * i in green, 128
// in blue and 255 in alpha.
SCENE(combiner_points, 0) {
    struct PointVertex {
        float x, y, z;
        sl_vec4 color;
    };
    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
        {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
    };
    std::vector<PointVertex> vertices;
    for (int i = 0; i < 8; ++i)
        vertices.push_back({clip_x(20.5f + 16.0f * static_cast<float>(i)), clip_y(60.5f), 0.5f,
                            bytes(30 * i, 255 - 30 * i, 128, 255)});
    sl_mesh_desc desc{};
    desc.vertex_count = static_cast<uint32_t>(vertices.size());
    desc.vertex_stride = sizeof(PointVertex);
    desc.attributes = attributes;
    desc.attribute_count = 2;
    desc.primitive = SL_PRIMITIVE_POINTS;
    desc.vertices = vertices.data();
    const sl_mesh points = sl_mesh_create(&desc);
    REQUIRE(points.id != 0);

    sl_combiner_stage s = stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC),
                                unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA));
    s.channel = SL_COLOR0A0;
    const Cell c = cell(s);
    const sl_material m = combiner_material(c);
    frame([&](sl_frame* f) {
        const sl_view_desc vd = view();
        const sl_view v = sl_frame_view(f, &vd);
        draw_combined(f, v, points, m, nullptr, {});
    });
}

// What the combiner writes: REG0 passed through as 8 bits, then as RGBA6, each channel's top 6 bits with their top
// bits repeated below, then dithered first, in a 2 x 2 pattern from each cell's even top left pixel. The cell's
// pixel (x, y) adds 0, 2, 3 or 1 for x and y even, x odd, y odd and both odd, to the color less a 64th.
SCENE(combiner_output, 0) {
    const sl_combiner_stage pass =
        stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0), unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0));
    const auto output = [&](uint8_t out, int r, int g, int b, int a) {
        Cell c = cell(pass).reg(1, r, g, b, a);
        c.combiner.output = out;
        return c;
    };
    std::vector<Cell> cells;
    // 201, 102, 51, 130.
    cells.push_back(output(SL_COMBINER_OUTPUT_RGBA8, 201, 102, 51, 130));
    // 203, 101, 48, 130: 50, 25, 12 and 32 in 6 bits.
    cells.push_back(output(SL_COMBINER_OUTPUT_RGBA6, 201, 102, 51, 130));
    // Dithered, alpha 130 throughout: red 198 plus the pattern, 199, 203, 203, 199; green 101 plus it, 101, 101,
    // 105, 101; blue 51 plus it, 48, 52, 52, 52.
    cells.push_back(output(SL_COMBINER_OUTPUT_RGBA6_DITHER, 201, 102, 51, 130));
    // 203, 101, 48, 130: the alpha test compares 8 bits, so 129 is less than 130, then is written as 32 in 6 bits.
    {
        Cell c = output(SL_COMBINER_OUTPUT_RGBA6, 201, 102, 51, 129);
        c.combiner.alpha_test = 1;
        c.combiner.alpha_comp[0] = SL_ALPHA_COMPARE_LESS;
        c.combiner.alpha_comp[1] = SL_ALPHA_COMPARE_ALWAYS;
        c.combiner.alpha_ref[0] = 130;
        c.combiner.alpha_op = SL_AOP_AND;
        cells.push_back(c);
    }
    // 255, 0, 0, 255: 6 bits' ends, 3 falling to 0 and 252 rising to 255.
    cells.push_back(output(SL_COMBINER_OUTPUT_RGBA6, 255, 0, 3, 252));
    // Dithered: 255 and 0 stay, and blue 126 plus the pattern is 125, 130, 130, 125.
    cells.push_back(output(SL_COMBINER_OUTPUT_RGBA6_DITHER, 255, 0, 128, 255));
    draw_cells(cells);
}

SCENE_SCALED(combiner_output, 2, 0)

// The constant alpha, GX's destination alpha: REG0's 200, 100, 50, 64 written with an alpha of 100 over the clear
// color, which blends by the combiner's alpha, 64 / 255, and the cutoff reads it too.
SCENE(combiner_constant_alpha, 0) {
    const sl_combiner_stage pass =
        stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0), unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0));
    const auto constant = [&](sl_blend blend, uint8_t value = 100, uint32_t flags = 0) {
        Cell c = cell(pass).reg(1, 200, 100, 50, 64);
        c.combiner.constant_alpha = 1;
        c.combiner.constant_alpha_value = value;
        c.blend = blend;
        c.flags = flags;
        return c;
    };
    std::vector<Cell> cells;
    // 200, 100, 50, 100: opaque, in one pass.
    cells.push_back(constant(SL_BLEND_OPAQUE));
    // 88, 83, 89, 100: ALPHA blends the color by 64 / 255, then the constant is written alone.
    cells.push_back(constant(SL_BLEND_ALPHA));
    // 251, 177, 152, 100: ONE and ONE, which reads no alpha, in one pass; the constant replaces the alpha's sum.
    {
        Cell c = constant(SL_BLEND_CUSTOM);
        c.equation = {SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD,
                      SL_BLEND_FACTOR_ONE, SL_BLEND_FACTOR_ONE, SL_BLEND_OP_ADD};
        cells.push_back(c);
    }
    // 88, 83, 89, 255: alpha not written, so the clear's is kept.
    cells.push_back(constant(SL_BLEND_ALPHA, 100, SL_MATERIAL_NO_ALPHA_WRITE));
    // 51, 77, 102, 100: color not written, the constant alone.
    cells.push_back(constant(SL_BLEND_ALPHA, 100, SL_MATERIAL_NO_COLOR_WRITE));
    // 90, 83, 88, 101: RGBA6, the color and alpha 203, 101, 48, 65 blended, and the constant 25 in 6 bits.
    {
        Cell c = constant(SL_BLEND_ALPHA);
        c.combiner.output = SL_COMBINER_OUTPUT_RGBA6;
        cells.push_back(c);
    }
    // 200, 100, 50, 200: a cutoff of 0.2 keeps the combiner's alpha of 64 / 255.
    {
        Cell c = constant(SL_BLEND_OPAQUE, 200);
        c.alpha_cutoff = 0.2f;
        cells.push_back(c);
    }
    // 51, 77, 102, 255: a cutoff of 0.3 discards it, though the constant would pass.
    {
        Cell c = constant(SL_BLEND_ALPHA, 200);
        c.alpha_cutoff = 0.3f;
        cells.push_back(c);
    }
    draw_cells(cells);
}

// The write, GX's logic ops that need no destination: REG0's 200, 100, 50, 64 replaced after the output's
// quantization and the cutoff, before the constant alpha and the blend.
SCENE(combiner_write, 0) {
    const sl_combiner_stage pass =
        stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0), unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0));
    const auto write = [&](uint8_t w, float cutoff = 0.0f) {
        Cell c = cell(pass).reg(1, 200, 100, 50, 64);
        c.combiner.write = w;
        c.alpha_cutoff = cutoff;
        return c;
    };
    std::vector<Cell> cells;
    // 200, 100, 50, 64: the value.
    cells.push_back(write(SL_COMBINER_WRITE_VALUE));
    // 0, 0, 0, 0.
    cells.push_back(write(SL_COMBINER_WRITE_ZERO));
    // 255, 255, 255, 255.
    cells.push_back(write(SL_COMBINER_WRITE_ONES));
    // 55, 155, 205, 191: the value inverted.
    cells.push_back(write(SL_COMBINER_WRITE_INVERTED));
    // 52, 154, 207, 190: RGBA6's 203, 101, 48, 65 inverted, as the inverse quantized.
    {
        Cell c = write(SL_COMBINER_WRITE_INVERTED);
        c.combiner.output = SL_COMBINER_OUTPUT_RGBA6;
        cells.push_back(c);
    }
    // 0, 0, 0, 0: a cutoff of 0.2 keeps the combiner's alpha of 64 / 255, though 0 is written.
    cells.push_back(write(SL_COMBINER_WRITE_ZERO, 0.2f));
    // 51, 77, 102, 255: a cutoff of 0.3 discards it, though the inverse's 191 would pass.
    cells.push_back(write(SL_COMBINER_WRITE_INVERTED, 0.3f));
    // 0, 0, 0, 100: the constant alpha replaces the write's.
    {
        Cell c = write(SL_COMBINER_WRITE_ZERO);
        c.combiner.constant_alpha = 1;
        c.combiner.constant_alpha_value = 100;
        cells.push_back(c);
    }
    // 54, 135, 179, 255: ALPHA blends the inverse, 55, 155, 205 by 191 / 255, over the clear color.
    {
        Cell c = write(SL_COMBINER_WRITE_INVERTED);
        c.blend = SL_BLEND_ALPHA;
        cells.push_back(c);
    }
    draw_cells(cells);
}

// The depth texture and early depth. Each cell draws REG0's 200, 100, 50 at a depth of 0.5, its first stage sampling
// texture 0's one texel, 64, 0, 0, 128; then green over its left half 0.01 nearer than the depth the cell should
// have written, and over its right half 0.01 farther. A cell that wrote that depth is green on the left and its own
// color on the right.
SCENE(combiner_depth, 0) {
    struct DepthCell {
        uint8_t op = SL_COMBINER_DEPTH_TEXTURE_OFF, format = SL_COMBINER_DEPTH_Z8, early = 0;
        uint32_t bias = 0;
        bool discards = false, fogged = false;
        double depth = 0.5; // what the cell should write, as the 24-bit depth over 16777215
    };
    const double unit_z = 1.0 / 16777215.0;
    std::vector<DepthCell> cases;
    // 0.5: no depth texture.
    cases.push_back({});
    // 0x400000: REPLACE by Z24X8's red, green and blue.
    cases.push_back(
        {SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z24X8, 0, 0, false, false, 0x400000 * unit_z});
    // 0x600080: REPLACE by Z8's alpha, 128, and the bias.
    cases.push_back(
        {SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z8, 0, 0x600000, false, false, 0x600080 * unit_z});
    // 0x708040: REPLACE by Z16's alpha over its red, and the bias.
    cases.push_back(
        {SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z16, 0, 0x700000, false, false, 0x708040 * unit_z});
    // 0x900080: ADD to the depth, 0x800000, Z8's 128 and the bias.
    cases.push_back(
        {SL_COMBINER_DEPTH_TEXTURE_ADD, SL_COMBINER_DEPTH_Z8, 0, 0x100000, false, false, 0x900080 * unit_z});
    // 0x700080: the same with a bias of 0xF00000, the sum wrapped to 24 bits.
    cases.push_back(
        {SL_COMBINER_DEPTH_TEXTURE_ADD, SL_COMBINER_DEPTH_Z8, 0, 0xF00000, false, false, 0x700080 * unit_z});
    // 0.5: early depth keeps the rasterizer's depth.
    cases.push_back({SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z24X8, 1});
    // Green, then 51, 77, 102: the alpha test discards the cell, but early depth wrote 0.5.
    cases.push_back({SL_COMBINER_DEPTH_TEXTURE_OFF, SL_COMBINER_DEPTH_Z8, 1, 0, true});
    // Green on both halves: discarded after the depth test, writing none.
    cases.push_back({SL_COMBINER_DEPTH_TEXTURE_OFF, SL_COMBINER_DEPTH_Z8, 0, 0, true});
    // 100, 50, 25 at 0.5: orthographic fog by an A of 2 reads the depth texture's 0x400000, a density of 0.5, though
    // early depth writes the rasterizer's.
    cases.push_back({SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z24X8, 1, 0, false, true});
    // 100, 50, 25 at 0x400000: the same, late.
    cases.push_back({SL_COMBINER_DEPTH_TEXTURE_REPLACE, SL_COMBINER_DEPTH_Z24X8, 0, 0, false, true, 0x400000 * unit_z});

    const auto square = [](float x, float y, float w, float h, float z) {
        const float x0 = clip_x(x), x1 = clip_x(x + w), y0 = clip_y(y + h), y1 = clip_y(y);
        const auto vertex = [&](float vx, float vy) {
            return CombinerVertex{vx, vy, z, white, white, 0.5f, 0.5f, 0.5f, 0.5f};
        };
        const CombinerVertex vertices[] = {vertex(x0, y0), vertex(x1, y0), vertex(x1, y1), vertex(x0, y1)};
        const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
        sl_mesh_desc desc{};
        desc.vertex_count = 4;
        desc.vertex_stride = sizeof(CombinerVertex);
        desc.attributes = combiner_attributes;
        desc.attribute_count = 5;
        desc.index_count = 6;
        desc.index_format = SL_INDEX_U16;
        desc.vertices = vertices;
        desc.indices = indices;
        const sl_mesh m = sl_mesh_create(&desc);
        REQUIRE(m.id != 0);
        return m;
    };
    const sl_combiner_stage pass =
        stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_C0), unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_A0));
    Cell probe = cell(pass).reg(1, 0, 255, 0, 255);
    const sl_material probe_material = combiner_material(probe);

    std::vector<Cell> cells;
    std::vector<sl_material> materials;
    std::vector<sl_mesh> meshes; // each cell's square, then its two probes
    for (size_t i = 0; i < cases.size(); ++i) {
        const DepthCell& dc = cases[i];
        sl_combiner_stage textured = pass;
        textured.texture = 0;
        textured.texcoord = 0;
        Cell c = cell(textured).reg(1, 200, 100, 50, 255);
        c.combiner.depth_texture = dc.op;
        c.combiner.depth_format = dc.format;
        c.combiner.early_depth = dc.early;
        c.params.depth_bias = dc.bias;
        if (dc.discards) {
            c.combiner.alpha_test = 1;
            c.combiner.alpha_comp[0] = c.combiner.alpha_comp[1] = SL_ALPHA_COMPARE_NEVER;
            c.combiner.alpha_op = SL_AOP_AND;
        }
        if (dc.fogged) {
            c.combiner.fog = SL_FOG_ORTHO | SL_FOG_LINEAR;
            c.params.fog_a = 2.0f;
        }
        cells.push_back(c);
        materials.push_back(combiner_material(cells.back()));
        const float x = static_cast<float>(i % 8 * 20 + 2), y = static_cast<float>(i / 8 * 20 + 2);
        meshes.push_back(square(x, y, 16, 16, 0.5f));
        meshes.push_back(square(x, y, 8, 16, static_cast<float>(dc.depth - 0.01)));
        meshes.push_back(square(x + 8, y, 8, 16, static_cast<float>(dc.depth + 0.01)));
    }
    const uint8_t texel[] = {64, 0, 0, 128};
    const std::vector<sl_texture_binding> textures = {bind(texture(1, 1, SL_TEXTURE_RGBA8, texel))};
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < cells.size(); ++i) {
            draw_combined(f, v, meshes[3 * i], materials[i], &cells[i].params, textures);
            draw_combined(f, v, meshes[3 * i + 1], probe_material, &probe.params, {});
            draw_combined(f, v, meshes[3 * i + 2], probe_material, &probe.params, {});
        }
    });
}

namespace {

// A vertex for the coordinate generators: a combiner vertex with a normal, a binormal and a tangent.
struct GeneratorVertex {
    float x, y, z;
    sl_vec4 color0, color1;
    float u0, v0, u1, v1;
    float normal[3], binormal[3], tangent[3];
};

const sl_vertex_attribute generator_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},   {SL_VERTEX_COLOR, SL_VERTEX_FLOAT4, 12},
    {SL_VERTEX_COLOR1, SL_VERTEX_FLOAT4, 28},    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 44},
    {SL_VERTEX_TEXCOORD1, SL_VERTEX_FLOAT2, 52}, {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 60},
    {SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 72},  {SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 84},
};

// The rows of a texture or post matrix: s, t and q from (x, y, z, 1).
sl_mat34 rows(sl_vec4 s, sl_vec4 t, sl_vec4 q = {0, 0, 1, 0}) {
    return {{{s.x, s.y, s.z, s.w}, {t.x, t.y, t.z, t.w}, {q.x, q.y, q.z, q.w}}};
}

sl_mat34 translate(float s, float t) { return rows({1, 0, 0, s}, {0, 1, 0, t}); }

// A cell whose one stage shows texture 0 at coordinates `texcoord`, its generators' matrices by draw entry
// (sl_draw_desc.texture_xforms), and whether its square has the vectors or is a frame mesh.
struct GeneratorCell {
    Cell cell;
    sl_mat34 matrices[2 * SL_COMBINER_MAX_TEXGENS];
    uint32_t matrix_mask = 0; // entries without a bit are the zero handle
    float normal[3] = {}, binormal[3] = {}, tangent[3] = {};
    bool vectors = false;
    bool frame_mesh = false;

    GeneratorCell& gen(sl_combiner_texgen g) {
        cell.combiner.texgens[cell.combiner.texgen_count++] = g;
        return *this;
    }
    GeneratorCell& matrix(uint32_t entry, const sl_mat34& m) {
        matrices[entry] = m;
        matrix_mask |= 1u << entry;
        return *this;
    }
};

GeneratorCell generator_cell(uint8_t texcoord = 0) {
    sl_combiner_stage s = stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_TEXC),
                                unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_TEXA));
    s.texture = 0;
    s.texcoord = texcoord;
    GeneratorCell g;
    g.cell = cell(s);
    return g;
}

sl_combiner_texgen from(uint8_t source, uint8_t projected = 0, uint8_t abc1 = 1, uint8_t normalize = 0) {
    return {SL_TEXGEN_MATRIX, source, projected, abc1, normalize, 0};
}

// Cell i's square as a mesh, or as a frame mesh of the frame being recorded.
sl_mesh generator_mesh(int index, const GeneratorCell& g, sl_frame* frame) {
    const Cell& c = g.cell;
    const float x = static_cast<float>(index % 8 * 20 + 2), y = static_cast<float>(index / 8 * 20 + 2);
    const float x0 = clip_x(x), x1 = clip_x(x + 16), y0 = clip_y(y + 16), y1 = clip_y(y);
    const auto vertex = [&](float vx, float vy) {
        return GeneratorVertex{vx,
                               vy,
                               0.5f,
                               c.color0,
                               c.color1,
                               c.uv0[0],
                               c.uv0[1],
                               c.uv1[0],
                               c.uv1[1],
                               {g.normal[0], g.normal[1], g.normal[2]},
                               {g.binormal[0], g.binormal[1], g.binormal[2]},
                               {g.tangent[0], g.tangent[1], g.tangent[2]}};
    };
    const GeneratorVertex vertices[] = {vertex(x0, y0), vertex(x1, y0), vertex(x1, y1), vertex(x0, y1)};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(GeneratorVertex);
    desc.attributes = generator_attributes;
    desc.attribute_count = g.vectors ? 8 : 5;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices;
    desc.indices = indices;
    const sl_mesh m = frame ? sl_frame_mesh(frame, static_cast<uint64_t>(index) + 1, &desc) : sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

// Texel (x, y) of the 8 by 8 texture the generator scene samples: x * 32 + 16, y * 32 + 16, 100, 255.
std::vector<uint8_t> grid_texels() {
    std::vector<uint8_t> texels;
    for (int y = 0; y < 8; ++y)
        for (int x = 0; x < 8; ++x)
            texels.insert(texels.end(),
                          {static_cast<uint8_t>(x * 32 + 16), static_cast<uint8_t>(y * 32 + 16), 100, 255});
    return texels;
}

} // namespace

// Coordinate generators (sl_combiner_texgen) with the draw's texture and post matrices, each cell showing the texel
// of the 8 by 8 grid texture its coordinates land on, x * 32 + 16, y * 32 + 16, 100, 255, nearest and clamped: each
// comment gives the texel. Every coordinate lands in a texel's middle half, and the squares are flat, so position
// generators read z, 0.5.
SCENE(combiner_texgen, 0) {
    constexpr float e = 1.0f / 8.0f; // a texel
    constexpr uint8_t texcoord1 = SL_TEXGEN_FROM_TEXCOORD0 + 1;
    std::vector<GeneratorCell> cells;
    // 2, 5: no generators, the mesh's coordinates.
    {
        GeneratorCell g = generator_cell();
        g.cell.uv0[0] = 2.5f * e;
        g.cell.uv0[1] = 5.5f * e;
        cells.push_back(g);
    }
    // 1, 6: texture coordinates 0 through the identity, two zero handles.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0));
        g.cell.uv0[0] = 1.5f * e;
        g.cell.uv0[1] = 6.5f * e;
        cells.push_back(g);
    }
    // 5, 3: texture coordinates 1, 3.5 and 4.5 texels, moved 2 and -1 texels by the texture matrix, as coordinates 0.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(texcoord1)).matrix(0, translate(2 * e, -e));
        g.cell.uv1[0] = 3.5f * e;
        g.cell.uv1[1] = 4.5f * e;
        cells.push_back(g);
    }
    // 3, 1: the stage reads generator 2, coordinates 0 of 0.8125 and 0.3125 halved by texture matrix 2.
    {
        GeneratorCell g = generator_cell(2);
        g.gen(from(texcoord1)).gen(from(texcoord1)).gen(from(SL_TEXGEN_FROM_TEXCOORD0));
        g.matrix(2, rows({0.5f, 0, 0, 0}, {0, 0.5f, 0, 0}));
        g.cell.uv0[0] = 0.8125f;
        g.cell.uv0[1] = 0.3125f;
        cells.push_back(g);
    }
    // 3, 2: the position, z 0.5 read with abc1, times 0.25 plus 0.3125 and times 0.5 plus 0.0625.
    // 4, 4: the same without abc1, which reads z as 1.
    const sl_mat34 from_z = rows({0, 0, 0.25f, 0.3125f}, {0, 0, 0.5f, 0.0625f});
    for (int abc1 : {1, 0}) {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_POSITION, 0, static_cast<uint8_t>(abc1))).matrix(0, from_z);
        cells.push_back(g);
    }
    // 5, 2: projected, coordinates 0 of 1.375 and 0.625 divided by a q of 2.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0, 1)).matrix(0, rows({1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 2}));
        g.cell.uv0[0] = 1.375f;
        g.cell.uv0[1] = 0.625f;
        cells.push_back(g);
    }
    // 3, 4: projected with a q of 0, which is not divided.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0, 1)).matrix(0, rows({1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 0}));
        g.cell.uv0[0] = 3.5f * e;
        g.cell.uv0[1] = 4.5f * e;
        cells.push_back(g);
    }

    // 5, 6: color 0's red and green, 0.6875 and 0.8125.
    {
        GeneratorCell g = generator_cell();
        g.gen({SL_TEXGEN_COLOR0, 0, 0, 0, 0, 0});
        g.cell.color0 = {0.6875f, 0.8125f, 0, 1};
        cells.push_back(g);
    }
    // 1, 3: color 1's, 0.1875 and 0.4375.
    {
        GeneratorCell g = generator_cell();
        g.gen({SL_TEXGEN_COLOR1, 0, 0, 0, 0, 0});
        g.cell.color1 = {0.1875f, 0.4375f, 0, 1};
        cells.push_back(g);
    }
    // 4, 2: color 0 through a matrix, its blue, 0.5625, and half its alpha, 0.3125.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_COLOR)).matrix(0, rows({0, 0, 1, 0}, {0, 0, 0, 0.5f}));
        g.cell.color0 = {0, 0, 0.5625f, 0.625f};
        cells.push_back(g);
    }
    // 4, 1: the normal; 0, 7: the binormal; 7, 0: the tangent, of a mesh with all three.
    for (uint8_t source : {SL_TEXGEN_FROM_NORMAL, SL_TEXGEN_FROM_BINORMAL, SL_TEXGEN_FROM_TANGENT}) {
        GeneratorCell g = generator_cell();
        g.gen(from(source));
        g.vectors = true;
        const float vectors[3][3] = {{0.5625f, 0.1875f, 0}, {0.0625f, 0.9375f, 0}, {0.9375f, 0.0625f, 0}};
        for (int k = 0; k < 3; ++k) {
            g.normal[k] = vectors[0][k];
            g.binormal[k] = vectors[1][k];
            g.tangent[k] = vectors[2][k];
        }
        cells.push_back(g);
    }
    // 2, 3: coordinates 0 of 3 and 4 with a q of 0, normalized to 0.6, 0.8 and 0, then halved by the post matrix.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0, 1, 1, 1)).matrix(0, rows({1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 0, 0}));
        g.matrix(SL_COMBINER_MAX_TEXGENS, rows({0.5f, 0, 0, 0}, {0, 0.5f, 0, 0}));
        g.cell.uv0[0] = 3;
        g.cell.uv0[1] = 4;
        cells.push_back(g);
    }
    // 7, 6: coordinates 0 of 0.5 and 0.5 moved by the post matrix alone.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0)).matrix(SL_COMBINER_MAX_TEXGENS, translate(0.4375f, 0.3125f));
        g.cell.uv0[0] = g.cell.uv0[1] = 0.5f;
        cells.push_back(g);
    }
    // 0, 4: texture coordinates 5, which the mesh lacks, read 0, then moved.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0 + 5)).matrix(0, translate(0.5f * e, 4.5f * e));
        cells.push_back(g);
    }
    // 0, 0: the stage reads coordinates 1, past the one generator, which read 0, not the mesh's.
    {
        GeneratorCell g = generator_cell(1);
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0));
        g.cell.uv1[0] = g.cell.uv1[1] = 4.5f * e;
        cells.push_back(g);
    }
    // In order, so each takes over the uniforms the last pushed: 3, 6: a frame mesh, which blends its vertices,
    // generating from coordinates 1; 6, 1: a frame mesh without generators; 5, 5: a mesh with them; 6, 4: a frame
    // mesh with them again.
    {
        GeneratorCell g = generator_cell();
        g.gen(from(texcoord1)).matrix(0, translate(2 * e, -e));
        g.cell.uv1[0] = 1.5f * e;
        g.cell.uv1[1] = 7.5f * e;
        g.frame_mesh = true;
        cells.push_back(g);
    }
    {
        GeneratorCell g = generator_cell();
        g.cell.uv0[0] = 6.5f * e;
        g.cell.uv0[1] = 1.5f * e;
        g.frame_mesh = true;
        cells.push_back(g);
    }
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0)).matrix(0, translate(e, e));
        g.cell.uv0[0] = g.cell.uv0[1] = 4.5f * e;
        cells.push_back(g);
    }
    {
        GeneratorCell g = generator_cell();
        g.gen(from(SL_TEXGEN_FROM_TEXCOORD0)).matrix(0, translate(-e, 4 * e));
        g.cell.uv0[0] = 7.5f * e;
        g.cell.uv0[1] = 0.5f * e;
        g.frame_mesh = true;
        cells.push_back(g);
    }

    std::vector<sl_mesh> meshes(cells.size(), sl_mesh{0});
    std::vector<sl_material> materials;
    for (size_t i = 0; i < cells.size(); ++i) {
        if (!cells[i].frame_mesh)
            meshes[i] = generator_mesh(static_cast<int>(i), cells[i], nullptr);
        materials.push_back(combiner_material(cells[i].cell));
    }
    const std::vector<uint8_t> texels = grid_texels();
    const sl_texture_binding grid = bind(texture(8, 8, SL_TEXTURE_RGBA8, texels.data()));
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < cells.size(); ++i) {
            const GeneratorCell& g = cells[i];
            sl_xform xforms[2 * SL_COMBINER_MAX_TEXGENS] = {};
            uint32_t count = 0;
            for (uint32_t entry = 0; entry < 2 * SL_COMBINER_MAX_TEXGENS; ++entry)
                if (g.matrix_mask & (1u << entry)) {
                    xforms[entry] = sl_xform_set(f, 0, &g.matrices[entry], SL_XFORM_LERP);
                    REQUIRE(xforms[entry].id != 0);
                    count = entry + 1;
                }
            sl_draw_desc d{};
            d.mesh = g.frame_mesh ? generator_mesh(static_cast<int>(i), g, f) : meshes[i];
            d.material = materials[i];
            d.color = white;
            d.textures = &grid;
            d.texture_count = 1;
            d.combiner_params = &g.cell.params;
            d.texture_xforms = count ? xforms : nullptr;
            d.texture_xform_count = count;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
    });
}

namespace {

const sl_vertex_attribute uncolored_attributes[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},   {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 44},
    {SL_VERTEX_TEXCOORD1, SL_VERTEX_FLOAT2, 52}, {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, 60},
    {SL_VERTEX_BINORMAL, SL_VERTEX_FLOAT3, 72},  {SL_VERTEX_TANGENT, SL_VERTEX_FLOAT3, 84},
};

// A light of a lighting cell: where it is from the cell's middle, its rotation's columns and its values.
struct CellLight {
    float offset[3];
    float axes[3][3]; // x, y and z
    uint8_t color[4];
    float angle[3], distance[3];
};

// A cell whose one stage shows a rasterized color, or texture 0 when it generates coordinates, with a normal, a
// binormal and a tangent, the draw's lights, and whether its square has colors or is turned half a turn about z by
// its transform.
struct LightingCell {
    GeneratorCell g;
    CellLight lights[SL_COMBINER_MAX_LIGHTS];
    uint32_t light_count = 0;
    uint32_t light_mask = 0; // entries without a bit are the zero handle
    bool colored = true;
    bool turned = false;

    LightingCell& light(uint32_t entry, const float (&offset)[3], const uint8_t (&color)[4],
                        const float (&angle)[3] = {1, 0, 0}, const float (&distance)[3] = {1, 0, 0},
                        const float (&z_axis)[3] = {0, 0, 1}) {
        CellLight& l = lights[entry];
        for (int k = 0; k < 3; ++k) {
            l.offset[k] = offset[k];
            l.angle[k] = angle[k];
            l.distance[k] = distance[k];
            l.axes[0][k] = k == 0 ? 1.0f : 0.0f;
            l.axes[2][k] = z_axis[k];
        }
        // y = z x x, which with these axes keeps the rotation a rotation.
        l.axes[1][0] = z_axis[1] * l.axes[0][2] - z_axis[2] * l.axes[0][1];
        l.axes[1][1] = z_axis[2] * l.axes[0][0] - z_axis[0] * l.axes[0][2];
        l.axes[1][2] = z_axis[0] * l.axes[0][1] - z_axis[1] * l.axes[0][0];
        for (int k = 0; k < 4; ++k)
            l.color[k] = color[k];
        light_count = entry + 1 > light_count ? entry + 1 : light_count;
        light_mask |= 1u << entry;
        return *this;
    }
};

void set(uint8_t (&out)[4], int r, int g, int b, int a) {
    out[0] = static_cast<uint8_t>(r);
    out[1] = static_cast<uint8_t>(g);
    out[2] = static_cast<uint8_t>(b);
    out[3] = static_cast<uint8_t>(a);
}

// A lighting channel's settings: sl_combiner_lighting in order.
sl_combiner_lighting lighting(uint8_t lit, uint8_t material_source, uint8_t ambient_source = SL_CHANNEL_FROM_REGISTER,
                              uint8_t lights = 0, uint8_t diffuse = SL_DIFFUSE_NONE,
                              uint8_t attenuation = SL_ATTENUATION_NONE) {
    return {lit, material_source, ambient_source, lights, diffuse, attenuation};
}

// A cell showing rasterized color `channel` from `channel_count` lighting channels, alpha 0's alpha unlit at 255.
LightingCell lighting_cell(uint8_t channel_count, uint8_t channel = SL_COLOR0A0) {
    sl_combiner_stage s = stage(unit(SL_CC_ZERO, SL_CC_ZERO, SL_CC_ZERO, SL_CC_RASC),
                                unit(SL_CA_ZERO, SL_CA_ZERO, SL_CA_ZERO, SL_CA_RASA));
    s.channel = channel;
    LightingCell l;
    l.g.cell = cell(s);
    l.g.vectors = true;
    l.g.normal[2] = 1.0f;
    sl_combiner_desc& c = l.g.cell.combiner;
    c.channel_count = channel_count;
    c.lighting[2] = lighting(0, SL_CHANNEL_FROM_REGISTER);
    set(l.g.cell.params.material[0], 0, 0, 0, 255);
    return l;
}

// Cell i's middle in clip space.
float middle_x(int index) { return clip_x(static_cast<float>(index % 8 * 20 + 10)); }
float middle_y(int index) { return clip_y(static_cast<float>(index / 8 * 20 + 10)); }

// Cell i's square: at its place, or around the origin for a turned cell's transform to move.
sl_mesh lighting_mesh(int index, const LightingCell& l) {
    const Cell& c = l.g.cell;
    const GeneratorCell& g = l.g;
    const float x = static_cast<float>(index % 8 * 20 + 2), y = static_cast<float>(index / 8 * 20 + 2);
    float x0 = clip_x(x), x1 = clip_x(x + 16), y0 = clip_y(y + 16), y1 = clip_y(y), z = 0.5f;
    if (l.turned) {
        x0 -= middle_x(index);
        x1 -= middle_x(index);
        y0 -= middle_y(index);
        y1 -= middle_y(index);
        z = 0.0f;
    }
    const auto vertex = [&](float vx, float vy) {
        return GeneratorVertex{vx,
                               vy,
                               z,
                               c.color0,
                               c.color1,
                               c.uv0[0],
                               c.uv0[1],
                               c.uv1[0],
                               c.uv1[1],
                               {g.normal[0], g.normal[1], g.normal[2]},
                               {g.binormal[0], g.binormal[1], g.binormal[2]},
                               {g.tangent[0], g.tangent[1], g.tangent[2]}};
    };
    const GeneratorVertex vertices[] = {vertex(x0, y0), vertex(x1, y0), vertex(x1, y1), vertex(x0, y1)};
    const uint16_t indices[] = {0, 1, 2, 0, 2, 3};
    sl_mesh_desc desc{};
    desc.vertex_count = 4;
    desc.vertex_stride = sizeof(GeneratorVertex);
    desc.attributes = l.colored ? generator_attributes : uncolored_attributes;
    desc.attribute_count = l.colored ? 8 : 6;
    desc.index_count = 6;
    desc.index_format = SL_INDEX_U16;
    desc.vertices = vertices;
    desc.indices = indices;
    const sl_mesh m = sl_mesh_create(&desc);
    REQUIRE(m.id != 0);
    return m;
}

} // namespace

// Lighting channels (sl_combiner_lighting) and the frame's lights, each cell a flat square whose vertices all light
// the same, so every pixel is the channel's result: the comment gives it. Squares have the normal 0, 0, 1 unless
// the comment says otherwise. A light far away along a direction lights the square from that direction alone.
SCENE(combiner_lighting, 0) {
    constexpr float far = 100000.0f;
    std::vector<LightingCell> cells;
    // 200, 100, 50, 255: no channels, the vertex's color, whatever channel 0 says.
    {
        LightingCell l = lighting_cell(0);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER);
        l.g.cell.color0 = bytes(200, 100, 50, 255);
        cells.push_back(l);
    }
    // 200, 150, 100, 50: unlit, the material register.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(0, SL_CHANNEL_FROM_REGISTER);
        set(l.g.cell.params.material[0], 200, 150, 100, 50);
        cells.push_back(l);
    }
    // 40, 80, 120, 160: unlit, the vertex's color.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(0, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.combiner.lighting[2] = lighting(0, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.color0 = bytes(40, 80, 120, 160);
        cells.push_back(l);
    }
    // 128, 63, 255, 0: lit by the ambient register 128, 64, 255, 0 alone, the material 255: 255 * (l + l / 128)
    // / 256, rounded down.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER);
        l.g.cell.combiner.lighting[2] = lighting(1, SL_CHANNEL_FROM_REGISTER);
        set(l.g.cell.params.ambient[0], 128, 64, 255, 0);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 50, 100, 25, 128: the vertex's 128s as the ambient color, the material 100, 200, 50, 255.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.combiner.lighting[2] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.color0 = bytes(128, 128, 128, 128);
        set(l.g.cell.params.material[0], 100, 200, 50, 255);
        cells.push_back(l);
    }
    // 119, 69, 44, 220: the ambient 20s plus a light of 100, 50, 25, 200 that neither angle nor distance scale.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1);
        l.g.cell.combiner.lighting[2] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1);
        l.light(0, {0, 0, 1}, {100, 50, 25, 200});
        set(l.g.cell.params.ambient[0], 20, 20, 20, 20);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // The ambient 10s, or 200s, the material 255s and a light of 201, 101, 51 straight ahead, by the cosine to the
    // normal: 170, 89, 49, 255 at 0.8 to a normal of 0, 0.6, 0.8; 38, 118, 159, 255 at -0.8 to its opposite; and
    // 200, 200, 200, 255 clamped to 0 there.
    for (int n = 0; n < 3; ++n) {
        LightingCell l = lighting_cell(1);
        const auto diffuse = static_cast<uint8_t>(n == 1 ? SL_DIFFUSE_SIGN : SL_DIFFUSE_CLAMP);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1, diffuse);
        l.light(0, {0, 0, far}, {201, 101, 51, 255});
        const float sign = n == 0 ? 1.0f : -1.0f;
        l.g.normal[1] = 0.6f * sign;
        l.g.normal[2] = 0.8f * sign;
        const int ambient = n == 0 ? 10 : 200;
        set(l.g.cell.params.ambient[0], ambient, ambient, ambient, ambient);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 84, 46, 28, 255: a spot light of 201, 101, 51 1000 ahead, pointing back: 0.25 + 0.5 cos with a cosine of 1,
    // over 0.000002 d^2, 2, plus the ambient 10s.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] =
            lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1, SL_DIFFUSE_NONE, SL_ATTENUATION_SPOT);
        l.light(0, {0, 0, 1000}, {201, 101, 51, 255}, {0.25f, 0.5f, 0}, {0, 0, 0.000002f});
        set(l.g.cell.params.ambient[0], 10, 10, 10, 10);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 138, 73, 41, 255: a specular light of 201, 101, 51 whose half-angle, its z axis, is 0, 0.6, 0.8: the square
    // of the cosine 0.8 to the normal, 0.64, plus the ambient 10s.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1,
                                                 SL_DIFFUSE_NONE, SL_ATTENUATION_SPECULAR);
        l.light(0, {0, 0, 10}, {201, 101, 51, 255}, {0, 0, 1}, {1, 0, 0}, {0, 0.6f, 0.8f});
        set(l.g.cell.params.ambient[0], 10, 10, 10, 10);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 104, 104, 54, 255: lights 0 and 2, 100, 0, 0 and 0, 100, 50, summed with the ambient 5s; light 1 is the zero
    // handle and light 3 past the draw's, which the channel names too.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 0xF);
        l.light(0, {0, 0, 1}, {100, 0, 0, 0}).light(2, {0, 0, 1}, {0, 100, 50, 0});
        set(l.g.cell.params.ambient[0], 5, 5, 5, 5);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 30, 60, 90, 240: color 1 of two channels, the vertex's color 1 lit by the ambient 128s, its alpha unlit.
    // 0, 0, 0, 0: the same of one channel, which is zero.
    for (int count : {2, 1}) {
        LightingCell l = lighting_cell(static_cast<uint8_t>(count), SL_COLOR1A1);
        l.g.cell.combiner.lighting[1] = lighting(1, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.combiner.lighting[3] = lighting(0, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.color1 = bytes(60, 120, 180, 240);
        set(l.g.cell.params.ambient[1], 128, 128, 128, 128);
        cells.push_back(l);
    }
    // 255, 255, 255, 255: unlit from the vertex's color, of a square without colors, which reads white.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] = lighting(0, SL_CHANNEL_FROM_VERTEX);
        l.g.cell.combiner.lighting[2] = lighting(0, SL_CHANNEL_FROM_VERTEX);
        l.colored = false;
        cells.push_back(l);
    }
    // 198, 103, 56, 255: a square turned half a turn about z by its transform, which turns its normal 0, -0.6, 0.8
    // to 0, 0.6, 0.8, lit by 201, 101, 51 from far along 0, 0.28, 0.96, at the cosine 0.936, plus the ambient 10s.
    {
        LightingCell l = lighting_cell(1);
        l.g.cell.combiner.lighting[0] =
            lighting(1, SL_CHANNEL_FROM_REGISTER, SL_CHANNEL_FROM_REGISTER, 1, SL_DIFFUSE_CLAMP);
        l.light(0, {0, 0.28f * far, 0.96f * far}, {201, 101, 51, 255});
        l.g.normal[1] = -0.6f;
        l.g.normal[2] = 0.8f;
        l.turned = true;
        set(l.g.cell.params.ambient[0], 10, 10, 10, 10);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 80, 176, 100, 255: texel 2, 5 of the grid texture, at a color generator's coordinates from channel 0 lit by
    // the ambient 80, 176, 79 and 176 after the material's 255s, not the vertex's black.
    {
        LightingCell l = lighting_cell(1);
        l.g = generator_cell();
        l.g.vectors = true;
        l.g.normal[2] = 1.0f;
        l.g.gen({SL_TEXGEN_COLOR0, 0, 0, 0, 0, 0});
        sl_combiner_desc& c = l.g.cell.combiner;
        c.channel_count = 1;
        c.lighting[0] = lighting(1, SL_CHANNEL_FROM_REGISTER);
        l.g.cell.color0 = bytes(0, 0, 0, 255);
        set(l.g.cell.params.ambient[0], 80, 176, 0, 0);
        set(l.g.cell.params.material[0], 255, 255, 255, 255);
        cells.push_back(l);
    }
    // 144, 144, 100, 255: texel 4, 4, an emboss generator moving coordinates 0 of 2.5 and 5.5 texels along the
    // direction to a light far ahead, 0, 0, 1, by its dot products with the tangent 0, 0, 0.25 and the binormal 0,
    // 0, -0.125: 2 texels and -1.
    {
        LightingCell l;
        l.g = generator_cell(1);
        l.g.vectors = true;
        l.g.gen(from(SL_TEXGEN_FROM_TEXCOORD0)).gen({SL_TEXGEN_EMBOSS, 0, 0, 0, 0, 0});
        l.g.tangent[2] = 0.25f;
        l.g.binormal[2] = -0.125f;
        l.g.cell.uv0[0] = 2.5f / 8.0f;
        l.g.cell.uv0[1] = 5.5f / 8.0f;
        l.light(0, {0, 0, far}, {0, 0, 0, 0});
        cells.push_back(l);
    }

    std::vector<sl_mesh> meshes;
    std::vector<sl_material> materials;
    for (size_t i = 0; i < cells.size(); ++i) {
        meshes.push_back(lighting_mesh(static_cast<int>(i), cells[i]));
        materials.push_back(combiner_material(cells[i].g.cell));
    }
    const std::vector<uint8_t> texels = grid_texels();
    const sl_texture_binding grid = bind(texture(8, 8, SL_TEXTURE_RGBA8, texels.data()));
    frame([&](sl_frame* f) {
        const sl_view_desc desc = view(bytes(51, 77, 102, 255));
        const sl_view v = sl_frame_view(f, &desc);
        for (size_t i = 0; i < cells.size(); ++i) {
            const LightingCell& l = cells[i];
            const int index = static_cast<int>(i);
            sl_light lights[SL_COMBINER_MAX_LIGHTS] = {};
            for (uint32_t entry = 0; entry < l.light_count; ++entry) {
                if (!(l.light_mask & (1u << entry)))
                    continue;
                const CellLight& c = l.lights[entry];
                const float origin[3] = {middle_x(index), middle_y(index), 0.5f};
                sl_mat34 world;
                for (int row = 0; row < 3; ++row) {
                    for (int col = 0; col < 3; ++col)
                        world.m[row][col] = c.axes[col][row];
                    world.m[row][3] = origin[row] + c.offset[row];
                }
                sl_light_desc ld{};
                ld.xform = sl_xform_set(f, 0, &world, 0);
                for (int k = 0; k < 4; ++k)
                    ld.color[k] = c.color[k];
                for (int k = 0; k < 3; ++k) {
                    ld.angle_attenuation[k] = c.angle[k];
                    ld.distance_attenuation[k] = c.distance[k];
                }
                lights[entry] = sl_frame_light(f, &ld);
                REQUIRE(lights[entry].id != 0);
            }
            sl_xform turn{0};
            if (l.turned) {
                const sl_mat34 m = {{{-1, 0, 0, middle_x(index)}, {0, -1, 0, middle_y(index)}, {0, 0, 1, 0.5f}}};
                turn = sl_xform_set(f, 0, &m, 0);
            }
            sl_draw_desc d{};
            d.mesh = meshes[i];
            d.material = materials[i];
            d.color = white;
            d.xforms = turn.id ? &turn : nullptr;
            d.xform_count = turn.id ? 1 : 0;
            d.textures = &grid;
            d.texture_count = 1;
            d.combiner_params = &l.g.cell.params;
            d.lights = l.light_count ? lights : nullptr;
            d.light_count = l.light_count;
            REQUIRE_EQ(sl_frame_draw(f, v, &d), SL_OK);
        }
    });
}
