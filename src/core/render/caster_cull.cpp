// SPDX-License-Identifier: GPL-3.0-or-later
#include "render/caster_cull.hpp"

#include "render/classes.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace sonar::render {

namespace {

constexpr uint32_t none = UINT32_MAX;
constexpr double infinity = std::numeric_limits<double>::infinity();

// The room left for what the GPU rounds, past what the boxes hold exactly:
// - turn_slack: of a turn's rotation and scale, for the GPU's quaternion that is not quite unit;
// - finish_share: of g on each side of a finished box, for the rounding of the transforms that made it;
// - term_share: of g a term of a weighted sum, twice a float's epsilon;
// - round_share: of the light's clip of a point, a share of what its magnitudes sum to (CascadeCull), some thirty
//   floats' epsilons for the record's matrices, their product and the caster matrix's.
constexpr double turn_slack = 1e-5;
constexpr double finish_share = 1e-5;
constexpr double term_share = 1.2e-7;
constexpr double round_share = 4e-6;
// A cascade's depth margin past round_share's, as a share of the map's depth range.
constexpr double depth_margin = 1e-6;

SweepBox place_rows(const double (&w)[3][4], const SweepBox& box) {
    SweepBox out;
    if (box.empty)
        return out;
    double mid[3], half[3];
    for (int k = 0; k < 3; ++k) {
        mid[k] = (box.lo[k] + box.hi[k]) * 0.5;
        half[k] = (box.hi[k] - box.lo[k]) * 0.5;
    }
    for (int j = 0; j < 3; ++j) {
        double c = w[j][3], r = 0.0, g = std::fabs(w[j][3]);
        for (int k = 0; k < 3; ++k) {
            c += w[j][k] * mid[k];
            r += std::fabs(w[j][k]) * half[k];
            g += std::fabs(w[j][k]) * box.g;
        }
        out.lo[j] = c - r;
        out.hi[j] = c + r;
        out.g = std::max(out.g, g);
    }
    out.empty = false;
    return out;
}

void grow(float (&lo)[3], float (&hi)[3], const float (&p)[3]) {
    for (int k = 0; k < 3; ++k) {
        lo[k] = std::min(lo[k], p[k]);
        hi[k] = std::max(hi[k], p[k]);
    }
}

void grow_joint(Vector<float>& joints, uint32_t joint, const float (&p)[3]) {
    float* box = joints.data() + size_t{joint} * 6;
    for (int k = 0; k < 3; ++k) {
        box[k] = std::min(box[k], p[k]);
        box[3 + k] = std::max(box[3 + k], p[k]);
    }
}

} // namespace

SweepBox local_box(const float (&lo)[3], const float (&hi)[3]) {
    SweepBox out;
    for (int k = 0; k < 3; ++k) {
        if (!(lo[k] <= hi[k]))
            return out;
        out.lo[k] = lo[k];
        out.hi[k] = hi[k];
        out.g = std::max({out.g, std::fabs(out.lo[k]), std::fabs(out.hi[k])});
    }
    out.empty = false;
    return out;
}

SweepBox place_box(const sl_mat34& w, const SweepBox& box) { return apply_piece(place_piece(w), box); }

void merge_box(SweepBox& into, const SweepBox& b) {
    if (b.empty)
        return;
    if (into.empty) {
        into = b;
        return;
    }
    for (int k = 0; k < 3; ++k) {
        into.lo[k] = std::min(into.lo[k], b.lo[k]);
        into.hi[k] = std::max(into.hi[k], b.hi[k]);
    }
    into.g = std::max(into.g, b.g);
}

SweepPiece place_piece(const sl_mat34& w) {
    SweepPiece p;
    for (int j = 0; j < 3; ++j)
        for (int k = 0; k < 4; ++k)
            p.m0[j][k] = w.m[j][k];
    return p;
}

