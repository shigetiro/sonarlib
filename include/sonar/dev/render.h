// SPDX-License-Identifier: GPL-3.0-or-later
/* The render module's controls for tests, measures and hosts without a window, outside the stable API: a window's
   sonar.video.* settings are a port's way to set what these set (sl_window_settings_bind, window.h). The flags
   sl_render_desc keeps for them, the scene's hidden classes, the blended frame a present resolves, the GPU sink's
   settings, its motion vectors and its wait for the GPU. Not installed. */
#ifndef SONAR_DEV_RENDER_H
#define SONAR_DEV_RENDER_H

#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/* sl_render_desc.flags, beside the stable SL_RENDER_HASH_FRAMES. With this one the GPU sink draws motion vectors beside
   the main target (sl_render_read_motion); without a GPU that can, it draws without them, logged. The null sink
   ignores it. */
#define SL_RENDER_MOTION_VECTORS 0x2u
/* Each submitted frame is flattened into a capture (sonar/dev/render_capture.h, sl_capture_take): the module keeps a
   copy of every mesh's vertices and indices and hashes every texture's texels at creation, and builds the capture at
   sl_frame_submit on the game thread, which allocates. The frame hash and the sinks are the same with it and
   without it. */
#define SL_RENDER_CAPTURE_FRAMES 0x4u
/* The GPU sink keeps the scene's ray structures (M6 steps 17l.2 and 17l.3) where the GPU has ray queries, as a build
   with SONAR_SDL3_RAYS has on Vulkan: each rigid triangle mesh's positions, decoded once at its creation into a buffer
   of their own, and a bottom level for each of its ranges drawn, built once; each skinned one's (joints past the
   first, weights or terms) joints, weights and positions decoded once at its creation, its vertices skinned on the GPU
   at each present by the transforms that present blended, and a bottom level for each of its draws refit to them,
   built afresh every so many refits; and at each present a top level of the draws of such meshes it draws in views
   of the world from the main camera, each placed as the present blends its transform, rebuilt each present, which
   sl_render_trace_rays traces. A mesh with morph targets is not seen. The scene's classes are wanted while it is on.
   Frames and their hashes do not change. Without ray queries the GPU sink runs without the structures, logged. The
   null sink ignores it. */
#define SL_RENDER_RAY_SCENE 0x8u

/* Hides the draws of the classes in mask, bit 1 << sl_draw_class, from the next frame submitted: every sink passes
   them by as it does a draw it refused, while the frame's hash keeps them. Bit 0, unknown, and the bits past
   SL_DRAW_CLASS_HUD are ignored; 0 shows every class. While a class is hidden, classes are wanted. A window's
   sonar.video.hidden_classes, a hidden and transient setting, sets it by names: "hud,blob_shadow". Any thread. */
SL_DEV_API void sl_render_set_hidden_classes(uint32_t mask);

/* Why a transform shows the current frame unblended. */
typedef enum sl_snap_cause {
    SL_SNAP_NONE = 0,      /* blended */
    SL_SNAP_UNMATCHED = 1, /* no id, or nothing with its id in the previous frame (a frame mesh: and its layout) */
    SL_SNAP_EXPLICIT = 2,  /* sl_xform_snap, sl_owner_snap or SL_XFORM_SNAP */
    SL_SNAP_FORGET = 3,    /* sl_owner_forget on its owner */
    SL_SNAP_CUT = 4,       /* a draw in a cut view uses it */
    SL_SNAP_ALL = 5,       /* sl_frame_snap_all */
    SL_SNAP_DUPLICATE = 6, /* its id appears twice in one of the two frames */
    SL_SNAP_ROTATION = 7,  /* it turned more than 90 degrees */
    SL_SNAP_DISTANCE = 8,  /* it moved further than snap_distance allows */
    SL_SNAP_GAP = 9,       /* more than 250 ms of simulation time passed since the previous frame */
    SL_SNAP_AUTO_CUT = 10, /* most of a view's transforms turned or moved too far: a camera cut nobody marked */
    SL_SNAP_CAUSE_COUNT = 11
} sl_snap_cause;

/* The number in its frame, from 1, of a view's, transform's or light's handle (sl_view, sl_xform, sl_light): its index
   among the frame's views, transforms or lights plus 1, as sl_resolved_frame holds them; 0 for the zero handle. The
   rest of the handle tells its frame apart. */
static inline uint32_t sl_frame_number(uint32_t id) { return id & 0xFFFFFu; }

/* A draw of the current frame. desc.xforms and desc.textures point into the frame. Its view and the transforms and
   lights it names, there and in desc, hold their numbers in the frame (sl_frame_number), not the handles the game was
   given. */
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
    const sl_copy_desc* copies; /* as the current frame has them, views by number as a draw's */
    uint32_t frame_mesh_count;
    /* The current frame's meshes (sl_frame_mesh), indexed by sl_mesh.id - 1, their data in the frame. */
    const sl_mesh_desc* frame_meshes;
    /* Per frame mesh: the previous frame's mesh its vertices blend from, of the same vertex count, stride and
       attributes; one of no vertices when it shows this frame's. A particle set's has, for each particle, the
       previous frame's record of it, or the particle itself when it does not blend. A 2D mesh paired by place with one
       of another vertex count (SL_DRAW_SMOOTH_2D) has, for each triangle or line, the previous mesh's it paired with,
       or its own. */
    const sl_mesh_desc* previous_frame_meshes;
    const uint8_t* frame_mesh_snaps; /* sl_snap_cause per frame mesh */
    uint32_t xform_count;
    const sl_mat34* xforms; /* blended, indexed by a draw's transform number - 1 */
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
    /* As the current frame has them, indexed by a draw's light number - 1; xforms places them, by transform number. */
    const sl_light_desc* lights;
    const sl_mat34* normal_xforms; /* indexed as xforms: the normal matrix set, or the transform's own matrix; NULL
                                      when the frame sets none */
} sl_resolved_frame;

/* sl_render_present, and the blended frame it presents into out, when out is not NULL. Where the GPU blends between
   ticks (on a device that takes SPIR-V), filling it blends every transform on the CPU as well, which
   sl_render_present does not. Main thread. */
SL_DEV_API sl_result sl_render_present_resolved(float alpha, sl_resolved_frame* out);

