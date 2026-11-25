// SPDX-License-Identifier: GPL-3.0-or-later
// Classic materials' records for the lowering's tests (material_lowering and material_lowering_budget): hand-made
// records at each edge of what a record holds, drawn with every variant where the record's own edge is the variant, and
// seeded records of random words. The words are packed as gpu_sink.cpp's pack_combiner packs them, and a variant's
// inputs are worked out as its combiner_inputs does.
#pragma once

#include "render/material_lowering.hpp"

#include <algorithm>
#include <cstdint>
#include <initializer_list>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace sonar::render::test {

// ---- Words ----------------------------------------------------------------------------------------------------------

// A stage's color or alpha unit: its inputs a to d, operation, bias, scale, clamp and output register.
constexpr uint32_t unit(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t op = 0, uint32_t bias = 0,
                        uint32_t scale = 0, uint32_t clamp = 1, uint32_t dest = 0) {
    return a | b << 4 | c << 8 | d << 12 | op << 16 | bias << 20 | scale << 22 | clamp << 24 | dest << 25;
}
// A stage's map (255: none), coordinate set, rasterized channel (4: color 0, 5: color 1, 7: bump, 8: bump
// normalized, 15: zero), konst selections and swap tables.
constexpr uint32_t misc(uint32_t texture, uint32_t texcoord, uint32_t channel, uint32_t konst_color = 0,
                        uint32_t konst_alpha = 0, uint32_t ras_swap = 0, uint32_t tex_swap = 0) {
    return texture | texcoord << 8 | channel << 12 | konst_color << 16 | konst_alpha << 21 | ras_swap << 26 |
           tex_swap << 28;
}
// A stage's use of an indirect lookup.
constexpr uint32_t indirect_use(uint32_t lookup, uint32_t format = 0, uint32_t bias = 0, uint32_t bump_alpha = 0,
                                uint32_t matrix = 0, uint32_t wrap_s = 0, uint32_t wrap_t = 0, uint32_t add_prev = 0) {
    return lookup | format << 2 | bias << 4 | bump_alpha << 7 | matrix << 9 | wrap_s << 13 | wrap_t << 16 |
           add_prev << 19;
}
// No indirect offset: matrix 0, no wrap and no add.
constexpr uint32_t no_indirect = 0;
// An indirect lookup's map, coordinate set and scales.
constexpr uint32_t indirect(uint32_t texture, uint32_t texcoord, uint32_t scale_s = 0, uint32_t scale_t = 0) {
    return texture | texcoord << 4 | scale_s << 8 | scale_t << 12;
}
// A generator: type 0 matrix, 1 emboss, 2 and 3 colors; its source, and its flags; an emboss's light.
constexpr uint32_t texgen(uint32_t type, uint32_t source, uint32_t projected = 0, uint32_t abc1 = 0,
                          uint32_t normalize = 0, uint32_t light = 0) {
    return type | source << 2 | projected << 6 | abc1 << 7 | normalize << 8 | light << 9;
}
// A channel: lit, the material's and the ambient's sources, the diffuse and attenuation functions, its lights.
constexpr uint32_t channel(uint32_t lit, uint32_t material_source, uint32_t ambient_source, uint32_t diffuse,
                           uint32_t attenuation, uint32_t lights) {
    return lit | material_source << 1 | ambient_source << 2 | diffuse << 3 | attenuation << 5 | lights << 8;
}
// The alpha test's bits a material fixes: two compares (0 never, 7 always), the operation (AND, OR, XOR, XNOR), on.
constexpr uint32_t alpha_test(uint32_t comp0, uint32_t comp1, uint32_t op) {
    return comp0 | comp1 << 3 | op << 6 | 1u << 24;
}
// The fog's bits a material fixes: its kind (0-7, bit 3 orthographic), the range, the output (2: RGBA6 dithered)
// and the write (0 the value, 1 zero, 2 255, 3 inverted).
constexpr uint32_t fog(uint32_t kind, uint32_t range = 0, uint32_t output = 0, uint32_t write = 0) {
    return kind | range << 4 | output << 8 | write << 13;
}
// Each swap table's channels, two bits a channel, eight bits a table.
constexpr uint32_t identity_swap = 0xE4E4E4E4u;