SweepPiece turn_piece(const Trs& a, const Trs& c) {
    // As pack_transform packs the pair and blend.hlsli's slerp_at runs it: from q_a along the shorter arc to b_near,
    // whose chord from q_a grows along it. A rotation's distance from R(q_a) is at most twice its quaternion's from
    // q_a.
    const BlendRotations rotations = blend_rotations(a, c);
    const SlerpPair pair = slerp_pair(rotations.a, rotations.b);
    SweepPiece p;
    p.turn = true;
    double q[4] = {pair.a.x, pair.a.y, pair.a.z, pair.a.w};
    const double length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (!(length > 0.0)) {
        p.e = infinity;
        return p;
    }
    for (double& v : q)
        v /= length;
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const double r[3][3] = {{1.0 - 2.0 * (y * y + z * z), 2.0 * (x * y - w * z), 2.0 * (x * z + w * y)},
                            {2.0 * (x * y + w * z), 1.0 - 2.0 * (x * x + z * z), 2.0 * (y * z - w * x)},
                            {2.0 * (x * z - w * y), 2.0 * (y * z + w * x), 1.0 - 2.0 * (x * x + y * y)}};
    const double d[4] = {double{pair.b_near.x} - pair.a.x, double{pair.b_near.y} - pair.a.y,
                         double{pair.b_near.z} - pair.a.z, double{pair.b_near.w} - pair.a.w};
    p.e = 2.0 * std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2] + d[3] * d[3]) + turn_slack;
    const double ta[3] = {a.translation.x, a.translation.y, a.translation.z};
    const double tc[3] = {c.translation.x, c.translation.y, c.translation.z};
    const double sa[3] = {a.scale.x, a.scale.y, a.scale.z};
    const double sc[3] = {c.scale.x, c.scale.y, c.scale.z};
    for (int j = 0; j < 3; ++j) {
        for (int k = 0; k < 3; ++k) {
            p.m0[j][k] = r[j][k] * sa[k];
            p.m1[j][k] = r[j][k] * sc[k];
        }
        p.m0[j][3] = ta[j];
        p.m1[j][3] = tc[j];
        p.t_lo[j] = std::min(ta[j], tc[j]);
        p.t_hi[j] = std::max(ta[j], tc[j]);
        p.s_max[j] = std::max(std::fabs(sa[j]), std::fabs(sc[j]));
    }
    return p;
}

SweepBox apply_piece(const SweepPiece& piece, const SweepBox& box) {
    if (!piece.turn || box.empty)
        return place_rows(piece.m0, box);
    // M(t) p = T(t) + R(q_a) (S(t) p) + (R(q(t)) - R(q_a)) (S(t) p): the first two lerp from m0 p to m1 p, and the
    // last is at most e times |S(t) p|, which is at most rho; and T(t) + R(q(t)) (S(t) p) is within rho of T(t).
    SweepBox out = place_rows(piece.m0, box);
    merge_box(out, place_rows(piece.m1, box));
    double rho = 0.0, scaled = 0.0, t_most = 0.0;
    for (int k = 0; k < 3; ++k) {
        const double s = piece.s_max[k] * std::max(std::fabs(box.lo[k]), std::fabs(box.hi[k]));
        rho += s * s;
        scaled += piece.s_max[k];
        t_most = std::max({t_most, std::fabs(piece.t_lo[k]), std::fabs(piece.t_hi[k])});
    }
    rho = (1.0 + turn_slack) * std::sqrt(rho);
    const double reach = piece.e * rho;
    for (int j = 0; j < 3; ++j) {
        out.lo[j] = std::max(out.lo[j] - reach, piece.t_lo[j] - rho);
        out.hi[j] = std::min(out.hi[j] + reach, piece.t_hi[j] + rho);
    }
    out.g = t_most + (1.0 + turn_slack) * scaled * box.g;
    return out;
}

SweepBox turn_box(const Trs& a, const Trs& c, const SweepBox& box) { return apply_piece(turn_piece(a, c), box); }

SweepBox weigh_box(const SweepBox& box, double sum_lo, double sum_hi, double sum_abs, uint32_t most_terms) {
    // Each vertex is sum w_i x_i, x_i in the box: (sum w_i) c + sum w_i (x_i - c), the last at most sum |w_i| h.
    SweepBox out;
    if (box.empty)
        return out;
    out.g = sum_abs * box.g;
    const double pad = (most_terms + 2.0) * term_share * out.g;
    for (int k = 0; k < 3; ++k) {
        const double c = (box.lo[k] + box.hi[k]) * 0.5, h = (box.hi[k] - box.lo[k]) * 0.5;
        out.lo[k] = std::min(sum_lo * c, sum_hi * c) - sum_abs * h - pad;
        out.hi[k] = std::max(sum_lo * c, sum_hi * c) + sum_abs * h + pad;
    }
    out.empty = false;
    return out;
}

