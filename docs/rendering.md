# Rendering

The render module, `sonar/render.h`, is sonarlib's own renderer. Each tick, the game thread records a frame: views,
transforms, lights and draws of meshes, materials and textures made earlier. The main thread presents the two latest
frames, blended at the moment the image is shown, and the GPU sink draws them into the main target that every window
shows. This page explains how a port starts the module, records frames, describes GX's materials and copies, places
the game's 2D on any shape of window, and replaces textures. It is for anyone who writes a port's seam files or a kit.
The `sonar.video.*` settings that change how the picture is drawn have their own page,
[Video settings](video-settings.md), and how frames blend between ticks is in
[Ticks, frames and interpolation](time-and-frames.md#interpolation).

## Seams, kits and the renderer

A port replaces the game's rendering where the game meets the hardware, at two kinds of seam:

- **Kits** replace the hardware-facing functions of the game's middleware, such as emu64's display-list processor or
  JSystem's J2D ([Kits and formats](kits-and-formats.md)).
- **Seam files** replace the game's own files that call GX directly: the port substitutes files of its own, which
  describe the same drawing to this module.

Both call this module, directly or through a kit. sonarlib is a native library, not a layer that translates, emulates
or interprets GX: what the game's GX state means is described once, as the module's own resources.

- **Models.** A kit compiles what its middleware draws from, its display lists, shapes and model trees, into models,
  textures and materials once, and each tick records instances of them ([Models and instances](#models-and-instances)).
  The executable's own data and the lists the game builds are compiled when first used and found again by content.
- **Lists the game builds** while it runs are data. A kit decodes them with the stateless decoder in `formats/gx`
  and records what they ask for as this module's own operation, an EFB copy as a copy ([Copies](#copies)). They are
  never replayed as console commands.
- **Materials.** Each GX material, its TEV stages and pixel state, becomes a classic material that the GPU sink
  compiles into shaders of its own ([Classic materials](#classic-materials)).

## Fidelity tiers

The renderer sorts what it can do into three tiers. None of them changes what the game simulates: a frame records the
same views, transforms and draws in every tier, its hash is the same, and a recording holds no video setting.

| Tier | What it promises | In the renderer | Default |
|---|---|---|---|
| Exact | The console's pixels | Classic materials computed in GX's 8-bit steps, as Dolphin computes them | On with no window bound; off once a window is bound to the video settings |
| Presentation | The game's picture, drawn for the host | Classic materials in floats, interpolation, render scale, widescreen, the UI scale, multisampling, supersampling and the post chain | Floats and interpolation on, the rest at the game's size and look |
| Liberty | A changed look the player asks for | Bloom, ambient occlusion, per-pixel lighting, made normals, added lights and shadows | All off |

The Exact and Presentation tiers differ only in `sonar.video.exact_materials`: in floats, colors differ from GX's by
a level or two, and an alpha-tested edge can move by a pixel. A material with an indirect lookup, a compare operation,
a depth texture, or a coordinate that wraps or adds the previous stage's is computed in GX's steps in both.

## The render module

### Starting it

The render module starts after `sl_init` and the window system, and before the windows are made, so the GPU device
shares the window system's video driver and every window presents through it from the start:

```c
sl_render_desc rd = {SL_SIZE(sl_render_desc)};
rd.sink = SL_RENDER_SINK_GPU;
rd.width = 640;                    /* the game's framebuffer, in logical pixels */
rd.height = 480;
rd.flags = SL_RENDER_HASH_FRAMES;  /* optional: hash every frame */
sl_result r = sl_render_init(&rd);
```

A zeroed field takes its documented default. `sl_render_shutdown` stops the module and destroys every resource still
alive; `sl_shutdown` calls it too. Both run on the main thread while no other render call runs.

`sl_render_desc` also sets the render scale, the display's aspect ratio, the sample count and the post chain. These
hold only until a window bound to the video settings has its first frame: the target then follows that window
([Binding a window](video-settings.md#binding-a-window)). A port with a window sets them through the settings, and the
fields serve hosts without one.

### Sinks and backends

| Sink | What it does |
|---|---|
| `SL_RENDER_SINK_NULL` | No GPU. It checks each submitted frame's handles and structure, logs and counts what is wrong, and can hash each frame. For tests and headless runs. |
| `SL_RENDER_SINK_GPU` | Checks and hashes frames the same way, and draws each presented frame into the main target. Every window shows that target, scaled to fit with black bars. With no window it draws all the same, for captures. |

The GPU sink has one backend, SDL_GPU (`SL_GPU_BACKEND_AUTO` or `SL_GPU_BACKEND_SDLGPU`), which drives Vulkan,
Direct3D 12 or Metal. Only its Vulkan driver is tested. There is no OpenGL backend yet: `SL_GPU_BACKEND_GL` makes
`sl_render_init` return `SL_ERROR_UNSUPPORTED`. See [Backend support](#backend-support).

### Features

`sl_render_get_features` returns what the running sink can draw beyond the game's own frames, as
`SL_RENDER_FEATURE_*` bits: native materials, added lights, shadows, multisampling, the post chain, bloom, ambient
occlusion, dynamic resolution, morph targets and the scene of rays. The null sink returns 0. A video setting that needs
a missing feature stays stored, but the overlay shows it as unavailable and says why
([Settings the GPU cannot honor](video-settings.md#settings-the-gpu-cannot-honor)).

### Threads

The game thread makes and releases resources and records frames: every call from `sl_mesh_create` to
`sl_frame_submit`. The main thread presents with `sl_render_present`. The two threads meet only when a frame is
submitted, and neither waits for the other's work. In callback mode one thread plays both roles
([Loop modes](time-and-frames.md#loop-modes)).

A thread that makes several render calls in a row while another thread may shut the module down can hold it with
`sl_render_hold_begin` and `sl_render_hold_end`, so the shutdown waits until the hold ends.

### Capacities and overflows

Every frame slot is allocated at `sl_render_init`, so recording allocates nothing until a frame needs more references
than it has. The descriptor sets the limits and the references' starting sizes:

| Field | Default | Counts |
|---|---|---|
| `max_meshes`, `max_materials`, `max_textures`, `max_models` | 4096 each | Resources alive or awaiting release |
| `max_views` | 16 | Views a frame |
| `max_draws` | 4096 | Draws a frame, an instance's draws included |
| `max_xforms` | 4096 | Transforms a frame |
| `max_xform_refs`, `max_texture_refs`, `max_light_refs` | 2 × draws, draws, 2 × draws | Handles all draws name together, to start |
| `max_lights` | 256 | Lights a frame |
| `max_morph_weights` | 4096 | Morph weights all draws give together, an instance's once, to start |
| `max_copies` | 64 | Copies a frame |
| `max_frame_meshes`, `max_frame_mesh_bytes` | 256, 1 MiB | Meshes a frame owns, and their data |
| `max_snaps` | 256 | Snap and forget calls a frame |
| `max_owner_depth` | 16 | Nested owners |
| `max_pipelines`, `max_samplers`, `max_specializations` | 4096, 256, 1024 | The GPU sink's tables |

How many transforms, textures, lights and morph weights a draw names is the content's: a port cannot know it ahead.
So those four lists grow, at twice, when a frame needs more, in the recording call that needs it, and each frame slot
keeps the size it grew to. A frame full at any other limit drops the call: the call returns `SL_ERROR_BUSY` or a zero
handle, `sl_render_get_stats` counts it in `overflows`, and the first call each limit refuses is logged with the
descriptor's field that sets it. A draw whose pipeline or sampler finds the GPU sink's table full is
skipped, and a material past `max_specializations` keeps the general shader; each is logged once.

`frames_in_flight` sets how many presents the GPU may still be working on when the next starts, 1 to 3. Fewer show
each frame sooner after its input; more keep a busy GPU fed. 0 keeps SDL_GPU's own, 2.

## Recording a frame

A frame is the picture of one tick. The game thread begins it, adds views, transforms and draws in any order, and
submits it; the presenter blends it with the frame before at each image ([Presentation and
pacing](time-and-frames.md#presentation-and-pacing)):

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

On the main thread, `sl_render_present(alpha)` takes the two latest submitted frames, blends them at alpha and draws
the result. It returns `SL_ERROR_NOT_FOUND` until the first frame is submitted. After a load or a stall, when a tick
has begun since the latest submit, it holds that frame at alpha 1 until another arrives.

### Views and targets

A view is a camera, a viewport and a scissor on a target. Its draws are drawn in the order recorded, and its copies
run after them.

- **Targets.** `SL_TARGET_MAIN` is the main target, drawn at the render scale. `SL_TARGET_LAYER` is the 2D layer
  ([The 2D layer](#the-2d-layer)).
- **The camera.** `sl_camera` holds the view matrix, an `sl_mat34` in the GameCube `Mtx` layout, and the projection,
  an `sl_mat44` laid out as `Mtx44`. Clip space has y up and depth from 0 near to w far. GX's projection gives depth
  from -w to 0, so a port adds the projection's row 3 to its row 2 before it records the camera, as
  `sl_gx_projection_to_core` (`formats/gx`) does from the matrix and type the game hands `GXSetProjection`.
- **Viewports and scissors** are in logical pixels of the target, from its top-left corner, as GX's are. A viewport
  of zero width or height is the whole target; a scissor of zero width is none.
- **Clears.** `SL_VIEW_CLEAR_COLOR` and `SL_VIEW_CLEAR_DEPTH` clear before the view's draws, inside its viewport and
  scissor. Set `clear_depth` to 1 for an ordinary clear: 0 clears to the near plane. Each present starts from a black
  target at far depth, so the first view need not clear.
- **Identity.** A view's `id` matches it with the previous frame's view to blend the camera. With 0, a view matches
  the view at its place among the frame's views when both are alike: the same target, both orthographic or both not,
  and both 2D or neither. A port that adds or drops views from frame to frame gives them ids. `sl_view_ids` gives a
  view its kind's: its target, orthographic or not, 2D or not, its anchor and the recorder's tag, with the count of
  that kind before it in the frame, so each view pairs with the last frame's of its kind (`sl_view_ids_begin` each
  frame, `sl_view_ids_next` before each `sl_frame_view`).
- **The anchor** and `SL_VIEW_2D` say where the view goes on a display wider than the game's
  ([Widescreen and anchors](#widescreen-and-anchors)).

### Transforms and identity

`sl_xform_set(frame, id, world, flags)` records a world matrix for this frame and returns a handle for its draws. The
64-bit id matches it with the same transform in the previous frame so the presenter can blend the two. Inside
`sl_owner_begin` and `sl_owner_end`, an id of 0 takes `SL_ID(owner, n)`, counting the owner's transforms from 0.
Inside `sl_owner_begin_keyed`, `sl_owner_id(frame, key)` gives the owner's nth id of a key in the frame, for an object
the game walks more than once a frame.
`SL_XFORM_LERP` blends a matrix element by element, for shear and texture matrices, and `SL_XFORM_SNAP` shows this
frame's matrix unblended.

`sl_xform_set_joint` records a joint that blends relative to its root, so a limb follows a fast turn of the body.
`sl_xform_set_normal` sets GX's normal matrix for a transform, for lighting. `sl_xform_set_phase` gives the frame and
length of the looping motion that posed a transform, so its wrap never blends backward through the loop
([Looping motions](time-and-frames.md#looping-motions)).

Snaps (`sl_xform_snap`, `sl_owner_snap`, `sl_view_snap` for a camera cut, `sl_frame_snap_all` for a scene load) and
`sl_owner_forget` and `sl_owner_retire`, for an object destroyed, are explained in [Identity](time-and-frames.md#identity),
[Snapping](time-and-frames.md#snapping) and [Hierarchies](time-and-frames.md#hierarchies).

### Draws

`sl_frame_draw(frame, view, &desc)` draws a range of a mesh in a material:

- **Transforms.** One for a rigid mesh; one for each joint of a mesh with joints, whose vertices name their joint,
  or with weights too their joints, up to four, and how much of each.
- **Textures.** Up to `SL_DRAW_MAX_TEXTURES` bindings, each a texture and an `sl_sampler_desc`. An empty slot reads as
  white in a combiner.
- **Color.** Without a combiner the fragment is the vertex color times `color`, times texture 0 where the draw binds
  it and the mesh has coordinates. A combiner material ignores `color` and reads `combiner_params` instead.
- **Combiner values.** `combiner_params`, `texture_xforms` (the coordinate generators' matrices, recorded as
  transforms of the frame so they blend) and `lights` ([Classic materials](#classic-materials)).
- **Class and flags.** `cls` and the `SL_DRAW_*` flags tell the enhancements what a draw is
  ([Draw classes and rule files](#draw-classes-and-rule-files)).
- **Anchor.** In a stretched view, where the draw goes on a wider display.
- **Morph weights.** `morph_weights`, one for each of the mesh's morph targets in order
  ([Morph targets](#morph-targets)).

`SL_DRAW_ORDER_INDEPENDENT` marks a draw that may be drawn in any order among the order-independent draws recorded next
to it in its view, such as opaque draws that test and write depth. The GPU sink draws such a run's draws that differ
only in their transforms and anchor as instances of one draw.

The arrays a draw names are copied. Meshes, materials, textures and ranges are checked when the frame is submitted,
where a problem is logged and counted (`sl_render_get_stats`' `problems`) and the draw skipped.

### Lights

`sl_frame_light` adds a light, GX's `GXLightObj`: a transform of the frame places it and points it along the
transform's z axis, so it blends, snaps and cuts as that transform does. Its color and its angle and distance
attenuation are the current frame's. A draw names up to `SL_COMBINER_MAX_LIGHTS` (8) lights in `lights`, and its
material's lighting channels pick from them.

### Models and instances

A model is meshes and sections made once, of which each frame records instances: how a kit draws what it compiled from
its middleware's data, one call for a whole model. `sl_model_create` takes the meshes, one section per draw (mesh,
range, material, textures, joint map, color, combiner values, class and flags) and the number of joints each instance
gives. `sl_frame_instance` records one draw per section, in section order. An `sl_instance_section` array can change any
section for that instance: skip it, or give its own material, color, combiner values, textures, texture matrices, lights
or a frame mesh. The instance's `morph_weights` go to each of its draws, stored once. An instance's `id`, or
`SL_ID(owner, n)` inside an owner, matches each of its draws with the previous frame's draw of the same instance and
section, whatever order instances are recorded in.

### Frame meshes and particles

Geometry the game writes every tick, such as trails, weather or debug lines, goes into the frame instead of a mesh:
`sl_frame_mesh(frame, id, &desc)` copies the vertices and indices and returns a handle for this frame only. The
presenter blends its vertices with the previous frame's mesh of the same id and layout. A frame mesh cannot have
joints or morph targets.

`sl_frame_particles(frame, id, particles, count)` adds a particle set: one camera-facing quad for each `sl_particle`,
with its own id, position, rotation, size and color. Each particle blends with the one of the same id in the previous
frame's set of the same id, and one without a match appears unblended.

### Checks and hashes

With `SL_RENDER_HASH_FRAMES`, `sl_render_frame_hash` gives the hash of the frame submitted last: its values in a
defined order, the same on every host and at every render scale. Owners given as integers keep it stable from run to
run; pointer owners do not. `sl_render_get_stats` counts frames, problems, overflows and what the GPU sink did.

## Resources

Resources are made and released on the game thread. Each create call returns a zero handle on failure, and the data
it reads is copied, so the caller may free it after the call.

### Meshes

`sl_mesh_create` takes vertices described by up to `SL_MESH_MAX_ATTRIBUTES` attributes, each a semantic, a format and
an offset, with optional 16- or 32-bit indices:

```c
const sl_vertex_attribute attrs[] = {
    {SL_VERTEX_POSITION, SL_VERTEX_FLOAT3, 0},
    {SL_VERTEX_COLOR, SL_VERTEX_UNORM8X4, 12},
    {SL_VERTEX_TEXCOORD, SL_VERTEX_FLOAT2, 16},
};
sl_mesh_desc md = {SL_SIZE(sl_mesh_desc)};
md.vertex_count = count;
md.vertex_stride = 24;
md.attributes = attrs;
md.attribute_count = 3;
md.index_format = SL_INDEX_NONE;
md.primitive = SL_PRIMITIVE_TRIANGLES;
md.vertices = vertices;
sl_mesh mesh = sl_mesh_create(&md);
```

The semantics are GX's: a position, a normal, colors 0 and 1, texture coordinates 0 to 7, a binormal, a tangent, and
joints (`SL_VERTEX_JOINTS`, `SL_VERTEX_UINT8X4`, the first byte naming the vertex's transform) for a skinned triangle
mesh. Primitives are triangles, lines and points; lines and points are one pixel of the main target wide at any
render scale. A port that draws GX's line widths draws them as triangles, as the Ninja kit's
`sl_ninja_screen_draw_world` does.

A skinned mesh with weights too (`SL_VERTEX_WEIGHTS`, `FLOAT1` to `FLOAT4` or `UNORM8X4`, a weight the format lacks
0) blends each vertex from up to four of the draw's transforms, as a game's skinning code blends the results of
each bone's matrix rather than the matrices, Ninja's weighted chunks among them:

- its world position is Σ wᵢ·(T(jᵢ)·p), joints x to w in order, summed from 0;
- its normal, binormal and tangent are Σ wᵢ·(N(jᵢ)·v), by the joints' normal matrices, not normalized: lighting
  normalizes them, as for a rigid draw;
- with motion vectors, its last position is the same sum by the last present's transforms.

Each multiply and add is its own operation, never fused. The weights are used as given, of any sign and not
normalized; all zero puts the vertex at the origin. A joint whose weight is 0 adds nothing and is not checked: a
draw needs more transforms than the highest joint of a nonzero weight, or the sink counts a problem and skips it.
More than four joints a vertex is the kit's to split or blend on the CPU. The GPU sink keeps the weights in a
storage buffer of their own, read by the vertex's index, since the combiner's skinned shader already reads all 16
vertex locations Vulkan guarantees; frame captures blend them the same way. Weights in another format, without
joints, or on lines or points make the desc invalid.

A triangle mesh may have terms in place of joints and weights (`sl_mesh_desc.term_starts`, `terms` and `term_count`,
each term an `sl_mesh_term`): a vertex that sums any number of the draw's transforms, each taking a point and a
normal of its own, as a game's vertex cache sums the writes of several bones to one entry:

- its world position is Σ wᵢ·(T(jᵢ)·pᵢ), its terms in order, summed from 0;
- its normal is Σ wᵢ·(N(jᵢ)·nᵢ), each term's own normal, and its binormal and tangent Σ wᵢ·(N(jᵢ)·v) of the
  vertex's own;
- with motion vectors, its last position is the same sum by the last present's transforms.

The mesh's position and normal are not read, and a vertex of no terms is at the origin. The operations are exact
and the draw's transforms are checked as for weights, a term of weight 0 adding nothing and its joint unchecked. The
GPU sink keeps each vertex's first term and count, then each term as two 16-byte rows, in the storage buffer weights
use, so a vertex costs its terms' reads; frame captures sum them the same way. A mesh with terms is never given made
normals. Terms with joints or weights, on lines or points, or with a joint above 255 make the desc invalid. The Ninja
kit draws its chunk models' summed vertices this way ([kits-and-formats.md](kits-and-formats.md)).

#### Morph targets

A mesh may carry morph targets, for a shape the game blends from several, such as a character's proportions: for each
target a position delta for every vertex, or for every term of a mesh with terms (`morph_positions`, target after
target, three floats an element) and, optionally, a normal delta the same way (`morph_normals`), up to
`SL_MESH_MAX_MORPH_TARGETS` (64) targets. Each draw gives the targets' weights (`sl_draw_desc.morph_weights`, or
`sl_instance_desc.morph_weights` for every draw of an instance), and each vertex, or each term, is drawn from

- its position plus Σ wₜ·Δpₜ, target by target in order, before its joints and weights, or its term's joint, take it
  to world space;
- its normal plus Σ wₜ·Δnₜ where the mesh has normal deltas, then, with `SL_MESH_MORPH_NORMALIZE`, scaled to length 1
  unless its length is 0, where a target of nonzero weight has a nonzero normal delta for the vertex: a vertex no
  weighed target moves keeps its normal bit for bit, as a game that blends only the records it changes does.

A term mesh's terms are morphed before they are summed, so a vertex summed from several joints moves by each term's
own delta in that term's joint.

The weights are used as given, of any sign. A target past the weights given is weighed 0, a weight past the mesh's
targets is ignored, and a draw without weights draws the mesh as given. The weights of a frame are drawn at every
present until the next frame: they do not blend between frames, and motion vectors do not carry a vertex's movement from
one weight to the next. Made normals (`sonar.video.made_normals`) and the scene's classes come from the vertices as
given.

Without terms, the mesh needs a `FLOAT3` position at an offset and a stride that are multiples of 4, and with normal
deltas a `FLOAT3` normal at a multiple of 4; every delta must be finite. Else the desc is invalid, as is a weight count
above 64, a count without weights, or a weight not finite in a draw. A frame mesh has no morph targets.

The GPU sink keeps a morphed mesh's vertices, or its term rows, and deltas in a storage buffer of their own. Each frame
that gives weights runs a compute pass once for each mesh and set of weights it draws, writing the morphed vertices or
term rows into a buffer of the frame's slot, which those draws bind in place of the mesh's; a frame without weights
runs nothing, and a mesh without targets draws exactly as before. It needs compute shaders: `SL_RENDER_FEATURE_MORPH`
says the sink morphs, and a sink without it draws every mesh's vertices and terms as given. Frame captures morph the
same way on the CPU.

### Textures

`sl_texture_create` takes a 2D texture of 1 to 16384 texels a side, with every level packed after the largest. The
formats are `SL_TEXTURE_RGBA8`, `R8`, `RG8`, `RGB565`, `BC1`, `BC2`, `BC3` and `BC7`; the first five equal the
targets of the GX texture decoders, so their output goes in as it is. A device that cannot sample BC2, BC3 or BC7 draws
the texture untextured and logs it. `SL_TEXTURE_COPY_TARGET` makes a texture that copies write
([Copies](#copies)). `pack` names a replacement from a texture pack ([Texture replacement](#texture-replacement)).

### Samplers

An `sl_sampler_desc` is a description in each texture binding, not an object: wrap modes (repeat, clamp, mirror),
minifying, magnifying and level filters, a level range and a LOD bias. The GPU sink keeps one device sampler for each
distinct description. The texture detail settings act on these samplers
([Shaders and textures](video-settings.md#shaders-and-textures)).

### Materials

`sl_material_create` takes the state a draw needs besides its textures and values:

- **Blend.** `SL_BLEND_OPAQUE`, `ALPHA`, `ADD`, `MULTIPLY`, or `SL_BLEND_CUSTOM` with a `blend_equation` of factors
  and operations. `SL_BLEND_OP_SUBTRACT` subtracts as GX's subtract mode does.
- **Cull.** `SL_CULL_BACK`, `FRONT` or `NONE`. Front faces wind counter-clockwise in clip space with y up.
- **Depth.** `depth_compare` (less or equal by default), the `SL_MATERIAL_NO_DEPTH_TEST` and `NO_DEPTH_WRITE` flags,
  and `depth_offset`, added to clip z times w.
- **Color writes.** `SL_MATERIAL_NO_COLOR_WRITE` and `NO_ALPHA_WRITE`.
- **Alpha cutoff.** Fragments below it are discarded; on a multisampled target the edge it cuts is smoothed, for a
  classic material while `sonar.video.smooth_cutouts` is on.
- **The combiner.** NULL for the fixed function described at [Draws](#draws), or a classic material's combiner. A
  kit whose format has GX's indirect stages sets `SL_MATERIAL_INDIRECT_STATED` on the materials whose combiner states
  them, none where the game has none: it changes nothing drawn, and tells water from its stages alone
  ([Draw classes](#draw-classes-and-rule-files)).

A kit whose middleware builds materials while it runs uses an `sl_material_cache`: `sl_material_cache_get` makes one
material for each distinct description, and `sl_material_cache_advance`, once a frame, releases those not found for 30
frames.

### Releasing

`sl_mesh_release`, `sl_texture_release`, `sl_material_release` and `sl_model_release` take effect for frames recorded
after the call. The resource is destroyed once no queued or presented frame can refer to it, never during the call.

## Classic materials

A classic material is a combiner: GX's TEV, with its coordinate generators, lighting channels, indirect lookups, alpha
test, fog and pixel-engine state, described as data in `sl_combiner_desc` (`sonar/render/combiner.h`). Every value is
numbered as the GX API numbers it, with `SL_` in place of `GX_`: `SL_CC_CPREV` is `GX_CC_CPREV`, `SL_TEVPREV` is
`GX_TEVPREV`. A seam file fills it from the GX calls of the code it replaces, once for each material it draws with,
and a kit from what its middleware's data says.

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
| `GXSetPixelFmt`, `GXSetDither` | `output`: RGBA8, RGBA6, or RGBA6 dithered |
| `GXSetBlendMode` logic ops | `write`; the blend itself is the material's `blend` |
| `GXSetTevColor`, `GXSetTevColorS10`, `GXSetTevKColor` | `registers` and `konst` in `sl_combiner_params` |
| `GXSetChanAmbColor`, `GXSetChanMatColor` | `ambient` and `material` in `sl_combiner_params` |
| `GXSetIndTexMtx` | `ind_matrix` and `ind_scale_exp` in `sl_combiner_params` |
| `GXSetTexCoordScaleManually` | `texcoord_size` in `sl_combiner_params`; 0 takes the texture's size |
| `GXInitLightObj`, `GXLoadLightObjImm` | `sl_frame_light`, named in the draw's `lights` |

The combiner belongs to the material and is copied at `sl_material_create`. The values GX sets per draw, registers,
konst colors, channel colors, fog values and indirect matrices, belong to the draw's `sl_combiner_params`, so one
material serves every draw that differs only in them.

### How the GPU sink draws it

Each classic material compiles into native shaders of its own, which do that material's work and nothing else: the
library writes their SPIR-V itself, one shader for each distinct material, and the driver compiles them in the
background. By design a material is never interpreted on the GPU.

As built there is one exception, a transitional fallback rather than a feature: a general shader that runs any
material's stages at every pixel, in GX's integer steps, still draws a material

- while the material's own shaders are being made in the background;
- where they cannot be made, as when the sink's table of them is full;
- every material while `sonar.video.specialized_shaders` is off, and with no window bound until the development call
  `sl_render_set_specialized_shaders` turns them on, since the module starts with them off;
- every material on Direct3D 12 and Metal, for which the library has no shader writer yet.

The general shader is an interpreter, which goes against the library's design. It is planned for removal, together
with the `specialized_shaders` setting, once those writers exist; from then on a material waits for its own shaders.
A port must not rely on it. It draws the same picture as the native shaders in GX's steps, for more GPU time.

`sonar.video.exact_materials` chooses what the native shaders compute: on, GX's 8-bit steps, byte for byte what the
general shader draws (the Exact tier); off, floats from 0 to 1 (the Presentation tier). With no window bound the module
starts in GX's steps.

`sonar.video.smooth_text`, off by default, gives a text draw (`SL_DRAW_TEXT`) native shaders of its own whose direct
lookups read a Catmull-Rom cubic of the 4 by 4 texels around each coordinate, sixteen reads at level 0 at the texels'
centers clamped to the texture, weighted and clamped as a texel is; in GX's steps the sum is rounded to 8 bits as a
texel is. The sink asks for them only while specialized shaders are on and no pack's replacement stands in for the
draw's first texture. Off, no key, pipeline or module changes.

`sonar.video.smooth_cutouts`, on by default, smooths a cutout's edge on a multisampled target. A cutout is an opaque
material whose alpha test or alpha cutoff keeps what is over a threshold: one `GREATER` or `GEQUAL` comparison, or two
that `AND` or `OR` to one, tested before its depth (no early depth). A threshold is half a step over a `GREATER`'s
reference and half a step under a `GEQUAL`'s, as GX's 8-bit test passes them. While the target has 2 or more samples
a pixel and specialized shaders are on, such a draw takes native shaders of its own whose fragment program, in place
of the discard, takes the share of the pixel inside the edge, `(alpha - threshold) / slope + 0.5` clamped to 0 to 1,
the slope being the length of the alpha's change across one pixel; rounds it to a count of the target's samples; and
writes that many, through its sample mask, discarding at none. The samples written turn with the pixel, as an alpha
cutoff's do. The resolve then smooths the edge as it does a triangle's. Where the alpha has no slope the test decides
as before; of a test and a cutoff the lesser share counts. The share is an estimate over one pixel: where the slope
changes within it, as at the end of a ramp or beside a texel read by the nearest, a pixel the test fails may cover up
to half its samples and one it passes as few as half. The count of samples is part of the shaders, so a change of
`sonar.video.msaa` makes those pipelines again. Blended draws, early depth, particles and shadow casters keep their
test. Off, or at one sample a pixel, no key, pipeline or module changes.

The GPU sink keeps a list of the pipelines a run made, by default `pipelines.slpc` in the user cache folder
(`sl_render_desc.pipeline_cache`), and makes the listed ones again at the next start, the native ones in the
background, so later runs draw with native shaders from their first frames. The list fills at most half the sink's
table of pipelines (`max_pipelines`), so the draws of a run always find room for a specialized pipeline the list did
not name; a list that names more is rewritten with the pipelines that run drew first, then the others while under the
half, so pipelines no run draws any more leave it. Beside the list, in `pipelines.slpd`, it keeps the driver's
compiled pipelines, from a pipeline cache of its own that every pipeline the device makes goes through, so a listed
pipeline is not compiled again at the next start on the same GPU and driver, whatever the driver's own caches hold or
whether they keep any ([Pipeline cache](file-formats.md#pipeline-cache)). It is written with the list, once a scene's
pipelines are made and at shutdown, and at `sl_render_save_pipelines` for a program that ends without
`sl_render_shutdown`. Today SDL_GPU's Vulkan backend keeps one, through sonarlib's patch on SDL built from source;
Direct3D 12, Metal and an installed SDL keep none yet, and there the driver's own cache, if any, is all there is.
With no list, there is no pipeline cache either.

### Lighting

A combiner's lighting channels light each vertex as GX does: the ambient and material colors from the draw's values or
the vertex color, the draw's lights picked by bit, GX's diffuse and attenuation functions, all in view space through
the draw's transform and normal matrix. Coordinate generators run per vertex too: matrix generators from a position,
normal, color, binormal, tangent or texture coordinate, emboss (GX's bump mapping) toward a light, and color
generators. Particles are never lit and take no generators.

### GX data in kits

A kit meets GX state as data: the display lists and register writes its middleware, or the game, builds. The
`formats/gx` module decodes that data and keeps no state of its own:

- `sl_gx_dl_decode` reads a display list's commands into vertices and register writes;
- `sl_gx_register_bp_write` and `sl_gx_register_xf_write` apply those writes to a plain register state;
- `sl_gx_material_decode` and `sl_gx_material_params_decode` turn that state into a material and its per-draw
  values, laid out as the combiner's;
- `sl_gx_copy_decode` turns a copy's registers into an `sl_copy_desc`;
- `sl_gx_projection_to_core` turns the matrix and type a game hands `GXSetProjection` into a view's projection;
- `sl_gx_texture_cache_get` makes textures from GX texture data, and `sl_gx_sampler` maps GX's sampling to an
  `sl_sampler_desc`;
- `sl_gx_texture_cache_prepare` makes a texture when the game loads it, so that its first draw decodes nothing, and
  holds it until `sl_gx_texture_cache_texels_changed` says its texels changed.

The kit makes the module's resources from what it decodes, and records what a list asks for as the module's own
operations; nothing goes to the GPU as console commands. [Kits and formats](kits-and-formats.md) describes the module.

## Copies

GameCube games copy the framebuffer into textures for reflections, heat haze, blur, shadows that pack depth into color,
and screen transitions. `sl_frame_copy` records such a copy, as `GXCopyTex` makes one:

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

A view's copies run in the order added, after all its draws; a later draw in the frame, or a draw in a later frame,
samples the texture. The copy works as Dolphin's copy shader does, in integers:

- **Formats.** GX's copy formats, with the values the copy register gives them: `SL_COPY_R4` to `SL_COPY_GB8` and
  `SL_COPY_XFB`. Each writes RGBA8 texels holding what a texture of that format samples.
- **Depth.** `SL_COPY_FLAG_DEPTH` copies the 24-bit depth as three bytes, so Z8 is an R8 copy of the depth and Z16 an
  RG8 one.
- **Conversions.** Halving, the vertical filter's three rows in 64ths, gamma, GX's YUV intensity conversion, and
  reading alpha as 255 for a framebuffer format without alpha.
- **Clears.** `SL_COPY_FLAG_CLEAR_COLOR` and `SL_COPY_FLAG_CLEAR_DEPTH` clear the source after the copy, as GX's copy
  clears.

Copies stay on the GPU and scale with the render scale, as Dolphin's do at its internal resolution: the source is in
logical pixels, the copy reads render pixels, and a copy target is made at the scale's size. On a wider display, a
copy reads its logical source where its view's anchor placed it, and its columns may reach past the frame's sides into
the display's added columns.

A frame with a copy that no present shows, as when the game submits two frames between presents, is still drawn once
so its copies run before a later frame reads their targets (`sl_render_get_stats`' `frames_drawn_unpresented`). When
the game's next submit draws it, no frame's preparation runs beside that draw, and the next frame's starts after it:
SDL_GPU's Vulkan backend (3.4) defragments memory in any submit while no window is claimed, and a command buffer
recorded beside such a submit writes into the moved resources' old memory. SDL built from source carries sonarlib's
fix for it ([Building](building.md)); this wait covers an installed SDL.

The null sink checks each copy's texture and source against the main target, and the frame hash covers copies. Copies
run only from the main target, never from the 2D layer, and there are no render targets other than the main target
and the layer.

### Reading pixels back

`sl_render_read_pixels` copies the main target, as the latest present left it, to memory as RGBA8 rows from the top,
and `sl_render_get_target_layout` says where the game's frame lies in it. The read waits for the GPU, so it is for
captures and tests, not for every frame. The library has no depth or occlusion queries: a port whose game reads the
framebuffer back with `GXPeekZ` or similar handles that read itself.

## Resolution, widescreen and the game's 2D

### Logical coordinates and the render scale

A port records views in logical coordinates: the console's framebuffer, `sl_render_desc.width` by `height`, such as
640 by 480. The GPU sink draws the main target at the render scale, a whole number of pixels a logical pixel, or at
a followed window's own size; viewports, scissors and copies stay in logical pixels, and the frame hash is the same at
every scale. The main target is at most 16384 pixels a side. A window bound to the video settings picks the scale, the
supersampling and the dynamic resolution
([How the picture follows the window](video-settings.md#how-the-picture-follows-the-window)).

### Widescreen and anchors

On a display wider than the game's frame, the main target gains an even number of logical columns, half on each side:
640 by 480 at 16:9 is 854 by 480. `sonar.video.widescreen` off keeps the game's size, with bars beside it. Each view's
`anchor` says where it goes:

| Anchor | A view | A draw in a stretched view |
|---|---|---|
| `SL_ANCHOR_CENTER` (0) | At its logical size in the middle of the display | As the widened projection shows it: 3D sees further to the sides |
| `SL_ANCHOR_LEFT`, `SL_ANCHOR_RIGHT` | At its size against that edge of the display | Against that edge of the widened viewport, at its shape |
| `SL_ANCHOR_STRETCH` | Widened across the display: viewport and scissor stretched, projection widened, vertical field of view kept | Stretched across it, as the game drew it |

A row, `SL_ANCHOR_TOP` or `SL_ANCHOR_BOTTOM`, may be joined to a column with `|`, as in
`SL_ANCHOR_RIGHT | SL_ANCHOR_BOTTOM`. The display adds no rows, so the row only names the row the UI scale holds still.

So a port has three kinds of view:

- **A scene,** stretched: the camera's view of the world, which has more to show at the sides.
- **A frame,** at its logical size, centered by default: a port that marks nothing draws every view this way, with
  bars beside the game on a wider display.
- **2D,** flagged `SL_VIEW_2D`: the game's menus, text and HUD, placed by its anchor and scaled by the UI scale.

A frame's clear needs a view of its own: a view clears only inside its viewport and scissor, so a clear carried by a
centered first view leaves the added columns black. A stretched view with no viewport, no scissor and no draws, both
clear flags and an identity camera clears the whole display, as GX's copy clears the whole EFB.

### Marking views

A kit decides each view's kind from what its middleware knows. Two pure helpers, which need no running module, help
where a middleware gives a view no more than a projection, a viewport and a scissor:

- `sl_view_default_anchor(view, width)` returns `SL_ANCHOR_STRETCH` for a perspective view that spans the logical
  width, and `SL_ANCHOR_CENTER` for every other view: an orthographic one, laid out against the frame in pixels, or one
  of part of the width, such as a model in a menu's box.
- `sl_view_spans_width(view, width)` says whether a view's viewport and scissor reach both sides of the logical width,
  whatever its projection. A kit uses it to stretch what covers the frame from edge to edge, such as a fade's
  rectangle, across a wider display.
- `sl_anchor_of_rect(x, y, width, height, frame_width, frame_height)` gives the anchor nearest a rectangle, by the
  thirds of the frame its center is in: `SL_ANCHOR_LEFT` or `SL_ANCHOR_RIGHT` in the side thirds, joined with
  `SL_ANCHOR_TOP` or `SL_ANCHOR_BOTTOM` in the top or bottom third. A kit or port marks a HUD window by it where the
  game places the window by a position on the console's frame, so a status in a corner keeps to the display's corner.
- `sl_view_tie_to_rect(view, x, y, width, height, frame_width, frame_height)` ties a view to a rectangle of the
  game's 2D: the view takes `SL_VIEW_2D` and that rectangle's anchor, so a 3D view the game draws inside a HUD window,
  a radar's map, an area map or a portrait, is placed and scaled with the window around it. Its camera, viewport and
  scissor stay as given ([The game's 2D and the UI scale](#the-games-2d-and-the-ui-scale)).

A port marks through its kit only the few elements only the game knows, such as a clock that belongs in a corner. The
JSystem and emu64 kits mark their middleware's 2D themselves ([Kits and formats](kits-and-formats.md)).

### The game's 2D and the UI scale

A view flagged `SL_VIEW_2D` is the game's 2D. The GPU sink draws its logical frame at the UI scale
(`sonar.video.ui_scale`, 50 to 150 percent) about the point its anchor holds:

- the left edge at the display's left edge for `SL_ANCHOR_LEFT`, the middle column at the display's middle for
  `SL_ANCHOR_CENTER`, and the right edge at the display's right edge for `SL_ANCHOR_RIGHT`;
- the top row for `SL_ANCHOR_TOP`, the bottom row for `SL_ANCHOR_BOTTOM`, and the middle row with neither.

The viewport and scissor are moved and scaled while the projection stays as given, so everything the view draws scales
together, and views of one anchor stay in register: a menu's orthographic view, its rectangles and the views of its
models. On a stretched view the flag does nothing. A draw anchored left or right in a stretched view, HUD drawn in a
view of the world, scales the same way against the display's edge.

Above 100 only what stands at a corner grows: a view or draw anchored `SL_ANCHOR_LEFT` or `SL_ANCHOR_RIGHT` and
`SL_ANCHOR_TOP` or `SL_ANCHOR_BOTTOM`, the HUD a game sets in the display's corners. Everything else is drawn at 100,
as a layout made for the frame's height has no room to grow on a display of that height. What a grown corner places
past the display is cut at the target's edge, and in the 2D layer at the edge of the window's picture.

A view can be drawn at a UI scale of its own instead, 50 to 150 percent, and moved by whole logical pixels after it
(`sl_view_desc`'s `ui_scale`, `ui_offset_x` and `ui_offset_y`). 0 is the rule above. The null sink reports a scale out
of range, and a scale or offset on a view that is not a placed view of the game's 2D, which the GPU sink draws without
them. A port or kit does not choose them itself: `sl_panel_layout` does.

### A game's windows: the HUD and the menus

`sl_panel_layout` (`sonar/render/frame.h`) is the rule a game's windows are drawn by on any display and at any UI scale.
Each frame, the port or kit gives it each root's windows as the game rests them on its logical frame, marked only by
what they are: a menu's window (`SL_PANEL_MENU`), opened on the player's call; a HUD window, shown through play, which
holds its place when it was open and drawn last frame (`SL_PANEL_SHOWN`); or one placed in the scene's frame, a speech
balloon (`SL_PANEL_ALONE`). It gives back a place for each window, the anchor, UI scale and offset that the views its
draws open are tied to. A port lists no windows, positions or offsets of its own.

- Windows that touch or stand within 10 logical pixels are one block, which moves and scales as one, anchored as its
  first window rests in the frame (`sl_anchor_of_rect`). At 100 any windows join; at any other scale only windows of
  one kind, the HUD's or the menus'.
- The HUD follows the display's rule above, the setting at the corners, and is never moved: it stays still when a
  menu opens.
- The menus are drawn at a scale of their own, never under 100, the game's size, and at most the setting and 150: the
  greatest at which every menu's block finds a place on the display clear of the HUD windows that hold one and of the
  menus before it. A block that would overlap is moved by the fewest whole logical pixels that clear it. At 100,
  where no block moved alone finds a place, the blocks are moved together, the fewest pixels in all, in a bounded
  search; one that still finds none stays where its anchor puts it. The fit is only a guard against overlap: below a
  setting of 100 the menus are at 100 beside a smaller HUD, as large as the console drew them.
- A HUD window open with nothing drawn, closing, or under a menu's block's middle, as a palette the menu opens over,
  holds no place.
- A window of no size, one a callback draws, takes the menus' scale while a menu is open; a balloon takes the display's
  rule and the frame's middle.
- At 100 every block follows the display's rule: the console's layout on any display.

What the game draws outside its windows, a press's flash, takes the place of the block it falls in since the frame's
`sl_panel_layout_begin` (`sl_panel_layout_place_rect`), and a menu's backdrop and the scene a menu moves follow the
menus' scale (`sl_panel_layout_menu_scale`). Laying a run out again costs a comparison when the windows and display are
as one of the last four. The layout needs no render module; `tests/unit/core/panel_layout_test.cpp` proves the rule on
4:3, 16:9 and 21:9 displays at the scales 69, 100, 120 and 150 without a game.

At 100 every element is at the game's size; with widescreen off every element is at its place on the console, and the
UI scale still applies. A 2D view's clear covers its scaled canvas only, and scaled 2D has no filter of its own: it is
sampled by its material's filter.

### A view's edges

`SL_VIEW_EDGES`, with `SL_VIEW_2D`, marks a view of the game's 2D whose content reaches the frame's left or right edge:
the full-width rules and bars of a menu, which carry no artwork. On a display wider than the logical frame, the view's
viewport and scissor reach the display's sides. A vertex within one logical pixel of the frame's left or right edge is
drawn at the display's edge, so a rule from a join in the frame to the frame's edge runs on to the display's. A vertex
past an edge moves as far as the edge does, so it stays as far past it and is still clipped, as a window sliding in
from past the frame is. Every other vertex is placed as the view's anchor and the UI scale place it, as without the
flag, so the joins stay on the text they frame.

The test is made on the vertex's place in the logical frame, after its projection, the game's 2D projection with w 1,
and before the view's place. At the logical width, with `sonar.video.widescreen` off, on a stretched view or on a view
without `SL_VIEW_2D`, the flag does nothing; the null sink reports it on a view without `SL_VIEW_2D`. The view's clear
covers the display's columns too. The GPU sink folds the view's place into the clip transform and draws its meshes and
particles through a vertex shader variant of their own, on a pipeline key bit of its own; a view without the flag draws
through the same shaders' bytes as before. Where a draw has no specialized pipeline yet, such as before its first
specialization or with specialized shaders off, its vertices are placed as without the flag, in the wider viewport.

### The 2D layer

Views of `SL_TARGET_LAYER` draw over the main target in each window, at the window's resolution, after the post chain
and before the overlay. Their viewports and scissors are in the main target's logical pixels and placed as there, so
text and icons drawn there stay sharp at any render scale and are never blurred by upscaling. The layer has no depth,
its views clear color only, and nothing copies from it.

### Culling at the wider edges

A game culls what lies outside its own frame, so on a wider display objects at the new edges can be missing. A port or
kit can widen the cull for drawing only. `sl_render_get_widening` gives how much wider than the logical frame a
stretched view shows: the display's logical columns over the logical width, 854 / 640 at 16:9, and 1 at the logical
ratio, with widescreen off and on the null sink. Where the game culls what lies past a clip x over w of 1, the hook
draws what lies within the widening, and leaves game code its own result, since many games decide what is simulated
from the same check. The value changes only at the bound window's `sl_window_frame_begin`, never in the middle of a
frame.

### The target's layout

`sl_render_get_target_layout` gives the main target's layout as the latest present left it: the logical size, the
added columns, the whole scale copies are made at, the UI scale, the draw scale and the region drawn at it, and the
target's size. It is what finds the game's frame in the pixels `sl_render_read_pixels` gives.
`sl_render_get_target_size` gives the target's size alone.

## Distance and detail

On the console a game's draw distance and detail are fixed by its own code: it hides what lies past a distance from
the camera or a player, picks a level of detail and hides the edge with fog. One setting changes the first for
drawing only, `sonar.video.draw_distance` ([Distance](video-settings.md#distance)): `game`, the default, keeps the
game's distances, and `far_plane` draws what the game hid by its distance out to the view's far plane. The library
does not change the level of detail, the fog or the far plane.

The game makes the decision, so the port supplies the hooks, at the functions where its game decides: a test of a
distance, a fade by distance, a list of what is near. `sl_render_get_draw_distance` gives the hooks the setting as a
factor on the game's distances, 1 for the game's own and `INFINITY` for the far plane, and like the widening it
changes only at the bound window's `sl_window_frame_begin`. A hook returns two results. Game code keeps the game's,
from the original camera and distances, since many games decide from the same test what updates, what a player can
reach or what an enemy sees. Drawing takes the other: what lies within the game's distance times the factor, and never
past the view's far plane, where the GPU clips anyway.

This is the draw-only mode: the simulation is unchanged, provided the code that runs only for the drawing result
writes no state the simulation reads. A game's draw function often decides inside itself and writes its own object's
state, such as a flag that it was seen or a fade's step, and some write elsewhere, such as the random numbers' state.
A port's seam can save that state before such a draw, put it back after, and run the game's draw again for the game's
result with its draws dropped, so the game keeps what its own draw writes; what it cannot put back it names. The
check is two runs of the same presses, deterministic, one with the setting and one without: the port's state hashes
(`sonar/dev/state.h`) of what the simulation reads are the same at each tick. A draw-and-update mode, where what the
game hid also updates, changes the game's behavior and is not built.

What else the library gives is the widening for culling hooks
([Culling at the wider edges](#culling-at-the-wider-edges)) and three texture detail settings for every game,
`sonar.video.mipmaps`, `sonar.video.anisotropy` and `sonar.video.lod_bias`
([Shaders and textures](video-settings.md#shaders-and-textures)). A port marks nothing for them.

## Post-processing and upscaling

The GPU sink runs the main target through a post chain on its way to each window, in this order:

1. **Antialiasing** of the main target at its own resolution: none, SMAA, or SMAA at its ultra preset.
2. **Upscaling** into the window's letterbox: bilinear, point, sharp bilinear, area, bicubic (Catmull-Rom) or AMD
   FidelityFX Super Resolution 1 (EASU).
3. **Sharpening** of the upscaled image: none, or FSR 1's RCAS at a sharpness from 0 to 1.

The 2D layer and the overlay are drawn after the chain. The chain belongs to the sink, so every window shows the main
target through the same chain. A window bound to the video settings sets it from `sonar.video.antialiasing`,
`upscale`, `sharpen` and `sharpness`, along with multisampling, supersampling and dynamic resolution
([Edges and the post chain](video-settings.md#edges-and-the-post-chain)). Without a window, `sl_render_desc.post`
gives an `sl_post_desc`.

No temporal effect is built: no stage reads a previous image or the motion between frames, and there is no temporal
antialiasing or temporal upscaler.

## Enhancements

The Liberty tier's effects and lighting work for any game from what its frames already state. Each is a video setting,
off by default ([Effects and lighting](video-settings.md#effects-and-lighting)), and with each off the frame draws as
without it. None changes the frames or their hashes.

### Bloom and ambient occlusion

Bloom and ambient occlusion are drawn into the main target once a present, at the effect point: before the first view
marked `SL_VIEW_2D` that follows a view marked neither that nor `SL_VIEW_OVER_SCENE`, or after the last view where
there is none. They read the scene view, the last view before that point that is marked neither and has a perspective
projection, and apply within its pixels; a present with no scene view draws neither (`effects_unplaced` in
`sl_render_get_stats`). A port whose kit marks its 2D views therefore keeps the HUD out of the bloom and the occlusion.
The views marked `SL_VIEW_OVER_SCENE` that come after the first view of the scene and before the point, what a kit
draws over the finished scene (a flare, a glare, a particle's sprite the game projects itself, a fade), are drawn at
the point after the effects, in their order, while the scene's views between them keep their places before it: the
occlusion would otherwise darken a fireball's sprites in the middle where the floor under them is occluded, and the
characters drawn after a sprite would lose theirs if the point moved before it. One that a copy, a clear or a view
that is neither marked nor in perspective (a fade or a bar across the scene) follows before the point stays where it
is. The draws the frame classes as the HUD's ([Draw classes and rule files](#draw-classes-and-rule-files)) in the
other views from the first view of the scene on are drawn at the point too, wherever their view is, in their views'
order among the views over the scene, and the views' other draws where they are: a game's markers drawn in perspective
among the scene's views take neither the occlusion nor the bloom. A view's own clear stays before its HUD draws; what a
copy, a later clear or a fade follows before the point stays where it is. While bloom or the occlusion is on, the
frames' draws are classed.

Bloom takes only what a pixel has over a threshold, 0.8 of white by default. A pixel whose largest channel is `e`
over the threshold gives `e * e / (e + knee)` of its color's light, and a pixel at the threshold or under it gives
nothing. So a light floor or wall stays as it was at any strength, and only lamps, sparks and other near-white parts
glow into what is around them.

The occlusion works from a w a texel at half the scene view's size, at most 1280 texels across. Each texel holds the
nearest surface among all the pixels it covers, the mean w of those within 1/20 of the nearest, so a cut-out's leaves
or a fence that moves by less than a texel leaves the texel's w as it was; and each pixel takes the darkening of the
texels about it bilinearly, from those whose w is within 1/20 of its own, or from all of them where none is, so sloped
ground shows no texel steps. Each texel also holds the share of its pixels that its surface covers: a pixel counts in
full within the occlusion's reach behind the nearest, less as it lies farther, and nothing at twice the reach or on
the sky. The estimator weighs each texel it samples by its share and darkens a texel by its share of the occlusion, so
leaves smaller than a texel at a canopy's edge darken the less the less of it they cover, which changes little as they
move, where the texel flipped between a leaf's whole darkening and none. The texels an outline crosses, of a near
surface against a far one, darken by their share too, a rim a texel wide lighter than the surface inside it.

A scene view that continues from the last present, as the camera's blend pairs views (`sl_view_desc.id`), keeps its
occlusion. Each texel takes 85% of the darkening the last present had at the same surface: its place there from its
pixel and w through the last present's camera, read from the texels whose w matches the surface's w then, and kept
between the least and the most darkening of the texel's own surface about it this present. The estimator turns its
pattern of taps at each present whose camera moved and keeps it while the camera stays. So what changes from present
to present as the camera moves, the estimator's few taps and a crease's texels taking its nearer or its farther side,
averages out over about seven presents instead of shimmering; a still camera draws the same picture present after
present; and ground a character walks off follows at once. A view with no previous, the first present with the
occlusion on, or one after the scene view's size changed draws that present's alone.

The occlusion costs GPU time while it is on: it reads every pixel of the main depth once a present, four gathers a
texel, then the texels' w and share at each of the estimator's taps, the darkening in the blur, the blend with the
kept darkening, and the full-size blend. With it off, none of this is drawn or read, and nothing is kept.

`sl_render_set_effects_tuning` tunes them for the game: bloom's threshold and knee, the strength of each bloom level,
the occlusion's radius, strength and fade, and how much of a prelit draw's color a shadow takes
([Lighting and shadows](#lighting-and-shadows)). Each field of 0 keeps its default.

```c
sl_effects_tuning t = {SL_SIZE(sl_effects_tuning)};
t.bloom_threshold = 0.9f;    /* only the parts nearest white glow */
t.occlusion_radius = 0.03f;  /* as a share of the scene view's height */
sl_render_set_effects_tuning(&t);
```

It applies from the next present, also while a window's settings choose the effects, and returns
`SL_ERROR_UNSUPPORTED` on the null sink. Main thread.

### Lighting and shadows

Per-pixel lighting sums the game's own lights at each pixel instead of each vertex. Made normals give normals to meshes
made without them, so per-pixel lighting has something to light by. Added lights make draws that glow, a lamp or a
fire, light what is around them. Shadows cast real shadows from the key light, the brightest of the frame's distant
lights, in place of the game's blob shadows. All four need native shaders; on a device without them, the settings are
unavailable.

Made normals are made with each mesh that has none of its own, on a device that draws native shaders, whether the
setting is on or off, and read only while it is on, so that turning it on lights the meshes already made as those made
after. They cost a few microseconds of the game thread a mesh as it is made, and 12 bytes of GPU memory for each vertex
its vertex buffer has room for. A made normal points to the side its triangles' winding gives, and a game may take
either winding for the front (GX's is the other of core's); a pixel that shows its triangle's back turns it, so it
points to the side seen.

What gives light is what the game says gives light, never a list of textures, models or areas. Three sources give it:

- **The scene's glows.** Unless a rule file says otherwise ([Draw classes and rule
  files](#draw-classes-and-rule-files)), a draw whose material adds its color and lights no channel: every such effect,
  a game's own per-frame meshes and particle sets among them; every such part of the world that moves, an object's
  glow such as a door's panel or a switch; and every such static part of the world that its material fogs, the glows
  a map's maker set in it, such as a lamp's halo. A static unfogged one, a beam or a shaft of light seen from afar,
  gives none.
- **A kit's light records.** `sl_frame_scene_light` adds a point light the game's own data says gives light: a lamp a
  map places, a spell's or a blast's light, an item's glow, a character's light turned to a spell's color.
  `SL_SCENE_LIGHT_FIXED` marks a map's lamp. A radius of 0 takes the reach the library gives a glow of its kind, 11
  meters for a fixed light and 5 for one that moves, by `world_meter`, so a kit gives the game's data and no rule.
  `SL_SCENE_LIGHT_OWNER_ONLY` marks an actor's light, a charge or an aura that lights the one who has it and not the
  floor around: called inside an owner (`sl_owner_begin`), it lights only the draws recorded in that owner in the frame
  and in the owners nested in it, as pso-rewritten's actor lights light their own actor. A kit gives it in a
  transform of the actor's (`xform`, `SL_XFORM_LERP`) so that it moves with the actor at any frame rate. Each such
  owner, up to 15 a frame, takes a copy of the lights' header that bins its own lights with everyone's, and its draws
  read that copy; the shader is the same.
- **The console's own lights.** A positional light of the game's (`sl_frame_light`) that a drawn draw binds, one whose
  distance attenuation falls and that is no spot, already lights the draws' lit channels by GX's vertex lighting; it
  lights the prelit surfaces of the world too, out to where its attenuation, k0 + k1 d + k2 d^2, is 32.

The lights follow pso-rewritten's. A glow's light is the color its draw shows at its lighting channels' colors and at
each texture's glow, in linear light. A channel's color is its vertex colors' mean, or the draw's material color where
the channel takes it from the draw (`sl_combiner_params.material`), a lit channel's as fully lit; a texture's glow is
the mean of the light its texels add, red, green and blue times alpha decoded by the power 2.2, each weighted by its
luminance, so that a glow sprite lights with its bright core's color and not one its clear edge dims. A static glow of
the world's, a fixed light such as a lamp, gives 0.6 of that light and reaches 11 meters, a dim one less, its peak's
square root against 0.6's, down to 0.4 of it, and one whose peak is below 0.01 gives none; a glow that moves, an
effect's or a spark's, gives its texture's glow times its tint as the tint is (the color it shows over a white
texture) and reaches 5 meters, and one wider than that, a flash across the screen, gives none. A meter is
`sl_render_desc.world_meter` of the game's units; without it a light reaches four times the largest side of its draw's
box, a particle set's at least four times its largest particle, a static one's twenty times. A draw of triangles that
lie in groups apart from each other, the halos of a map's lamps that share one material or the sparks of an effect in
a game's per-frame mesh, gives a light at each group, up to 32: a triangle joins the group whose center is nearest its
own within twice the draw's mean longest side of a triangle, and a group of vertex colors of its own lights with the
color it shows by them. A mesh made ahead's groups are found once, a per-frame mesh's each frame. A light's coverage
is its glow's area against a fifth of its reach, squared, to at most 1.

A light is placed in the space of its view. A game may draw one scene in several views that share a lens (the same
target, projection and viewport), the world by the scene's camera and its effects by a camera that does not move,
their vertices in eye space already; each such view takes the light at its place as the eye sees it, so a spell's fire
lights the floor it flies over. The 256 brightest at the camera are kept a frame, each its brightest part times its
coverage over 1 + (d/r)^2 at distance d from its view's camera. Lights of one view and kind within half the smaller
reach of each other are one, at their places weighted by their brightest part times their coverage, its color their
colors times their coverages over the coverages' sum or 1, its reach the largest of theirs, and its size the sphere
about its place that holds each of theirs: a glow drawn in several layers, or a fixture of several halos, lights as
one, and many small sparks light as one glow of their area. A light
falls off as w^2 / (1 + 8 (d/r)^2), where w = 1 - (d/r)^4 and r its reach: near the inverse square of the distance,
and 0 at its reach.

The lights add in linear light. A lit channel's color gains its material's color times their light, as one more of the
game's lights would give; the console's own are in its sum already. That sum stays where the console makes it, at the
vertices, as pso-rewritten keeps the console's vertex lighting and adds its own lights at each pixel: added lights alone
change no pixel where none of them reaches, and leave the console's balance of light and dark as it was. It moves to
each pixel only where per-pixel lighting or shadows move it, or where a lit channel takes its material color from the
vertices, whose color then cannot be told from its light; such a channel, whose vertices hold its paint and its
shade together, gains their light in full, as pso-rewritten's surfaces leave their paint out of what they reflect.
Every triangle of the world, a character or water whose material has a channel receives them, whichever way it faces,
floors, walls and ceilings alike, by no list of surfaces: by its mesh's own normals, by made ones while normals are
made, or else by its face's, found at each pixel from how its points move across the pixels. A prelit surface of the
world, one whose material lights no channel, has colors that hold the light its maker baked, which the map's lamps
were part of: a fixed light adds by how lit they are, half where their luminance is 0.3 or more, less below, none
where they are black, where the lamp's light did not reach. A light that
moves, an effect's or a spell's, and the console's add in full, so a fire or a spell lights a dark floor. A bright
surface, whose colors are near white as a daytime map's are, would lose the light at the color's clamp: where the sum
passes it, what the surface's stages make of the color is scaled by the sum over the clamped color, as its texture
times the unclamped color would be, so a spell lights a sunlit floor too.

Each added light, a glow's or a kit's, shines on a surface too, as pso-rewritten's do: GGX's specular light, with
Smith's height-correlated visibility and Schlick's Fresnel, of a surface of no metal (a reflectance of 0.04) at a
roughness of 0.6, the light a sphere 0.03 of its reach across, which widens the highlight as it nears. It adds to the
pixel's color in linear light, after the surface's stages and before the fog, a fixed light's on a prelit surface by
how lit its colors are (wholly from a luminance of 0.3), and leaves a pixel no light reaches as it was. The console's
own lights give none: GX lights with them already, by its own highlights where the game asks for them.

What casts a shadow and what receives one follows how the game lit each draw:

- **A character** always casts.
- **A part of the world the game lights**, one whose material lights a channel, casts.
- **A prelit part of the world**, one whose material lights no channel because its shade is painted into its colors
  and textures, casts nothing: it would shadow a world its maker shaded already. It still stops a shadow that would
  fall past it: where it lies between a caster and a surface, back from the caster toward that surface by more than a
  few of the cascade's texels, the light the caster would keep from the surface is kept by the world already, and the
  shadow is not drawn there. A lit door the game parks inside a prelit wall so throws no shadow through the wall onto
  the floor beside it, while a character under a prelit roof keeps its own.
- **Every world, character and water draw receives.** A lit one loses the key light's share of its lighting where its
  surface faces the key light, as the maps see it: a face turned from the light, which the maps show in its own shadow,
  keeps the share the game's normals give it, since those may face the light where the face does not, as a box's
  smoothed across its corners or a slope's do. A prelit one loses a share of its color where its surface faces the key
  light: the key light's share of the light of the lit
  draws it lights, its luminance against their mean ambient's, or a half where none are, unless
  `sl_effects_tuning.shadow_prelit` sets it. So a character's shadow falls on a prelit floor as it does on a lit one,
  as dark as the scene's own lighting makes it.
- **A draw lit by distant lights other than the key** receives through them. A game may light each of its characters
  by a distant light of its own rather than by the scene's, as Phantasy Star Online lights its players, its people
  and its enemies. Where none of a draw's lights is the key, each of its distant lights stands in for the key: it
  loses, where the maps shadow the key light, the share the key would give, the cosine of the surface's normal to the
  key light. So a person standing in a building's shadow or another's darkens as the ground does, a face turned from
  the key light keeps its light, and a near light, a lamp's, is never shadowed.

The key light is a distant one that rises at least about 12 degrees over the camera's level. It stays the key from frame
to frame until another is 1.25 times brighter, also across a frame drawn only up to a copy that no present shows, so a
light a little brighter does not take its place when a frame is dropped. A scene whose distant lights all lie to its
side or below, such as Phantasy Star Online's Dragon arena, has the sky stand in for it: a light straight down, whose
shadow takes 0.6 of a lit draw's ambient light and 0.6 of the ambient's share of a prelit one's color, so that
characters keep a soft shadow on the ground they stand on. Under the stand-in only characters cast: the world around
such a scene, its walls, rocks and roofs, encloses it, and its shade is the game's; its shadow straight down would lie
over the floor and the far walls as a dark shape that slides as the cascades follow the camera.

The first cascade fits the casting character nearest the camera whose center is in view, so that a character the camera
stands in or passes beside does not shrink it around the camera (only where none is centered, the nearest whose bounds
reach into view): it ends at twice that character's far side, rounded up to a quarter power of 2, and the others grow
from it to the far by one ratio. A shadow's edge is as soft in the world however far the camera stands: under a key
light a thirtieth of that character's size at `low`, and half as much at each level above it, whose maps are twice as
many texels a side, so each level filters across as many of its first cascade's texels and draws the shadow sharper;
under the sky close to half of that size at every level, the sky's spread. It is at least 1.5 texels of its cascade; a
point is offset along its normal by the larger of it and a texel, and a ray starts off it by a share of that size.

That fit holds while a walk goes on, so the shadows do not change their texels or their softness every few steps. The
character, known by its owner, stays the one fitted to while its center stays in view, even when another comes nearer.
The split, and with it the size the softness and the offsets follow, changes only when the one wanted is more than two
quarter powers of 2 from it; another character fitted to within that keeps them. That size is the character's at the
nearest quarter power of 2, so a pose's few hundredths do not change it from one fit to the next. When the fit does take
another size, as its character leaves the view and a smaller or larger one is fitted to, the softness and the offsets go
from the old size to the new over eight ticks of the frames' clock, evenly in its logarithm, rather than in one present;
at a cut of the view, marked or found ([Snapping](time-and-frames.md#snapping)), at once. A cut the frames neither mark
nor show eases like any other change. Where no character is in view, the last fit stays.

Shadows turned on while the game runs fit from that frame to the nearest character, where a start keeps the one it has
held since its first frames. The two draw alike when both fit the same character at the same split and size. They differ
while the start holds a character that is not the nearest at the change, as when one fitted to earlier stays in view
while another is nearer, until the start's fit lets it go; and while the start's held split or size is within those
quarters of what the frame of the change picks but not the same.

A game that draws its own shadow, a projected one from a shadow map it renders and copies, marks that view
`SL_VIEW_SHADOW_MAP` at its seam. While shadows are on, core hides that view's draws, so the copy holds its clear and
the game's shadow is none, and the scene has one set of shadows; with shadows off the game's shadow draws as the game
drew it.

A game whose whole world is prelit so has its characters' shadows on the world and none from its walls and trees. A
rule file's `+casts_shadows` makes a prelit draw cast, and `-receives_shadows` keeps a draw as the game shaded it
([Draw classes and rule files](#draw-classes-and-rule-files)).

Shadows cost GPU time while they are on: each pixel that receives reads the shadow maps 4 times at low, at medium and
high 12 times more at a shadow's edge, and 4 times more where one cascade blends into the next; and where a shadow
falls, a map of the prelit world 5 times more, which the prelit world is drawn into once more for each cascade, at half
the maps' side. With shadows off, nothing of them is drawn or read.

At `rays` (`SL_SHADOWS_RAYS`), on a device with ray queries, no maps are drawn. Each pixel that receives traces rays
from its surface toward the key light through the scene of rays, against the draws that cast, and loses the light by
the share of them that meet one: the same receivers, casters and darkening as the maps', the same blob shadows hidden,
and the same stop at the prelit world: a ray that meets a caster is traced again for the nearest thing that occludes,
casting or not, and the caster counts only where it is no farther than that, by a thousandth of its distance, so a
prelit wall, floor or ceiling met first keeps the caster's light from the surface as the maps' prelit map does.
The rays spread over a disc turned at each pixel as the maps' taps are, 0.02 of their length to the side under a key
light and 0.15 under the sky, so that a shadow is sharp where its caster meets the ground and softens the farther it
falls, as a real one does, and as sharp at the far plane as at the camera. Each starts off its surface along its
normal by 0.002 of its distance from the camera, at least a sixtieth of the nearest casting character's size, so that
a surface does not shadow itself. 4 rays a pixel, and 12 more where those 4 disagree, at a shadow's edge; a ray that
meets a caster costs two more queries, the nearest occluder and a caster up to it. Only what
the game drew in views from the main camera that frame casts: a caster it culled, behind the camera, casts nothing.
The scene of rays is made when the render module starts while rays are chosen, by the settings file or the command
line, or while `SL_RENDER_RAY_SCENE` asks for it. Chosen later, it is made at the next frame from every live shape,
from the data each keeps, and traced from the present of that frame on, as from a start's first present; it is dropped
at the first present after rays are no longer chosen, unless `SL_RENDER_RAY_SCENE` asks for it. The device is made
with ray queries wherever the library is built with them (`SONAR_SDL3_RAYS`) and the GPU has them, so that rays can
be chosen at any time; on a device without them, shadows draw at medium, which the log says once.
`SL_RENDER_FEATURE_RAYS` says whether the device can trace, and the overlay marks the `rays` choice unavailable with
the reason where it cannot.

With added lights on, `rays` shadows them too, which the maps do not. Each pixel an added light reaches traces one ray
toward it, started off the surface as the key light's are, in a view with a key light or none, and takes none of its
light, diffuse and highlight, where the ray meets a draw: a hard shadow, so that a fire's or a lamp's light stays on its
side of a wall. The draws that stop these rays are those that cast, and the opaque parts of the world that write depth
even where their material lights no channel: a prelit wall's baked colors hold the lamps its maker placed and none of
the added lights, so it stops them as it would the light it was shaded for. A rule file's `-casts_shadows` keeps a draw
from stopping them. Nor does a layer, a flat cut-out of the world laid on a flat solid part of it, a floor's painted
marks or a wall's grime: under the same transform, along the same thin axis, within a tenth of a meter of it by
`world_meter` (a hundredth of the surface's size where that is 0) and over it. Its pieces would shadow the surface they
lie on by their own marks, and that surface stops what would pass them, so neither these rays nor the key light's stop
at a layer. A glow is an area light: a ray stops short of its light by the glow's size, the sphere around it, half its
box's diagonal, and a merged light's by the sphere about its place that holds each of the glows it merges, so that a
panel's glow is not shadowed by the floor or the lintel it sits in. Where it is more, a ray stops short by the light's
source sphere, 0.03 of its reach across, or by half a meter by `sl_render_desc.world_meter` (none where it is 0), so
that a light inside what carries it, an actor's light at its center or a lamp in its glass, is not hidden by it. A light
within that of a surface lights it unshadowed. A light of its owner alone (`SL_SCENE_LIGHT_OWNER_ONLY`) lights its owner
from within and is not traced. At every other level the added lights are unshadowed, as before, and their shader modules
are the same.

A cut-out caster, a leaf, a fence or a grate whose holes the game cuts by its alpha test, casts by its holes under
rays as under the maps, also where the game tests its alpha after the depth (GX's early depth): its color keeps the
depth of what the test discards, but the light passes the holes all the same. Such a draw goes into the scene as not opaque, and a ray that meets it finds the alpha the
material's test would have read at that point and goes on through where the test fails. The alpha followed is a
product, as the combiner's alpha units make it: at most one texture's alpha at the mesh's first coordinates, as they
are or through a matrix, the vertex's alpha, and constants (a konst, a register's start, a channel's material alpha,
the draw's color), read from the material once, when it is made (`ray_cutouts.cpp`). A material whose alpha is more
than that, a texture copied from the screen or in BC7, or coordinates projected or made from normals or
positions, leaves its draws out of the shadows under rays. Each texture's alpha is kept once, when it is made, on a
device with ray queries, whether rays are chosen or not, so that a scene made then or later holds it: one byte a texel
at the nearest texel, every 2^k-th column and row where a side is larger than 256, in one buffer the receivers read.
A texture pack's replacement is tested by its original's alpha.

### Reflections

Reflections need native shaders, like lighting and shadows. What reflects is found from what the frames already
state, with no list of a game's assets:

- **Water** that is flat and level ([Draw classes and rule files](#draw-classes-and-rule-files)), sharp, at all of
  Fresnel's share.
- **A glossy surface**: an opaque part of the world that writes depth, at any angle, a floor, a wall, a pillar or a
  machine's panel alike, at the gloss its own data gives it. Where its maker gave it a shine, that shine is its gloss:
  its environment maps (textures at coordinates its material makes from the normals) and its specular channels (a lit
  channel whose lights attenuate as specular light does, at a material color the game sets) give a share of the color
  the draw shows, found from its textures' means as an added light's color is
  ([Lighting and shadows](#lighting-and-shadows)); the surface reflects at 0.3 roughness, taking at a grazing angle,
  its most, that share, or all of Fresnel's where that is less.
  Any other takes its paint's. A texture's paint is measured once, when it is made: its luminance on a grid of at most
  64 cells each way, and the mean difference between each cell and its neighbours over the mean luminance. Polished
  stone and panels read low, grass, soil and rock high. The busyness gives the paint a roughness: 0.45 at or under
  0.03, rising on a smoothstep to 0.95 at 0.15. A surface whose paint is under 0.75 reflects at its paint's roughness,
  taken to the nearest of 0.45 and 0.6, as pso-rewritten reflects a surface it has not reviewed, and at its paint's
  gloss, all of Fresnel's share at 0.45 falling evenly to none at 0.75: busier paint shows less, and blurred. Smooth
  paint says only that no grain was painted, not that the surface is polished: paint alone is never as glossy as a
  shine its maker gave (0.3), nor as pso-rewritten's polished class (0.08 to 0.3), whose floors read as glass.
  One with no plane to mirror (below), a wall or a pillar, takes a step more roughness, to 0.6. A surface whose most,
  its gloss times Fresnel's share at a grazing angle at its roughness, is under a 32nd does not reflect: it would cost
  the reflections' draws and show nothing. A character, an effect or a blended draw does not reflect.
- **A draw a rule file marks** `+reflective` ([Draw classes and rule files](#draw-classes-and-rule-files)), sharp, at
  all of Fresnel's share.

No draw that reads a copy of the frame reflects, water or not: the game draws its own reflection or refraction there,
from its own copy, and the enhancement would draw a second one over it. The rule covers refraction too, a copy read
to bend or warp the scene behind a surface (glass, a heat haze), where a reflection would not double anything: a copy
of a mirrored view and a copy of the main view are not told apart, so either stands the enhancement aside. A copy
whose latest source was a view marked `SL_VIEW_SHADOW_MAP` holds the game's shadow map, not the frame: a floor its
shadows fall on reflects as before.

A reflective draw takes its share of Fresnel's of what it reflects at its angle to the view and its roughness (Karis's
analytic environment term): water's (f0 0.02) for water, a dielectric's (f0 0.04) for any other, times
`sl_effects_tuning.reflection_strength`. Seen from above, a floor shows its own paint with a faint reflection; at a low
angle the reflection grows, and a rougher floor's grows less. Water and a draw a rule file marks are sharp, true
mirrors. A glossy surface also takes 1 less its roughness, polish over paint rather than glass, and reads what it
reflects blurred, at its roughness squared times the levels of a full chain of what it reads, the mirror's or the
march's; only the levels the roughest reads are made. A glossy wall seen face on shows its own paint with a faint,
blurred trace of the room; seen along it, more. Water's ripple moves what it reflects: where a stage's indirect read
offsets the coordinates of what it samples, the mirror and the march are read as far off on the screen as that offset
moves the texture there, at most a 64th of the target each way.

Flat and level are read from a mesh's shape, found from the data each mesh keeps while it lives, so reflections turned
on later find the meshes made before as those made after.

A reflective draw has a plane when it is flat and level, or flat and sharp (a mirror a rule file marks, at any angle).
Only those are mirrored; any other, a glossy wall, a pillar, a ramp, reads the screen in both modes, a step rougher
than a floor of its paint: a weaker, blurred trace where the floor has a sheen.

There are two modes:

- **Planar.** The largest reflective plane in view, kept until another is 1.5 times larger, is mirrored: the frame's
  views of the world are drawn again, mirrored about it, into a target half the main target's size, whose levels are
  made after it is drawn. The draws with a plane are left out of the mirror; a glossy wall is drawn in it, so a floor
  shows the walls round it. A plane's size is the share of the view its pieces take. A reflective draw's flat triangles
  are gathered into pieces, as the glows' are, once a mesh; a piece in the camera's view counts its area over its
  distance squared (at least its area), times the cosine of the angle it is seen at. So the floor below the camera
  outweighs a long ledge round the room at the camera's height, seen edge on, and a floor out of view counts nothing.
  Pieces a little apart in height, a floor's tiles or its steps, are one plane at their mean height by area, whatever
  order the game draws them in. The plane fades over a quarter of a second of the game's time: one overtaken fades out,
  its floor turning to the screen's reflection, before the larger fades in, and one chosen after none in view fades in,
  so the mirror never jumps from one floor to another as the camera moves; the first after reflections turn on is
  whole, and a plane the camera goes under or that leaves the view goes at once, as it is not seen. A reflective pixel
  on that plane, within 1 % of its distance from the eye and facing as the plane does, at a cosine of 0.9 or more,
  reads the mirror, so a wall reads the screen down to where it meets the floor; between 1 and 2 %, or a cosine of 0.9
  and 0.85, it blends from the mirror to the screen's reflection, so that no pixel turns from one to the other at a
  hair's move of the camera. Every other reflective draw, the walls among
  them, reads the screen, as below, so planar runs the screen's march too: the floor in the mirror, everything else in
  the march.
- **Screen.** Every reflective draw reads the screen. At the effect point, the GPU sink keeps the scene's color and
  its depth at bloom's first level's size, half the scene's at most 1280 pixels a side. In the next present, before
  the main pass, the reflective draws are drawn once more at half the main target's size, writing only their surface:
  its place from the eye and its face's normal. A pass of its own then follows, at each of those pixels, the view
  reflected about that face through what was kept: up to 24 steps over twice its distance from the eye, 15 to 19 on a
  polished floor as it is rougher, the first offset by a per-pixel noise, stopped at the first step that lands behind
  the kept scene, then 4 halvings. A ray that leaves what was kept fades out over the outer twelfth of the view's width
  and height, as pso-rewritten fades it, and over the last 30 % of its length. The kept color is read at its own size,
  and the pass's result has levels made after it, as the mirror has. Each reflective draw reads that result at its
  pixel, as it reads the mirror, a glossy surface's blurred by its roughness. Where two
  reflective draws overlap, the nearer one's surface is marched. The kept scene is in the world's place for the camera
  it was drawn from, so the camera's move between the two presents does not shift it.

Screen reflections show only what the screen showed: a floor cannot reflect what is behind the camera or hidden
behind something else, and a wall facing the camera, whose reflected view points back toward the camera, finds little
to reflect; a wall seen along it finds the most. Planar reflections show all of the world above the plane, at the cost
of drawing the world again. The first present after reflections turn on, or after the target's size changes, has
nothing kept and draws as before. Chosen while the game runs, reflections are taken at the next present, as every video
setting is; the frames the game records from the choice on list their planes and have their pipelines made already, so
that present draws the mirror of its frame, as a start's first present does, and the next one's march reads a scene kept
with it.

Both cost GPU time while they are on: the screen march draws the reflective draws once more at half size, reads the
kept depth up to 29 times at each of their pixels there, fewer where a step lands early, and keeps the scene once a
present; the planar mirror draws the world's views once more. With reflections off, nothing of them is drawn, kept or
read.

### Draw classes and rule files

Added lights and shadows need to know what each draw is: the world, a character, the sky, water, an effect, a blob
shadow or HUD (`sl_draw_class`), and whether it is lit, casts or receives shadows, or gives light (`SL_DRAW_*`). The
library finds each draw's class while something reads them, in this order:

1. **A blob shadow**, for a draw of a view of the game's own shadow map (`SL_VIEW_SHADOW_MAP`), which nothing overrides.
2. **HUD**, from the hardware's view of the draw: a view flagged `SL_VIEW_2D`, an orthographic projection, or a draw
   anchored left or right in a stretched view.
3. **A rule file's rule** for the draw's first texture.
4. **The kit's** `cls`, where it states one. A kit's `world` that the game draws as water is water, as the frame would
   find it: a kit that draws a map from its format knows the draw is the map's, not that its maker meant water.
5. **The frame itself:** what a draw does across ticks, such as a skinned owner for a character, a scrolling blended
   surface for water, a flat blended decal for a blob shadow, or a camera-following sky. A transform that moved in the
   last 30 classed frames still moves, so an animation that holds its place for a tick where its loop turns keeps its
   class.

Water is what the game draws as water, from its material and what the game does with it each tick, data any GameCube
game's draws have: a surface, standing still and not adding, a stage of whose material offsets its coordinates by an
indirect read (a matrix that moves them) where those coordinates, or the read's, are ones the game scrolls, or where
the texture it reads is a copy of the frame: a ripple, or the frame warped. A copy read straight, at coordinates
projected from the position, is not water by itself: it is the game's own mirror or a screen effect. Where the kit
does not state its materials' indirect stages (`SL_MATERIAL_INDIRECT_STATED`, which a kit whose format has GX's
indirect stages sets), a surface the game scrolls under a blend that does not add, standing still, is water too: a
scroll is all such a draw shows of its water. Where the kit states them, a scrolled texture alone is a layer of the
map (a shade or mist that follows the ground), not water.

A port that finds a draw classed wrongly writes a rule file rather than code. Rule files are `.txt` files, at any depth,
in `user:classes/` under a folder named by the game's ID (`sl_init_desc.game_id`), or by its first three characters
when that folder is missing. Each line names a texture as Dolphin names it, a class, and flags to add or remove:

```ini
# texture name                    class    flags
tex1_64x64_6d1e2b3c4d5e6f70_14    effect   +gives_light light=ffc080 reach=400
tex1_128x32_0a1b2c3d4e5f6071_5    world    -casts_shadows
```

The classes are `world`, `character`, `sky`, `water`, `effect`, `blob_shadow` and `hud`. The flags are `static`,
`lit`, `casts_shadows`, `receives_shadows`, `reflective` and `gives_light`, each after `+` or `-`. `light=RRGGBB` sets
the color of the light a draw gives, and `reach=N` how far it reaches in the world's units. `#` starts a comment. A bad
line is logged and skipped, and a texture ruled twice keeps its first rule. The overlay's Classes page shows each
draw's class, why it has it, and its first texture's name, for writing rules
([Settings and the overlay](settings-and-overlay.md)).

Rules find textures by name, so textures need names: the GX texture cache gives them, and a port that makes textures
itself calls `sl_texture_set_names` when `sl_texture_get_names_generation` is not 0.

## Texture replacement

Texture packs in Dolphin's format replace the game's textures while `sonar.video.texture_packs` is on. Where the packs
live and which files they hold is in [Shaders and textures](video-settings.md#shaders-and-textures). A pack's
replacement is drawn at the texture's logical size, so frames and their hashes do not change, and copies are never
replaced. The null sink loads replacements but draws nothing.

A texture is replaced by name, the name Dolphin gives it from its size, levels, texel and palette hashes and format:

- **Through the GX texture cache.** A kit that makes its textures with `sl_gx_texture_cache_get` needs nothing more:
  while a pack is in use, the cache names each texture it makes and looks it up.
- **By hand.** A port that makes textures itself computes the names, passes them to `sl_texture_pack_find`, and gives
  the entry it returns as `sl_texture_desc.pack`. `sl_texture_get_pack_generation` is 0 while no pack is in use, so the
  names need computing only when it is not; when it changes, the port looks up its live textures again and gives each
  its entry with `sl_texture_set_pack`, which keeps the texture's handle.

```c
if (sl_texture_get_pack_generation() != 0) {
    const char* names[1] = {dolphin_name};  /* tex1_WxH[_m]_texels[_palette]_format */
    td.pack = sl_texture_pack_find(names, 1);
}
sl_texture tex = sl_texture_create(&td);  /* made from td.data at once, replaced from a later frame */
```

Replacements load off the game thread and are handed to the GPU a few at a time, so a texture shows the game's own
texels for the first frames after it is made.

## Backend support

| | Vulkan | Direct3D 12 | Metal |
|---|---|---|---|
| Native material shaders, per-pixel lighting, added lights, shadows | Yes | No | No |
| The general shader and the other shaders | SPIR-V | DXIL, when the library is built with DXC | MSL |
| Ray queries (acceleration structures read by compute and fragment shaders), with `SONAR_SDL3_RAYS`; shadows at `rays` | Yes | No | No |
| Tested | Yes | No | No |

All three run through SDL_GPU. The native shaders are SPIR-V that the library writes itself, and it has no writer for
DXIL or MSL yet, so on Direct3D 12 and Metal every classic material falls back to the general shader
([How the GPU sink draws it](#how-the-gpu-sink-draws-it)), and `specialized_shaders`, `exact_materials`,
`smooth_text` and `smooth_cutouts` change nothing there. The other features, such as the post chain, bloom and multisampling, are declared for every SDL_GPU
driver but tested only on Vulkan. Ray queries are sonarlib's own patch on SDL_GPU, built only with `SONAR_SDL3_RAYS`; a
device that lacks them is still made, without them. Shadows at `rays` trace them
([Lighting and shadows](#lighting-and-shadows)); while they are chosen, or with the development flag
`SL_RENDER_RAY_SCENE`, the GPU sink keeps the scene's ray structures for them: rigid, skinned and morphed triangle
meshes, the world's draws in views from the main camera placed as each present blends them, the skinned ones skinned
on the GPU by that present's transforms and their bottom levels refit to them, which `sl_render_trace_rays` traces for
tests and tools. A morphed draw is skinned so from the vertices or term rows its frame's morph pass wrote, at its
weights; one without joints by its first transform. [Building and packaging](building.md) describes the shader build.

The development API (`sonar/dev/render.h`) adds render controls, captures and goldens for tests; it is outside the
version promise and described in [Testing a port](testing.md).

## For contributors

The render module's core records and checks frames, the presenter blends them, and the sinks draw them; the GPU sink
reaches the device only through its GPU layer, which has one implementation, SDL_GPU's. A material compiler lowers each
classic material to its native shader. [Architecture](architecture.md) describes the source layout.
