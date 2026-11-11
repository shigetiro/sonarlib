/* The transitional GX front end (porting-model.md; decisions.md D20): GX command streams in, native frames out.

   A front end keeps the GX state a stream builds up: the BP and XF registers, XF memory's matrices and the vertex
   state. It gathers a frame's draws into meshes of its own, one per kind of primitive, and records them into a
   native frame on request. Each draw keeps its position matrix as its transform when every vertex shares one;
   otherwise its positions are transformed on the CPU and it draws untransformed. Lines and points are drawn as
   triangles, expanded on the CPU in view space as Dolphin expands them: a line by half its width (BP 0x22) each
   side, across when it is taller on screen than wide and up and down otherwise, a point to a square of its size,
   and the coordinates that take GX's line and point offsets (BP 0x30 to 0x3F) offset on the line's right or lower
   side and the square's right and lower corners. A width or size of 0 draws nothing. Each change of projection,
   viewport or scissor starts a view, so a frame needs as many views as it makes changes. Consecutive draws with
   the same view, transform, material, textures and combiner parameters merge into one. Draws that change nothing on
   screen are dropped: those that write no color, cull every triangle, never pass the depth test, or fall outside an
   empty viewport or scissor, and lines and points of width or size 0.

   Materials are core's classic materials (rendering.md, Materials): blending, culling and the depth test come from
   the registers, and the fragment's color, alpha test and fog from the TEV stages, the alpha compare and the fog
   registers, copied into a combiner (sl_gxf_material), with the registers' starting values, konst colors and fog
   values as each draw's combiner parameters.
   The rasterized colors are the two lighting channels, lit on the CPU (sl_gxf_channel_color), or the vertex's color
   without a channel. Each texture map a stage reads is bound as a native texture in the slot of its number, sampled
   at the stage's texture coordinates, generated on the CPU (sl_gxf_texcoord); a map whose texture is not found leaves
   its slot empty, which reads white. Textures are made once per content: their texels and palette are hashed, and a
   texture no draw binds for 30 frames (sl_gxf_records) is released. The stages' indirect lookups go to the combiner,
   their maps bound with the rest, and each coordinate spans the texels its SU scale gives (BP 0x30 to 0x3F). An EFB
   copy to a texture (BP 0x52) is a copy of its view's target (sl_frame_copy) after the draws before it, and the draws
   after it start a view. Its texture is one per address and size; a map at that address, of that size and in the format
   its copy is read as, binds it rather than memory's texels there, which nothing tells the front end were rewritten. It
   is released as textures are. Copies to the XFB are left to record.

   A front end records each frame's draws with one sl_gxf_record, or shares the frame with other recorders, such as
   a port's kit: its first record is sl_gxf_record, which clears, and each later one sl_gxf_record_more, which adds
   the draws gathered since after what the others recorded in between. On a display wider than the frame
   (sl_render_set_aspect) the clear reaches the display's edges, and the views of the gathered draws stay in the
   middle, their anchors centered.

   Only ports with listed seam files and sonarlib's tests link this library (architecture.md rule 5). A front end is
   used from one thread at a time; it calls the render module, so it takes the render module's game thread role
   (rendering.md, Threads). */
#ifndef SONAR_GX_FRONTEND_H
#define SONAR_GX_FRONTEND_H

#include <sonar/base/config.h>
#include <sonar/gx/dff.h>
#include <sonar/gx/display_list.h>
#include <sonar/gx/material.h>
#include <sonar/gx/texture.h>
#include <sonar/render.h>

SL_EXTERN_C_BEGIN

/* XF memory: 4096 words of matrices and lights, below the XF registers. */
#define SL_GXF_XF_MEMORY_WORDS 4096u
/* Texture memory, as Dolphin keeps it: textures are preloaded into it, and palettes loaded. */
#define SL_GXF_TMEM_BYTES 0x100000u

typedef struct sl_gxf sl_gxf;

/* A frame's first record (sl_gxf_record) adds no clear: another recorder clears the frame, such as a port's kit. */
#define SL_GXF_NO_CLEAR 0x1u

typedef struct sl_gxf_desc {
    /* GameCube memory, for the stream's arrays, indexed loads and textures; as sl_gx_dl_callbacks.memory. The bytes
       it returns stay valid until sl_gxf_commands returns: a texture's levels are read together. */
    void* user;
    const void* (*memory)(void* user, uint32_t address, size_t size);
    uint32_t max_vertices; /* one decoded draw's; 0: 65535, the most a GX draw holds */
    uint32_t flags;        /* SL_GXF_*; 0 for none */
} sl_gxf_desc;

/* A front end with every register 0 and no BP mask, or NULL when out of memory. */
SL_API sl_gxf* sl_gxf_create(const sl_gxf_desc* desc);
/* Releases the meshes, materials and textures it made. NULL is ignored. */
SL_API void sl_gxf_destroy(sl_gxf* gxf);

/* Replaces the GX state: the registers, the vertex state and XF memory (SL_GXF_XF_MEMORY_WORDS words, or NULL
   for zeros). Draws gathered so far stay. */
