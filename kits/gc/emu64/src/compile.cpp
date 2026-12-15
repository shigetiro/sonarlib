// SPDX-License-Identifier: GPL-3.0-or-later
// emu64's compiler and program cache (compile.hpp): each command read as emu64_taskstart_r dispatches it and as its
// handler moves gfx_p, in the Animal Crossing decompilation's emu64.c.
#include "compile.hpp"

#include <sonar/hash.h>
#include <sonar/base/memory.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace {

using namespace sonar;
using namespace sonar::emu64;

// gbi.h's command bytes that the compiler tells apart, and emu64's first command (G_FIRST_CMD) and table size.
constexpr uint8_t G_TRI1 = 0x05, G_TRI2 = 0x06, G_QUAD = 0x07, G_QUADN = 0x0D;
constexpr uint8_t G_GEOMETRYMODE = 0xD9, G_MOVEWORD = 0xDB, G_MOVEMEM = 0xDC, G_TEXRECT = 0xE4, G_SETSCISSOR = 0xED;
constexpr uint8_t G_NOOP = 0x00, G_FIRST_CMD = 0xCE;
constexpr uint32_t NUM_COMMANDS = 64;
constexpr uint32_t G_DL_PUSH = 0, G_DL_NOPUSH = 1;
constexpr uint32_t G_MW_NUMLIGHT = 0x02, G_MW_CLIP = 0x04, G_MW_LIGHTCOL = 0x0a;
constexpr uint32_t G_MV_VIEWPORT = 8, G_MV_LIGHT = 10, G_MV_MATRIX = 14;
constexpr uint32_t G_MTX_PROJECTION = 0x04;
constexpr uint8_t MTX_NONSHARED = 1;
constexpr uint32_t POLY_7b = 1;
// seg2k0 resolves addresses in [segment_begin, segment_end) through emu64's segments, and takes others as they are.
constexpr uintptr_t segment_begin = 0x03000000, segment_end = 0x10000000;
constexpr size_t vtx_size = 16; // a Vtx

// What each command of emu64's table (dl_func_tbl) becomes, by index. G_VTX's load is a load or a hole, G_DL's call
// a call, a jump or a GX list, by its command.
constexpr Op table[NUM_COMMANDS] = {
    Op::state,   // 0xCE G_SETTEXEDGEALPHA
    Op::state,   // 0xCF G_SETCOMBINE_NOTEV
    Op::state,   // 0xD0 G_SETCOMBINE_TEV
    Op::nothing, // 0xD1 dl_G_NOOP
    Op::state,   // 0xD2 G_SETTILE_DOLPHIN
    Op::nothing, // 0xD3 dl_G_NOOP
    Op::nothing, // 0xD4 dl_G_NOOP
    Op::state,   // 0xD5 G_SPECIAL_1
    Op::nothing, // 0xD6 dl_G_NOOP
    Op::state,   // 0xD7 G_TEXTURE
    Op::pop,     // 0xD8 G_POPMTX
    Op::state,   // 0xD9 G_GEOMETRYMODE
    Op::matrix,  // 0xDA G_MTX
    Op::state,   // 0xDB G_MOVEWORD
    Op::state,   // 0xDC G_MOVEMEM
    Op::nothing, // 0xDD G_LOAD_UCODE
    Op::call,    // 0xDE G_DL
    Op::end,     // 0xDF G_ENDDL
    Op::nothing, // 0xE0 G_SPNOOP
    Op::state,   // 0xE1 G_RDPHALF_1
    Op::state,   // 0xE2 G_SETOTHERMODE_L
    Op::state,   // 0xE3 G_SETOTHERMODE_H
    Op::rect,    // 0xE4 G_TEXRECT
    Op::nothing, // 0xE5 dl_G_NOOP
    Op::nothing, // 0xE6 G_RDPLOADSYNC
    Op::nothing, // 0xE7 G_RDPPIPESYNC
    Op::nothing, // 0xE8 G_RDPTILESYNC
    Op::nothing, // 0xE9 G_RDPFULLSYNC
    Op::nothing, // 0xEA dl_G_NOOP
    Op::nothing, // 0xEB dl_G_NOOP
    Op::nothing, // 0xEC dl_G_NOOP
    Op::state,   // 0xED G_SETSCISSOR
    Op::state,   // 0xEE G_SETPRIMDEPTH
    Op::state,   // 0xEF G_RDPSETOTHERMODE
    Op::state,   // 0xF0 G_LOADTLUT
    Op::nothing, // 0xF1 dl_G_NOOP
    Op::state,   // 0xF2 G_SETTILESIZE
    Op::state,   // 0xF3 G_LOADBLOCK
    Op::state,   // 0xF4 G_LOADTILE
    Op::state,   // 0xF5 G_SETTILE
    Op::rect,    // 0xF6 G_FILLRECT
    Op::state,   // 0xF7 G_SETFILLCOLOR
    Op::state,   // 0xF8 G_SETFOGCOLOR
    Op::state,   // 0xF9 G_SETBLENDCOLOR
    Op::state,   // 0xFA G_SETPRIMCOLOR
    Op::state,   // 0xFB G_SETENVCOLOR
    Op::state,   // 0xFC G_SETCOMBINE
    Op::state,   // 0xFD G_SETTIMG
    Op::nothing, // 0xFE G_SETZIMG
    Op::nothing, // 0xFF G_SETCIMG
    Op::nothing, // 0x00 G_NOOP
    Op::load,    // 0x01 G_VTX
    Op::nothing, // 0x02 G_MODIFYVTX
    Op::cull,    // 0x03 G_CULLDL
    Op::jump,    // 0x04 G_BRANCH_Z
    Op::draw,    // 0x05 G_TRI1
    Op::draw,    // 0x06 G_TRI2
    Op::draw,    // 0x07 G_QUAD
    Op::nothing, // 0x08 G_LINE3D
    Op::draw,    // 0x09 G_TRIN
    Op::draw,    // 0x0A G_TRIN_INDEPEND
    Op::nothing, // 0x0B dl_G_NOOP
    Op::nothing, // 0x0C dl_G_NOOP
    Op::draw,    // 0x0D G_QUADN
};