/* The GPU sink's samples a pixel of the main target: the count asked for last, by sl_render_desc.samples,
   sl_render_set_samples or a followed window's sonar.video.msaa, or fewer where the GPU cannot, 1 for none. A
   change shows here from the sl_render_present that made it. SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped, SL_ERROR_INVALID_ARGUMENT for a NULL samples. Any thread. */
SL_DEV_API sl_result sl_render_get_samples(uint32_t* samples);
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
SL_DEV_API sl_result sl_render_set_samples(uint32_t samples);
/* Whether the GPU sink draws each combiner material with native shaders of its own, on or off, from the next frame
   submitted and the next present; off at sl_render_init. Off, a material's combiner, the stages and tests it sets up,
   is drawn by one general shader that reads them for every pixel. On, the sink writes the material's choices as code, a
   vertex and a fragment shader of its own, in the background, one pipeline for each pipeline the material's draws need,
   and a draw takes them once each of its passes' is made, the general ones until then and when one cannot be made.
   With exact materials on, both draw the same pixels; the native ones cost the GPU less, the more the larger the
   target. Nothing is compiled from
   source: the library writes each shader's binary itself, in under a millisecond, and the driver compiles it. Off,
   every draw takes the general shader again and the specialized pipelines made stay made. Frames, their hashes and
   sl_render_stats.pipelines and draws do not change, on or off. While on, draw_calls and pipeline_binds may grow: calls
   of two materials that shared a general pipeline take one each, and so are no longer one indirect call.
   pipelines_specialized, pipelines_specializing, pipelines_specialized_warmed, draws_specialized and
   draws_unspecialized count what this adds. The general shader is an interpreter, which goes against the library's
   design: a temporary fallback, planned for removal together with this call, its setting and its counts, after which
   a material waits for its own shaders. The pipeline list keeps the specialized pipelines beside the general ones:
   those it names are read at sl_render_init, held while the switch is off and kept in the lists written then, and made
   in the background from the first time it is on, so a later start draws with them from its first frames; with the
   shader wait on, that call, or the present taking a window's setting, returns once they are made. The sink holds
   sl_render_desc.max_specializations specializations, a material beyond them keeping the general shader, logged
   once. Where the device takes no native shader (any but Vulkan's SPIR-V) the call succeeds and changes nothing.
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.specialized_shaders sets it
   (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped.
   Main thread. */
SL_DEV_API sl_result sl_render_set_specialized_shaders(int on);
/* Whether the specialized shaders compute GX's 8-bit steps exactly, on or off; on at sl_render_init. On, a native
   shader computes each stage's 8-bit result, its wraps, the fog's 8-bit blend and the dither as GX does, and draws the
   general shader's pixels byte for byte: the Exact tier. Off, it draws its material's stages, fog and alpha test in
   floats from 0 to 1, as the GPU's own math does, which costs the GPU less: the Presentation tier, whose colors differ
   from GX's by a level or two and whose alpha-tested edges move by a pixel where the alpha meets its reference. A
   material with an indirect lookup, a compare operation, a depth texture, or a coordinate that wraps or adds the
   previous stage's computes GX's steps either way. It decides only what the specialized shaders draw
   (sl_render_set_specialized_shaders): a change draws by the general shader until the other choice's pipelines are
   made, and the pipeline list keeps both. Frames, their hashes and sl_render_stats.pipelines and draws do not change.
   Where the device takes no native shader the call succeeds and changes nothing. SL_ERROR_BUSY while the target follows
   a window, whose sonar.video.exact_materials sets it (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the
   null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_exact_materials(int on);
/* Whether Dolphin's texture packs replace the game's textures, on or off; off at sl_render_init. On, a job finds the
   packs of the game's ID (sl_init_desc.game_id) in user:textures and indexes their files, and once it is done
   sl_texture_get_pack_generation turns nonzero: a texture made with an entry (sl_texture_desc.pack) is drawn with its
   pack's file in its place, loaded off the game's thread, from the frame submitted after the load, at most 8 MiB of
   texels a frame. The replacement is drawn at the texture's size, so frames and their hashes do not change, and
   render-to-texture copies are never replaced. Off, or on with other packs, every texture is drawn as it is again from
   a frame submitted after; off, the index is emptied and the generation reads 0, and with other packs a texture cache
   gives its textures their entries again (sl_texture_set_pack). Nothing is found without a game ID or a pack of it.
   Goldens hold packs off while they run but for a display's settings (goldens.h). SL_ERROR_BUSY while the target
   follows a window, whose sonar.video.texture_packs sets it (sl_window_settings_bind, window.h);
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_texture_packs(int on);
/* The textures' detail: each off at sl_render_init, and with each off nothing a frame draws changes. They change what
   is shown, never what is simulated: frames and their hashes do not change. Goldens hold all three off while they run
   but for a display's settings (goldens.h). Each applies from the next sl_render_present, where draws prepared before
   are prepared again; SL_ERROR_BUSY while the target follows a window, whose sonar.video.mipmaps, anisotropy and
   lod_bias set them (sl_window_settings_bind, window.h); SL_ERROR_NOT_INITIALIZED while stopped. Main thread.

   Generated mipmaps, on or off. On, a texture of one level that is not a copy target, has a side longer than 1 and is
   held uncompressed in a format the device draws into (RGBA8, R8, RG8 or B5G6R5), or block-compressed (BC1, BC2, BC3 or
   BC7) where the device's blit reads one, is drawn with every level down to 1 x 1, made on the GPU from its first by a
   linear blit each: from the frame submitted after it is made or the setting turns on, at most 8 MiB of levels a frame
   past the first texture. A block-compressed texture's levels are held in RGBA8 beside it, the first of them the
   device's decoding of it, texel for texel: 8 times a BC1 texture's bytes, 4 times another's, and a third more, while
   the setting is on. A texture pack's replacement of one level is given its levels on a worker, each texel the rounded
   mean of the four above it, RGBA8 staying RGBA8 and BC1, BC2, BC3 and BC7 becoming BC7, its first level's bytes kept
   from a BC7 file. It is drawn at its file's level from the frame its load is taken at, as with the setting off, and
   with its levels from a later frame, once they are made; where the device cannot sample its file's format, with its
   levels from the first. A draw that minifies one by a linear filter samples every level by a linear level filter; one
   that minifies by nearest samples the first level alone. A change while a pack is in use changes
   sl_texture_get_pack_generation, so its replacements load again. Off, every texture is drawn as it is again. */