SL_API void sl_gxf_set_state(sl_gxf* gxf, const sl_gx_register_state* registers, const sl_gx_vertex_state* vertex,
                             const uint32_t* xf_memory);
/* Gives the GX state: the registers, the vertex state and XF memory (SL_GXF_XF_MEMORY_WORDS words), each where its
   pointer is not NULL. With sl_gxf_set_state, it copies one front end's state into another. Texture memory and the
   draws gathered are not part of it. A NULL gxf leaves the outputs as they are. */
SL_API void sl_gxf_get_state(const sl_gxf* gxf, sl_gx_register_state* registers, sl_gx_vertex_state* vertex,
                             uint32_t* xf_memory);
/* The state a FIFO log's recording started from, as Dolphin's FIFO player loads it, texture memory included. */
SL_API void sl_gxf_load_dff_state(sl_gxf* gxf, const sl_gx_dff* dff);

/* Texture memory, SL_GXF_TMEM_BYTES of it, or NULL for a NULL front end. It starts zeroed; each preload (BP 0x63)
   and palette load (BP 0x65) copies from memory into it, and loading a FIFO log's state replaces it. Valid until
   destroy. */
SL_API const uint8_t* sl_gxf_tmem(const sl_gxf* gxf);

/* Level level of texture map texmap, 0 to 7, as the BP registers set it up, ready for the texture decoders: its
   texels from memory, through the desc's callback or a FIFO log's memory, or from texture memory when preloaded,
   and a CI format's palette from texture memory. Memory holds the levels one after another; texture memory
   alternates them between its even and odd banks. Of a preloaded RGBA8 texture, whose tiles are split between the
   banks, only the first level is found. 0, with a zeroed out, for a level past the map's, a format the decoders
   do not know, or texels or a palette out of reach. Valid until the next call or the next GX commands. */
SL_API int sl_gxf_texture(sl_gxf* gxf, uint32_t texmap, uint32_t level, sl_gx_texture* out);

/* Decodes size bytes of GX commands, updating the state and gathering their draws. error_offset as for
   sl_gx_dl_decode; SL_GX_DL_TOO_MANY_VERTICES past max_vertices, SL_GX_DL_STOPPED when out of memory or when a
   FIFO stream's CALL_DL names a display list out of memory's reach or that fails to decode. Opcodes GX does not
   define are skipped, as Dolphin skips them. */
SL_API sl_gx_dl_result sl_gxf_commands(sl_gxf* gxf, const void* commands, size_t size, size_t* error_offset);

/* Plays a FIFO log's frame through the front end, as sl_gx_dff_play plays it: each memory update writes to memory
   before the byte it names, and the frame's arrays and called display lists read from memory instead of through
   the desc's callback. error_offset and the results as for sl_gx_dff_play and sl_gxf_commands. Load the log's
   starting state (sl_gxf_load_dff_state) before its first frame. */
SL_API sl_gx_dl_result sl_gxf_dff_frame(sl_gxf* gxf, const sl_gx_dff* dff, const sl_gx_dff_frame* frame,
                                        sl_gx_dff_memory* memory, size_t* error_offset);

/* Records the gathered draws into frame and starts gathering the next frame. It first adds the frame's clear, a
   view of its own before the gathered draws' views: the whole display, with no viewport and no scissor,
   SL_ANCHOR_STRETCH, an identity camera and projection and no draws, which clears color and depth to the EFB
   copy's clear values, as the copy clears the rectangle it reads whatever the viewport and scissor. The views
   after it clear nothing. With nothing gathered it is the only view added, so a frame whose draws are all another
   recorder's is cleared. With SL_GXF_NO_CLEAR in the desc's flags no clear is added, and with nothing gathered
   nothing is. The meshes of the frame recorded before are released, so make it each frame's first record. Each call
   is a frame by which textures age.
   SL_ERROR_NOT_FOUND when the render module refused a mesh, material, view, transform or draw: what it took is
   recorded. SL_ERROR_INVALID_ARGUMENT for a NULL gxf or frame. */
SL_API sl_result sl_gxf_record(sl_gxf* gxf, sl_frame* frame);

/* Records the draws gathered since the last record into frame, after what has been recorded into it so far, as
   sl_gxf_record does, except that no clear is added and the meshes of this frame's earlier records are kept: all
   are released at the next sl_gxf_record. For a front end that shares a frame with other recorders, such as a
   port's kit; call it only after an sl_gxf_record into the same frame. Adds nothing when nothing was gathered.
   SL_ERROR_NOT_FOUND as for sl_gxf_record; SL_ERROR_INVALID_ARGUMENT for a NULL gxf or frame. */
SL_API sl_result sl_gxf_record_more(sl_gxf* gxf, sl_frame* frame);

