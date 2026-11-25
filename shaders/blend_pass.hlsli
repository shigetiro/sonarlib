// SPDX-License-Identifier: GPL-3.0-or-later
// The blend between ticks: a present's records and transforms at its alpha, from its pair's records, operations and
// blend inputs (gpu_sink.cpp, the GPU blend). The records hold the pair's template from its first present; each thread
// runs one operation, which writes rows of the records no other writes, or after the operations blends one transform
// into this present's transforms and previous ones. No thread reads what another writes. The values are the CPU path's
// to the bit: blend.hlsli writes math.hpp's operations in their order. Each thread loads what it blends from before any
// of its math, so its loads wait on each other as little as they can: an operation's transform rows after the
// operation, then its root's and its history's.
//
// blend.comp takes the present's rows as uniforms, where they fit; blend_rows.comp, with BLEND_STORAGE_ROWS, from
// storage. With motion vectors, blend_motion.comp and blend_motion_rows.comp, with BLEND_MOTION, also read the last
// present's transforms and write the previous ones; without them no operation is marked for motion and no dispatch
// writes previous transforms, so nothing reads the last present's, and the other two bind neither.
#include "blend.hlsli"

// The pair's operations, 48 bytes each: kind | flags << 8, the first row written, a transform index or none (a copy's
// first row in the present's rows), a view index (a copy's row count), the depth offset, and the place's a, b, s and r.
StructuredBuffer<uint4> ops : register(t0, space0);
// The pair's blend inputs, 19 rows a transform: its kinds, its root's index and its previous's in the last present's
// transforms, across a new pair and within this one; the current and previous world matrices; the decomposed pair,
// translations with the angle and its sine's reciprocal, scales and rotations, or for one that blends element by
// element a scroll's wrap in the first row; the current and previous normals.
StructuredBuffer<uint4> inputs : register(t1, space0);
#ifdef BLEND_MOTION
// The last present's transforms, 6 rows each, as this dispatch writes its own.
StructuredBuffer<uint4> last : register(t2, space0);
#endif
RWStructuredBuffer<uint4> records : register(u0, space1);
// Each transform's world rows then its normal matrix's, 96 bytes, as the skinned draws read them (mesh.hlsli).
RWStructuredBuffer<uint4> transforms : register(u1, space1);
#ifdef BLEND_MOTION
// Each transform's previous world rows, 48 bytes.
RWStructuredBuffer<uint4> previous : register(u2, space1);
#endif

cbuffer Blend : register(b0, space2) {
    float alpha;
    uint op_count;
    uint transform_count;
    uint flags; // blend_previous, blend_history, blend_same_pair
};

// The present's rows: row 0 the records' blend row, each view's matrices from 1 at 19 rows a view (clip from world,
// the previous clip from world, view from world, the projection and the previous projection), then the blended
// draws' rows the copies take.
#if defined(BLEND_STORAGE_ROWS) && defined(BLEND_MOTION)
StructuredBuffer<uint4> present_rows : register(t3, space0);
uint4 present_bits(uint row) { return present_rows[row]; }
#elif defined(BLEND_STORAGE_ROWS)
StructuredBuffer<uint4> present_rows : register(t2, space0);
uint4 present_bits(uint row) { return present_rows[row]; }
#else
// Three uniform blocks of 256 rows: SDL_GPU binds 4 KiB of each.
cbuffer Rows0 : register(b1, space2) {
    uint4 rows0[256];
};
cbuffer Rows1 : register(b2, space2) {
    uint4 rows1[256];
};
cbuffer Rows2 : register(b3, space2) {
    uint4 rows2[256];
};
uint4 present_bits(uint row) {
    if (row < 256u)
        return rows0[row];
    if (row < 512u)
        return rows1[row - 256u];
    return rows2[row - 512u];
}
#endif

#define NONE 0xFFFFFFFFu

#define OP_COPY 0u
#define OP_RECORD 1u
#define OP_GENERATE 2u
#define OP_LIGHT 3u
#define OP_AXES 4u

#define OP_MOTION 1u
#define OP_LIGHTING 2u
#define OP_SKINNED 4u
#define OP_COLUMNS 8u
#define OP_ROWS 16u

#define BLEND_PREVIOUS 1u
#define BLEND_HISTORY 2u
#define BLEND_SAME_PAIR 4u

#define KIND_CONST 0u
#define KIND_LERP 1u
#define KIND_TRS 2u
#define KIND_RELATIVE 3u

// Bit 16 of a transform's kinds: its rotation blends by nlerp (gpu_sink.cpp, nlerp_bit).
#define NLERP 0x10000u

#define NORMAL_OUT 0u
#define NORMAL_CUR 1u
#define NORMAL_LERP 2u

#define INPUT_ROWS 19u
#define VIEW_ROWS 19u

