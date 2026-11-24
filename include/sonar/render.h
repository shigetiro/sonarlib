/* Rendering (rendering.md): resources, frame recording, and the presenter's interpolation between the two latest
   frames (time-and-interpolation.md, Interpolation).

   Threads. Two roles share this header. The game thread creates and releases resources and records frames: every
   function from sl_mesh_create to sl_frame_submit. The presenter, on the main thread, calls sl_render_present.
   In callback mode (runtime.h) one thread plays both roles. The two meet only at submission: the presenter keeps
   the two latest submitted frames, and neither thread ever waits for the other's work. sl_render_init and
   sl_render_shutdown are for the main thread while no other render call runs; the queries marked "any thread"
   may run anywhere.

   Frames. sl_frame_begin hands out the frame to record. Views, transforms and draws go into it in any order the
   game likes, and sl_frame_submit hands it to the presenter. Each frame holds at most the counts its descriptor
   sets: recording allocates nothing, and a full frame drops the call and counts an overflow (SL_ERROR_BUSY or a
   zero handle) instead of growing.

   Identity. A transform's 64-bit id matches it with the same transform in the previous frame. The presenter blends
   each matched pair at alpha, decomposed: rotation slerped, scale and translation lerped. A transform without a
   match, or one that snaps, shows the current frame's matrix. At alpha 1 every transform and camera is bit-identical
   to the current frame's.

   Sinks. Frames go to a sink. The null sink (SL_RENDER_SINK_NULL) has no GPU device: it checks each submitted
   frame's handles and structure, logs and counts what is wrong, and can hash each frame. The GPU sink
   (SL_RENDER_SINK_GPU) checks and hashes frames the same way, and draws each presented frame into the main
   target: an image of a fixed size, the virtual display. Every window then shows that image, scaled to fit with
   black bars (rendering.md, GPU sink). With no window it renders all the same, for captures and tests
   (sl_render_read_pixels).

   Not covered yet: render targets other than the main one and the 2D layer, and queries. */
#ifndef SONAR_RENDER_H
#define SONAR_RENDER_H

#include <sonar/base/math.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* A mesh, a texture or a material. A zero handle is invalid; a released one is stale. A frame's own mesh
   (sl_frame_mesh) is valid in that frame only. */
typedef struct sl_mesh {
    uint32_t id;
} sl_mesh;

typedef struct sl_texture {
    uint32_t id;
} sl_texture;

typedef struct sl_material {
    uint32_t id;
} sl_material;

/* A view or a transform of one frame: valid in that frame only. A zero handle is invalid. */
typedef struct sl_view {
    uint32_t id;
} sl_view;

typedef struct sl_xform {
    uint32_t id;
} sl_xform;

/* A light of the frame being recorded (sl_frame_light), valid in that frame only. */
typedef struct sl_light {
    uint32_t id;
} sl_light;

/* The frame being recorded. */
typedef struct sl_frame sl_frame;

/* ---- Identity ---------------------------------------------------------------------------------------------- */

/* A transform's identity from an owner and an ordinal within it. The owner is a pointer or an integer: an
   object, a model, an actor. The ordinal, below 2^24, tells the owner's transforms apart: a joint, a part. Never
   0. The owner fills bits 24 to 62, the ordinal bits 0 to 23, and bit 63 is set. Pure: any thread.

   A pointer owner makes ids, and so frame hashes, differ from run to run; integer owners keep them stable. */
static inline uint64_t sl_id_make(uint64_t owner, uint32_t ordinal) {
    uint64_t x = owner + 0x9e3779b97f4a7c15ull; /* splitmix64 */
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ull;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebull;
    x ^= x >> 31;
    return (1ull << 63) | ((x >> 25) << 24) | (uint64_t)(ordinal & 0xffffffu);
}

#define SL_ID(owner, ordinal) sl_id_make((uint64_t)(uintptr_t)(owner), (uint32_t)(ordinal))

/* ---- Lifetime ---------------------------------------------------------------------------------------------- */

typedef enum sl_render_sink {
    SL_RENDER_SINK_NULL = 0, /* no GPU device: checks and hashes frames */
    SL_RENDER_SINK_GPU = 1   /* draws on a GPU device into the main target, which windows show */
} sl_render_sink;

/* The GPU sink's backend (rendering.md, GPU layer). */
typedef enum sl_gpu_backend {
    SL_GPU_BACKEND_AUTO = 0,   /* SDL_GPU where it can run, else OpenGL */
    SL_GPU_BACKEND_SDLGPU = 1, /* Vulkan, Direct3D 12 or Metal, through SDL_GPU */
    SL_GPU_BACKEND_GL = 2      /* OpenGL 3.3 or OpenGL ES 3.0 */
} sl_gpu_backend;

/* sl_render_desc.flags */
#define SL_RENDER_HASH_FRAMES 0x1u /* hash every submitted frame (sl_render_frame_hash) */
/* The GPU sink draws motion vectors beside the main target (sl_render_read_motion); without a GPU that can, it draws
   without them, logged. The null sink ignores it. */
#define SL_RENDER_MOTION_VECTORS 0x2u
/* Each submitted frame is flattened into a capture (render_capture.h, sl_capture_take): the module keeps a copy of
   every mesh's vertices and indices and hashes every texture's texels at creation, and builds the capture at
   sl_frame_submit on the game thread, which allocates. The frame hash and the sinks are the same with it and
   without it. */
#define SL_RENDER_CAPTURE_FRAMES 0x4u

/* What antialiases the GPU sink's main target before it is scaled, at its own resolution (rendering.md,
   Post-processing and upscaling). */
typedef enum sl_antialias {
    SL_ANTIALIAS_NONE = 0,
    SL_ANTIALIAS_SMAA = 1, /* Enhanced Subpixel Morphological Antialiasing, SMAA 1x at its high preset, luma edges */
    SL_ANTIALIAS_SMAA_ULTRA = 2 /* SMAA 1x at its ultra preset: edges of half the contrast, and longer searches */
} sl_antialias;

/* How the GPU sink's main target is scaled into each window, where it lands letterboxed (rendering.md,
   Post-processing and upscaling). */
typedef enum sl_upscale {
    SL_UPSCALE_BILINEAR = 0, /* linear filtered */
    SL_UPSCALE_POINT = 1,    /* each window pixel the target pixel under its center */
    /* point scaled to the largest whole multiple of the target that fits, then linear: square pixels with soft
       edges */
    SL_UPSCALE_SHARP_BILINEAR = 2,
    SL_UPSCALE_AREA = 3,    /* each window pixel the average of the target it covers: for a target larger than it */
    SL_UPSCALE_BICUBIC = 4, /* Catmull-Rom */
    /* AMD FidelityFX Super Resolution 1's edge-adaptive upsampling (EASU); area where the window shows the target
       smaller */
    SL_UPSCALE_FSR1 = 5
} sl_upscale;

/* What sharpens the upscaled image. */
typedef enum sl_sharpen {
    SL_SHARPEN_NONE = 0,
    SL_SHARPEN_RCAS = 1 /* FSR 1's robust contrast-adaptive sharpening, after any upscale */
} sl_sharpen;

/* The GPU sink's post chain (sl_render_set_post), in the order its stages run. Zeroed: no antialiasing, bilinear,
   no sharpening. */
typedef struct sl_post_desc {
    sl_antialias antialias;
    sl_upscale upscale;
    sl_sharpen sharpen;
    /* RCAS's strength, 0 to 1: 2 to the power of minus the stops below the most; 0: FSR 1's default of 0.2 stops,
       about 0.8706 */
    float sharpness;
} sl_post_desc;

/* A zeroed field means its documented default. Per-frame capacities are fixed at init: every frame slot is
   allocated then. */
typedef struct sl_render_desc {
    uint32_t max_meshes;       /* live and pending release at once; 0: 4096 */
    uint32_t max_materials;    /* 0: 4096 */
    uint32_t max_textures;     /* 0: 4096 */
    uint32_t max_views;        /* per frame; 0: 16 */
    uint32_t max_draws;        /* per frame; 0: 4096 */
    uint32_t max_xforms;       /* per frame; 0: 4096 */
    uint32_t max_xform_refs;   /* per frame: the transforms all draws name together; 0: 2 * max_draws */
    uint32_t max_texture_refs; /* per frame: the texture bindings all draws make together; 0: max_draws */
    /* per frame: sl_xform_snap and sl_owner_snap calls, and sl_xform_forget calls between submits; 0: 256 */
    uint32_t max_snaps;
    uint32_t max_copies;       /* per frame: sl_frame_copy calls; 0: 64 */
    uint32_t max_owner_depth;  /* sl_owner_begin nesting; 0: 16 */
    uint32_t max_frame_meshes; /* per frame: sl_frame_mesh calls; 0: 256 */
    /* per frame: the vertices and indices of its meshes (sl_frame_mesh) together, each rounded up to 16 bytes;
       0: 1 MiB; at most 1 GiB */
    uint32_t max_frame_mesh_bytes;
    uint32_t max_lights;     /* per frame: sl_frame_light calls; 0: 256 */
    uint32_t max_light_refs; /* per frame: the lights all draws name together; 0: 2 * max_draws */
    sl_render_sink sink;
    sl_gpu_backend backend; /* the GPU sink's */
    uint32_t width, height; /* the GPU sink's main target, in logical pixels, at most 16384; 0: 640 x 480 */
    uint32_t render_scale;  /* the GPU sink's pixels a side per logical pixel, 1 to 16, the main target at most 16384
                               a side; 0: 1. sl_render_set_scale changes it. */
    /* The GPU sink's display aspect ratio, aspect_width : aspect_height, for widescreen: the main target is widened
       to it (sl_render_set_aspect). 0 for both: width : height, the logical size's. The scale, the ratio and the
       post chain hold until a window bound to the video settings has its first frame: the target and the chain
       then follow that window (sl_window_settings_bind, window.h). */
    uint32_t aspect_width, aspect_height;
    sl_post_desc post; /* the GPU sink's post chain (sl_render_set_post), until a bound window's first frame */
    /* The GPU sink's samples a pixel of the main target (MSAA): 0 or 1 for one, 2, 4 or 8. Where the GPU cannot, the
       most below it that it can (sl_render_get_samples). sl_render_set_samples changes it, and it too holds until
       a bound window's first frame: the count then follows that window's sonar.video.msaa. */
    uint32_t samples;
    uint32_t flags; /* SL_RENDER_* */
    /* a matched transform that places a draw in a perspective view (one of its transforms, or such a joint's root)
       and moves further than this, times the larger of 1 and its largest scale, snaps; orthographic views snap only
       by turn, marks and identity; 0: never by distance */
    float snap_distance;
    const char* pipeline_cache; /* the GPU sink's pipeline list, a host path (rendering.md, Pipeline list), of the
                                   general and specialized pipelines made; NULL: "pipelines.slpc" in
                                   SL_USER_DIR_CACHE after sl_fs_init, else none; "": none */
    uint32_t max_models;        /* live and pending release at once; 0: 4096 */
} sl_render_desc;

/* Starts the render module; NULL desc means every default. SL_ERROR_NOT_INITIALIZED before sl_init,
   SL_ERROR_ALREADY_INITIALIZED while started, SL_ERROR_INVALID_ARGUMENT for an unknown sink or backend or a
   negative snap_distance or a render_scale above 16 or only one of aspect_width and aspect_height set or a post
   chain sl_render_set_post refuses or samples other than 0, 1, 2, 4 or 8,
   SL_ERROR_OUT_OF_MEMORY when the frame slots do not fit. Main
   thread.

   The GPU sink: SL_ERROR_INVALID_ARGUMENT for a width or height above 16384 divided by the render scale or a target
   that its aspect ratio widens past 16384,
   SL_ERROR_UNSUPPORTED when the backend is not built or finds no GPU it can use. Start the window
   system first (sl_window_init), so the device shares its video driver, and create windows after this call:
   they then present through the device from the start. A window created before tries to move to the device and,
   where the platform refuses, keeps its black software surface (rendering.md, Windows). */
SL_API sl_result sl_render_init(const sl_render_desc* desc);
/* Drops every frame, destroys every resource still alive and stops. sl_shutdown does this too, before it stops the
   window system. Main thread, while no other render call runs. */
SL_API void sl_render_shutdown(void);
/* Nonzero while started. Any thread. */
SL_API int sl_render_is_initialized(void);
/* Holds the renderer for every render call the calling thread makes until the matching sl_render_hold_end: each call
   holds it for its own length otherwise, counting itself in and out (rendering.md, Threads). Holds nest, and the
   outermost end lets go. A shutdown on another thread waits for the hold to end, so a hold spans only work that ends
   without waiting for another thread. A shutdown inside the thread's own hold returns, and the hold's later calls find
   no renderer, as do those of a hold begun before an init. Any thread. */
SL_API void sl_render_hold_begin(void);
/* Ends the calling thread's innermost hold; without one, does nothing. Any thread. */
SL_API void sl_render_hold_end(void);

/* ---- Resources --------------------------------------------------------------------------------------------- */

/* What one vertex attribute means. COLOR and TEXCOORD are color 0 and texture coordinates 0; a combiner also reads
   color 1 and coordinates 1 to 7, and its coordinate generators the normal, binormal and tangent. */
typedef enum sl_vertex_semantic {
    SL_VERTEX_POSITION = 0,
    SL_VERTEX_NORMAL = 1,
    SL_VERTEX_COLOR = 2,
    SL_VERTEX_TEXCOORD = 3,
    SL_VERTEX_JOINTS = 4,  /* UINT8X4: x is the vertex's joint, an index into the draw's transforms */
    SL_VERTEX_WEIGHTS = 5, /* accepted and ignored for now */
    SL_VERTEX_COLOR1 = 6,
    SL_VERTEX_TEXCOORD1 = 7, /* to SL_VERTEX_TEXCOORD7, in order */
    SL_VERTEX_TEXCOORD2 = 8,
    SL_VERTEX_TEXCOORD3 = 9,
    SL_VERTEX_TEXCOORD4 = 10,
    SL_VERTEX_TEXCOORD5 = 11,
    SL_VERTEX_TEXCOORD6 = 12,
    SL_VERTEX_TEXCOORD7 = 13,
    SL_VERTEX_BINORMAL = 14,
    SL_VERTEX_TANGENT = 15
} sl_vertex_semantic;

typedef enum sl_vertex_format {
    SL_VERTEX_FLOAT1 = 0,
    SL_VERTEX_FLOAT2 = 1,
    SL_VERTEX_FLOAT3 = 2,
    SL_VERTEX_FLOAT4 = 3,
    SL_VERTEX_UNORM8X4 = 4,
    SL_VERTEX_UINT8X4 = 5,
    SL_VERTEX_SNORM16X2 = 6,
    SL_VERTEX_SNORM16X4 = 7
} sl_vertex_format;

/* Most attributes one mesh describes. */
#define SL_MESH_MAX_ATTRIBUTES 16

typedef struct sl_vertex_attribute {
    sl_vertex_semantic semantic;
    sl_vertex_format format;
    uint32_t offset; /* bytes into the vertex */
} sl_vertex_attribute;

typedef enum sl_index_format {
    SL_INDEX_NONE = 0, /* unindexed: ranges count vertices */
    SL_INDEX_U16 = 1,
    SL_INDEX_U32 = 2
} sl_index_format;

/* PARTICLES is a particle set's (sl_frame_particles) alone: its vertices are sl_particle records, one quad each. */
typedef enum sl_primitive {
    SL_PRIMITIVE_TRIANGLES = 0,
    SL_PRIMITIVE_LINES = 1,
    SL_PRIMITIVE_POINTS = 2,
    SL_PRIMITIVE_PARTICLES = 3
} sl_primitive;

/* A mesh's layout, sizes and data. The data pointers are read only during sl_mesh_create: the GPU sink copies the
   data to the device, and data left NULL is zero there. The GPU sink draws the position (FLOAT2 to FLOAT4 or
   SNORM16), the color (FLOAT3, FLOAT4 or UNORM8X4, else white) and the first texture coordinates (FLOAT2 or
   SNORM16X2, which needs a texture to show). A combiner also reads color 1 and texture coordinates 1 to 7, in the
   same formats; the GPU sink ignores the other attributes for now. Lines and points are one pixel of the main target
   wide, at any render scale. A triangle mesh may have joints (SL_VERTEX_JOINTS, UINT8X4 alone): each vertex is then
   drawn by the transform its joint names, x of the four, its position, normal, binormal and tangent taken to world
   space by it. Joints in another format, or on lines or points, make the desc invalid. Weights are ignored. */
typedef struct sl_mesh_desc {
    uint32_t vertex_count;
    uint32_t vertex_stride; /* bytes; at least the end of every attribute */
    const sl_vertex_attribute* attributes;
    uint32_t attribute_count; /* 1 to SL_MESH_MAX_ATTRIBUTES */
    uint32_t index_count;     /* 0 with SL_INDEX_NONE */
    sl_index_format index_format;
    sl_primitive primitive;
    const void* vertices; /* vertex_count * vertex_stride bytes, or NULL */
    const void* indices;  /* index_count indices, or NULL; when given, every index must be below vertex_count */
    const char* debug_name;
} sl_mesh_desc;

