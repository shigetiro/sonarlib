// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library mtx, under its own names: the matrix and vector functions in C, each computing in the order the
   console's code does. Where its paired-single code multiplies and adds in one instruction, the glue calls fmaf, so the
   sum is rounded once as there; every other product and sum is rounded on its own, and the build contracts nothing else
   (-ffp-contract=off). The console's reciprocal and reciprocal square root estimates are the host's exact quotients
   here, refined by the same Newton step, so those results can differ from the console's in the last place. The C_
   functions are the SDK's C code, which fuses nothing. sinf, cosf and tanf are the host C library's. An Mtx is three
   rows of four floats, the fourth column the translation; an Mtx44 four rows. A function whose source and destination
   are the same matrix or vector reads all of the source first, as the console's code does. */
#include "internal.h"

#include <sonar/base/config.h>

#include <math.h>
#include <stdint.h>

#if defined(SL_PLATFORM_DREAMCAST) || defined(__SH4__)
/* On SH-4 (-m4-single), libm fmaf() is a ~200-cycle software double-precision emulation, whereas native
   single-precision multiply-add runs in 1-2 cycles on the FPU (and SH-4 fsrra computes 1/sqrt(x) in 1 instruction). */
#define MTX_FMAF(a, b, c) ((a) * (b) + (c))
#else
#define MTX_FMAF(a, b, c) fmaf((a), (b), (c))
#endif

typedef sl_dolphin_sdk_mtx Mtx;
typedef sl_dolphin_sdk_mtx44 Mtx44;
typedef sl_dolphin_sdk_vec Vec;
typedef sl_dolphin_sdk_quaternion Quaternion;