float4 present_row(uint row) { return asfloat(present_bits(row)); }
Mat34 present34(uint row) {
    Mat34 m;
    m.r0 = present_row(row);
    m.r1 = present_row(row + 1u);
    m.r2 = present_row(row + 2u);
    return m;
}
Mat44 present44(uint row) {
    Mat44 m;
    m.r0 = present_row(row);
    m.r1 = present_row(row + 1u);
    m.r2 = present_row(row + 2u);
    m.r3 = present_row(row + 3u);
    return m;
}
void store(uint row, float4 v) { records[row] = asuint(v); }
void store34(uint row, Mat34 m) {
    store(row, m.r0);
    store(row + 1u, m.r1);
    store(row + 2u, m.r2);
}
void store44(uint row, Mat44 m) {
    store(row, m.r0);
    store(row + 1u, m.r1);
    store(row + 2u, m.r2);
    store(row + 3u, m.r3);
}

// What a transform's world matrix blends from: its input rows 0 to 12.
struct Transform {
    uint4 head; // kinds, root, history across a new pair and within this one
    Mat34 current, before;
    float4 a_t, b_t, a_s, b_s, a_q, b_q; // the translations' w the angle, b_t's its sine's reciprocal
};
Mat34 input_matrix(uint at) {
    Mat34 m;
    m.r0 = asfloat(inputs[at]);
    m.r1 = asfloat(inputs[at + 1u]);
    m.r2 = asfloat(inputs[at + 2u]);
    return m;
}
Transform load_transform(uint i) {
    const uint at = i * INPUT_ROWS;
    Transform t;
    t.head = inputs[at];
    t.current = input_matrix(at + 1u);
    t.before = input_matrix(at + 4u);
    t.a_t = asfloat(inputs[at + 7u]);
    t.b_t = asfloat(inputs[at + 8u]);
    t.a_s = asfloat(inputs[at + 9u]);
    t.b_s = asfloat(inputs[at + 10u]);
    t.a_q = asfloat(inputs[at + 11u]);
    t.b_q = asfloat(inputs[at + 12u]);
    return t;
}

// A transform as resolve.cpp's present has it at the alpha, but a joint of a joint's local blend alone.
Mat34 own_world(Transform t) {
    const uint kind = t.head.x & 3u;
    if (kind == KIND_CONST || alpha >= 1.0f)
        return t.current;
    if (alpha <= 0.0f)
        return t.before;
    if (kind == KIND_LERP) {
        // A texture scroll that wrapped blends from its previous matrix moved by whole repeats, its s and t in a_t's x
        // and y, which are 0 for any other (gpu_sink.cpp, pack_inputs; resolve.cpp, Renderer::shifted).
        Mat34 before = t.before;
        if (t.a_t.x != 0.0f || t.a_t.y != 0.0f) {
            precise const float s = before.r0.w + t.a_t.x;
            precise const float u = before.r1.w + t.a_t.y;
            before.r0.w = s;
            before.r1.w = u;
        }
        return lerp_elements(before, t.current, alpha);
    }
    const float4 rotation = slerp_at(t.a_q, t.b_q, t.a_t.w, t.b_t.w, (t.head.x & NLERP) != 0u, alpha);
    return compose(lerp_exact(t.a_t.xyz, t.b_t.xyz, alpha), rotation, lerp_exact(t.a_s.xyz, t.b_s.xyz, alpha));
}

// Transform i at the alpha (w): a joint of a joint after its root's, which is never one itself. With previous, what
// the last present showed of it when that is its history (resolve.cpp, track_motion), else w (p). With normal, its
// normal matrix: w where the current frame sets none, else the current one, or the two lerped (n).
void blend_transform(uint i, bool previous, bool normal, out Mat34 w, out Mat34 p, out Mat34 n) {
    const Transform t = load_transform(i);
    const bool joint = (t.head.x & 3u) == KIND_RELATIVE && !(alpha >= 1.0f || alpha <= 0.0f);
    Transform root = t;
    if (joint)
        root = load_transform(t.head.y);
#ifdef BLEND_MOTION
    const uint h = (flags & BLEND_SAME_PAIR) != 0u ? t.head.w : t.head.z;
    const bool history = previous && (flags & BLEND_HISTORY) != 0u && h != NONE;
    Mat34 shown = t.current;
    if (history) {
        shown.r0 = asfloat(last[h * 6u]);
        shown.r1 = asfloat(last[h * 6u + 1u]);
        shown.r2 = asfloat(last[h * 6u + 2u]);
    }
#else
    const bool history = false; // no caller asks for the previous transform without motion vectors
    const Mat34 shown = t.current;
#endif
    const uint normal_kind = normal ? (t.head.x >> 2) & 3u : NORMAL_OUT;
    const bool normal_lerp = normal_kind != NORMAL_OUT && normal_kind != NORMAL_CUR && !(alpha >= 1.0f);
    Mat34 normal_current = t.current, normal_before = t.current;
    if (normal_kind != NORMAL_OUT)
        normal_current = input_matrix(i * INPUT_ROWS + 13u);
    if (normal_lerp)
        normal_before = input_matrix(i * INPUT_ROWS + 16u);
    const Mat34 own = own_world(t);
    w = joint ? mul(own_world(root), own) : own;
    p = history ? shown : w;
    n = normal_kind == NORMAL_OUT ? w : normal_lerp ? lerp_elements(normal_before, normal_current, alpha) : normal_current;
}
Mat34 world(uint i) {
    Mat34 w, p, n;
    blend_transform(i, false, false, w, p, n);
    return w;
}

