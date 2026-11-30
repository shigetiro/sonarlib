// SPDX-License-Identifier: GPL-3.0-or-later
// The skinning check: each vertex of a chunk model's GPU sections as core's skinning draws it from the joints a draw
// sets (joint_world), against the console's sum of its cache entry's writes (evaluate), both in eye space.
#include "compile.hpp"
#include "draw.hpp"

#include <sonar/base/sized.h>
#include <sonar/base/vector.hpp>

#include <cmath>

namespace sonar::ninja {
namespace {

// a's point p, or with point false its vector p, by its rows.
void apply(const sl_mat34& a, const float* p, bool point, float* out) {
    for (int r = 0; r < 3; ++r)
        out[r] = a.m[r][0] * p[0] + a.m[r][1] * p[1] + a.m[r][2] * p[2] + (point ? a.m[r][3] : 0.0f);
}

float distance(const float* a, const float* b) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

} // namespace
} // namespace sonar::ninja

sl_result sl_ninja_model_check_skin(const sl_ninja_model* model, const sl_mat34* matrices, uint32_t matrix_count,
                                    const sl_mat34* view, float tolerance, sl_ninja_skin_check* out) {
    using namespace sonar::ninja;
    if (!model || !matrices || !out || !SL_SIZED_CHECK(sl_ninja_skin_check, out) ||
        matrix_count != model->nodes.size() || !(tolerance >= 0.0f) || !std::isfinite(tolerance))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_mat34 inverse = identity;
    if (view && !invert(*view, inverse))
        return SL_ERROR_INVALID_ARGUMENT;
    const sl_mat34& to_eye = view ? *view : identity;

    sl_ninja_skin_check check{};
    check.struct_size = sizeof check;
    sonar::Vector<sl_mat34> joints;
    sonar::Vector<uint32_t> chain;
    if (!joints.resize(model->joint_count))
        return SL_ERROR_OUT_OF_MEMORY;
    for (uint32_t j = 0; j < model->joint_count; ++j)
        joints[j] = joint_world(*model, matrices, inverse, j);
    for (const Section& s : model->sections) {
        if (s.bits & strip_cpu)
            continue;
        const bool normal = needs_normal(s.path, s.bits);
        for (uint32_t i = 0; i < s.vertex_count; ++i) {
            const Vertex& v = model->vertices[s.first_vertex + i];
            float exact[3], exact_normal[3];
            chain.clear(); // a slot never written leaves it as it is
            if (!evaluate(*model, v.value, matrices, exact, exact_normal, chain))
                return SL_ERROR_OUT_OF_MEMORY;
            // The entry's writers and their weights' sum.
            float total = 0.0f;
            uint32_t writers = 0;
            for (size_t c = 0; c < chain.size(); ++c) {
                const Term& t = model->terms[chain[c]];
                total += t.weight;
                bool seen = false;
                for (size_t e = 0; e < c && !seen; ++e)
                    seen = model->terms[chain[e]].node == t.node;
                writers += seen ? 0u : 1u;
            }
            if (writers > check.most_nodes)
                check.most_nodes = writers;
            if (!chain.empty() && total != 1.0f)
                ++check.partial;
            // Core's sum in world space, each part's joint's transform of its point and normal times its weight, as
            // the terms or the rigid mesh draw it, then the view's.
            float world[3] = {}, world_normal[3] = {};
            for (uint32_t k = 0; k < v.part_count; ++k) {
                const Part& part = model->parts[v.first_part + k];
                const sl_mat34& joint = joints[part.joint];
                float p[3], n[3];
                apply(joint, part.position, true, p);
                apply(joint, part.normal, false, n);
                for (int c = 0; c < 3; ++c) {
                    world[c] += p[c] * part.weight;
                    world_normal[c] += n[c] * part.weight;
                }
            }
            float eye[3], eye_normal[3];
            apply(to_eye, world, true, eye);
            apply(to_eye, world_normal, false, eye_normal);
            const float off = distance(eye, exact);
            const float off_normal = normal ? distance(eye_normal, exact_normal) : 0.0f;
            ++check.vertices;
            if (!(off <= tolerance) || !(off_normal <= tolerance))
                ++check.over;
            if (!(off <= check.position)) {
                check.position = off;
                check.worst = s.first_vertex + i;
            }
            if (!(off_normal <= check.normal))
                check.normal = off_normal;
        }
    }
    SL_SIZED_WRITE(sl_ninja_skin_check, out, check);
    return SL_OK;
}
