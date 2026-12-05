# Rendering

The render module, `sonar/render.h`, is sonarlib's renderer. Each tick the game thread records a frame: views,
transforms, lights and draws of meshes, materials and textures made earlier. The main thread presents the two latest
frames blended at the moment the image is shown. This page is for whoever writes a port's seam files or a kit; the
headers under `sonar/render/` document each call and field. The settings are in [Video settings](video-settings.md),
and how frames blend in [Ticks, frames and interpolation](time-and-frames.md#interpolation).

## Seams, kits and the renderer

A port replaces the game's rendering where the game meets the hardware. A kit replaces the hardware-facing functions
of a middleware, such as emu64's display-list processor or JSystem's J2D ([Kits and formats](kits-and-formats.md)).
A seam file replaces a game file that calls GX directly and describes the same drawing to this module. After that,
nothing of GX runs.

A kit compiles its middleware's display lists, shapes and model trees into models, textures and materials once, and
each tick records instances of them. Lists the game builds while it runs are data, decoded with `formats/gx`, never
replayed as console commands. Each GX material becomes a classic material with shaders of its own.

## Fidelity tiers

| Tier | What it promises | In the renderer |
|---|---|---|
| Exact | The console's pixels | Classic materials computed in GX's 8-bit steps |
| Presentation | The game's picture, drawn for the host | Materials in floats, interpolation, render scale, widescreen, UI scale, antialiasing, the post chain |
| Liberty | A changed look the player asks for | Bloom, ambient occlusion, per-pixel lighting, made normals, added lights, shadows, reflections |

No tier changes what the game simulates or what a frame records. Exact and Presentation differ only in
`sonar.video.exact_materials`: in floats, colors move by a level or two and an alpha-tested edge by a pixel. Liberty
effects are off by default and in the `original` preset.

## The render module

### Starting it

Start the render module after `sl_init` and the window system, and before making windows, so the GPU device shares the
window system's video driver:

```c
sl_render_desc rd = {SL_SIZE(sl_render_desc)};
rd.sink = SL_RENDER_SINK_GPU;
rd.width = 640;                    /* the game's framebuffer, in logical pixels */
rd.height = 480;
rd.flags = SL_RENDER_HASH_FRAMES;  /* optional: hash every frame */
sl_result r = sl_render_init(&rd);
```

A zeroed field takes its documented default. `sl_render_shutdown` destroys every resource still alive; `sl_shutdown`
calls it too. The descriptor's render scale, aspect ratio, sample count and post chain hold only until a window bound
to the video settings has its first frame ([Binding a window](video-settings.md#binding-a-window)).

### Sinks and backends

`SL_RENDER_SINK_NULL`, the default, draws nothing: it checks each submitted frame's handles and structure, logs and
counts what is wrong, and can hash each frame, for tests and headless runs. `SL_RENDER_SINK_GPU` does the same and
draws each presented frame on SDL_GPU into the main target, which every window shows scaled to fit with black bars.
`SL_GPU_BACKEND_GL` returns `SL_ERROR_UNSUPPORTED`: there is no OpenGL backend yet.

`sl_render_get_features` gives the running sink's `SL_RENDER_FEATURE_*` bits; a setting that needs a missing one is
shown as unavailable ([Settings the GPU cannot honor](video-settings.md#settings-the-gpu-cannot-honor)).

### Threads

The game thread makes and releases resources and records frames: every call from `sl_mesh_create` to
`sl_frame_submit`. The main thread presents with `sl_render_present`. The two meet only when a frame is submitted, and
neither waits for the other. In callback mode one thread plays both roles
([Loop modes](time-and-frames.md#loop-modes)). A thread that makes several render calls while another may shut the
module down holds it with `sl_render_hold_begin` and `sl_render_hold_end`.

### Capacities

Every frame slot is allocated at `sl_render_init`, so recording allocates nothing in the usual case. The descriptor's
`max_*` fields set the limits. The lists draws refer to (transforms, textures, lights and morph weights) grow when a
frame needs more. Any other limit, once full, drops the call with `SL_ERROR_BUSY` or a zero handle, counts it in the
stats' `overflows`, and logs the first refusal with the field to raise.

## Recording a frame

A frame is the picture of one tick. The game thread begins it, adds views, transforms and draws in any order, and
submits it:

```c
sl_frame* frame = sl_frame_begin();

sl_view_desc vd = {SL_SIZE(sl_view_desc)};
vd.target = SL_TARGET_MAIN;
vd.camera.view = camera;            /* the game's view Mtx */
vd.camera.projection = projection;  /* see Views and targets */
vd.flags = SL_VIEW_CLEAR_COLOR | SL_VIEW_CLEAR_DEPTH;
vd.clear_depth = 1.0f;
vd.anchor = SL_ANCHOR_STRETCH;      /* a scene: it sees further on a wider display */
sl_view view = sl_frame_view(frame, &vd);

sl_owner_begin(frame, (uint64_t)(uintptr_t)actor);
sl_xform xf = sl_xform_set(frame, 0, &actor_world, 0);  /* id 0 in an owner: SL_ID(actor, 0) */
sl_owner_end(frame);

sl_draw_desc dd = {SL_SIZE(sl_draw_desc)};
dd.mesh = actor_mesh;
dd.material = actor_material;
dd.xforms = &xf;
dd.xform_count = 1;
dd.color = (sl_vec4){1.0f, 1.0f, 1.0f, 1.0f};
sl_frame_draw(frame, view, &dd);

sl_frame_submit(frame);  /* the frame pointer is invalid afterwards */
```

Once an image, the main thread calls `sl_render_present(alpha)`, which blends the two latest frames at alpha and draws
the result. In callback mode the loop's present callback calls it; in game-thread mode the main loop calls it between
`sl_window_frame_begin` and `sl_window_present`, with the alpha from `sl_window_alpha`. It returns
`SL_ERROR_NOT_FOUND` until the first frame is submitted.

### Views and targets

A view is a camera, a viewport and a scissor on a target. Its draws are drawn in the order recorded, and its copies
run after them.

- `SL_TARGET_MAIN` is the main target, drawn at the render scale. `SL_TARGET_LAYER` is the 2D layer
  ([The 2D layer](#the-2d-layer)).
- The camera's view matrix is an `sl_mat34` in the GameCube `Mtx` layout and its projection an `sl_mat44` laid out as
  `Mtx44`. Clip space has y up and depth from 0 near to w far. GX's depth runs from -w to 0, so a port adds the
  projection's row 3 to its row 2 first; `sl_gx_projection_to_core` does this from what the game hands
  `GXSetProjection`.
- Viewports and scissors are in logical pixels from the top-left corner, as GX's are. A zero-sized viewport is the
  whole target; a scissor of zero width is none.
- The clear flags clear inside the viewport and scissor before the view's draws. Set `clear_depth` to 1 for an
  ordinary clear: 0 clears to the near plane. Each present starts from a black target at far depth.
- A view's `id` pairs it with the previous frame's view so the camera blends. With 0, it pairs with the view at the
  same place among the frame's views. A port whose views come and go gives them ids, or numbers each kind of view with
  `sl_view_ids_begin` and `sl_view_ids_next`.

### Transforms and identity

`sl_xform_set(frame, id, world, flags)` records a world matrix and returns a handle for draws. The 64-bit id pairs it
with the same transform in the previous frame so the presenter can blend them. Inside `sl_owner_begin` and
`sl_owner_end`, an id of 0 takes `SL_ID(owner, n)`, counting the owner's transforms from 0; outside any owner it gives
none, and the transform never blends. `sl_owner_begin_keyed` and `sl_owner_id` serve an object the game walks more
than once a frame. `SL_XFORM_LERP` blends a matrix element by element, for shears and texture matrices, and
`SL_XFORM_SNAP` shows this frame's matrix unblended.

`sl_xform_set_joint` records a joint that blends relative to its root, so a limb follows a fast turn of the body.
`sl_xform_set_normal` sets GX's normal matrix for lighting. `sl_xform_set_phase` gives the frame and length of the
looping motion that posed a transform, so its wrap never blends backward
([Looping motions](time-and-frames.md#looping-motions)).

Wrong identity is the usual cause of smeared or flying objects. Read [Identity](time-and-frames.md#identity) and
[Snapping](time-and-frames.md#snapping) before writing a seam: a camera cut needs `sl_view_snap`, a scene load
`sl_frame_snap_all`, and a destroyed object `sl_owner_forget` or `sl_owner_retire`.

### Draws

`sl_frame_draw(frame, view, &desc)` draws a range of a mesh in a material, with one transform for a rigid mesh or one
for each joint of a skinned mesh, up to `SL_DRAW_MAX_TEXTURES` textures (an empty slot reads as white), and a color.
Without a combiner the fragment is the vertex color times `color`, times texture 0 where bound. A combiner material
reads the draw's `combiner_params`, `texture_xforms` and `lights` ([Classic materials](#classic-materials)). `cls` and
the `SL_DRAW_*` flags tell the enhancements what the draw is
([Draw classes and rule files](#draw-classes-and-rule-files)).

Mark opaque draws that test and write depth `SL_DRAW_ORDER_INDEPENDENT`: the GPU sink draws a run of them that differ
only in their transforms as instances of one draw. The arrays a draw names are copied. A draw with a bad handle or
range is logged, counted in the stats' `problems` and skipped.

### Lights

`sl_frame_light` adds a light, GX's `GXLightObj`. A transform of the frame places it and points it along its z axis,
so it blends, snaps and cuts as that transform does. A draw names up to `SL_COMBINER_MAX_LIGHTS` lights in `lights`,
and its material's lighting channels pick from them.

### Models and instances

A model is meshes and sections made once with `sl_model_create`, one section per draw: how a kit draws what it
compiled, one call for a whole model. `sl_frame_instance` records one draw per
section, and an `sl_instance_section` array can skip a section for that instance or give it its own material, color,
values, textures or lights. An instance's `id` pairs each of its draws with the previous frame's draw of the same
instance and section, whatever order instances are recorded in.

### Frame meshes and particles

Geometry the game writes every tick, such as trails, weather or debug lines, goes into the frame instead of a mesh.
`sl_frame_mesh(frame, id, &desc)` copies the vertices and indices for this frame only and blends them with the
previous frame's mesh of the same id and layout. `sl_frame_particles` adds camera-facing quads, each `sl_particle`
blended with the one of the same id in the previous frame's set.

### Checks and hashes

With `SL_RENDER_HASH_FRAMES`, `sl_render_frame_hash` gives the hash of the frame submitted last, the same on every
host and at every render scale. Owners given as integers keep it stable from run to run; pointer owners do not.
`sl_render_get_stats` counts frames, problems, overflows and what the GPU sink did.

## Resources

Resources are made and released on the game thread. A create call returns a zero handle on failure and copies what it
reads. A release takes effect for frames recorded after it; the resource is destroyed once no queued or presented
frame refers to it.

### Meshes

`sl_mesh_create` takes vertices described by attributes, each a semantic, a format and an offset, with optional 16-
or 32-bit indices, as triangles, lines or points. The semantics are GX's: position, normal, two colors, eight texture
coordinates, binormal and tangent. Lines and points are one pixel of the main target wide at any render scale; a port
that needs GX's line widths draws triangles.

A skinned mesh names each vertex's joint (`SL_VERTEX_JOINTS`), and with `SL_VERTEX_WEIGHTS` blends up to four of the
draw's transforms. As a game's skinning code does, it blends the transformed points, not the matrices, and uses the
weights as given. A mesh may instead carry terms (`sl_mesh_term`): each vertex sums any number of transforms, each
with its own point and normal, as a game's vertex cache sums the writes of several bones to one entry.

#### Morph targets

A mesh may carry up to `SL_MESH_MAX_MORPH_TARGETS` morph targets: a position delta for every vertex (or term), and
optionally a normal delta. A draw gives the weights in `morph_weights`, or an instance gives them for all its draws.
The deltas are applied before skinning. Weights do not blend between frames. A sink without
`SL_RENDER_FEATURE_MORPH` draws meshes as given.

### Textures, samplers and materials

`sl_texture_create` takes a 2D texture up to 16384 texels a side, every level packed after the largest. The formats
`SL_TEXTURE_RGBA8`, `R8`, `RG8` and `RGB565` match the outputs of the GX texture decoders; BC1, BC2, BC3 and BC7 are
accepted too. A sampler is not an object: each texture binding carries an `sl_sampler_desc`.

`sl_material_create` takes the state a draw needs besides its textures and values: blend mode (`SL_BLEND_CUSTOM` for
any equation, GX's subtract included), cull mode, depth test and write, color and alpha writes, an alpha cutoff, and
an optional combiner. Front faces wind counter-clockwise in clip space with y up. A kit whose middleware builds
materials while it runs uses an `sl_material_cache`: `sl_material_cache_get` makes one material for each distinct
description, and `sl_material_cache_advance`, called once a frame, releases those unused for 30 frames.

## Classic materials

A classic material is a combiner: GX's TEV, with its coordinate generators, lighting channels, indirect lookups,
alpha test, fog and pixel-engine state, as data in `sl_combiner_desc` (`sonar/render/combiner.h`). Every value is
numbered as the GX API numbers it, with `SL_` in place of `GX_`: `SL_CC_CPREV` is `GX_CC_CPREV`. A seam fills it from
the GX calls of the code it replaces, once for each material; a kit fills it from its middleware's data.

### From GX calls to a combiner

| GX | `sl_combiner_desc` or the draw |
|---|---|
| `GXSetNumTevStages` | `stage_count`, 1 to 16 |
| `GXSetTevColorIn`, `GXSetTevAlphaIn` | each stage's `color` and `alpha` units: `a`, `b`, `c` and `d` |
| `GXSetTevColorOp`, `GXSetTevAlphaOp` | the unit's `op`, `bias`, `scale`, `clamp` and `dest` |
| `GXSetTevOrder` | the stage's `texture`, `texcoord` and `channel` |
| `GXSetTevKColorSel`, `GXSetTevKAlphaSel` | the stage's `konst_color` and `konst_alpha` |
| `GXSetTevSwapMode`, `GXSetTevSwapModeTable` | the stage's `ras_swap` and `tex_swap`; the combiner's `swap` |
| `GXSetTevIndirect` | the stage's `indirect` |
| `GXSetNumIndStages`, `GXSetIndTexOrder`, `GXSetIndTexCoordScale` | `indirect_count` and `indirects` |
| `GXSetAlphaCompare` | `alpha_test`, `alpha_comp`, `alpha_ref` and `alpha_op` |
| `GXSetFog`, `GXSetFogRangeAdj` | `fog` and `fog_range`; the fog values in `sl_combiner_params` |
| `GXSetNumTexGens`, `GXSetTexCoordGen2` | `texgen_count` and `texgens`; the matrices in the draw's `texture_xforms` |
| `GXSetNumChans`, `GXSetChanCtrl` | `channel_count` and `lighting` |
| `GXSetZTexture` | `depth_texture` and `depth_format`; `depth_bias` in `sl_combiner_params` |
| `GXSetZCompLoc` | `early_depth` |
| `GXSetDstAlpha` | `constant_alpha` and `constant_alpha_value` |
| `GXSetPixelFmt`, `GXSetDither` | `output` |
| `GXSetBlendMode` logic ops | `write`; the blend itself is the material's `blend` |
| `GXSetTevColor`, `GXSetTevColorS10`, `GXSetTevKColor` | `registers` and `konst` in `sl_combiner_params` |
| `GXSetChanAmbColor`, `GXSetChanMatColor` | `ambient` and `material` in `sl_combiner_params` |
| `GXSetIndTexMtx` | `ind_matrix` and `ind_scale_exp` in `sl_combiner_params` |
| `GXSetTexCoordScaleManually` | `texcoord_size` in `sl_combiner_params` |
| `GXInitLightObj`, `GXLoadLightObjImm` | `sl_frame_light`, named in the draw's `lights` |

The combiner belongs to the material. The values GX sets per draw belong to the draw's `sl_combiner_params`, so one
material serves every draw that differs only in them. Don't make a material per draw.

A kit whose format has GX's indirect stages sets `SL_MATERIAL_INDIRECT_STATED` on materials whose combiner states
them. It changes nothing drawn, but lets the renderer tell water from its stages alone.

### How the GPU sink draws it

Each classic material compiles into a vertex and a fragment shader of its own that read, pass and sample only what
that material uses. The library writes their SPIR-V itself, and the driver compiles them in the background.

Until a material's own shaders are ready, a general shader draws it: one shader that runs any material's stages at
every pixel, in GX's integer steps. It also draws every material while `sonar.video.specialized_shaders` is off, and
on Direct3D 12 and Metal, where the library has no shader writer yet. It interprets TEV, which the library's design
is against, and is to be removed, so a port must not rely on it.

`sonar.video.exact_materials` chooses what the native shaders compute: on, GX's 8-bit steps, byte for byte what the
general shader draws; off, floats. With no window bound the module starts with exact materials on and the native
shaders off; tests turn them on with the calls in `sonar/dev/render.h`.

The GPU sink lists the pipelines a run made (`sl_render_desc.pipeline_cache`) and makes them again at the next start,
so later runs draw with native shaders from their first frames. A program that ends without `sl_render_shutdown`
calls `sl_render_save_pipelines` first.

### Lighting

A combiner's lighting channels light each vertex as GX does: ambient and material colors from the draw's values or the
vertex color, the draw's lights picked by bit, GX's diffuse and attenuation functions, in view space through the
draw's transform and normal matrix. Coordinate generators run per vertex too, emboss included. Particles are never lit.

### GX data in kits

A kit meets GX state as data: the display lists and register writes its middleware builds. The `formats/gx` module
decodes them and keeps no state of its own: `sl_gx_dl_decode` reads a display list, `sl_gx_material_decode` and
`sl_gx_material_params_decode` turn register state into a combiner and its per-draw values, `sl_gx_project`
projects a point as `GXProject` does for a seam that keeps the game's view in place of GX's state,
`sl_gx_light_spot` and `sl_gx_light_distance` give a light's attenuation as the SDK's light functions do,
`sl_gx_fog_compute`, `sl_gx_fog_range_table` and `sl_gx_fog_range_adjust` give the fog's registers as the SDK's fog
functions do, `sl_gx_texture_buffer_size` gives a texture's bytes as `GXGetTexBufferSize` does, and
`sl_gx_texture_cache_get` makes textures from GX texture data. [Kits and formats](kits-and-formats.md) describes the
module.

## Copies

GameCube games copy the framebuffer into textures for reflections, heat haze, blur, shadows and screen transitions.
`sl_frame_copy` records such a copy, as `GXCopyTex` makes one:

```c
sl_texture_desc td = {SL_SIZE(sl_texture_desc)};
td.width = 320;
td.height = 240;
td.format = SL_TEXTURE_RGBA8;           /* a copy target is RGBA8 of one level */
td.flags = SL_TEXTURE_COPY_TARGET;      /* data may be NULL: it starts at zero */
sl_texture blur = sl_texture_create(&td);

sl_copy_desc cd = {SL_SIZE(sl_copy_desc)};
cd.view = view;                         /* runs after this view's draws */
cd.source = (sl_rect){0, 0, 640, 480};  /* logical pixels */
cd.texture = blur;
cd.format = SL_COPY_RGB565;
cd.flags = SL_COPY_FLAG_HALF;           /* 2 x 2 box average */
sl_frame_copy(frame, &cd);
```

A view's copies run in the order added, after all its draws; a later draw, in this frame or a later one, samples the
texture. The copy converts as GX does: its formats, depth copies, halving, the vertical filter, gamma, and the clears
after the copy. Copies stay on the GPU and scale with the render scale. A frame whose copies no present would show is
still drawn so they run. Copies read only the main target.

### Reading pixels back

`sl_render_read_pixels` copies the main target, as the latest present left it, to memory as RGBA8 rows from the top,
and `sl_render_get_target_layout` says where the game's frame lies in it. The read waits for the GPU, so it is for
captures and tests. There are no depth or occlusion queries: a port whose game calls `GXPeekZ` handles that itself.

## Resolution, widescreen and the game's 2D

### Logical coordinates and the render scale

A port records views in logical coordinates: the console's framebuffer, `sl_render_desc.width` by `height`, such as
640 by 480. The GPU sink draws the main target at a whole number of pixels per logical pixel, or at a followed window's
own size. Viewports, scissors and copies stay in logical pixels, and the frame hash is the same at every scale
([How the picture follows the window](video-settings.md#how-the-picture-follows-the-window)).

### Widescreen and anchors

On a display wider than the game's frame, the main target gains logical columns, half on each side: 640 by 480 at 16:9
is 854 by 480. Each view's `anchor` says where it goes:

| Anchor | A view | A draw in a stretched view |
|---|---|---|
| `SL_ANCHOR_CENTER` (0) | At its logical size in the middle | As the widened projection shows it |
| `SL_ANCHOR_LEFT`, `SL_ANCHOR_RIGHT` | At its size against that edge | Against that edge of the widened viewport |
| `SL_ANCHOR_STRETCH` | Across the display, projection widened, vertical field of view kept | Stretched across it |

`SL_ANCHOR_TOP` or `SL_ANCHOR_BOTTOM` may be joined to a column with `|`; they name the row the UI scale holds still.

A scene, the camera's view of the world, is stretched and sees further at the sides. The game's menus, text and HUD
are flagged `SL_VIEW_2D`, placed by their anchor and scaled by the UI scale. An unmarked view is centered at its
logical size, with bars beside it. To clear the whole display, record a stretched view with no viewport, scissor or
draws, both clear flags and an identity camera.

### Marking views

The graphics kits mark their middleware's 2D themselves; a port marks only what only the game knows. For a middleware
that gives only a projection, a viewport and a scissor, `sl_view_default_anchor` stretches a perspective view spanning
the logical width and centers everything else, and `sl_anchor_of_rect` gives the anchor nearest a rectangle, so a status
in a corner keeps to the display's corner.

### The game's 2D and the UI scale

A view flagged `SL_VIEW_2D` is drawn at the UI scale (`sonar.video.ui_scale`, 50 to 150 percent) about the point its
anchor holds, such as the left edge for `SL_ANCHOR_LEFT`. The viewport and scissor move and scale while the projection
stays as given, so everything a view draws scales together. Above 100 only what is anchored at a corner grows: a
layout made for the frame's height has no room to grow elsewhere.

### A game's windows: the HUD and the menus

A menu must not grow over the HUD, and windows that touch must move together. `sl_panel_layout_run`
(`sonar/render/frame.h`) applies that rule. Each frame the port or kit gives it the game's windows as the game places
them, each marked as a menu's (`SL_PANEL_MENU`), the HUD's (`SL_PANEL_SHOWN`) or placed in the scene, such as a speech
balloon (`SL_PANEL_ALONE`). It returns the anchor, UI scale and offset for the views each window's draws open.

Windows that touch or nearly touch move and scale as one block. The HUD follows the display's rule and never moves.
The menus take one scale, from 100 up to the setting, the largest at which every block fits clear of the HUD. A port
doesn't set `sl_view_desc`'s `ui_scale`, `ui_offset_x` and `ui_offset_y` itself: the layout does.

### A view's edges

`SL_VIEW_EDGES`, with `SL_VIEW_2D`, marks a 2D view whose content reaches the frame's left or right edge, such as a
menu's full-width bars. On a wider display a vertex within one logical pixel of the frame's edge is drawn at the
display's edge, so the bar runs on to it; every other vertex is placed by the anchor as usual.

### The 2D layer

Views of `SL_TARGET_LAYER` draw over the main target in each window, at the window's resolution, after the post chain
and before the overlay. Their coordinates are the main target's logical pixels, so text drawn there stays sharp at any
render scale. The layer has no depth, its views clear color only, and nothing copies from it.

### Culling at the wider edges

A game culls what lies outside its own frame, so on a wider display objects at the new edges can be missing. A port
widens its cull for drawing only. `sl_render_get_widening` gives how much wider than the logical frame a stretched
view shows: 854 / 640 at 16:9, 1 with widescreen off or on the null sink. Where the game culls past a clip x over w of
1, the hook draws within the widening and hands game code its own result, since many games decide what is simulated
from the same check. As with [draw distance](#distance-and-detail), it changes only at `sl_window_frame_begin`.

What the game culls beside or behind the view can still light it or cast a shadow into it, and the added lights and
shadows come from what is drawn: a lamp or a tree that leaves the view would take its light or its shadow with it.
`sl_render_get_reach` gives, for a thing's bounding radius, how far outside the view its light can reach, in the
world's units, while the added lights are drawn. `sl_render_get_shadow_throw` gives where its shadow can fall while
shadows are drawn: along the way the key light's light travels, as far as it takes to fall the thing's diameter, with
the sky's spread beside it. The hook draws for drawing only a thing that gives light within the reach of the view, or
whose sphere swept along that way comes into it; past them a light gives nothing and a shadow falls outside the view,
so what is dropped there changes nothing shown. With shadows and added lights off both are 0, and the game's cull
stands. They change only at `sl_frame_begin`.

What the hook keeps only for its light or shadow, it records between `sl_frame_unseen(frame, 1)` and
`sl_frame_unseen(frame, 0)`. Its draws are unseen: the main pass, the mirror, the surface pass and captures leave them
out, so the view draws nothing more for them. They still cast into the shadow maps and block the sky's, give their
lights, bind the console's lights to the frame's, place the occlusion around characters and the ray scene, and, with
shadows off, an unseen draw costs the GPU nothing. Unseen draws batch apart from seen ones, a state's seen draws
first, and do not choose the mirror's plane or the key light's share.

What lies within a light's reach of the view but outside where its shadow can fall the hook may record between
`sl_frame_unseen_light(frame, 1)` and `sl_frame_unseen_light(frame, 0)`. Of it only the draws that may give light are
kept: those flagged `SL_DRAW_GIVES_LIGHT`, and those whose material adds and lights nothing, what the frame's lights are
found from. The rest is left out as though never recorded, so the hook need not know which parts of a thing glow. The
call returns how many such draws the frame has kept so far, so a hook that marks one thing at a time can learn which
things give no light and skip them in later frames.

## Distance and detail

A game hides what lies past a distance by its own code. `sonar.video.draw_distance` changes that for drawing only:
`game` keeps the game's distances, and `far_plane` draws what the game hid out to the view's far plane. The level of
detail, the fog and the far plane stay the game's.

The port supplies hooks at the functions where its game decides: a distance test, a fade by distance, a list of what is
near. `sl_render_get_draw_distance` gives the setting as a factor on the game's distances, 1 for the game's own and
`INFINITY` for the far plane; it changes only at the bound window's `sl_window_frame_begin`. A hook returns two results:
game code keeps the game's, because many games decide from the same test what updates or what an enemy sees, and
drawing takes the other.

This only works if the code that runs for the drawing result writes no state the simulation reads. A game's draw
function often writes its object's state, such as a "was seen" flag, a fade step or the random number state. A seam
can save that state before such a draw, restore it after, and run the game's draw again for the game's result with its
draws dropped. Check it with two deterministic runs of one input, with the setting and without: the port's state
hashes (`sonar/dev/state.h`) must match at every tick.

The texture detail settings `sonar.video.mipmaps`, `sonar.video.anisotropy` and `sonar.video.lod_bias` need nothing
from a port.

## Post-processing and upscaling

The GPU sink runs the main target through a post chain on its way to each window: antialiasing at the target's
resolution (SMAA), then scaling into the window's letterbox (bilinear, point, sharp bilinear, area, bicubic or FSR 1),
then sharpening (RCAS). The 2D layer and the overlay are drawn after it. A bound window sets the chain
([Edges and the post chain](video-settings.md#edges-and-the-post-chain)); without one, `sl_render_desc.post` gives it.
No stage is temporal: nothing reads a previous image or motion vectors.

## Enhancements

The Liberty tier's effects work for any game from what its frames already state: its views, materials, lights and
what each draw does from tick to tick, never from a list of a game's assets. Each is a video setting, off by default,
and none changes the frames or their hashes. A port marks its views and, where the defaults guess wrong, writes a rule
file.

### Bloom and ambient occlusion

Bloom is drawn once a present, before the first `SL_VIEW_2D` view after the scene. It applies within the scene view,
the last perspective view before that point that is neither 2D nor `SL_VIEW_OVER_SCENE`, so a kit that marks its 2D
views keeps the HUD out of it. Mark `SL_VIEW_OVER_SCENE` on views drawn over the finished scene, such as a lens flare
or a sprite the game projects itself. Draws classed as HUD in the scene's views are moved after the bloom too. Bloom
takes only what is over a threshold, so lamps and sparks glow and a light wall stays as it was.

Ambient occlusion has no screen pass, so it can't shimmer as the camera moves and costs the GPU almost nothing. The
still world's occlusion is baked into its vertices on a CPU worker, off the frame's time: no frame waits for it. A still
draw of the world takes part 45 frames after it is first seen, and each vertex gets its openness from cosine-weighted
rays against the opaque still world within 1.5 m (by `sl_render_desc.world_meter`). Those draws darken their ambient
light by it, read by vertex index from a buffer, so no mesh layout changes. The draws seen together are one world, and
what was seen of the current one stays in it whatever the view, so turning the camera, resizing the window or a setting
that doesn't change the world bakes nothing. A bake fades in over 0.6 seconds, and a draw that moves from where it was
first seen (a door, a turning prop) leaves the bake for good and fades back to open, so nothing pops. Cut-outs such as
fences and leaves occlude where their alpha passes, as the ray shadows read them. The characters that cast shadows
darken the ground near them, each by an ellipsoid around it, and take the world's openness above them into their own
ambient light, so one under a roof or in a corner is darker too; the value is one a submitted frame from 16 rays, and a
change fades over the same 0.6 seconds. The planar mirror draws the same occlusion. Bakes are kept by content beside the
pipeline list ([File formats](file-formats.md#baked-occlusion)) and hold for any GPU: a draw baked once reads its values
when it is seen again, on a second visit or in the next run, and bakes again only for a neighbor it was baked without.
Each world logs its first bake at info, the rest at debug. With the occlusion off nothing is baked or read.

`sl_render_set_effects_tuning` tunes bloom's threshold and strengths and the reflections' strength for a game, from
the next present; a field of 0 keeps its default.

### Lighting and shadows

Per-pixel lighting, made normals, added lights and shadows need native shaders. Shadows are cast from the key light,
the brightest far light above the camera's level, in place of the game's blob shadows.

What gives light is what the game says gives light: a draw whose material adds its color and lights no channel, such
as a lamp's halo (an effect's only as far as its glow is colored, so a fire or a spell lights its surroundings and a
splash, mist or rain does not); a point light a kit records with `sl_frame_scene_light` from the game's data, such as
a map's lamp (`SL_SCENE_LIGHT_FIXED`) or a charge that lights only its owner (`SL_SCENE_LIGHT_OWNER_ONLY`); and the
console's positional lights a draw binds. Set `sl_render_desc.world_meter` to the game's units per meter: the
default reaches are in meters, and a scene light with a radius of 0 needs it.

A draw's added light fades in over six frames when it appears and out over eight when it goes, so a lamp the game
stops recording far away doesn't pop. Turning added lights on shows them all at once, as a game started with them on
does. An effect's light comes and goes with its effect, so a shot leaves no trail, and
a scene light is the frame's as the game gives it. A light's highlight is as sharp as
the surface's texture is smooth, and a surface the game gives an environment map or a specular channel shines as a
metal does, in its own color. With made normals the world's opaque surfaces, cutouts too, take the relief of their
textures, three texels deep from darkest to brightest; characters, which the game lights by their own normals, keep
them smooth, and so do blended layers such as glows and screens. The light baked into the world takes that relief
too: its bumps catch the sky from above and, with shadows on, the key light from its side, and over a texture they
average to the baked light as it was.

A character always casts a shadow, and so does a part of the world the game lights or moves. A prelit part of the world,
which its maker already shaded, doesn't cast map shadows unless a rule file adds `+casts_shadows`, or once the game
moves it through the world, as a ship that flies or a door that slides, whose shade its maker could not put in the world
under it; its jump at a camera cut or a scene load (`sl_view_snap`, `sl_frame_snap_all`) is no move. `-receives_shadows`
keeps any draw as the game shaded it. A game that renders its own shadow from a shadow map marks that view
`SL_VIEW_SHADOW_MAP`, and while shadows are on its draws are hidden so the scene has one set of shadows. So is the round
blob a game lays under a monster: a dark effect on the ground (blended, flat and level, writing no depth) recorded under
an owner (`sl_owner_begin_keyed`) that also draws a character. A dark mark on the ground under an owner of its own, with
no character, is kept.

At `rays` each pixel traces toward the key light and toward each added light that reaches it, so a lamp's light stays
on its side of a wall. Ray queries are sonarlib's own patch on SDL_GPU, built with `SONAR_SDL3_RAYS`. Without
`SL_RENDER_FEATURE_RAYS`, `medium` shadow maps are drawn instead.

### Reflections

Reflections need native shaders. What reflects is found from the frames: water that is flat and level, a glossy
surface of the world (an opaque world draw that writes depth: a floor by its environment map or how smooth its
texture is; a wall, a ceiling, a pillar or a machine by its environment map or at its texture's own roughness, 0.6
where that cannot be measured, as pso-rewritten reflects a surface it has not reviewed, unless rougher than about
0.79, where it would show nothing), and a draw a rule file marks `+reflective`. Characters, effects, blended draws
and draws that read a copy of the frame, where the game draws its own reflection, do not reflect. Each surface takes
Fresnel's share for its angle and roughness, times `sl_effects_tuning.reflection_strength`. A floor with a plane
reflects at one of three steps of roughness; any other glossy surface at the roughness its added lights' highlight
takes. On the map's own surfaces, lit by their makers rather than by the game, a rough reflection takes a quarter of
the tilt its paint's relief gives, moving what it shows as pso-rewritten does, and blurs more where that relief changes
within a pixel (Tokuyoshi and Kaplanyan's widening), so a busy wall does not sparkle. It is the relief the lights
take, so it is there only where made normals take it (`sonar.video.made_normals`).

`screen` reflects what the screen showed and, where the screen did not show the ray's way, what it showed before
from about the camera: a small cube of six 128-texel faces of the colors seen each way and how far, made again when
the view or the choice changes and every 8 presents while the view holds, and carried along by those distances as the
camera walks. `planar` also mirrors the world about the largest reflective floor in view, drawing it again at half
size. A floor gives 1 less its roughness of its share, polish rather than glass; a wall, a ceiling over the camera, a
pillar or a machine gives all of it, so they show their reflections as a floor does.

`rays` casts a ray in place of the screen's march, from each reflective pixel at half size through the scene of
rays, so a floor, a wall or a pillar shows what is off the screen or hidden. A hit is shaded by its draw's own
material: its texture from a small copy made once a texture, its colors, and its lit channels by the key light and,
with added lights on, the frame's brightest added lights. A ray that meets nothing reads the cube, then the screen.
It needs ray queries and is `screen` without them.

### Draw classes and rule files

The enhancements need to know what each draw is: the world, a character, the sky, water, an effect, a blob shadow or
HUD (`sl_draw_class`), and whether it is lit, casts or receives shadows, reflects, or gives light (`SL_DRAW_*`). The
library decides each draw's class in this order:

1. A blob shadow, for a draw in a view marked `SL_VIEW_SHADOW_MAP`.
2. HUD, for a draw in a view flagged `SL_VIEW_2D`, under an orthographic projection, or anchored left or right in a
   stretched view.
3. A rule file's rule for the draw's first texture.
4. The kit's `cls`, where it states one.
5. The frame itself: a skinned owner is a character, a surface whose coordinates an indirect read offsets is water, a
   backdrop that follows the camera is the sky.

A draw classed wrongly is fixed with a rule file, not code: a `.txt` file at any depth in `user:classes/` under a
folder named by the game's ID (`sl_init_desc.game_id`), or by its first three characters when that folder is missing.
Each line names a texture as Dolphin names it, a class, and flags to add or remove:

```ini
# texture name                    class    flags
tex1_64x64_6d1e2b3c4d5e6f70_14    effect   +gives_light light=ffc080 reach=400
tex1_128x32_0a1b2c3d4e5f6071_5    world    -casts_shadows
```

The classes are `world`, `character`, `sky`, `water`, `effect`, `blob_shadow` and `hud`. The flags are `static`,
`lit`, `casts_shadows`, `receives_shadows`, `reflective` and `gives_light`, each after `+` or `-`. `light=RRGGBB` sets
the color of the light a draw gives, and `reach=N` how far it reaches in the world's units. A bad line is logged and
skipped, and a texture ruled twice keeps its first rule. The overlay's Classes page shows each draw's class and why
([Settings and the overlay](settings-and-overlay.md)).

Rules find textures by name. The GX texture cache names its textures; a port that makes textures itself calls
`sl_texture_set_names` when `sl_texture_get_names_generation` is not 0.

## Texture replacement

Texture packs in Dolphin's format replace the game's textures while `sonar.video.texture_packs` is on; where packs are
found is in [Video settings](video-settings.md#shaders-and-textures). A replacement is drawn at the texture's logical
size, so frames and their hashes don't change, and copies are never replaced.

A texture is replaced by the name Dolphin gives it. A kit that makes its textures with `sl_gx_texture_cache_get` needs
nothing more. A port that makes textures itself computes the names only while a pack is in use, and when the pack
generation changes it looks up its live textures again and gives each its entry with `sl_texture_set_pack`:

```c
if (sl_texture_get_pack_generation() != 0) {
    const char* names[1] = {dolphin_name};  /* tex1_WxH[_m]_texels[_palette]_format */
    td.pack = sl_texture_pack_find(names, 1);
}
sl_texture tex = sl_texture_create(&td);  /* made from td.data at once, replaced from a later frame */
```

Replacements load off the game thread, so a texture shows the game's own texels for its first frames.

## Backend support

All three backends run through SDL_GPU, and only Vulkan is tested, on 64-bit Linux. The native shaders are SPIR-V the
library writes itself, with no writer for DXIL or MSL yet, so on Direct3D 12 and Metal a slower general shader draws
every material for now. Per-pixel lighting, added lights, shadows and reflections need native shaders, and ray-traced
shadows and reflections need Vulkan. Windows, macOS and 32-bit hosts are build targets but untested.

The development API (`sonar/dev/render.h`) adds render controls, captures and goldens for tests. It is outside the
version promise; [Testing a port](testing.md) describes it.
