// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's replay (replay.hpp): each operation as its handler in the Animal Crossing decompilation's emu64.c runs it,
// with seg2k0 and the matrix helpers from emu64_utility.c.
#include "replay.hpp"

#include "combine.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using namespace sonar;
using namespace sonar::emu64;

// gbi.h's command bytes the replay tells apart.
constexpr uint8_t G_SETTEXEDGEALPHA = 0xCE, G_SETCOMBINE_NOTEV = 0xCF, G_SETCOMBINE_TEV = 0xD0;
constexpr uint8_t G_SETTILE_DOLPHIN = 0xD2, G_SPECIAL_1 = 0xD5, G_TEXTURE = 0xD7, G_GEOMETRYMODE = 0xD9;
constexpr uint8_t G_MOVEWORD = 0xDB, G_MOVEMEM = 0xDC, G_RDPHALF_1 = 0xE1, G_SETOTHERMODE_L = 0xE2;
constexpr uint8_t G_SETOTHERMODE_H = 0xE3, G_TEXRECT = 0xE4, G_SETSCISSOR = 0xED, G_RDPSETOTHERMODE = 0xEF;
constexpr uint8_t G_LOADTLUT = 0xF0, G_SETTILESIZE = 0xF2, G_LOADBLOCK = 0xF3, G_LOADTILE = 0xF4, G_SETTILE = 0xF5;
constexpr uint8_t G_SETFILLCOLOR = 0xF7, G_SETFOGCOLOR = 0xF8, G_SETBLENDCOLOR = 0xF9, G_SETPRIMCOLOR = 0xFA;
constexpr uint8_t G_SETENVCOLOR = 0xFB, G_SETCOMBINE = 0xFC, G_SETTIMG = 0xFD;
constexpr uint8_t G_BRANCH_Z = 0x04, G_QUAD = 0x07;
constexpr uint32_t G_MW_NUMLIGHT = 0x02, G_MW_SEGMENT = 0x06, G_MW_FOG = 0x08, G_MW_LIGHTCOL = 0x0a;
constexpr uint32_t G_MV_VIEWPORT = 8, G_MV_LIGHT = 10;
constexpr uint32_t G_MVO_LOOKATX = 0, G_MVO_LOOKATY = 24;
constexpr uint32_t G_MTX_LOAD = 0x02, G_MTX_PROJECTION = 0x04, G_MTX_PUSH = 0x01;
constexpr uint32_t G_SPECIAL_TA_MODE = 2;
constexpr uint16_t MTX_NONSHARED = 1;
constexpr uint32_t G_CULL_X_LESSTHAN = 0x100, G_CULL_X_GREATERTHAN = 0x200, G_CULL_Y_LESSTHAN = 0x400;
constexpr uint32_t G_CULL_Y_GREATERTHAN = 0x800, G_CULL_Z_LESSTHAN = 0x1000, G_CULL_Z_GREATERTHAN = 0x2000;
constexpr uintptr_t segment_begin = 0x03000000, segment_end = 0x10000000;
constexpr size_t vtx_size = 16;
constexpr size_t step_flush = 1u << 16; // pending steps that make a program's start work every entry out

uint8_t command_byte(const sl_emu64_gfx& gfx) { return static_cast<uint8_t>(gfx.w0 >> 24); }

// PSMTXConcat: a · b.
sl_mat34 concat(const sl_mat34& a, const sl_mat34& b) {
    sl_mat34 r;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] + a.m[i][1] * b.m[1][j] + a.m[i][2] * b.m[2][j];
            if (j == 3)
                r.m[i][j] += a.m[i][3];
        }
    }
    return r;
}

// PSMTXMultVec: m · (v, 1).
void mult_vec(const sl_mat34& m, float v[3]) {
    const float x = v[0], y = v[1], z = v[2];
    for (int i = 0; i < 3; ++i)
        v[i] = m.m[i][0] * x + m.m[i][1] * y + m.m[i][2] * z + m.m[i][3];
}

// GX's normal matrix: its 3x3.
void mult_normal(const sl_mat34& m, float v[3]) {
    const float x = v[0], y = v[1], z = v[2];
    for (int i = 0; i < 3; ++i)
        v[i] = m.m[i][0] * x + m.m[i][1] * y + m.m[i][2] * z;
}

// Decodes an N64 Mtx (8 words of integer parts, then 8 of fractions) directly into N64Mtx_to_DOLMtx's three rows.
void decode_n64_rows(const uint32_t words[16], float out[3][4]) {
    constexpr float inv65536 = 1.0f / 65536.0f;
    for (int i = 0; i < 4; ++i) {
        const uint32_t w0 = words[2 * i], f0 = words[8 + 2 * i];
        const uint32_t w1 = words[2 * i + 1], f1 = words[8 + 2 * i + 1];
        out[0][i] = static_cast<float>(static_cast<int16_t>(w0 >> 16)) + static_cast<float>(f0 >> 16) * inv65536;
        out[1][i] =
            static_cast<float>(static_cast<int16_t>(w0 & 0xFFFFu)) + static_cast<float>(f0 & 0xFFFFu) * inv65536;
        out[2][i] = static_cast<float>(static_cast<int16_t>(w1 >> 16)) + static_cast<float>(f1 >> 16) * inv65536;
    }
}