/* void PSMTXIdentity(Mtx m); */
void PSMTXIdentity(Mtx m);
/* void PSMTXCopy(const Mtx src, Mtx dst); */
void PSMTXCopy(const Mtx src, Mtx dst);
/* void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab); */
void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab);
/* u32 PSMTXInverse(const Mtx src, Mtx inv); */
uint32_t PSMTXInverse(const Mtx src, Mtx inv);
/* void PSMTXTranspose(const Mtx src, Mtx xPose); */
void PSMTXTranspose(const Mtx src, Mtx transposed);
/* void PSMTXScale(Mtx m, f32 xS, f32 yS, f32 zS); */
void PSMTXScale(Mtx m, float xs, float ys, float zs);
/* void PSMTXTrans(Mtx m, f32 xT, f32 yT, f32 zT); */
void PSMTXTrans(Mtx m, float xt, float yt, float zt);
/* void PSMTXRotRad(Mtx m, char axis, f32 rad); */
void PSMTXRotRad(Mtx m, char axis, float rad);
/* void PSMTXRotAxisRad(Mtx m, const Vec* axis, f32 rad); */
void PSMTXRotAxisRad(Mtx m, const Vec* axis, float rad);
/* void C_MTXRotAxisRad(Mtx m, const Vec* axis, f32 rad); */
void C_MTXRotAxisRad(Mtx m, const Vec* axis, float rad);
/* void PSMTXQuat(Mtx m, const Quaternion* q); */
void PSMTXQuat(Mtx m, const Quaternion* q);
/* void PSQUATMultiply(const Quaternion* p, const Quaternion* q, Quaternion* pq); */
void PSQUATMultiply(const Quaternion* p, const Quaternion* q, Quaternion* pq);
/* void C_QUATRotAxisRad(Quaternion* r, const Vec* axis, f32 rad); */
void C_QUATRotAxisRad(Quaternion* r, const Vec* axis, float rad);
/* void C_QUATSlerp(const Quaternion* p, const Quaternion* q, Quaternion* r, f32 t); */
void C_QUATSlerp(const Quaternion* p, const Quaternion* q, Quaternion* r, float t);
/* void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst); */
void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst);
/* void PSMTXMultVecArray(const Mtx m, const Vec* srcBase, Vec* dstBase, u32 count); */
void PSMTXMultVecArray(const Mtx m, const Vec* src, Vec* dst, uint32_t count);
/* void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst); */
void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst);
/* void PSMTXMultVecArraySR(const Mtx m, const Vec* srcBase, Vec* dstBase, u32 count); */
void PSMTXMultVecArraySR(const Mtx m, const Vec* src, Vec* dst, uint32_t count);
/* f32 PSVECDistance(const Vec* a, const Vec* b); */
float PSVECDistance(const Vec* a, const Vec* b);
/* void PSVECAdd(const Vec* a, const Vec* b, Vec* ab); */
void PSVECAdd(const Vec* a, const Vec* b, Vec* ab);
/* void PSVECSubtract(const Vec* a, const Vec* b, Vec* a_b); */
void PSVECSubtract(const Vec* a, const Vec* b, Vec* a_b);
/* void PSVECScale(const Vec* src, Vec* dst, f32 scale); */
void PSVECScale(const Vec* src, Vec* dst, float scale);
/* void PSVECNormalize(const Vec* src, Vec* unit); */
void PSVECNormalize(const Vec* src, Vec* unit);
/* f32 PSVECSquareMag(const Vec* v); */
float PSVECSquareMag(const Vec* v);
/* f32 PSVECMag(const Vec* v); */
float PSVECMag(const Vec* v);
/* f32 PSVECDotProduct(const Vec* a, const Vec* b); */
float PSVECDotProduct(const Vec* a, const Vec* b);
/* void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* axb); */
void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* axb);
/* f32 PSVECSquareDistance(const Vec* a, const Vec* b); */
float PSVECSquareDistance(const Vec* a, const Vec* b);
/* void C_VECHalfAngle(const Vec* a, const Vec* b, Vec* half); */
void C_VECHalfAngle(const Vec* a, const Vec* b, Vec* half);
/* void C_VECReflect(const Vec* src, const Vec* normal, Vec* dst); */
void C_VECReflect(const Vec* src, const Vec* normal, Vec* dst);
/* void PSMTXTransApply(const Mtx src, Mtx dst, f32 xT, f32 yT, f32 zT); */
void PSMTXTransApply(const Mtx src, Mtx dst, float xt, float yt, float zt);
/* void PSMTXScaleApply(const Mtx src, Mtx dst, f32 xS, f32 yS, f32 zS); */
void PSMTXScaleApply(const Mtx src, Mtx dst, float xs, float ys, float zs);
/* void C_MTXLightOrtho(Mtx m, f32 t, f32 b, f32 l, f32 r, f32 scaleS, f32 scaleT, f32 transS, f32 transT); */
void C_MTXLightOrtho(Mtx m, float t, float b, float l, float r, float scale_s, float scale_t, float trans_s,
                     float trans_t);
/* void C_MTXPerspective(Mtx44 m, f32 fovY, f32 aspect, f32 n, f32 f); */
void C_MTXPerspective(Mtx44 m, float fov_y, float aspect, float n, float f);
/* void C_MTXFrustum(Mtx44 m, f32 t, f32 b, f32 l, f32 r, f32 n, f32 f); */
void C_MTXFrustum(Mtx44 m, float t, float b, float l, float r, float n, float f);
/* void C_MTXOrtho(Mtx44 m, f32 t, f32 b, f32 l, f32 r, f32 n, f32 f); */
void C_MTXOrtho(Mtx44 m, float t, float b, float l, float r, float n, float f);
/* void C_MTXLookAt(Mtx m, const Vec* camPos, const Vec* camUp, const Vec* target); */
void C_MTXLookAt(Mtx m, const Vec* cam_pos, const Vec* cam_up, const Vec* target);
/* void C_MTXLightPerspective(Mtx m, f32 fovY, f32 aspect, f32 scaleS, f32 scaleT, f32 transS, f32 transT); */
void C_MTXLightPerspective(Mtx m, float fov_y, float aspect, float scale_s, float scale_t, float trans_s,
                           float trans_t);
