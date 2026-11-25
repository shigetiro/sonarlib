// SPDX-License-Identifier: GPL-3.0-or-later
/* Recording a frame: views, transforms and their identity, lights, draws, models and their instances, frame meshes,
   particles, copies and snaps, and the submit that hands the frame to the presenter. Part of render.h. */
#ifndef SONAR_RENDER_FRAME_H
#define SONAR_RENDER_FRAME_H

#include <sonar/config.h>
#include <sonar/math.h>
#include <sonar/result.h>
#include <sonar/render/resources.h>

SL_EXTERN_C_BEGIN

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

/* ---- Recording --------------------------------------------------------------------------------------------- */

/* The target a view renders to. SL_TARGET_MAIN: the main target, at the render scale. SL_TARGET_LAYER: the 2D layer,
   drawn over the main target in each window, at the window's resolution, before the overlay. Its viewports and scissors
   are the main target's logical pixels, placed as there and scaled to where the window shows them, so its text and
   icons stay sharp at any render scale. It has no depth: its draws neither test nor write it. Its views clear color
   alone, over what the window shows there, and nothing copies from it. */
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
   (sonar.video.widescreen, window.h). The logical size stays the game's: viewports, scissors and copies keep their
   logical pixels, and the display adds columns on both sides.
   An anchor is a column, one of the first four, which may be joined with | to one row, SL_ANCHOR_TOP or
   SL_ANCHOR_BOTTOM; with neither the row is the middle. A value with another bit, or with both rows, is unknown: the
   null sink reports it, and the GPU sink does not draw such a view. The display adds no rows, so a row only names the
   row that the UI scale holds (sonar.video.ui_scale, window.h), for what the scale acts on: a view of the game's 2D
   (SL_VIEW_2D), and a draw anchored left or right in a stretched view. Elsewhere a row does nothing. */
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
   (sonar.video.ui_scale, window.h) about its anchor, one anchored left or right against the display's edge: its
   viewport and scissor are placed so, and its projection is as given, so all it draws scales together, and views of one
   anchor stay in register. Without the flag a view is the game's frame as it drew it, at its size, a left or right
   one against the display's edge. On a view anchored SL_ANCHOR_STRETCH
   the flag does nothing. For a view of either target. */
#define SL_VIEW_2D 0x4u

typedef struct sl_view_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_view_desc); /* in C: SL_SIZE(sl_view_desc) */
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

/* Whether a view spans a logical size `width` pixels wide, as the sinks read a view's columns: 1 when its viewport is
   the whole target, as one of no width or no height is, or begins at or left of column 0 and ends at or right of column
   `width`, and its scissor is none, as one of no width is, or does the same. 0 otherwise, and for a NULL view and a
   width of 0. Its projection is not read. It is for a kit's rules: what its middleware draws from edge to edge of such
   a view, a fade's rectangle, covers the frame's width, and the kit stretches it across a wider display. It reads only
   its arguments. Any thread, with or without the render module. */
SL_API int sl_view_spans_width(const sl_view_desc* view, uint32_t width);

/* The anchor of a view by its shape, for a logical size `width` pixels wide: the rule a kit marks its views by when its
   middleware says no more of a view than its projection, viewport and scissor.
   SL_ANCHOR_STRETCH for a perspective view of the whole width: its projection's last row has a nonzero column before
   the last, so clip w follows the position, and it spans the width (sl_view_spans_width). It is a camera's view of a
   scene, which has more to show at the sides.
   SL_ANCHOR_CENTER for every other view: an orthographic one, laid out against the frame in its pixels, and a view
   of part of the width, which sits among what is drawn around it. Also for a NULL view and a width of 0.
   It is a default: a kit that knows what a view is for sets the anchor from that. It reads only its arguments. Any
   thread, with or without the render module. */
SL_API sl_anchor sl_view_default_anchor(const sl_view_desc* view, uint32_t width);

/* sl_xform_set flags */
#define SL_XFORM_LERP 0x1u /* blend the matrix element by element instead of decomposed: for shear */
#define SL_XFORM_SNAP 0x2u /* show this frame's matrix unblended, as sl_xform_snap */

/* A range of a mesh: indices, or vertices for an unindexed mesh. */
typedef struct sl_range {
    uint32_t first;
    uint32_t count; /* 0: to the end */
} sl_range;