// guMtxXFM1F_dol2: a view-space point through the projection, as dl_G_CULLDL reads it.
void project(const float m[4][4], uint8_t type, const float p[3], float o[3]) {
    if (type == 0) { // GX_PERSPECTIVE
        const float s = -1.0f / p[2];
        o[0] = m[0][0] * p[0] * s - m[0][2];
        o[1] = m[1][1] * p[1] * s - m[1][2];
        o[2] = m[2][3] * s - m[2][2];
    } else {
        o[0] = m[0][0] * p[0] + m[0][3];
        o[1] = m[1][1] * p[1] + m[1][3];
        o[2] = m[2][2] * p[2] + m[2][3];
    }
}

// PowerPC's slw: a shift by its low 6 bits, 0 from 32 up.
uint32_t slw(uint32_t value, uint32_t shift) {
    shift &= 63;
    return shift >= 32 ? 0 : value << shift;
}

// dl_G_SETOTHERMODE_H and _L: data | (old & ((1 - (1 << len)) << sft) - 1).
uint32_t merge_othermode(uint32_t old, uint32_t w0, uint32_t data) {
    const uint32_t len = (w0 & 0xFF) + 1;
    const uint32_t sft = 32 - ((w0 >> 8) & 0xFF) - len;
    return data | (old & (slw(1u - slw(1, len), sft) - 1u));
}

} // namespace