CullBox finish_box(const SweepBox& box) {
    CullBox out;
    if (box.empty || !std::isfinite(box.g))
        return out;
    const double pad = finish_share * box.g;
    for (int k = 0; k < 3; ++k) {
        const double lo = box.lo[k] - pad, hi = box.hi[k] + pad;
        float l = static_cast<float>(lo), h = static_cast<float>(hi);
        if (static_cast<double>(l) > lo)
            l = std::nextafter(l, -std::numeric_limits<float>::infinity());
        if (static_cast<double>(h) < hi)
            h = std::nextafter(h, std::numeric_limits<float>::infinity());
        if (!std::isfinite(l) || !std::isfinite(h) || !(l <= h))
            return {};
        out.lo[k] = l;
        out.hi[k] = h;
    }
    float g = static_cast<float>(box.g);
    if (static_cast<double>(g) < box.g)
        g = std::nextafter(g, std::numeric_limits<float>::infinity());
    if (!std::isfinite(g))
        return {};
    out.g = g;
    out.bounded = true;
    return out;
}

bool mesh_bounds(const Mesh& mesh, const void* vertices, const uint32_t* term_starts, const sl_mesh_term* terms,
                 MeshBounds& out, const float* morph_positions) {
    out = MeshBounds{};
    constexpr float far = std::numeric_limits<float>::infinity();
    constexpr uint32_t joint_count = 256; // a joint is a byte, and sl_mesh_create refuses a term's above 255
    const sl_vertex_attribute* attrs = mesh_attributes(mesh);
    const sl_vertex_attribute* position = mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_POSITION);
    const sl_vertex_attribute* joints = mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_JOINTS);
    const sl_vertex_attribute* weights =
        joints ? mesh_attribute(attrs, mesh.attribute_count, SL_VERTEX_WEIGHTS) : nullptr;
    // A mesh with morph targets draws from a morphed mirror (GpuSink::morph_frame), so its bounds need the target
    // deltas as well.
    if (mesh.vertex_count == 0 || (mesh.morph_target_count && !morph_positions))
        return false;
    // Every joint's box while they are read, kept to the highest joint at the end.
    const bool jointed = mesh.terms || joints;
    Vector<float> boxes;
    if (jointed) {
        if (!boxes.resize(size_t{joint_count} * 6))
            return false;
        for (uint32_t j = 0; j < joint_count; ++j)
            for (size_t k = 0; k < 3; ++k) {
                boxes[size_t{j} * 6 + k] = far;
                boxes[size_t{j} * 6 + 3 + k] = -far;
            }
    }
    uint32_t highest = 0;
    double sum_lo = infinity, sum_hi = -infinity, sum_abs = 0.0;
    uint32_t most = 0;
    // A vertex's weights, of nonzero weight, summed.
    const auto weigh = [&](double sum, double magnitude, uint32_t n) {
        sum_lo = std::min(sum_lo, sum);
        sum_hi = std::max(sum_hi, sum);
        sum_abs = std::max(sum_abs, magnitude);
        most = std::max(most, n);
    };
    if (mesh.terms) {
        if (!term_starts || (mesh.term_count && !terms))
            return false;
        for (uint32_t v = 0; v < mesh.vertex_count; ++v) {
            const uint32_t start = term_starts[v], end = term_starts[v + 1];
            if (start > end || end > mesh.term_count)
                return false;
            double sum = 0.0, magnitude = 0.0;
            uint32_t n = 0;
            for (uint32_t t = start; t < end; ++t) {
                const sl_mesh_term& term = terms[t];
                if (!std::isfinite(term.weight))
                    return false;
                if (term.weight == 0.0f)
                    continue;
                const float p[3] = {term.position[0], term.position[1], term.position[2]};
                if (term.joint >= joint_count || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2]))
                    return false;
                grow_joint(boxes, term.joint, p);
                highest = std::max(highest, term.joint);
                sum += term.weight;
                magnitude += std::fabs(term.weight);
                ++n;
            }
            weigh(sum, magnitude, n);
        }
        out.weighed = true;
    } else {
        if (!vertices || !position || !shape_position(static_cast<uint32_t>(position->format)))
            return false;
        const uint32_t stride = mesh.vertex_stride;
        if ((joints && joints->offset + 4u > stride) ||
            (weights && (!weights_format(static_cast<uint32_t>(weights->format)) ||
                         weights->offset + vertex_format_size(weights->format) > stride)))
            return false;
        const auto* data = static_cast<const uint8_t*>(vertices);
        out.lo[0] = out.lo[1] = out.lo[2] = far;
        out.hi[0] = out.hi[1] = out.hi[2] = -far;
        for (uint32_t v = 0; v < mesh.vertex_count; ++v) {
            const uint8_t* vertex = data + size_t{v} * stride;
            float p[3];
            if (!read_position(vertex + position->offset, static_cast<uint32_t>(position->format), p))
                return false;
            if (!joints) {
                grow(out.lo, out.hi, p);
            } else if (!weights) {
                const uint32_t joint = vertex[joints->offset];
                grow_joint(boxes, joint, p);
                highest = std::max(highest, joint);
            } else {
                float w[4];
                vertex_weights(vertex + weights->offset, static_cast<uint32_t>(weights->format), w);
                double sum = 0.0, magnitude = 0.0;
                uint32_t n = 0;
                for (uint32_t i = 0; i < 4; ++i) {
                    if (!std::isfinite(w[i]))
                        return false;
                    if (w[i] == 0.0f)
                        continue;
                    const uint32_t joint = vertex[joints->offset + i];
                    grow_joint(boxes, joint, p);
                    highest = std::max(highest, joint);
                    sum += w[i];
                    magnitude += std::fabs(w[i]);
                    ++n;
                }
                weigh(sum, magnitude, n);
            }
        }
        out.weighed = weights != nullptr;
    }
    if (jointed && !out.joints.assign(boxes.data(), size_t{highest + 1} * 6))
        return false;
    if (out.weighed) {
        // Sums in floats, rounded outward so the box holds them.
        out.sum_lo = static_cast<float>(sum_lo);
        if (static_cast<double>(out.sum_lo) > sum_lo)
            out.sum_lo = std::nextafter(out.sum_lo, -far);
        out.sum_hi = static_cast<float>(sum_hi);
        if (static_cast<double>(out.sum_hi) < sum_hi)
            out.sum_hi = std::nextafter(out.sum_hi, far);
        out.sum_abs = static_cast<float>(sum_abs);
        if (static_cast<double>(out.sum_abs) < sum_abs)
            out.sum_abs = std::nextafter(out.sum_abs, far);
        out.most_terms = std::max<uint32_t>(most, 1u);
        if (!std::isfinite(out.sum_lo) || !std::isfinite(out.sum_hi) || !std::isfinite(out.sum_abs))
            return false;
    }
    if (mesh.morph_target_count) {
        const uint32_t elements = mesh.terms ? mesh.term_count : mesh.vertex_count;
        if (!out.morph_deltas.resize(size_t{mesh.morph_target_count} * 6))
            return false;
        for (uint32_t t = 0; t < mesh.morph_target_count; ++t) {
            float* box = out.morph_deltas.data() + size_t{t} * 6;
            if (elements == 0) {
                for (size_t k = 0; k < 6; ++k)
                    box[k] = 0.0f;
                continue;
            }
            box[0] = box[1] = box[2] = far;
            box[3] = box[4] = box[5] = -far;
            const float* deltas = morph_positions + size_t{t} * elements * 3;
            for (uint32_t e = 0; e < elements; ++e) {
                const float dx = deltas[size_t{e} * 3 + 0];
                const float dy = deltas[size_t{e} * 3 + 1];
                const float dz = deltas[size_t{e} * 3 + 2];
                if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz))
                    return false;
                box[0] = std::min(box[0], dx);
                box[1] = std::min(box[1], dy);
                box[2] = std::min(box[2], dz);
                box[3] = std::max(box[3], dx);
                box[4] = std::max(box[4], dy);
                box[5] = std::max(box[5], dz);
            }
        }
    }
    out.boxed = true;
    return true;
}

