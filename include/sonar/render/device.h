// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The render module's lifetime: its sinks and backends, the descriptor it starts from, the GPU sink's post chain
   and the port's tuning of its effects. Part of render.h. */
#ifndef SONAR_RENDER_DEVICE_H
#define SONAR_RENDER_DEVICE_H

#include <sonar/config.h>
#include <sonar/result.h>

SL_EXTERN_C_BEGIN

/* ---- Lifetime ---------------------------------------------------------------------------------------------- */

/** What draws the render module's frames: checks alone, or a GPU device. */
typedef enum sl_render_sink {
    SL_RENDER_SINK_NULL = 0, /**< no GPU device: checks and hashes frames */
    SL_RENDER_SINK_GPU = 1   /**< draws on a GPU device into the main target, which windows show */
} sl_render_sink;

/** The GPU sink's backend. SDL_GPU is primary; OpenGL 4.3/3.3 Core or GLES 3.1/3.0 is the modern backup backend;
    GL1 is the lightweight fixed-function console sink (Dreamcast KOS PowerVR2, GameCube/Wii opengx, PSP pspgl,
    3DS picaGL, PS2 ps2gl, PS Vita vitaGL, and desktop OpenGL 1.2 compatibility). */
typedef enum sl_gpu_backend {
    SL_GPU_BACKEND_AUTO = 0,   /**< SDL_GPU when available, falling back to GL 3.3+ or GL1 fixed-function */
    SL_GPU_BACKEND_SDLGPU = 1, /**< Vulkan, Direct3D 12 or Metal, through SDL_GPU */
    SL_GPU_BACKEND_GL = 2,     /**< OpenGL 4.3/3.3 Core or OpenGL ES 3.1/3.0 backup backend (SL_ERROR_UNSUPPORTED when
                                    built with SONAR_WITH_GL=OFF) */
    SL_GPU_BACKEND_GL1 = 3     /**< Fixed-function legacy console sink (Dreamcast KOS PowerVR2, opengx, pspgl, picaGL,
                                    ps2gl, vitaGL, or desktop GL 1.2 compatibility; zero FBOs, zero shaders) */
} sl_gpu_backend;

/** @name sl_render_desc.flags */
/** @{ */
#define SL_RENDER_HASH_FRAMES 0x1u /**< hash every submitted frame (sl_render_frame_hash) */
/** @} */
/* Bits 0x2, 0x4 and 0x8 are the development flags' (sonar/dev/render.h): SL_RENDER_MOTION_VECTORS,
   SL_RENDER_CAPTURE_FRAMES and SL_RENDER_RAY_SCENE. */

/** What antialiases the GPU sink's main target before it is scaled, at its own resolution. */
typedef enum sl_antialias {
    SL_ANTIALIAS_NONE = 0, /**< no antialiasing */
    SL_ANTIALIAS_SMAA = 1, /**< Enhanced Subpixel Morphological Antialiasing, SMAA 1x at its high preset, luma edges */
    SL_ANTIALIAS_SMAA_ULTRA = 2 /**< SMAA 1x at its ultra preset: edges of half the contrast, and longer searches */
} sl_antialias;

/** How the GPU sink's main target is scaled into each window, where it lands letterboxed. */
typedef enum sl_upscale {
    SL_UPSCALE_BILINEAR = 0, /**< linear filtered */
    SL_UPSCALE_POINT = 1,    /**< each window pixel the target pixel under its center */
    /** point scaled to the largest whole multiple of the target that fits, then linear: square pixels with soft
        edges */
    SL_UPSCALE_SHARP_BILINEAR = 2,
    SL_UPSCALE_AREA = 3,    /**< each window pixel the average of the target it covers: for a target larger than it */
    SL_UPSCALE_BICUBIC = 4, /**< Catmull-Rom */
    /** AMD FidelityFX Super Resolution 1's edge-adaptive upsampling (EASU); area where the window shows the target
        smaller */
    SL_UPSCALE_FSR1 = 5
} sl_upscale;

/** What sharpens the upscaled image. */
typedef enum sl_sharpen {
    SL_SHARPEN_NONE = 0, /**< no sharpening */
    SL_SHARPEN_RCAS = 1  /**< FSR 1's robust contrast-adaptive sharpening, after any upscale */
} sl_sharpen;