namespace sonar::emu64 {

void bind_tiles(sl_emu64_textures* textures, const sl_emu64_draw_material& m, TileBindings& out) {
    out.count = 0;
    for (uint32_t n = 0; n < 8; ++n) {
        out.bindings[n] = sl_texture_binding{};
        if ((m.textures >> n & 1) == 0)
            continue;
        sl_emu64_bind_tile(textures, n, &out.bindings[n]);
        out.count = n + 1;
    }
}

void Visitor::instance(const Replay&, const Instance&) {}
void Visitor::cpu_draw(const Replay&, const CpuDraw&) {}
void Visitor::rect(const Replay&, const Rect&) {}
void Visitor::gx_list(const Replay&, const GxList&) {}
void Visitor::view(const Replay&) {}
void Visitor::owner(const Replay&, uint64_t) {}
void Visitor::part(const Replay&, uint32_t) {}
void Visitor::anchor(const Replay&, uint32_t) {}
float Visitor::cull_widening(const Replay&) { return 1.0f; }

Replay::Replay(sl_emu64_materials* materials, sl_emu64_textures* textures, ProgramCache& cache)
    : materials_(materials), textures_(textures), cache_(cache) {
    // GX's NONSHARED matrices, which emu64_init leaves as GX has them.
    nonshared_position_ = sl_mat34_identity();
    nonshared_normal_ = sl_mat34_identity();
    reset();
}

// emu64_init: bzero, then the identities it loads, and emu64_init2's viewport and scissor.
void Replay::reset() {
    std::memset(model_view_, 0, sizeof model_view_);
    std::memset(position_stack_, 0, sizeof position_stack_);
    model_view_[0] = sl_mat34_identity();
    position_stack_[0] = sl_mat34_identity();
    top_ = 0;
    std::memset(address_stack_, 0, sizeof address_stack_);
    nonshared_address_ = 0;
    position_mtx_ = sl_mat34_identity();
    position_identity_ = true;
    std::memset(&model_view_mtx_, 0, sizeof model_view_mtx_);
    std::memset(projection_mtx_, 0, sizeof projection_mtx_);
    for (int i = 0; i < 3; ++i) // PSMTXIdentity on the Mtx44: rows 0 to 2
        projection_mtx_[i][i] = 1.0f;
    near_ = far_ = 0.0f;
    projection_type_ = 0;
    std::memset(entries_, 0, sizeof entries_);
    std::memset(segments_, 0, sizeof segments_);
    rdp_half_1_ = 0;
    geometry_mode_ = othermode_high_ = othermode_low_ = 0;
    std::memset(lights_, 0, sizeof lights_);
    light_count_ = 0;
    viewport_ = Viewport{0.0f, 0.0f, 640.0f, 480.0f, 0.0f, 1.0f};
    scissor_ = Scissor{0, 0, 640, 480};
    std::memset(lists_, 0, sizeof lists_);
    level_ = 0;
    std::memset(&last_, 0, sizeof last_);
    counts_ = ReplayCounts{};
    pairs_.clear();
    steps_.clear();
    pair_ = 0;
}

sl_emu64_projection Replay::projection() const {
    sl_emu64_projection p;
    std::memcpy(p.mtx, projection_mtx_, sizeof p.mtx);
    p.nearz = near_;
    p.farz = far_;
    p.type = projection_type_;
    return p;
}

bool Replay::texgen() const { return (geometry_mode_ & texture_gen) != 0; }

// seg2k0, as the port has it.
uintptr_t Replay::seg2k0(uintptr_t address) {
    if (address >= segment_begin && address < segment_end)
        return segments_[(address >> 24) & 0xF] + (address & 0xFFFFFF);
    if (address < segment_begin)
        ++counts_.low_addresses;
    return address;
}

bool Replay::run(const sl_emu64_gfx* list, Visitor& visitor) {
    visitor_ = &visitor;
    operations_ = 0;
    const sl_emu64_gfx* at = list;
    bool ok = true;
    for (;;) {
        if (steps_.size() >= step_flush)
            flush();
        const Program* program = cache_.find(at, texgen());
        if (!program) {
            ok = false;
            break;
        }
        const Next next = run_program(*program, at);
        if (next != Next::next) {
            ok = next == Next::done;
            break;
        }
    }
    flush();
    visitor_ = nullptr;
    return ok;
}

// Works every entry out and empties the steps.
void Replay::flush() {
    for (Entry& e : entries_)
        work_out(e);
    steps_.clear();
    pairs_.clear();
    pair_ = 0;
}

Replay::Next Replay::pop_or_end(const sl_emu64_gfx*& at) {
    if (level_ <= 0)
        return Next::done;
    at = lists_[--level_];
    return Next::next;
}

Replay::Next Replay::run_program(const Program& p, const sl_emu64_gfx*& at) {
    // Every capture a model's joints read is taken before the model ends, so a snapshot left from another program
    // is never read.
    if (snapshots_.size() < p.captures.size() && !snapshots_.resize(p.captures.size()))
        return Next::failed;
    const Vector<uint32_t>& order = p.capture_order;
    const size_t order_size = order.size();
    const size_t model_count = p.models.size();
    const auto op_count = static_cast<uint32_t>(p.operations.size());
    const uint32_t remaining = operation_bound > operations_ ? operation_bound - operations_ : 0u;
    const uint32_t limit = std::min(op_count, remaining);
    const Capture* const captures = p.captures.data();
    const uint32_t* const order_data = order.data();
    const Model* const models = p.models.data();
    const Operation* const ops = p.operations.data();

    size_t capture = 0, next_model = 0;
    uint32_t next_capture_op = order_size ? captures[order_data[0]].op : UINT32_MAX;
    uint32_t next_model_op = model_count ? models[0].first_op : UINT32_MAX;
    uint32_t open_end_op = UINT32_MAX;
    int64_t open = -1;

    for (uint32_t i = 0; i < limit; ++i) {
        ++operations_;
        if (i == next_capture_op) {
            do {
                const uint32_t ci = order_data[capture];
                const Capture& c = captures[ci];
                snapshots_[ci] = c.kind == CaptureKind::current
                                     ? JointMatrices{position_stack_[top_], model_view_mtx_, address_stack_[top_]}
                                     : JointMatrices{nonshared_position_, nonshared_normal_, nonshared_address_};
                ++capture;
            } while (capture < order_size && captures[order_data[capture]].op == i);
            next_capture_op = capture < order_size ? captures[order_data[capture]].op : UINT32_MAX;
        }
        if (i == open_end_op) {
            const Model& m = models[static_cast<size_t>(open)];
            // Each of the model's joints is written before the instance reads it.
            if (joints_.size() < m.joints.size() && !joints_.resize(m.joints.size()))
                return Next::failed;
            for (size_t j = 0; j < m.joints.size(); ++j)
                joints_[j] = snapshots_[m.joints[j]];
            visitor_->instance(*this, Instance{&p, static_cast<uint32_t>(open), joints_.data(),
                                               static_cast<uint32_t>(m.joints.size()), sections_.data(),
                                               section_textures_.data(), static_cast<uint32_t>(sections_.size())});
            open = -1;
            open_end_op = UINT32_MAX;
        }
        if (i == next_model_op) {
            sections_.clear();
            section_textures_.clear();
            const Model& m = models[next_model];
            if (!sections_.resize(m.sections.size()) || !section_textures_.resize(m.sections.size()))
                return Next::failed;
            open = static_cast<int64_t>(next_model++);
            open_end_op = m.end_op;
            next_model_op = next_model < model_count ? models[next_model].first_op : UINT32_MAX;
        }

        const Operation& op = ops[i];
        const sl_emu64_gfx& gfx = *op.gfx;
        switch (op.kind) {
        case Op::state: state(gfx, !p.transient); break;
        case Op::matrix: matrix(gfx); break;
        case Op::pop: pop(gfx); break;
        case Op::load:
            if (!load(p, op))
                return Next::failed;
            break;
        case Op::hole:
            if (!hole(op))
                return Next::failed;
            break;
        case Op::draw:
            if (!draw(p, i))
                return Next::failed;
            break;
        case Op::cull: {
            bool culled = false;
            if (!cull(op, culled))
                return Next::failed;
            if (culled) // as G_ENDDL
                return pop_or_end(at);
            break;
        }
        case Op::rect: rect(op); break;
        case Op::call: // dl_G_DL's G_DL_PUSH
            if (level_ < static_cast<int>(list_stack))
                lists_[level_++] = op.gfx + 1;
            else
                ++counts_.list_overflows;
            at = reinterpret_cast<const sl_emu64_gfx*>(seg2k0(gfx.w1));
            return Next::next;
        case Op::jump:
            if (op.commands == 0)
                at = op.gfx;
            else
                at = reinterpret_cast<const sl_emu64_gfx*>(
                    seg2k0(command_byte(gfx) == G_BRANCH_Z ? rdp_half_1_ : gfx.w1));
            return Next::next;
        case Op::gx_list:
            ++counts_.gx_lists;
            visitor_->gx_list(*this, GxList{reinterpret_cast<const void*>(seg2k0(gfx.w1)), gfx.w0 & 0xFFFF});
            break;
        case Op::end: return pop_or_end(at);
        case Op::abort: ++counts_.aborts; return Next::done;
        case Op::owner: visitor_->owner(*this, gfx.w1); break;
        case Op::part: // a w1 past 32 bits stays out of a part's range
            visitor_->part(*this, gfx.w1 > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(gfx.w1));
            break;
        case Op::anchor: // likewise out of an anchor's
            visitor_->anchor(*this, gfx.w1 > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(gfx.w1));
            break;
        case Op::nothing: break;
        }
    }
    if (limit < op_count) // where emu64 would loop; an open model is left out
        ++counts_.bounds;
    // Every program ends at a stop operation, so this is not reached.
    return Next::done;
}

// The material for a draw, which GX keeps until the next.
const sl_emu64_draw_material& Replay::material(uint32_t draw, uint32_t tile) {
    sl_emu64_material(materials_, draw, tile, &last_);
    return last_;
}

void Replay::set_lights() {
    // dirty_check's ambient color: the light after the count's, the count as the materials clamp it.
    const Light& l = lights_[light_count_ > 7 ? 7 : light_count_];
    const uint32_t ambient = static_cast<uint32_t>(l.color[0]) << 24 | static_cast<uint32_t>(l.color[1]) << 16 |
                             static_cast<uint32_t>(l.color[2]) << 8 | l.color[3];
    sl_emu64_set_lights(materials_, light_count_, ambient);
}

// dl_G_SETCOMBINE takes a G_SETCOMBINE's mode, then writes replace_combine_to_tev's rewrite over the command, which
// each later run reads: G_SETCOMBINE_TEV's words, or G_SETCOMBINE_NOTEV's command byte and the same mode. A static
// list's command runs as its rewrite once the cache remembers it has run; a transient list's is written again before
// it runs again, and runs as it is.
void Replay::set_combine(const sl_emu64_gfx& gfx, bool in_static) {
    uint32_t w0 = gfx.w0, w1 = static_cast<uint32_t>(gfx.w1);
    if (in_static && command_byte(gfx) == G_SETCOMBINE) {
        if (cache_.remembered(&gfx)) {
            uint32_t tev_w0 = 0, tev_w1 = 0;
            if (combine_to_tev(w0, w1, tev_w0, tev_w1))
                w0 = tev_w0, w1 = tev_w1;
        } else if (!cache_.remember(&gfx)) {
            ++counts_.unremembered;
        }
    }
    sl_emu64_set_combine(materials_, w0, w1);
}

void Replay::state(const sl_emu64_gfx& gfx, bool in_static) {
    const uint32_t w0 = gfx.w0, w1 = static_cast<uint32_t>(gfx.w1);
    switch (command_byte(gfx)) {
    case G_SETTEXEDGEALPHA: sl_emu64_set_tex_edge_alpha(materials_, static_cast<uint8_t>(w1 & 0xFF)); break;
    case G_SETCOMBINE_NOTEV:
    case G_SETCOMBINE_TEV:
    case G_SETCOMBINE: set_combine(gfx, in_static); break;
    case G_SETTIMG: sl_emu64_tile_command(textures_, w0, gfx.w1, reinterpret_cast<const void*>(seg2k0(gfx.w1))); break;
    case G_LOADTLUT: { // a Dolphin G_LOADTLUT (type 2) resolves its palette
        const void* image = ((w0 >> 22) & 3) == 2 ? reinterpret_cast<const void*>(seg2k0(gfx.w1)) : nullptr;
        sl_emu64_tile_command(textures_, w0, gfx.w1, image);
        break;
    }
    case G_SETTILE_DOLPHIN:
    case G_SETTILESIZE:
    case G_LOADBLOCK:
    case G_LOADTILE:
    case G_SETTILE: sl_emu64_tile_command(textures_, w0, gfx.w1, nullptr); break;
    case G_SPECIAL_1:
        if (((w0 >> 16) & 0xFF) == G_SPECIAL_TA_MODE)
            sl_emu64_set_texture_adjust(materials_, w0 & 0xFFFF);
        break;
    case G_TEXTURE: sl_emu64_set_texture(materials_, w0, w1); break;
    case G_GEOMETRYMODE:
        geometry_mode_ = (w1 & 0xFFFFFF) | (geometry_mode_ & (w0 & 0xFFFFFF));
        sl_emu64_set_geometry_mode(materials_, geometry_mode_);
        break;
    case G_MOVEWORD: moveword(gfx); break;
    case G_MOVEMEM: movemem(gfx); break;
    case G_RDPHALF_1: rdp_half_1_ = gfx.w1; break;
    case G_SETOTHERMODE_L:
        othermode_low_ = merge_othermode(othermode_low_, w0, w1);
        sl_emu64_set_othermode_low(materials_, othermode_low_);
        break;
    case G_SETOTHERMODE_H:
        othermode_high_ = merge_othermode(othermode_high_, w0, w1);
        sl_emu64_set_othermode_high(materials_, othermode_high_);
        break;
    case G_RDPSETOTHERMODE:
        othermode_high_ = w0 & 0xFFFFFF;
        othermode_low_ = w1;
        sl_emu64_set_othermode_high(materials_, othermode_high_);
        sl_emu64_set_othermode_low(materials_, othermode_low_);
        break;
    case G_SETSCISSOR: // GXSetScissor(x0, y0, x1, y1); the fractions are ignored
        scissor_ = Scissor{(w0 >> 14) & 0x3FF, (w0 >> 2) & 0x3FF, (w1 >> 14) & 0x3FF, (w1 >> 2) & 0x3FF};
        visitor_->view(*this);
        break;
    case G_SETFILLCOLOR: sl_emu64_set_fill_color(materials_, w1); break;
    case G_SETFOGCOLOR: sl_emu64_set_fog_color(materials_, w1); break;
    case G_SETBLENDCOLOR: sl_emu64_set_blend_color(materials_, w1); break;
    case G_SETPRIMCOLOR: sl_emu64_set_prim_color(materials_, w1, static_cast<uint8_t>(w0 & 0xFF)); break;
    case G_SETENVCOLOR: sl_emu64_set_env_color(materials_, w1); break;
    default: break; // G_SETPRIMDEPTH: nothing a draw reads
    }
}

void Replay::moveword(const sl_emu64_gfx& gfx) {
    const uint32_t index = (gfx.w0 >> 16) & 0xFF, offset = gfx.w0 & 0xFFFF;
    const auto data = static_cast<uint32_t>(gfx.w1);
    switch (index) {
    case G_MW_SEGMENT:
        if (offset / 4 < segment_count)
            segments_[offset / 4] = gfx.w1;
        break;
    case G_MW_NUMLIGHT: {
        const uint32_t count = data / 24;
        if (light_count_ != count) {
            light_count_ = static_cast<uint8_t>(count);
            set_lights();
        }
        break;
    }
    case G_MW_LIGHTCOL: {
        Light& l = lights_[(offset & 0xF0) / 32];
        l.color[0] = static_cast<uint8_t>(data >> 24);
        l.color[1] = static_cast<uint8_t>(data >> 16);
        l.color[2] = static_cast<uint8_t>(data >> 8);
        set_lights();
        break;
    }
    case G_MW_FOG:
        sl_emu64_set_fog_factors(materials_, static_cast<int16_t>(data >> 16), static_cast<int16_t>(data));
        break;
    default: break; // G_MW_CLIP, G_MW_PERSPNORM and the rest
    }
}

void Replay::movemem(const sl_emu64_gfx& gfx) {
    const uint32_t index = gfx.w0 & 0xFF, offset = (gfx.w0 >> 8) & 0xFF;
    if (index == G_MV_VIEWPORT) {
        int16_t vp[8]; // vscale[4], vtrans[4]
        std::memcpy(vp, reinterpret_cast<const void*>(seg2k0(gfx.w1)), sizeof vp);
        viewport_.left = static_cast<float>(vp[4] - vp[0]) / 2.0f;
        viewport_.top = static_cast<float>(vp[5] - vp[1]) / 2.0f;
        viewport_.width = static_cast<float>(vp[0]) / 2.0f;
        viewport_.height = static_cast<float>(vp[1]) / 2.0f;
        viewport_.nearz = (static_cast<float>(vp[2] - vp[6]) * 2.0f) / 1023.0f;
        viewport_.farz = (static_cast<float>(vp[2]) * 2.0f) / 1023.0f;
        visitor_->view(*this);
        return;
    }
    if (index != G_MV_LIGHT)
        return;
    const auto* src = reinterpret_cast<const unsigned char*>(seg2k0(gfx.w1));
    const uint32_t at = offset * 8;
    if (at == G_MVO_LOOKATX || at == G_MVO_LOOKATY) {
        int8_t dir[3];
        std::memcpy(dir, src + 8, sizeof dir);
        sl_emu64_set_look_at(materials_, at == G_MVO_LOOKATX ? 0 : 1, dir);
        return;
    }
    const int idx = (static_cast<int>(at) - 24) / 24;
    Light& l = lights_[static_cast<uint32_t>(idx - 1) & (light_slots - 1)];
    l.color[0] = src[0];
    l.color[1] = src[1];
    l.color[2] = src[2];
    if (src[3] != 0) { // a point light: pos, kc, kl and kq
        int16_t pos[3];
        std::memcpy(pos, src + 8, sizeof pos);
        for (int k = 0; k < 3; ++k)
            l.position[k] = static_cast<float>(pos[k]);
        l.kc = static_cast<float>(src[3]) / 256.0f * 16.0f + 0.5f;
        l.k1 = static_cast<float>(src[7]) / 256.0f * 0.5f;
        l.kq = static_cast<float>(src[14]) / 256.0f * 0.000488f;
    } else {
        int8_t dir[3];
        std::memcpy(dir, src + 8, sizeof dir);
        for (int k = 0; k < 3; ++k)
            l.position[k] = static_cast<float>(dir[k]) * 10000.0f;
        l.kc = l.k1 = l.kq = 0.0f;
    }
    set_lights();
}

void Replay::matrix(const sl_emu64_gfx& gfx) {
    const uint32_t type = gfx.w0 & 0xFF;
    const uintptr_t address = seg2k0(gfx.w1);
    // An Mtx is 16 words, and the game writes most matrices as words (guMtxF2L, gdSPDefMtx, static data): 8 of
    // integer parts, then 8 of fractions, each word two elements, the first in its high 16 bits. Read as 16-bit
    // halves, as N64Mtx_to_DOLMtx reads it, a little-endian host would swap each pair, so the words are read in the
    // host's order and split: element k's integer part from word k / 2, its fraction from word 8 + k / 2.
    uint32_t words[16];
    std::memcpy(words, reinterpret_cast<const void*>(address), sizeof words);
    sl_mat34 m34;
    decode_n64_rows(words, m34.m);
    pair_ = 0;

    if ((type & G_MTX_PROJECTION) != 0) {
        if ((type & G_MTX_LOAD) != 0) {
            float m44[4][4] = {}; // row 3, which N64Mtx_to_DOLMtx leaves unset, as 0
            std::memcpy(m44, m34.m, sizeof m34.m);
            // The perspective test reads the long at (*mtx)[1][3] as a u16: on the console, element 15's integer
            // part, the low half of word 7.
            if (static_cast<uint16_t>(words[7] & 0xFFFFu) == 0) {
                near_ = m44[2][3] * ((m44[2][2] + 1.0f) / (m44[2][2] - 1.0f) - 1.0f) / 2.0f;
                far_ = near_ * ((m44[2][2] - 1.0f) / (m44[2][2] + 1.0f) + 1.0f);
                m44[2][2] = near_ / (near_ - far_);
                m44[2][3] = (near_ * far_) / (near_ - far_);
                projection_type_ = 0;
            } else {
                near_ = (m44[2][3] + 1.0f) / m44[2][2];
                far_ = (m44[2][3] - 1.0f) / m44[2][2];
                m44[2][2] = 1.0f / (near_ - far_);
                m44[2][3] = far_ / (near_ - far_);
                projection_type_ = 1;
            }
            std::memcpy(projection_mtx_, m44, sizeof projection_mtx_);
            position_mtx_ = sl_mat34_identity();
            position_identity_ = true;
            const sl_emu64_projection p = projection();
            sl_emu64_set_projection(materials_, &p);
        } else {
            position_mtx_ = m34;
            position_identity_ = false;
        }
    } else {
        const sl_mat34 concat_src = model_view_[top_];
        if ((type & G_MTX_PUSH) == 0 && top_ < static_cast<int>(matrix_stack) - 1)
            ++top_;
        model_view_[top_] = (type & G_MTX_LOAD) != 0 ? m34 : concat(concat_src, m34);
        address_stack_[top_] = address;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j)
                model_view_mtx_.m[i][j] = model_view_[top_].m[i][j];
            model_view_mtx_.m[i][3] = 0.0f;
            // guMtxNormalize
            const float magnitude = std::sqrt(model_view_mtx_.m[i][0] * model_view_mtx_.m[i][0] +
                                              model_view_mtx_.m[i][1] * model_view_mtx_.m[i][1] +
                                              model_view_mtx_.m[i][2] * model_view_mtx_.m[i][2]);
            const float inv = 1.0f / magnitude;
            for (int j = 0; j < 3; ++j)
                model_view_mtx_.m[i][j] *= inv;
        }
        nonshared_normal_ = model_view_mtx_;
    }
    position_stack_[top_] = position_identity_ ? model_view_[top_] : concat(position_mtx_, model_view_[top_]);
    nonshared_position_ = position_stack_[top_];
    nonshared_address_ = address; // every G_MTX loads NONSHARED
    if ((type & G_MTX_PROJECTION) != 0)
        visitor_->view(*this);
}

