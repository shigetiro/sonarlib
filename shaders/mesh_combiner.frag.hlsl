// The fragment shader of a combiner draw (rendering.md, Classic materials): it runs the material's stages one after
// another with the GameCube's integer arithmetic, as Dolphin's pixel shader generator writes it out
// (Source/Core/VideoCommon/PixelShaderGen.cpp), discards the fragment its alpha test fails, applies its fog, and
// discards the fragment below the material's alpha cutoff. Its coordinates are fixed point, in 128ths of a texel, as
// Dolphin's are, so that the indirect lookups offset them as the hardware does. mesh_combiner_early.frag defines
// SL_COMBINER_EARLY_DEPTH before including it, to test and write depth before it runs, and mesh_combiner_depth.frag
// SL_COMBINER_WRITES_DEPTH, to write the depth its depth texture gives. MESH_MOTION and MESH_DEPTH_COLOR also
// write motion and depth (targets.hlsli).
// The draw's fragment block in fragment storage buffer 0, the present's records (mesh.hlsli), at the row location 12
// names, holds the stages, packed as the GPU sink packs them (gpu_sink.cpp, CombinerUniforms), and the draw's starting
// registers and konst colors. Fragment textures 0 to 7 are the draw's, white where it binds none. Every float
// operation is exact, as mesh.hlsli's are: each float local is precise, each float a helper computes is assigned to a
// precise local before it is returned, and an interpolation is written out, not a lerp.
#include "targets.hlsli"

Texture2D<float4> texture0 : register(t0, space2);
Texture2D<float4> texture1 : register(t1, space2);
Texture2D<float4> texture2 : register(t2, space2);
Texture2D<float4> texture3 : register(t3, space2);
Texture2D<float4> texture4 : register(t4, space2);
Texture2D<float4> texture5 : register(t5, space2);
Texture2D<float4> texture6 : register(t6, space2);
Texture2D<float4> texture7 : register(t7, space2);
SamplerState sampler0 : register(s0, space2);
SamplerState sampler1 : register(s1, space2);
SamplerState sampler2 : register(s2, space2);
SamplerState sampler3 : register(s3, space2);
SamplerState sampler4 : register(s4, space2);
SamplerState sampler5 : register(s5, space2);
SamplerState sampler6 : register(s6, space2);
SamplerState sampler7 : register(s7, space2);
ByteAddressBuffer records : register(t8, space2);

// The draw's fragment block, row by row: its scalars, read once, and its arrays, read where they are used.
static uint block_row;
uint4 block_uint4(uint row) { return records.Load4((block_row + row) * 16u); }

static uint stage_count;
// Bit 0: the mesh has color 0; bit 1: color 1; bit 2 + n: texture coordinates n; bit 10 + n: coordinates n are divided
// by their q.
static uint inputs;
static uint swap;          // swap table t's source for channel c in bits 8t + 2c
static uint swizzles;      // texture n's channels in bits 2n: 0: r, g, b, a; 1: r, r, r, r; 2: r, r, r, g
static float alpha_cutoff; // 0: keeps every fragment
// The alpha test: the comparisons in 3 bits each from bit 0, the op in 2 from bit 6, the references in 8 each from
// bit 8 and the enable at bit 24.
static uint alpha_test;
// The material's sl_fog in 4 bits, its range adjustment at bit 4, its output from bit 8, its write in 2 bits from bit
// 13, and its constant alpha from bit 16, written when bit 12 is set. Bits 24 and 25: the parity of the target's
// column and row the view's logical frame starts at.
static uint fog;
static uint indirect_count;
// Texture n's sampler's level bias, in component n % 4 of lod_bias(n / 4).
float4 lod_bias(uint n) { return asfloat(block_uint4(2u + n)); }
int4 registers(uint n) { return asint(block_uint4(4u + n)); } // PREV and REG0 to REG2 before the first stage
int4 konst(uint n) { return asint(block_uint4(8u + n)); }
// The draw's fog: a and c; b's magnitude in 24 bits and its shift in 5 from bit 24; the color, red, green and blue in
// 8 bits each from bit 0; the range adjustment's center in the target's pixels and 1 over half the viewport's width;
// and its table, entry n in component n % 4 of fog_range_k(n / 4), in 64ths.
static float fog_a, fog_c;
static uint fog_b, fog_color;
static float fog_range_center, fog_range_scale;
// The depth texture: its sl_combiner_depth_texture in 2 bits and its sl_combiner_depth_format in 2 from bit 2; and the
// draw's bias, in 24 bits.
static uint depth_texture, depth_bias;
float4 fog_range_k(uint n) { return asfloat(block_uint4(14u + n)); }
// Indirect lookup n in component n: its texture in 3 bits, its coordinates in 3 from bit 4, and its scales in 4 each
// from bits 8 and 12.
static uint4 indirects;
// Row r of indirect matrix m in ind_matrix(2m + r): its entries, and in w the right shift its scale gives.
int4 ind_matrix(uint n) { return asint(block_uint4(18u + n)); }
// The texels coordinates n span (0: the size of the texture they sample) and texture n's size, s or width in 16 bits
// and t or height in 16 from bit 16, in component n % 4 of coord_size(n / 4) and texture_size(n / 4).
uint4 coord_size(uint n) { return block_uint4(24u + n); }
uint4 texture_size(uint n) { return block_uint4(26u + n); }
// x: the color unit; y: the alpha unit. Each holds a, b, c and d in 4 bits each from bit 0, the op in 4 bits from bit
// 16, the bias and the scale in 2 bits each from bit 20, the clamp at bit 24 and the destination in 2 bits from bit
// 25. z: the texture in 8 bits, the coordinates in 4 bits from bit 8, the channel in 4 bits from bit 12, the konst
// selections in 5 bits each from bits 16 and 21, and the swap tables in 2 bits each from bits 26 and 28. w: the
// indirect lookup in 2 bits, the format in 2 from bit 2, the bias in 3 from bit 4, the bump alpha in 2 from bit 7,
// the matrix in 4 from bit 9, the wraps in 3 each from bits 13 and 16, and the add at bit 19.
uint4 stages(uint n) { return block_uint4(28u + n); }