/* How a fragment's color c meets the target's d: OPAQUE replaces it, ALPHA gives c * c.a + d * (1 - c.a), ADD
   c * c.a + d, MULTIPLY c * d, and CUSTOM the material's blend_equation. */
typedef enum sl_blend {
    SL_BLEND_OPAQUE = 0,
    SL_BLEND_ALPHA = 1,
    SL_BLEND_ADD = 2,
    SL_BLEND_MULTIPLY = 3,
    SL_BLEND_CUSTOM = 4
} sl_blend;

/* What a blend equation scales the fragment's color (the source) or the target's (the destination) by: zero, one,
   either's color or alpha, or one less it. A color factor scales the alpha by its alpha. */
typedef enum sl_blend_factor {
    SL_BLEND_FACTOR_ZERO = 0,
    SL_BLEND_FACTOR_ONE = 1,
    SL_BLEND_FACTOR_SRC_COLOR = 2,
    SL_BLEND_FACTOR_INV_SRC_COLOR = 3,
    SL_BLEND_FACTOR_DST_COLOR = 4,
    SL_BLEND_FACTOR_INV_DST_COLOR = 5,
    SL_BLEND_FACTOR_SRC_ALPHA = 6,
    SL_BLEND_FACTOR_INV_SRC_ALPHA = 7,
    SL_BLEND_FACTOR_DST_ALPHA = 8,
    SL_BLEND_FACTOR_INV_DST_ALPHA = 9
} sl_blend_factor;

/* ADD gives source * src + destination * dst, SUBTRACT destination * dst - source * src, as GX subtracts; each is
   clamped to 0 to 1. */
typedef enum sl_blend_op { SL_BLEND_OP_ADD = 0, SL_BLEND_OP_SUBTRACT = 1 } sl_blend_op;

/* SL_BLEND_CUSTOM's equation, one for red, green and blue and one for alpha. */
typedef struct sl_blend_equation {
    uint8_t color_src, color_dst, color_op; /* sl_blend_factor, sl_blend_factor, sl_blend_op */
    uint8_t alpha_src, alpha_dst, alpha_op;
} sl_blend_equation;

/* Front faces wind counter-clockwise in clip space with y up. */
typedef enum sl_cull { SL_CULL_BACK = 0, SL_CULL_FRONT = 1, SL_CULL_NONE = 2 } sl_cull;

/* A classic material's combiner (rendering.md, Classic materials): up to 16 stages, each with a color unit for red,
   green and blue and an alpha unit for alpha, that combine four inputs into a register as the GameCube's TEV does.
   Every value is numbered as the GX API numbers it (GX_CC_*, GX_CA_*, GX_TEV_*, GX_TB_*, GX_CS_*, GX_KCSEL_*,
   GX_KASEL_* and GX_COLOR*), and the structures keep the fields of formats/gx's sl_gx_tev_combiner,
   sl_gx_tev_stage and swap tables in their meanings and order, so a format module copies them across as they are.

   The GPU sink runs it with the hardware's integer precision. Inputs a, b and c are 8 bits: a register's value is
   taken modulo 256. Input d and the registers are signed 11 bits, -1024 to 1023. A unit adds the bias to d,
   scales, rounds and clamps as the hardware does. The fragment's color is the last stage's output registers modulo
   256, over 255. */

/* A color unit's inputs. */
typedef enum sl_combiner_color_input {
    SL_CC_CPREV = 0, /* PREV's red, green and blue */
    SL_CC_APREV = 1, /* PREV's alpha in all three */
    SL_CC_C0 = 2,
    SL_CC_A0 = 3,
    SL_CC_C1 = 4,
    SL_CC_A1 = 5,
    SL_CC_C2 = 6,
    SL_CC_A2 = 7,
    SL_CC_TEXC = 8,
    SL_CC_TEXA = 9,
    SL_CC_RASC = 10, /* the rasterized color */
    SL_CC_RASA = 11,
    SL_CC_ONE = 12,  /* 255 */
    SL_CC_HALF = 13, /* 128 */
    SL_CC_KONST = 14,
    SL_CC_ZERO = 15
} sl_combiner_color_input;

/* An alpha unit's inputs. */
typedef enum sl_combiner_alpha_input {
    SL_CA_APREV = 0,
    SL_CA_A0 = 1,
    SL_CA_A1 = 2,
    SL_CA_A2 = 3,
    SL_CA_TEXA = 4,
    SL_CA_RASA = 5,
    SL_CA_KONST = 6,
    SL_CA_ZERO = 7
} sl_combiner_alpha_input;

/* What a unit does: d + lerp(a, b, c) or d - lerp(a, b, c), where lerp(a, b, c) = (a * (256 - c') + b * c') / 256
   with c' = c + c / 128; or d plus c where a comparison of a and b holds, plus 0 where it does not. The comparisons
   are of red, of green and red as one 16-bit number, of blue, green and red as one 24-bit number, or of each
   channel apart. In an alpha unit the first three compare the color inputs a and b, as on the hardware, and the
   last compares alpha (GX_TEV_COMP_A8_*). */
typedef enum sl_combiner_op {
    SL_TEV_ADD = 0,
    SL_TEV_SUB = 1,
    SL_TEV_COMP_R8_GT = 8,
    SL_TEV_COMP_R8_EQ = 9,
    SL_TEV_COMP_GR16_GT = 10,
    SL_TEV_COMP_GR16_EQ = 11,
    SL_TEV_COMP_BGR24_GT = 12,
    SL_TEV_COMP_BGR24_EQ = 13,
    SL_TEV_COMP_RGB8_GT = 14, /* SL_TEV_COMP_A8_GT in an alpha unit */
    SL_TEV_COMP_RGB8_EQ = 15  /* SL_TEV_COMP_A8_EQ in an alpha unit */
} sl_combiner_op;

#define SL_TEV_COMP_A8_GT SL_TEV_COMP_RGB8_GT
#define SL_TEV_COMP_A8_EQ SL_TEV_COMP_RGB8_EQ

/* Added to d: 0, 128 or -128. */
typedef enum sl_combiner_bias { SL_TB_ZERO = 0, SL_TB_ADDHALF = 1, SL_TB_SUBHALF = 2 } sl_combiner_bias;

typedef enum sl_combiner_scale {
    SL_CS_SCALE_1 = 0,
    SL_CS_SCALE_2 = 1,
    SL_CS_SCALE_4 = 2,
    SL_CS_DIVIDE_2 = 3
} sl_combiner_scale;

/* The registers: PREV, then REG0 to REG2, which the inputs C0 to C2 and A0 to A2 read. */
typedef enum sl_combiner_register {
    SL_TEVPREV = 0,
    SL_TEVREG0 = 1,
    SL_TEVREG1 = 2,
    SL_TEVREG2 = 3
} sl_combiner_register;

/* A stage's rasterized color: color 0 or color 1, or zero, or the bump alpha in all four channels
   (sl_combiner_stage_indirect), 0 until a stage sets it. The colors are the mesh's, each channel clamped to 0 to 1
   and rounded to 0 to 255, or with lighting channels (sl_combiner_lighting) the channels'. */
typedef enum sl_combiner_channel {
    SL_COLOR0A0 = 4,
    SL_COLOR1A1 = 5,
    SL_COLOR_ZERO = 6,
    SL_ALPHA_BUMP = 7,
    SL_ALPHA_BUMPN = 8
} sl_combiner_channel;

/* sl_combiner_stage.texture of a stage that reads no texture: its texture inputs read 255. */
#define SL_COMBINER_NO_TEXTURE 0xFFu

/* What a stage's KONST input reads: a fraction of 255 (255, 223, 191, 159, 128, 96, 64 and 32), a whole konst
   color, or one channel of one in every channel. An alpha unit's selections are the same values (GX_KASEL_*),
   except that a whole konst color reads 0 there. 8 to 11 read 0 too, as on the hardware. */
typedef enum sl_combiner_konst {
    SL_KCSEL_1 = 0x00,
    SL_KCSEL_7_8 = 0x01,
    SL_KCSEL_3_4 = 0x02,
    SL_KCSEL_5_8 = 0x03,
    SL_KCSEL_1_2 = 0x04,
    SL_KCSEL_3_8 = 0x05,
    SL_KCSEL_1_4 = 0x06,
    SL_KCSEL_1_8 = 0x07,
    SL_KCSEL_K0 = 0x0C,
    SL_KCSEL_K1 = 0x0D,
    SL_KCSEL_K2 = 0x0E,
    SL_KCSEL_K3 = 0x0F,
    SL_KCSEL_K0_R = 0x10,
    SL_KCSEL_K1_R = 0x11,
    SL_KCSEL_K2_R = 0x12,
    SL_KCSEL_K3_R = 0x13,
    SL_KCSEL_K0_G = 0x14,
    SL_KCSEL_K1_G = 0x15,
    SL_KCSEL_K2_G = 0x16,
    SL_KCSEL_K3_G = 0x17,
    SL_KCSEL_K0_B = 0x18,
    SL_KCSEL_K1_B = 0x19,
    SL_KCSEL_K2_B = 0x1A,
    SL_KCSEL_K3_B = 0x1B,
    SL_KCSEL_K0_A = 0x1C,
    SL_KCSEL_K1_A = 0x1D,
    SL_KCSEL_K2_A = 0x1E,
    SL_KCSEL_K3_A = 0x1F
} sl_combiner_konst;

/* Most stages one combiner has. */
#define SL_COMBINER_MAX_STAGES 16

/* A stage's use of an indirect lookup, numbered as GXSetTevIndirect numbers it (render.h, sl_combiner_desc). */
typedef enum sl_indirect_format { /* the bits of each of the lookup's components that offset */
                                  SL_ITF_8 = 0,
                                  SL_ITF_5 = 1,
                                  SL_ITF_4 = 2,
                                  SL_ITF_3 = 3
} sl_indirect_format;

typedef enum sl_indirect_bias { /* bit 0 biases s, bit 1 t and bit 2 u */
                                SL_ITB_NONE = 0,
                                SL_ITB_S = 1,
                                SL_ITB_T = 2,
                                SL_ITB_ST = 3,
                                SL_ITB_U = 4,
                                SL_ITB_SU = 5,
                                SL_ITB_TU = 6,
                                SL_ITB_STU = 7
} sl_indirect_bias;

typedef enum sl_indirect_alpha { /* the component the bump alpha comes from */
                                 SL_ITBA_OFF = 0,
                                 SL_ITBA_S = 1,
                                 SL_ITBA_T = 2,
                                 SL_ITBA_U = 3
} sl_indirect_alpha;

typedef enum sl_indirect_matrix { /* the offset's matrix: in bits 0 and 1 its number, 1 to 3, in bits 2 and 3 its kind
                                   */
                                  SL_ITM_OFF = 0,
                                  SL_ITM_0 = 1,
                                  SL_ITM_1 = 2,
                                  SL_ITM_2 = 3,
                                  SL_ITM_S0 = 5,
                                  SL_ITM_S1 = 6,
                                  SL_ITM_S2 = 7,
                                  SL_ITM_T0 = 9,
                                  SL_ITM_T1 = 10,
                                  SL_ITM_T2 = 11
} sl_indirect_matrix;

typedef enum sl_indirect_wrap { /* the coordinate before its offset, wrapped to 256 to 16 texels, or 0 */
                                SL_ITW_OFF = 0,
                                SL_ITW_256 = 1,
                                SL_ITW_128 = 2,
                                SL_ITW_64 = 3,
                                SL_ITW_32 = 4,
                                SL_ITW_16 = 5,
                                SL_ITW_0 = 6
} sl_indirect_wrap;

/* Most indirect lookups one combiner has. */
#define SL_COMBINER_MAX_INDIRECTS 4

/* An indirect lookup: the draw's texture `texture` sampled at the combiner's coordinates `texcoord`, divided by 2 to
   the scale_s and scale_t (GXSetIndTexOrder, GXSetIndTexCoordScale). */
typedef struct sl_combiner_indirect {
    uint8_t texture;          /* 0 to 7 */
    uint8_t texcoord;         /* 0 to 7 */
    uint8_t scale_s, scale_t; /* 0 to 15 */
} sl_combiner_indirect;

/* Most coordinate generators one combiner has. */
#define SL_COMBINER_MAX_TEXGENS 8

/* What a coordinate generator makes. The values equal formats/gx's sl_gx_texgen_type's. */
typedef enum sl_texgen_type {
    SL_TEXGEN_MATRIX = 0, /* its source through its texture matrix, then its post matrix */
    SL_TEXGEN_EMBOSS = 1, /* an earlier generator's coordinates, moved toward a light */
    SL_TEXGEN_COLOR0 = 2, /* color 0's red and green as s and t */
    SL_TEXGEN_COLOR1 = 3  /* color 1's */
} sl_texgen_type;

/* What a matrix generator reads from the mesh. The values equal formats/gx's sl_gx_texgen_row's. */
typedef enum sl_texgen_source {
    SL_TEXGEN_FROM_POSITION = 0,
    SL_TEXGEN_FROM_NORMAL = 1,
    SL_TEXGEN_FROM_COLOR = 2, /* color 0 */
    SL_TEXGEN_FROM_BINORMAL = 3,
    SL_TEXGEN_FROM_TANGENT = 4,
    SL_TEXGEN_FROM_TEXCOORD0 = 5 /* to SL_TEXGEN_FROM_TEXCOORD0 + 7: texture coordinates 0 to 7 */
} sl_texgen_source;

/* A coordinate generator, as GXSetTexCoordGen2 sets one: a combiner with generators reads generator n's coordinates
   as its coordinates n, where one without reads the mesh's set n. A matrix generator takes its source as (x, y, z,
   1), a texture coordinate as (s, t, 1, 1) and the color as (r, g, b, a), with z read as 1 without abc1, and
   multiplies it by the draw's texture matrix for it (sl_draw_desc.texture_xforms): its three rows give s, t and q
   when projected, and its first two give s and t, with q 1, when not. With normalize, (s, t, q) is then made unit
   length; the post matrix's three rows take (s, t, q, 1) to the coordinates. A projected generator's s and t are
   divided by q at each fragment, unless q is 0 there. A color generator's s and t are color 0's or color 1's red
   and green, 0 to 1, and its q is 1; with lighting channels (sl_combiner_lighting) the channel's, whatever the
   channel count. An emboss generator, GX's bump mapping, takes the coordinates of an earlier generator, its source,
   and adds to s and t the unit direction from the vertex to the draw's light `light` dotted with the tangent and
   with the binormal, all in view space as lighting has them; the tangent and binormal are not made unit length, so
   the scale of the transform, or of its normal matrix (sl_xform_set_normal), sets the bump's strength. Its q is the
   source's, and it is projected when the source is. A source the mesh lacks reads 0. Particles take no generators:
   their coordinates are always their own. */
typedef struct sl_combiner_texgen {
    uint8_t type;      /* sl_texgen_type */
    uint8_t source;    /* sl_texgen_source, for a matrix generator; an earlier generator, for emboss; 0 otherwise */
    uint8_t projected; /* 1: three rows, then the division by q; 0: two; 0 for emboss */
    uint8_t abc1;      /* 1: a position, normal, binormal, tangent or color keeps its z; 0: its z reads 1 */
    uint8_t normalize; /* 1: (s, t, q) at unit length before the post matrix; 0: as it is */
    uint8_t light;     /* emboss: the draw's light, 0 to SL_COMBINER_MAX_LIGHTS - 1 (sl_draw_desc.lights); else 0 */
} sl_combiner_texgen;

/* Most lights one draw names, and the lighting channels a combiner has: COLOR0, COLOR1, ALPHA0 and ALPHA1. */
#define SL_COMBINER_MAX_LIGHTS 8
#define SL_COMBINER_LIGHTING_CHANNELS 4

/* Where a lighting channel's material or ambient color comes from. The values equal formats/gx's
   sl_gx_color_src's. */
typedef enum sl_channel_source {
    SL_CHANNEL_FROM_REGISTER = 0, /* the draw's (sl_combiner_params.ambient and material) */
    SL_CHANNEL_FROM_VERTEX = 1    /* the vertex's color */
} sl_channel_source;

/* How a light's angle to the surface scales it. The values equal formats/gx's sl_gx_diffuse_fn's. */
typedef enum sl_diffuse {
    SL_DIFFUSE_NONE = 0, /* not at all */
    SL_DIFFUSE_SIGN = 1, /* by the cosine */
    SL_DIFFUSE_CLAMP = 2 /* by the cosine, at least 0 */
} sl_diffuse;