void Replay::pop(const sl_emu64_gfx& gfx) {
    const int64_t top = static_cast<int64_t>(top_) - static_cast<int64_t>(static_cast<uint32_t>(gfx.w1 >> 6));
    if (top < 0)
        ++counts_.pops_below;
    top_ = top < 0 ? 0 : static_cast<int>(top);
    pair_ = 0;
}

// Fills an entry, as dl_G_VTX: a shared vertex through position_mtx_stack[top] and model_view_mtx.
bool Replay::fill(uint32_t entry, const Vertex& v) {
    Entry& e = entries_[entry];
    e.v = v;
    e.flag = v.flag;
    e.first = e.last = 0;
    return (e.flag & MTX_NONSHARED) != 0 || push_step(e, false);
}

bool Replay::load(const Program& p, const Operation& op) {
    seg2k0(op.gfx->w1);
    const Load& l = p.loads[op.first];
    counts_.past_entries += ((op.gfx->w0 >> 12) & 0xFF) - l.count;
    const Vertex* src = p.vertices.data() + l.first;
    Entry* dst = entries_ + l.entry;
    if (!steps_.reserve(steps_.size() + l.count))
        return false;
    for (uint32_t k = 0; k < l.count; ++k) {
        Entry& e = dst[k];
        e.v = src[k];
        e.flag = e.v.flag;
        if ((e.flag & MTX_NONSHARED) != 0) {
            e.first = e.last = 0;
        } else {
            if (pair_ == 0) {
                if (!pairs_.push_back(Pair{position_stack_[top_], model_view_mtx_}))
                    return false;
                pair_ = static_cast<uint32_t>(pairs_.size());
            }
            (void)steps_.push_back(Step{pair_ - 1, 0, false});
            e.first = e.last = static_cast<uint32_t>(steps_.size());
        }
    }
    return true;
}