uint8_t command_byte(const sl_emu64_gfx& gfx) { return static_cast<uint8_t>(gfx.w0 >> 24); }

enum class Source : uint8_t { caller, load, hole };

// One of emu64's vertex entries, as far as the program knows it.
struct Entry {
    Source source = Source::caller;
    bool moved = false;  // a draw transformed it in place
    uint32_t load = 0;   // a load's entry: the load
    uint32_t vertex = 0; // and its vertex in Program::vertices
};

Face make_face(uint32_t count, uint32_t v0, uint32_t v1, uint32_t v2, uint32_t v3 = 0) {
    return Face{
        static_cast<uint8_t>(count),
        {static_cast<uint8_t>(v0), static_cast<uint8_t>(v1), static_cast<uint8_t>(v2), static_cast<uint8_t>(v3)}};
}

// A G_TRI1's triangle, or a G_TRI2's first (w0) or second (w1): indices halved.
Face triangle(uint32_t w) { return make_face(3, ((w >> 16) & 0xFF) / 2, ((w >> 8) & 0xFF) / 2, (w & 0xFF) / 2); }

// The faces of a G_TRIN, G_TRIN_INDEPEND or G_QUADN command (Gtrin, Gtrin_7b, Gquad, Gquad_7b), as dl_G_TRIN and
// dl_G_QUADN read them: the first command of a draw gives one face fewer.
uint32_t command_faces(const sl_emu64_gfx& gfx, bool quads, bool first_pass, Face faces[4]) {
    const uint32_t w0 = gfx.w0, w1 = static_cast<uint32_t>(gfx.w1);
    const bool seven = (w1 & 1) == POLY_7b;
    if (!quads && !seven) {
        faces[0] = make_face(3, (w1 >> 4) & 0x1F, (w1 >> 9) & 0x1F, (w1 >> 14) & 0x1F);
        faces[1] = make_face(3, (w1 >> 19) & 0x1F, (w1 >> 24) & 0x1F, ((w0 & 3) << 3) | ((w1 >> 29) & 7));
        faces[2] = make_face(3, (w0 >> 2) & 0x1F, (w0 >> 7) & 0x1F, (w0 >> 12) & 0x1F);
        faces[3] = make_face(3, (w0 >> 17) & 0x1F, (w0 >> 22) & 0x1F, (w0 >> 27) & 0x1F);
        return first_pass ? 3 : 4;
    }
    if (!quads) {
        faces[0] = make_face(3, (w1 >> 1) & 0x7F, (w1 >> 8) & 0x7F, (w1 >> 15) & 0x7F);
        faces[1] = make_face(3, (w1 >> 22) & 0x7F, ((w0 & 0xF) << 3) | ((w1 >> 29) & 7), (w0 >> 4) & 0x7F);
        faces[2] = make_face(3, (w0 >> 11) & 0x7F, (w0 >> 18) & 0x7F, (w0 >> 25) & 0x7F);
        return first_pass ? 2 : 3;
    }
    if (!seven) {
        faces[0] = make_face(4, (w1 >> 4) & 0x1F, (w1 >> 9) & 0x1F, (w1 >> 14) & 0x1F, (w1 >> 19) & 0x1F);
        faces[1] =
            make_face(4, (w1 >> 24) & 0x1F, ((w0 & 3) << 3) | ((w1 >> 29) & 7), (w0 >> 2) & 0x1F, (w0 >> 7) & 0x1F);
        faces[2] = make_face(4, (w0 >> 12) & 0x1F, (w0 >> 17) & 0x1F, (w0 >> 22) & 0x1F, (w0 >> 27) & 0x1F);
        return first_pass ? 2 : 3;
    }
    faces[0] = make_face(4, (w1 >> 4) & 0x7F, (w1 >> 11) & 0x7F, (w1 >> 18) & 0x7F, (w1 >> 25) & 0x7F);
    faces[1] = make_face(4, (((w0 >> 7) & 0xF) << 3) | ((w0 >> 4) & 7), (w0 >> 11) & 0x7F, (w0 >> 18) & 0x7F,
                         (w0 >> 25) & 0x7F);
    return first_pass ? 1 : 2;
}

class Compiler {
  public:
    Compiler(Program& program, const StaticRanges& ranges) : p_(program), ranges_(ranges) {}

    bool run(const sl_emu64_gfx* list, bool texgen);