// ---- Records --------------------------------------------------------------------------------------------------------

struct Stage {
    uint32_t color, alpha, misc, indirect;
};

inline void set_stages(Specialization* s, std::initializer_list<Stage> stages) {
    uint32_t i = 0;
    for (const Stage& st : stages) {
        s->constants[special_stages + 4 * i] = st.color;
        s->constants[special_stages + 4 * i + 1] = st.alpha;
        s->constants[special_stages + 4 * i + 2] = st.misc;
        s->constants[special_stages + 4 * i + 3] = st.indirect;
        ++i;
    }
    s->constants[special_stage_count] = i;
}

// One stage modulating map 0 at coordinate set 0 by color 0.
inline Specialization modulated() {
    Specialization s{};
    s.constants[special_flags] = 1;
    s.constants[special_swap] = identity_swap;
    set_stages(&s, {{unit(15, 8, 10, 15), unit(7, 4, 5, 7), misc(0, 0, 4), no_indirect}});
    return s;
}

// What a record's variants draw: a mesh, skinned, blended, particles, a point list, a blended point list.
enum class Draw : uint8_t { mesh, skinned, blended, particles, points, blended_points };
constexpr uint32_t draw_count = 6;
// Every uv, both colors and every vector.
constexpr uint16_t full_layout = 0x1FFF;

// The fragment's inputs for a layout, as combiner_inputs works them out.
inline uint32_t inputs_for(uint16_t vertex_inputs, const Specialization& s, bool particles) {
    const uint32_t texgens = std::min(s.texgen_count, uint32_t{SL_COMBINER_MAX_TEXGENS});
    const uint32_t channels = std::min(s.channel_count, 2u);
    const bool generated = (texgens != 0 || channels != 0) && !particles;
    uint32_t inputs = (uint32_t{vertex_inputs} >> 8) & 3u;
    if (generated && channels != 0) {
        inputs = channels == 2 ? 3u : 1u;
    }
    if (generated && texgens != 0) {
        inputs |= ((1u << texgens) - 1u) << 2 | (s.projected & ((1u << texgens) - 1u)) << 10;
    } else {
        inputs |= (uint32_t{vertex_inputs} & 0xFFu) << 2;
    }
    return inputs;
}

inline ShaderVariant variant_of(const Specialization& s, uint16_t layout, uint8_t combiner, bool motion,
                                bool depth_color, Draw draw) {
    ShaderVariant v{};
    v.vertex_inputs = layout;
    v.combiner = combiner;
    v.motion = motion;
    v.depth_color = depth_color;
    v.particles = draw == Draw::particles;
    v.skinned = draw == Draw::skinned;
    v.blended = draw == Draw::blended || draw == Draw::blended_points;
    v.points = draw == Draw::points || draw == Draw::blended_points;
    v.inputs = inputs_for(layout, s, v.particles);
    return v;
}

// Every variant a record may be drawn with on one layout: 3 combiners, motion, depth color and 6 draws.
inline std::vector<ShaderVariant> every_variant(const Specialization& s, uint16_t layout) {
    std::vector<ShaderVariant> out;
    for (uint8_t combiner = 1; combiner <= 3; ++combiner) {
        for (uint32_t bits = 0; bits < 4; ++bits) {
            for (uint32_t d = 0; d < draw_count; ++d) {
                out.push_back(variant_of(s, layout, combiner, (bits & 1) != 0, (bits & 2) != 0, static_cast<Draw>(d)));
            }
        }
    }
    return out;
}

struct Lowered {
    std::string name;
    Specialization special;
    ShaderVariant variant;
};