/* void C_MTXLightFrustum(Mtx m, f32 t, f32 b, f32 l, f32 r, f32 n, f32 scaleS, f32 scaleT, f32 transS,
                          f32 transT); */
void C_MTXLightFrustum(Mtx m, float t, float b, float l, float r, float n, float scale_s, float scale_t, float trans_s,
                       float trans_t);

/* The console's fres and frsqrte, as exact quotients. */
static float reciprocal_estimate(float x) { return 1.0f / x; }

static float rsqrt_estimate(float x) {
#if defined(__SH4__)
    if (x > 0.0f) {
        __asm__("fsrra %0" : "+f"(x));
        return x;
    }
#endif
    return 1.0f / sqrtf(x);
}

/* PSVECNormalize: the length squared as (x*x + z*z) + y*y, then one Newton step on the estimate. */
static void vec_normalize(const Vec* src, Vec* dst) {
    float sq = MTX_FMAF(src->z, src->z, src->x * src->x) + src->y * src->y;
    float e = rsqrt_estimate(sq);
    float k = -MTX_FMAF(e * e, sq, -3.0f) * (e * 0.5f);
    dst->x = src->x * k;
    dst->y = src->y * k;
    dst->z = src->z * k;
}

/* PSVECCrossProduct: a x b, each component one fused multiply-subtract. */
static void vec_cross(const Vec* a, const Vec* b, Vec* axb) {
    float x = MTX_FMAF(a->y, b->z, -(b->y * a->z));
    float y = -MTX_FMAF(a->x, b->z, -(b->x * a->z));
    float z = -MTX_FMAF(a->y, b->x, -(b->y * a->x));
    axb->x = x;
    axb->y = y;
    axb->z = z;
}

static void zero_rows(float (*m)[4], int rows) {
    for (int i = 0; i < rows; i++)
        for (int j = 0; j < 4; j++)
            m[i][j] = 0.0f;
}

static void copy_rows(Mtx dst, const float src[3][4]) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            dst[i][j] = src[i][j];
}

void PSMTXIdentity(Mtx m) {
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 4; j++)
            m[i][j] = i == j ? 1.0f : 0.0f;
}

void PSMTXCopy(const Mtx src, Mtx dst) { copy_rows(dst, src); }

void PSMTXConcat(const Mtx a, const Mtx b, Mtx ab) {
    float r[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 4; j++)
            r[i][j] = MTX_FMAF(b[2][j], a[i][2], MTX_FMAF(b[1][j], a[i][1], b[0][j] * a[i][0]));
        /* The translation column, and the console's 0 * a[i][3] in the third. */
        r[i][2] = MTX_FMAF(0.0f, a[i][3], r[i][2]);
        r[i][3] = MTX_FMAF(1.0f, a[i][3], r[i][3]);
    }
    copy_rows(ab, (const float (*)[4])r);
}