  private:
    bool add(Op kind, const sl_emu64_gfx* gfx, uint32_t commands);
    bool read_vtx(const sl_emu64_gfx* gfx);
    bool read_draw(const sl_emu64_gfx* gfx, uint32_t& commands);
    bool compile_draw(uint32_t op_index, bool runs_dirty_check);
    uint32_t capture(CaptureKind kind, uint32_t span, uint32_t op);
    bool end_model(uint32_t at);
    bool finish();

    Program& p_;
    const StaticRanges& ranges_;
    Entry entries_[vertex_entries];
    bool texture_gen_ = false;
    uint32_t span_ = 0;      // bounded by matrix and pop operations: the current capture's
    uint32_t matrices_ = 0;  // bounded by matrix operations alone: the nonshared capture's, which G_POPMTX leaves
    uintptr_t read_end_ = 0; // past the last byte of the list read

    // The open model, and what its sections follow.
    bool model_open_ = false;
    bool dirty_check_drawn_ = false;            // the model has a draw that ran dirty_check
    bool state_since_dirty_check_ = false;      // a state operation ran since its last
    HashMap<uint64_t, uint32_t> capture_index_; // (span, kind) to Program::captures
    HashMap<uint32_t, uint32_t> joint_of_;      // capture to the open model's joint
    HashMap<uint64_t, uint32_t> vertex_of_;     // (load, entry, capture) to the open model's vertex
    Vector<uint32_t> vertex_captures_;          // a draw's vertices' captures, in order
    Vector<uint32_t> stamps_;                   // per capture: the last draw that counted it as a new joint
    uint32_t stamp_ = 0;
};

bool Compiler::add(Op kind, const sl_emu64_gfx* gfx, uint32_t commands) {
    return p_.operations.push_back(Operation{kind, 0, commands, gfx, span_, -1, 0, 0, 0});
}

// dl_G_VTX: a load when its vertices are static and the program is not transient, else a hole.
bool Compiler::read_vtx(const sl_emu64_gfx* gfx) {
    const uint32_t vn = gfx->w0 & 0xFF, n = (gfx->w0 >> 12) & 0xFF;
    const uint32_t v0 = (vn >> 1) - n;
    const uintptr_t addr = gfx->w1;
    const size_t bytes = n * vtx_size;
    const bool host = addr < segment_begin || addr >= segment_end;
    const bool load =
        !p_.transient && host && addr <= UINTPTR_MAX - bytes && ranges_.find(addr, addr + bytes) != nullptr;
    const auto op = static_cast<uint32_t>(p_.operations.size());
    if (!add(load ? Op::load : Op::hole, gfx, 1))
        return false;
    if (!load) {
        for (uint32_t i = 0; i < n; ++i)
            if (v0 + i < vertex_entries)
                entries_[v0 + i] = Entry{Source::hole, false, 0, 0};
        return true;
    }
    const auto index = static_cast<uint32_t>(p_.loads.size());
    if (!p_.loads.push_back(Load{op, v0, 0, static_cast<uint32_t>(p_.vertices.size())}) ||
        !p_.ranges.push_back(Range{addr, addr + bytes}))
        return false;
    p_.operations[op].first = index;
    for (uint32_t i = 0; i < n; ++i) {
        const uint32_t e = v0 + i;
        if (e >= vertex_entries) { // where emu64 writes past its array
            ++p_.counts.past_entries;
            continue;
        }
        const auto* src = reinterpret_cast<const unsigned char*>(addr) + i * vtx_size;
        if (!p_.vertices.push_back(read_vertex(src, texture_gen_)))
            return false;
        entries_[e] = Entry{Source::load, false, index, static_cast<uint32_t>(p_.vertices.size() - 1)};
        Load& l = p_.loads[index];
        if (l.count++ == 0)
            l.entry = e;
    }
    return true;
}

// A draw: its faces, as its handler reads them, the commands it takes and its group entry.
bool Compiler::read_draw(const sl_emu64_gfx* gfx, uint32_t& commands) {
    const uint8_t byte = command_byte(*gfx);
    const auto first = static_cast<uint32_t>(p_.faces.size());
    uint32_t group = 0;
    commands = 1;
    if (byte == G_TRI1 || byte == G_QUAD) {
        Face face = triangle(gfx->w0);
        if (byte == G_QUAD) { // Gquad0
            face.count = 4;
            face.v[3] = static_cast<uint8_t>((static_cast<uint32_t>(gfx->w1) & 0xFF) / 2);
        }
        if (!p_.faces.push_back(face))
            return false;
        group = face.v[0];
    } else if (byte == G_TRI2) {
        // dl_G_TRI2 draws the run of G_TRI2 and G_TRI1 commands from its own, reading the byte of the one after it.
        for (commands = 0;; ++commands) {
            const sl_emu64_gfx& g = gfx[commands];
            const uint8_t b = command_byte(g);
            if (b != G_TRI2 && b != G_TRI1)
                break;
            if (!p_.faces.push_back(triangle(g.w0)) ||
                (b == G_TRI2 && !p_.faces.push_back(triangle(static_cast<uint32_t>(g.w1)))))
                return false;
        }
        const auto peeked = reinterpret_cast<uintptr_t>(gfx + commands + 1);
        if (peeked > read_end_)
            read_end_ = peeked;
        group = ((gfx->w0 >> 16) & 0xFF) / 2;
    } else {
        // dl_G_TRIN and dl_G_QUADN: the header's 5-bit f0v0 picks the group, and its count the faces.
        const bool quads = byte == G_QUADN;
        group = (static_cast<uint32_t>(gfx->w1) >> 4) & 0x1F;
        uint32_t n_faces = ((gfx->w0 >> 17) & 0x7F) + 1;
        bool first_pass = true;
        for (commands = 0; n_faces > 0; ++commands) {
            Face faces[4];
            const uint32_t count = command_faces(gfx[commands], quads, first_pass, faces);
            first_pass = false;
            for (uint32_t i = 0; i < count && n_faces > 0; ++i, --n_faces)
                if (!p_.faces.push_back(faces[i]))
                    return false;
        }
    }
    const auto op = static_cast<uint32_t>(p_.operations.size());
    if (!add(Op::draw, gfx, commands))
        return false;
    Operation& o = p_.operations[op];
    o.group = static_cast<uint8_t>(group);
    o.first = first;
    o.count = static_cast<uint32_t>(p_.faces.size()) - first;
    return compile_draw(op, byte != G_QUAD);
}