/* How a light fades. The values equal formats/gx's sl_gx_attn_fn's. */
typedef enum sl_attenuation {
    SL_ATTENUATION_SPECULAR = 0,
    SL_ATTENUATION_SPOT = 1,
    SL_ATTENUATION_NONE = 2
} sl_attenuation;

/* A lighting channel, as GXSetChanCtrl sets one, done per vertex as Dolphin's software renderer does it
   (Source/Core/VideoBackends/Software/TransformUnit.cpp). COLOR0 and COLOR1 give red, green and blue, ALPHA0 and
   ALPHA1 alpha. With m the material color and l, unlit, 255, or lit, the ambient color plus each light in the mask
   added as a float, the sum truncated to 0 to 255, the channel is (m * (l + (l >> 7))) >> 8. A light adds its color
   times its attenuation, and unless diffuse is NONE times the cosine between the normal and the unit direction L
   to the light (sl_diffuse); where the vertex is at the light, L is the normal under NONE attenuation and zero
   otherwise. With a, k and D the light's angle
   and distance coefficients and direction (sl_light_desc) and d its distance, the attenuation is
   max(0, a0 + a1 c + a2 c^2) / (k0 + k1 x + k2 x^2): SPOT takes c = max(0, L . D) and x = d; SPECULAR takes
   c = x = max(0, N . D) where N . L is at least 0, else 0, with k at unit length unless diffuse is NONE; NONE is 1.
   A division by 0 gives 1 where the numerator is above 0, else 0.

   All of it is in view space: the vertex's position through the draw's first transform, or its joint's for a mesh
   with joints, and the camera's view, the normal N through their upper 3 x 3, then at unit length, or 0 where the
   mesh has none. The vertex color is color 0's for the color channels and the alpha channels of channel 0, and color
   1's for channel 1, as the mesh has them 0 to 1 and rounded to 0 to 255; a mesh with color 1 alone gives it to
   channel 0, and the channels without one read white. */
typedef struct sl_combiner_lighting {
    uint8_t lit;             /* 1: the ambient color and lights below; 0: the material color alone */
    uint8_t material_source; /* sl_channel_source */
    uint8_t ambient_source;  /* sl_channel_source */
    uint8_t lights;          /* bit n: the draw's light n (sl_draw_desc.lights) */
    uint8_t diffuse;         /* sl_diffuse */
    uint8_t attenuation;     /* sl_attenuation */
} sl_combiner_lighting;

typedef struct sl_combiner_stage_indirect {
    uint8_t lookup;         /* the indirect lookup, 0 to 3; one past the combiner's count offsets nothing */
    uint8_t format;         /* sl_indirect_format */
    uint8_t bias;           /* sl_indirect_bias */
    uint8_t bump_alpha;     /* sl_indirect_alpha */
    uint8_t matrix;         /* sl_indirect_matrix, 0 to 15: a number of 0 or a kind of 3 offsets nothing */
    uint8_t wrap_s, wrap_t; /* sl_indirect_wrap, 0 to 7: 7 wraps as 6 does */
    uint8_t add_prev;       /* 1: the previous stage's coordinates are added */
} sl_combiner_stage_indirect;

/* A stage's color or alpha unit. */
typedef struct sl_combiner_unit {
    uint8_t a, b, c, d; /* sl_combiner_color_input, or sl_combiner_alpha_input */
    uint8_t op;         /* sl_combiner_op */
    uint8_t bias;       /* sl_combiner_bias; 0 for a comparison */
    uint8_t scale;      /* sl_combiner_scale; 0 for a comparison */
    uint8_t clamp;      /* 1: the result is clamped to 0 to 255; 0: to -1024 to 1023 */
    uint8_t dest;       /* sl_combiner_register */
} sl_combiner_unit;

/* A stage samples the draw's texture `texture` at the mesh's coordinates `texcoord`. A texture the draw does not
   bind reads 255, and coordinates or a color the mesh lacks read 0.

   Coordinates are taken to texels, times the texels they span (sl_combiner_params.texcoord_size), and kept in 128ths
   of a texel, rounded toward 0, as Dolphin keeps them. Each indirect lookup samples its texture at its coordinates
   divided by 2 to its scales, rounded down; its s, t and u are the sample's alpha, blue and green, 0 to 255. A stage
   whose lookup is below the combiner's count offsets its coordinates by it: the components, shifted right by 0, 3, 4
   or 5 for ITF_8 to ITF_3, and biased by -128 for ITF_8 or by 1 for the others, go through the matrix. Matrix 0 to 2
   takes its rows' dot products with s, t and u, shifted right by 3; S0 to S2 and T0 to T2 take the coordinates times
   s or t, shifted right by 8. The offset is then shifted right by minus the matrix's ind_scale_exp, or left by it
   where that is positive. The coordinates before the offset are wrapped to a multiple
   of 256 to 16 texels, or 0, and the stage samples at their sum with the offset, plus the previous stage's coordinates
   with add_prev, all wrapped to signed 24 bits. Its bump alpha, kept until a later stage sets it, is the component it
   names shifted left by 0, 5, 4 or 3 for ITF_8 to ITF_3, in its top 5 of 8 bits; BUMPN repeats them in the low 3. The
   level of detail always comes from the coordinates before their offset, whatever GX's utc_lod. */
typedef struct sl_combiner_stage {
    sl_combiner_unit color, alpha;
    uint8_t texture;                  /* 0 to 7, or SL_COMBINER_NO_TEXTURE */
    uint8_t texcoord;                 /* 0 to 7 */
    uint8_t channel;                  /* sl_combiner_channel */
    uint8_t konst_color, konst_alpha; /* sl_combiner_konst, or 8 to 11 */
    uint8_t ras_swap, tex_swap;       /* the swap tables the rasterized color and the texture's sample go through */
    sl_combiner_stage_indirect indirect;
} sl_combiner_stage;

/* An alpha test's comparisons of the combiner's alpha with a reference: alpha < reference for LESS, and so on. */
typedef enum sl_compare {
    SL_COMPARE_NEVER = 0,
    SL_COMPARE_LESS = 1,
    SL_COMPARE_EQUAL = 2,
    SL_COMPARE_LEQUAL = 3,
    SL_COMPARE_GREATER = 4,
    SL_COMPARE_NEQUAL = 5,
    SL_COMPARE_GEQUAL = 6,
    SL_COMPARE_ALWAYS = 7
} sl_compare;

/* How an alpha test combines its two comparisons' results. */
typedef enum sl_alpha_op { SL_AOP_AND = 0, SL_AOP_OR = 1, SL_AOP_XOR = 2, SL_AOP_XNOR = 3 } sl_alpha_op;

/* A combiner's fog, numbered as GXSetFog numbers it: the function, or'd with ORTHO for an orthographic
   projection's depth. A function of NONE has no fog. */
typedef enum sl_fog {
    SL_FOG_NONE = 0,
    SL_FOG_LINEAR = 2,
    SL_FOG_EXP = 4,
    SL_FOG_EXP2 = 5,
    SL_FOG_REVEXP = 6,
    SL_FOG_REVEXP2 = 7,
    SL_FOG_ORTHO = 8
} sl_fog;

/* What a combiner writes, as Dolphin writes GX's EFB formats: RGBA8 each channel's 8 bits; RGBA6 their top 6, as an
   RGBA6 EFB keeps them, read back with their top bits repeated below as the GameCube reads them (Dolphin, dividing by
   63, can differ by 1); and RGBA6_DITHER the same after Dolphin's 2 x 2 ordered dither of the color, in the target's
   pixels. The pattern starts where the view's logical frame does: at the target's pixel its column 0 and row 0 land
   on, a stretched view's frame being the centered one's. So on a wider display a centered view's picture and a
   stretched view's middle are dithered as at the logical ratio, a view anchored left or right keeps its pattern
   where it is placed, and in a window's 2D layer the pattern starts at the game's picture, not at the window's
   corner. A draw anchored left or right in a stretched view takes the view's pattern. Both quantize after the alpha
   test, and the dither comes before fog. */
typedef enum sl_combiner_output {
    SL_COMBINER_OUTPUT_RGBA8 = 0,
    SL_COMBINER_OUTPUT_RGBA6 = 1,
    SL_COMBINER_OUTPUT_RGBA6_DITHER = 2
} sl_combiner_output;

/* What a combiner writes in place of its value, on all four channels: GX's logic ops that need no destination, as
   Dolphin draws them without logic ops. ZERO writes 0 (CLEAR), ONES 255 (SET, and INVERT, whose destination half
   the blend approximates) and INVERTED 255 less the value (COPY_INVERTED). It comes after the output's quantization,
   with which it commutes, and after the alpha cutoff, which still reads the combiner's alpha. */
typedef enum sl_combiner_write {
    SL_COMBINER_WRITE_VALUE = 0,
    SL_COMBINER_WRITE_ZERO = 1,
    SL_COMBINER_WRITE_ONES = 2,
    SL_COMBINER_WRITE_INVERTED = 3
} sl_combiner_write;

/* A depth texture, GX's z texture: what the last stage to sample a texture read gives the fragment's depth, as
   Dolphin reads it. ADD adds it to the depth, REPLACE replaces the depth with it. */
typedef enum sl_combiner_depth_texture {
    SL_COMBINER_DEPTH_TEXTURE_OFF = 0,
    SL_COMBINER_DEPTH_TEXTURE_ADD = 1,
    SL_COMBINER_DEPTH_TEXTURE_REPLACE = 2
} sl_combiner_depth_texture;

/* How the texel is read as depth: Z8 its alpha; Z16 its alpha in the high 8 bits and its red in the low; Z24X8 its
   red, green and blue, from the top. */
typedef enum sl_combiner_depth_format {
    SL_COMBINER_DEPTH_Z8 = 0,
    SL_COMBINER_DEPTH_Z16 = 1,
    SL_COMBINER_DEPTH_Z24X8 = 2
} sl_combiner_depth_format;

/* The alpha test, on the last stage's alpha in its low 8 bits: alpha_comp[i] compares it with alpha_ref[i], and
   alpha_op combines the two results; a fragment that fails is discarded. Off, every fragment is kept.

   Fog then moves the color toward the draw's fog color, with the draw's values (sl_combiner_params). With z the
   fragment's depth in 24 bits, its depth times 16777215, rounded, the fog's distance is
   fog_a * 2^24 / (fog_b_magnitude - (z >> fog_b_shift)), or fog_a * z / 2^24 with ORTHO. With fog_range, it is
   multiplied by sqrt(x^2 + k^2) / k: x is the fragment's distance from fog_range_center in half the viewport's
   width, and k the range table read at 9 - 9|x|, clamped to 0 to 9, between its entries, and at least 2^-20. The
   density d is the distance less fog_c, clamped to 0 to 1, through the function: LINEAR keeps it, EXP is 1 - 2^(-8d),
   EXP2 1 - 2^(-8d^2), REVEXP 2^(-8(1 - d)) and REVEXP2 2^(-8(1 - d)^2); a distance that is not a number has a density
   of 0. With f the density in 256ths, rounded, each color channel becomes (color * (256 - f) + fog color * f) / 256,
   rounded down.

   With constant_alpha, GX's destination alpha, the target's alpha is written as constant_alpha_value, quantized as
   the output is, in place of what the blend's alpha equation would write; the color's blend factors and the alpha
   cutoff still read the combiner's alpha. The GPU sink draws such a draw twice when its color blends by the
   source's alpha, the second time writing the constant alone where the first passed the depth test.

   With depth_texture, the depth in 24 bits, as fog reads it, takes the texel plus the draw's depth_bias
   (sl_combiner_params), the sum wrapped to 24 bits; fog reads the result, and the draw tests and writes it as its
   depth. With early_depth, GX's early depth test, the depth test and write come before the combiner: the fragments
   the alpha test or the cutoff discards keep the depth they wrote, and a depth texture changes fog alone. */
typedef struct sl_combiner_desc {
    uint8_t stage_count;                              /* 1 to SL_COMBINER_MAX_STAGES */
    sl_combiner_stage stages[SL_COMBINER_MAX_STAGES]; /* those past the count are ignored */
    uint8_t swap[4][4];    /* each swap table's sources for red, green, blue and alpha: 0 to 3, red to alpha */
    uint8_t alpha_test;    /* 1: the alpha test below decides which fragments are kept; 0: off */
    uint8_t alpha_comp[2]; /* sl_compare */
    uint8_t alpha_ref[2];
    uint8_t alpha_op;       /* sl_alpha_op */
    uint8_t fog;            /* sl_fog */
    uint8_t fog_range;      /* 1: the fog's distance is adjusted across the viewport's width; 0: not */
    uint8_t indirect_count; /* 0 to SL_COMBINER_MAX_INDIRECTS */
    sl_combiner_indirect indirects[SL_COMBINER_MAX_INDIRECTS]; /* those past the count are ignored */
    uint8_t output;                                            /* sl_combiner_output */
    uint8_t constant_alpha;       /* 1: the target's alpha is written as constant_alpha_value; 0: the combiner's */
    uint8_t constant_alpha_value; /* 0 to 255 */
    uint8_t write;                /* sl_combiner_write; a constant alpha still replaces its alpha */
    uint8_t depth_texture;        /* sl_combiner_depth_texture */
    uint8_t depth_format;         /* sl_combiner_depth_format */
    uint8_t early_depth;          /* 1: the depth test and write come before the combiner; 0: after it */
    uint8_t texgen_count;         /* 0 to SL_COMBINER_MAX_TEXGENS; 0: the mesh's coordinates, as they are */
    sl_combiner_texgen texgens[SL_COMBINER_MAX_TEXGENS]; /* those past the count are ignored */
    /* The rasterized colors the lighting channels give, GX's color channel count: 0, the mesh's colors as they
       are, unlit; 1, color 0 from COLOR0 and ALPHA0 and color 1 zero; 2, color 1 from COLOR1 and ALPHA1 too.
       Particles are never lit. */
    uint8_t channel_count;
    sl_combiner_lighting lighting[SL_COMBINER_LIGHTING_CHANNELS]; /* COLOR0, COLOR1, ALPHA0, ALPHA1 */
} sl_combiner_desc;

/* A combiner's per-draw values. The registers' starting values and the konst colors are laid out as formats/gx's
   sl_gx_material_params keeps them, red, green, blue and alpha, each signed 11 bits (-1024 to 1023); the GPU sink
   reads the low 11 bits of each. The fog's are as sl_gx_material_params keeps them too, but for its range table,
   whose entries run from the viewport's edge (0) to its center (9), and its center, in the target's pixels. A draw
   whose fog_a or fog_c is not finite is skipped. */
typedef struct sl_combiner_params {
    int16_t registers[4][4]; /* PREV, REG0, REG1 and REG2 */
    int16_t konst[4][4];     /* K0 to K3 */
    float fog_a, fog_c;
    uint32_t fog_b_magnitude; /* 24 bits */
    uint16_t fog_range_k[10]; /* in 64ths, 12 bits each */
    int16_t fog_range_center;
    uint8_t fog_color[3];        /* RGB8 */
    uint8_t fog_b_shift;         /* 0 to 31 */
    uint8_t reserved[2];         /* 0 */
    int16_t ind_matrix[3][2][3]; /* the indirect matrices' rows of three entries, signed 11 bits, in 1024ths */
    int8_t ind_scale_exp[3];     /* each matrix scaled by 2 to this, -17 to 14 */
    uint8_t reserved1;           /* 0 */
    /* The texels each set of coordinates spans in s and t, as GX's coordinate scale holds them; 0: the size of the
       texture they sample, or 0 for a stage that samples none. */
    uint16_t texcoord_size[8][2];
    uint32_t depth_bias; /* 24 bits, added to a depth texture's texel */
    /* The lighting channels' registers (sl_combiner_lighting), channel 0's then channel 1's, RGBA8: their alpha is
       the alpha channels'. */
    uint8_t ambient[2][4];
    uint8_t material[2][4];
} sl_combiner_params;

/* sl_material_desc.depth_compare: the depth test, which keeps a fragment whose depth is less than or equal to the
   target's for LEQUAL, and so on. SL_MATERIAL_NO_DEPTH_TEST keeps every fragment. */
typedef enum sl_depth_compare {
    SL_DEPTH_LEQUAL = 0,
    SL_DEPTH_LESS = 1,
    SL_DEPTH_EQUAL = 2,
    SL_DEPTH_GEQUAL = 3,
    SL_DEPTH_GREATER = 4,
    SL_DEPTH_NEQUAL = 5,
    SL_DEPTH_NEVER = 6
} sl_depth_compare;

/* sl_material_desc.flags. NO_DEPTH_TEST draws over what is drawn but still writes depth, unless NO_DEPTH_WRITE.
   NO_COLOR_WRITE leaves the target's red, green and blue, NO_ALPHA_WRITE its alpha; with both, a draw writes depth
   alone. */