uint32_t PSMTXInverse(const Mtx src, Mtx inv) {
    float m00 = src[0][0], m01 = src[0][1], m02 = src[0][2], m03 = src[0][3];
    float m10 = src[1][0], m11 = src[1][1], m12 = src[1][2], m13 = src[1][3];
    float m20 = src[2][0], m21 = src[2][1], m22 = src[2][2], m23 = src[2][3];

    /* The cofactors, transposed: c[i][j] is inverse[i][j] times the determinant. */
    float c00 = MTX_FMAF(m11, m22, -(m21 * m12)), c10 = MTX_FMAF(m12, m20, -(m22 * m10));
    float c01 = MTX_FMAF(m21, m02, -(m01 * m22)), c11 = MTX_FMAF(m22, m00, -(m02 * m20));
    float c02 = MTX_FMAF(m01, m12, -(m11 * m02)), c12 = MTX_FMAF(m02, m10, -(m12 * m00));
    float c20 = MTX_FMAF(m10, m21, -(m11 * m20));
    float c21 = MTX_FMAF(m01, m20, -(m00 * m21));
    float c22 = MTX_FMAF(m00, m11, -(m01 * m10));

    float det = MTX_FMAF(m20, c02, MTX_FMAF(m10, c01, m00 * c00));
    if (det == 0.0f)
        return 0;
    float e = reciprocal_estimate(det);
    float r = -MTX_FMAF(det, e * e, -(e + e));

    float i00 = c00 * r, i01 = c01 * r, i02 = c02 * r;
    float i10 = c10 * r, i11 = c11 * r, i12 = c12 * r;
    float i20 = c20 * r, i21 = c21 * r, i22 = c22 * r;
    inv[0][0] = i00, inv[0][1] = i01, inv[0][2] = i02;
    inv[0][3] = -MTX_FMAF(i02, m23, MTX_FMAF(i01, m13, i00 * m03));
    inv[1][0] = i10, inv[1][1] = i11, inv[1][2] = i12;
    inv[1][3] = -MTX_FMAF(i12, m23, MTX_FMAF(i11, m13, i10 * m03));
    inv[2][0] = i20, inv[2][1] = i21, inv[2][2] = i22;
    inv[2][3] = -MTX_FMAF(i22, m23, MTX_FMAF(i21, m13, i20 * m03));
    return 1;
}

void PSMTXTranspose(const Mtx src, Mtx transposed) {
    float r[3][4];
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < 3; j++)
            r[i][j] = src[j][i];
        r[i][3] = 0.0f;
    }
    copy_rows(transposed, (const float (*)[4])r);
}

void PSMTXScale(Mtx m, float xs, float ys, float zs) {
    PSMTXIdentity(m);
    m[0][0] = xs;
    m[1][1] = ys;
    m[2][2] = zs;
}

void PSMTXTrans(Mtx m, float xt, float yt, float zt) {
    PSMTXIdentity(m);
    m[0][3] = xt;
    m[1][3] = yt;
    m[2][3] = zt;
}

void PSMTXRotRad(Mtx m, char axis, float rad) {
    float s = sinf(rad);
    float c = cosf(rad);
    /* PSMTXRotTrig: either case of the axis's letter; any other leaves the matrix as it was. */
    switch (axis | 0x20) {
    case 'x':
        PSMTXIdentity(m);
        m[1][1] = c, m[1][2] = -s;
        m[2][1] = s, m[2][2] = c;
        break;
    case 'y':
        PSMTXIdentity(m);
        m[0][0] = c, m[0][2] = s;
        m[2][0] = -s, m[2][2] = c;
        break;
    case 'z':
        PSMTXIdentity(m);
        m[0][0] = c, m[0][1] = -s;
        m[1][0] = s, m[1][1] = c;
        break;
    default: break;
    }
}

void PSMTXRotAxisRad(Mtx m, const Vec* axis, float rad) {
    float s = sinf(rad);
    float c = cosf(rad);
    float t = 1.0f - c;
    Vec n;
    vec_normalize(axis, &n);
    float tx = n.x * t, ty = n.y * t, tz = n.z * t;
    float txy = tx * n.y;
    m[0][0] = tx * n.x + c;
    m[0][1] = -MTX_FMAF(n.z, s, -txy);
    m[0][2] = tx * n.z + n.y * s;
    m[0][3] = 0.0f;
    m[1][0] = MTX_FMAF(n.z, s, txy);
    m[1][1] = c + ty * n.y;
    m[1][2] = -(n.x * s) + ty * n.z;
    m[1][3] = 0.0f;
    m[2][0] = tx * n.z + -(n.y * s);
    m[2][1] = n.x * s + ty * n.z;
    m[2][2] = tz * n.z + c;
    m[2][3] = 0.0f;
}