bool Replay::hole(const Operation& op) {
    ++counts_.holes;
    const uint32_t vn = op.gfx->w0 & 0xFF, n = (op.gfx->w0 >> 12) & 0xFF;
    const uint32_t v0 = (vn >> 1) - n;
    const auto* src = reinterpret_cast<const unsigned char*>(seg2k0(op.gfx->w1));
    for (uint32_t k = 0; k < n; ++k) {
        if (v0 + k >= vertex_entries) { // where emu64 writes past its array
            ++counts_.past_entries;
            continue;
        }
        if (!fill(v0 + k, read_vertex(src + k * vtx_size, texgen())))
            return false;
    }
    return true;
}

// A step: the current pair, position_mtx_stack[top] and model_view_mtx, applied to the entry after its others.
bool Replay::push_step(Entry& e, bool normal_only) {
    if (pair_ == 0) {
        if (!pairs_.push_back(Pair{position_stack_[top_], model_view_mtx_}))
            return false;
        pair_ = static_cast<uint32_t>(pairs_.size());
    }
    if (!steps_.push_back(Step{pair_ - 1, 0, normal_only}))
        return false;
    const auto index = static_cast<uint32_t>(steps_.size());
    if (e.last != 0)
        steps_[e.last - 1].next = index;
    else
        e.first = index;
    e.last = index;
    return true;
}