#define SL_MATERIAL_NO_DEPTH_TEST 0x1u
#define SL_MATERIAL_NO_DEPTH_WRITE 0x2u
#define SL_MATERIAL_UNLIT 0x4u
#define SL_MATERIAL_NO_COLOR_WRITE 0x8u
#define SL_MATERIAL_NO_ALPHA_WRITE 0x10u

/* A material: blend, cull and depth state, and where the fragment's color comes from: the fixed function described
   at sl_draw_desc or, when combiner is not NULL, a classic material's combiner (rendering.md, Materials). */
typedef struct sl_material_desc {
    sl_blend blend;
    sl_cull cull;
    uint32_t flags; /* SL_MATERIAL_* */
    /* Fragments below this alpha are discarded, and on a multisampled target the edge it cuts is smoothed
       (rendering.md, Main target); 0: none. A combiner's alpha test is not smoothed. */
    float alpha_cutoff;
    const char* debug_name;
    const sl_combiner_desc* combiner; /* copied; NULL: the fixed function */
    sl_blend_equation blend_equation; /* SL_BLEND_CUSTOM's; ignored for the other blends */
    sl_depth_compare depth_compare;   /* ignored with SL_MATERIAL_NO_DEPTH_TEST */
    float depth_offset;               /* added to clip z times w: depth moves by it; 0: none */
} sl_material_desc;

/* How a texture's texels are stored. The values equal formats/gx's sl_gx_target 0 to 4, so its decoders' output
   goes here as it is. A device that cannot sample BC2, BC3 or BC7 draws a texture in them untextured, and logs
   it. */
typedef enum sl_texture_format {
    SL_TEXTURE_RGBA8 = 0,  /* R, G, B, A bytes */
    SL_TEXTURE_R8 = 1,     /* one byte, sampled in every channel, alpha included */
    SL_TEXTURE_RG8 = 2,    /* two bytes, sampled as r, r, r, g */
    SL_TEXTURE_RGB565 = 3, /* 16 bits, little-endian, red in the top 5 and blue in the bottom 5; alpha 1 */
    SL_TEXTURE_BC1 = 4,    /* rows of 4 x 4 blocks of 8 bytes each (BC1, also called DXT1) */
    SL_TEXTURE_BC2 = 5,    /* rows of 4 x 4 blocks of 16 bytes each (BC2, also called DXT3) */
    SL_TEXTURE_BC3 = 6,    /* rows of 4 x 4 blocks of 16 bytes each (BC3, also called DXT5) */
    SL_TEXTURE_BC7 = 7     /* rows of 4 x 4 blocks of 16 bytes each (BC7) */
} sl_texture_format;

/* sl_texture_desc.flags */
#define SL_TEXTURE_COPY_TARGET                                                                                         \
    0x1u /* copies write it (sl_frame_copy): RGBA8, one level; its data may be NULL, which                             \
            starts it at zero */

/* A 2D texture's size, format and texels. The data is read only during sl_texture_create: the GPU sink copies it
   to the device. It holds every level, the largest first, tightly packed: each level is half the one before in
   each side, rounded down to at least 1, and a BC level is whole blocks, so its rows and columns round up to a
   multiple of 4. */
typedef struct sl_texture_desc {
    uint32_t width, height; /* in texels, 1 to 16384 */
    sl_texture_format format;
    uint32_t mip_count; /* levels, at most down to 1 x 1; 0 or 1: one level */
    const void* data;   /* every level's texels */
    uint32_t flags;     /* SL_TEXTURE_* */
    const char* debug_name;
    /* The texture pack's entry that replaces it, as sl_texture_pack_find gave it; 0: none. Ignored for a copy target
       and for an entry of packs no longer in use. The texture is made from data at once and its replacement drawn
       in its place from a later frame (sl_render_set_texture_packs), sampled with the replacement's own channels
       whatever the texture's format. */
    uint64_t pack;
} sl_texture_desc;

/* How a texture coordinate outside 0 to 1 maps into the texture. */
typedef enum sl_wrap { SL_WRAP_REPEAT = 0, SL_WRAP_CLAMP = 1, SL_WRAP_MIRROR = 2 } sl_wrap;

typedef enum sl_filter { SL_FILTER_LINEAR = 0, SL_FILTER_NEAREST = 1 } sl_filter;

/* How a draw samples a texture. A description, not an object: the GPU sink keeps one device sampler per distinct
   description. */
typedef struct sl_sampler_desc {
    sl_wrap wrap_u, wrap_v;
    sl_filter min_filter, mag_filter;
    sl_filter mip_filter;   /* between levels */
    float min_lod, max_lod; /* the levels sampled; 0 and 0: every level */
    float lod_bias;         /* added to the level the GPU picks */
} sl_sampler_desc;

/* Creates a mesh. The zero handle when the module is stopped, the desc is invalid (no attributes, an attribute
   past the stride, an index format without indices, or an index past the vertices) or max_meshes are alive.
   Game thread. */
SL_API sl_mesh sl_mesh_create(const sl_mesh_desc* desc);
/* Releases a mesh. Frames recorded after this call must not draw it. It is destroyed once no queued or presented
   frame can refer to it: later, never during the call. A stale or zero handle is ignored. Game thread. */
SL_API void sl_mesh_release(sl_mesh mesh);
/* Creates a material; the zero handle as for sl_mesh_create, and for a combiner whose stage count is outside 1 to
   SL_COMBINER_MAX_STAGES, whose stages, swap tables or generators hold a value outside its field's range, or whose
   comparisons have a bias or a scale, for a custom blend whose factor or op is unknown, and for a depth offset that
   is not finite. Game thread. */
SL_API sl_material sl_material_create(const sl_material_desc* desc);
/* Releases a material, as sl_mesh_release. Game thread. */
SL_API void sl_material_release(sl_material material);

/* Materials made at runtime (rendering.md, Classic materials): for a kit whose middleware builds its materials
   while it runs, from state it meets again and again. A cache makes one material per distinct description and
   releases one that nothing has found for 30 frames. Descriptions are the same when they draw the same as
   described: the debug name, the parts of the combiner past its counts, a custom equation without SL_BLEND_CUSTOM
   and a depth compare with SL_MATERIAL_NO_DEPTH_TEST are left out. Game thread, as materials are. */
typedef struct sl_material_cache sl_material_cache;

/* An empty cache, or NULL when out of memory. */
SL_API sl_material_cache* sl_material_cache_create(void);
/* Releases the materials it made: before the render module stops, whose materials they are. NULL is ignored. */
SL_API void sl_material_cache_destroy(sl_material_cache* cache);
/* The material for desc, made the first time the cache meets its description, with its debug name. The zero handle
   for a NULL desc or one sl_material_create refuses, which is not kept, so a later call tries again. */
SL_API sl_material sl_material_cache_get(sl_material_cache* cache, const sl_material_desc* desc);
/* Starts a new frame: materials nothing has found for 30 frames are released. Once per frame drawn. */
SL_API void sl_material_cache_frame(sl_material_cache* cache);

/* Creates a texture. The zero handle when the module is stopped, the desc is invalid (a side of 0 or above 16384,
   an unknown format or flag, more levels than the sides halve to, no data, or a copy target of another format or
   more than one level) or max_textures are alive. Game thread. */
SL_API sl_texture sl_texture_create(const sl_texture_desc* desc);
/* Releases a texture, as sl_mesh_release. Game thread. */
SL_API void sl_texture_release(sl_texture texture);

/* ---- Texture packs ----------------------------------------------------------------------------------------- */

/* The entry of the texture packs in use that replaces a texture: the first of count names, in order, a pack holds
   (Dolphin's names, which formats/gx's texture cache computes; rendering.md, Texture replacement). 0 when no pack
   is in use, none holds any of the names, or names is NULL. Give it as sl_texture_desc.pack. Game thread. */
SL_API uint64_t sl_texture_pack_find(const char* const* names, uint32_t count);
/* Gives a texture made before the packs in use were the packs' entry that replaces it, as sl_texture_desc.pack
   gives one at a make: a texture cache looks up the textures it finds again after sl_texture_pack_generation
   changed. The texture keeps its handle, so frames and their hashes do not change, and its replacement is drawn in
   its place from a later frame. Ignored for a copy target, for a texture that has an entry of the packs in use
   already, and while no pack is in use; 0 or an entry of packs no longer in use gives none, and counts the texture
   as looked up (sl_render_stats). Game thread. */
SL_API void sl_texture_set_pack(sl_texture texture, uint64_t pack);
/* 0 while no texture pack is in use, otherwise a number that changes whenever the packs in use change. A texture
   cache reads it at a miss, computing names only when it is not 0, and when it changes looks up again the textures
   it made before (sl_texture_set_pack). One atomic read. Any thread. */
SL_API uint32_t sl_texture_pack_generation(void);

/* ---- Scene classes ------------------------------------------------------------------------------------------ */

/* Gives a texture its names for the scene's classes (rendering.md, Scene understanding): count names as
   sl_texture_pack_find takes them, Dolphin's, which formats/gx's texture cache computes. The first is the one the
   overlay's Classes page and a goldens run's classes show, and the first that a rule file rules gives the texture its
   rule, which its draws then have from the next frame submitted. Ignored while classes are not wanted
   (sl_texture_names_generation is 0), for a released texture, and for a NULL names. Game thread. */
SL_API void sl_texture_set_names(sl_texture texture, const char* const* names, uint32_t count);
/* 0 while the scene's classes are not wanted, otherwise a number that changes when they start being wanted and when
   their rule files finish loading. A texture cache reads it at a miss, computing names only when it is not 0, and
   when it changes names again the textures it made before (sl_texture_set_names). One atomic read. Any thread. */
SL_API uint32_t sl_texture_names_generation(void);
/* Hides the draws of the classes in mask, bit 1 << sl_draw_class, from the next frame submitted: every sink passes
   them by as it does a draw it refused, while the frame's hash keeps them. Bit 0, unknown, and the bits past
   SL_DRAW_CLASS_HUD are ignored; 0 shows every class. While a class is hidden, classes are wanted. A window's
   sonar.video.hidden_classes, a hidden and transient setting, sets it by names: "hud,blob_shadow". Any thread. */
SL_API void sl_render_set_hidden_classes(uint32_t mask);

/* ---- Recording --------------------------------------------------------------------------------------------- */

/* The target a view renders to. SL_TARGET_MAIN: the main target, at the render scale. SL_TARGET_LAYER: the 2D
   layer (rendering.md, Logical coordinates, resolution and widescreen), drawn over the main target in each
   window, at the window's resolution, before the overlay. Its viewports and scissors are the main target's logical
   pixels, placed as there and scaled to where the window shows them, so its text and icons stay sharp at any
   render scale. It has no depth: its draws neither test nor write it. Its views clear color alone, over what the
   window shows there, and nothing copies from it. */
#define SL_TARGET_MAIN 0u
#define SL_TARGET_LAYER 1u

/* In pixels of the target, from its top-left corner. */
typedef struct sl_viewport {
    float x, y, width, height; /* zero width or height: the whole target */
    float min_depth, max_depth;
} sl_viewport;

typedef struct sl_rect {
    int32_t x, y;
    uint32_t width, height; /* zero width: no scissor */
} sl_rect;

/* World to eye, then eye to clip. Clip space has x and y from -w to w, y up, and depth from 0 (near) to w (far):
   the GPU sink's depth test passes fragments nearer than or as near as what is drawn. */
typedef struct sl_camera {
    sl_mat34 view;
    sl_mat44 projection;
} sl_camera;

/* Where a view, or a draw in a stretched view, goes when the display is wider than the logical size
   (sl_render_set_aspect). The logical size stays the game's: viewports, scissors and copies keep their logical
   pixels, and the display adds columns on both sides.
   An anchor is a column, one of the first four, which may be joined with | to one row, SL_ANCHOR_TOP or
   SL_ANCHOR_BOTTOM; with neither the row is the middle. A value with another bit, or with both rows, is unknown:
   the null sink reports it, and the GPU sink does not draw such a view. The display adds no rows, so a row only
   names the row that the UI scale holds (sl_render_set_ui_scale), for what the scale acts on: a view of the game's
   2D (SL_VIEW_2D), and a draw anchored left or right in a stretched view. Elsewhere a row does nothing. */
typedef enum sl_anchor {
    /* A view: at its size, in the middle of the display. A draw in a stretched view: as the widened projection
       shows it, so 3D content sees further to the sides and 2D content keeps its shape in the middle. */
    SL_ANCHOR_CENTER = 0,
    /* Against the display's left edge, at any size and shape of the display: a view at its size, or a view of the
       game's 2D at the UI scale. A draw in a stretched view: against its widened viewport's left edge. */
    SL_ANCHOR_LEFT = 1,
    SL_ANCHOR_RIGHT = 2, /* the same against the right edge */
    /* A view: widened across the display, its viewport and scissor stretched and its projection widened, so its
       vertical field of view and shapes stay as they were. A draw in a stretched view: stretched across it, as the
       game drew it. */
    SL_ANCHOR_STRETCH = 3,
    SL_ANCHOR_TOP = 0x10,   /* a row: the UI scale holds the frame's top row */
    SL_ANCHOR_BOTTOM = 0x20 /* a row: the UI scale holds the frame's bottom row */
} sl_anchor;

/* sl_view_desc.flags. A view clears before its draws, only inside its viewport and scissor. Each present starts
   from a black target at far depth, so the first view need not clear. */
#define SL_VIEW_CLEAR_COLOR 0x1u
#define SL_VIEW_CLEAR_DEPTH 0x2u
/* The view is of the game's 2D: its menus, text and HUD, laid out against the screen and not seen through a camera.
   A kit sets it on the views of its middleware's 2D. The GPU sink draws such a view's logical frame at the UI scale
   (sl_render_set_ui_scale) about its anchor, one anchored left or right against the display's edge: its viewport
   and scissor are placed so, and its projection is as given, so all it draws scales together, and views of one
   anchor stay in register. Without the flag a view is the game's frame as it drew it, at its size, a left or right
   one against the display's edge. On a view anchored SL_ANCHOR_STRETCH
   the flag does nothing. For a view of either target. */
#define SL_VIEW_2D 0x4u

typedef struct sl_view_desc {
    uint32_t target; /* SL_TARGET_* */
    sl_camera camera;
    sl_viewport viewport;
    sl_rect scissor;
    /* Matches the view with the previous frame's to blend the camera; 0: its place among the frame's views, where
       the previous frame's view had no id and is alike: the same target, both orthographic or both not, and both
       SL_VIEW_2D or neither. Otherwise the view has no previous: its camera does not blend and has no history. */
    uint64_t id;
    uint32_t flags; /* SL_VIEW_* */
    sl_vec4 clear_color;
    /* With SL_VIEW_CLEAR_DEPTH, the depth to clear to, 0 (near) to 1 (far), clamped; NaN clears to far. Unlike
       other fields, 0 is no default: it clears to the near plane, which no draw passes a less-than test against,
       so an ordinary clear sets 1. */
    float clear_depth;
    sl_anchor anchor; /* on a display wider than the logical size, and at a UI scale; 0: centered, the middle row */
} sl_view_desc;

/* Whether a view spans a logical size `width` pixels wide, as the sinks read a view's columns: 1 when its viewport
   is the whole target, as one of no width or no height is, or begins at or left of column 0 and ends at or right of
   column `width`, and its scissor is none, as one of no width is, or does the same. 0 otherwise, and for a NULL view
   and a width of 0. Its projection is not read. It is for a kit's rules: what its middleware draws from edge to edge
   of such a view, a fade's rectangle, covers the frame's width, and the kit stretches it across a wider display
   (rendering.md, Logical coordinates, resolution and widescreen). It reads only its arguments. Any thread, with or
   without the render module. */
SL_API int sl_view_spans_width(const sl_view_desc* view, uint32_t width);

/* The anchor of a view by its shape, for a logical size `width` pixels wide: the rule a kit marks its views by when
   its middleware says no more of a view than its projection, viewport and scissor (rendering.md, Logical
   coordinates, resolution and widescreen).
   SL_ANCHOR_STRETCH for a perspective view of the whole width: its projection's last row has a nonzero column before
   the last, so clip w follows the position, and it spans the width (sl_view_spans_width). It is a camera's view of a
   scene, which has more to show at the sides.
   SL_ANCHOR_CENTER for every other view: an orthographic one, laid out against the frame in its pixels, and a view
   of part of the width, which sits among what is drawn around it. Also for a NULL view and a width of 0.
   It is a default: a kit that knows what a view is for sets the anchor from that. It reads only its arguments. Any
   thread, with or without the render module. */
SL_API sl_anchor sl_view_wide_anchor(const sl_view_desc* view, uint32_t width);

/* sl_xform_set flags */
#define SL_XF_LERP 0x1u /* blend the matrix element by element instead of decomposed: for shear */
#define SL_XF_SNAP 0x2u /* show this frame's matrix unblended, as sl_xform_snap */

/* A range of a mesh: indices, or vertices for an unindexed mesh. */
typedef struct sl_range {
    uint32_t first;
    uint32_t count; /* 0: to the end */
} sl_range;