// Every feature at once: 16 stages over every input, operation, compare, konst, swap and indirect use; 4 indirect
// lookups; the alpha test, the cutoff, the constant alpha, the dither, a depth texture and ranged fog; 8 generators of
// every type, projected and normalized; both channels lit by 8 lights each.
inline Specialization rich() {
    Specialization s{};
    s.constants[special_flags] = 1 | 2 | 4;
    s.constants[special_swap] = 0x1BAA40E4u;
    s.constants[special_alpha_test] = alpha_test(1, 6, 1);
    s.constants[special_fog] = fog(5, 1, 2, 0);
    s.constants[special_indirect_count] = 4;
    s.constants[special_depth_texture] = 1 | 2 << 2;
    s.constants[special_indirects + 0] = indirect(4, 0, 1, 2);
    s.constants[special_indirects + 1] = indirect(5, 3, 0, 0);
    s.constants[special_indirects + 2] = indirect(6, 7, 3, 1);
    s.constants[special_indirects + 3] = indirect(7, 2, 2, 4);
    std::vector<Stage> stages;
    for (uint32_t i = 0; i < SL_COMBINER_MAX_STAGES; ++i) {
        const uint32_t cop = i < 8 ? i % 2 : 8 + (i - 8);        // add, sub, then every compare
        const uint32_t aop = i < 8 ? (i + 1) % 2 : 15 - (i - 8); // the compares the other way round
        const Stage st{
            unit(i % 16, (i + 5) % 16, (i + 9) % 16, (i + 13) % 16, cop, i % 3, i % 4, i % 2, i % 4),
            unit(i % 8, (i + 3) % 8, (i + 5) % 8, (i + 6) % 8, aop, (i + 1) % 3, (i + 2) % 4, (i + 1) % 2, (i + 1) % 4),
            misc(i % 9 == 8 ? 255 : i % 8, i % 8,
                 i % 3 == 0   ? 4
                 : i % 3 == 1 ? 5
                              : 7 + i % 2,
                 (i * 3) % 32, (i * 5) % 32, i % 4, (i + 1) % 4),
            indirect_use(i % 5 == 4 ? 3 : i % 4, i % 4, i % 8, i % 4, i % 12, i % 7, (i + 3) % 7, i % 2)};
        stages.push_back(st);
    }
    for (uint32_t i = 0; i < stages.size(); ++i) {
        s.constants[special_stages + 4 * i] = stages[i].color;
        s.constants[special_stages + 4 * i + 1] = stages[i].alpha;
        s.constants[special_stages + 4 * i + 2] = stages[i].misc;
        s.constants[special_stages + 4 * i + 3] = stages[i].indirect;
    }
    s.constants[special_stage_count] = SL_COMBINER_MAX_STAGES;
    s.texgen_count = 8;
    s.texgens[0] = texgen(0, 5, 1, 1, 1);
    s.texgens[1] = texgen(1, 0, 0, 0, 0, 3);
    s.texgens[2] = texgen(2, 0);
    s.texgens[3] = texgen(3, 0);
    s.texgens[4] = texgen(0, 0, 1, 1, 0);
    s.texgens[5] = texgen(0, 1, 0, 0, 1);
    s.texgens[6] = texgen(0, 12, 1, 0, 1);
    s.texgens[7] = texgen(1, 6, 0, 0, 0, 7);
    s.projected = 0x51u;
    s.channel_count = 2;
    s.channels[0] = channel(1, 1, 0, 2, 2, 0xFF);
    s.channels[1] = channel(1, 0, 1, 1, 1, 0xFF);
    s.channels[2] = channel(1, 1, 1, 2, 0, 0x0F);
    s.channels[3] = channel(1, 0, 0, 0, 2, 0xF0);
    return s;
}