uint32_t Compiler::capture(CaptureKind kind, uint32_t span, uint32_t op) {
    const uint64_t key = static_cast<uint64_t>(span) << 1 | static_cast<uint64_t>(kind);
    if (const uint32_t* found = capture_index_.find(key)) {
        Capture& c = p_.captures[*found];
        if (op < c.op)
            c.op = op;
        return *found;
    }
    const auto index = static_cast<uint32_t>(p_.captures.size());
    if (!p_.captures.push_back(Capture{kind, span, op}) || !stamps_.push_back(0) ||
        !capture_index_.try_emplace(key, index).inserted)
        return UINT32_MAX;
    return index;
}

// Draws (Behavior, Draws): compiled into the open model, or a CPU draw, with the entries each moves.
bool Compiler::compile_draw(uint32_t op_index, bool runs_dirty_check) {
    Operation& op = p_.operations[op_index];
    const Face* faces = p_.faces.data() + op.first;
    const Entry& group = entries_[op.group];
    const bool group_known = group.source == Source::load;
    const bool shared = group_known && p_.vertices[group.vertex].flag != MTX_NONSHARED;
    auto nonshared_load = [&](const Entry& e) {
        return e.source == Source::load && p_.vertices[e.vertex].flag == MTX_NONSHARED;
    };

    // A shared group draws each vertex once in place; a nonshared one, outside G_TEXTURE_GEN, nonshared vertices.
    bool compiled = group_known && !group.moved && (shared || !texture_gen_);
    uint8_t uses[vertex_entries] = {};
    for (uint32_t f = 0; f < op.count && compiled; ++f) {
        for (uint32_t i = 0; i < faces[f].count; ++i) {
            const uint8_t v = faces[f].v[i];
            const Entry& e = entries_[v];
            if (e.source != Source::load || e.moved)
                compiled = false;
            else if (shared ? nonshared_load(e) && ++uses[v] > 1 : !nonshared_load(e))
                compiled = false;
        }
    }

    // The entries the draw moves, as set_position transforms them in place: a shared group's nonshared vertices,
    // and a nonshared group's under G_TEXTURE_GEN; with its group known only at replay, each it could move.
    if (!group_known || shared || texture_gen_) {
        for (uint32_t f = 0; f < op.count; ++f)
            for (uint32_t i = 0; i < faces[f].count; ++i)
                if (nonshared_load(entries_[faces[f].v[i]]))
                    entries_[faces[f].v[i]].moved = true;
    }

    if (!compiled) {
        ++p_.counts.cpu_draws;
        return end_model(op_index);
    }

    // Each vertex's capture, and the joints the draw would add to the open model. A draw names at most 128 entries,
    // so it needs at most 129 captures, which a model always holds.
    vertex_captures_.clear();
    uint32_t added = 0;
    ++stamp_;
    for (uint32_t f = 0; f < op.count; ++f) {
        for (uint32_t i = 0; i < faces[f].count; ++i) {
            const Entry& e = entries_[faces[f].v[i]];
            uint32_t c;
            if (!shared) {
                c = capture(CaptureKind::nonshared, matrices_, op_index);
            } else if (nonshared_load(e)) {
                c = capture(CaptureKind::current, span_, op_index);
            } else {
                const uint32_t load_op = p_.loads[e.load].op;
                c = capture(CaptureKind::current, p_.operations[load_op].span, load_op);
            }
            if (c == UINT32_MAX || !vertex_captures_.push_back(c))
                return false;
            if ((!model_open_ || !joint_of_.find(c)) && stamps_[c] != stamp_) {
                stamps_[c] = stamp_;
                ++added;
            }
        }
    }
    if (model_open_ && p_.models.back().joints.size() + added > joint_limit && !end_model(op_index))
        return false;

    if (!model_open_) {
        Model* m = p_.models.emplace_back();
        if (!m)
            return false;
        m->first_op = op_index;
        model_open_ = true;
        dirty_check_drawn_ = false;
        joint_of_.clear();
        vertex_of_.clear();
    }
    Model& m = p_.models.back();
    // A section starts at the model's first draw, and at a dirty_check draw after a state operation, or after the
    // model's G_QUADs alone, which ran none.
    if (m.sections.empty() || (runs_dirty_check && (!dirty_check_drawn_ || state_since_dirty_check_))) {
        if (!m.sections.push_back(Section{static_cast<uint32_t>(m.indices.size()), 0, op_index}))
            return false;
    }
    if (runs_dirty_check) {
        dirty_check_drawn_ = true;
        state_since_dirty_check_ = false;
    }
    op.model = static_cast<int32_t>(p_.models.size() - 1);
    op.section = static_cast<uint32_t>(m.sections.size() - 1);

    uint32_t k = 0;
    for (uint32_t f = 0; f < op.count; ++f) {
        const Face& face = faces[f];
        uint32_t index[4] = {};
        for (uint32_t i = 0; i < face.count; ++i, ++k) {
            const Entry& e = entries_[face.v[i]];
            const uint32_t c = vertex_captures_[k];
            uint32_t joint;
            if (const uint32_t* j = joint_of_.find(c)) {
                joint = *j;
            } else {
                joint = static_cast<uint32_t>(m.joints.size());
                if (!m.joints.push_back(c) || !joint_of_.try_emplace(c, joint).inserted)
                    return false;
            }
            const uint64_t key = static_cast<uint64_t>(e.load) << 40 | static_cast<uint64_t>(face.v[i]) << 32 | c;
            if (const uint32_t* found = vertex_of_.find(key)) {
                index[i] = *found;
                continue;
            }
            const Vertex& src = p_.vertices[e.vertex];
            MeshVertex v{};
            std::memcpy(v.position, src.position, sizeof v.position);
            std::memcpy(v.normal, src.normal, sizeof v.normal);
            std::memcpy(v.color, src.color, sizeof v.color);
            std::memcpy(v.texcoord, src.texcoord, sizeof v.texcoord);
            v.joints[0] = static_cast<uint8_t>(joint);
            index[i] = static_cast<uint32_t>(m.vertices.size());
            if (!m.vertices.push_back(v) || !vertex_of_.try_emplace(key, index[i]).inserted)
                return false;
        }
        // A quad as GX's quads draw it: (v0, v1, v2) and (v0, v2, v3).
        const uint32_t triangles[6] = {index[0], index[1], index[2], index[0], index[2], index[3]};
        const uint32_t count = face.count == 4 ? 6 : 3;
        for (uint32_t i = 0; i < count; ++i)
            if (!m.indices.push_back(triangles[i]))
                return false;
        m.sections.back().count += count;
    }
    return true;
}