SL_DEV_API sl_result sl_render_set_mipmaps(int on);
/* Anisotropic filtering: 0 or 1 off, or 2, 4, 8 or 16 samples. On, each sampler a draw uses whose minifying or
   magnifying filter is linear is made with both linear, its level filter linear unless the draw samples a first
   level alone, and the device's anisotropy at that count; one with both filters nearest stays as it is.
   SL_ERROR_INVALID_ARGUMENT for another count. */
SL_DEV_API sl_result sl_render_set_anisotropy(uint32_t samples);
/* A LOD bias in levels, -2 to 2, 0 at sl_render_init, a negative one sharper: added to each texture's own bias
   (sl_sampler_desc.lod_bias) in the shader. A combiner draw whose bias then passes +-2 samples every read by its
   gradients, as one whose own bias passes it. Kept in hundredths of a level, rounded to nearest.
   SL_ERROR_INVALID_ARGUMENT for a bias that is not finite or is past +-2. */
SL_DEV_API sl_result sl_render_set_lod_bias(float levels);
/* The effects, of the Liberty tier: each off at sl_render_init, and with both off nothing a frame draws changes. They
   are drawn into the main target once a main pass, at its effect point: before the first view marked SL_VIEW_2D that
   comes after one marked neither that nor SL_VIEW_OVER_SCENE, among the frame's views of the main target the sink
   draws, or after the last view with no such one; the views marked SL_VIEW_OVER_SCENE before it are drawn after them
   (frame.h), and with them, in their views' order, the draws the frame classes as the HUD's (SL_DRAW_CLASS_HUD) in the
   views marked none of those and SL_VIEW_SHADOW_MAP, from the first on: from a view's clear in one that clears, and
   past what a copy holds or a fade across the scene covers, so no HUD draw takes the scene's bloom or occlusion
   wherever its view sits. They read the scene view, the last view before the point that is marked neither and whose
   projection's w depends on the depth, and apply within its pixels; a main pass with none draws neither
   (sl_render_stats::effects_unplaced). While one is on, the main target, sl_render_read_pixels and copies after the
   point hold it; frames and their hashes do not change, nor does what is simulated. Goldens hold both off while they
   run but for a display's settings (goldens.h). Each applies from the next sl_render_present; SL_ERROR_BUSY while the
   target follows a window, whose sonar.video.bloom and sonar.video.ambient_occlusion set them (sl_window_settings_bind,
   window.h); SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED while stopped. Main thread. A device that
   cannot make what one needs draws without it, logged once. */
typedef enum sl_bloom {
    SL_BLOOM_OFF = 0,
    SL_BLOOM_SUBTLE = 1, /* sl_effects_tuning::bloom_subtle's strength */
    SL_BLOOM_STRONG = 2, /* bloom_strong's */
    SL_BLOOM_FAINT = 3   /* bloom_faint's, the least */
} sl_bloom;
/* Bloom: what the scene's pixels have over the threshold (sl_effects_tuning, device.h), a pixel whose largest
   channel is e over it giving its color's share e * e / (e + knee) of that channel and one at the threshold or under
   it nothing, blurred over 6 levels from half the drawn region's size, at most 1280 pixels on its longer side, and
   added to the target times the strength. SL_ERROR_INVALID_ARGUMENT for another value. */
SL_DEV_API sl_result sl_render_set_bloom(sl_bloom bloom);
/* Ambient occlusion, on or off: ground-truth ambient occlusion (Jimenez, Wu, Pesce and Jarabo, 2016) from the main
   depth, at half the drawn region's size, at most 1280 pixels on its longer side, its radius a share of the scene
   view's height at every depth, blurred across and down by depth, and multiplied into the target's color. Faces that
   meet at a shallow angle do not darken each other, and what is seen past an edge takes none of the darkening in front
   of it. A present that continues the scene view (sl_resolved_frame::view_history) blends in 85% of the darkening the
   last present kept at each surface it saw at the same w, found by the two cameras, so it neither crawls nor flickers
   as the camera moves; the first present, one after a cut and what the last one did not see take their own alone,
   and a view that holds still draws the same darkening at every present. Where a see-through draw, blended without
   writing the depth, lies well in front of what it darkens, the darkening is lessened by the share of what is behind
   that the draw's blend hides; an opaque cutout, such as a leaf or a fence, darkens what is near it but is not
   darkened itself. It fades out from a share of the projection's far distance to the far distance, and never darkens
   a pixel at the far depth. Turning it on or off makes the main target and the pipelines that draw into it again, as
   a change of samples does (sl_render_set_shader_wait). A device that samples neither the depth nor, multisampled, a
   resolved copy of it draws none, logged once. */
SL_DEV_API sl_result sl_render_set_ambient_occlusion(int on);
/* Map bounce lighting, on or off: screen-space colored diffuse bounce (SSGI) combined with directional hemispherical
   irradiance from the live 360-degree environment probe, bilaterally blurred by depth and added to shaded surfaces in
   linear light. Off at sl_render_init; goldens hold it off while they run. SL_ERROR_BUSY while the target follows a
   window, whose sonar.video.bounce_lighting sets it; SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED
   while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_bounce_lighting(int on);
/* 3D scene vibrancy and filmic finish, on or off: subtle filmic contrast, saturation-protected adaptive vibrance,
   Khronos PBR Neutral hue-preserving highlight roll-off, and anti-banding dither applied to the 3D scene before the
   game's 2D HUD. Off at sl_render_init; goldens hold it off while they run. SL_ERROR_BUSY while the target follows a
   window, whose sonar.video.vibrancy sets it; SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED while
   stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_vibrancy(int on);

/* Stage 3 per-pixel effect shading parameters (SL_LIGHTING_IMPROVED_EFFECTS). Zeroed fields outside scatter_bias use
   their documented defaults when passed via sl_render_set_effect_params (NULL restores all defaults). */