void Replay::work_out(Entry& e) {
    for (uint32_t s = e.first; s != 0; s = steps_[s - 1].next) {
        const Step& step = steps_[s - 1];
        const Pair& pair = pairs_[step.pair];
        if (!step.normal_only)
            mult_vec(pair.position, e.v.position);
        mult_vec(pair.normal, e.v.normal);
    }
    e.first = e.last = 0;
}

// set_position's moves: a nonshared vertex in a shared group in place, and its normal in a nonshared group under
// G_TEXTURE_GEN.
bool Replay::move(Entry& e, bool using_nonshared) {
    if ((e.flag & MTX_NONSHARED) == 0)
        return true;
    if (!using_nonshared)
        return push_step(e, false);
    if (texgen())
        return push_step(e, true);
    return true;
}

bool Replay::draw(const Program& p, uint32_t index) {
    const Operation& op = p.operations[index];
    if (op.model < 0)
        return cpu_draw(p, op);
    const Model& m = p.models[static_cast<size_t>(op.model)];
    if (m.sections[op.section].op == index) {
        sections_[op.section] = command_byte(*op.gfx) != G_QUAD ? material(SL_EMU64_DRAW_TRIANGLES, 0) : last_;
        bind_tiles(textures_, sections_[op.section], section_textures_[op.section]);
    }
    const bool using_nonshared = (entries_[op.group].flag & MTX_NONSHARED) != 0;
    if (!using_nonshared || texgen()) {
        for (uint32_t f = 0; f < op.count; ++f) {
            const Face& face = p.faces[op.first + f];
            for (uint32_t i = 0; i < face.count; ++i)
                if (!move(entries_[face.v[i]], using_nonshared))
                    return false;
        }
    }
    return true;
}