// Ends the open model before operation at, and makes its core mesh and model.
bool Compiler::end_model(uint32_t at) {
    if (!model_open_)
        return true;
    model_open_ = false;
    Model& m = p_.models.back();
    m.end_op = at;

    static const sl_vertex_attribute attributes[] = {
        {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, offsetof(MeshVertex, position)},
        {SL_VERTEX_NORMAL, SL_VERTEX_FLOAT3, offsetof(MeshVertex, normal)},
        {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, offsetof(MeshVertex, color)},
        {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, offsetof(MeshVertex, texcoord)},
        {SL_VERTEX_JOINTS, SL_VERTEX_UINT8X4, offsetof(MeshVertex, joints)},
    };
    sl_mesh_desc mesh{};
    mesh.vertex_count = static_cast<uint32_t>(m.vertices.size());
    mesh.vertex_stride = sizeof(MeshVertex);
    mesh.attributes = attributes;
    mesh.attribute_count = sizeof attributes / sizeof attributes[0];
    mesh.index_count = static_cast<uint32_t>(m.indices.size());
    mesh.primitive = SL_PRIMITIVE_TRIANGLES;
    mesh.vertices = m.vertices.data();
    mesh.debug_name = "emu64 model";
    Vector<uint16_t> narrow;
    if (m.vertices.size() <= 65536) {
        if (!narrow.resize(m.indices.size()))
            return false;
        for (size_t i = 0; i < m.indices.size(); ++i)
            narrow[i] = static_cast<uint16_t>(m.indices[i]);
        mesh.index_format = SL_INDEX_U16;
        mesh.indices = narrow.data();
    } else {
        mesh.index_format = SL_INDEX_U32;
        mesh.indices = m.indices.data();
    }
    m.mesh = sl_mesh_create(&mesh);
    if (m.mesh.id == 0) // the render module is stopped
        return true;

    Vector<sl_model_section> sections;
    if (!sections.resize(m.sections.size()))
        return false;
    for (size_t i = 0; i < m.sections.size(); ++i) {
        sl_model_section& s = sections[i];
        s.range = sl_range{m.sections[i].first, m.sections[i].count};
        s.color = sl_vec4{1.0f, 1.0f, 1.0f, 1.0f};
        s.cls = SL_DRAW_CLASS_UNKNOWN;
    }
    sl_model_desc model{};
    model.meshes = &m.mesh;
    model.mesh_count = 1;
    model.sections = sections.data();
    model.section_count = static_cast<uint32_t>(sections.size());
    model.joint_count = static_cast<uint32_t>(m.joints.size());
    model.debug_name = "emu64 model";
    m.model = sl_model_create(&model);
    return true;
}

bool Compiler::finish() {
    if (!end_model(static_cast<uint32_t>(p_.operations.size())))
        return false;
    p_.end = read_end_;
    if (!p_.transient) {
        p_.ranges[0].end = read_end_;
        p_.hash = hash_ranges(p_);
    }
    return true;
}