/** The GPU sink's post chain, in the order its stages run (a bound window's sonar.video.antialiasing, upscale,
    sharpen and sharpness, window.h). Zeroed: no antialiasing, bilinear,
    no sharpening. */
typedef struct sl_post_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_post_desc); /**< in C: SL_SIZE(sl_post_desc) */
    sl_antialias antialias; /**< the antialiasing, first, of the main target at its own resolution */
    sl_upscale upscale;     /**< the scaling into each window, second */
    sl_sharpen sharpen;     /**< the sharpening of the upscaled image, last */
    /** RCAS's strength, 0 to 1: 2 to the power of minus the stops below the most; 0: FSR 1's default of 0.2 stops,
        about 0.8706 */
    float sharpness;
} sl_post_desc;

/** How the render module starts: its sink, its capacities, the main target and the GPU sink's settings. A zeroed
    field means its documented default. Per-frame capacities are fixed at init: every frame slot is
    allocated then. The four reference lists (max_xform_refs, max_texture_refs, max_light_refs, max_morph_weights) are
    starting sizes: how many each draw names is the content's, so a frame that needs more grows its list, at twice,
    in the recording call, and the frame slot keeps the size. max_views, max_xforms and max_lights are at most
    1048575: more is taken as that. The first call a full limit refuses is logged with its field. */