bool Replay::cpu_draw(const Program& p, const Operation& op) {
    ++counts_.cpu_draws;
    const sl_emu64_draw_material mat = command_byte(*op.gfx) != G_QUAD ? material(SL_EMU64_DRAW_TRIANGLES, 0) : last_;
    const bool using_nonshared = (entries_[op.group].flag & MTX_NONSHARED) != 0;
    cpu_.clear();
    for (uint32_t f = 0; f < op.count; ++f) {
        const Face& face = p.faces[op.first + f];
        CpuVertex out[4];
        for (uint32_t i = 0; i < face.count; ++i) {
            Entry& e = entries_[face.v[i]];
            if (!move(e, using_nonshared))
                return false;
            work_out(e);
            CpuVertex& v = out[i];
            std::memcpy(v.position, e.v.position, sizeof v.position);
            std::memcpy(v.normal, e.v.normal, sizeof v.normal);
            std::memcpy(v.color, e.v.color, sizeof v.color);
            std::memcpy(v.texcoord, e.v.texcoord, sizeof v.texcoord);
            if (using_nonshared) { // GX's NONSHARED matrices
                mult_vec(nonshared_position_, v.position);
                mult_normal(nonshared_normal_, v.normal);
            }
        }
        const uint32_t corners[6] = {0, 1, 2, 0, 2, 3};
        for (uint32_t i = 0; i < (face.count == 4 ? 6u : 3u); ++i)
            if (!cpu_.push_back(out[corners[i]]))
                return false;
    }
    visitor_->cpu_draw(*this, CpuDraw{cpu_.data(), static_cast<uint32_t>(cpu_.size()), &mat, op.gfx});
    return true;
}