bool Sweeper::take(const Frame& current, const Frame* previous, const Pairing& pairing) {
    held_ = false;
    const uint32_t count = current.xform_count;
    const uint32_t shifts = previous ? pairing.shift_count : 0u;
    if (!match_.resize(count) || !relative_.resize(count) || !hold_.resize(count) || !restart_at_.resize(count) ||
        !shift_at_.resize(count) || !motions_.resize(count) || !restarts_.resize(pairing.restart_count) ||
        !shifts_.resize(shifts))
        return false;
    if (pairing.match)
        std::memcpy(match_.data(), pairing.match, size_t{count} * sizeof(uint32_t));
    else
        std::fill(match_.data(), match_.data() + count, none);
    if (pairing.relative)
        std::memcpy(relative_.data(), pairing.relative, count);
    else
        std::fill(relative_.data(), relative_.data() + count, uint8_t{0});
    if (pairing.hold)
        std::memcpy(hold_.data(), pairing.hold, count);
    else
        std::fill(hold_.data(), hold_.data() + count, uint8_t{0});
    std::fill(restart_at_.data(), restart_at_.data() + count, none);
    for (uint32_t k = 0; k < pairing.restart_count; ++k) {
        const uint32_t i = pairing.restart_list[k];
        if (i < count) {
            restart_at_[i] = k;
            restarts_[k] = pairing.restarts[i];
        }
    }
    std::fill(shift_at_.data(), shift_at_.data() + count, none);
    for (uint32_t k = 0; k < shifts; ++k) {
        shifts_[k] = pairing.shifts[k];
        if (pairing.shifts[k].xform < count)
            shift_at_[pairing.shifts[k].xform] = k; // the last wins, as pack_inputs writes them
    }
    std::fill(motions_.data(), motions_.data() + count, Motion{});
    pieces_.clear();
    current_ = &current;
    previous_ = previous;
    serial_ = current.serial;
    previous_serial_ = previous ? previous->serial : 0;
    count_ = count;
    held_ = true;
    return true;
}