typedef struct sl_render_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_render_desc); /**< in C: SL_SIZE(sl_render_desc) */
    uint32_t max_meshes;                               /**< live and pending release at once; 0: 4096 */
    uint32_t max_materials;                            /**< 0: 4096 */
    uint32_t max_textures;                             /**< 0: 4096 */
    uint32_t max_models;                               /**< live and pending release at once; 0: 4096 */
    uint32_t max_views;                                /**< per frame; 0: 16 */
    uint32_t max_draws;                                /**< per frame; 0: 4096 */
    uint32_t max_xforms;                               /**< per frame; 0: 4096 */
    uint32_t max_xform_refs;   /**< per frame, to start: the transforms all draws name together; 0: 2 * max_draws */
    uint32_t max_texture_refs; /**< per frame, to start: the texture bindings all draws make together; 0: max_draws */
    /** per frame: sl_xform_snap and sl_owner_snap calls, and sl_owner_forget calls between submits; 0: 256 */
    uint32_t max_snaps;
    uint32_t max_copies;       /**< per frame: sl_frame_copy calls; 0: 64 */
    uint32_t max_owner_depth;  /**< sl_owner_begin nesting; 0: 16 */
    uint32_t max_frame_meshes; /**< per frame: sl_frame_mesh calls; 0: 256 */
    /** per frame: the vertices and indices of its meshes (sl_frame_mesh) together, each rounded up to 16 bytes;
        0: 1 MiB; at most 1 GiB */
    uint32_t max_frame_mesh_bytes;
    uint32_t max_lights;     /**< per frame: sl_frame_light calls; 0: 256 */
    uint32_t max_light_refs; /**< per frame, to start: the lights all draws name together; 0: 2 * max_draws */
    sl_render_sink sink;     /**< what draws the frames; 0: the null sink */
    sl_gpu_backend backend;  /**< the GPU sink's */
    /** The main target's width in logical pixels, which the null sink checks copies against too: on the GPU sink, times
        render_scale, at most 16384; 0: 640 */
    uint32_t width, height; /**< the main target's height in logical pixels, as width; 0: 480 */
    uint32_t render_scale;  /**< the GPU sink's pixels a side per logical pixel, 1 to 16, the main target at most 16384
                                 a side; 0: 1 */
    /** The GPU sink's display aspect ratio, aspect_width : aspect_height, for widescreen: the main target is widened
        to it. 0 for both: width : height, the logical size's. The scale, the ratio and the
        post chain hold until a window bound to the video settings has its first frame: the target and the chain
        then follow that window (sl_window_settings_bind, window.h). */
    uint32_t aspect_width, aspect_height; /**< the display aspect ratio's height, as aspect_width */
    /** The GPU sink's samples a pixel of the main target (MSAA): 0 or 1 for one, 2, 4 or 8. Where the GPU cannot, the
        most below it that it can. It holds as the scale does, until a bound window's first frame: the count then
        follows that window's sonar.video.msaa. */
    uint32_t samples;
    uint32_t flags; /**< SL_RENDER_* */
    /** a matched transform that places a draw in a perspective view (one of its transforms, or such a joint's root)
        and moves further than this, times the larger of 1 and its largest scale, snaps; orthographic views snap only
        by turn, marks and identity; 0: never by distance */
    float snap_distance;
    /** the GPU sink's post chain, until a bound window's first frame; read during the call; NULL: the defaults, as a
        zeroed one */
    const sl_post_desc* post;
    const char* pipeline_cache; /**< the GPU sink's pipeline list, a host path, of the pipelines it made, with the
                                     driver's compiled pipelines beside it in the same name with ".slpd"
                                     (sl_render_save_pipelines); NULL: "pipelines.slpc" in SL_USER_DIR_CACHE after
                                     sl_fs_init, else none; "": none */
    /** The GPU sink's tables, each rounded up to a power of two and allocated at init. A draw whose pipeline or sampler
        finds its table full is skipped; a material whose specialized shader finds its table full, or whose specialized
        pipeline finds the pipelines three quarters full, falls back to the general shader, an interpreter that goes
        against the library's design: a temporary fallback, planned for removal together with its switch, call and
        counts (max_specializations). Each is logged once. */
    uint32_t max_pipelines; /**< each mix of a mesh's layout, a material's blend, depth and shader, and a target's
                                 format the game draws with; at most 65536; 0: 4096. The pipeline list fills at most
                                 half of it at start, the pipelines the last run drew first */
    uint32_t max_samplers;  /**< each mix of filters, wrap modes, level range and anisotropy; at most 65536; 0: 256 */
    /** The GPU sink's specialized shaders, one for each distinct classic material: at most 32768; 0: 1024. By the
        library's design each classic material is compiled into shaders of its own, made in the background. The
        general shader is an interpreter that runs any material's stages at every pixel, which goes against that
        design. It is a temporary fallback, planned for removal together with its switch
        (sonar.video.specialized_shaders, window.h), that switch's call (sl_render_set_specialized_shaders,
        sonar/dev/render.h) and their counts (sl_render_stats). Until then it draws a material while its own shaders
        are made and where they cannot be made (a material past this count, a full table, a failed make), every
        classic material while the switch is off, and every one on a device that takes no SPIR-V. */
    uint32_t max_specializations;
    /** The GPU sink's presents to windows the GPU may still be working on when the next one starts, 1 to 3; 0 leaves
        the backend's own, 2 on SDL_GPU. Fewer show each frame sooner after the input it answers; more keep a busy
        GPU fed. A backend that cannot set it keeps its own, which sl_render_init logs. */
    uint32_t frames_in_flight;
    /** per frame, to start: the morph weights all draws give together (sl_draw_desc.morph_weights), an instance's
        once; 0: 4096. A desc of the size before this field takes 4096. */
    uint32_t max_morph_weights;
    /** The game's world units in a meter, 0 or more: the added lights the scene's glows give (SL_LIGHTING_ADDED)
        reach 11 meters from a map's static glow and 5 from one that moves; 0, unknown, as a desc of the size before
        this field takes: they reach by their glows' sizes. */
    float world_meter;
    /** Optional companion-shadow promotion reach in meters (times world_meter, or times the caster's radius when
        world_meter is 0): compact non-static opaque world draws hovering within this distance of a casting character
        (for example, unskinned floating companions or held accessories) are promoted to SL_DRAW_CLASS_CHARACTER so
        shadows track them consistently. 0 (default, and for descriptors before this field): disabled. */
    float companion_shadow_reach;
} sl_render_desc;