// The specialization (rendering.md, Shaders): the words of the block that a material fixes, as specialization
// constants 0 to 75, which the GPU sink sets in a copy of the SPIR-V before it makes a material's own pipeline. With
// bit 0 of special set the shader reads them in place of the block's, so that a driver's compiler folds the stages
// into the few operations the material needs; without it, as built, it interprets the block. Bit 1: the material
// has an alpha cutoff; bit 2: a constant alpha. What a draw may change stays the block's either way: the alpha
// test's references, the cutoff's value, the constant alpha's value and its pass's bit, the view's parity, and every
// word this list does not name. DXIL has no specialization constants: there they are plain constants of 0, and the
// shader interprets.
#ifdef __hlsl_dx_compiler
#define SPECIAL(id, name) static const uint name = 0u
#define SPECIAL_UNROLL
#else
#define SPECIAL(id, name) [[vk::constant_id(id)]] const uint name = 0u
#define SPECIAL_UNROLL [unroll]
#endif
#define SPECIAL_STAGE(n, id)                                                                                          \
    SPECIAL(id, special_stage##n##_x);                                                                                \
    SPECIAL(id + 1, special_stage##n##_y);                                                                            \
    SPECIAL(id + 2, special_stage##n##_z);                                                                            \
    SPECIAL(id + 3, special_stage##n##_w)
SPECIAL(0, special);
SPECIAL(1, special_stage_count);
SPECIAL(2, special_inputs);
SPECIAL(3, special_swap);
SPECIAL(4, special_alpha_test); // the compares, the op and the enable: the references stay the block's
SPECIAL(5, special_fog);        // the fog's kind and range, the output and the write: the rest stays the block's
SPECIAL(6, special_indirect_count);
SPECIAL(7, special_depth_texture);
SPECIAL(8, special_indirect0);
SPECIAL(9, special_indirect1);
SPECIAL(10, special_indirect2);
SPECIAL(11, special_indirect3);
SPECIAL_STAGE(0, 12);
SPECIAL_STAGE(1, 16);
SPECIAL_STAGE(2, 20);
SPECIAL_STAGE(3, 24);
SPECIAL_STAGE(4, 28);
SPECIAL_STAGE(5, 32);
SPECIAL_STAGE(6, 36);
SPECIAL_STAGE(7, 40);
SPECIAL_STAGE(8, 44);
SPECIAL_STAGE(9, 48);
SPECIAL_STAGE(10, 52);
SPECIAL_STAGE(11, 56);
SPECIAL_STAGE(12, 60);
SPECIAL_STAGE(13, 64);
SPECIAL_STAGE(14, 68);
SPECIAL_STAGE(15, 72);

#define SPECIAL_STAGE_OF(n) uint4(special_stage##n##_x, special_stage##n##_y, special_stage##n##_z, special_stage##n##_w)
uint4 special_stage(uint n) {
    switch (n) {
    case 0u: return SPECIAL_STAGE_OF(0);
    case 1u: return SPECIAL_STAGE_OF(1);
    case 2u: return SPECIAL_STAGE_OF(2);
    case 3u: return SPECIAL_STAGE_OF(3);
    case 4u: return SPECIAL_STAGE_OF(4);
    case 5u: return SPECIAL_STAGE_OF(5);
    case 6u: return SPECIAL_STAGE_OF(6);
    case 7u: return SPECIAL_STAGE_OF(7);
    case 8u: return SPECIAL_STAGE_OF(8);
    case 9u: return SPECIAL_STAGE_OF(9);
    case 10u: return SPECIAL_STAGE_OF(10);
    case 11u: return SPECIAL_STAGE_OF(11);
    case 12u: return SPECIAL_STAGE_OF(12);
    case 13u: return SPECIAL_STAGE_OF(13);
    case 14u: return SPECIAL_STAGE_OF(14);
    default: return SPECIAL_STAGE_OF(15);
    }
}
static bool specialized; // the shader is a material's own: it reads the constants
static bool has_cutoff;  // a fragment below alpha_cutoff is discarded: false only for a material known to have none

// Reads the block's scalars, at row row.
void load_block(uint row) {
    block_row = row;
    const uint4 r0 = block_uint4(0u), r1 = block_uint4(1u), r12 = block_uint4(12u), r13 = block_uint4(13u);
    specialized = (special & 1u) != 0u;
    has_cutoff = !specialized || (special & 2u) != 0u;
    stage_count = specialized ? special_stage_count : r0.x;
    inputs = specialized ? special_inputs : r0.y;
    swap = specialized ? special_swap : r0.z;
    swizzles = r0.w;
    alpha_cutoff = asfloat(r1.x);
    alpha_test = specialized ? special_alpha_test | (r1.y & 0x00FFFF00u) : r1.y;
    // The view's parity, and for a material with a constant alpha its value and its pass's bit.
    fog = specialized ? special_fog | (r1.z & ((special & 4u) != 0u ? 0x03FF1000u : 0x03000000u)) : r1.z;
    indirect_count = specialized ? special_indirect_count : r1.w;
    fog_a = asfloat(r12.x);
    fog_c = asfloat(r12.y);
    fog_b = r12.z;
    fog_color = r12.w;
    fog_range_center = asfloat(r13.x);
    fog_range_scale = asfloat(r13.y);
    depth_texture = specialized ? special_depth_texture : r13.z;
    depth_bias = r13.w;
    if (specialized)
        indirects = uint4(special_indirect0, special_indirect1, special_indirect2, special_indirect3);
    else
        indirects = block_uint4(17u);
}


struct Input {
    float4 position : SV_Position;
    [[vk::location(0)]] float4 color : TEXCOORD0;
    [[vk::location(1)]] float3 uv : TEXCOORD1; // s, t and q (mesh.hlsli)
    [[vk::location(2)]] float4 color1 : TEXCOORD2;
    [[vk::location(3)]] float3 uv1 : TEXCOORD3;
    [[vk::location(4)]] float3 uv2 : TEXCOORD4;
    [[vk::location(5)]] float3 uv3 : TEXCOORD5;
    [[vk::location(6)]] float3 uv4 : TEXCOORD6;
    [[vk::location(7)]] float3 uv5 : TEXCOORD7;
    [[vk::location(8)]] float3 uv6 : TEXCOORD8;
    [[vk::location(9)]] float3 uv7 : TEXCOORD9;
    MOTION_VARYINGS
    [[vk::location(12)]] nointerpolation uint fragment : TEXCOORD12; // the draw's fragment block's row
};

// Coordinates n: a set the mesh lacks reads 0, and a projected one is divided by its q unless q is 0, as Dolphin
// divides. Their gradients are taken where they are sampled, in branches on the draw's values alone, which are the
// same across a quad, and carry the level bias, which not every backend's sampler can apply.
float2 coords(Input input, uint n) {
    precise float3 stq;
    switch (n) {
    case 0u: stq = input.uv; break;
    case 1u: stq = input.uv1; break;
    case 2u: stq = input.uv2; break;
    case 3u: stq = input.uv3; break;
    case 4u: stq = input.uv4; break;
    case 5u: stq = input.uv5; break;
    case 6u: stq = input.uv6; break;
    default: stq = input.uv7; break;
    }
    if ((inputs & (4u << n)) == 0u)
        return float2(0.0, 0.0);
    precise const float2 projected = (inputs & (0x400u << n)) != 0u && stq.z != 0.0 ? stq.xy / stq.z : stq.xy;
    return projected;
}

// The registers, and the stage's texture, rasterized and konst values, as the current stage reads them. The shader
// indexes its arrays only with constants, reading and writing an element known only when it runs by comparing
// with each index in turn: an array indexed otherwise leaves the registers for memory on some GPUs, and made the
// shader about three times slower on one.
static int4 reg[4];
static int4 tex;
static int4 ras;
static int3 konst_rgb;
static int konst_a;

int4 reg_at(uint n) {
    int4 r = reg[0];
    [unroll]
    for (uint k = 1u; k < 4u; ++k)
        if (n == k)
            r = reg[k];
    return r;
}

int channel_of(int4 v, uint c) { return c == 0u ? v.x : c == 1u ? v.y : c == 2u ? v.z : v.w; }

float component(float4 v, uint c) { return c == 0u ? v.x : c == 1u ? v.y : c == 2u ? v.z : v.w; }

// A value through swap table t.
int4 swapped(int4 v, uint t) {
    const uint table = swap >> (8u * t);
    return int4(channel_of(v, table & 3u), channel_of(v, (table >> 2) & 3u), channel_of(v, (table >> 4) & 3u),
                channel_of(v, (table >> 6) & 3u));
}

// 255, 223, 191, 159, 128, 96, 64 and 32, for selections 0 to 7.
int fraction(uint sel) { return sel < 4u ? 255 - 32 * int(sel) : 32 * (8 - int(sel)); }

int3 select_konst_color(uint sel) {
    if (sel < 8u)
        return int3(1, 1, 1) * fraction(sel);
    if (sel < 12u)
        return int3(0, 0, 0);
    if (sel < 16u)
        return konst(sel - 12u).rgb;
    const int v = channel_of(konst(sel & 3u), (sel - 16u) >> 2);
    return int3(v, v, v);
}

int select_konst_alpha(uint sel) {
    if (sel < 8u)
        return fraction(sel);
    if (sel < 16u)
        return 0;
    return channel_of(konst(sel & 3u), (sel - 16u) >> 2);
}

int3 color_input(uint sel) {
    if (sel < 8u) {
        const int4 r = reg_at(sel >> 1);
        if ((sel & 1u) != 0u)
            return r.aaa;
        return r.rgb;
    }
    switch (sel) {
    case 8u: return tex.rgb;
    case 9u: return tex.aaa;
    case 10u: return ras.rgb;
    case 11u: return ras.aaa;
    case 12u: return int3(255, 255, 255);
    case 13u: return int3(128, 128, 128);
    case 14u: return konst_rgb;
    default: return int3(0, 0, 0);
    }
}

int alpha_input(uint sel) {
    if (sel < 4u)
        return reg_at(sel).a;
    switch (sel) {
    case 4u: return tex.a;
    case 5u: return ras.a;
    case 6u: return konst_a;
    default: return 0;
    }
}

// d + lerp(a, b, c) or d - lerp(a, b, c) with the bias and the scale: c is taken from 0 to 255 to 0 to 256, a scale
// above 1 applies inside the lerp, and the lerp rounds before its divide unless the result is halved.
int3 regular(int3 a, int3 b, int3 c, int3 d, uint op, uint bias, uint scale) {
    const int shift = scale == 1u ? 1 : scale == 2u ? 2 : 0;
    const int bias_value = bias == 1u ? 128 : bias == 2u ? -128 : 0;
    const int round_bias = scale == 3u ? 0 : op == 1u ? 127 : 128;
    const int3 lerp = ((((a << 8) + (b - a) * (c + (c >> 7))) << shift) + round_bias) >> 8;
    int3 result = (d + bias_value) << shift;
    if (op == 1u)
        result -= lerp;
    else
        result += lerp;
    if (scale == 3u)
        result >>= 1;
    return result;
}

// What a comparison compares in a and b: red, green and red as 16 bits, or blue, green and red as 24 bits.
int compared(int3 v, uint mode) {
    if (mode == 0u)
        return v.r;
    if (mode == 1u)
        return v.r + (v.g << 8);
    return v.r + (v.g << 8) + (v.b << 16);
}

int3 compare_color(uint op, int3 a, int3 b, int3 c) {
    const uint mode = (op - 8u) >> 1;
    const bool equal = (op & 1u) != 0u;
    if (mode == 3u) {
        if (equal)
            return c * int3(a == b);
        return c * int3(a > b);
    }
    const int x = compared(a, mode), y = compared(b, mode);
    if (equal ? x == y : x > y)
        return c;
    return int3(0, 0, 0);
}

int compare_alpha(uint op, int3 a, int3 b, int alpha_a, int alpha_b, int c) {
    const uint mode = (op - 8u) >> 1;
    const bool equal = (op & 1u) != 0u;
    const int x = mode == 3u ? alpha_a : compared(a, mode);
    const int y = mode == 3u ? alpha_b : compared(b, mode);
    return (equal ? x == y : x > y) ? c : 0;
}

float4 sample_texture(uint n, float2 uv, float bias) {
    switch (n) {
    case 0u: return texture0.SampleBias(sampler0, uv, bias);
    case 1u: return texture1.SampleBias(sampler1, uv, bias);
    case 2u: return texture2.SampleBias(sampler2, uv, bias);
    case 3u: return texture3.SampleBias(sampler3, uv, bias);
    case 4u: return texture4.SampleBias(sampler4, uv, bias);
    case 5u: return texture5.SampleBias(sampler5, uv, bias);
    case 6u: return texture6.SampleBias(sampler6, uv, bias);
    default: return texture7.SampleBias(sampler7, uv, bias);
    }
}

float4 sample_texture(uint n, float2 uv, float2 dx, float2 dy) {
    switch (n) {
    case 0u: return texture0.SampleGrad(sampler0, uv, dx, dy);
    case 1u: return texture1.SampleGrad(sampler1, uv, dx, dy);
    case 2u: return texture2.SampleGrad(sampler2, uv, dx, dy);
    case 3u: return texture3.SampleGrad(sampler3, uv, dx, dy);
    case 4u: return texture4.SampleGrad(sampler4, uv, dx, dy);
    case 5u: return texture5.SampleGrad(sampler5, uv, dx, dy);
    case 6u: return texture6.SampleGrad(sampler6, uv, dx, dy);
    default: return texture7.SampleGrad(sampler7, uv, dx, dy);
    }
}

uint2 unpacked(uint v) { return uint2(v & 0xFFFFu, v >> 16); }

uint2 texture_dims(uint map) { return unpacked(texture_size(map >> 2)[map & 3u]); }

// The texels coordinates n span for texture map: their own size, or the texture's.
uint2 coord_dims(uint n, uint map) {
    const uint2 size = unpacked(coord_size(n >> 2)[n & 3u]);
    const uint2 dims = texture_dims(map);
    return uint2(size.x != 0u ? size.x : dims.x, size.y != 0u ? size.y : dims.y);
}

// Texture map's sample at coordinates in 128ths of its texels, as 0 to 255, its channels as its format maps them.
// Implicit: at the level the device takes from the coordinates, with the texture's bias. Otherwise at the level of
// the gradients, those of the coordinates the level of detail comes from, in the texture's units, scaled by the bias.
int4 sample_fixed(uint map, int2 coord, float2 dx, float2 dy, bool implicit) {
    precise const float2 size = float2(texture_dims(map)) * 128.0;
    precise const float bias = component(lod_bias(map >> 2), map & 3u);
    precise const float2 at = float2(coord) / size;
    float4 s;
    if (implicit) {
        s = sample_texture(map, at, bias);
    } else {
        precise const float scale = exp2(bias);
        precise const float2 scaled_dx = dx * scale, scaled_dy = dy * scale;
        s = sample_texture(map, at, scaled_dx, scaled_dy);
    }
    const uint swizzle = (swizzles >> (2u * map)) & 3u;
    if (swizzle == 1u)
        s = s.rrrr;
    else if (swizzle == 2u)
        s = s.rrrg;
    precise const float4 scaled = round(saturate(s) * 255.0);
    return int4(scaled);
}

// A coordinate before its offset, wrapped as sl_indirect_wrap w wraps it.
int wrapped(int v, uint w) {
    if (w == 0u)
        return v;
    if (w >= 6u)
        return 0;
    return v & (((256 >> (w - 1u)) << 7) - 1);
}

// Whether an alpha passes comparison comp (sl_compare) with ref.
bool compares(uint comp, int alpha, int ref) {
    switch (comp) {
    case 1u: return alpha < ref;
    case 2u: return alpha == ref;
    case 3u: return alpha <= ref;
    case 4u: return alpha > ref;
    case 5u: return alpha != ref;
    case 6u: return alpha >= ref;
    case 7u: return true;
    default: return false;
    }
}

// Whether the alpha test keeps a fragment of this alpha: its two comparisons combined by its op (sl_alpha_op).
bool alpha_passes(int alpha) {
    const bool first = compares(alpha_test & 7u, alpha, int((alpha_test >> 8) & 255u));
    const bool second = compares((alpha_test >> 3) & 7u, alpha, int((alpha_test >> 16) & 255u));
    switch ((alpha_test >> 6) & 3u) {
    case 0u: return first && second;
    case 1u: return first || second;
    case 2u: return first != second;
    default: return first == second;
    }
}

float range_k(uint n) {
    precise const float k = component(fog_range_k(n >> 2), n & 3u) / 64.0;
    return k;
}

// The color through the draw's fog at this fragment's depth and x (render.h, sl_combiner_desc).
int3 apply_fog(int3 color, int z, float4 position) {
    precise float ze;
    if ((fog & 8u) != 0u)
        ze = fog_a * float(z) / 16777216.0;
    else
        ze = fog_a * 16777216.0 / float(int(fog_b & 0xFFFFFFu) - (z >> (fog_b >> 24)));
    if ((fog & 16u) != 0u) {
        precise const float x = (position.x - fog_range_center) * fog_range_scale;
        precise const float index = clamp(9.0 - abs(x) * 9.0, 0.0, 9.0);
        const uint lower = uint(index);
        precise const float k0 = range_k(lower), k1 = range_k(min(lower + 1u, 9u));
        precise const float k = max(k0 + (k1 - k0) * (index - float(lower)), 1.0 / 1048576.0);
        ze *= sqrt(x * x + k * k) / k;
    }
    precise float density = isnan(ze) ? 0.0 : clamp(ze - fog_c, 0.0, 1.0);
    switch (fog & 7u) {
    case 4u: density = 1.0 - exp2(-8.0 * density); break;
    case 5u: density = 1.0 - exp2(-8.0 * density * density); break;
    case 6u: density = exp2(-8.0 * (1.0 - density)); break;
    case 7u: density = exp2(-8.0 * (1.0 - density) * (1.0 - density)); break;
    default: break;
    }
    precise const float fraction = round(density * 256.0);
    const int f = int(fraction);
    const int3 fog_rgb = int3(fog_color & 255u, (fog_color >> 8) & 255u, (fog_color >> 16) & 255u);
    return (color * (256 - f) + fog_rgb * f) >> 8;
}

struct Output {
    float4 color : SV_Target0;
#ifdef MESH_MOTION
    float2 motion : SV_Target1;
#ifdef MESH_DEPTH_COLOR
    float depth_color : SV_Target2;
#endif
#elif defined(MESH_DEPTH_COLOR)
    float depth_color : SV_Target1;
#endif
#ifdef SL_COMBINER_WRITES_DEPTH
    float depth : SV_Depth;
#endif
};

#ifdef SL_COMBINER_EARLY_DEPTH
[earlydepthstencil]
#endif
Output main(Input input) {
    load_block(input.fragment);
    // A draw where a texture's bias passes ±2, which a device may clamp, samples every read by its gradients; the
    // others sample implicitly where nothing moves a read's coordinate (gpu_sink.cpp, own_pipeline()).
    const bool gradients = any(max(abs(lod_bias(0u)), abs(lod_bias(1u))) > 2.0);
    // Each indirect lookup's s, t and u: its texture's alpha, blue and green.
    int3 lookups[4];
    [unroll]
    for (uint j = 0u; j < 4u; ++j) {
        lookups[j] = int3(0, 0, 0);
        if (j < indirect_count) {
            const uint ind = indirects[j];
            const uint map = ind & 7u, coord = (ind >> 4) & 7u;
            const uint2 shift = uint2((ind >> 8) & 15u, (ind >> 12) & 15u);
            precise const float2 size = float2(coord_dims(coord, map));
            precise const float2 grad = size / (float2(texture_dims(map)) * exp2(float2(shift)));
            precise const float2 uv = coords(input, coord);
            precise const float2 at = uv * size * 128.0, dx = ddx(uv) * grad, dy = ddy(uv) * grad;
            const int4 s = sample_fixed(map, int2(at) >> shift, dx, dy, !gradients);
            lookups[j] = s.abg;
        }
    }
    precise const float4 rounded0 = round(saturate(input.color) * 255.0), rounded1 = round(saturate(input.color1) * 255.0);
    const int4 color0 = int4(rounded0) * int((inputs & 1u) != 0u);
    const int4 color1 = int4(rounded1) * int((inputs & 2u) != 0u);

    [unroll]
    for (uint r = 0u; r < 4u; ++r)
        reg[r] = registers(r);
    uint color_dest = 0u, alpha_dest = 0u;
    int2 tevcoord = int2(0, 0);
    int bump = 0;
    int4 last_texel = int4(0, 0, 0, 0); // the last stage's to sample, before its swap table, as Dolphin keeps it
    const uint count = min(stage_count, 16u);
    // Unrolled where the count is a constant, a specialized material's, so that each stage's words fold.
    SPECIAL_UNROLL
    for (uint i = 0u; i < count; ++i) {
        uint4 stage;
        if (specialized)
            stage = special_stage(i);
        else
            stage = stages(i);
        const uint cu = stage.x, au = stage.y, misc = stage.z, ind = stage.w;

        // The stage's coordinates, offset by its indirect lookup (render.h, sl_combiner_stage_indirect), as Dolphin
        // offsets them; they wrap at 24 bits.
        const uint map = misc & 255u;
        const uint coord = (misc >> 8) & 7u;
        precise const float2 size =
            float2(map < 8u ? coord_dims(coord, map) : unpacked(coord_size(coord >> 2)[coord & 3u]));
        precise const float2 uv = coords(input, coord);
        precise const float2 at = uv * size * 128.0;
        const int2 fixpoint = int2(at);
        const uint lookup = ind & 3u, format = (ind >> 2) & 3u, bias = (ind >> 4) & 7u;
        const uint bump_alpha = (ind >> 7) & 3u, mtx = (ind >> 9) & 15u;
        int2 offset = int2(0, 0);
        // A stage an indirect matrix offsets, a wrap wraps or the previous stage's coordinate adds to is moved: it
        // samples at its coordinate's level before the move.
        bool moved = ((ind >> 13) & 7u) != 0u || ((ind >> 16) & 7u) != 0u || ((ind >> 19) & 1u) != 0u;
        if (lookup < indirect_count) {
            int3 l = lookups[0];
            [unroll]
            for (uint k = 1u; k < 4u; ++k)
                if (lookup == k)
                    l = lookups[k];
            if (bump_alpha != 0u)
                bump = (channel_of(int4(l, 0), bump_alpha - 1u) << (format == 0u ? 0 : 6 - int(format))) & 248;
            const uint number = mtx & 3u, kind = mtx >> 2;
            if (number != 0u && kind != 3u) {
                moved = true;
                int3 c = l >> (format == 0u ? 0 : int(format) + 2);
                c += int3((bias & 1u) != 0u, (bias & 2u) != 0u, (bias & 4u) != 0u) * (format == 0u ? -128 : 1);
                const int4 row0 = ind_matrix(2u * (number - 1u)), row1 = ind_matrix(2u * (number - 1u) + 1u);
                if (kind == 0u)
                    offset = int2(dot(row0.xyz, c), dot(row1.xyz, c)) >> 3;
                else if (kind == 1u)
                    offset = (fixpoint * c.xx) >> 8;
                else
                    offset = (fixpoint * c.yy) >> 8;
                offset = row0.w >= 0 ? offset >> row0.w : offset << -row0.w;
            }
        }
        const int2 base = int2(wrapped(fixpoint.x, (ind >> 13) & 7u), wrapped(fixpoint.y, (ind >> 16) & 7u));
        tevcoord = ((ind >> 19) & 1u) != 0u ? tevcoord + base + offset : base + offset;
        tevcoord = (tevcoord << 8) >> 8;

        tex = int4(255, 255, 255, 255);
        if (map < 8u) {
            precise const float2 grad = size / float2(texture_dims(map));
            precise const float2 dx = ddx(uv) * grad, dy = ddy(uv) * grad;
            last_texel = sample_fixed(map, tevcoord, dx, dy, !(gradients || moved));
            tex = swapped(last_texel, (misc >> 28) & 3u);
        }
        const uint channel = (misc >> 12) & 15u;
        ras = int4(0, 0, 0, 0);
        if (channel == 4u)
            ras = color0;
        else if (channel == 5u)
            ras = color1;
        else if (channel == 7u)
            ras = int4(1, 1, 1, 1) * bump;
        else if (channel == 8u)
            ras = int4(1, 1, 1, 1) * (bump | (bump >> 5));
        ras = swapped(ras, (misc >> 26) & 3u);
        konst_rgb = select_konst_color((misc >> 16) & 31u);
        konst_a = select_konst_alpha((misc >> 21) & 31u);

        // Both units read their inputs before either writes; a, b and c take the low 8 bits.
        const int3 ca = color_input(cu & 15u) & 255;
        const int3 cb = color_input((cu >> 4) & 15u) & 255;
        const int3 cc = color_input((cu >> 8) & 15u) & 255;
        const int3 cd = color_input((cu >> 12) & 15u);
        const int aa = alpha_input(au & 15u) & 255;
        const int ab = alpha_input((au >> 4) & 15u) & 255;
        const int ac = alpha_input((au >> 8) & 15u) & 255;
        const int ad = alpha_input((au >> 12) & 15u);

        const uint cop = (cu >> 16) & 15u;
        int3 color;
        if (cop >= 8u)
            color = cd + compare_color(cop, ca, cb, cc);
        else
            color = regular(ca, cb, cc, cd, cop, (cu >> 20) & 3u, (cu >> 22) & 3u);
        if (((cu >> 24) & 1u) != 0u)
            color = clamp(color, int3(0, 0, 0), int3(255, 255, 255));
        else
            color = clamp(color, int3(-1024, -1024, -1024), int3(1023, 1023, 1023));
        const uint aop = (au >> 16) & 15u;
        int alpha;
        if (aop >= 8u)
            alpha = ad + compare_alpha(aop, ca, cb, aa, ab, ac);
        else
            alpha = regular(int3(aa, aa, aa), int3(ab, ab, ab), int3(ac, ac, ac), int3(ad, ad, ad), aop,
                            (au >> 20) & 3u, (au >> 22) & 3u)
                        .x;
        alpha = ((au >> 24) & 1u) != 0u ? clamp(alpha, 0, 255) : clamp(alpha, -1024, 1023);

        color_dest = (cu >> 25) & 3u;
        alpha_dest = (au >> 25) & 3u;
        [unroll]
        for (uint k = 0u; k < 4u; ++k) {
            if (color_dest == k)
                reg[k].rgb = color;
            if (alpha_dest == k)
                reg[k].a = alpha;
        }
    }

    // The last stage's outputs, in their low 8 bits.
    const int4 out_value = int4(reg_at(color_dest).rgb, reg_at(alpha_dest).a) & 255;
    if ((alpha_test >> 24) != 0u && !alpha_passes(out_value.a))
        discard;
    // RGBA6's dither, as Dolphin's: 0, 2, 3 and 1 added in a 2 x 2 pattern, the color scaled by 63 / 64 to make room.
    // The pattern starts at the view's logical frame, so a wider display's columns beside the frame do not move it.
    int4 fogged = out_value;
    const uint output = (fog >> 8) & 3u;
    if (output == 2u) {
        const int2 d = (int2(input.position.xy) + int2((fog >> 24) & 1u, (fog >> 25) & 1u)) & 1;
        fogged.rgb = fogged.rgb - (fogged.rgb >> 6) + abs(d.y * 3 - d.x * 2);
    }
    // The depth in 24 bits, through the depth texture (render.h, sl_combiner_desc): Z8 reads the texel's alpha,
    // Z16 its alpha over its red and Z24X8 its red, green and blue, from the top.
    precise const float rounded_z = round(input.position.z * 16777215.0);
    int z = clamp(int(rounded_z), 0, 16777215);
    if ((depth_texture & 3u) != 0u) {
        const uint format = (depth_texture >> 2) & 3u;
        int texel_z = last_texel.a;
        if (format == 1u)
            texel_z = last_texel.r + (last_texel.a << 8);
        else if (format == 2u)
            texel_z = (last_texel.r << 16) + (last_texel.g << 8) + last_texel.b;
        texel_z += int(depth_bias & 0xFFFFFFu);
        z = ((depth_texture & 3u) == 1u ? z + texel_z : texel_z) & 0xFFFFFF;
    }
    if ((fog & 7u) != 0u)
        fogged.rgb = apply_fog(fogged.rgb, z, input.position);
    // RGBA6 keeps each channel's top 6 bits, read back as the GameCube reads them, with their top bits repeated
    // below. Dolphin divides by 63 instead, which can differ by 1.
    const int4 six = fogged >> 2;
    const int4 quantized = output != 0u ? (six << 2) | (six >> 4) : fogged;
    precise const float cutoff_alpha = float(quantized.a) / 255.0;
    if (has_cutoff && cutoff_alpha < alpha_cutoff)
        discard;
    // The write (render.h, sl_combiner_write): the value, 0, 255 or the value inverted.
    const uint write = (fog >> 13) & 3u;
    int4 written = quantized;
    if (write == 1u)
        written = int4(0, 0, 0, 0);
    else if (write == 2u)
        written = int4(255, 255, 255, 255);
    else if (write == 3u)
        written = 255 - quantized;
    precise float4 result = float4(written) / 255.0;
    // The constant alpha, quantized as the output is (render.h, sl_combiner_desc).
    if ((fog & 0x1000u) != 0u) {
        const int a = int((fog >> 16) & 255u);
        result.a = float(output != 0u ? ((a >> 2) << 2) | (a >> 6) : a) / 255.0;
    }
    Output o;
    o.color = result;
    WRITE_MOTION(o, input);
#ifdef SL_COMBINER_WRITES_DEPTH
    precise const float written_z = float(z) / 16777215.0;
    o.depth = written_z;
#endif
#ifdef MESH_DEPTH_COLOR
#ifdef SL_COMBINER_WRITES_DEPTH
    o.depth_color = o.depth;
#else
    o.depth_color = input.position.z;
#endif
#endif
    return o;
}