/* What a draw is, for the passes that read scenes (rendering.md, Scene understanding). A kit states one where it
   knows; core finds every draw's class while something reads them, a rule file's or a 2D view's winning over the
   kit's, from the frame's state and its moves across ticks. */
typedef enum sl_draw_class {
    SL_DRAW_CLASS_UNKNOWN = 0,
    SL_DRAW_CLASS_WORLD = 1,
    SL_DRAW_CLASS_CHARACTER = 2,
    SL_DRAW_CLASS_SKY = 3,
    SL_DRAW_CLASS_WATER = 4,
    SL_DRAW_CLASS_EFFECT = 5,
    SL_DRAW_CLASS_BLOB_SHADOW = 6,
    SL_DRAW_CLASS_HUD = 7
} sl_draw_class;

/* sl_draw_desc.flags */
#define SL_DRAW_STATIC 0x1u
#define SL_DRAW_LIT 0x2u
#define SL_DRAW_CASTS_SHADOWS 0x4u
#define SL_DRAW_RECEIVES_SHADOWS 0x8u
#define SL_DRAW_REFLECTIVE 0x10u
/* The draw may be drawn in any order among the order-independent draws recorded next to it in its view, with no
   other draw of the view between them; draws without it keep their place. Sinks draw such a run's draws that
   differ only in their transforms and anchor together, the GPU sink as instances of one draw (rendering.md,
   Ordering). For draws whose result does not depend on order, such as opaque ones that test and write depth. */
#define SL_DRAW_ORDER_INDEPENDENT 0x20u
/* The draw gives light (rendering.md, Scene understanding): with SL_LIGHTING_ADDED it adds one light at the center
   of its mesh's box. A kit may state it; core also sets it on the draws it classes that are additive effects whose
   material lights no channel, and a rule file's +gives_light sets it. */
#define SL_DRAW_GIVES_LIGHT 0x40u

/* Most textures one draw binds. */
#define SL_DRAW_MAX_TEXTURES 8

/* A texture a draw binds, and how it samples it. The zero handle leaves its slot empty: a combiner's stages read
   it as white, and a draw without a combiner whose slot 0 is empty is drawn untextured. */
typedef struct sl_texture_binding {
    sl_texture texture;
    sl_sampler_desc sampler;
} sl_texture_binding;

/* Without a combiner, the GPU sink draws a fragment in the vertex color times the draw's color times, when the
   draw binds a texture and the mesh has texture coordinates, the sample of texture 0 at the mesh's first
   coordinates. A combiner material's draws ignore color: their stages read the textures they name and the
   combiner's parameters. The material's alpha cutoff then applies to the fragment's alpha. */
typedef struct sl_draw_desc {
    sl_mesh mesh;
    sl_range range;
    sl_material material;
    /* The draw's transforms in this frame: one for a rigid mesh, one per joint for a mesh with joints, whose vertex
       is drawn by entry x of its joints. A mesh with joints needs more than its highest joint: else the sink counts
       a problem and skips the draw. Copied. */
    const sl_xform* xforms;
    uint32_t xform_count;
    sl_vec4 color; /* a constant color for the material, used as given */
    sl_draw_class cls;
    uint32_t flags; /* SL_DRAW_* */
    /* The textures the draw binds, from slot 0: at most SL_DRAW_MAX_TEXTURES. Copied. */
    const sl_texture_binding* textures;
    uint32_t texture_count;
    /* The combiner's starting registers and konst colors, for a combiner material. Copied; NULL: all 0. */
    const sl_combiner_params* combiner_params;
    /* In a view anchored SL_ANCHOR_STRETCH; other views ignore it. 0: centered. A left or right one is HUD drawn in
       a view of the world: it keeps its shape against the widened viewport's edge, the display's where the viewport
       is the frame's whole width, at the UI scale about its row. */
    sl_anchor anchor;
    /* A combiner's generators' matrices (sl_combiner_texgen), as transforms of this frame, which blend by id as the
       others do: entry n is generator n's texture matrix and entry SL_COMBINER_MAX_TEXGENS + n its post matrix. A
       zero handle, or an entry past the count, is the identity. Record them with SL_XF_LERP, as a projection's rows
       do not decompose. A scroll that wraps around blends the short way: where a matrix gives its generator's last
       coordinates, the post matrix, or the texture matrix of a generator without one, and every texture sampled at
       them repeats in an axis, its translation in that axis (row 0's or row 1's last element, s or t) blends from
       the previous one moved by the whole repeats nearest the change, 1 a repeat for SL_WRAP_REPEAT and 2 for
       SL_WRAP_MIRROR, as a whole repeat leaves the picture as it was. That holds for a matrix generator not
       projected, whose texture matrix is not normalized nor of the color, its coordinates offset by no dynamic
       indirect matrix nor added to another stage's, and a matrix used as nothing else. Snap any other jump
       (SL_XF_SNAP). They snap with a cut of the draw's view, but do not count toward detecting one. Copied. */
    const sl_xform* texture_xforms;
    uint32_t texture_xform_count; /* at most 2 * SL_COMBINER_MAX_TEXGENS */
    /* A combiner's lights (sl_combiner_lighting and its emboss generators), lights of this frame: entry n is light
       n. A zero handle, or an entry past the count, adds nothing to a channel or to an emboss generator. Copied. */
    const sl_light* lights;
    uint32_t light_count; /* at most SL_COMBINER_MAX_LIGHTS */
} sl_draw_desc;

/* Begins the frame to record. NULL when the module is stopped or a frame is already being recorded. Game
   thread. */
SL_API sl_frame* sl_frame_begin(void);

/* Adds a view. The zero handle when the frame is NULL, desc is NULL or the frame has max_views views. Game
   thread. */
SL_API sl_view sl_frame_view(sl_frame* frame, const sl_view_desc* desc);

/* Sets a world transform for this frame and returns its handle for draws. `id` is its identity: 0 inside an owner
   gives SL_ID(owner, n) with n counting that owner's transforms from 0, and 0 outside any owner gives none, so the
   transform never blends. An id may appear once per frame; a repeated id snaps every transform that has it. The
   zero handle when the frame is NULL, world is NULL or the frame has max_xforms transforms. Game thread. */
SL_API sl_xform sl_xform_set(sl_frame* frame, uint64_t id, const sl_mat34* world, uint32_t flags);

/* Sets a joint: a transform that blends relative to `root`, an earlier transform of this frame, instead of in world
   space (time-and-interpolation.md, Hierarchies). world is still the joint's world matrix. The presented joint is
   the presented root times the joint's blended model-relative transform, so a limb follows a fast whole-body turn
   instead of cutting across it, and turns and jumps are judged relative to the root. That needs the root to have
   an id, the same in both frames; otherwise, with SL_XF_LERP, or when the root's matrix cannot be inverted, the
   joint blends in world space. A root that is itself a joint gives its own root. The zero handle when root is
   not an earlier transform of this frame, and as sl_xform_set. Game thread. */
SL_API sl_xform sl_xform_set_joint(sl_frame* frame, uint64_t id, const sl_mat34* world, sl_xform root, uint32_t flags);

/* Sets GX's normal matrix for a transform of this frame: lighting and emboss take a rigid draw's normal, binormal
   and tangent, a frame mesh's included, to view space by the view's rotation times its first transform's, as GX
   takes all three through the normal matrix, and a skinned vertex's to world space by its joint's in place of the
   joint's 3x3; generators still read a rigid draw's attributes in model space. Its translation is ignored. It
   blends element by element when the transform blends and both frames set one, and is otherwise the current
   frame's, or the transform's own matrix where the current frame sets none (time-and-interpolation.md). Once per
   transform per frame. SL_ERROR_INVALID_ARGUMENT for a NULL frame or normal, a frame not being recorded, a
   transform not of this frame, an element that is not finite, or a second call for the same transform;
   SL_ERROR_NOT_INITIALIZED when the module is stopped. Each refusal but a NULL normal counts as a problem. Game
   thread. */
SL_API sl_result sl_xform_set_normal(sl_frame* frame, sl_xform xform, const sl_mat34* normal);

/* A light for classic materials' lighting channels (sl_combiner_lighting): GX's GXLightObj. It sits at its
   transform's translation and points along its transform's z axis, the axis's length kept, so it blends, snaps and
   cuts as that transform does; draws in a cut view snap their lights' transforms. Its color and coefficients are
   the current frame's. */
typedef struct sl_light_desc {
    sl_xform xform;                /* a transform of this frame */
    uint8_t color[4];              /* RGBA8 */
    float angle_attenuation[3];    /* a0, a1 and a2 */
    float distance_attenuation[3]; /* k0, k1 and k2 */
} sl_light_desc;

/* Adds a light to the frame, for its draws (sl_draw_desc.lights). The zero handle when the frame is not the one
   being recorded or desc is NULL, for a transform not of this frame or a coefficient that is not finite, and,
   counted as an overflow, when the frame has max_lights lights. Game thread. */
SL_API sl_light sl_frame_light(sl_frame* frame, const sl_light_desc* desc);

/* Adds a draw in a view of this frame. SL_ERROR_INVALID_ARGUMENT for a NULL frame or desc, a view or transform
   not of this frame, xform_count without xforms, texture_count without textures, texture_count above
   SL_DRAW_MAX_TEXTURES, texture_xform_count without texture_xforms or above 2 * SL_COMBINER_MAX_TEXGENS,
   light_count without lights or above SL_COMBINER_MAX_LIGHTS, or a light not of this frame; SL_ERROR_BUSY when the
   frame's draws, transform, texture or light references are full. Meshes, materials, textures and ranges are
   checked by the sink at submit. Game thread. */
SL_API sl_result sl_frame_draw(sl_frame* frame, sl_view view, const sl_draw_desc* desc);

/* A model (rendering.md, Retained models): meshes and sections made once, which each frame records instances of. A
   zero handle is invalid; a released one is stale. */
typedef struct sl_model {
    uint32_t id;
} sl_model;

/* One draw of a model: a range of one of its meshes in a material, with its textures and values, by some of the
   instance's joints. */
typedef struct sl_model_section {
    uint32_t mesh; /* index into the model's meshes */
    sl_range range;
    sl_material material;               /* 0: every instance gives one */
    const sl_texture_binding* textures; /* at most SL_DRAW_MAX_TEXTURES. Copied. */
    uint32_t texture_count;
    const uint32_t* joints; /* draw transform n is the instance's joints[joints[n]]; NULL: the instance's joints */
    uint32_t joint_count;
    sl_vec4 color;
    const sl_combiner_params* combiner_params; /* Copied; NULL: none */
    sl_draw_class cls;
    uint32_t flags; /* SL_DRAW_* */
} sl_model_section;

typedef struct sl_model_desc {
    const sl_mesh* meshes; /* copied */
    uint32_t mesh_count;
    const sl_model_section* sections; /* copied */
    uint32_t section_count;
    uint32_t joint_count; /* the transforms each instance gives */
    const char* debug_name;
} sl_model_desc;

/* Creates a model. It holds its meshes' and materials' handles, not the resources: the sink checks them at submit,
   as a draw's. The zero handle when the module is stopped, desc is NULL, mesh_count is 0 or meshes NULL,
   section_count is 0 or sections NULL, joint_count is 0, max_models are alive, or a section has a mesh index
   past mesh_count, a joint index not below joint_count, a joint_count without joints, more than
   SL_DRAW_MAX_TEXTURES texture bindings or a texture_count without them. Game thread. */
SL_API sl_model sl_model_create(const sl_model_desc* desc);
/* Releases a model, as sl_mesh_release: it is destroyed once no queued or presented frame can refer to it.
   Instances of it can no longer be recorded. A stale or zero handle is ignored. Game thread. */
SL_API void sl_model_release(sl_model model);

#define SL_SECTION_SKIP 0x1u /* sl_instance_section.flags: the section draws nothing */
/* sl_instance_section.flags: the section's draw is order-independent (SL_DRAW_ORDER_INDEPENDENT), for a section
   whose state the instance gives, as its material, decides it */
#define SL_SECTION_ORDER_INDEPENDENT 0x2u

/* What one instance changes of one section: each field left 0 or NULL keeps the section's. */
typedef struct sl_instance_section {
    uint32_t flags;
    sl_material material;                      /* 0: the section's */
    const sl_vec4* color;                      /* NULL: the section's */
    const sl_combiner_params* combiner_params; /* NULL: the section's */
    const sl_texture_binding* textures;        /* with texture_count 0: the section's */
    uint32_t texture_count;
    const sl_xform* texture_xforms; /* as sl_draw_desc's; the section has none */
    uint32_t texture_xform_count;
    const sl_light* lights; /* as sl_draw_desc's; the section has none */
    uint32_t light_count;
    sl_mesh mesh; /* a frame mesh in place of the section's mesh and range; 0: the section's */
    sl_range range;
} sl_instance_section;

typedef struct sl_instance_desc {
    sl_model model;
    const sl_xform* joints;              /* transforms of this frame */
    uint32_t joint_count;                /* the model's */
    const sl_instance_section* sections; /* NULL, or one per section */
    sl_anchor anchor;
    uint64_t id;
} sl_instance_desc;

/* Adds an instance of a model in a view of this frame: one draw per section not skipped, in section order, each as
   sl_frame_draw records it. A draw takes the section's mesh, range, material, textures, color, combiner parameters,
   class and flags, where the instance's section does not give its own, the instance's anchor, and its transforms
   from the instance's joints through the section's joint map.

   `id` is its identity: 0 inside an owner gives SL_ID(owner, n), n counting that owner's instances from 0 apart
   from its transforms and frame meshes, and 0 outside any owner gives none, so its draws match as other draws do.
   With an id, each of its draws matches the previous frame's draw of the same instance id, model and section,
   whatever order the instances were recorded in, and blends when both draw the same range of the same mesh in the
   same material and its first transform blends. An id given to more than one instance in a frame matches nothing
   in it or in the next frame. sl_xform_forget and sl_owner_snap stop an owner's instances matching.

   SL_ERROR_INVALID_ARGUMENT for a NULL frame or desc, a view not of this frame, a zero, stale or released model, a
   joint_count other than the model's, a zero joint or one not of this frame, and an instance section's texture, texture
   matrix or light counts or handles sl_frame_draw refuses; SL_ERROR_BUSY, recording nothing of it, when its draws do
   not fit in the frame's draws, transform, texture or light references. Game thread. */
SL_API sl_result sl_frame_instance(sl_frame* frame, sl_view view, const sl_instance_desc* desc);

/* Adds a mesh the frame owns, for geometry the game writes every tick: particles, trails, weather, debug drawing
   (rendering.md, Immediate geometry). The desc is as sl_mesh_create's, except that the vertices, and the indices
   of an indexed mesh, are required; both are copied into the frame. Joints (SL_VERTEX_JOINTS) make the desc
   invalid. The handle draws it in this frame only, as sl_draw_desc.mesh. `id` is its identity, as a transform's: 0
   inside an owner gives SL_ID(owner, n), n counting that owner's frame meshes from 0 apart from its transforms, and
   0 outside any owner gives none. The presenter matches it with the previous frame's mesh of the same id, vertex
   count, stride and attributes (sl_resolved_frame.previous_frame_meshes). sl_xform_snap, sl_owner_snap,
   sl_xform_forget, sl_frame_snap_all and a cut of a view that draws it snap it as they snap a transform. The zero
   handle when the frame is not the one being recorded or the desc is NULL or invalid, and, counted as an overflow,
   when the frame has max_frame_meshes meshes or its data would pass max_frame_mesh_bytes. Game thread. */
SL_API sl_mesh sl_frame_mesh(sl_frame* frame, uint64_t id, const sl_mesh_desc* desc);

/* One particle of a particle set (sl_frame_particles): a quad facing the camera, centered on its position. */
typedef struct sl_particle {
    uint64_t id;      /* its identity within the set, as the particle kit gives it; 0: none */
    sl_vec3 position; /* in the model space of the draw's first transform */
    float rotation;   /* radians, turning the quad's x axis toward its y axis */
    sl_vec2 size;     /* width and height, in the view's units: the transform does not scale them */
    sl_vec4 color;    /* the quad's vertex color; its texture coordinates run from 0 to 1, v down */
} sl_particle;

/* Adds a particle set the frame owns (rendering.md, Particles): a frame mesh whose vertices are the particles,
   copied into the frame, which draws one quad each. Its desc in sl_resolved_frame.frame_meshes has primitive
   SL_PRIMITIVE_PARTICLES, a stride of sizeof(sl_particle), no indices and attributes for the position (FLOAT3) and
   the color (FLOAT4); a draw's range counts particles. `id` is the set's identity, as sl_frame_mesh's, and it
   snaps as a frame mesh does. The presenter matches it with the previous frame's particle set of the same id,
   whatever its count, then each particle with the one of the same id in it: a particle with id 0, an id given
   more than once in either set, or none there, appears without blending. The zero handle and the counts as
   sl_frame_mesh's, with a NULL `particles` or a count of 0 invalid. Game thread. */
