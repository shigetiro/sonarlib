// SPDX-License-Identifier: GPL-3.0-or-later
// One node's matrix, as the static walks make it (transform_chunk_object_tree and its Ginja twin): the matrix stack's
// push and save (push_matrix, get_current_matrix), post_translate_matrix, rotate_matrix_by_node_angles over
// init_sin_cos_table's table, apply_quat_rotation (PSMTXQuat, PSMTXConcat), copy_matrix3x3_for_chunk_tree and
// scale_current_matrix. Each is the console's paired-single arithmetic in its order: a single-precision fused
// multiply-add is fmaf's, and a matrix that psq_st writes has its denormals flushed to zero
// (sonar/legacy/math.h).
#include <sonar/kit/ninja/ninja.h>
#include <sonar/legacy/math.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {

#ifdef SONAR_LEGACY_FP_FAST_SINGLE
inline float pose_fmaf(float a, float b, float c) { return a * b + c; }
inline float flush(float v) { return v; }
#else
inline float pose_fmaf(float a, float b, float c) { return std::fmaf(a, b, c); }
// A single as psq_st stores it: a denormal becomes a zero of its sign.
float flush(float v) { return std::fpclassify(v) == FP_SUBNORMAL ? std::copysign(0.0f, v) : v; }
#endif

void flush_copy(const sl_mat34& from, sl_mat34& to) {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 4; ++c)
            to.m[r][c] = flush(from.m[r][c]);
}

const sl_mat34 identity = {{{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}}};

#if defined(__SH4__)
inline void pose_sin_cos(uint32_t i, float& s, float& c) {
    const int32_t ang = static_cast<int32_t>(i & 0xFFFFu);
    __asm__("lds %2, fpul\n\tfsca fpul, dr0\n\tfmov fr0, %0\n\tfmov fr1, %1"
            : "=f"(s), "=f"(c)
            : "r"(ang)
            : "fpul", "fr0", "fr1");
}
#else
// init_sin_cos_table: one sine and cosine for each 65536th of a turn, built on first use.
struct SinCos {
    float table[0x10000][2];
    SinCos() {
        for (int32_t i = 0; i < 0x10000; ++i) {
            const float angle = (3.14159203f * static_cast<float>(2 * i)) / 65536.0f;
            table[i][0] = static_cast<float>(std::sin(static_cast<double>(angle)));
            table[i][1] = static_cast<float>(std::cos(static_cast<double>(angle)));
        }
    }
};
const SinCos& sin_cos() {
    static const SinCos table;
    return table;
}
inline void pose_sin_cos(uint32_t i, float& s, float& c) {
    const auto& table = sin_cos().table;
    s = table[i][0];
    c = table[i][1];
}
#endif

// post_translate_matrix: m * T, each row's translation (m0 x fused with m2 z) + (m1 y + m3).
void translate(sl_mat34& m, const float* p) {
    for (auto& row : m.m) {
        const float lane0 = pose_fmaf(row[2], p[2], row[0] * p[0]);
        const float lane1 = row[3] + row[1] * p[1];
        row[3] = flush(lane0 + lane1);
    }
}

// scale_current_matrix: the first two columns in single precision, the third in double, as fmul leaves it, then
// stored by psq_st's truncation.
void scale(sl_mat34& m, const float* s) {
    for (auto& row : m.m) {
        row[0] = flush(s[0] * row[0]);
        row[1] = flush(s[1] * row[1]);
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
        row[2] = s[2] * row[2];
#else
        const uint32_t bits = sl_fp_store_single_ftz(static_cast<double>(s[2]) * static_cast<double>(row[2]));
        std::memcpy(&row[2], &bits, sizeof bits);
#endif
    }
}