bool Compiler::run(const sl_emu64_gfx* list, bool texgen) {
    p_.list = list;
    p_.texture_gen = texgen;
    texture_gen_ = texgen;
    const auto start = reinterpret_cast<uintptr_t>(list);
    const Range* range = ranges_.find(start, start + sizeof *list);
    p_.transient = range == nullptr;
    if (range && !p_.ranges.push_back(Range{start, start}))
        return false;
    read_end_ = start;

    const sl_emu64_gfx* gfx = list;
    for (uint32_t read = 0;;) {
        // A static list ends where it runs past its range, and any list past command_limit commands, with a jump.
        const auto at = reinterpret_cast<uintptr_t>(gfx);
        const bool past_range = range && (at < range->begin || at > range->end - sizeof *gfx);
        if (past_range || read >= command_limit) {
            ++(past_range ? p_.counts.past_range : p_.counts.past_limit);
            return end_model(static_cast<uint32_t>(p_.operations.size())) && add(Op::jump, gfx, 0) && finish();
        }

        const uint32_t w0 = gfx->w0;
        const uint8_t byte = command_byte(*gfx);
        const auto index = static_cast<uint8_t>(byte - G_FIRST_CMD);
        const auto op = static_cast<uint32_t>(p_.operations.size());
        const Op kind = index < NUM_COMMANDS ? table[index] : Op::abort;
        uint32_t commands = 1;
        bool stop = false, ok = true;
        switch (kind) {
        case Op::state:
            if (byte == G_MOVEWORD) {
                const uint32_t moveword = (w0 >> 16) & 0xFF;
                commands = moveword == G_MW_CLIP ? 4 : moveword == G_MW_LIGHTCOL ? 2 : 1;
            } else if (byte == G_MOVEMEM) {
                commands = (w0 & 0xFF) == G_MV_MATRIX ? 2 : 1;
            } else if (byte == G_GEOMETRYMODE) { // dl_G_GEOMETRYMODE: set | (geometry_mode & clear)
                const uint32_t clear = w0 & 0xFFFFFF, set = static_cast<uint32_t>(gfx->w1) & 0xFFFFFF;
                texture_gen_ = ((set | ((texture_gen_ ? texture_gen : 0u) & clear)) & texture_gen) != 0;
            }
            // The view changes at G_MV_VIEWPORT and G_SETSCISSOR, the lights at G_MV_LIGHT, G_MW_NUMLIGHT and
            // G_MW_LIGHTCOL.
            if (byte == G_SETSCISSOR ||
                (byte == G_MOVEMEM && ((w0 & 0xFF) == G_MV_VIEWPORT || (w0 & 0xFF) == G_MV_LIGHT)) ||
                (byte == G_MOVEWORD && (((w0 >> 16) & 0xFF) == G_MW_NUMLIGHT || ((w0 >> 16) & 0xFF) == G_MW_LIGHTCOL)))
                ok = end_model(op);
            ok = ok && add(Op::state, gfx, commands);
            state_since_dirty_check_ = true;
            break;
        case Op::matrix:
            if ((w0 & G_MTX_PROJECTION) != 0) // the view changes
                ok = end_model(op);
            ++span_;
            ++matrices_;
            ok = ok && add(Op::matrix, gfx, 1);
            break;
        case Op::pop:
            ++span_;
            ok = add(Op::pop, gfx, 1);
            break;
        case Op::load: ok = read_vtx(gfx); break;
        case Op::draw: ok = read_draw(gfx, commands); break;
        case Op::rect:
            commands = byte == G_TEXRECT ? 3 : 1;
            ok = end_model(op) && add(Op::rect, gfx, commands);
            break;
        case Op::call: { // G_DL, by its parameter
            const uint32_t par = (w0 >> 16) & 0xFF;
            const Op dl = par == G_DL_PUSH ? Op::call : par == G_DL_NOPUSH ? Op::jump : Op::gx_list;
            stop = dl != Op::gx_list;
            ok = end_model(op) && add(dl, gfx, 1);
            break;
        }
        case Op::cull:
        case Op::jump:
        case Op::end:
        case Op::abort:
            stop = kind != Op::cull;
            ok = end_model(op) && add(kind, gfx, 1);
            break;
        case Op::nothing: {
            // A G_NOOP's tag is w0 bits 16 to 23, as Gnoop reads it; an owner, part or anchor marker ends the model,
            // so that a model's draws have one owner and one anchor.
            const uint32_t tag = (w0 >> 16) & 0xFF;
            const Op marker = byte != G_NOOP               ? Op::nothing
                              : tag == SL_EMU64_TAG_OWNER  ? Op::owner
                              : tag == SL_EMU64_TAG_PART   ? Op::part
                              : tag == SL_EMU64_TAG_ANCHOR ? Op::anchor
                                                           : Op::nothing;
            ok = (marker == Op::nothing || end_model(op)) && add(marker, gfx, 1);
            break;
        }
        case Op::hole:
        case Op::gx_list:
        case Op::owner:
        case Op::part:
        case Op::anchor: ok = add(Op::nothing, gfx, 1); break;
        }
        if (!ok)
            return false;
        read += commands;
        gfx += commands;
        if (reinterpret_cast<uintptr_t>(gfx) > read_end_)
            read_end_ = reinterpret_cast<uintptr_t>(gfx);
        if (stop)
            return finish();
    }
}

} // namespace