void Sweeper::retake(const Frame& current, const Frame* previous) {
    if (holds(current.serial, previous ? previous->serial : 0)) {
        current_ = &current;
        previous_ = previous;
    }
}

bool Sweeper::add_place(const sl_mat34& w) { return pieces_.push_back(place_piece(w)); }

bool Sweeper::add_turn(const Trs& a, const Trs& c) { return pieces_.push_back(turn_piece(a, c)); }

bool Sweeper::motion(uint32_t i) {
    Motion& m = motions_[i];
    if (m.state)
        return m.state == 1;
    m.state = 2;
    const Frame& cur = *current_;
    if (i >= cur.xforms.size())
        return false;
    const XformRecord& x = cur.xforms[i];
    const auto first = static_cast<uint32_t>(pieces_.size());
    // Its own world, at alpha 1 and wherever it does not blend; then its previous one at alpha 0.
    if (!add_place(x.world))
        return false;
    const uint32_t p = match_[i];
    m.first = first;
    if (p == none || !previous_) {
        m.direct = 1;
        m.state = 1;
        return true;
    }
    const Frame& prev = *previous_;
    if (p >= prev.xform_count || p >= prev.xforms.size() || !add_place(prev.xforms[p].world))
        return false;
    const uint32_t shift = shift_at_[i];
    if (x.flags & SL_XFORM_LERP) {
        // Element by element, from its previous matrix moved by a wrapped scroll's whole repeats, as blend_pass.hlsli
        // adds them.
        if (shift != none) {
            sl_mat34 before = prev.xforms[p].world;
            before.m[0][3] = before.m[0][3] + shifts_[shift].s;
            before.m[1][3] = before.m[1][3] + shifts_[shift].t;
            if (!add_place(before))
                return false;
        }
        m.direct = static_cast<uint8_t>(pieces_.size() - first);
        m.state = 1;
        return true;
    }
    if (shift != none)
        return false; // a shift where a turn's translation is packed
    const bool relative = relative_[i] != 0;
    const Vector<Trs>& now = relative ? cur.local : cur.trs;
    const Vector<Trs>& before = relative ? prev.local : prev.trs;
    if (i >= now.size() || p >= before.size())
        return false;
    const auto direct = static_cast<uint8_t>(pieces_.size() - first);
    const Trs& c = now[i];
    const Trs& a = hold_[i] == 1 ? c : before[p];
    if (hold_[i] == 2) {
        // A restart's parts (restart_ends): toward x1, the pose held at s1, and from x2.
        if (restart_at_[i] == none)
            return false;
        const Restart& r = restarts_[restart_at_[i]];
        const Trs held = mix_trs(a, r.x1, r.s1);
        if (!add_turn(a, r.x1) || !add_turn(held, held) || !add_turn(r.x2, c))
            return false;
    } else if (!add_turn(a, c)) {
        return false;
    }
    if (relative) {
        if (x.root == 0 || x.root - 1 >= count_ || x.root - 1 == i)
            return false;
        m.root = x.root - 1;
        m.direct = direct;
        m.local = static_cast<uint8_t>(pieces_.size() - first - direct);
    } else {
        m.direct = static_cast<uint8_t>(pieces_.size() - first);
    }
    m.state = 1;
    return true;
}