typedef struct sl_effect_params {
    uint32_t struct_size SL_SIZE_INIT(sl_effect_params); /* in C: SL_SIZE(sl_effect_params) */
    /* Global bias shifting the emission/scattering weight w_e: -1 pushes toward emission, +1 toward scattering; 0. */
    float scatter_bias;
    /* How far emission follows scene exposure: 0 absolute (dimmer in sunlight, stronger in dark rooms), 1 display-
       locked; 0.15 by default. Set to a negative value (or pass NULL) for default 0.15; [0, 1] sets explicitly. */
    float emission_exposure;
    /* Optional scattering ambient readability floor relative to current exposure: 0 off, up to 0.25. */
    float ambient_floor;
    /* Diagnostic output mode for verification (0 normal, 1 G1 neutral sRGB, 2 effects layer alone, 3 E alone,
       4 a_s*A*L_scene alone, 5 false-color w_e, 6 a_s, 7 V_key, 8 V_pt, 9 I_ambient probe, 10 floor engagement). */
    uint32_t debug_view;
    /* Nonzero disables final quantization dithering for pre-dither gradient checks (G9). */
    uint32_t no_dither;
} sl_effect_params;
SL_DEV_API sl_result sl_render_set_effect_params(const sl_effect_params* params);

/* sl_render_set_lighting's flags. */
#define SL_LIGHTING_PER_PIXEL 0x1u    /* the game's lights summed at each pixel */
#define SL_LIGHTING_ADDED 0x2u        /* lights added where draws give light */
#define SL_LIGHTING_MADE_NORMALS 0x4u /* normals made for meshes made without them */
#define SL_LIGHTING_IMPROVED_EFFECTS                                                                                   \
    0x8u /* improved effects: universal effect lights, smooth upsampling, 2.5D/Fresnel shading, soft depth & HDR glow  \
          */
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
   With SL_LIGHTING_MADE_NORMALS each mesh of triangles sl_mesh_create makes is given normals made from its triangles,
   on the thread that makes it: each vertex's is its triangles' normals weighted by their angles there, with those of
   the vertices at its exact position within 60 degrees of it added, so a crease stays and a seam of texture coordinates
   is smoothed; a skinned mesh's in its bind pose, turned by its joints as normals are. A draw lit at each pixel whose
   mesh has no SL_VERTEX_NORMAL lights by them, where the original lights by none, turned where a pixel shows its
   triangle's back: a game may take either winding for its triangles' fronts. A mesh made while it was off has
   none, and its draws light as with the flag off (sl_render_stats.normals_missing).
   With SL_LIGHTING_ADDED each draw that gives light (SL_DRAW_GIVES_LIGHT, the scene's classes being wanted while it is
   on) adds a light at its mesh's box's center, or at each group of its triangles apart from the others; so does each
   light of the scene a kit gives (sl_frame_scene_light, frame.h), and each positional light of the console's a drawn
   draw binds (sl_frame_light, a distance attenuation and no spot), out to where its attenuation leaves a 32nd. A glow's
   color is its rule's or the one the draw shows by its textures' glows, taken at sl_texture_create while it is on, and
   its vertex colors, in linear light: a static draw of the world's (a fixed light, a map's lamp) at 0.6 of it out to 11
   meters by sl_render_desc.world_meter, one that moves at its texture's glow times its tint out to 5; its reach its
   rule's, or without world_meter four times the box's largest side by the transform's scale, twenty for a static one.
   A light is placed in its view's space; views of one target, projection and viewport take it at its place in the
   eye. Lights of one view and kind within half the smaller reach of each other are one, and the 256 brightest at the
   camera are kept a frame (docs/rendering.md). A light falls off as w^2 / (1 + 8 (d/r)^2), w = 1 - (d/r)^4, and lights
   by GX's diffuse clamp, in linear light: a lit channel of the world's, characters' and water's draws lit at each pixel
   gains its material's color times the light, the console's own lights excepted, which its sum has already, or the
   light in full where its material is its vertices' colors; a draw of triangles of those classes whose material lights
   no channel, by its mesh's normals, with SL_LIGHTING_MADE_NORMALS made ones, or else its faces', gains a moving
   light's and the console's in full and a fixed light's by how lit its colors are, half from a luminance of 0.3 up,
   none where they are black; where that passes 1, its stages' color is scaled by the sum over 1. On its stages' color
   each light but the console's adds its specular light, GGX at roughness 0.6 from a surface of no metal, a fixed
   light's by how lit the colors are, wholly from 0.3 up. A draw that receives them is lit at each pixel even with
   SL_LIGHTING_PER_PIXEL off (sl_render_stats.lights_added). Where the device takes no native shader the call succeeds
   and changes nothing. SL_ERROR_INVALID_ARGUMENT for a flag not defined here; SL_ERROR_BUSY while the target follows a
   window, whose sonar.video.pixel_lighting sets it (sl_window_settings_bind, window.h), whose sonar.video.made_normals
   sets SL_LIGHTING_MADE_NORMALS; SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main
   thread. */