// The hand-made edges, each drawn with the variants that reach it.
inline std::vector<Lowered> edges() {
    std::vector<Lowered> out;
    const auto add = [&out](std::string name, const Specialization& s, std::initializer_list<uint16_t> layouts,
                            bool every) {
        for (const uint16_t layout : layouts) {
            if (every) {
                for (const ShaderVariant& v : every_variant(s, layout)) {
                    out.push_back({name, s, v});
                }
            } else {
                out.push_back({name, s, variant_of(s, layout, combiner_plain, false, false, Draw::mesh)});
                out.push_back({name, s, variant_of(s, layout, combiner_early_depth, true, true, Draw::skinned)});
                ShaderVariant gradients = variant_of(s, layout, combiner_plain, false, false, Draw::mesh);
                gradients.gradients = true;
                out.push_back({name, s, gradients});
                ShaderVariant floats = variant_of(s, layout, combiner_early_depth, true, true, Draw::mesh);
                floats.floats = true;
                out.push_back({name, s, floats});
            }
        }
    };
    add("rich", rich(), {full_layout}, true);
    add("rich", rich(), {0, 0x0200, 0x0101}, false);
    add("empty", Specialization{}, {full_layout}, true);
    add("empty", Specialization{}, {0}, false);
    add("modulated", modulated(), {full_layout}, true);
    add("modulated", modulated(), {0}, false);

    // Eight generators of each type, from each source (an emboss's from each earlier generator, then from none); then
    // projected and normalized.
    for (uint32_t type = 0; type < 4; ++type) {
        for (const uint32_t base : {0u, 8u}) {
            Specialization s = modulated();
            s.texgen_count = 8;
            for (uint32_t n = 0; n < 8; ++n) {
                s.texgens[n] = texgen(type, (base + n) % 16, 0, n % 2, 0, n);
            }
            // Each stage reads the next coordinate set, so every generator is live.
            for (uint32_t n = 0; n < 8; ++n) {
                s.constants[special_stages + 4 * n] = unit(15, 8, 10, n == 0 ? 15 : 0);
                s.constants[special_stages + 4 * n + 1] = unit(7, 4, 5, n == 0 ? 7 : 0);
                s.constants[special_stages + 4 * n + 2] = misc(n, n, 4);
                s.constants[special_stages + 4 * n + 3] = no_indirect;
            }
            s.constants[special_stage_count] = 8;
            const std::string name = "texgens type " + std::to_string(type) + " from " + std::to_string(base);
            add(name, s, {full_layout, 0}, false);
            s.projected = 0xFF;
            for (uint32_t n = 0; n < 8; ++n) {
                s.texgens[n] |= texgen(0, 0, 1, 1, 1);
            }
            add(name + " projected", s, {full_layout}, false);
        }
    }
    // Channels: each diffuse and attenuation function, each source, with 8 lights and with none.
    for (uint32_t diffuse = 0; diffuse < 3; ++diffuse) {
        for (uint32_t attenuation = 0; attenuation < 3; ++attenuation) {
            for (const uint32_t lights : {0x00u, 0xFFu}) {
                Specialization s = modulated();
                set_stages(&s, {{unit(15, 10, 10, 15), unit(7, 5, 5, 7), misc(255, 0, 4), no_indirect},
                                {unit(15, 10, 10, 0), unit(7, 5, 5, 0), misc(255, 0, 5), no_indirect}});
                s.channel_count = 2;
                for (uint32_t c = 0; c < 4; ++c) {
                    s.channels[c] = channel(lights != 0 ? 1 : c % 2, c % 2, c / 2, diffuse, attenuation, lights);
                }
                add("channels diffuse " + std::to_string(diffuse) + " attenuation " + std::to_string(attenuation) +
                        (lights != 0 ? " lit" : " unlit"),
                    s, {full_layout, 0x0100, 0x0200, 0}, false);
            }
        }
    }
    // One lit channel, its alpha unlit.
    {
        Specialization s = modulated();
        s.channel_count = 1;
        s.channels[0] = channel(1, 1, 1, 1, 2, 0x81);
        add("one channel", s, {full_layout}, false);
    }
    // Four indirect lookups in every format, bias, bump alpha, matrix, wrap and add.
    for (uint32_t format = 0; format < 4; ++format) {
        Specialization s = modulated();
        s.constants[special_indirect_count] = 4;
        for (uint32_t j = 0; j < 4; ++j) {
            s.constants[special_indirects + j] = indirect(j + 4, j, j, 3 - j);
        }
        for (uint32_t i = 0; i < SL_COMBINER_MAX_STAGES; ++i) {
            s.constants[special_stages + 4 * i] = unit(15, 8, 10, i == 0 ? 15 : 0);
            s.constants[special_stages + 4 * i + 1] = unit(7, 4, 5, i == 0 ? 7 : 0);
            s.constants[special_stages + 4 * i + 2] = misc(i % 4, i % 8, i % 2 == 0 ? 7 : 8);
            s.constants[special_stages + 4 * i + 3] =
                indirect_use(i % 4, format, i % 8, i % 4, i % 12 + (i / 12) * 12, i % 7, (i + 2) % 7, (i / 2) % 2);
        }
        s.constants[special_stage_count] = SL_COMBINER_MAX_STAGES;
        add("indirect format " + std::to_string(format), s, {full_layout}, false);
    }
    // Every fog kind, orthographic or not, with the range and without.
    for (uint32_t kind = 0; kind < 16; ++kind) {
        for (uint32_t range = 0; range < 2; ++range) {
            Specialization s = modulated();
            s.constants[special_fog] = fog(kind, range);
            add("fog " + std::to_string(kind) + (range != 0 ? " ranged" : ""), s, {full_layout}, false);
        }
    }
    // Each output and write mode, the cutoff and the constant alpha.
    for (uint32_t output = 0; output < 4; ++output) {
        for (uint32_t write = 0; write < 4; ++write) {
            for (uint32_t flags = 1; flags < 8; flags += 2) {
                Specialization s = modulated();
                s.constants[special_flags] = flags;
                s.constants[special_fog] = fog(2, 0, output, write);
                add("output " + std::to_string(output) + " write " + std::to_string(write) + " flags " +
                        std::to_string(flags),
                    s, {full_layout}, false);
            }
        }
    }
    // Each depth texture mode and format.
    for (uint32_t mode = 0; mode < 4; ++mode) {
        for (uint32_t format = 0; format < 4; ++format) {
            Specialization s = modulated();
            s.constants[special_depth_texture] = mode | format << 2;
            add("depth texture " + std::to_string(mode) + " format " + std::to_string(format), s, {full_layout}, false);
        }
    }
    // Every alpha-test pair under every operation.
    for (uint32_t op = 0; op < 4; ++op) {
        for (uint32_t comp0 = 0; comp0 < 8; ++comp0) {
            for (uint32_t comp1 = 0; comp1 < 8; ++comp1) {
                Specialization s = modulated();
                s.constants[special_alpha_test] = alpha_test(comp0, comp1, op);
                out.push_back(
                    {"alpha test " + std::to_string(comp0) + " " + std::to_string(comp1) + " op " + std::to_string(op),
                     s, variant_of(s, full_layout, combiner_plain, false, false, Draw::mesh)});
            }
        }
    }
    return out;
}