bool Sweeper::sweep(uint32_t i, const SweepBox& box, SweepBox& out) {
    out = {};
    if (!held_ || i >= count_ || box.empty || !motion(i))
        return false;
    const Motion m = motions_[i];
    if (m.local) {
        // A joint between the ticks is its root's world at the alpha times its local blend.
        if (!motion(m.root))
            return false;
        const Motion root = motions_[m.root];
        if (root.local)
            return false; // blend_pass.hlsli takes a root for a world transform
        SweepBox local;
        for (uint32_t l = 0; l < m.local; ++l)
            merge_box(local, apply_piece(pieces_[m.first + m.direct + l], box));
        for (uint32_t d = 0; d < root.direct; ++d)
            merge_box(out, apply_piece(pieces_[root.first + d], local));
    }
    for (uint32_t d = 0; d < m.direct; ++d)
        merge_box(out, apply_piece(pieces_[m.first + d], box));
    return !out.empty;
}

bool cascade_cull(const sl_mat44& world_clip, const float (&matrix)[4][4], bool depth_clamp, uint32_t side,
                  CascadeCull& out) {
    if (side == 0)
        return false;
    CascadeCull c;
    double s[4], t[4];
    for (int i = 0; i < 4; ++i) {
        s[i] = t[i] = 0.0;
        for (int j = 0; j < 4; ++j) {
            double p = 0.0, a = 0.0;
            for (int k = 0; k < 4; ++k) {
                const double m = matrix[i][k], v = world_clip.m[k][j];
                if (!std::isfinite(m) || !std::isfinite(v))
                    return false;
                p += m * v;
                a += std::fabs(m) * std::fabs(v);
            }
            if (i < 3)
                c.rows[i][j] = p;
            (j < 3 ? s[i] : t[i]) += a;
        }
    }
    const double texels = 2.0 / side;
    for (int i = 0; i < 3; ++i) {
        c.scale[i] = round_share * (s[i] + s[3]);
        c.fixed[i] = round_share * (t[i] + t[3]) + (i < 2 ? texels : depth_margin);
    }
    c.clamp = depth_clamp;
    out = c;
    return true;
}

bool cascade_reaches(const CascadeCull& cull, const CullBox& box) {
    if (!box.bounded)
        return true;
    double mid[3], half[3];
    for (int k = 0; k < 3; ++k) {
        mid[k] = (double{box.lo[k]} + box.hi[k]) * 0.5;
        half[k] = (double{box.hi[k]} - box.lo[k]) * 0.5;
    }
    for (int i = 0; i < 3; ++i) {
        const double (&row)[4] = cull.rows[i];
        const double c = row[3] + row[0] * mid[0] + row[1] * mid[1] + row[2] * mid[2];
        const double r = std::fabs(row[0]) * half[0] + std::fabs(row[1]) * half[1] + std::fabs(row[2]) * half[2];
        const double margin = cull.scale[i] * box.g + cull.fixed[i];
        const double lo = c - r, hi = c + r;
        if (!(lo == lo) || !(hi == hi))
            return true;
        // x and y beyond the map's sides; z beyond its far plane, which writes the far depth it was cleared to or
        // nothing, or without clamping before its near plane, which clips.
        if (lo > 1.0 + margin)
            return false;
        if (i < 2 ? hi < -1.0 - margin : !cull.clamp && hi < -margin)
            return false;
    }
    return true;
}

bool cascade_ndc_bounds(const CascadeCull& cull, const CullBox& box, double (&x_ndc)[2], double (&y_ndc)[2]) {
    if (!box.bounded)
        return false;
    double mid[3], half[3];
    for (int k = 0; k < 3; ++k) {
        mid[k] = (double{box.lo[k]} + box.hi[k]) * 0.5;
        half[k] = (double{box.hi[k]} - box.lo[k]) * 0.5;
    }
    for (int i = 0; i < 2; ++i) {
        const double (&row)[4] = cull.rows[i];
        const double c = row[3] + row[0] * mid[0] + row[1] * mid[1] + row[2] * mid[2];
        const double r = std::fabs(row[0]) * half[0] + std::fabs(row[1]) * half[1] + std::fabs(row[2]) * half[2];
        const double margin = cull.scale[i] * box.g + cull.fixed[i];
        const double lo = c - r - margin, hi = c + r + margin;
        if (!(lo == lo) || !(hi == hi))
            return false;
        double (&out)[2] = i == 0 ? x_ndc : y_ndc;
        out[0] = lo;
        out[1] = hi;
    }
    return true;
}

} // namespace sonar::render