SL_DEV_API sl_result sl_render_set_lighting(uint32_t flags);
/* sl_render_set_shadows's levels: the cascades and the side of their maps. */
typedef enum sl_shadows {
    SL_SHADOWS_OFF = 0,
    SL_SHADOWS_LOW = 1,    /* 2 cascades of 1,024 texels a side */
    SL_SHADOWS_MEDIUM = 2, /* 3 of 2,048 */
    SL_SHADOWS_HIGH = 3,   /* 4 of 4,096 */
    SL_SHADOWS_RAYS = 4    /* no maps: rays toward the key light through the scene of rays */
} sl_shadows;
/* Dynamic shadows from the key light, at a level; off at sl_render_init. The Liberty tier. The key light is one of the
   frame's lights (sl_frame_light), placed by a transform at least 100 times the far distance of the first view of the
   world from its camera (a perspective view of the main target, not 2D, whose near is above 0), so it shines one way
   across the view as a directional light does, and rises at least about 12 degrees over the camera's level, +Y being
   up: the brightest by its color's luminance, kept until another is 1.25 times brighter. Where every such far light
   rises less, the sky stands in for the key: a light straight down. Its view is split from near to far into cascades,
   each a map the GPU sink draws its casters into from the light, its square snapped to a whole texel so it does not
   crawl as the camera moves. The first cascade ends at twice the far side of the casting character nearest the camera,
   rounded up to a quarter power of 2 and kept while within two of them, and the others grow from it to the far by one
   ratio, where that ends before the first of the split that means the logarithmic and the uniform one, which holds
   otherwise. The scene's classes are wanted while shadows are on. A draw that blends nothing and writes depth casts
   (SL_DRAW_CASTS_SHADOWS) when it is a character's, or the world's in a material that lights a channel; a part of the
   world in a material that lights none, a prelit one, whose shade is in its colors already, casts only by a rule file's
   flag, or from the first move of its transform through the world on, as a ship that flies or a door that slides,
   whose maker could not shade the world under it, but not while the camera holds it before itself nor at a cut; its
   jump at a cut or a scene load (sl_view_snap, sl_frame_snap_all), to a place the game shows anew, is no move. A draw
   of the world, a character or water receives (SL_DRAW_RECEIVES_SHADOWS). In a material that lights a channel
   (SL_DRAW_LIT) it is lit at each pixel even with SL_LIGHTING_PER_PIXEL off, the key light's share of its light
   darkened where the maps shadow it, its other lights and ambient as they are; under the sky, 0.6 of its ambient light.
   In a material that lights none, its color is darkened where the maps shadow it and its surface faces the key light:
   by sl_effects_tuning.shadow_prelit, or by default by the key light's share of the light of the lit draws it lights,
   its luminance against the mean of their ambient's, a half where none are; under the sky, by 0.6 of the ambient's
   share of the level light's draws. That share less over the last 14 degrees toward a surface edge-on to the light. Its
   surface's direction is its triangle's at each pixel, so its mesh needs no normals; its material is opaque or blends
   its color over the picture by its alpha, and writes the combiner's value (SL_COMBINER_WRITE_VALUE), or it is left as
   it is. Each pixel that receives reads the maps 4 times at low, at medium and high 12 times more where those 4 do not
   agree, a shadow's edge, and 4 times more over the tenth of a cascade that blends into the next, in a filter whose
   radius in the world is a thirtieth of the radius of the character the first cascade ends by, under the sky 0.43 of
   it, and at least 1.5 texels. The game's blob shadows (SL_DRAW_CLASS_BLOB_SHADOW) are hidden, but those whose color is
   bright, a glow, and the hidden classes are left as they are (sl_render_set_hidden_classes). An effect or a part of
   the world that a kit classes, laid on the ground (blended, flat and level, writing no depth) in a dark color and a
   blend that adds nothing, and that no rule file classes, is one too while shadows are on, where the innermost owner it
   was recorded in (sl_owner_begin_keyed) draws a character in any of its runs that frame. The draws of a view of the
   game's own shadow map (SL_VIEW_SHADOW_MAP) are hidden too, so that its copy holds the view's clear and the game's
   projected shadow is none. Frames and their hashes do not change. A change of level draws by the general shader,
   unshadowed, until its pipelines are made, and a caster whose pipeline is not made does not cast
   (sl_render_stats.shadow_casters_unmade). Where the device takes no native shader the call succeeds and changes
   nothing. SL_ERROR_INVALID_ARGUMENT for a level not defined here; SL_ERROR_BUSY while the target follows a window,
   whose sonar.video.shadows sets it (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. SL_SHADOWS_RAYS draws no maps: each pixel that receives traces rays toward
   the key light, or the sky's, through the scene of rays (sl_render_trace_rays) against the draws that cast
   (SL_RAY_MASK_CASTS_SHADOWS), 4 rays and 12 more where those 4 do not agree, spread over a disc as wide as the light's
   own, so a shadow is sharp at its caster and softens away from it, at any distance; the same receivers, the same
   darkening, the same blob shadows hidden. With the added lights on (sl_render_set_lighting's SL_LIGHTING_ADDED) a
   receiver traces one ray toward each added light that lights it there, with a key light in the view or none, against
   the draws that occlude (SL_RAY_MASK_OCCLUDES), stopping short of the light by its size, a glow's the sphere around
   it, half its box's diagonal, and a merged light's the sphere that holds its glows, by its source sphere or by half a
   meter by sl_render_desc.world_meter (none where it is 0), the largest, and takes none of that light where it meets
   one: a hard shadow, the light's highlight included. A light of its owner alone (SL_SCENE_LIGHT_OWNER_ONLY) is not
   traced. It takes a device with ray queries, without which it is SL_SHADOWS_MEDIUM, logged, and a scene of rays:
   SL_RENDER_RAY_SCENE's, or else one made for it at the next frame submitted, of every live mesh as
   SL_RENDER_RAY_SCENE's would hold it, and traced from that frame's present on, as from a start's first present; given
   up at the first present after the level is changed again. Main thread. */