// A draw's matrices after its first row (gpu_sink.cpp, write_view's add_record).
void write_record(uint op_flags, uint row, uint x, uint view, float offset, float4 place) {
    const uint base = 1u + view * VIEW_ROWS;
    const bool motion = (op_flags & OP_MOTION) != 0u, lighting = (op_flags & OP_LIGHTING) != 0u;
    Mat44 clip = present44(base), previous_clip = present44(base + 4u);
    const Mat34 view_from_world = present34(base + 8u);
    Mat34 eye = view_from_world, eye_normal = view_from_world;
    if ((op_flags & OP_SKINNED) == 0u) {
        Mat34 w = identity34(), p = identity34(), n = identity34();
        if (x != NONE)
            blend_transform(x, motion, lighting, w, p, n);
        clip = mul(clip, w);
        if (motion)
            previous_clip = mul(previous_clip, p);
        if (lighting) {
            eye = mul(view_from_world, w);
            eye_normal = mul(view_from_world, n);
        }
    }
    const bool rows = (op_flags & OP_ROWS) != 0u;
    if ((op_flags & OP_COLUMNS) != 0u) {
        draw_columns(clip, place, rows);
        if (motion)
            draw_columns(previous_clip, place, rows);
    }
    offset_depth(clip, offset);
    store44(row, clip);
    uint n = row + 4u;
    if (motion) {
        offset_depth(previous_clip, offset);
        store44(n, previous_clip);
        n += 4u;
    }
    if (lighting) {
        store34(n, eye);
        store34(n + 3u, eye_normal);
    }
}

// A particle draw's axes: columns 0 and 1 of its projection and its previous one, placed and offset.
void write_axes(uint op_flags, uint row, uint view, float offset, float4 place) {
    const uint base = 1u + view * VIEW_ROWS;
    [unroll] for (uint n = 0u; n < 2u; ++n) {
        Mat44 p = present44(base + 11u + n * 4u);
        if ((op_flags & OP_COLUMNS) != 0u)
            draw_columns(p, place, (op_flags & OP_ROWS) != 0u);
        offset_depth(p, offset);
        store(row + n * 2u, float4(p.r0.x, p.r1.x, p.r2.x, p.r3.x));
        store(row + n * 2u + 1u, float4(p.r0.y, p.r1.y, p.r2.y, p.r3.y));
    }
}

// A light's position and direction in view space (write_view's light block).
void write_light(uint row, uint x, uint view) {
    const Mat34 view_from_world = present34(1u + view * VIEW_ROWS + 8u);
    const Mat34 w = x != NONE ? world(x) : identity34();
    store(row, float4(transform_point(view_from_world, float3(w.r0.w, w.r1.w, w.r2.w)), 1.0f));
    store(row + 1u, float4(transform_vector(view_from_world, float3(w.r0.z, w.r1.z, w.r2.z)), 0.0f));
}

void run(uint op) {
    const uint4 a = ops[op * 3u], b = ops[op * 3u + 1u], c = ops[op * 3u + 2u];
    const uint kind = a.x & 0xFFu, op_flags = a.x >> 8;
    const float offset = asfloat(b.x);
    const float4 place = asfloat(uint4(b.y, b.z, b.w, c.x));
    if (kind == OP_COPY) {
        for (uint r = 0u; r < a.w; ++r)
            records[a.y + r] = present_bits(a.z + r);
    } else if (kind == OP_RECORD) {
        write_record(op_flags, a.y, a.z, a.w, offset, place);
    } else if (kind == OP_GENERATE) {
        store34(a.y, world(a.z));
    } else if (kind == OP_LIGHT) {
        write_light(a.y, a.z, a.w);
    } else if (kind == OP_AXES) {
        write_axes(op_flags, a.y, a.w, offset, place);
    }
}

[numthreads(64, 1, 1)] void main(uint3 id : SV_DispatchThreadID) {
    const uint k = id.x;
    if (k < op_count) {
        run(k);
        return;
    }
    const uint i = k - op_count;
    if (i >= transform_count)
        return;
#ifdef BLEND_MOTION
    const bool moved = (flags & BLEND_PREVIOUS) != 0u;
#else
    const bool moved = false;
#endif
    Mat34 w, p, n;
    blend_transform(i, moved, true, w, p, n);
    transforms[i * 6u] = asuint(w.r0);
    transforms[i * 6u + 1u] = asuint(w.r1);
    transforms[i * 6u + 2u] = asuint(w.r2);
    transforms[i * 6u + 3u] = asuint(n.r0);
    transforms[i * 6u + 4u] = asuint(n.r1);
    transforms[i * 6u + 5u] = asuint(n.r2);
#ifdef BLEND_MOTION
    if (moved) {
        previous[i * 3u] = asuint(p.r0);
        previous[i * 3u + 1u] = asuint(p.r1);
        previous[i * 3u + 2u] = asuint(p.r2);
    }
#endif
}