void C_MTXRotAxisRad(Mtx m, const Vec* axis, float rad) {
    float s = sinf(rad);
    float c = cosf(rad);
    float t = 1.0f - c;
    Vec n;
    float mag = sqrtf(axis->x * axis->x + axis->y * axis->y + axis->z * axis->z);
    float inv = mag != 0.0f ? (1.0f / mag) : 0.0f;
    n.x = axis->x * inv;
    n.y = axis->y * inv;
    n.z = axis->z * inv;
    float x = n.x, y = n.y, z = n.z;
    m[0][0] = c + t * (x * x);
    m[0][1] = (y * (t * x)) - (s * z);
    m[0][2] = (z * (t * x)) + (s * y);
    m[0][3] = 0.0f;
    m[1][0] = (y * (t * x)) + (s * z);
    m[1][1] = c + t * (y * y);
    m[1][2] = (z * (t * y)) - (s * x);
    m[1][3] = 0.0f;
    m[2][0] = (z * (t * x)) - (s * y);
    m[2][1] = (z * (t * y)) + (s * x);
    m[2][2] = c + t * (z * z);
    m[2][3] = 0.0f;
}

void PSQUATMultiply(const Quaternion* p, const Quaternion* q, Quaternion* pq) {
    float px = p->x, py = p->y, pz = p->z, pw = p->w;
    float qx = q->x, qy = q->y, qz = q->z, qw = q->w;
    pq->x = pw * qx + px * qw + py * qz - pz * qy;
    pq->y = pw * qy + py * qw + pz * qx - px * qz;
    pq->z = pw * qz + pz * qw + px * qy - py * qx;
    pq->w = pw * qw - px * qx - py * qy - pz * qz;
}

void C_QUATRotAxisRad(Quaternion* r, const Vec* axis, float rad) {
    Vec n;
    vec_normalize(axis, &n);
    float half = rad * 0.5f;
    float sh = sinf(half);
    float ch = cosf(half);
    r->x = sh * n.x;
    r->y = sh * n.y;
    r->z = sh * n.z;
    r->w = ch;
}

void C_QUATSlerp(const Quaternion* p, const Quaternion* q, Quaternion* r, float t) {
    float cos_th = p->x * q->x + p->y * q->y + p->z * q->z + p->w * q->w;
    float tq = 1.0f;
    if (cos_th < 0.0f) {
        cos_th = -cos_th;
        tq = -tq;
    }
    float tp;
    if (cos_th <= 0.99999f) {
        float theta = acosf(cos_th);
        float sin_th = sinf(theta);
        tp = sinf((1.0f - t) * theta) / sin_th;
        tq *= sinf(t * theta) / sin_th;
    } else {
        tp = 1.0f - t;
        tq *= t;
    }
    float px = p->x, py = p->y, pz = p->z, pw = p->w;
    float qx = q->x, qy = q->y, qz = q->z, qw = q->w;
    r->x = tp * px + tq * qx;
    r->y = tp * py + tq * qy;
    r->z = tp * pz + tq * qz;
    r->w = tp * pw + tq * qw;
}

void PSMTXQuat(Mtx m, const Quaternion* q) {
    float x = q->x, y = q->y, z = q->z, w = q->w;
    float xx = x * x, yy = y * y, zz = z * z;
    float norm = MTX_FMAF(z, z, xx) + MTX_FMAF(w, w, yy);
    float e = reciprocal_estimate(norm);
    float s = e * -MTX_FMAF(norm, e, -2.0f) * 2.0f;
    float yw = y * w, xw = x * w, zw = z * w;
    float xz_yw = MTX_FMAF(x, z, yw), yz_xw = MTX_FMAF(y, z, xw);
    float xz_less_yw = -MTX_FMAF(yw, 2.0f, -xz_yw), yz_less_xw = -MTX_FMAF(xw, 2.0f, -yz_xw);
    m[0][0] = -MTX_FMAF(zz + yy, s, -1.0f);
    m[0][1] = MTX_FMAF(x, y, -zw) * s;
    m[0][2] = xz_yw * s;
    m[0][3] = 0.0f;
    m[1][0] = MTX_FMAF(x, y, zw) * s;
    m[1][1] = -MTX_FMAF(MTX_FMAF(z, z, xx), s, -1.0f);
    m[1][2] = yz_less_xw * s;
    m[1][3] = 0.0f;
    m[2][0] = xz_less_yw * s;
    m[2][1] = yz_xw * s;
    m[2][2] = -MTX_FMAF(xx + yy, s, -1.0f);
    m[2][3] = 0.0f;
}

