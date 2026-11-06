/* Frame captures (rendering.md, Captures): a submitted frame flattened into its draws' triangles in clip space, with
   the colors and texture coordinates each draw's combiner reads, after lighting and the coordinate generators, and
   each draw's material, values and textures by description and content. A capture depends only on what was
   recorded, not on the sink, so two recorders that draw the same thing in different ways give equal captures, and
   two captures compare triangle by triangle (validation.md, Differential tests).

   Captures are built only with SL_RENDER_CAPTURE_FRAMES (render.h): at each sl_frame_submit, on the game thread.
   Without it, sl_capture_take gives NULL, and labels are kept but go nowhere. */
#ifndef SONAR_RENDER_CAPTURE_H
#define SONAR_RENDER_CAPTURE_H

#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/* Labels the draws recorded after it in frame, until the next label: a recorder's own value, such as the address
   of the command that made them, for captures to report. Each frame starts at 0. Instances' draws take the label
   current at sl_frame_instance. Sinks and the frame hash ignore labels. A NULL frame or one not being recorded is
   ignored, counted as other frame calls count a refused call. Game thread. */
SL_API void sl_frame_label(sl_frame* frame, uint64_t label);

/* A vertex as the combiner reads it. */
typedef struct sl_capture_vertex {
    float clip[4];        /* position in clip space, its z moved by the material's depth offset times w */
    float normal[3];      /* in view space, unit length; 0 where the draw has no normals */
    uint8_t color[2][4];  /* rasterized colors 0 and 1, RGBA8 */
    float texcoord[8][2]; /* texture coordinates 0 to 7, divided by q */
} sl_capture_vertex;

/* A texture by content. */
typedef struct sl_capture_texture {
    uint64_t hash; /* its content (below); 0: a copy target, or no texture */
    uint32_t width, height, levels;
    uint32_t flags; /* SL_TEXTURE_* */
} sl_capture_texture;

/* A draw by description. material.combiner points to combiner, or is NULL for the fixed function, and
   material.debug_name is NULL. What no sink reads is left out: material.flags without SL_MATERIAL_UNLIT, the
   combiner's alpha_ref[i] zeroed where alpha_comp[i] is SL_COMPARE_ALWAYS or SL_COMPARE_NEVER, and in params every
   fog_ value zeroed when the combiner's fog is SL_FOG_NONE and depth_bias zeroed without a depth texture. The
   material's depth_offset is folded into the positions and zeroed here
   (rendering.md, Captures). */
typedef struct sl_capture_draw {
    uint32_t draw;  /* the frame's draw, counted in record order with instances' draws among them */
    uint32_t view;  /* index into sl_capture.views */
    uint64_t label; /* sl_frame_label's */
    sl_primitive primitive;
    uint32_t normals; /* 1: the mesh has normals */
    sl_material_desc material;
    sl_combiner_desc combiner;
    sl_combiner_params params;
    sl_vec4 color;
    uint32_t texture_count;
    sl_capture_texture textures[SL_DRAW_MAX_TEXTURES];
    sl_sampler_desc samplers[SL_DRAW_MAX_TEXTURES];
} sl_capture_draw;

/* One triangle, line or point of a draw, in the order the draw's range gives them. */
typedef struct sl_capture_triangle {
    uint32_t draw;         /* index into sl_capture.draws */
    uint32_t vertex_count; /* 3; 2 for a line; 1 for a point */
    sl_capture_vertex v[3];
} sl_capture_triangle;

typedef struct sl_capture {
    uint64_t serial; /* the frame's */
    const sl_view_desc* views;
    uint32_t view_count;
    const sl_capture_draw* draws;
    uint32_t draw_count;
    const sl_capture_triangle* triangles;
    uint32_t triangle_count;
    uint32_t skipped; /* draws left out: particle sets, and draws the sink's checks refused */
    uint32_t copies;  /* the frame's copies, which are not captured */
} sl_capture;

/* The capture of the last frame submitted, or NULL: without SL_RENDER_CAPTURE_FRAMES, before the first submit,
   when it was taken already, or when out of memory. The caller owns it. A capture not taken is freed at the
   next submit. Game thread. */
SL_API sl_capture* sl_capture_take(void);
/* Frees a capture. NULL is ignored. Any thread. */
SL_API void sl_capture_free(sl_capture* capture);

#define SL_CAPTURE_IGNORE_VIEWS 0x1u    /* the target, viewport and scissor of a triangle's view */
#define SL_CAPTURE_IGNORE_MATERIAL 0x2u /* the material and combiner */
#define SL_CAPTURE_IGNORE_PARAMS 0x4u   /* the combiner parameters */
#define SL_CAPTURE_IGNORE_TEXTURES 0x8u /* the textures and samplers */
#define SL_CAPTURE_IGNORE_COLORS 0x10u  /* the vertex colors and the draw color */
#define SL_CAPTURE_IGNORE_TEXCOORDS 0x20u
#define SL_CAPTURE_IGNORE_NORMALS 0x40u

typedef struct sl_capture_tolerance {
    float clip;      /* per component, times the larger of 1 and |w| of a's vertex */
    float normal;    /* per component */
    uint32_t color;  /* per channel */
    float texcoord;  /* per component */
    uint32_t ignore; /* SL_CAPTURE_IGNORE_* */
} sl_capture_tolerance;

typedef enum sl_capture_field {
    SL_CAPTURE_SAME = 0,
    SL_CAPTURE_COUNT = 1,     /* one capture ends: triangle is the shorter's count */
    SL_CAPTURE_PRIMITIVE = 2, /* the primitive or vertex count */
    SL_CAPTURE_VIEW = 3,
    SL_CAPTURE_MATERIAL = 4,
    SL_CAPTURE_PARAMS = 5,
    SL_CAPTURE_DRAW_COLOR = 6,
    SL_CAPTURE_TEXTURE = 7, /* index: the slot */
    SL_CAPTURE_SAMPLER = 8, /* index: the slot */
    SL_CAPTURE_POSITION = 9,
    SL_CAPTURE_NORMAL = 10,
    SL_CAPTURE_COLOR = 11,   /* index: color 0 or 1 */
    SL_CAPTURE_TEXCOORD = 12 /* index: the set */
} sl_capture_field;

typedef struct sl_capture_difference {
    sl_capture_field field;
    uint32_t triangle; /* the same index in both */
    uint32_t vertex;   /* 0 to 2, in a's order; 0 for the fields before POSITION */
    uint32_t index;    /* as the field says; 0 otherwise */
    uint32_t draw[2];  /* a's and b's sl_capture.draws index, UINT32_MAX past the end */
} sl_capture_difference;

/* Compares two captures' triangles in order: 1 when every triangle agrees within tolerance, else 0 with the first
   difference in difference, when it is not NULL (zeroed on 1). NULL tolerance: the defaults. Two NULL captures
   agree; one NULL and one not differ at COUNT. Any thread. */
SL_API int sl_capture_compare(const sl_capture* a, const sl_capture* b, const sl_capture_tolerance* tolerance,
                              sl_capture_difference* difference);

SL_EXTERN_C_END

#endif