bool Replay::cull(const Operation& op, bool& culled) {
    const uint32_t vstart = (op.gfx->w0 & 0xFFFF) / 2;
    const uint32_t vend = (static_cast<uint32_t>(op.gfx->w1) & 0xFFFF) / 2;
    uint32_t mask = G_CULL_X_LESSTHAN | G_CULL_X_GREATERTHAN | G_CULL_Y_LESSTHAN | G_CULL_Y_GREATERTHAN |
                    G_CULL_Z_LESSTHAN | G_CULL_Z_GREATERTHAN;
    // The sides of the view the draws go into: emu64's 1, or further where a display shows the view wider.
    const float side = visitor_->cull_widening(*this);
    for (uint32_t i = vstart; i <= vend; ++i) {
        if (i >= vertex_entries) {
            ++counts_.past_entries;
            continue;
        }
        Entry& e = entries_[i];
        work_out(e);
        float p[3] = {e.v.position[0], e.v.position[1], e.v.position[2]};
        if ((e.flag & MTX_NONSHARED) != 0)
            mult_vec(position_stack_[top_], p);
        float o[3];
        project(projection_mtx_, projection_type_, p, o);
        if (o[0] < -side)
            e.flag |= G_CULL_X_LESSTHAN;
        else if (o[0] > side)
            e.flag |= G_CULL_X_GREATERTHAN;
        if (o[1] < -1.0f)
            e.flag |= G_CULL_Y_LESSTHAN;
        else if (o[1] > 1.0f)
            e.flag |= G_CULL_Y_GREATERTHAN;
        if (o[2] > 0.0f)
            e.flag |= G_CULL_Z_LESSTHAN;
        else if (o[2] < -1.0f)
            e.flag |= G_CULL_Z_GREATERTHAN;
        mask &= e.flag;
    }
    culled = mask != 0;
    return true;
}

void Replay::rect(const Operation& op) {
    const sl_emu64_draw_material& mat =
        command_byte(*op.gfx) == G_TEXRECT
            ? material(SL_EMU64_DRAW_TEXTURE_RECTANGLE, static_cast<uint32_t>(op.gfx[0].w1 >> 24) & 7)
            : material(SL_EMU64_DRAW_FILL_RECTANGLE, 0);
    visitor_->rect(*this, Rect{op.gfx, op.commands, &mat});
}

} // namespace sonar::emu64