namespace sonar::emu64 {

Vertex read_vertex(const void* at, bool texgen) {
    const auto* src = static_cast<const unsigned char*>(at);
    int16_t ob[3], tc[2];
    uint16_t flag;
    int8_t nrm[3];
    std::memcpy(ob, src, sizeof ob);
    std::memcpy(&flag, src + 6, sizeof flag);
    std::memcpy(tc, src + 8, sizeof tc);
    std::memcpy(nrm, src + 12, sizeof nrm);
    Vertex v{};
    for (int k = 0; k < 3; ++k) {
        v.position[k] = static_cast<float>(ob[k]);
        v.normal[k] = static_cast<float>(nrm[k]);
    }
    if (texgen) { // PSVECNormalize
        const float scale =
            1.0f / std::sqrt(v.normal[0] * v.normal[0] + v.normal[1] * v.normal[1] + v.normal[2] * v.normal[2]);
        for (float& c : v.normal)
            c *= scale;
    }
    std::memcpy(v.color, src + 12, sizeof v.color);
    v.texcoord[0] = static_cast<float>(tc[0]);
    v.texcoord[1] = static_cast<float>(tc[1]);
    v.flag = texgen ? 0 : static_cast<uint8_t>(flag & MTX_NONSHARED);
    return v;
}

bool StaticRanges::add(uintptr_t begin, uintptr_t end) { return begin < end && ranges_.push_back(Range{begin, end}); }

const Range* StaticRanges::find(uintptr_t begin, uintptr_t end) const {
    for (const Range& r : ranges_)
        if (begin <= end && begin >= r.begin && end <= r.end)
            return &r;
    return nullptr;
}

Program::~Program() {
    for (const Model& m : models) {
        sl_model_release(m.model);
        sl_mesh_release(m.mesh);
    }
}

bool compile(Program& program, const StaticRanges& ranges, const sl_emu64_gfx* list, bool texgen) {
    Compiler compiler(program, ranges);
    if (!compiler.run(list, texgen) || !program.capture_order.resize(program.captures.size()))
        return false;
    for (uint32_t c = 0; c < program.capture_order.size(); ++c)
        program.capture_order[c] = c;
    // The index breaks ties, so the order is std::stable_sort's without the buffer it takes from the global operator
    // new, which a port may give its game's heap.
    std::sort(program.capture_order.begin(), program.capture_order.end(), [&](uint32_t a, uint32_t b) {
        const uint32_t op_a = program.captures[a].op, op_b = program.captures[b].op;
        return op_a != op_b ? op_a < op_b : a < b;
    });
    return true;
}

uint64_t hash_ranges(const Program& program) {
    uint64_t h = 0x243f6a8885a308d3ull;
    if (program.ranges.empty())
        return h;
    // The commands by their words, leaving out the padding between them.
    const Range& commands = program.ranges[0];
    const auto* gfx = reinterpret_cast<const sl_emu64_gfx*>(commands.begin);
    for (size_t i = 0, n = (commands.end - commands.begin) / sizeof *gfx; i < n; ++i) {
        h ^= uint64_t{gfx[i].w0} + 0x9e3779b97f4a7c15ull;
        h = (h * 0xbf58476d1ce4e5b9ull) ^ (h >> 31);
        h ^= static_cast<uint64_t>(gfx[i].w1) + 0x9e3779b97f4a7c15ull;
        h = (h * 0x94d049bb133111ebull) ^ (h >> 31);
    }
    for (size_t i = 1; i < program.ranges.size(); ++i) {
        const Range& r = program.ranges[i];
        h = sl_hash_xxh3(reinterpret_cast<const void*>(r.begin), r.end - r.begin, h);
    }
    h = (h ^ (h >> 30)) * 0xbf58476d1ce4e5b9ull;
    h = (h ^ (h >> 27)) * 0x94d049bb133111ebull;
    return h ^ (h >> 31);
}

ProgramCache::~ProgramCache() {
    drop_all();
    drop_transients();
    mem_delete(transient_);
}

void ProgramCache::drop_transient(uint64_t key) {
    Transient** found = transient_programs_.find(key);
    if (!found)
        return;
    mem_delete((*found)->program);
    mem_delete(*found);
    transient_programs_.erase(key);
}

void ProgramCache::drop_transients() {
    for (auto entry : transient_programs_) {
        mem_delete(entry.value->program);
        mem_delete(entry.value);
    }
    transient_programs_.clear();
}

bool ProgramCache::keep(uint64_t key, Program* program) {
    if (transient_programs_.size() >= transient_limit)
        drop_transients();
    Transient* t = mem_new<Transient>();
    if (!t)
        return false;
    const auto* gfx = program->list;
    const size_t n = (program->end - reinterpret_cast<uintptr_t>(gfx)) / sizeof *gfx;
    if (!t->commands.reserve(n)) {
        mem_delete(t);
        return false;
    }
    (void)t->commands.resize(n); // reserved
    std::memcpy(static_cast<void*>(t->commands.data()), gfx, n * sizeof *gfx);
    // The second words the compile read: a draw's commands', and G_GEOMETRYMODE's for texture generation.
    if (!t->second_read.resize(n, uint8_t{0})) {
        mem_delete(t);
        return false;
    }
    for (const Operation& op : program->operations) {
        const auto at = static_cast<size_t>(op.gfx - gfx);
        if (op.commands == 0 || at >= n) // the compiler's own jump
            continue;
        if (op.kind == Op::draw)
            std::fill_n(t->second_read.data() + at, std::min<size_t>(op.commands, n - at), uint8_t{1});
        else if (op.kind == Op::state && command_byte(*op.gfx) == G_GEOMETRYMODE)
            t->second_read[at] = 1;
    }
    t->program = program;
    t->task = task_;
    if (!transient_programs_.try_emplace(key, t).inserted) {
        mem_delete(t);
        return false;
    }
    return true;
}

void ProgramCache::begin_task() {
    ++task_;
    Vector<uint64_t> stale;
    for (auto entry : transient_programs_) {
        if (entry.value->task + 2 < task_ && !stale.push_back(entry.key)) {
            drop_transients();
            return;
        }
    }
    for (const uint64_t key : stale)
        drop_transient(key);
}

void ProgramCache::drop_all() {
    invalidate_fast();
    for (auto entry : programs_)
        mem_delete(entry.value);
    programs_.clear();
}

Program* ProgramCache::find(const sl_emu64_gfx* list, bool texgen) {
    const uint64_t key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(list)) << 1 | (texgen ? 1u : 0u);
    const size_t fslot = static_cast<size_t>((key * 0x9e3779b97f4a7c15ull) >> 58);
    if (!validate_ && fast_[fslot].program && fast_[fslot].key == key)
        return fast_[fslot].program;
    if (Program** found = programs_.find(key)) {
        Program* program = *found;
        if (program->generation == generation_ && !validate_) {
            fast_[fslot] = {key, program};
            return program;
        }
        program->generation = generation_;
        if (hash_ranges(*program) == program->hash) {
            if (!validate_)
                fast_[fslot] = {key, program};
            return program;
        }
        ++changed_;
        for (const Range& r : program->ranges)
            forget(r.begin, r.end);
        if (fast_[fslot].program == program)
            fast_[fslot].program = nullptr;
        mem_delete(program);
        programs_.erase(key);
        (void)dropped_.try_emplace(key, uint8_t{0}); // out of memory, its compile is not counted as a recompile
    }
    if (Transient** found = transient_programs_.find(key)) {
        Transient* t = *found;
        const auto start = reinterpret_cast<uintptr_t>(list);
        bool same = ranges_.find(start, start + sizeof *list) == nullptr;
        // Each first word, and each second word the compile read; the padding between them is never compared.
        if (same) {
            const sl_emu64_gfx* kept = t->commands.data();
            const uint8_t* read = t->second_read.data();
            for (size_t i = 0, n = t->commands.size(); i < n; ++i) {
                if (list[i].w0 != kept[i].w0 || (read[i] && list[i].w1 != kept[i].w1)) {
                    same = false;
                    break;
                }
            }
        }
        if (same) {
            ++transients_;
            t->task = task_;
            return t->program;
        }
        drop_transient(key);
    }
    Program* program = mem_new<Program>();
    if (!program)
        return nullptr;
    if (!compile(*program, ranges_, list, texgen)) {
        mem_delete(program);
        return nullptr;
    }
    ++compiled_;
    if (dropped_.erase(key))
        ++recompiled_;
    program->generation = generation_;
    program->serial = ++serial_;
    if (program->transient) {
        ++transients_;
        mem_delete(transient_);
        transient_ = nullptr;
        if (!keep(key, program))
            transient_ = program;
        return program;
    }
    if (!programs_.try_emplace(key, program).inserted) {
        mem_delete(program);
        return nullptr;
    }
    if (!validate_)
        fast_[fslot] = {key, program};
    return program;
}