void PSMTXMultVec(const Mtx m, const Vec* src, Vec* dst) {
    float vx = src->x, vy = src->y, vz = src->z;
    float r[3];
    for (int i = 0; i < 3; i++)
        r[i] = MTX_FMAF(m[i][2], vz, m[i][0] * vx) + MTX_FMAF(m[i][3], 1.0f, m[i][1] * vy);
    dst->x = r[0];
    dst->y = r[1];
    dst->z = r[2];
}

void PSMTXMultVecArray(const Mtx m, const Vec* src, Vec* dst, uint32_t count) {
    for (uint32_t k = 0; k < count; k++) {
        float vx = src[k].x, vy = src[k].y, vz = src[k].z;
        float x = MTX_FMAF(m[0][2], vz, MTX_FMAF(m[0][1], vy, MTX_FMAF(m[0][0], vx, m[0][3])));
        float y = MTX_FMAF(m[1][2], vz, MTX_FMAF(m[1][1], vy, MTX_FMAF(m[1][0], vx, m[1][3])));
        float z = MTX_FMAF(m[2][2], vz, m[2][0] * vx) + MTX_FMAF(m[2][3], 1.0f, m[2][1] * vy);
        dst[k].x = x;
        dst[k].y = y;
        dst[k].z = z;
    }
}

void PSMTXMultVecSR(const Mtx m, const Vec* src, Vec* dst) {
    float vx = src->x, vy = src->y, vz = src->z;
    float r[3];
    for (int i = 0; i < 3; i++)
        r[i] = MTX_FMAF(m[i][2], vz, m[i][0] * vx + m[i][1] * vy);
    dst->x = r[0];
    dst->y = r[1];
    dst->z = r[2];
}

void PSMTXMultVecArraySR(const Mtx m, const Vec* src, Vec* dst, uint32_t count) {
    for (uint32_t k = 0; k < count; k++) {
        float vx = src[k].x, vy = src[k].y, vz = src[k].z;
        float x = MTX_FMAF(m[0][2], vz, MTX_FMAF(m[0][1], vy, m[0][0] * vx));
        float y = MTX_FMAF(m[1][2], vz, MTX_FMAF(m[1][1], vy, m[1][0] * vx));
        float z = MTX_FMAF(m[2][2], vz, m[2][0] * vx) + m[2][1] * vy;
        dst[k].x = x;
        dst[k].y = y;
        dst[k].z = z;
    }
}

float PSVECDistance(const Vec* a, const Vec* b) {
    float dx = a->x - b->x, dy = a->y - b->y, dz = a->z - b->z;
    float sum = MTX_FMAF(dx, dx, dy * dy) + dz * dz;
    float e = rsqrt_estimate(sum);
    float k = -MTX_FMAF(e * e, sum, -3.0f) * (e * 0.5f);
    /* The console's fsel: a NaN or negative factor, from a zero distance, becomes the sum itself. */
    if (!(k >= 0.0f))
        k = sum;
    return sum * k;
}