// Records of random words, the counts too; each with a random variant on a random layout.
inline std::vector<Lowered> random_records(uint32_t count, uint32_t seed) {
    std::mt19937 random(seed);
    std::vector<Lowered> out;
    for (uint32_t r = 0; r < count; ++r) {
        Specialization s{};
        for (uint32_t& w : s.constants) {
            w = static_cast<uint32_t>(random());
        }
        s.constants[special_flags] |= 1;
        // A count past the limit is clamped, as a valid record's never is; most are in range.
        const bool wild = r % 4 == 3;
        s.constants[special_stage_count] =
            wild ? static_cast<uint32_t>(random()) : static_cast<uint32_t>(random() % 17);
        s.constants[special_indirect_count] =
            wild ? static_cast<uint32_t>(random()) : static_cast<uint32_t>(random() % 5);
        s.texgen_count = wild ? static_cast<uint32_t>(random()) : static_cast<uint32_t>(random() % 9);
        s.channel_count = wild ? static_cast<uint32_t>(random()) : static_cast<uint32_t>(random() % 3);
        s.projected = static_cast<uint32_t>(random());
        for (uint32_t& w : s.texgens) {
            w = static_cast<uint32_t>(random());
        }
        for (uint32_t& w : s.channels) {
            w = static_cast<uint32_t>(random());
        }
        const auto layout = static_cast<uint16_t>(random() & 0x1FFF);
        const auto combiner = static_cast<uint8_t>(1 + random() % 3);
        const uint32_t bits = static_cast<uint32_t>(random());
        const auto draw = static_cast<Draw>(random() % draw_count);
        out.push_back({"random " + std::to_string(r), s,
                       variant_of(s, layout, combiner, (bits & 1) != 0, (bits & 2) != 0, draw)});
    }
    return out;
}

// The corpus: the edges, then 64 random records.
inline std::vector<Lowered> corpus() {
    std::vector<Lowered> out = edges();
    std::vector<Lowered> more = random_records(64, 0x16C0u);
    out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
    return out;
}

} // namespace sonar::render::test