SL_DEV_API sl_result sl_render_set_shadows(sl_shadows level);
/* sl_render_set_reflections's choices. */
typedef enum sl_reflections {
    SL_REFLECTIONS_OFF = 0,
    SL_REFLECTIONS_PLANAR = 1, /* the largest reflective plane in view mirrored, the rest from the screen */
    SL_REFLECTIONS_SCREEN = 2, /* from the screen alone */
    SL_REFLECTIONS_RAYS = 3    /* by rays through the scene of rays, the screen where they meet nothing */
} sl_reflections;
/* Dynamic reflections; off at sl_render_init. The Liberty tier. A reflective draw (SL_DRAW_REFLECTIVE: water that is
   flat and level, a glossy surface of the world at any angle, a floor by its maker's shine or smooth paint, a wall or
   a ceiling by its paint's roughness, or a draw a rule file marks; none that reads a copy of the frame) in a view of
   the world reflects, at the strength its own data gives it (docs/rendering.md, Reflections). With
   SL_REFLECTIONS_PLANAR, the planes of the reflective draws that are flat and level under the view's camera, floors,
   or flat and marked sharp by a rule file, are placed in the world each present, coplanar ones merged at their mean by
   area, and the largest whose side the camera is on, by its draws' size over their distance from the first view of the
   world's camera, is chosen, kept until another is 1.5 times larger. The plane fades over a quarter of a second of the
   game's time: one overtaken fades out before the larger fades in, and one chosen with none before fades in, the first
   after the change whole. The GPU sink draws the frame's views of the world again, mirrored about it and clipped at it,
   into a target of half the main target's size, by the material's own programs, unshadowed and without added lights;
   reflective draws with a plane, particles and materials without native shaders are not drawn there, and a glossy wall
   is. A reflective draw's pixel on the plane, facing as it does, then blends the mirror in, at the plane's weight, and
   less over a narrow band off it or turned from it, by Fresnel's share at its angle to the view and its roughness,
   times its strength and sl_effects_tuning.reflection_strength. Any other reflective pixel, and every one with
   SL_REFLECTIONS_SCREEN, which draws no mirror, blends in what the previous present's scene shows along its reflected
   view instead: the GPU sink keeps that scene's color and depth at half its size at the effects' point, draws the
   reflective draws' surfaces again at half the main target's size, and marches each of their pixels' reflected ray
   through what was kept in a pass of its own, whose result the draw reads, its share Fresnel's of water for water and
   of a dielectric for any other, faded where the ray leaves what was kept, times the strengths
   (sl_render_stats.reflect_screen_presents). The share that leaves takes the kept surroundings: a cube of six faces of
   128 texels about the kept camera, of what each kept scene showed each way and how far, made again when the kept view
   or the choice changes or every 8 presents while it stands, the faces before carried over by their distances where the
   camera moved under a tenth of its far plane's distance; a ray is followed through their distances to what it passes
   behind, a rough one that reflects little read by its direction alone. With SL_REFLECTIONS_RAYS that pass casts a ray
   instead, from each texel's surface, reflected about its face, through the scene of rays (SL_RAY_MASK_WORLD |
   SL_RAY_MASK_CHARACTER, the closest hit), and shows what it meets shaded by the hit draw's own material: its texture's
   small copy, at a level by the ray's cone, times its rasterized color and constant, its lit channels lit by its
   ambient and the key light (docs/rendering.md, Ray tracing); a ray that meets nothing shows the kept surroundings in
   its direction, or the kept scene where its direction lies where they saw nothing, the sky included; its share 1,
   scaled as the march's (sl_render_stats.reflect_ray_presents). It takes a device with ray queries, without which it
   reflects as SL_REFLECTIONS_SCREEN; the scene of rays is made from every live mesh, and each live texture's small
   copy, at the first frame after rays are chosen (at sl_render_init where SL_RENDER_RAY_SCENE asks or
   sonar.video.reflections is rays at the start), and the march stands in until both are built. Which draws are
   reflective, and their shares, are the same as with SL_REFLECTIONS_SCREEN; only what a reflective pixel shows changes.
   The first present after a change, or after the scene's size changes, has nothing kept, and draws as before. The
   scene's classes are wanted while reflections are on. Frames and their hashes do not change. A change draws reflective
   draws as before, and leaves draws out of the mirror, until their pipelines are made (sl_render_stats.reflect_unmade).
   Where the device takes no native shader the call succeeds and changes nothing. SL_ERROR_INVALID_ARGUMENT for a choice
   not defined here; SL_ERROR_BUSY while the target follows a window, whose sonar.video.reflections sets it
   (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped.
   Main thread. */
SL_DEV_API sl_result sl_render_set_reflections(sl_reflections mode);
/* Whether the GPU sink waits for its specialized pipelines, on or off; off at sl_render_init. On, sl_frame_submit
   returns only once every specialized pipeline its frame and every earlier one asked for is made or has failed,
   and an sl_render_present that changes the main target's samples only once those it made again are: what a run
   draws then never depends on how fast the background compiles, which a test or a capture needs and a game does
   not. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Any thread. */
SL_DEV_API sl_result sl_render_set_shader_wait(int on);