/* What a draw is, for the passes that read scenes. A kit states one where it knows; core finds every draw's class while
   something reads them, a rule file's or a 2D view's winning over the kit's, from the frame's state and its moves
   across ticks. */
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
/* The draw may be drawn in any order among the order-independent draws recorded next to it in its view, with no other
   draw of the view between them; draws without it keep their place. Sinks draw such a run's draws that differ only in
   their transforms and anchor together, the GPU sink as instances of one draw. For draws whose result does not depend
   on order, such as opaque ones that test and write depth. */
#define SL_DRAW_ORDER_INDEPENDENT 0x20u
/* The draw gives light: with added lights on (sonar.video.added_lights) it adds one light at the center of its mesh's
   box. A kit may state it; core also sets it on the draws it classes that are additive effects whose material lights no
   channel, and a rule file's +gives_light sets it. */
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
    uint32_t struct_size SL_SIZE_INIT(sl_draw_desc); /* in C: SL_SIZE(sl_draw_desc) */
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
       zero handle, or an entry past the count, is the identity. Record them with SL_XFORM_LERP, as a projection's rows
       do not decompose. A scroll that wraps around blends the short way: where a matrix gives its generator's last
       coordinates, the post matrix, or the texture matrix of a generator without one, and every texture sampled at
       them repeats in an axis, its translation in that axis (row 0's or row 1's last element, s or t) blends from
       the previous one moved by the whole repeats nearest the change, 1 a repeat for SL_WRAP_REPEAT and 2 for
       SL_WRAP_MIRROR, as a whole repeat leaves the picture as it was. That holds for a matrix generator not
       projected, whose texture matrix is not normalized nor of the color, its coordinates offset by no dynamic
       indirect matrix nor added to another stage's, and a matrix used as nothing else. Snap any other jump
       (SL_XFORM_SNAP). They snap with a cut of the draw's view, but do not count toward detecting one. Copied. */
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
   space. world is still the joint's world matrix. The presented joint is the presented root times the joint's blended
   model-relative transform, so a limb follows a fast whole-body turn instead of cutting across it, and turns and jumps
   are judged relative to the root. That needs the root to have an id, the same in both frames; otherwise, with
   SL_XFORM_LERP, or when the root's matrix cannot be inverted, the joint blends in world space. A root that is itself a
   joint gives its own root. The zero handle when root is not an earlier transform of this frame, and as sl_xform_set.
   Game thread. */
SL_API sl_xform sl_xform_set_joint(sl_frame* frame, uint64_t id, const sl_mat34* world, sl_xform root, uint32_t flags);

/* Sets GX's normal matrix for a transform of this frame: lighting and emboss take a rigid draw's normal, binormal and
   tangent, a frame mesh's included, to view space by the view's rotation times its first transform's, as GX takes all
   three through the normal matrix, and a skinned vertex's to world space by its joint's in place of the joint's 3x3;
   generators still read a rigid draw's attributes in model space. Its translation is ignored. It blends element by
   element when the transform blends and both frames set one, and is otherwise the current frame's, or the transform's
   own matrix where the current frame sets none. Once per transform per frame. SL_ERROR_INVALID_ARGUMENT for a NULL
   frame or normal, a frame not being recorded, a transform not of this frame, an element that is not finite, or a
   second call for the same transform; SL_ERROR_NOT_INITIALIZED when the module is stopped. Each refusal but a NULL
   normal counts as a problem. Game thread. */
SL_API sl_result sl_xform_set_normal(sl_frame* frame, sl_xform xform, const sl_mat34* normal);

/* A light for classic materials' lighting channels (sl_combiner_lighting): GX's GXLightObj. It sits at its
   transform's translation and points along its transform's z axis, the axis's length kept, so it blends, snaps and
   cuts as that transform does; draws in a cut view snap their lights' transforms. Its color and coefficients are
   the current frame's. */
typedef struct sl_light_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_light_desc); /* in C: SL_SIZE(sl_light_desc) */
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

/* A model: meshes and sections made once, which each frame records instances of. A zero handle is invalid; a released
   one is stale. */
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
    uint32_t struct_size SL_SIZE_INIT(sl_model_desc); /* in C: SL_SIZE(sl_model_desc) */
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

#define SL_INSTANCE_SECTION_SKIP 0x1u /* sl_instance_section.flags: the section draws nothing */
/* sl_instance_section.flags: the section's draw is order-independent (SL_DRAW_ORDER_INDEPENDENT), for a section
   whose state the instance gives, as its material, decides it */