void C_MTXPerspective(Mtx44 m, float fov_y, float aspect, float n, float f) {
    float angle = 0.5f * fov_y;
    angle = angle * 0.017453293f;
    float cot = 1.0f / tanf(angle);
    float tmp = 1.0f / (f - n);
    zero_rows(m, 4);
    m[0][0] = cot / aspect;
    m[1][1] = cot;
    m[2][2] = -n * tmp;
    m[2][3] = tmp * -(f * n);
    m[3][2] = -1.0f;
}

void C_MTXFrustum(Mtx44 m, float t, float b, float l, float r, float n, float f) {
    zero_rows(m, 4);
    float tmp = 1.0f / (r - l);
    m[0][0] = (2.0f * n) * tmp;
    m[0][2] = (r + l) * tmp;
    tmp = 1.0f / (t - b);
    m[1][1] = (2.0f * n) * tmp;
    m[1][2] = (t + b) * tmp;
    tmp = 1.0f / (f - n);
    m[2][2] = -n * tmp;
    m[2][3] = -(f * n) * tmp;
    m[3][2] = -1.0f;
}

void C_MTXOrtho(Mtx44 m, float t, float b, float l, float r, float n, float f) {
    zero_rows(m, 4);
    float tmp = 1.0f / (r - l);
    m[0][0] = 2.0f * tmp;
    m[0][3] = tmp * -(r + l);
    tmp = 1.0f / (t - b);
    m[1][1] = 2.0f * tmp;
    m[1][3] = tmp * -(t + b);
    tmp = 1.0f / (f - n);
    m[2][2] = -1.0f * tmp;
    m[2][3] = -f * tmp;
    m[3][3] = 1.0f;
}

void C_MTXLookAt(Mtx m, const Vec* cam_pos, const Vec* cam_up, const Vec* target) {
    Vec look = {cam_pos->x - target->x, cam_pos->y - target->y, cam_pos->z - target->z};
    Vec right;
    Vec up;
    vec_normalize(&look, &look);
    vec_cross(cam_up, &look, &right);
    vec_normalize(&right, &right);
    vec_cross(&look, &right, &up);
    const Vec* rows[3] = {&right, &up, &look};
    for (int i = 0; i < 3; i++) {
        const Vec* v = rows[i];
        m[i][0] = v->x;
        m[i][1] = v->y;
        m[i][2] = v->z;
        m[i][3] = -((cam_pos->z * v->z) + ((cam_pos->x * v->x) + (cam_pos->y * v->y)));
    }
}

void C_MTXLightPerspective(Mtx m, float fov_y, float aspect, float scale_s, float scale_t, float trans_s,
                           float trans_t) {
    float angle = 0.5f * fov_y;
    angle = angle * 0.017453293f;
    float cot = 1.0f / tanf(angle);
    zero_rows(m, 3);
    m[0][0] = scale_s * (cot / aspect);
    m[0][2] = -trans_s;
    m[1][1] = cot * scale_t;
    m[1][2] = -trans_t;
    m[2][2] = -1.0f;
}

void C_MTXLightFrustum(Mtx m, float t, float b, float l, float r, float n, float scale_s, float scale_t, float trans_s,
                       float trans_t) {
    zero_rows(m, 3);
    float tmp = 1.0f / (r - l);
    m[0][0] = scale_s * (2.0f * n * tmp);
    m[0][2] = (scale_s * (tmp * (r + l))) - trans_s;
    tmp = 1.0f / (t - b);
    m[1][1] = scale_t * (2.0f * n * tmp);
    m[1][2] = (scale_t * (tmp * (t + b))) - trans_t;
    m[2][2] = -1.0f;
}

void C_MTXLightOrtho(Mtx m, float t, float b, float l, float r, float scale_s, float scale_t, float trans_s,
                     float trans_t) {
    zero_rows(m, 3);
    float tmp = 1.0f / (r - l);
    m[0][0] = 2.0f * tmp * scale_s;
    m[0][3] = trans_s + (scale_s * (tmp * -(r + l)));
    tmp = 1.0f / (t - b);
    m[1][1] = 2.0f * tmp * scale_t;
    m[1][3] = trans_t + (scale_t * (tmp * -(t + b)));
    m[2][3] = 1.0f;
}