/* Sets the GPU sink's render scale, 1 to 16, from the start of the next sl_render_present, as one change: the main
   target is made again at the new size, and so is each copy target the next presents use, with the texels it held
   resampled to the nearest. Views, viewports, scissors and copies stay in logical pixels, so frames and their hashes
   do not change. Until then the target keeps its size (sl_render_get_target_size), and a later call replaces the
   pending scale. When the GPU cannot make the new target the scale stays as it was and the error is logged.
   SL_ERROR_INVALID_ARGUMENT for a scale of 0 or above 16, or one that makes the target larger than 16384 a side;
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.render_scale and sonar.video.supersampling
   set the scale (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_scale(uint32_t scale);

/* Fixes the GPU sink's draw scale, in sixteenths of a logical pixel, from the next sl_render_present: 16 to 256, 1x to
   16x, held at each present to the ceiling, the draw scale that draws the whole target (sl_target_layout), so a render
   scale set later lowers or raises it; 0 draws at the ceiling, as at sl_render_init. Below the ceiling the main target
   keeps its size and the frame is drawn in its top-left (sl_target_layout's drawn_width and drawn_height); copy targets
   keep their size and read the drawn region, a window shows it where it shows the whole target, and frames and their
   hashes do not change. It is for a host or a test that wants a scale between whole numbers that holds still; dynamic
   resolution moves it on its own (sl_render_set_dynamic_resolution). SL_ERROR_INVALID_ARGUMENT for 1 to 15 or above
   256; SL_ERROR_BUSY while dynamic resolution is on, by that call or a window's sonar.video.dynamic_resolution;
   SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_draw_scale(uint32_t sixteenths);

/* Turns the GPU sink's dynamic resolution on, with a target in nanoseconds, or off with 0, as at sl_render_init, from
   the next sl_render_present. On, a thread of the sink's times each present's GPU work by its fences, and the draw
   scale falls from the ceiling (sl_target_layout) while the presents take longer than the target and rises back, never
   above it, as they fit again; sl_render_stats counts what it does. Off, the draw scale is the ceiling, or the one
   sl_render_set_draw_scale fixed. It is for a host with no window followed: a window's sonar.video.dynamic_resolution
   takes the target from its pacing. Frames and their hashes do not change. It costs a thread that polls the fences, one
   or two empty submits a present, and while lowered a copy of the drawn region for each window's present of it.
   SL_ERROR_INVALID_ARGUMENT for a target past 10 s; SL_ERROR_BUSY while the target follows a window;
   SL_ERROR_UNSUPPORTED on the null sink and on a GPU whose fences cannot be queried beside its submits (none of SDL
   3.4's), SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_dynamic_resolution(uint64_t target_ns);

/* Sets the GPU sink's display aspect ratio, width : height, from the start of the next sl_render_present: the main
   target is made again with as many logical columns as that ratio needs at the logical height, added in equal numbers
   on both sides, so the width grows by an even number. Each view is then placed by its anchor (sl_anchor): by default
   in the middle, at the logical size, so a game that anchors nothing looks as it does at the logical ratio, with bars
   at the sides. A ratio no wider than the logical size's, or 0 : 0, shows the logical size. Copy targets keep their
   size, and frames and their hashes do not change. When the GPU cannot make the new target it stays as it was and the
   error is logged. SL_ERROR_INVALID_ARGUMENT when only one of width and height is 0, or for a ratio that makes the
   target larger than 16384 a side at the render scale; SL_ERROR_BUSY while the target follows a window, whose shape and
   sonar.video.widescreen set the ratio (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_aspect(uint32_t width, uint32_t height);

/* Sets the GPU sink's UI scale, 50 to 150 percent, from the start of the next sl_render_present: how large the
   game's 2D is drawn, 100, the default, being the game's own size. A view of the game's 2D (SL_VIEW_2D) anchored
   center, left or right draws its logical frame at that scale about the point its anchor holds: the frame's left
   edge, middle column or right edge, and its top, middle or bottom row (sl_anchor). A draw anchored left or right in
   a stretched view scales the same way. Above 100 only what stands at a corner grows, anchored left or right and
   top or bottom, the HUD a game sets in a display's corner; the rest stays at 100, the game's size, as a layout made
   for the frame's height has no room to grow on a display of that height. Nothing else is scaled, and the scale does
   not depend on the display's shape. Away from 100 a texel of the 2D covers no whole number of pixels and is drawn
   by its material's own filter, and a copy of a 2D view still reads the logical frame where the view stands at 100.
   What a grown corner places past the display is cut at the target's edge. The target is not made again, and frames
   and their hashes do not change.
   SL_ERROR_INVALID_ARGUMENT outside 50 to 150; SL_ERROR_BUSY while the target follows a window, whose
   sonar.video.ui_scale sets it (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_ui_scale(uint32_t percent);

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
SL_DEV_API sl_result sl_render_set_post(const sl_post_desc* post);

/* Copies the GPU sink's motion vectors, as the latest sl_render_present left them, to out, capacity bytes: for each
   pixel of the main target, two floats, x then y, from the top row down, row_bytes apart (0: width * 8), in
   (height - 1) * row_bytes + width * 8 bytes. Each is how far the surface the pixel shows moved back since the
   previous present: where it was, less where it is, in the target's pixels, y down; below the ceiling, in the drawn
   region's pixels, at its top-left. Draws that blend nothing and write color and depth write them; the rest leave
   them, and clears and pixels nothing drew have none (0, 0). A transform without history (sl_resolved_frame) moves
   with its view's camera alone, and a view without history not at all. Like sl_render_read_pixels, it waits for the
   GPU. SL_ERROR_UNSUPPORTED without SL_RENDER_MOTION_VECTORS or a GPU that draws them, or on the null sink;
   SL_ERROR_INVALID_ARGUMENT for a NULL out, row_bytes below width * 8 or a capacity below the vectors'; SL_ERROR_IO
   when the GPU fails. Main thread. */
SL_DEV_API sl_result sl_render_read_motion(void* out, size_t capacity, uint32_t row_bytes);

/* Waits until the GPU has finished every present submitted. gpu_ns, when not NULL, receives the time from the latest
   present's submit to the end of the wait, on the host clock (sl_time_now_ns), or 0 before the first present: that
   present's GPU time when nothing else ran on the GPU, as in measured runs (measure.h). It counts in neither
   gpu_waits nor gpu_wait_ns. SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped,
   SL_ERROR_IO when the wait fails; gpu_ns is 0 after any error. Main thread. */
SL_DEV_API sl_result sl_render_wait_gpu(uint64_t* gpu_ns);

/* Whether text draws (SL_DRAW_TEXT, frame.h) are smoothed, on or off; off at sl_render_init. On, a text draw that the
   specialized shaders draw (sl_render_set_specialized_shaders) reads each of its direct lookups by a Catmull-Rom cubic
   of the 4 by 4 texels around it, sixteen reads at level 0 at the texels' centers clamped to the texture, in place of
   the console's bilinear read: glyphs drawn larger than their page keep sharper edges. An indirect lookup is read as
   before, and so is a draw whose first texture a pack's replacement stands in for (sl_render_set_texture_packs), as
   its page is not the game's. It costs the GPU sixteen reads for one on text draws alone. A change draws by the
   general shader, unsmoothed, until the other choice's pipelines are made. Off, no pipeline changes. Where the device
   takes no native shader the call succeeds and changes nothing. SL_ERROR_BUSY while the target follows a window,
   whose sonar.video.smooth_text sets it (sl_window_settings_bind, window.h); SL_ERROR_UNSUPPORTED on the null sink,
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_smooth_text(int on);

/* Whether motion the console stepped at its ticks is smoothed between them, on or off; off at sl_render_init. On, a
   looping motion that restarted at a pair (sl_xform_set_phase, frame.h) and was played forward is shown in three
   parts between the ticks, at the rate of its step the pair before: from the previous frame's pose it goes on by that
   step up to the loop's last key, a frame before the period's end; it holds that pose; and it comes from the current
   pose less that step up to the current pose, reaching the loop's start as far before the tick as the step takes to
   reach the current frame. A joint's parts are under its blended root, and its normal matrix is the current frame's.
   A motion played backward, or whose step before covered none of its frames or over half its period, holds the
   current pose as it does off. Off, a restart holds its current pose between the ticks. On, too, the 2D a kit marks
   SL_DRAW_SMOOTH_2D (frame.h) is matched by its frame meshes' ids, or else by their place, and blends, vertex colors
   and texture coordinates 0 with positions, where the GPU sink's general and native shaders can, on a mesh with one
   color set that draws triangles or lines, and for the coordinates one with no coordinates 1; off, each frame's shows
   as recorded. Frames and their hashes do not change, nor does a present at alpha 0 or 1. Each pair
   takes the choice when it is matched. SL_ERROR_BUSY while the target follows a window, whose
   sonar.video.smooth_motion sets it (sl_window_settings_bind, window.h); SL_ERROR_NOT_INITIALIZED while stopped. Main
   thread. */