#define SL_INSTANCE_SECTION_ORDER_INDEPENDENT 0x2u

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
    uint32_t struct_size SL_SIZE_INIT(sl_instance_desc); /* in C: SL_SIZE(sl_instance_desc) */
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
   in it or in the next frame. sl_owner_forget and sl_owner_snap stop an owner's instances matching.

   SL_ERROR_INVALID_ARGUMENT for a NULL frame or desc, a view not of this frame, a zero, stale or released model, a
   joint_count other than the model's, a zero joint or one not of this frame, and an instance section's texture, texture
   matrix or light counts or handles sl_frame_draw refuses; SL_ERROR_BUSY, recording nothing of it, when its draws do
   not fit in the frame's draws, transform, texture or light references. Game thread. */
SL_API sl_result sl_frame_instance(sl_frame* frame, sl_view view, const sl_instance_desc* desc);

/* Adds a mesh the frame owns, for geometry the game writes every tick: particles, trails, weather, debug drawing. The
   desc is as sl_mesh_create's, except that the vertices, and the indices of an indexed mesh, are required; both are
   copied into the frame. Joints (SL_VERTEX_JOINTS) make the desc invalid. The handle draws it in this frame only, as
   sl_draw_desc.mesh. `id` is its identity, as a transform's: 0 inside an owner gives SL_ID(owner, n), n counting that
   owner's frame meshes from 0 apart from its transforms, and 0 outside any owner gives none. The presenter matches it
   with the previous frame's mesh of the same id, vertex count, stride and attributes, and blends its vertices.
   sl_xform_snap, sl_owner_snap, sl_owner_forget, sl_frame_snap_all and a cut of a view that draws it snap it as they
   snap a transform. The zero handle when the frame is not the one being recorded or the desc is NULL or invalid, and,
   counted as an overflow, when the frame has max_frame_meshes meshes or its data would pass max_frame_mesh_bytes.
   Game thread. */
SL_API sl_mesh sl_frame_mesh(sl_frame* frame, uint64_t id, const sl_mesh_desc* desc);

/* One particle of a particle set (sl_frame_particles): a quad facing the camera, centered on its position. */
typedef struct sl_particle {
    uint64_t id;      /* its identity within the set, as the particle kit gives it; 0: none */
    sl_vec3 position; /* in the model space of the draw's first transform */
    float rotation;   /* radians, turning the quad's x axis toward its y axis */
    sl_vec2 size;     /* width and height, in the view's units: the transform does not scale them */
    sl_vec4 color;    /* the quad's vertex color; its texture coordinates run from 0 to 1, v down */
} sl_particle;

/* Adds a particle set the frame owns: a frame mesh whose vertices are the particles, copied into the frame, which draws
   one quad each. Its desc has primitive SL_PRIMITIVE_PARTICLES, a stride of
   sizeof(sl_particle), no indices and attributes for the position (FLOAT3) and the color (FLOAT4); a draw's range
   counts particles. `id` is the set's identity, as sl_frame_mesh's, and it snaps as a frame mesh does. The presenter
   matches it with the previous frame's particle set of the same id, whatever its count, then each particle with the one
   of the same id in it: a particle with id 0, an id given more than once in either set, or none there, appears without
   blending. The zero handle and the counts as sl_frame_mesh's, with a NULL `particles` or a count of 0 invalid. Game
   thread. */
SL_API sl_mesh sl_frame_particles(sl_frame* frame, uint64_t id, const sl_particle* particles, uint32_t count);

/* What a copy converts the target's pixels to: GX's copy formats, with the values its copy register gives them. Each
   writes RGBA8 texels holding what a texture of that format samples: R4 and R8 red in all four channels, R4 in its top
   4 bits; RA4 and RA8 red, red, red and alpha, RA4 in 4 bits; RGB565 red, green and blue in 5, 6 and 5 bits and alpha
   255; RGB5A3 red, green and blue in 5 bits and alpha 255 where alpha is 224 or more, otherwise alpha in 3 bits and
   red, green and blue in 4; RGBA8 as it is; A8, G8 and B8 that channel in all four; RG8 red, red, red, green; GB8
   green, green, green, blue; XFB red, green, blue and 255. A value kept to fewer bits repeats them below, as a texture
   of that format decodes, so all ones is 255. */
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

