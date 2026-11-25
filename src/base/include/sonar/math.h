// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Plain vector, quaternion and matrix layouts used by the public API. The library's own operations on them are
   internal; C callers fill these structs and pass them in. Every function here is pure: any thread. */
#ifndef SONAR_MATH_H
#define SONAR_MATH_H

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/** A 2-component vector. */
typedef struct sl_vec2 {
    /** @name Components */
    /** @{ */
    /** The components. */
    float x, y;
    /** @} */
} sl_vec2;

/** A 3-component vector: a point, a direction or a scale. */
typedef struct sl_vec3 {
    /** @name Components */
    /** @{ */
    /** The components. */
    float x, y, z;
    /** @} */
} sl_vec3;

/** A 4-component vector. */
typedef struct sl_vec4 {
    /** @name Components */
    /** @{ */
    /** The components. */
    float x, y, z, w;
    /** @} */
} sl_vec4;

/** A rotation as a unit quaternion; w is the scalar part. Identity is {0, 0, 0, 1}. */
typedef struct sl_quat {
    /** @name Components */
    /** @{ */
    /** x, y and z are the vector part, w the scalar part. */
    float x, y, z, w;
    /** @} */
} sl_quat;

/** An affine transform, the GameCube `Mtx` layout: 3 rows of 4, row-major, m[row][col]. Columns 0-2 hold the
    linear part and column 3 the translation; points are column vectors, p' = M * (x, y, z, 1). */
typedef struct sl_mat34 {
    float m[3][4]; /**< m[row][col] */
} sl_mat34;

/** A 4x4 matrix, row-major, m[row][col], acting on column vectors like sl_mat34 (the GameCube `Mtx44`). */
typedef struct sl_mat44 {
    float m[4][4]; /**< m[row][col] */
} sl_mat44;

/** The identity rotation, {0, 0, 0, 1}. Any thread. */
static inline sl_quat sl_quat_identity(void) {
    sl_quat q = {0.0f, 0.0f, 0.0f, 1.0f};
    return q;
}

/** The identity transform: the linear part the identity and the translation zero. Any thread. */
static inline sl_mat34 sl_mat34_identity(void) {
    sl_mat34 r = {{{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}}};
    return r;
}

/** The 4x4 identity matrix. Any thread. */
static inline sl_mat44 sl_mat44_identity(void) {
    sl_mat44 r = {
        {{1.0f, 0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 0.0f, 1.0f}}};
    return r;
}

SL_EXTERN_C_END

#endif