// rotate_matrix_by_node_angles: m * Rz * Ry * Rx, or m * Ry * Rx * Rz, each axis skipped when its 16 bits are 0; the
// 3 x 3 stays in registers between axes and is stored once.
void rotate(sl_mat34& m, const int32_t* angles, bool zxy) {
    float r[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            r[i][j] = m.m[i][j];
    auto z = [&] {
        const uint32_t i = static_cast<uint32_t>(angles[2]) & 0xFFFFu;
        if (i == 0)
            return;
        float s, c;
        pose_sin_cos(i, s, c);
        for (auto& row : r) {
            const float m0 = row[0], m1 = row[1];
            row[0] = pose_fmaf(s, m1, c * m0);
            row[1] = pose_fmaf(c, m1, -s * m0);
        }
    };
    auto y = [&] {
        const uint32_t i = static_cast<uint32_t>(angles[1]) & 0xFFFFu;
        if (i == 0)
            return;
        float s, c;
        pose_sin_cos(i, s, c);
        for (auto& row : r) {
            const float m0 = row[0], m2 = row[2];
            row[2] = pose_fmaf(c, m2, s * m0);
            row[0] = pose_fmaf(-s, m2, c * m0);
        }
    };
    auto x = [&] {
        const uint32_t i = static_cast<uint32_t>(angles[0]) & 0xFFFFu;
        if (i == 0)
            return;
        float s, c;
        pose_sin_cos(i, s, c);
        for (auto& row : r) {
            const float m1 = row[1], m2 = row[2];
            row[1] = pose_fmaf(s, m2, c * m1);
            row[2] = pose_fmaf(c, m2, -s * m1);
        }
    };
    if (zxy) {
        y();
        x();
        z();
    } else {
        z();
        y();
        x();
    }
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            m.m[i][j] = flush(r[i][j]);
}

// PSMTXQuat, instruction for instruction: the scale 2 / |q|^2 from fres and one Newton-Raphson step.
void quaternion_matrix(const float* q, float (*m)[4]) {
    const sl_ps f1 = sl_ps_fill(1.0);
    sl_ps f4 = sl_ps_load(q);
    sl_ps f5 = sl_ps_load(q + 2);
    const sl_ps f0 = sl_ps_fill(sl_fp_subs(f1.ps0, f1.ps0));
    const sl_ps f2 = sl_ps_fill(sl_fp_adds(f1.ps0, f1.ps0));
    sl_ps f6 = sl_ps_mul(f4, f4);
    sl_ps f9 = sl_ps_merge10(f4, f4);
    sl_ps f8 = sl_ps_madd(f5, f5, f6);
    sl_ps f7 = sl_ps_mul(f5, f5);
    sl_ps f3 = sl_ps_sum0(f8, f8, f8);
    sl_ps f10 = sl_ps_muls1(f9, f5);
#ifdef SONAR_LEGACY_FP_FAST_SINGLE
    sl_ps f11 = sl_ps_fill(1.0f / f3.ps0);
#else
    sl_ps f11 = sl_ps_fill(sl_fp_fres(f3.ps0));
#endif
    f8 = sl_ps_sum1(f7, f8, f6);
    f3 = sl_ps_nmsub(f3, f11, f2);
    f7 = sl_ps_muls1(f5, f5);
    f3 = sl_ps_mul(f11, f3);
    f6 = sl_ps_sum0(f6, f6, f6);
    f3 = sl_ps_fill(sl_fp_muls(f3.ps0, f2.ps0));
    f11 = sl_ps_madd(f4, f9, f7);
    f7 = sl_ps_msub(f4, f9, f7);
    sl_ps_store1(&m[0][3], f0);
    f6 = sl_ps_nmsub(f6, f3, f1);
    f8 = sl_ps_nmsub(f8, f3, f1);
    sl_ps_store1(&m[2][3], f0);
    f11 = sl_ps_mul(f11, f3);
    f7 = sl_ps_mul(f7, f3);
    sl_ps_store1(&m[2][2], f6);
    f9 = sl_ps_madds0(f4, f5, f10);
    f5 = sl_ps_merge00(f11, f8);
    f10 = sl_ps_nmsub(f10, f2, f9);
    f4 = sl_ps_merge10(f8, f7);
    sl_ps_store(&m[1][0], f5);
    f9 = sl_ps_mul(f9, f3);
    f10 = sl_ps_mul(f10, f3);
    sl_ps_store(&m[0][0], f4);
    sl_ps_store1(&m[0][2], f9);
    f7 = sl_ps_merge10(f10, f0);
    f11 = sl_ps_merge01(f10, f9);
    sl_ps_store(&m[1][2], f7);
    sl_ps_store(&m[2][0], f11);
}

// PSMTXConcat(m, b, m): each row of m by b, the translation column adding m's own through Unit01's 1.
void concat(sl_mat34& m, const float (*b)[4]) {
    static const float unit01[2] = {0.0f, 1.0f};
    const sl_ps u = sl_ps_load(unit01);
    float out[3][4];
    for (int r = 0; r < 3; ++r) {
        const sl_ps a01 = sl_ps_load(&m.m[r][0]);
        const sl_ps a23 = sl_ps_load(&m.m[r][2]);
        sl_ps lo = sl_ps_muls0(sl_ps_load(&b[0][0]), a01);
        lo = sl_ps_madds1(sl_ps_load(&b[1][0]), a01, lo);
        lo = sl_ps_madds0(sl_ps_load(&b[2][0]), a23, lo);
        sl_ps hi = sl_ps_muls0(sl_ps_load(&b[0][2]), a01);
        hi = sl_ps_madds1(sl_ps_load(&b[1][2]), a01, hi);
        hi = sl_ps_madds0(sl_ps_load(&b[2][2]), a23, hi);
        hi = sl_ps_madds1(u, a23, hi);
        sl_ps_store(&out[r][0], lo);
        sl_ps_store(&out[r][2], hi);
    }
    std::memcpy(m.m, out, sizeof out);
}

} // namespace