/* sl_copy_desc.flags. With HALF, each texel is a 2 x 2 block of the source averaged, rounding down, and a depth copy
   takes the block's bottom-right pixel. DEPTH reads the 24-bit depth instead of the color: its top, middle and bottom
   bytes as red, green and blue, and alpha 255. */
#define SL_COPY_FLAG_HALF 0x1u
#define SL_COPY_FLAG_DEPTH 0x2u
#define SL_COPY_FLAG_INTENSITY 0x4u     /* converts red, green and blue to GX's Y, U and V before the format */
#define SL_COPY_FLAG_NO_ALPHA 0x8u      /* reads alpha as 255, as from a framebuffer format without alpha */
#define SL_COPY_FLAG_CLAMP_TOP 0x10u    /* the filter's rows above the source read its top row instead */
#define SL_COPY_FLAG_CLAMP_BOTTOM 0x20u /* and those below it, its bottom row */
#define SL_COPY_FLAG_FILTER 0x40u       /* filters with sl_copy_desc.filter; otherwise 0, 64, 0 */
#define SL_COPY_FLAG_CLEAR_COLOR 0x80u  /* clears the source's color after the copy, to clear_color */
#define SL_COPY_FLAG_CLEAR_DEPTH 0x100u /* and its depth, to clear_depth */

/* A rectangle of a view's target copied into a texture, as GX copies its framebuffer. The copy reads each pixel's red,
   green, blue and alpha, or its depth; filters red, green and blue across the rows above and below in 64ths, rounding
   down, and keeps them to 9 bits and then to at most 255, as GX does; raises them to the power 1 / gamma; converts them
   to Y, U and V with SL_COPY_FLAG_INTENSITY; and keeps the channels and bits its format does. Rows and columns past the
   target's edge read its edge.
   The source's rows lie inside the main target's logical frame. Its columns may lie past the frame's sides, while at
   least one is inside: there they read the columns of a wider display beside the frame, where the copy's view places
   the frame, and past the display's edge its edge column. */
typedef struct sl_copy_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_copy_desc); /* in C: SL_SIZE(sl_copy_desc) */
    sl_view view;       /* runs after this view's draws, before the next view's */
    sl_rect source;     /* in logical pixels of the view's target, as above; zero width: the frame */
    sl_texture texture; /* an SL_TEXTURE_COPY_TARGET texture at least the copy's size, written from its top left:
                           the source's, or with SL_COPY_FLAG_HALF half of it, rounded down */
    sl_copy_format format;
    uint32_t flags;    /* SL_COPY_FLAG_* */
    uint8_t filter[3]; /* the rows above, at and below each pixel, in 64ths, with SL_COPY_FLAG_FILTER: GX's 7
                          coefficients of 6 bits summed by row (0 and 1, 2 to 4, 5 and 6), so at most 126, 189 and
                          126 */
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
SL_API sl_result sl_view_snap(sl_frame* frame, sl_view view);
/* Nothing in this frame blends, cameras included: a scene load. Game thread. */
SL_API void sl_frame_snap_all(sl_frame* frame);
/* The owner is gone, and a new one may take its ids: in the next frame submitted, no transform, frame mesh or
   instance of SL_ID(owner, n) matches the frame before. Needs no frame. SL_ERROR_BUSY past max_snaps calls between
   submits. Game thread. */
SL_API sl_result sl_owner_forget(uint64_t owner);

/* Hands the frame to the presenter, which takes it as the newest of its two frames. Checks and hashes it first (the
   sink), then leaves a worker to prepare it for presenting. The frame it replaces, when that holds a copy and no
   present has shown it or run its copies, is drawn unpresented first, so its copies run: the submit then waits for any
   present running. The frame pointer is invalid afterwards.
   SL_ERROR_INVALID_ARGUMENT for a frame that is not the one being recorded. Game thread. */
SL_API sl_result sl_frame_submit(sl_frame* frame);

/* Labels the draws recorded after it in frame, until the next label: a recorder's own value, such as the address
   of the command that made them, for captures to report. Each frame starts at 0. Instances' draws take the label
   current at sl_frame_instance. Sinks and the frame hash ignore labels. A NULL frame or one not being recorded is
   ignored, counted as other frame calls count a refused call. Game thread. */
SL_API void sl_frame_label(sl_frame* frame, uint64_t label);

SL_EXTERN_C_END

#endif