void ProgramCache::mark_written(uintptr_t begin, uintptr_t end) {
    forget(begin, end);
    struct Dropped {
        uint64_t serial;
        uint64_t key;
    };
    Vector<Dropped> dropped;
    for (auto entry : programs_) {
        for (const Range& r : entry.value->ranges) {
            if (r.begin < end && begin < r.end) {
                if (!dropped.push_back({entry.value->serial, entry.key})) {
                    for (auto kept : programs_)
                        (void)dropped_.try_emplace(kept.key, uint8_t{0});
                    drop_all();
                    return;
                }
                break;
            }
        }
    }
    if (!dropped.empty())
        invalidate_fast();
    // The map's order follows the keys' host addresses; compile order does not.
    std::sort(dropped.begin(), dropped.end(), [](const Dropped& a, const Dropped& b) { return a.serial < b.serial; });
    for (const Dropped& d : dropped) {
        mem_delete(*programs_.find(d.key));
        programs_.erase(d.key);
        (void)dropped_.try_emplace(d.key, uint8_t{0});
    }
}

bool ProgramCache::remembered(const sl_emu64_gfx* command) const {
    return remembered_.contains(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(command)));
}

bool ProgramCache::remember(const sl_emu64_gfx* command) {
    return remembered_.try_emplace(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(command)), uint8_t{0}).value !=
           nullptr;
}

// Forgets the commands remembered in [begin, end); all of them when out of memory.
void ProgramCache::forget(uintptr_t begin, uintptr_t end) {
    Vector<uint64_t> forgotten;
    for (auto entry : remembered_) {
        if (entry.key >= begin && entry.key < end && !forgotten.push_back(entry.key)) {
            remembered_.clear();
            return;
        }
    }
    for (const uint64_t key : forgotten)
        remembered_.erase(key);
}

} // namespace sonar::emu64