SL_DEV_API sl_result sl_render_set_smooth_motion(int on);

/* Whether opaque cutouts are smoothed over a multisampled target's samples, on or off; off at sl_render_init. A cutout
   is a draw of an opaque material whose alpha test or alpha cutoff keeps what is over a threshold: a test of one
   GREATER or GEQUAL comparison, or of two that AND or OR to one, with its depth tested after it (no early depth).
   Multisampling smooths the edges of triangles, and not the edge such a test cuts inside one, which stays a pixel
   hard. On, with 2 or more samples a pixel (sl_render_set_samples), a cutout that the specialized shaders draw
   (sl_render_set_specialized_shaders) covers at each pixel the share of the samples that its alpha is over the
   threshold by, taken across one pixel from the alpha's slope there; each sample covered is written as the fragment
   is, and the target's resolve smooths the edge as it does a triangle's. Where the alpha has no slope, as inside a
   texel read by the nearest, the test decides as before. A blended material, one with early depth, particles and a
   shadow caster keep their test. It costs the GPU two derivatives and a few instructions on those draws. Off, or at
   one sample a pixel, no pipeline and no shader changes. A change draws by the general shader, unsmoothed, until the
   other choice's pipelines are made. Where the device takes no native shader the call succeeds and changes nothing.
   SL_ERROR_BUSY while the target follows a window, whose sonar.video.smooth_cutouts sets it (sl_window_settings_bind,
   window.h); SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_set_smooth_cutouts(int on);

/* The kinds of draw a ray sees, one bit a draw: sl_render_trace_rays' mask is their union. A draw of the world, a
   character or of no class is its class's when its material is opaque, CUTOUT where it has an alpha test or cutoff,
   BLENDED where it blends; water is WATER whatever its material. The sky, effects, blob shadows and the HUD are never
   seen. A cut-out is hit over its whole triangles, as if opaque. CASTS_SHADOWS is not a kind: an opaque draw whose
   class casts shadows (SL_DRAW_CASTS_SHADOWS) has it besides its kind's, and SL_SHADOWS_RAYS traces toward the key
   light against it. Nor is OCCLUDES: a draw that casts has it too, and so does an opaque draw of the world that writes
   depth where its material lights no channel, a prelit one, whose maker shaded none of the added lights; unless a rule
   file's -casts_shadows removes it. A layer has neither: a flat cut-out of the world laid on a flat solid part of it
   under the same transform, a floor's painted marks, whose marks would shadow the surface under it, which stops the
   rays itself. SL_SHADOWS_RAYS traces toward the added lights against it. */
#define SL_RAY_MASK_WORLD 0x1u
#define SL_RAY_MASK_CHARACTER 0x2u
#define SL_RAY_MASK_WATER 0x4u
#define SL_RAY_MASK_UNKNOWN 0x8u
#define SL_RAY_MASK_CUTOUT 0x10u
#define SL_RAY_MASK_BLENDED 0x20u
#define SL_RAY_MASK_CASTS_SHADOWS 0x40u
#define SL_RAY_MASK_OCCLUDES 0x80u

/* A ray in the world's space: a hit lies at origin + t * direction, t from t_min to t_max. */
typedef struct sl_ray {
    float origin[3];
    float t_min; /* 0 or more */
    float direction[3];
    float t_max; /* t_min or more */
} sl_ray;

/* A ray's nearest hit. */
typedef struct sl_ray_hit {
    float t;               /* where along the ray; -1: no hit, and the rest 0 */
    uint32_t draw;         /* the draw hit, its index in the frame the traced present drew */
    uint32_t primitive;    /* the triangle in the draw's range, from 0 */
    uint32_t mask;         /* the draw's kind, its SL_RAY_MASK_* bit from WORLD to BLENDED */
    float barycentrics[2]; /* the hit's weights of the triangle's second and third corners */
} sl_ray_hit;

/* Traces count rays through the scene's ray structures as the latest present that drew them left them
   (SL_RENDER_RAY_SCENE), seeing the draws whose mask shares a bit with mask, and writes each ray's nearest hit to
   hits[i], waiting for the GPU: for tests and tools, not for a frame. SL_ERROR_INVALID_ARGUMENT for NULL rays or hits
   with a count, more than 4194240 rays, or a ray with a value not finite, t_min below 0 or t_max below t_min;
   SL_ERROR_NOT_FOUND before a present has built the structures, or after one that could not; SL_ERROR_UNSUPPORTED
   without SL_RENDER_RAY_SCENE, without ray queries, or on the null sink; SL_ERROR_IO when the GPU failed;
   SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_DEV_API sl_result sl_render_trace_rays(const sl_ray* rays, uint32_t count, uint32_t mask, sl_ray_hit* hits);

/* Texture upload preferences and constraints of the active render sink, for format decoders and texture caches.
   Modern GPU sinks and the null sink report full resolution, 32-bit RGBA8, BC1, mipmaps and 30-frame retention;
   constrained fixed-function console sinks report their hardware limits so format caches decode directly to the
   target's capabilities without platform-specific #ifdefs. */
typedef struct sl_render_texture_caps {
    uint32_t max_texture_texels; /* 0: unlimited; soft per-texture texel cap on low-VRAM sinks */
    uint32_t cache_frames_kept;  /* frames an unreferenced cached texture is kept (0: default 30) */
    uint8_t prefer_16bit;        /* 1: pack RGBA8 into 16-bit (RGB565/RGB5A1/RGBA4444) before upload */
    uint8_t supports_bc1;        /* 1: accepts SL_TEXTURE_BC1 directly; 0: decode CMPR to RGBA/16-bit */
    uint8_t supports_mipmaps;    /* 1: uses mip levels beyond level 0; 0: upload level 0 only */
    uint8_t compact_scratch;     /* 1: decode large textures in tile bands and trim scratch buffers */
} sl_render_texture_caps;
/* Writes the active render sink's texture preferences into out (defaults while stopped). NULL out is ignored.
   Any thread. */
SL_DEV_API void sl_render_get_texture_caps(sl_render_texture_caps* out);

SL_EXTERN_C_END

#endif