SL_API sl_mesh sl_frame_particles(sl_frame* frame, uint64_t id, const sl_particle* particles, uint32_t count);

/* What a copy converts the target's pixels to: GX's copy formats, with the values its copy register gives them
   (rendering.md, Copies). Each writes RGBA8 texels holding what a texture of that format samples: R4 and R8 red
   in all four channels, R4 in its top 4 bits; RA4 and RA8 red, red, red and alpha, RA4 in 4 bits; RGB565 red,
   green and blue in 5, 6 and 5 bits and alpha 255; RGB5A3 red, green and blue in 5 bits and alpha 255 where
   alpha is 224 or more, otherwise alpha in 3 bits and red, green and blue in 4; RGBA8 as it is; A8, G8 and B8
   that channel in all four; RG8 red, red, red, green; GB8 green, green, green, blue; XFB red, green, blue and
   255. A value kept to fewer bits repeats them below, as a texture of that format decodes, so all ones is 255. */
typedef enum sl_copy_format {
    SL_COPY_R4 = 0,
    SL_COPY_R8_1 = 1, /* the same as SL_COPY_R8 */
    SL_COPY_RA4 = 2,
    SL_COPY_RA8 = 3,
    SL_COPY_RGB565 = 4,
    SL_COPY_RGB5A3 = 5,
    SL_COPY_RGBA8 = 6,
    SL_COPY_A8 = 7,
    SL_COPY_R8 = 8,
    SL_COPY_G8 = 9,
    SL_COPY_B8 = 10,
    SL_COPY_RG8 = 11,
    SL_COPY_GB8 = 12,
    SL_COPY_XFB = 15
} sl_copy_format;

/* sl_copy_desc.flags */
#define SL_COPY_HALF                                                                                                   \
    0x1u /* each texel is a 2 x 2 block of the source averaged, rounding down; a depth                                 \
            copy takes the block's bottom-right pixel */
#define SL_COPY_DEPTH                                                                                                  \
    0x2u                           /* reads the 24-bit depth instead of the color: its top, middle and bottom bytes    \
                                      as red, green and blue, and alpha 255 */
#define SL_COPY_INTENSITY 0x4u     /* converts red, green and blue to GX's Y, U and V before the format */
#define SL_COPY_NO_ALPHA 0x8u      /* reads alpha as 255, as from a framebuffer format without alpha */
#define SL_COPY_CLAMP_TOP 0x10u    /* the filter's rows above the source read its top row instead */
#define SL_COPY_CLAMP_BOTTOM 0x20u /* and those below it, its bottom row */
#define SL_COPY_FILTER 0x40u       /* filters with sl_copy_desc.filter; otherwise 0, 64, 0 */
#define SL_COPY_CLEAR_COLOR 0x80u  /* clears the source's color after the copy, to clear_color */
#define SL_COPY_CLEAR_DEPTH 0x100u /* and its depth, to clear_depth */

/* A rectangle of a view's target copied into a texture, as GX copies its framebuffer (rendering.md, Copies). The
   copy reads each pixel's red, green, blue and alpha, or its depth; filters red, green and blue across the rows
   above and below in 64ths, rounding down, and keeps them to 9 bits and then to at most 255, as GX does; raises
   them to the power 1 / gamma; converts them to Y, U and V with SL_COPY_INTENSITY; and keeps the channels and
   bits its format does. Rows and columns past the target's edge read its edge.
   The source's rows lie inside the main target's logical frame. Its columns may lie past the frame's sides, while
   at least one is inside: there they read the columns of a wider display beside the frame, where the copy's view
   places the frame, and past the display's edge its edge column (rendering.md, Copies). */
typedef struct sl_copy_desc {
    sl_view view;       /* runs after this view's draws, before the next view's */
    sl_rect source;     /* in logical pixels of the view's target, as above; zero width: the frame */
    sl_texture texture; /* an SL_TEXTURE_COPY_TARGET texture at least the copy's size, written from its top left:
                           the source's, or with SL_COPY_HALF half of it, rounded down */
    sl_copy_format format;
    uint32_t flags;    /* SL_COPY_* */
    uint8_t filter[3]; /* the rows above, at and below each pixel, in 64ths, with SL_COPY_FILTER: GX's 7 coefficients
                          of 6 bits summed by row (0 and 1, 2 to 4, 5 and 6), so at most 126, 189 and 126 */
    float gamma;       /* GX's 1, 1.7 or 2.2; 0: 1 */
    sl_vec4 clear_color;
    float clear_depth; /* 0 (near) to 1 (far) */
} sl_copy_desc;

/* Adds a copy. A view's copies run in the order added, after all of its draws; a draw that samples the texture
   before its copy runs reads what it held before. SL_ERROR_INVALID_ARGUMENT for a NULL frame or desc, a view not
   of this frame or one of the 2D layer, an unknown format or flag, a filter row above its limit, or a gamma that is
   negative or not finite; SL_ERROR_BUSY past max_copies. The texture and the source are checked by the sink at submit.
   Game thread. */
SL_API sl_result sl_frame_copy(sl_frame* frame, const sl_copy_desc* desc);

/* Opens an owner: transforms set with id 0 until the matching sl_owner_end get SL_ID(owner, 0), (owner, 1) and
   so on. Owners nest; each counts its own. Begin each owner once per frame, or its ids repeat. An unmatched
   begin or end is reported at submit. Game thread. */
SL_API void sl_owner_begin(sl_frame* frame, uint64_t owner);
SL_API void sl_owner_end(sl_frame* frame);

/* The transform with this id shows this frame's matrix unblended: a teleport, a respawn. So does a frame mesh
   with it, this frame's vertices. Applies wherever the id is set in the frame, before or after this call.
   SL_ERROR_BUSY past max_snaps. Game thread. */
SL_API sl_result sl_xform_snap(sl_frame* frame, uint64_t id);
/* Every transform, frame mesh and instance of SL_ID(owner, n) in this frame shows this frame unblended, as
   sl_xform_snap shows one: an owner that jumped. Applies wherever they are set in the frame, before or after this
   call. Any owner, 0 included. SL_ERROR_BUSY past max_snaps calls of it and sl_xform_snap together in a frame;
   SL_ERROR_INVALID_ARGUMENT for a frame not being recorded. Game thread. */
SL_API sl_result sl_owner_snap(sl_frame* frame, uint64_t owner);
/* The view's camera jumped: its camera, and every transform and frame mesh its draws use, show this frame
   unblended. Game thread. */
SL_API sl_result sl_camera_cut(sl_frame* frame, sl_view view);
/* Nothing in this frame blends, cameras included: a scene load. Game thread. */
SL_API void sl_frame_snap_all(sl_frame* frame);
/* The owner is gone, and a new one may take its ids: in the next frame submitted, no transform, frame mesh or
   instance of SL_ID(owner, n) matches the frame before. Needs no frame. SL_ERROR_BUSY past max_snaps calls between
   submits. Game thread. */
SL_API sl_result sl_xform_forget(uint64_t owner);

/* Hands the frame to the presenter, which takes it as the newest of its two frames. Checks and hashes it first
   (the sink), then leaves a worker to prepare it for presenting. The frame it replaces, when that holds a copy and
   no present has shown it or run its copies, is drawn unpresented first, so its copies run: the submit then waits
   for any present running (rendering.md, Copies). The frame pointer is invalid afterwards.
   SL_ERROR_INVALID_ARGUMENT for a frame that is not the one being recorded. Game thread. */
SL_API sl_result sl_frame_submit(sl_frame* frame);

/* ---- Presentation ------------------------------------------------------------------------------------------ */

/* Why a transform shows the current frame unblended. */
typedef enum sl_snap_cause {
    SL_SNAP_NONE = 0,      /* blended */
    SL_SNAP_UNMATCHED = 1, /* no id, or nothing with its id in the previous frame (a frame mesh: and its layout) */
    SL_SNAP_EXPLICIT = 2,  /* sl_xform_snap, sl_owner_snap or SL_XF_SNAP */
    SL_SNAP_FORGET = 3,    /* sl_xform_forget on its owner */
    SL_SNAP_CUT = 4,       /* a draw in a cut view uses it */
    SL_SNAP_ALL = 5,       /* sl_frame_snap_all */
    SL_SNAP_DUPLICATE = 6, /* its id appears twice in one of the two frames */
    SL_SNAP_ROTATION = 7,  /* it turned more than 90 degrees */
    SL_SNAP_DISTANCE = 8,  /* it moved further than snap_distance allows */
    SL_SNAP_GAP = 9,       /* more than 250 ms of simulation time passed since the previous frame */
    SL_SNAP_AUTO_CUT = 10, /* most of a view's transforms turned or moved too far: a camera cut nobody marked */
    SL_SNAP_CAUSE_COUNT = 11
} sl_snap_cause;

/* A draw of the current frame. desc.xforms and desc.textures point into the frame. */
typedef struct sl_resolved_draw {
    sl_view view;
    sl_draw_desc desc;
} sl_resolved_draw;

/* The current frame blended with the previous one at alpha. Every pointer stays valid until the next
   sl_render_present or sl_render_shutdown. */
typedef struct sl_resolved_frame {
    uint64_t serial;          /* the current frame's: submitted frames count from 1 */
    uint64_t previous_serial; /* 0: no previous frame, so nothing blends */
    float alpha;              /* clamped to 0 to 1; 1 once a tick has begun since the latest frame's submit */
    uint32_t view_count;
    const sl_view_desc* views; /* cameras blended; the rest as the current frame has it */
    uint32_t draw_count;
    const sl_resolved_draw* draws; /* color and combiner parameters blended; the rest as the current frame has it */
    /* Per draw: 1 when its color or combiner parameters are blended, so differ from the current frame's; NULL when
       no draw's are, as at alpha 1. */
    const uint8_t* draw_blends;
    uint32_t copy_count;
    const sl_copy_desc* copies; /* as the current frame has them */
    uint32_t frame_mesh_count;
    /* The current frame's meshes (sl_frame_mesh), indexed by sl_mesh.id - 1, their data in the frame. */
    const sl_mesh_desc* frame_meshes;
    /* Per frame mesh: the previous frame's mesh its vertices blend from, of the same vertex count, stride and
       attributes; one of no vertices when it shows this frame's. A particle set's has, for each particle, the
       previous frame's record of it, or the particle itself when it does not blend. */
    const sl_mesh_desc* previous_frame_meshes;
    const uint8_t* frame_mesh_snaps; /* sl_snap_cause per frame mesh */
    uint32_t xform_count;
    const sl_mat34* xforms; /* blended, indexed by sl_xform.id - 1 */
    const uint8_t* snaps;   /* sl_snap_cause per transform */
    uint32_t snap_counts[SL_SNAP_CAUSE_COUNT];
    /* For motion vectors: what the previous present showed, per transform and per view (by id, or by place when
       the view has none). History 1: the same object, continuing. 0: no history, such as a snap, a cut, a
       transform or view new since then, or a transform without identity; its previous is its current, so it has
       no motion and is reactive. */
    const sl_mat34* previous_xforms;
    const uint8_t* xform_history;
    const sl_camera* previous_cameras; /* indexed as views */
    const uint8_t* view_history;
    uint32_t light_count;
    const sl_light_desc* lights;   /* as the current frame has them, indexed by sl_light.id - 1; xforms places them */
    const sl_mat34* normal_xforms; /* indexed as xforms: the normal matrix set, or the transform's own matrix; NULL
                                      when the frame sets none */
} sl_resolved_frame;

/* Takes the two latest submitted frames, blends the newer with the older at alpha (time-and-interpolation.md) and
   hands the result to the sink, which presents it. Out, when not NULL, receives the result. Where the GPU blends
   between ticks (on a device that takes SPIR-V), filling it blends every transform on the CPU as well, which a
   present without it does not: pass NULL unless the result is read. With one frame submitted so far it shows that
   frame unblended, and once a tick has begun since the latest frame's submit (a load, a stall) it holds that frame
   at alpha 1 until another arrives. When the older frame holds a copy and was never shown, the present first draws
   it unpresented, so its copies run (rendering.md, Copies). The GPU sink lets at most three presents be unfinished
   on the GPU, frames drawn unpresented among them: while the third before this one is, the present first waits for
   it (sl_render_stats' gpu_waits). A window's present waits for its own frames in flight, so with a window none
   waits here.
   SL_ERROR_NOT_FOUND before the first submit, SL_ERROR_NOT_INITIALIZED while stopped. Never allocates. Main
   thread. */
SL_API sl_result sl_render_present(float alpha, sl_resolved_frame* out);

/* ---- Checks ------------------------------------------------------------------------------------------------ */

/* The hash of the frame submitted last: its values in a defined order, little-endian, floats by their bits, no
   pointers. The same on every host. 0 before the first submit or without SL_RENDER_HASH_FRAMES. Any thread. */
SL_API uint64_t sl_render_frame_hash(void);