void PSMTXTransApply(const Mtx src, Mtx dst, float xt, float yt, float zt) {
    if ((const void*)src != (const void*)dst) {
        for (int i = 0; i < 3; i++)
            for (int j = 0; j < 3; j++)
                dst[i][j] = src[i][j];
    }
    dst[0][3] = src[0][3] + xt;
    dst[1][3] = src[1][3] + yt;
    dst[2][3] = src[2][3] + zt;
}

void PSMTXScaleApply(const Mtx src, Mtx dst, float xs, float ys, float zs) {
    for (int j = 0; j < 4; j++) {
        dst[0][j] = src[0][j] * xs;
        dst[1][j] = src[1][j] * ys;
        dst[2][j] = src[2][j] * zs;
    }
}

void PSVECAdd(const Vec* a, const Vec* b, Vec* ab) {
    ab->x = a->x + b->x;
    ab->y = a->y + b->y;
    ab->z = a->z + b->z;
}

void PSVECSubtract(const Vec* a, const Vec* b, Vec* a_b) {
    a_b->x = a->x - b->x;
    a_b->y = a->y - b->y;
    a_b->z = a->z - b->z;
}

void PSVECScale(const Vec* src, Vec* dst, float scale) {
    dst->x = src->x * scale;
    dst->y = src->y * scale;
    dst->z = src->z * scale;
}

void PSVECNormalize(const Vec* src, Vec* unit) { vec_normalize(src, unit); }

float PSVECSquareMag(const Vec* v) { return MTX_FMAF(v->z, v->z, v->x * v->x) + v->y * v->y; }

float PSVECMag(const Vec* v) {
    float sq = PSVECSquareMag(v);
    if (sq == 0.0f)
        return 0.0f;
    float e = rsqrt_estimate(sq);
    float k = -MTX_FMAF(e * e, sq, -3.0f) * (e * 0.5f);
    return sq * k;
}

float PSVECDotProduct(const Vec* a, const Vec* b) { return MTX_FMAF(a->x, b->x, a->y * b->y) + a->z * b->z; }

void PSVECCrossProduct(const Vec* a, const Vec* b, Vec* axb) { vec_cross(a, b, axb); }

float PSVECSquareDistance(const Vec* a, const Vec* b) {
    float dx = a->x - b->x, dy = a->y - b->y, dz = a->z - b->z;
    return MTX_FMAF(dx, dx, dy * dy) + dz * dz;
}

void C_VECHalfAngle(const Vec* a, const Vec* b, Vec* half) {
    Vec a_tmp = {-a->x, -a->y, -a->z};
    Vec b_tmp = {-b->x, -b->y, -b->z};
    Vec h_tmp;
    PSVECNormalize(&a_tmp, &a_tmp);
    PSVECNormalize(&b_tmp, &b_tmp);
    PSVECAdd(&a_tmp, &b_tmp, &h_tmp);
    if (PSVECDotProduct(&h_tmp, &h_tmp) > 0.0f) {
        PSVECNormalize(&h_tmp, half);
        return;
    }
    *half = h_tmp;
}

void C_VECReflect(const Vec* src, const Vec* normal, Vec* dst) {
    Vec ui = {-src->x, -src->y, -src->z};
    Vec un;
    PSVECNormalize(&ui, &ui);
    PSVECNormalize(normal, &un);
    float cos_a = PSVECDotProduct(&ui, &un);
    dst->x = (2.0f * un.x * cos_a) - ui.x;
    dst->y = (2.0f * un.y * cos_a) - ui.y;
    dst->z = (2.0f * un.z * cos_a) - ui.z;
    PSVECNormalize(dst, dst);
}