void sl_ninja_sin_cos(int32_t angle, float* sine, float* cosine) {
    const auto& entry = sin_cos().table[static_cast<uint32_t>(angle) & 0xFFFFu];
    if (sine)
        *sine = entry[0];
    if (cosine)
        *cosine = entry[1];
}

void sl_ninja_node_transform(const sl_ninja_node* node, const sl_mat34* parent, sl_mat34* saved, sl_mat34* out) {
    if (!out)
        return;
    sl_mat34 m = parent ? *parent : identity;
    if (!node) {
        *out = m;
        return;
    }
    const uint32_t flags = node->flags;
    if ((flags & SL_NINJA_EVAL_SAVE) && saved)
        flush_copy(m, *saved);
    const uint32_t units = SL_NINJA_EVAL_UNIT_POS | SL_NINJA_EVAL_UNIT_ANG | SL_NINJA_EVAL_UNIT_SCL;
    if ((flags & units) == units) {
        // No push: the node draws with its parent's matrix as it stands.
        *out = m;
        return;
    }
    flush_copy(m, m);
    if (!(flags & SL_NINJA_EVAL_UNIT_POS))
        translate(m, node->position);
    if (!(flags & SL_NINJA_EVAL_UNIT_ANG)) {
        if (flags & SL_NINJA_EVAL_SAVED_ROTATION) {
            const sl_mat34& from = saved ? *saved : identity;
            for (int r = 0; r < 3; ++r)
                for (int c = 0; c < 3; ++c)
                    m.m[r][c] = from.m[r][c];
        } else if (flags & SL_NINJA_EVAL_QUATERNION) {
            float q[3][4];
            quaternion_matrix(node->quaternion, q);
            concat(m, q);
        } else {
            rotate(m, node->angles, (flags & SL_NINJA_EVAL_ZXY_ANG) != 0);
        }
    }
    if (!(flags & SL_NINJA_EVAL_UNIT_SCL))
        scale(m, node->scale);
    *out = m;
}