typedef struct sl_render_stats {
    uint64_t frames_submitted;
    uint64_t frames_presented;
    uint64_t frames_invalid; /* submitted frames with at least one problem */
    uint64_t problems;       /* every problem the sink found, and every recording call refused as invalid */
    uint64_t overflows;      /* recording calls dropped because a frame was full */
    uint32_t meshes;         /* alive, counting those pending release */
    uint32_t materials;
    uint32_t pending_releases; /* released resources not destroyed yet */
    uint32_t pipelines;        /* mesh pipelines the GPU sink made */
    uint32_t pipelines_warmed; /* of those, made at sl_render_init from the pipeline list */
    uint32_t textures;         /* alive, counting those pending release */
    /* Host time, for measuring where the render module's work runs. A worker prepares each submitted frame;
       sl_render_present waits for the two frames it blends, and sl_frame_begin for the last frame in its slot. */
    uint64_t prepare_ns;      /* spent preparing submitted frames */
    uint64_t present_waits;   /* presents that waited for a preparation */
    uint64_t present_wait_ns; /* and how long they waited */
    uint64_t begin_waits;     /* sl_frame_begin calls that waited for one */
    uint64_t begin_wait_ns;
    uint32_t models; /* alive, counting those pending release */
    /* What the GPU sink encoded for the frames' draws, at every present: the main target's views at each
       sl_render_present and each frame drawn unpresented (frames_drawn_unpresented), the 2D layer's at each window
       present that draws it. Not clears, copies, the post chain or the overlay. 0 on the null sink. */
    uint64_t draws;      /* draws drawn, each once however many passes or calls draw it */
    uint64_t draw_calls; /* draw commands, each pass of each; an indirect one once, however many it draws */
    uint64_t pipeline_binds;
    uint64_t buffer_binds;  /* vertex and index buffer bindings, each call once */
    uint64_t texture_binds; /* texture and sampler bindings, each call once */
    uint64_t storage_binds; /* storage buffer bindings, each call once */
    uint64_t uniform_pushes;
    /* GPU sink presents, and frames drawn unpresented, that waited for the GPU, the third before them unfinished
       (sl_render_present), and how long they waited. 0 on the null sink. */
    uint64_t gpu_waits;
    uint64_t gpu_wait_ns;
    /* Pipeline lists the GPU sink wrote, during the run and at a shutdown, counted as each write succeeds
       (rendering.md, Pipelines). 0 on the null sink. */
    uint32_t pipeline_lists_written;
    /* The GPU sink's specialized pipelines, each with a classic material's native shaders
       (sl_render_set_specialized_shaders). pipelines and pipelines_warmed above count the general ones. 0 on the
       null sink and where the device takes none. */
    uint32_t pipelines_specialized;        /* made, each once however often a change of samples made it again */
    uint32_t pipelines_specializing;       /* asked for or read from the pipeline list, and not made yet */
    uint32_t pipelines_specialized_warmed; /* of pipelines_specialized, those the pipeline list named */
    uint64_t draws_specialized;            /* of draws, those drawn with specialized pipelines */
    /* Of draws, those of a combiner material drawn by the general shader while specialized shaders are on: its
       specialized pipeline not made yet, failed or refused, or its material past the 1024 specializations. With the
       draws of a run's own frames counted from its list, what remains is what its list did not name. */
    uint64_t draws_unspecialized;
    /* Frames drawn unpresented so their copies run: each frame with a copy the sink took, never the current frame of
       a present, is drawn once into the main target, by the present that blends from it or by the sl_frame_submit
       that replaces it (rendering.md, Copies). Counted on every sink. */
    uint64_t frames_drawn_unpresented;
    /* Dynamic resolution (sl_render_set_dynamic_resolution, sonar.video.dynamic_resolution in window.h): what the
       GPU clock timed and the controller did (rendering.md, Dynamic resolution). 0 on the null sink. */
    uint64_t presents_timed;       /* presents whose GPU time the clock reported */
    uint64_t presents_over;        /* of presents_timed, those over their target */
    uint64_t gpu_present_ns;       /* the latest report: a present's draw, with a window's present of it */
    uint64_t resolution_target_ns; /* the target followed or set, 0 while off */
    uint64_t draw_scale_changes;   /* the controller's changes of the draw scale */
    /* The draw scale the latest sl_render_present drew at, in sixteenths of a logical pixel
       (sl_render_set_draw_scale): the ceiling, which draws the whole target (sl_target_layout), but while dynamic
       resolution lowers it or a host fixes it. 0 on the null sink. */
    uint32_t draw_scale;
    /* Texture packs (sl_render_set_texture_packs): what the packs in use hold, and what packs replaced since
       sl_render_init, counted on every sink; a load the null sink takes replaces nothing it draws. */
    uint32_t pack_files;             /* names the packs in use index; 0 while none is */
    uint64_t pack_textures_made;     /* textures made while a pack was in use, or looked up since (sl_texture_set_pack),
                                        copy targets not counted */
    uint64_t pack_textures_found;    /* of those, the textures given an entry of the packs in use */
    uint64_t pack_loads;             /* replacements loaded and checked */
    uint64_t pack_loads_refused;     /* files refused, each logged with why */
    uint64_t pack_textures_replaced; /* textures handed their replacement, the first time */
    /* Frames submitted between a texture's make and its replacement's first hand-over, summed over
       pack_textures_replaced, and the most for one. */
    uint64_t pack_wait_frames;
    uint32_t pack_wait_most;
    uint64_t pack_cached_bytes; /* the loaded replacements kept, at most 256 MiB past the frame's */
    /* Generated mipmaps (sl_render_set_mipmaps): the game's textures of one level the GPU sink gave the rest, 0 on the
       null sink, and the pack loads given them on their workers, on every sink. */
    uint64_t mipmapped;
    uint64_t pack_mipmapped;
    /* The textures handed a pack replacement's made levels after its file's one level, and the frames submitted
       between those two hand-overs, summed over them. */
    uint64_t pack_levels_replaced;
    uint64_t pack_levels_wait_frames;
    /* The effects (sl_render_set_bloom, sl_render_set_ambient_occlusion): the main passes the GPU sink drew with
       bloom, and with ambient occlusion; and those with either on that had no scene view before the effect point,
       so drew neither. 0 on the null sink. */
    uint64_t bloom_presents;
    uint64_t occlusion_presents;
    uint64_t effects_unplaced;
    /* The scene's classes (sl_render_set_hidden_classes, the overlay's Classes page, goldens): the frames classed;
       the draws of views of the world classed without their mesh's shape, one made before classes were wanted,
       summed over them; the textures given names (sl_texture_set_names); and, of the rule files loaded last, the
       rules and the bad lines skipped. */
    uint64_t classes_frames;
    uint64_t classes_unshaped;
    uint64_t classes_textures_named;
    uint32_t classes_rules;
    uint32_t classes_bad_lines;
    /* The lighting (sl_render_set_lighting): the meshes the GPU sink gave made normals; and the draws, summed over the
       frames submitted, that would light by made normals but whose mesh was made without them. 0 on the null sink. */
    uint64_t normals_made;
    uint64_t normals_missing;
    /* The added lights (SL_LIGHTING_ADDED), summed over the frames submitted while it was on: the lights given,
       those past the 256 nearest dropped, and the draws giving light that added none, their mesh made without a
       shape or their texture without a mean color. 0 on the null sink. */
    uint64_t lights_added;
    uint64_t lights_dropped;
    uint64_t lights_unshaped;
    /* The shadows (sl_render_set_shadows), while they are on: the presents drawn with maps; those whose frame had no
       key light, or no view of the world, drawn without; the caster batches drawn, summed over the cascades; the
       casters not drawn, their pipeline not made yet or refused, counted once a present; and the blob shadows
       hidden, summed over the frames submitted. 0 on the null sink. */
    uint64_t shadow_presents;
    uint64_t shadow_keyless;
    uint64_t shadow_casters;
    uint64_t shadow_casters_unmade;
    uint64_t blob_shadows_hidden;
} sl_render_stats;

/* Counters since sl_render_init. Zeroed while stopped. Any thread. */
SL_API void sl_render_get_stats(sl_render_stats* out);

/* The GPU sink's main target in pixels, sl_target_layout's target_width and target_height: its logical size, widened
   to the display's aspect ratio (sl_render_set_aspect), times the render scale, or a followed window's box or a whole
   multiple of it. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped,
   SL_ERROR_INVALID_ARGUMENT for a NULL width or height. Any thread. */
SL_API sl_result sl_render_get_target_size(uint32_t* width, uint32_t* height);

/* How the GPU sink's main target is laid out.
   - The target: at a whole scale, (width + added_columns) * scale pixels wide and height * scale high. A window
     followed at sonar.video.render_scale 0 or with supersampling (window.h) has its box instead, the display
     letterboxed in the window at its own size, or a whole multiple of the box; a box smaller than the display keeps
     the whole scale's.
   - The ceiling: the draw scale that draws the whole target. It is the lesser of 16 * target_width over the
     display's columns, width + added_columns, and 16 * target_height / height, rounded down: 16 * scale at a whole
     scale, and less at a box, 35 for 1920 x 1079 at 854 x 480.
   - The frame is drawn in the target's top-left drawn_width x drawn_height pixels alone, the whole target at the
     ceiling, at drawn_width / (width + added_columns) pixels a logical column and drawn_height / height a row. It
     begins added_columns / 2 * drawn_width / (width + added_columns) pixels from the left edge. */
typedef struct sl_target_layout {
    uint32_t width, height; /* the logical size */
    /* The logical columns the display adds (sl_render_set_aspect, or the bound window followed), half on each side:
       an even number, 0 at the logical ratio. */
    uint32_t added_columns;
    uint32_t scale;    /* the whole scale copies are made at: the render scale, or the one a followed window took */
    uint32_t ui_scale; /* the UI scale in percent (sl_render_set_ui_scale) */
    /* The draw scale in sixteenths of a logical pixel (sl_render_set_draw_scale), at most the ceiling, and the
       region drawn at it: the target at the ceiling, and below it (width + added_columns) * draw_scale / 16 by
       height * draw_scale / 16 pixels, each to the nearest, halves up. */
    uint32_t draw_scale;
    uint32_t drawn_width, drawn_height;
    uint32_t target_width, target_height; /* the main target's size: the pixels sl_render_read_pixels gives */
} sl_target_layout;

/* The main target's layout as the latest sl_render_present left it, or sl_render_init before the first: what
   finds the logical frame in the pixels sl_render_read_pixels gives. SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped, SL_ERROR_INVALID_ARGUMENT for a NULL out. Any thread. */
SL_API sl_result sl_render_get_target_layout(sl_target_layout* out);

/* How much wider than the logical frame the display shows a view anchored SL_ANCHOR_STRETCH: the display's logical
   columns over the logical width, 854 / 640 at 16:9 over 640 x 480. Such a view's projection is widened by it, so
   where the game's projection gives a clip x over w from -1 to 1 across its frame, the display shows -widening to
   widening. It is for a culling hook's drawing result (rendering.md, Distance and detail): where game code culls
   what lies past 1, the hook draws what lies within the widening, and leaves the game its own result. 1 at the
   logical ratio and narrower, with sonar.video.widescreen off, on the null sink and while stopped; never below 1.
   The display is the bound window's (sl_window_settings_bind, window.h), by its size in pixels and
   sonar.video.widescreen, from the bind and then from each sl_window_frame_begin of that window, a window with no
   size keeping the last: with a window it changes only at those calls, never at a present, so a goldens run with a
   display (sl_goldens_display) has one value from its first frame. With no window bound it is the aspect
   sl_render_desc or sl_render_set_aspect asked, from the call, and once a bound window is destroyed the display
   the target followed last, until an aspect is asked. A target the GPU sink made narrower than the display asks,
   at a large render scale or when the GPU could not make it, shows less than this says, and the hook's objects
   past its edge are clipped. The render scale is no part of it. Any thread. */
SL_API float sl_render_widening(void);
/* The GPU sink's samples a pixel of the main target: the count asked for last, by sl_render_desc.samples,
   sl_render_set_samples or a followed window's sonar.video.msaa, or fewer where the GPU cannot, 1 for none. A
   change shows here from the sl_render_present that made it. SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped, SL_ERROR_INVALID_ARGUMENT for a NULL samples. Any thread. */
SL_API sl_result sl_render_get_samples(uint32_t* samples);
/* Sets the GPU sink's samples a pixel of the main target (MSAA), 0 or 1 for one, 2, 4 or 8, as
   sl_render_desc.samples, from the start of the next sl_render_present, as one change with the target's size: the
   target, its clears and every pipeline that draws to it are made again at the count, so that present draws
   wholly at the new count and the one before it wholly at the old. The target starts cleared, as after a change
   of size; copy targets keep their texels. Where the GPU cannot draw the count it takes the most below it that
   it can, logged once. Until that present sl_render_get_samples gives the count the target has, and a later call
   replaces the pending one. Frames, their hashes, the pipeline list and sl_render_stats.pipelines do not change;
   the target's pixels do, at the edges of shapes. The 2D layer, copy targets, the post chain and the overlay keep
   one sample. The memory of the target's color and depth multiplies with the count. When the GPU cannot make the
   target at the count, everything stays as it was and the error is logged.
   SL_ERROR_INVALID_ARGUMENT for any other number; otherwise SL_ERROR_BUSY while the target follows a window,
   whose sonar.video.msaa sets the count (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null
   sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_samples(uint32_t samples);
/* Whether the GPU sink draws each combiner material with native shaders of its own, on or off, from the next frame
   submitted and the next present; off at sl_render_init. Off, a material's combiner, the stages and tests it sets
   up, is drawn by one general shader that reads them for every pixel. On, the sink writes the material's choices
   as code, a vertex and a fragment shader of its own, in the background, one pipeline for each pipeline the
   material's draws need, and a draw takes them once each of its passes' is made, the general ones until then and
   when one cannot be made. Both draw the same pixels; the native ones cost the GPU less, the more the larger the
   target. Nothing is compiled from source: the library writes each shader's binary itself, in under a millisecond,
   and the driver compiles it (rendering.md, Native shaders). Off, every draw takes the general shader again and
   the specialized pipelines made stay made. Frames, their hashes and
   sl_render_stats.pipelines and draws do not change, on or off. While on, draw_calls and pipeline_binds may grow:
   calls of two materials that shared a general pipeline take one each, and so are no longer one indirect call.
   pipelines_specialized, pipelines_specializing, pipelines_specialized_warmed, draws_specialized and
   draws_unspecialized count what this adds. The pipeline list keeps the specialized pipelines beside the general
   ones: those it names are read at sl_render_init, held while the switch is off and kept in the lists written
   then, and made in the background from the first time it is on, so a later start draws with them from its first
   frames; with the shader wait on, that call, or the present taking a window's setting, returns once they are
   made. The sink holds 1024 specializations, a material beyond them keeping the general shader, logged once. Where the
   device takes no native shader (today any but Vulkan's SPIR-V) the call succeeds and changes nothing.
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.specialized_shaders sets it
   (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while
   stopped. Main thread. */
SL_API sl_result sl_render_set_specialized_shaders(int on);
/* Whether the specialized shaders compute GX's 8-bit steps exactly, on or off; on at sl_render_init. On, a native
   shader computes each stage's 8-bit result, its wraps, the fog's 8-bit blend and the dither as GX does, and draws
   the general shader's pixels byte for byte: the Exact tier. Off, it draws its material's stages, fog and alpha
   test in floats from 0 to 1, as the GPU's own math does, which costs the GPU less: the Presentation tier, whose
   colors differ from GX's by a level or two and whose alpha-tested edges move by a pixel where the alpha meets its
   reference. A material with an indirect lookup, a compare operation, a depth texture, or a coordinate that wraps
   or adds the previous stage's computes GX's steps either way (rendering.md, Native shaders). It decides only what
   the specialized shaders draw (sl_render_set_specialized_shaders): a change draws by the general shader until the
   other choice's pipelines are made, and the pipeline list keeps both. Frames, their hashes and
   sl_render_stats.pipelines and draws do not change. Where the device takes no native shader the call succeeds and
   changes nothing. SL_ERROR_BUSY while the target follows a window, whose sonar.video.exact_materials sets it
   (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while
   stopped. Main thread. */
SL_API sl_result sl_render_set_exact_materials(int on);
/* Whether Dolphin's texture packs replace the game's textures, on or off; off at sl_render_init. On, a job finds
   the packs of the game's ID (sl_init_desc.game_id) in user:textures and indexes their files, and once it is
   done sl_texture_pack_generation turns nonzero: a texture made with an entry (sl_texture_desc.pack) is drawn
   with its pack's file in its place, loaded off the game's thread, from the frame submitted after the load, at
   most 8 MiB of texels a frame. The replacement is drawn at the texture's size, so frames and their hashes do not
   change, and render-to-texture copies are never replaced. Off, or on with other packs, every texture is drawn as
   it is again from a frame submitted after; off, the index is emptied and the generation reads 0, and with other
   packs a texture cache gives its textures their entries again (sl_texture_set_pack). Nothing is found without a
   game ID or a pack of it (rendering.md, Texture replacement). Goldens hold packs off while they run but for a
   display's settings (goldens.h). SL_ERROR_BUSY while the target follows a window, whose sonar.video.texture_packs
   sets it (sl_window_settings_bind, window.h); SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_texture_packs(int on);
/* The textures' detail (rendering.md, Texture detail): each off at sl_render_init, and with each off nothing a frame
   draws changes. They change what is shown, never what is simulated: frames and their hashes do not change.
   Goldens hold all three off while they run but for a display's settings (goldens.h). Each applies from the next
   sl_render_present, where draws prepared before are prepared again; SL_ERROR_BUSY while the target follows a
   window, whose sonar.video.mipmaps, anisotropy and lod_bias set them (sl_window_settings_bind, window.h);
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread.

   Generated mipmaps, on or off. On, a texture of one level that is not a copy target, has a side longer than 1 and
   is held uncompressed in a format the device draws into (RGBA8, R8, RG8 or B5G6R5) is drawn with every level down
   to 1 x 1, made on the GPU from its first by a linear blit each: from the frame submitted after it is made or the
   setting turns on, at most 8 MiB of levels a frame past the first texture. A texture pack's replacement of one
   level is given its levels on a worker, each texel the rounded mean of the four above it, RGBA8 staying RGBA8 and
   BC1, BC2, BC3 and BC7 becoming BC7, its first level's bytes kept from a BC7 file. It is drawn at its file's level
   from the frame its load is taken at, as with the setting off, and with its levels from a later frame, once they
   are made; where the device cannot sample its file's format, with its levels from the first. A draw that minifies
   one by a linear filter samples every level by a linear level filter; one that minifies by nearest samples the
   first level alone. A change while a pack is in use changes sl_texture_pack_generation, so its replacements load
   again. Off, every texture is drawn as it is again. */
SL_API sl_result sl_render_set_mipmaps(int on);
/* Anisotropic filtering: 0 or 1 off, or 2, 4, 8 or 16 samples. On, each sampler a draw uses whose minifying or
   magnifying filter is linear is made with both linear, its level filter linear unless the draw samples a first
   level alone, and the device's anisotropy at that count; one with both filters nearest stays as it is.
   SL_ERROR_INVALID_ARGUMENT for another count. */
SL_API sl_result sl_render_set_anisotropy(uint32_t samples);
/* A LOD bias in levels, -2 to 2, 0 at sl_render_init, a negative one sharper: added to each texture's own bias
   (sl_sampler_desc.lod_bias) in the shader. A combiner draw whose bias then passes +-2 samples every read by its
   gradients, as one whose own bias passes it. Kept in hundredths of a level, rounded to nearest.
   SL_ERROR_INVALID_ARGUMENT for a bias that is not finite or is past +-2. */
SL_API sl_result sl_render_set_lod_bias(float levels);
/* The effects (rendering.md, Post-processing and upscaling, The effects), of the Liberty tier: each off at
   sl_render_init, and with both off nothing a frame draws changes. They are drawn into the main target once a main
   pass, at its effect point: before the first view marked SL_VIEW_2D that comes after one not marked, among the
   frame's views of the main target the sink draws, or after the last view with no such one. They read the scene
   view, the last view before the point that is not marked SL_VIEW_2D and whose projection's w depends on the
   depth, and apply within its pixels; a main pass with none draws neither (sl_render_stats::effects_unplaced).
   While one is on, the main target, sl_render_read_pixels and copies after the point hold it; frames and their
   hashes do not change, nor does what is simulated. Goldens hold both off while they run but for a display's
   settings (goldens.h). Each applies from the next sl_render_present; SL_ERROR_BUSY while the target follows a
   window, whose sonar.video.bloom and sonar.video.ambient_occlusion set them (sl_window_settings_bind, window.h);
   SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED while stopped. Main thread. A device that cannot
   make what one needs draws without it, logged once. */