/** Starts the render module; NULL desc means every default. SL_ERROR_NOT_INITIALIZED before sl_init,
    SL_ERROR_ALREADY_INITIALIZED while started, SL_ERROR_INVALID_ARGUMENT for an unknown sink or backend or a
    snap_distance that is negative or not finite or a render_scale above 16 or only one of aspect_width and
    aspect_height set or a post chain with an unknown antialias, upscale or sharpen or a sharpness that is NaN or
    outside 0 to 1, or samples other than 0, 1, 2, 4 or 8, or max_pipelines or max_samplers above 65536 or
    max_specializations above 32768 or frames_in_flight above 3 or a world_meter or companion_shadow_reach that is
    negative or not finite,
    SL_ERROR_OUT_OF_MEMORY when the renderer or its frame
    slots do not fit.

    The GPU sink: SL_ERROR_INVALID_ARGUMENT for a width or height above 16384 divided by the render scale, a target
    that its aspect ratio widens past 16384 or a pipeline_cache path too long for the host;
    SL_ERROR_OUT_OF_MEMORY when its tables, targets or textures do not fit; SL_ERROR_UNSUPPORTED when the backend is
    not built, the library was built without the GPU sink's shaders, or the GPU cannot be opened or lacks a depth
    format, a shader or a pipeline the sink needs; SL_ERROR_IO when clearing the main target fails. Start the window
    system first (sl_window_init), so the device shares its video driver, and create windows after this call: they
    then present through the device from the start. A window created before tries to move to the device and, where
    the platform refuses, keeps its black software surface. Main thread. */
SL_API sl_result sl_render_init(const sl_render_desc* desc);
/** Drops every frame, destroys every resource still alive and stops. sl_shutdown does this too, before it stops the
    window system. Main thread, while no other render call runs. */
SL_API void sl_render_shutdown(void);
/** Nonzero while started. Any thread. */
SL_API int sl_render_is_initialized(void);
/** Holds the renderer for every render call the calling thread makes until the matching sl_render_hold_end: each call
    holds it for its own length otherwise, counting itself in and out. Holds nest, and the outermost end lets go. A
    shutdown on another thread waits for the hold to end, so a hold spans only work that ends without waiting for
    another thread. A shutdown inside the thread's own hold returns, and the hold's later calls find no renderer, as do
    those of a hold begun before an init. Any thread. */
SL_API void sl_render_hold_begin(void);
/** Ends the calling thread's innermost hold; without one, does nothing. Any thread. */
SL_API void sl_render_hold_end(void);

/** @name Render features (sl_render_get_features)
    What the running sink can draw beyond the game's own frames. Each GPU backend declares the features it was written
    to carry, and a new backend declares none until each is proven on it; the GPU sink then keeps those whose parts it
    made on the device it found. A setting that needs a feature the sink lacks stays stored, saved and returned, but is
    marked unavailable (sl_settings_set_available) from sl_render_init until sl_render_shutdown, so the overlay
    disables its row and says why. The null sink, which draws nothing, marks none. */
/** @{ */
/** Native shaders, each classic material's own, which need SPIR-V: sonar.video.specialized_shaders, exact_materials,
    smooth_text, smooth_cutouts, pixel_lighting and made_normals. Without them every classic material draws by the
    general shader, an interpreter that goes against the library's design: a temporary fallback, planned for removal
    together with its switch, call and counts (sl_render_desc.max_specializations). */
#define SL_RENDER_FEATURE_NATIVE_MATERIALS 0x01u
#define SL_RENDER_FEATURE_ADDED_LIGHTS 0x02u       /**< sonar.video.added_lights */
#define SL_RENDER_FEATURE_SHADOWS 0x04u            /**< sonar.video.shadows */
#define SL_RENDER_FEATURE_MSAA 0x08u               /**< sonar.video.msaa: more than one sample a pixel */
#define SL_RENDER_FEATURE_POST 0x10u               /**< sonar.video.antialiasing, upscale, sharpen and sharpness */
#define SL_RENDER_FEATURE_BLOOM 0x20u              /**< sonar.video.bloom */
#define SL_RENDER_FEATURE_AMBIENT_OCCLUSION 0x40u  /**< sonar.video.ambient_occlusion */
#define SL_RENDER_FEATURE_DYNAMIC_RESOLUTION 0x80u /**< sonar.video.dynamic_resolution: GPU timing beside submits */
/** Morph targets (sl_mesh_desc.morph_target_count) drawn by their weights; without it, meshes as given. */
#define SL_RENDER_FEATURE_MORPH 0x100u
/** The scene of rays, which sonar.video.shadows's and sonar.video.reflections's rays trace: the sink can make it, on a
    build (SONAR_SDL3_RAYS) and GPU with ray queries, while SL_RENDER_RAY_SCENE asks for it or rays are the chosen
    shadows or reflections, from the next frame after they are chosen. Without it each setting stays available, its
    rays choice is marked unavailable (sl_settings_set_choice_available) with why, and chosen, medium shadow maps are
    drawn, or the screen reflected, in its place. */
