// SPDX-License-Identifier: GPL-3.0-or-later
// GX's pixel state as core's (draw.hpp's Gx): the blend mode as a blend equation or as writes, the depth mode as
// core's depth flags and compare, and whether the alpha test keeps every fragment. The Ginja draw and the screen
// draws build their keys' blend, depth and alpha test with these.
#include "draw.hpp"

#include <sonar/fmt/gx/material.h>

#include <cstring>

namespace sonar::ninja {
namespace {

// GX's depth compares as core's, for those other than NEVER and ALWAYS.
constexpr uint8_t depth_compare_of[8] = {SL_DEPTH_NEVER,   SL_DEPTH_LESS,   SL_DEPTH_EQUAL,  SL_DEPTH_LEQUAL,
                                         SL_DEPTH_GREATER, SL_DEPTH_NEQUAL, SL_DEPTH_GEQUAL, SL_DEPTH_LEQUAL};

// A logic op as Dolphin draws it without logic ops (BlendingState::ApproximateLogicOpWithBlending), by GX's numbers:
// whether it blends, whether by subtraction, and GX's factors, for alpha too; the rest draw opaque, the combiner
// writing 0, 255 or its value inverted. Only CLEAR, COPY, NOOP, INV, INVCOPY and SET are exact.
struct LogicApproximation {
    bool blend, subtract;
    uint8_t src, dst;
};
constexpr LogicApproximation logic_approximation[16] = {
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // CLEAR (the combiner writes 0)
    {true, false, SL_GX_BL_COLOR, SL_GX_BL_ZERO},        // AND
    {true, true, SL_GX_BL_ONE, SL_GX_BL_INVCOLOR},       // REVAND
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // COPY
    {true, true, SL_GX_BL_COLOR, SL_GX_BL_ONE},          // INVAND
    {true, false, SL_GX_BL_ZERO, SL_GX_BL_ONE},          // NOOP
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // XOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ONE},      // OR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // NOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ZERO},     // EQUIV
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ZERO},     // INV (the combiner writes 255)
    {true, false, SL_GX_BL_ONE, SL_GX_BL_INVDSTALPHA},   // REVOR
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // INVCOPY (the combiner inverts)
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_ONE},      // INVOR
    {true, false, SL_GX_BL_INVCOLOR, SL_GX_BL_INVCOLOR}, // NAND
    {false, false, SL_GX_BL_ONE, SL_GX_BL_ZERO},         // SET (the combiner writes 255)
};

// Whether one comparison keeps, or drops, every alpha.
bool keeps_every(uint8_t compare, uint8_t reference) {
    return compare == SL_GX_ALWAYS || (compare == SL_GX_GEQUAL && reference == 0) ||
           (compare == SL_GX_LEQUAL && reference == 255);
}
bool drops_every(uint8_t compare, uint8_t reference) {
    return compare == SL_GX_NEVER || (compare == SL_GX_LESS && reference == 0) ||
           (compare == SL_GX_GREATER && reference == 255);
}

} // namespace

// The key's blend, writes and depth for GX's state: never when the depth test passes nothing, nothing when the draw
// changes nothing. logic: a logic op drawn as a blend close to it.
Outcome blend_depth(const Gx& gx, GinjaKey& k, bool& logic) {
    logic = false;
    bool keep = false;
    const auto custom = [&k](uint32_t s, uint32_t d, uint8_t op) {
        k.blend = SL_BLEND_CUSTOM;
        const uint8_t e[6] = {source_factor[s & 7], destination_factor[d & 7], op,
                              source_factor[s & 7], destination_factor[d & 7], op};
        std::memcpy(k.equation, e, sizeof k.equation);
    };
    if (gx.blend_mode == SL_GX_BM_BLEND) {
        if (gx.source == SL_GX_BL_ZERO && gx.destination == SL_GX_BL_ONE)
            keep = true;
        else
            custom(gx.source, gx.destination, SL_BLEND_OP_ADD);
    } else if (gx.blend_mode == SL_GX_BM_SUBTRACT) { // the destination minus the source, whatever the factors
        custom(SL_GX_BL_ONE, SL_GX_BL_ONE, SL_BLEND_OP_SUBTRACT);
    } else if (gx.blend_mode == SL_GX_BM_LOGIC) {
        const uint8_t op = gx.logic_op;
        if (op == SL_GX_LO_NOOP) {
            keep = true;
        } else {
            const LogicApproximation& l = logic_approximation[op];
            if (l.blend)
                custom(l.src, l.dst, l.subtract ? SL_BLEND_OP_SUBTRACT : SL_BLEND_OP_ADD);
            k.write = op == SL_GX_LO_CLEAR                       ? SL_COMBINER_WRITE_ZERO
                      : op == SL_GX_LO_SET || op == SL_GX_LO_INV ? SL_COMBINER_WRITE_ONES
                      : op == SL_GX_LO_INVCOPY                   ? SL_COMBINER_WRITE_INVERTED
                                                                 : SL_COMBINER_WRITE_VALUE;
            logic = l.blend && op != SL_GX_LO_INV;
        }
    }
    if (keep)
        k.flags |= SL_MATERIAL_NO_COLOR_WRITE | SL_MATERIAL_NO_ALPHA_WRITE;
    if (!gx.depth_test)
        k.flags |= SL_MATERIAL_NO_DEPTH_TEST | SL_MATERIAL_NO_DEPTH_WRITE;
    else if (gx.depth_compare == SL_GX_NEVER)
        return Outcome::never;
    else if (gx.depth_compare == SL_GX_ALWAYS)
        k.flags |= SL_MATERIAL_NO_DEPTH_TEST;
    else
        k.depth_compare = depth_compare_of[gx.depth_compare & 7];
    if (!gx.depth_write)
        k.flags |= SL_MATERIAL_NO_DEPTH_WRITE;
    if (keep && (k.flags & SL_MATERIAL_NO_DEPTH_WRITE))
        return Outcome::nothing;
    return Outcome::draws;
}

// Whether GX's alpha test keeps every fragment.
bool keeps_all_alpha(const Gx& gx) {
    const bool a0 = keeps_every(gx.alpha_compare[0], gx.alpha_reference[0]);
    const bool a1 = keeps_every(gx.alpha_compare[1], gx.alpha_reference[1]);
    const bool n0 = drops_every(gx.alpha_compare[0], gx.alpha_reference[0]);
    const bool n1 = drops_every(gx.alpha_compare[1], gx.alpha_reference[1]);
    switch (gx.alpha_op) {
    case SL_GX_AOP_AND: return a0 && a1;
    case SL_GX_AOP_OR: return a0 || a1;
    case SL_GX_AOP_XOR: return (a0 && n1) || (n0 && a1);
    default: return (a0 && a1) || (n0 && n1);
    }
}

} // namespace sonar::ninja