/* The native material a front end draws a GX material's draws of a primitive with: blending, culling (triangles only,
   with front and back swapped: GX's front faces wind clockwise on screen, core's counter-clockwise), the depth test and
   write, the color and alpha writes, and the alpha cutoff of an alpha test one GEQUAL or GREATER comparison decides.
   Blending and subtraction are SL_BLEND_CUSTOM equations, as Dolphin maps them: a source factor's COLOR is the
   destination's color, a destination factor's the source's, alpha reads alpha in their place, and a target without
   alpha (any pixel format but RGBA6) reads its alpha as 1 and is not written alpha. Destination alpha blends alpha by
   ONE and ZERO; the combiner writes its constant. A logic op is approximated by blending as Dolphin approximates it
   without logic ops, its combiner writing 0, 255 or its value inverted where the op needs no destination, and NOOP
   writes destination alpha alone; a depth function other than NEVER and ALWAYS passes the nearer fragment. combiner,
   when not NULL, receives the material's stages, swap tables, alpha test and fog, each field as GX numbers it, and an
   RGBA6 EFB's 6-bit output, dither and destination alpha, a logic op's write, the z texture (a reserved op or format
   leaves it off) and the early depth test where a z texture or an alpha test comes after it, with a stage's texture map
   as its texture slot, an alpha test that keeps every alpha off and fog functions 1 and 3 linear, and out->combiner
   points to it, with no alpha cutoff; NULL leaves out->combiner NULL and the cutoff in place. 0, with a zeroed out and
   combiner, when the draws change nothing on screen: no color, alpha or depth written (ZERO and ONE blending writes no
   color, nor alpha without destination alpha), every triangle culled, or a depth test that never passes. */
SL_API int sl_gxf_material(const sl_gx_material* material, sl_gx_primitive primitive, sl_material_desc* out,
                           sl_combiner_desc* combiner);

/* A gathered vertex: its position (in view space when its draw is transformed on the CPU), the colors of lighting
   channels 0 and 1 its stages rasterize, and the texture coordinates its stages read textures at
   (sl_gxf_texcoord); coordinates no stage reads are 0. */
typedef struct sl_gxf_vertex {
    float position[3];
    uint8_t color[2][4];
    float uv[8][2];
} sl_gxf_vertex;

/* The native sampler for a texture map: its wrap modes (3 repeats), its filters, the nearer level or a blend of two
   between levels as its MIP filter picks, and its LOD range and bias. Zeroed for a NULL texmap. */
SL_API void sl_gxf_sampler(const sl_gx_texmap* texmap, sl_sampler_desc* out);

/* The vertices of the last record, by sl_gxf_record or sl_gxf_record_more, for tests and tools; valid until the
   next record or destroy. A record_more that added nothing leaves them as they were. */
SL_API uint32_t sl_gxf_recorded_vertices(const sl_gxf* gxf, const sl_gxf_vertex** vertices);

/* The native projection for the XF projection registers (XF 0x1020 to 0x1026): GX's depth, from -w at the near
   plane to 0 at the far one, moved to core's 0 to w, and y negated when the viewport is flipped. */
SL_API sl_mat44 sl_gxf_projection(const sl_gx_register_state* registers);
/* The native viewport for the XF viewport registers and the BP scissor offset, in EFB pixels; a flipped one is
   turned upright, and sl_gxf_projection flips y instead. */
SL_API sl_viewport sl_gxf_viewport(const sl_gx_register_state* registers);
/* The native scissor for the BP scissor registers and offset. An empty one has width 0, which core reads as no
   scissor: the front end drops the draws it would clip away. */
SL_API sl_rect sl_gxf_scissor(const sl_gx_register_state* registers);

/* A vertex's texture coordinate texcoord, 0 to 7, as the XF unit generates it and the rasterizer divides it: 0 to
   1 across the texture. A regular generator's source row times its texture matrix in xf_memory
   (SL_GXF_XF_MEMORY_WORDS words) at the vertex's texture matrix index, then, when the material turns dual
   texturing on, the post-transform matrix; a projected one is divided by q unless q is 0. An emboss generator
   gives its source's coordinate without the light's offset, and a color generator its channel's red and green as
   sl_gxf_channel_color lights them with params, or the vertex's color without params or without the channel.
   (0, 0) for a generator past the material's count. */
SL_API void sl_gxf_texcoord(const sl_gx_material* material, const sl_gx_material_params* params,
                            const uint32_t* xf_memory, const sl_gx_vertex* vertex, uint32_t texcoord, float out[2]);

/* Lighting channel channel's color and alpha, 0 or 1 (COLOR0 and ALPHA0, or COLOR1 and ALPHA1), for a vertex, as
   Dolphin's software renderer lights it: the material color from the vertex's color channel or the material
   register; lit, scaled by the ambient color plus each of the channel's lights in xf_memory (SL_GXF_XF_MEMORY_WORDS
   words), clamped to 0 to 255. Lights are lit in view space: the position through its position matrix, the normal
   through the normal matrix of the same index, normalized. Zeros for a NULL argument or a channel past 1. */
SL_API void sl_gxf_channel_color(const sl_gx_material* material, const sl_gx_material_params* params,
                                 const uint32_t* xf_memory, const sl_gx_vertex* vertex, uint32_t channel,
                                 uint8_t out[4]);

SL_EXTERN_C_END

#endif