#define SL_RENDER_FEATURE_RAYS 0x200u
/** @} */
/** The running sink's SL_RENDER_FEATURE_* bits: 0 on the null sink and while stopped. Any thread. */
SL_API uint32_t sl_render_get_features(void);

/** A port's tuning of the effects for its game: each field 0 for its default. */
typedef struct sl_effects_tuning {
    uint32_t struct_size SL_SIZE_INIT(sl_effects_tuning); /**< in C: SL_SIZE(sl_effects_tuning) */
    /** Bloom's threshold: a pixel glows by what its largest channel has over this, and one at it or under it not at
        all; 0.8; 0 to 1. */
    float bloom_threshold;
    /** How softly the glow starts over the threshold: a pixel `e` over it gives `e * e / (e + knee)`, nearly
        `e - knee` far over it; 0.1; 0 to 1. */
    float bloom_knee;
    float bloom_subtle;       /**< sonar.video.bloom subtle's strength; 2; 0 to 8 */
    float bloom_strong;       /**< strong's; 4; 0 to 8 */
    float occlusion_radius;   /**< the radius, as a share of the scene view's height; 0.04; 0 to 0.25 */
    float occlusion_strength; /**< 1; 0 to 4 */
    float occlusion_fade;     /**< where the fade starts, as a share of the far distance; 0.5; 0 to 1 */
    float bloom_faint;        /**< faint's, the least; 1; 0 to 8 */
    /** How much of its color the key light's shadow takes from a draw whose material lights no channel, a prelit one
        (sonar.video.shadows; SL_DRAW_RECEIVES_SHADOWS): 0 to 1; 0, the default, the key light's share of the light of
        the lit draws it lights (sl_render_set_shadows). A tuning of the size before this field takes the default. */
    float shadow_prelit;
    /** How much of the mirror a reflective draw takes, times Fresnel's share (sonar.video.reflections;
        SL_DRAW_REFLECTIVE): 1; 0 to 2. A tuning of the size before this field takes 1. */
    float reflection_strength;
} sl_effects_tuning;
/** Tunes the effects from the next sl_render_present: NULL for every default. The port's, so also while the target
    follows a window, whose settings choose the effects but not their tuning. SL_ERROR_INVALID_ARGUMENT for a field
    that is not finite or is outside its range; SL_ERROR_UNSUPPORTED on the null sink; SL_ERROR_NOT_INITIALIZED while
    stopped. Main thread. */
SL_API sl_result sl_render_set_effects_tuning(const sl_effects_tuning* tuning);

/** Writes the GPU sink's pipeline list (sl_render_desc::pipeline_cache) now, and its pipeline cache beside it, each
    where it changed since it was read or last written. The sink writes both itself, once a scene's pipelines are made
    and at sl_render_shutdown: this call is for a program that ends without that, as one ending with _Exit, and for a
    point the game knows is quiet. The pipeline cache holds the driver's compiled pipelines, so that the next start on
    the same GPU and driver compiles none of them again: a file beside the list, named as it is with the extension
    ".slpd" (docs/file-formats.md), kept where the build and backend have one (SDL built with sonarlib's patches, on
    Vulkan). It blocks while it writes, and holds off the making of pipelines meanwhile. SL_OK when both are written
    or unchanged, on the null sink and with no list; SL_ERROR_IO when a write failed, logged once a run;
    SL_ERROR_NOT_INITIALIZED while stopped. Any thread, outside the renderer's other calls on it. */
SL_API sl_result sl_render_save_pipelines(void);

SL_EXTERN_C_END

#endif