typedef enum sl_bloom {
    SL_BLOOM_OFF = 0,
    SL_BLOOM_SUBTLE = 1, /* sl_effects_tuning::bloom_subtle's strength */
    SL_BLOOM_STRONG = 2, /* bloom_strong's */
    SL_BLOOM_FAINT = 3   /* bloom_faint's, the least */
} sl_bloom;
/* Bloom: the bright parts of the scene, each pixel weighted by smoothstep(threshold - knee, threshold + knee) of
   its largest channel, blurred over 6 levels from half the drawn region's size, at most 1280 pixels on its longer
   side, and added to the target times the strength. SL_ERROR_INVALID_ARGUMENT for another value. */
SL_API sl_result sl_render_set_bloom(sl_bloom bloom);
/* Ambient occlusion, on or off: ground-truth ambient occlusion (Jimenez, Wu, Pesce and Jarabo, 2016) from the main
   depth, at half the drawn region's size, at most 1280 pixels on its longer side, its radius a share of the scene
   view's height at every depth, blurred across and down by depth, and multiplied into the target's color. Faces
   that meet at a shallow angle do not darken each other. Where a see-through draw, blended without writing the
   depth, lies well in front of what it darkens, the darkening is lessened by the share of what is behind that the
   draw's blend hides. It fades out from a share of the projection's far distance to the far distance, and never
   darkens a pixel at the far depth. Turning it on or off makes the main target and the pipelines that draw into it
   again, as a change of samples does (sl_render_set_shader_wait). A device that samples neither the depth nor,
   multisampled, a resolved copy of it draws none, logged once. */
SL_API sl_result sl_render_set_ambient_occlusion(int on);
/* A port's tuning of the effects for its game: each field 0 for its default. */
typedef struct sl_effects_tuning {
    float bloom_threshold;    /* the largest channel at the middle of the bright pass's ramp; 0.6; 0 to 1 */
    float bloom_knee;         /* half the ramp's width; 0.2; 0 to 1 */
    float bloom_subtle;       /* SL_BLOOM_SUBTLE's strength; 0.6; 0 to 8 */
    float bloom_strong;       /* SL_BLOOM_STRONG's; 1.5; 0 to 8 */
    float occlusion_radius;   /* the radius, as a share of the scene view's height; 0.04; 0 to 0.25 */
    float occlusion_strength; /* 1; 0 to 4 */
    float occlusion_fade;     /* where the fade starts, as a share of the far distance; 0.5; 0 to 1 */
    float bloom_faint;        /* SL_BLOOM_FAINT's strength; 0.3; 0 to 8 */
} sl_effects_tuning;
/* Tunes the effects from the next sl_render_present: NULL for every default. The port's, so also while the target
   follows a window, whose settings choose the effects but not their tuning. SL_ERROR_INVALID_ARGUMENT for a field
   that is not finite or is outside its range; SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED while
   stopped. Main thread. */
SL_API sl_result sl_render_set_effects_tuning(const sl_effects_tuning* tuning);
/* sl_render_set_lighting's flags (rendering.md, Classic materials: Per-pixel lighting, Made normals). */
#define SL_LIGHTING_PER_PIXEL 0x1u    /* the game's lights summed at each pixel */
#define SL_LIGHTING_ADDED 0x2u        /* lights added where draws give light */
#define SL_LIGHTING_MADE_NORMALS 0x4u /* normals made for meshes made without them */
/* How the specialized shaders light each classic material, by SL_LIGHTING_* flags; 0, the original's, at
   sl_render_init. With SL_LIGHTING_PER_PIXEL a material that lights a channel sums the game's lights at each pixel,
   where the original sums them at each vertex and blends the colors between: the same lights, coefficients, enable
   bits and channel controls, by the interpolated normal normalized again. In GX's exact steps
   (sl_render_set_exact_materials) each pixel's sum is truncated to 0 to 255 and scales the material in 256ths, as a
   vertex's does, so a pixel at a vertex is that vertex's color; in floats the same from 0 to 1. A texture coordinate
   made from a light's direction stays a vertex's, as do particles and the general shader's draws. The Liberty tier:
   spots and highlights fall inside a shape, not only at its corners, for a little more GPU. It decides only what the
   specialized shaders draw, as sl_render_set_exact_materials does: a change draws by the general shader until the
   other choice's pipelines are made. Frames, their hashes and sl_render_stats.pipelines and draws do not change.
   With SL_LIGHTING_MADE_NORMALS each mesh of triangles sl_mesh_create makes is given normals made from its
   triangles, on the thread that makes it: each vertex's is its triangles' normals weighted by their angles there,
   with those of the vertices at its exact position within 60 degrees of it added, so a crease stays and a seam of
   texture coordinates is smoothed; a skinned mesh's in its bind pose, turned by its joints as normals are. A draw
   lit at each pixel whose mesh has no SL_VERTEX_NORMAL lights by them, where the original lights by none. A mesh
   made while it was off has none, and its draws light as before (sl_render_stats.normals_missing).
   With SL_LIGHTING_ADDED each draw of the world that gives light (SL_DRAW_GIVES_LIGHT, the scene's classes being
   wanted while it is on) adds a light at its mesh's box's center, the 256 nearest the camera a frame: its color its
   rule's or its first texture's mean, weighted by alpha, taken at sl_texture_create while it is on; its reach its
   rule's or four times the box's largest side by the transform's scale. A light falls off as (1 - (d/r)^2)^2 and
   lights by GX's diffuse clamp. It is one more of GX's lights in a lit channel's sum, in its color parts, of the
   world's, characters' and water's draws lit at each pixel; with SL_LIGHTING_MADE_NORMALS a world draw whose material
   lights no channel scales its color by one plus the added light over 255, to at most twice. A draw that receives
   them is lit at each pixel even with SL_LIGHTING_PER_PIXEL off (sl_render_stats.lights_added).
   Where the device takes no native shader the call succeeds and changes nothing. SL_ERROR_INVALID_ARGUMENT for a flag
   not defined here; SL_ERROR_BUSY while the target follows a window, whose sonar.video.pixel_lighting sets it
   (sl_window_settings_bind, window.h), whose sonar.video.made_normals sets SL_LIGHTING_MADE_NORMALS;
   SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_lighting(uint32_t flags);
/* sl_render_set_shadows's levels: the cascades and the side of their maps. */
typedef enum sl_shadows {
    SL_SHADOWS_OFF = 0,
    SL_SHADOWS_LOW = 1,    /* 2 cascades of 1,024 texels a side */
    SL_SHADOWS_MEDIUM = 2, /* 3 of 2,048 */
    SL_SHADOWS_HIGH = 3    /* 4 of 4,096 */
} sl_shadows;
/* Dynamic shadows from the key light (rendering.md, Shadows), at a level; off at sl_render_init. The Liberty tier.
   The key light is one of the frame's lights (sl_frame_light), placed by a transform at least 100 times the far
   distance of the first view of the world from its camera (a perspective view of the main target, not 2D, whose
   near is above 0), so it shines one way across the view as a directional light does: the brightest by its color's
   luminance, kept until another is 1.25 times brighter. Its view is split from near to far into cascades, each a map
   the GPU sink draws its casters into from the light, its square snapped to a whole texel so it does not crawl as the
   camera moves. The scene's classes are wanted while shadows are on: a draw of the world or a character that blends
   nothing and writes depth casts (SL_DRAW_CASTS_SHADOWS); one of the world, a character or water in a material that
   lights a channel receives (SL_DRAW_RECEIVES_SHADOWS, SL_DRAW_LIT), lit at each pixel even with
   SL_LIGHTING_PER_PIXEL off, the key light's share of its light darkened where the maps shadow it, its other lights
   and ambient as they are. The game's blob shadows (SL_DRAW_CLASS_BLOB_SHADOW) are hidden, but those whose color is
   bright, a glow, and the hidden classes are left as they are (sl_render_set_hidden_classes). Frames and their hashes
   do not change. A change of level draws by the general shader, unshadowed, until its pipelines are made, and a
   caster whose pipeline is not made does not cast (sl_render_stats.shadow_casters_unmade). Where the device takes no
   native shader the call succeeds and changes nothing. SL_ERROR_INVALID_ARGUMENT for a level not defined here;
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.shadows sets it (sl_window_settings_bind,
   window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_shadows(sl_shadows level);
/* Whether the GPU sink waits for its specialized pipelines, on or off; off at sl_render_init. On, sl_frame_submit
   returns only once every specialized pipeline its frame and every earlier one asked for is made or has failed,
   and an sl_render_present that changes the main target's samples only once those it made again are: what a run
   draws then never depends on how fast the background compiles, which a test or a capture needs and a game does
   not. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Any thread. */
SL_API sl_result sl_render_set_shader_wait(int on);

/* Sets the GPU sink's render scale, 1 to 16, from the start of the next sl_render_present, as one change: the main
   target is made again at the new size, and so is each copy target the next presents use, with the texels it held
   resampled to the nearest. Views, viewports, scissors and copies stay in logical pixels, so frames and their hashes
   do not change. Until then the target keeps its size (sl_render_get_target_size), and a later call replaces the
   pending scale. When the GPU cannot make the new target the scale stays as it was and the error is logged.
   SL_ERROR_INVALID_ARGUMENT for a scale of 0 or above 16, or one that makes the target larger than 16384 a side;
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.render_scale and sonar.video.supersampling
   set the scale (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_scale(uint32_t scale);

/* Fixes the GPU sink's draw scale, in sixteenths of a logical pixel, from the next sl_render_present: 16 to 256, 1x to
   16x, held at each present to the ceiling, the draw scale that draws the whole target (sl_target_layout), so a render
   scale set later lowers or raises it; 0 draws at the ceiling, as at sl_render_init. Below the ceiling the main target
   keeps its size and the frame is drawn in its top-left (sl_target_layout's drawn_width and drawn_height); copy targets
   keep their size and read the drawn region, a window shows it where it shows the whole target, and frames and their
   hashes do not change. It is for a host or a test that wants a scale between whole numbers that holds still; dynamic
   resolution moves it on its own (sl_render_set_dynamic_resolution). SL_ERROR_INVALID_ARGUMENT for 1 to 15 or above
   256; SL_ERROR_BUSY while dynamic resolution is on, by that call or a window's sonar.video.dynamic_resolution;
   SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_draw_scale(uint32_t sixteenths);

/* Turns the GPU sink's dynamic resolution on, with a target in nanoseconds, or off with 0, as at sl_render_init, from
   the next sl_render_present. On, a thread of the sink's times each present's GPU work by its fences, and the draw
   scale falls from the ceiling (sl_target_layout) while the presents take longer than the target and rises back, never
   above it, as they fit again (rendering.md, Dynamic resolution); sl_render_stats counts what it does. Off, the draw
   scale is the ceiling, or the one sl_render_set_draw_scale fixed. It is for a host with no window followed: a window's
   sonar.video.dynamic_resolution takes the target from its pacing. Frames and their hashes do not change. It costs a
   thread that polls the fences, one or two empty submits a present, and while lowered a copy of the drawn region for
   each window's present of it. SL_ERROR_INVALID_ARGUMENT for a target past 10 s; SL_ERROR_BUSY while the target follows
   a window; SL_ERROR_UNSUPPORTED on the null sink and on a GPU whose fences cannot be queried beside its submits (none
   of SDL 3.4's), SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_dynamic_resolution(uint64_t target_ns);

/* Sets the GPU sink's display aspect ratio, width : height, from the start of the next sl_render_present: the main
   target is made again with as many logical columns as that ratio needs at the logical height, added in equal
   numbers on both sides, so the width grows by an even number. Each view is then placed by its anchor
   (sl_anchor): by default in the middle, at the logical size, so a game that anchors nothing looks as before with
   bars at the sides. A ratio no wider than the logical size's, or 0 : 0, shows the logical size. Copy targets keep
   their size, and frames and their hashes do not change. When the GPU cannot make the new target it stays as it
   was and the error is logged. SL_ERROR_INVALID_ARGUMENT when only one of width and height is 0, or for a ratio
   that makes the target larger than 16384 a side at the render scale; SL_ERROR_BUSY while the target follows a
   window, whose shape and sonar.video.widescreen set the ratio (sl_window_settings_bind, window.h);
   SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_aspect(uint32_t width, uint32_t height);

/* Sets the GPU sink's UI scale, 50 to 100 percent, from the start of the next sl_render_present: how large the
   game's 2D is drawn, 100, the default, being the game's own size. A view of the game's 2D (SL_VIEW_2D) anchored
   center, left or right draws its logical frame that much smaller about the point its anchor holds: the frame's
   left edge, middle column or right edge, and its top, middle or bottom row (sl_anchor). A draw anchored left or
   right in a stretched view scales the same way. Nothing else is scaled, and the scale does not depend on the
   display's shape. Below 100 a texel of the 2D covers no whole number of pixels and is drawn by its material's own
   filter, and a copy of a 2D view still reads the logical frame where the view stands at 100. It stops at 100: a
   layout made for the frame's height has no room to grow on a display of that height. The target is not made
   again, and frames and their hashes do not change.
   SL_ERROR_INVALID_ARGUMENT outside 50 to 100; SL_ERROR_BUSY while the target follows a window, whose
   sonar.video.ui_scale sets it (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_ui_scale(uint32_t percent);

/* Sets the GPU sink's post chain, from each window's next present: how the main target is antialiased, then
   scaled into the window's letterbox, then sharpened, before the 2D layer and the overlay draw over it at the window's
   resolution. It changes only what windows show: the main target, sl_render_read_pixels and frame hashes stay as they
   were. Antialiasing, sharpening, or an upscale other than bilinear, draws through the chain's shaders, which also make
   textures of the main target's size to antialias and of the letterbox's size for each window size that sharpens;
   when the GPU cannot make them, that window shows the target bilinear and the error is logged once. NULL: the
   defaults, no antialiasing, bilinear and no sharpening. The chain is the sink's, one for every window, and a
   chain set here replaces it whole: it averages nothing down, as a followed window's supersampling does
   (sl_window_settings_bind, window.h).
   SL_ERROR_INVALID_ARGUMENT for an unknown antialias, upscale or sharpen, or a sharpness that is not 0 to 1;
   otherwise SL_ERROR_BUSY while the target follows a window, whose sonar.video.antialiasing, sonar.video.upscale,
   sonar.video.sharpen and sonar.video.sharpness set the chain; SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_render_set_post(const sl_post_desc* post);

/* Copies the GPU sink's main target, as the latest sl_render_present left it, to out: its pixels
   (sl_render_get_target_size) as RGBA, 8 bits per channel, from the top row down, row_bytes apart (0: width * 4),
   whatever the target's format. After a present the bound window drew straight into its image (window.h,
   Following), the present's main pass is drawn again into the target first.
   On a display wider than the logical size they hold the added columns too (sl_render_get_target_layout). Below
   the ceiling the frame is in the drawn region at the top-left, and the rest of the target is black.
   Black before the first present. It waits for the GPU, so it is for captures and tests, not every frame.
   SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL out or row_bytes below width * 4,
   SL_ERROR_IO when the GPU fails. Main thread. */
SL_API sl_result sl_render_read_pixels(void* out, uint32_t row_bytes);

/* Copies the GPU sink's motion vectors, as the latest sl_render_present left them, to out: for each pixel of the
   main target, two floats, x then y, from the top row down, row_bytes apart (0: width * 8). Each is how far the
   surface the pixel shows moved back since the previous present: where it was, less where it is, in the target's
   pixels, y down; below the ceiling, in the drawn region's pixels, at its top-left. Draws that blend nothing
   and write color and depth write them; the rest leave them, and clears and pixels nothing drew have none (0, 0). A
   transform without history (sl_resolved_frame) moves with its view's camera alone, and a view without history not at
   all. Like sl_render_read_pixels, it waits for the GPU. SL_ERROR_UNSUPPORTED without SL_RENDER_MOTION_VECTORS or a GPU
   that draws them, or on the null sink; SL_ERROR_INVALID_ARGUMENT for a NULL out or row_bytes below width * 8;
   SL_ERROR_IO when the GPU fails. Main thread. */
SL_API sl_result sl_render_read_motion(void* out, uint32_t row_bytes);

/* Waits until the GPU has finished every present submitted. gpu_ns, when not NULL, receives the time from the latest
   present's submit to the end of the wait, on the host clock (sl_time_now_ns), or 0 before the first present: that
   present's GPU time when nothing else ran on the GPU, as in measured runs (measure.h). It counts in neither
   gpu_waits nor gpu_wait_ns. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped,
   SL_ERROR_IO when the wait fails; gpu_ns is 0 after any error. Main thread. */
SL_API sl_result sl_render_wait_gpu(uint64_t* gpu_ns);

SL_EXTERN_C_END

#endif
