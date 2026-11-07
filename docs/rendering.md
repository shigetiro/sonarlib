# Rendering

## Fidelity tiers

Every library feature declares a fidelity tier: rendering, and also audio, time and input features. The tiers are defined here because most features are rendering.

| Tier | Meaning | Examples |
|---|---|---|
| Exact | At 1x render scale with enhancements off, output matches the original within the tolerances in [validation.md](validation.md) | Combiner math, blending, fog, copies, depth behavior |
| Presentation | Changes how frames are shown, not what the game computes | Interpolation, render scale, widescreen, upscaling, anti-aliasing |
| Liberty | Changes the look on purpose | Bloom, ambient occlusion, new shadows and reflections, texture replacement |
| Platform | Exists only on the host | Window modes, HDR output, present modes |

Each Presentation and Liberty feature has a setting and a capability flag. A port may turn Presentation features on by default, such as interpolation ([time-and-interpolation.md](time-and-interpolation.md)); otherwise they are off, and the library's Liberty features always start off. A port's own Changes ([decisions.md](decisions.md) D34) are Liberty, and the port chooses whether each is on by default.

## GPU layer

`src/gpu` is a thin render hardware interface (RHI) shaped like SDL_GPU:

- explicit render, compute and copy passes;
- immutable pipelines;
- uniform slots per stage;
- buffers and textures with declared usage.

It is shaped this way because OpenGL can emulate that model easily, and the reverse is not true.

| Backend | APIs | Role |
|---|---|---|
| `sdlgpu` | Vulkan, D3D12, Metal, through SDL_GPU | Primary. Every feature is available. |
| `gl` | OpenGL 3.3 core and GLES 3.0, with 4.x extensions used when present | Full backend for reach: older desktops, single-board computers, drivers without Vulkan. Features it cannot do are reported through capability flags, never by silent fallback. |

SDL_GPU has no OpenGL backend, so `gl` is sonarlib's own.

### The interface

`src/gpu/include/gpu/device.hpp` is the RHI. It is private C++ in `sonar::gpu`. Only core and the gpu tests use it.

- `create_device` picks a backend. A device runs headless, or presents to windows.
- Objects are pointers to opaque types, not handles. The render module's generational handles already catch stale use above this layer. The GPU layer's objects are immutable, so a pointer cannot change under its owner. A pointer needs no lookup, and a handle pool would need a lock for objects made on other threads.
- Creation, copies and pass attachments are checked once, in shared code, for every backend. A bad descriptor is logged and fails. Draw-time calls are not checked; the backend's debug mode covers them.
- Data reaches the GPU only through upload transfer buffers. It comes back only through download transfer buffers. `read_texture` and `read_buffer` read back, then wait on a fence. They are for tests and Exact-tier synchronous reads.
- Shaders come from a compiled shader's set (see Shaders below). `create_shader(device, set)` takes the set's stage and resource counts, and its blob in the first format the device takes. A set with no such blob is refused.
- Creating an object allocates a small record. Recording, submitting and presenting allocate nothing on sonarlib's side.
- `Caps` reports what the device lacks. A missing feature is refused when an object is created, never emulated. The sdlgpu device reports no logic ops, geometry shaders, timestamp queries or multisampled depth sampling, and no LOD bias on Metal. It reports which optional formats it has. Depth clamping is required.
- Compute passes are not built yet.
- Without SDL3 (`SONAR_WITH_SDL3=OFF`), `create_device` returns `SL_ERROR_UNSUPPORTED`. So does the `gl` backend, which is not built yet.

### Devices and video

SDL_GPU loads Vulkan through SDL's video subsystem, even for a headless device. A device created while the window system runs shares its video driver. A device created before it starts video on SDL's offscreen driver, and windows created while that device lives get the offscreen driver too. Start the window system first.

### Windows

- A window presents through its software surface by default. The window system can give it a GPU swapchain instead: `WindowSystem::set_default_gpu_device` for new windows, `set_gpu_device` for an existing one.
- The swapchain is a present target, like the surface. Its present modes map to the pacer's swap modes: vsync to FIFO, mailbox to mailbox, immediate to immediate. Pacing works the same on either target.
- Until the GPU sink starts, each present clears the image to black. After, each present draws the sink's main target into it (see GPU sink below), then the 2D layer and the overlay over it.
- The platform hands the GPU layer a window as an opaque handle (`platform::native_window`).
- A virtual window (`SL_WINDOW_VIRTUAL`) has no platform window to claim. Its swapchain target makes an RGBA8 image of the window's size on the device instead and presents into it the same way: the main target letterboxed, then the 2D layer and the overlay. It supports only the immediate swap mode. `sl_window_read_pixels` reads the image back with a fence; before the first present on a device it reads black.
- On Wayland, a window that has made a software surface cannot take a swapchain. The surface's OpenGL state stays with the window, and NVIDIA's Vulkan driver then fails with a protocol error that ends the display connection. `set_gpu_device` refuses such a window, which keeps its surface. Create windows meant for the GPU with a default device.

### SDL_GPU gaps and the workarounds

| Gap | Workaround |
|---|---|
| No logic-op blending | Kits turn known logic-op uses into named passes, such as Twilight Princess's OR shadow packing. Any remaining use goes through a copy-and-combine pass that reads the destination as a texture. `gl` uses `glLogicOp` on desktop GL; GLES has no logic ops either. |
| Mip LOD bias is ignored on Metal | Every backend applies LOD bias in the shader. |
| No geometry shaders | Wide lines and sized points expand to quads. The transitional GX front end expands them on the CPU, as Dolphin's geometry shader does, with GX's line and point coordinate offsets; the vertex shader will expand them through vertex pulling when draws keep their vertices on the GPU. GX line width and point size are used by debug drawing and some particle systems. |
| No GPU timestamp queries | Dynamic resolution measures GPU time with fence intervals. Measured runs time each present's GPU work by waiting for its fence once it is submitted (`sl_render_wait_gpu`). |
| No sampling of multisampled depth | Effects that need scene depth use a resolved or separate depth target. |
| Fence and file-descriptor exhaustion during bulk texture creation (seen with SDL 3.4) | Uploads are batched into a bounded number of copy passes per frame. |
| Mailbox present mode missing on some drivers | Pacing falls back to FIFO with a frame limiter; see [time-and-interpolation.md](time-and-interpolation.md). |

### Minimum hardware

- **`sdlgpu`:**
  - Vulkan 1.1 or newer
  - D3D12 feature level 11_1
  - Metal on macOS 10.14 or newer
- **`gl`:**
  - OpenGL 3.3
  - GLES 3.0

## Shaders

All shaders are written once in HLSL. sonarlib's own are under `shaders/`. The build compiles them to every format:

```
HLSL ──glslang──▶ SPIR-V (Vulkan)
                     └──sl-shader-cross (SPIRV-Cross)──▶ MSL 2.1 (Metal), GLSL 330 (GL 3.3), ESSL 300 (GLES 3.0)
HLSL ──DXC──────▶ DXIL (D3D12), when DXC is installed
```

`sonar_add_shaders(<target> SOURCES ...)` in `cmake/SonarShaders.cmake` runs this at build time. Each file is named `<name>.vert.hlsl` or `<name>.frag.hlsl`, and its entry point is `main`. A change to a shader or to a file it includes rebuilds that shader. The results are embedded in the target as a `sl_shader_blob_library` (`sonar/base/shader_blob.h`). Each shader in it has its name, stage, one blob per format, and the resource counts SDL_GPU asks for when it creates a shader.

Shaders use SDL_GPU's binding layout:

| Stage | Textures with samplers, then storage textures, then storage buffers | Uniform buffers |
|---|---|---|
| Vertex | `t[n]` with `s[n]`, `space0` | `b[n]`, `space1` |
| Fragment | `t[n]` with `s[n]`, `space2` | `b[n]`, `space3` |

A texture `t[n]` is always sampled with `s[n]`, and the pair becomes one combined sampler. Slots of each kind start at 0 and have no gaps. Storage buffers are read-only. Arrays and push constants are not supported. sl-shader-cross rejects a shader that breaks these rules.

For Metal, sl-shader-cross maps the slots the way SDL_GPU binds them: `texture(n)` and `sampler(n)` for samplers, then storage textures; `buffer(n)` for uniform buffers, then storage buffers. The entry point becomes `main0`.

GL has no binding slots in GLSL 330, so the `gl` backend binds by name. sl-shader-cross renames resources to fixed names:

- samplers are `sl_vs_tex<n>` and `sl_fs_tex<n>`;
- uniform blocks are `sl_vs_ubo<n>` and `sl_fs_ubo<n>`;
- values passed from the vertex to the fragment shader are `sl_varying<location>`.

Vertex inputs keep their locations. The vertex shader maps clip-space depth from [0, w] to GL's [-w, w]. GL 3.3 and GLES 3.0 have no storage textures or storage buffers, so a shader that uses them fails to build while GLSL or ESSL is on, unless `sonar_add_shaders` takes it in `STORAGE_SOURCES`, which builds it without GLSL and ESSL. A fragment shader with early fragment tests takes them from GL_ARB_shader_image_load_store in GLSL and needs ESSL 310 (GLES 3.1), and one that writes the sample mask takes it from GL_ARB_sample_shading in GLSL and GL_OES_sample_variables in ESSL 310. The mesh and particle shaders, the combiner's early-depth variant and the multisampled ones among them, read each draw's values from a storage buffer (see GPU sink, Draws), so all of them are `STORAGE_SOURCES`, with no GLSL or ESSL. The `gl` backend, not built yet, needs its own path for them: the same 16-byte rows fit an `RGBA32UI` texture read with `texelFetch`, which GL 3.3, GLES 3.0 and WebGL2 all have.

Classic materials (below) need many shader variants. Three mechanisms cover them without runtime stutter.

1. **Specialized variants baked at import.** Materials are known at load time, so a port's importer enumerates every combiner configuration its assets use. The bake compiles one specialized shader per configuration into a shader package. It runs as part of the player's build of the port, because the configurations come from the player's copy of the game ([porting-model.md](porting-model.md)).
2. **A combiner ubershader.** One shader per backend interprets any combiner configuration from a material descriptor buffer, the way Dolphin's ubershaders do. It draws any configuration not in the baked set, so nothing is skipped or stalls. Each miss is logged, and the next import bake picks it up.
3. **Runtime specialization**, where it is cheap:
   - **`gl`:** GLSL is generated and compiled on a worker thread. The draw switches from the ubershader once the specialized program is ready.
   - **`sdlgpu`:** runtime specialization is optional. It links SDL_shadercross and its compilers, which are large, so the default is baked variants plus the ubershader.

The ubershader is the first of these in place: `shaders/mesh_combiner.frag.hlsl` runs any combiner from its draw's fragment block in the present's records (GPU sink, Draws), which holds the stages, the swap tables, the alpha test, the fog and the draw's starting registers, konst colors and fog values, and samples the draw's eight textures, `t0` to `t7`. It indexes its arrays only with constants: each stage and each indirect lookup works out the coordinates it samples where it samples them, with their gradients, and the register or the lookup a stage names at an index known only when it runs is found by comparing that index with each in turn. A GPU may keep an array indexed otherwise in memory rather than in registers, and on the port's host a frame took the GPU two to three times as long with such arrays (Frames, Cost). Baked variants and runtime specialization come later.

Some games build materials at runtime. Animal Crossing's emu64 makes GX's material state from the N64 combine mode, othermode and geometry mode before each draw. Its kit finds such materials by the description they draw with, not by the N64 state that led to them, since emu64's GX state keeps what earlier commands left (Classic materials, Materials made at runtime). The bake covers them from the importer's scan of the game's static display lists and from the misses logged on the player's machine; the ubershader draws the rest.

Pipelines bake blend, depth, rasterizer, vertex layout and target formats. The pipeline cache:

- keys pipelines by a hash of those states;
- compiles them on workers;
- stores them on disk;
- precompiles the baked set on load screens.

A draw whose specialized pipeline is still compiling uses the ubershader pipeline for the same fixed-function state. Those pipelines are few, so they are created first.

## Frames

The renderer is retained. During a tick, the game, through kits, records a **frame**. A frame contains:

- **Views.** A view is a render target, viewport, scissor, camera, and an ordered list of draws. The camera is stored separately from object transforms, so the frame can be rendered again from another camera.
- **Draws.** A draw is a mesh range, a material, per-draw parameters, textures with their samplers, transform handles in world space, and a class with flags (see [Scene understanding](#scene-understanding)).
- **Lights.** The lights the game loaded, as objects with identity. Draws reference them.
- **Copies.** A copy is a region of a target copied into a texture, with an optional format conversion and clear.
- **Queries.** Depth reads and occlusion tests whose results come back later.
- **2D layer items.** Screen-space draws with anchors.

```c
sl_frame* f = sl_frame_begin();
sl_view v = sl_frame_view(f, &(sl_view_desc){ .target = SL_TARGET_MAIN, .camera = cam, .viewport = vp });
sl_xform x = sl_xform_set(f, SL_ID(model, joint), &world_mtx, 0);
sl_frame_draw(f, v, &(sl_draw_desc){ .mesh = mesh, .range = r, .material = mat, .xforms = &x, .xform_count = 1 });
sl_frame_submit(f);
```

The presenter renders submitted frames as many times as the display needs, blending transforms and parameters between the two latest frames ([time-and-interpolation.md](time-and-interpolation.md)). Recording happens once per tick, so game draw code runs at the simulation rate and never per presented frame.

`include/sonar/render.h` has the API. Views, transforms and draws, with up to `SL_DRAW_MAX_TEXTURES` (8) textures each and a combiner material's parameters and lights, the frame's lights, and copies of a view's target into textures are recorded today, each view drawn into the main target or the 2D layer. Queries and other render targets come later.

**Threads.** Recording belongs to the game thread, presentation to the main thread. In callback mode both are the main thread.

| Calls | Thread |
|---|---|
| `sl_render_init`, `sl_render_shutdown` | Main |
| Mesh, material and texture create and release, `sl_frame_*`, `sl_xform_*`, `sl_owner_*`, `sl_camera_cut` | Game, one at a time |
| `sl_render_present` | Main |
| `sl_render_frame_hash`, `sl_render_get_stats` | Any |

`sl_shutdown` stops the module before it closes windows.

**Frame slots.** The module allocates five frames at `sl_render_init`:

| Slot | Holds |
|---|---|
| 1 | The frame being recorded |
| 2 | The two latest submitted frames |
| 2 | The pair the presenter last took |

`sl_frame_begin` takes a slot no one else uses. `sl_frame_submit` publishes the frame as the latest. `sl_render_present` takes the two latest. Each step holds one short lock to swap slot numbers and nothing else, so neither thread waits for the other's work. After the sink's checks and hash, `sl_frame_submit` leaves the frame's preparation (its transforms decomposed, its ids sorted and its draws ordered) to a worker of the render module's own. `sl_render_present` waits for its two frames to be prepared, and `sl_frame_begin` for the last frame in the slot it takes; the worker has almost always finished by then. One frame records at a time; `sl_frame_begin` returns NULL while another is open.

**Capacities.** Every frame has fixed capacities, set in `sl_render_desc`. A call past one returns `SL_ERROR_BUSY` or a zero handle and counts an overflow. The frame stays valid without that item. Recording, submitting and presenting allocate nothing.

| Field | Default |
|---|---|
| `max_views` | 16 |
| `max_draws` | 4096 |
| `max_xforms` | 4096 |
| `max_xform_refs` (transform handles across all draws) | 2 × `max_draws` |
| `max_texture_refs` (texture bindings across all draws) | `max_draws` |
| `max_snaps` (snap calls per frame, and forgets between frames) | 256 |
| `max_owner_depth` | 16 |
| `max_meshes`, `max_materials`, `max_textures` | 4096 each |
| `max_models` (alive and pending release) | 4096 |

**Handles.** Mesh, material, texture and model handles are 32 bits: a 20-bit slot and a 12-bit generation. A stale handle never reaches a reused slot. View and transform handles are positions within one frame.

**Deferred release.** A released mesh, material, texture or model lives on while a frame that may use it is still in a slot. That is any frame up to the one recording when it was released. The module destroys it at a later begin, submit, create or release, once every such frame has left the slots. A frame that begins after the release must not use it; the null sink reports it if it does, and `sl_frame_instance` refuses a released model as it records.

In deterministic mode each tick boundary moves the presenter's pair up to the two latest frames, and the older of them counts as in use until the next boundary, whether or not a present has moved past it. When a released resource goes, and which slot the next create reuses, then never depends on how many presents ran.

**Identity.** `SL_ID(owner, ordinal)` is a 64-bit key. Its top bit is set, so it is never 0. The owner is mixed into 39 bits and the ordinal takes the low 24. Between `sl_owner_begin` and `sl_owner_end`, a transform set with id 0 gets the owner's next ordinal, which is `SL_ID(owner, n)`. Transforms with id 0 outside an owner have no identity.

**Blending.** `sl_render_present(alpha)` matches the current frame's transforms with the previous frame's by id, then blends:

| Item | Rule |
|---|---|
| Matched transform | Decomposed: translation and scale lerped, rotation slerped. `SL_XF_LERP` lerps the matrix elements instead. |
| Unmatched or snapped transform | The current matrix |
| Camera of a matched view | The eye (the view's inverse) blended as a transform; the projection lerped element by element |
| Views | Match by id, or by place when both ids are 0 |
| Draws and other view fields | The current frame's |

At alpha 1 the result is the current frame bit for bit; at alpha 0 the previous frame's matched values bit for bit. Alpha is clamped to 0..1, and NaN counts as 1.

**Snap causes.** `sl_resolved_frame.snaps` gives each transform's cause, and `snap_counts` the totals. The overlay will show these.

| Cause | When |
|---|---|
| `UNMATCHED` | No transform with its id in the previous frame, or no id |
| `EXPLICIT` | `SL_XF_SNAP`, or `sl_xform_snap(frame, id)` |
| `FORGET` | Its owner was forgotten (`sl_xform_forget`) since the last submit |
| `CUT` | A draw in a view marked by `sl_camera_cut` uses it. The view's camera snaps too. |
| `ALL` | `sl_frame_snap_all` |
| `DUPLICATE` | Its id was set more than once in either frame |
| `ROTATION` | It turned more than 90° since the previous frame |
| `DISTANCE` | It moved further than `snap_distance` × its largest scale (at least 1). Off when `snap_distance` is 0. |
| `GAP` | More than 250 ms of simulation time passed between the two frames, such as a load that drew nothing. Each tick of the runtime stamps the frames begun after it with its simulation time, which excludes pauses. Frames recorded without a running runtime never gap. |
| `AUTO_CUT` | A camera cut nobody marked. Of the uses, by a view's draws, of transforms the previous frame also had, more than half turned or moved too far, and there are at least 4. Every such transform those draws use snaps with this cause, and the view's camera too. Ports should mark the cut with `sl_camera_cut` instead. |

**Null render sink.** Headless runs and tests submit frames to a null render sink. It creates no GPU device. Recording costs the same as with a GPU, so simulation timing is unchanged. At each submit it checks the frame and counts every problem in `sl_render_stats.problems`. A frame with any of these counts in `frames_invalid`. It logs up to 4 problems per frame under the `render` module, for the first 32 frames with problems.

| Check | Problem |
|---|---|
| Mesh, material and texture handles | Stale, invalid, or released before the frame began; a frame mesh the frame does not have; a texture binding's handle of 0 leaves its slot empty, and its sampler is not checked |
| Samplers | A wrap mode or filter the enums do not name; a LOD or LOD bias that is not finite |
| Draw ranges | Empty, or past the mesh's indices (vertices when unindexed). A count of 0 means "to the end". |
| Owners | `sl_owner_end` without a begin, owners left open, nesting past `max_owner_depth` |
| Transform and frame mesh ids | Given more than once; counted, and logged for the first 32 frames, once the frame is prepared, by its first present at the latest |
| Values | Transforms or cameras that are not finite; negative or NaN viewport sizes; a target other than `SL_TARGET_MAIN` |

Recording calls that cannot be kept also count as problems: a handle or view that is not in the frame, a frame that is not the one recording, a draw with more than `SL_DRAW_MAX_TEXTURES` texture bindings or a count without bindings, more than 16 texture matrices or a count without them, a frame mesh without its vertices or indices, a particle set without particles, an instance of a model that is not alive or by another number of joints, and an id of 0 for `sl_xform_snap`.

With `SL_RENDER_HASH_FRAMES`, the sink hashes each frame; `sl_render_frame_hash` returns the latest. The hash is the same on every host ([decisions.md](decisions.md) D27). It covers the recorded values only:

- XXH3-64, seeded with the encoding's version;
- integers little-endian, floats as their bits, no pointers, no padding;
- the counts, then each view, transform and draw in recorded order, each draw with its texture bindings and their samplers, its combiner parameters, or that it has none, and its texture matrices, then each copy, then each frame mesh with its id, layout, vertices by attribute (a particle set's by field) and indices, then the sorted snap ids and forgotten owners;
- only when the frame has a draw recorded by `sl_frame_instance`, each draw's instance in recorded order: its id, model and section index, zeros for a plain draw. A frame without instance draws hashes as it did before models.

Handles are hashed as their values, so the same sequence of creates gives the same hash. The frame-rate sweep compares the tick30 example's frame hashes at every presentation rate.

**GPU sink.** `SL_RENDER_SINK_GPU` draws frames on the device `sl_render_desc.backend` names. It runs the null sink's checks and hash on the same frames, so its problem counts and frame hashes equal the null sink's.

- **Main target.** The sink draws into one texture of the display's width × `height` logical pixels (640 × 480 by default) times `render_scale` (1 by default, at most 16), at most 16384 pixels a side. The display's width is `width`, or wider for a display aspect ratio (see Logical coordinates, resolution and widescreen). Its color is RGBA8, and its depth the first of D32, D24 or D16 the device has. With `sl_render_desc.samples` of 2, 4 or 8 it is multisampled, or with the most samples below that its color, depth and motion formats all take (`sl_render_get_samples`), set at init alone since every pipeline drawing to it bakes the count. Draws then write multisampled color, depth and motion, and each pass on the target resolves its color and motion into the single-sampled textures that copies, readbacks, the post chain and windows read; a pass a copy breaks keeps its samples for the next. Its depth cannot be resolved or sampled, so draws and clears that write depth also write it as an R32 float color target, which passes resolve only in frames with copies, for depth copies to read; where the device cannot multisample or resolve R32 float, depth copies are skipped, logged once, as they are where it cannot sample the depth format. Draws without a combiner cut by their material's alpha cutoff cover a pixel's samples in proportion to how far their alpha is past the cutoff, over its change across the pixel, so a cut edge blends as a triangle's does while inside it every sample is covered and the alpha written is the fragment's; a combiner's alpha test keeps or discards the whole fragment, as GX does, and so does the cutoff where the device cannot multisample R32 float. `sl_render_set_scale` and `sl_render_set_aspect` change the scale and the display's width while running: at the start of the next present the sink makes the target again at the new size and hands it to the window system. The window system gets this texture. Each window's swapchain draws it letterboxed: scaled to fit with its aspect kept, centered, linear filtered, with black bars. `sl_render_read_pixels` reads it back, from the top row down, at its size in pixels (`sl_render_get_target_size`).
- **Presents.** Each present clears the target to black, alpha 1, and depth to far. It then takes the views in recorded order. Viewports and scissors are in logical pixels, which the sink places on the display by the view's anchor and multiplies by the render scale, and so is the fog's range center. A view whose target is the 2D layer is drawn in each window instead (see 2D layer). One whose target is unknown, or whose viewport is not finite or is negative, is skipped. A viewport of zero width or height covers the logical size, or the whole display in a stretched view, and its depth range is 0 to 1 unless the view sets one. A scissor of zero width covers the logical size, and others are clamped to it, placed as the viewport is. A view with an unknown anchor is skipped. A view's clears are a triangle drawn with the view's viewport and scissor, so they never reach past them.
- **Draws.** Draws run in the frame's order (see Ordering). A draw the checks failed (a dead mesh, material or texture, a bad range, a bad sampler, or too few transforms for its mesh's joints) is skipped; the sink marks these at submit, so the presenter never reads a slot the game thread is reusing. The vertex shader takes `projection × view × transform`, from the blended camera and the draw's first transform, or the identity; a draw of a mesh with joints takes `projection × view` and each vertex's joint's transform from a storage buffer (see Retained models, Skinning). Either matrix has the material's depth offset folded in (see Classic materials, Depth offset). Every draw is an instance, and its values are rows in a storage buffer. Before the main pass, each present writes every view's values into one buffer of 16-byte rows, computed on the CPU in the layouts the shaders read: the present's blend; a row for each view that draws, its pixels per clip unit, which motion vectors read; and a record for each instance, four `uint`s naming its generate and light blocks, where its joints' entries start and its view's row, then its clip matrix, with motion vectors the last present's, and when lit or embossed its six eye rows. Fragment, generate and light blocks follow among them, each written only when it differs from the last of its kind in the view, and a draw whose values blend has a fragment block of its own. After the rows, a table gives each instance and pass its record's row and its fragment block's row; the mesh binds it as an instance-rate vertex buffer, in the same call as its vertices, so each instance finds its rows by its index. The buffer starts at 512 KiB and grows by powers of two up to 128 MiB, uploaded with cycling so a present never waits on the last one's reads; a present that needs more draws none of its views and logs once. Each view that draws binds it once to each stage, at its first draw, with the skin buffers when the frame has joints. A batch of order-independent draws that do not blend is one draw call however many instances it has, binding the pipeline, mesh and samplers once. A two-pass batch keeps the calls uniform pushes once limited it to, 64 instances, 31 with motion vectors, 51 or 28 by joints and 32 lit or embossed, each call's first pass then its second, since a second pass's depth compare depends on what the instances before it drew. Any other draw is a batch of one. A particle draw pushes its record's and fragment block's rows, its instances being its particles. In each view, a run of consecutive calls that bind nothing the run's first does not is one indirect call, in recorded order as well as batched: calls with the same pipeline, the same vertex buffer and offset, the same index buffer, offset and size or none, the same textures and samplers or none, and for a frame mesh the same mesh, since each binds its own previous vertices. Particle draws are never in a run, and a run holds at most 65,535 calls, the least `maxDrawIndirectCount` Vulkan gives a device with `multiDrawIndirect`. Each call's arguments, those it would pass a direct draw, follow the table in the records' buffer, and every backend draws an indirect call's draws in their order, each as the call it stands for, so blending, depth and the alpha test see them as separate calls. Without a combiner, the fragment's color is the vertex color times the draw's color times texture 0's sample; a vertex color in a format the sink does not read is white. Such a draw samples texture 0 when it binds one and its mesh has texture coordinates; otherwise it draws untextured, as it does when its texture could not be made on the device. A combiner material's draws run its stages instead (see Classic materials) and ignore the draw's color. Their stages sample any of the draw's eight textures; a slot the draw does not bind, binds with the zero handle, or whose texture could not be made, reads white, and a color or texture coordinates the mesh lacks read 0. The combiner's alpha test then compares the last stage's alpha, in its low 8 bits, with its two references and discards the fragment it fails, and the material's alpha cutoff tests the fragment's alpha.
- **State.** The depth test is on unless `SL_MATERIAL_NO_DEPTH_TEST`, and passes the fragments the material's `depth_compare` keeps: nearer or equal ones for `SL_DEPTH_LEQUAL`, the default. `NO_DEPTH_TEST` still writes depth; `NO_DEPTH_WRITE` stops that. Culling applies to triangles only, with counter-clockwise front faces. `ALPHA` blends the target's alpha too; `ADD` and `MULTIPLY` keep it. `CUSTOM` blends by the material's `blend_equation`: a source and destination factor and an op for color, and again for alpha, the factors among zero, one, the source's and destination's color and alpha and their inverses, and the op an add or the destination's part less the source's, clamped. `SL_MATERIAL_NO_COLOR_WRITE` and `SL_MATERIAL_NO_ALPHA_WRITE` leave those channels of the target as they were; with both, a draw writes depth alone.
- **2D layer.** A view whose target is `SL_TARGET_LAYER` is drawn by each window's present into the window's image, after the letterboxed main target and before the overlay, from the frame presented last. Its viewports and scissors are logical pixels placed as on the main target, by the view's and, in a stretched view, the draw's anchors, then scaled to where the window shows the main target, so its draws rasterize at the window's resolution, not the render scale's. The layer has no depth: its draws neither test nor write it, and a view's depth clear does nothing there. Blends read what the window shows. Nothing copies from it: `sl_frame_copy` refuses a layer view. Its draws' pipelines are made at submit for each window format the layer has been drawn into, RGBA8 and BGRA8 from the start; a window of another format draws its layer from the submit after it first presents.
- **Pipelines.** A pipeline bakes a primitive, the position, color and texture coordinate formats (the last for textured draws alone; a combiner's draws also bake color 1 and coordinates 1 to 7), the stride and offsets, with the offset of the first `JOINTS` attribute for a mesh with joints, and the material's blend with a custom blend's equation, write masks, cull and depth state, and the target: the main one, or the 2D layer in a window of one format. The sink makes each one at the first submit that needs it and keeps it in a table of 1024. The presenter only looks pipelines up. A submit that needs several new pipelines makes them together on up to four worker threads and the game thread, and returns once all exist.
- **Pipeline list.** Making a pipeline can take milliseconds, so the sink remembers what it made. At shutdown it writes the key of each pipeline to the pipeline list, a host file: `sl_render_desc.pipeline_cache`, or `pipelines.slpc` in `SL_USER_DIR_CACHE` when that is NULL and `sl_fs_init` ran; `""` keeps none. `sl_render_init` makes every pipeline the list names, on the workers, before the first frame. The list holds keys, not driver binaries, so it stays valid across drivers and GPUs; drivers keep their own caches of compiled code. A list that is damaged, of another version or names a key no mesh could make is ignored where it is wrong and rewritten at shutdown; one that matches what was made is left as it is. The write replaces the file atomically. `sl_render_stats.pipelines` counts the pipelines made, and `pipelines_warmed` those made from the list.
- **Meshes.** `sl_mesh_create` copies the mesh's vertices and indices to the device through one upload, into buffers that retained meshes share: one set for each vertex stride and one for each index size, each mesh at ranges of its own, its vertices at a multiple of its stride, so a draw binds the shared buffers and draws from the mesh's first vertex and first index. Draws of different meshes of one stride and index size then bind them once. A set starts with a buffer of 1 MiB for vertices or 256 KiB for indices, or the mesh's size when larger, and adds one twice the size of its newest, up to 256 MiB, when a mesh fits in none; it never moves a buffer a mesh is in, and releases a buffer left with no mesh unless it is the set's only one. A destroyed mesh's ranges are used again once the GPU has finished every present that could have drawn it: the sink numbers its presents, puts a fence on each and checks them at the next present, oldest first, and releases a signaled fence a present later, once SDL_GPU has cleaned up its command buffer, and the GPU runs the work of the sink's and the windows' presents in the order it is submitted. At most three presents are unfinished on the GPU: a present whose third before it is unfinished waits for it first, counted in `sl_render_stats`' `gpu_waits` and `gpu_wait_ns`, so a run that presents faster than the GPU draws does not queue presents without end, and SDL_GPU, which at each submit checks every command buffer it has not yet cleaned up, has at most a few to check. A window's present waits for its swapchain's frames in flight, two, SDL_GPU's default, which sonarlib keeps, so with a window the bound never waits; it bounds the runs without one: headless runs, tests and captures. Frame meshes and particle sets stay in their frame's buffer. A mesh the sink cannot draw (no position, a `UINT8X4` position, or a stride above 2048) is still created and checked; its draws draw nothing. Texture coordinates come from the first `TEXCOORD` attribute, `FLOAT2` or `SNORM16X2`; without a combiner, a mesh with another format, or none, draws untextured. A combiner also reads the first `COLOR1` attribute and the first `TEXCOORD1` to `TEXCOORD7`, in the same formats. Joints come from the first `JOINTS` attribute.
- **Textures.** `sl_texture_create` copies every level to the device through one upload. RGBA8, R8 and RG8 keep their format; R8 and RG8 are swizzled in the shader, to r, r, r, r and r, r, r, g. RGB565 is converted to RGBA8 on the CPU where the device cannot sample it, and so is BC1, also where a side is not a multiple of 4, which D3D12 requires.
- **Samplers.** The sink makes one sampler per distinct description, at the first submit that needs it, and keeps it in a table of 256; a draw needing a sampler past those is skipped. The LOD bias is applied in the shader, not the sampler. A minimum or maximum LOD other than 0 limits the levels, the maximum being raised to the minimum when below it; both 0 sample every level.
- **Overlay.** The sink owns the overlay's renderer (`src/core/render/ui_renderer.hpp`) and attaches it to the overlay while both run. `sl_ui_frame` uploads the overlay's geometry, and each window's present draws it over the letterboxed main target at the window's own resolution, blended by source alpha and clipped to its rectangles. Every window presenting through the device shows the same overlay, scaled to its size. The renderer's buffers grow to the largest frame's geometry and are kept. Without its shaders the game still draws, without the overlay.

**Ordering.** Within a view, draws execute in recorded order, because GameCube content depends on draw order. The renderer may reorder only draws a kit marks order-independent (`SL_DRAW_ORDER_INDEPENDENT`), such as opaque geometry with depth writes. At submit it orders each frame's draws by view, keeping each view's in recorded order. Within each run of order-independent draws that no other draw of the view interrupts, it sorts the draws by a hash of everything but their transforms and anchor, then by index, so the order is the same on every host. Neighbors whose mesh, range, material, color, class, flags, textures with their samplers, combiner parameters and texture matrices are all equal form a batch. A draw invalid by its anchor still sits in its batch and is skipped there. The order does not enter the frame's hash.

**Cost.** At frame submission, a worker resolves pipelines, bindings and buffer offsets into a compact render list. Each tick's transforms are uploaded once. Each presented frame then sets the blend factor and encodes the list, and the vertex shader blends. Draws a kit marks order-independent are batched into instanced and indirect draws. Views encode into separate command buffers on workers. In core today, a worker decomposes transforms, sorts ids and orders and batches draws after each submit, and the GPU sink then, on the same worker, copies the frame's own meshes and its skinned draws' transform handles to the GPU in one command buffer and one submit, and resolves each batch of the main target's views into its pipelines, mesh, textures and samplers and fragment uniforms, a batch that repeats the last one's uniforms or bindings sharing its entry. A present maps each view's fog range to its viewport, looks up copy targets a change of render scale made again, writes every view's values straight into the records' mapped transfer buffer, then their table, and uploads them once, then encodes each batch as instances, skipping a binding that repeats the last one. The 2D layer's views are resolved as each window presents, since only the presenter knows the windows' formats, and so is a frame the worker could not prepare for want of memory. The game thread still checks and hashes the frame and makes its new pipelines at submit. Encoding views on workers comes later. On the GPU sink (`gpu_render_budget`), recording and submitting 5,000 draws in four views takes the game thread 0.36 ms, against 0.6 to 0.8 ms while it prepared frames itself. The worker then prepares them in 0.35 ms in order, or 0.45 ms when they are order-independent and it batches them, and with classic materials, each draw carrying its combiner parameters, in 0.53 ms and 0.54 ms. A present encodes them in 0.57 ms in order and 0.29 ms batched, and with classic materials in 0.75 ms and 0.31 ms. Against the same build resolving as it presented, that is 0.24 ms less a present in order and 0.34 ms less with classic materials, for 0.14 ms and 0.32 ms more on the worker once a frame; batched, with few batches to resolve, a present costs 0.01 to 0.02 ms more. Batches in a row mostly share a pipeline and sampler, so the worker looks one up by its key only when it changes, which cut its added time by a third to a half. Paced at 60 Hz with presents at 240 Hz and classic materials, the in-order present's median fell from 1.1 to 1.7 ms to 0.8 to 1.2 ms, while presents that waited for the worker rose from 0 to 5 in 240 to 6 to 20, 0.4 to 0.9 ms each, since preparation takes longer; batched, 4 to 24 waited, against 9 to 15, the paced runs varying that much from run to run. No begin waits. `sl_render_stats` counts preparation time and both kinds of wait for the worker, and the overlay's Statistics page shows them; it also counts the GPU sink's presents that waited for the GPU, the third present before them unfinished, and how long (`gpu_waits` and `gpu_wait_ns`), which the page does not show. It also counts what the GPU sink encodes for the frames' draws at each present: the draws, the draw calls, and the pipeline, buffer, texture and storage buffer bindings and uniform pushes that draw them, for the main target's views and the 2D layer's. View clears, copies and resolves, the post chain, the letterbox, upscaling and the overlay are left out, and the null sink counts nothing. A present of the budget's 5,000 draws encodes 4 draw calls, one indirect call a view, in order and order-independent, with 4 pipeline bindings, 8 buffer bindings, a vertex and an index buffer a view, since the budget's meshes share them, 8 storage buffer bindings, the records bound to both stages in each view, and no uniform pushes; classic materials add 4 texture bindings. Before indirect draws it encoded 5,000 draw calls in order and 448 order-independent, one a batch; timed on one host, optimized builds before and after, three runs each, indirect draws took a present from 0.45 to 0.40 ms in order and from 0.31 to 0.31 ms batched, and with classic materials from 0.75 to 0.71 ms and from 0.39 to 0.40 ms, 8 to 9 ns for each call no longer encoded. Before the values moved to storage buffers, in order, plain materials took 5,004 uniform pushes and classic ones 7,862, and order-independent 452 and 890. Timed on one host, optimized builds before and after, five runs each, bounding the presents in flight and the worker's one submit left the budget's presents as they were, 0.44 ms in order and 0.31 ms batched, and with classic materials 0.78 to 0.80 ms and 0.40 ms, no present waiting for the GPU; paced at 60 Hz, the worker's preparation a frame fell from 1.55 to 1.30 ms in order and from 1.43 to 1.23 ms batched, and the presents' medians stayed 0.90 and 0.68 ms. Before that, timed the same way, the records took a present from 0.55 to 0.44 ms in order and from 0.32 to 0.31 ms batched, and with classic materials from 0.85 to 0.74 ms and from 0.39 to 0.39 ms; paced at 60 Hz, from 0.83 to 1.06 ms to 0.81 to 0.93 ms in order and from 0.64 to 0.75 ms to 0.46 to 0.61 ms batched, while the game thread's and the worker's times stayed the same. Written into an array first and copied to the transfer buffer at upload, the rows cost those presents 0.05 to 0.23 ms more, slower than the pushes in three cases of four. Before the meshes shared buffers, the same presents took 10,000 buffer bindings in order and 862 and 842 order-independent. Timed again on one host, optimized builds before and after, five runs each, sharing took a present from 0.70 to 0.55 ms in order and from 0.35 to 0.31 ms batched, and with classic materials from 1.01 to 0.84 ms and from 0.42 to 0.39 ms, while the game thread's and the worker's times stayed the same. In the port's measured runs, which wait for the GPU after each present ([validation.md](validation.md), Measured runs), a frame's median time on the GPU, three runs each on one host, fell from 0.88 to 0.29 ms in the kit's runs and from 0.67 to 0.29 ms in the reference's when the combiner's fragment shader came to index its arrays only with constants (Shaders); in runs of the two shaders taken in turn, from 0.78 to 0.80 ms to 0.28 to 0.29 ms and from 0.61 to 0.63 ms to 0.27 to 0.29 ms, and the kit's at render scale 4 from 7.9 to 8.2 ms to 2.3 to 2.4 ms. The budget is in [validation.md](validation.md), and [decisions.md](decisions.md) D32 states the performance model.

## Resources

**Meshes.** Vertex and index buffers in native formats. They support:

- per-vertex matrix-palette indices: GX position-matrix indices, J3D envelopes, HSD envelopes;
- multiple UV sets and colors.

The importer turns GX quads and fans into triangle lists. Separately indexed GX attributes are de-indexed into unified vertices.

The display-list decoder is in `formats/gx` (`sonar/gx/display_list.h`). It decodes each draw command's vertices, direct or read from their arrays, to floats and RGBA8, and passes the BP, CP and XF register writes a list carries to the caller. `sl_gx_triangulate` turns each primitive into a triangle or line list that keeps GX's winding; the material's cull mode decides which side is the front.

The mesh builder (`sonar/gx/mesh.h`) welds the decoded vertices of any number of draws into one indexed mesh. Vertices identical bit for bit become one vertex, and each kind of primitive gets its own index list: triangles, lines and points. Triangles that welding makes degenerate, as in strips stitched with repeated vertices, are dropped. Vertices no primitive uses, such as the last of a triangle list whose count is not a multiple of 3, are not kept.

**Immediate geometry.** Vertices written during recording, for game code that builds geometry every tick: particles, trails, weather, debug drawing. `sl_frame_mesh` adds a mesh the frame owns. Its descriptor is a pooled mesh's, and its vertices and indices are copied into the frame, each rounded up to 16 bytes, within `max_frame_meshes` meshes and `max_frame_mesh_bytes` per frame. The handle it returns draws it in that frame only. The GPU sink keeps one buffer per frame slot for all of a frame's meshes, copies them into it on the preparation worker, and binds each at its offset.

Immediate geometry carries an identity like a transform, so positions can be blended between ticks on the GPU. A frame mesh matches the previous frame's mesh of the same id and vertex layout ([time-and-interpolation.md](time-and-interpolation.md), Model), and the resolved frame has both. The GPU sink draws every frame mesh with vertex shaders that blend each position with the previous frame's, bound as a second vertex buffer at its offset in the previous frame's slot buffer: the frame meshes' pipelines read it at location 11, and vertex uniform buffer 1 holds the present's alpha. A mesh that matched blends; one that snapped binds its own vertices as the previous, so it shows the current frame's. The blend is exact at alpha 0 and 1. With motion vectors, a frame mesh's previous place is its position at an alpha that stands for the last present: that present's alpha when the pair is the same, one less when the pair moved on by one frame, as if the mesh kept its velocity, and the present's own alpha otherwise, which gives its vertices no motion of their own. This is an approximation: the sink does not keep what each mesh showed, so a mesh that snapped at the last present but matches now takes the extrapolated place.

**Particles.** `sl_frame_particles` adds a particle set: a frame mesh whose vertices are `sl_particle` records, each a position in the model space of the draw's first transform, a rotation, a width and height in the view's units, a color and an id. Its handle draws as a frame mesh's does, its range counting particles. A set matches the previous frame's set of the same id whatever its count, never a frame mesh, and snaps as frame meshes do; within a matched set each particle matches the previous set's particle of the same id. A particle with id 0, an id given twice in either set, or no match appears as it is now. At preparation the worker sorts each set's particles by id, and at match the presenter gathers each particle's previous record into a buffer laid out as the current frame's meshes, once per pair of frames, which the resolved frame gives as the set's previous mesh. The GPU sink copies those records into one buffer once per pair and draws each particle as an instance of six vertices: the vertex shader builds a quad facing the view from the view's x and y axes in clip space, columns 0 and 1 of the projection, moved as the draw's anchor moves it and with the material's depth offset folded in, and blends the position, size and color at the present's alpha and the rotation the shorter way round. The quad's texture coordinates run from 0 to 1, v down; a combiner reads the second color and the other coordinates as 0. With motion vectors, the previous corner is the particle at the last present's alpha under the last present's camera, as a frame mesh's is.

**Textures.** `sl_texture_create` takes a 2D texture: its size (1 to 16384 a side), its format, its level count and every level's texels, the largest first and tightly packed. The formats are those the GX decoders produce, with the same values: RGBA8, R8 (sampled in every channel, alpha included), RG8 (sampled as r, r, r, g), RGB565 and BC1. A draw binds up to `SL_DRAW_MAX_TEXTURES` of them, each with a sampler description, and `sl_frame_draw` copies the bindings into the frame.

The importer decodes GX formats into GPU formats once:

| GX format | Native format |
|---|---|
| CMPR | BC1, transcoded losslessly |
| I4, I8 | R8, with a channel swizzle |
| IA4, IA8 | RG8, with a channel swizzle |
| RGB565 | RGB565 where supported, otherwise RGBA8 |
| RGB5A3, RGBA8 | RGBA8 |
| CI4, CI8, CI14X2 with a static palette | Expanded to RGBA8 |
| CI4, CI8, CI14X2 with a palette that changes at runtime | Index texture plus a palette texture, looked up in the shader |

Textures written by the CPU at runtime go through the same decoders, cached by content hash.

The decoders are in `formats/gx` (`sonar/gx/texture.h`). They take one mip level, decode it to RGBA8 or to the table's native format, and expand palettes for the shader's lookup. Two details:

- I4 and I8 to RGBA8 put the intensity in all four channels, alpha included, as GX samples them; the R8 swizzle does the same.
- CMPR to BC1 keeps every block's bits; only the byte order and the index order within each row change. BC1 interpolates a 4-color block at thirds, where the GameCube weights its colors 5:3, so a blended texel can differ by up to 11 of 255 in a channel. In a 3-color block, BC1's transparent texel is black, the GameCube's the two colors' average; the difference shows only where a material uses the color of a transparent texel. CMPR to RGBA8 decodes as the GameCube does.

**Samplers.** A sampler is a description in each texture binding, not an object: `sl_sampler_desc` gives the wrap mode across and down (repeat, clamp or mirror), the minifying, magnifying and level filters (linear or nearest), the LOD range and the LOD bias. A zeroed description repeats and filters linearly over every level. Sampler descriptions are to cover all GX sampler behavior:

- wrap modes, including mirror;
- min and max LOD;
- LOD bias, applied in the shader;
- edge LOD, not yet;
- anisotropy, Presentation tier, not yet.

`sl_gx_texmap_decode` reads one of the eight texture maps from the BP registers: its address, size, format and level count, its TMEM and palette state, and its sampler state as the hardware encodes it.

**Textures made at runtime.** Middleware that hands the GPU textures in GX's encodings while it runs, rather than in display lists, has its kit make them native textures. Nothing replays GX's texture calls or registers: the kit keeps what its middleware keeps, in the middleware's terms, and a port's glue calls it where the middleware called GX. `kits/emu64` keeps emu64's eight tiles and sixteen palettes, a palette's entries copied when it loads, in the host's byte order ([decisions.md](decisions.md) D16), and a tile's texels read when a draw binds it: a Dolphin tile's in place, an N64 tile's from the buffer its setup converted them into. `formats/gx`'s texture cache (`sonar/gx/texture_cache.h`) makes the native texture from a texture's levels as the GX front end does: decoded to the format's native target, a CI format's to RGBA8 through its palette, once per content hash of the texels and palette, and released once nothing has found it for 30 frames. `sl_gx_sampler` maps GX's sampling to a sampler description.

The transitional GX front end binds each texture map its TEV stages read in the draw's slot of the map's number. It finds the map's levels in memory or TMEM, decodes them to the native format (a CI format to RGBA8 through its palette), and makes a texture once per content hash of texels and palette. A map it cannot find leaves its slot empty, which the combiner reads as white. It maps the map's sampler state with `sl_gxf_sampler` and generates each vertex's coordinates on the CPU. Textures that no draw binds for 30 frames are released. Its frames are its `sl_gxf_record`s: each records the draws gathered since the last record into a frame, its first view clearing to the copy clear registers even when nothing was gathered. A port whose kit records into the same frame adds the front end's later draws with `sl_gxf_record_more`, after what the frame holds, which clears nothing and keeps the frame's earlier meshes until the next `sl_gxf_record`; textures and copy targets age by `sl_gxf_record`s however many records a frame takes ([porting-model.md](porting-model.md), The front end in a port). It draws GX's lines and points as quads of their width and size, expanded on the CPU, and offsets the coordinates GX offsets across a line and a point: by 1/16 to 1 on a line's right or lower side and a point's right and lower corners. GX's aspect-ratio flag for the width is decoded and ignored, as Dolphin ignores it.

## Retained models

Middleware draws the same models every frame. Kits compile them once into core models and record instances of them each tick ([decisions.md](decisions.md) D43), so nothing in a frame reads a display list again or moves a static vertex on the CPU. The path is the same for every kit; a kit only maps its middleware's model structure onto it. It is planned, step by step, in [roadmap.md](roadmap.md) M6 (Steps and Step specs), and each step's proof is in [validation.md](validation.md). What is built so far is marked "in core today".

- **Skinning.** A vertex's `SL_VERTEX_JOINTS` attribute, `SL_VERTEX_UINT8X4`, names one of the draw's transforms by its first index: GX's position-matrix index, or the matrix emu64 loaded the vertex under. Each present writes the blended transforms to a storage buffer once, and the vertex shader takes each vertex to world space by its joint's, so joints blend between ticks as draws' transforms do and keep their roots ([time-and-interpolation.md](time-and-interpolation.md), Hierarchies). One joint a vertex is M6's; weights, up to four joints a vertex as J3D's and HSD's envelopes blend them, are M7's. Storage buffers are the `sdlgpu` backend's; the `gl` backend, not built yet, needs its own path. In core today the GPU sink draws one joint a vertex. `sl_mesh_create` takes JOINTS only as `UINT8X4`, of which it reads x, on a triangle mesh, and keeps the mesh's highest joint; `sl_frame_mesh` takes no JOINTS, and WEIGHTS is accepted and ignored. A draw needs more transforms than its mesh's highest joint: otherwise the null sink's check counts a problem and the sink skips the draw. A present with a skinned draw writes the frame's transforms to one storage buffer, six rows each, the transform's and then its normal matrix's (see Normal matrices), and with motion vectors the previous present's to another, three rows each; the preparation worker writes each skinned draw's transform handles to a third, where the instance's record says its entries start. The vertex shader takes the position to world space by its joint's transform and the normal, binormal and tangent by its joint's normal matrix, and the rest runs as a rigid draw whose model is the identity: the instance's matrix from world to clip space holds the anchor and the material's depth offset, lighting's position and normal rows both hold the view from world, and generators read the world-space attributes. Order-independent skinned draws batch as instances, one call a batch; a two-pass batch keeps 51 instances a call, 28 with motion vectors and 32 lit or embossed (see GPU sink, Draws). The skinned shaders build without GLSL and ESSL (`sonar_add_shaders`' `STORAGE_SOURCES`).
- **Normal matrices.** GX lights normals by a normal matrix of their own, which need not be the position matrix's 3x3, and emu64 relies on that. A transform can carry one (`sl_xform_set_normal`), once a frame, its elements finite and its translation ignored. A rigid draw's lighting and emboss, a frame mesh's included, take the normal, binormal and tangent to view space by the view's rotation times its first transform's normal matrix, while its generators still read the model-space attributes; a skinned vertex's go to world space by its joint's normal matrix in place of the joint's 3x3, then to view space by the view's rotation. A transform without one uses its own matrix, so a frame that sets none draws as before. The normal matrix blends element by element when its transform blends and both frames set one, and is otherwise the current frame's ([time-and-interpolation.md](time-and-interpolation.md), Model); `sl_resolved_frame.normal_xforms` holds them, indexed as `xforms`, or is NULL when the frame sets none. The frame's hash covers them in a section of its own, only when it sets one, so other frames hash as before. The GPU sink writes six eye rows an instance, the position's and the normal's, into its record. Particles take no normal matrix, and a normal matrix has no identity of its own: it follows its transform's.
- **Models.** A model is made once: its meshes and its sections. A section is a mesh range with a material, texture bindings with their samplers, values, the instance joints its vertices use, a class and flags. A frame records an instance: the model, its joints as transforms with identity, and per section only what differs: the material, color, combiner parameters, textures, texture matrices, lights, a frame mesh in place of the section's geometry, or the section left out. Recording expands an instance into its sections' draws, which then go the way of every draw. A section's draw takes its identity from the instance and the section, so it matches across ticks whatever the kit's order. Where the middleware's state picks a section's material at runtime, as emu64's does, the instance names the material, which the kit finds in its material cache. A kit keeps its compiled models by content, so a model met twice keeps one copy. In core today `sl_model_create` makes a model of mesh handles and sections, copying each section's textures, joint map and combiner parameters; it holds the meshes' and materials' handles, which the sink checks at submit as a draw's, and `sl_model_release` releases it as a mesh's. `sl_frame_instance` records one draw per section the instance does not skip (`SL_SECTION_SKIP`), in section order, as `sl_frame_draw` would: the section's values where the instance's section gives none, the instance's anchor, and the instance's joints through the section's joint map (`joints[n]` names the instance joint of draw transform n). It records the whole instance or, with `SL_ERROR_BUSY` when its draws do not fit the frame's draws or transform, texture or light references, none of it. An id of 0 inside an owner gives `SL_ID(owner, n)`, the owner's instances counting apart from its transforms and frame meshes, and the draws of an instance with an id match by instance id, model and section ([time-and-interpolation.md](time-and-interpolation.md), Interpolation). `sl_render_stats.models` counts the models alive, those pending release included. Instance draws reach the sinks as plain draws; merging, models from imported data and weights come in later steps.
- **Depth offsets.** A material can move its depth by a constant: GX's decal offset, which emu64 puts in its projections, so a decal wins the depth test against the surface it lies on.
- **Merging.** Retained meshes of one stride and index size share device buffers, so draws of different meshes bind them once (see GPU sink, Meshes); frame meshes, in their frame's buffer, do not. Per-draw values (transforms, color, combiner parameters, texture matrices) move to storage buffers read by instance, so a batch needs only the same pipeline and textures. In core today the GPU sink writes each present's values to one storage buffer that every draw reads by its instance (see GPU sink, Draws): a present pushes no uniforms but particles', and a batch that does not blend is one call. Neighbors in a view with one pipeline, mesh buffers and textures, in recorded order or batched, are one indirect call, and every backend draws an indirect call's draws in their order, so draws whose order matters keep it (see GPU sink, Draws). SDL_GPU binds textures per call, so draws with different textures stay apart; texture arrays for textures of one size and format are a later option, taken only if a port's measurements show those changes cost. No merging step changes a frame's hash or its pixels.
- **What stays per tick.** The few vertex streams game code writes every frame, such as shadows, ropes, flags and text, are frame meshes with identity ([Resources](#resources)). 2D goes to the 2D layer with anchors, where the menus' positions follow the display at any aspect ([Logical coordinates, resolution and widescreen](#logical-coordinates-resolution-and-widescreen)).

Each kit compiles its middleware's own model data:

| Middleware | Compiled from | When | Joints |
|---|---|---|---|
| emu64 (Animal Crossing) | Static F3DEX2 display lists | Import, or first use for a list found only at runtime | The matrix each vertex was loaded under |
| J3D (Twilight Princess, other JSystem games) | BMD and BDL shapes, their GX display lists through `formats/gx` | Import | Joints and weighted envelopes |
| HSD (Melee, a test platform) | JObj, DObj and PObj trees | Import | JObjs and envelopes |
| Ninja and Ginja (Phantasy Star Online) | Ninja's model trees | Import | The trees' objects |
| grlib (Xenoblade 2, Switch) | Model resources, already in GPU vertex layouts | Import | Skeletons |

**emu64.** emu64 interprets every display list each frame: it transforms each vertex by the current matrices on the CPU as it loads, lights it there, and hands each triangle to GX in turn. Almost all of Animal Crossing's vertices are static data in its executable, so `kits/emu64` compiles each static list once into a program and its models. A list is static by emu64's own rule for its texture cache: it lies in the executable's read-only or initialized data, or in a range the game registers at boot for each module (`emu64_texture_cache_data_entry_set`). Each of emu64's commands becomes one operation of the program: state the materials and textures objects replay, a matrix read when it runs, a load of compiled vertices, a draw of a model's section, a cull bound, a rectangle, a call or jump to another list's program, or nothing where emu64 only counts it. A called list can change emu64's vertices, matrices and geometry mode, so a call ends its program and the command after it starts another. A vertex keeps its model-space position, normal and coordinates, and the matrices `set_position` draws it under, which the program captures as it runs: the stack's top and emu64's model-view normal matrix when it loads or at its triangle, or the pair the last `G_MTX` loaded for a nonshared group, which `G_POPMTX` leaves in place. Each capture is a joint of the model, with its own normal matrix. An N64 matrix (`Mtx`) is 16 32-bit words of s15.16: 8 of integer parts, then 8 of fractions, each word two elements, the first in its high 16 bits. Most of a game writes it as words, through `guMtxF2L`, its other conversions and its static data, so the kit reads a matrix as its 16 words in the host's byte order and splits them: element k's integer part is the high half of word k / 2 when k is even and the low half when it is odd, its fraction the same half of word 8 + k / 2. Read as 16-bit halves, as emu64's `N64Mtx_to_DOLMtx` reads it, a little-endian host would swap each pair. A port's game code that reads or writes a matrix through 16-bit halves goes through the words in the same way, as a Portability edit. A draw whose vertices emu64 has already moved in place, or that the program did not load, is worked out on the CPU, as `set_position` does, and counted. A section ends where the list's commands change the material. Addresses resolve when the program runs, so a segment its caller sets, such as the joint matrices in segment 0x0D, needs no recompile; vertices that are not static, or reached through a segment, are read each time, and a list that is not static compiles each time into a program without models. `G_CULLDL` becomes a bound tested as emu64 tests it. A program records the ranges it read and their hash: a range the game marks written compiles again, and validation runs hash again at every use, so a list the game rewrites is reported, not drawn stale. The kit keeps emu64's tiles from its tile commands too, and converts N64 texels as emu64 does. In the kit today the compiler makes a list's program and models, kept by the list and G_TEXTURE_GEN at its entry, the replay runs a task through the programs and gives a visitor each model's instance, each draw worked out on the CPU, each rectangle, GX list and view change, `sl_emu64_tile_command` takes emu64's tile commands as their handlers do, `sl_emu64_textures_reset` is emu64_init's part for them, and each draw's material runs dirty_check's texture block first: it sets up each dirty tile of the draw's range, a Dolphin tile from its own command and an N64 tile through texconv_tile's conversion, and makes the texture matrices texture_matrix and texture_gen make for tiles 0 and 1. The converted texels are kept by content, not by address as emu64's caches key them, so the kit shows the texels as they are at the setup, and setups that convert to the same texels share one buffer, released once no tile has held it for 30 frames. Coordinate generators 0 and 1 keep their states until a draw changes them, as GX keeps them: TEX0 through no matrix, through its texture matrix, or the normal through its texture matrix, which the draw material's `texture_matrices` and `texture_mtx` give. A triangle draw under a decal mode gets emu64's decal offset as its material's depth offset (Depth offset). A section's normals reach its generators through its joints' normal matrices, as emu64's reach them in view space; as the recorder makes joints world matrices, the camera's rotation joins the matrix of a generator that reads the normal.

Each tick the replay runs the short lists the game builds that frame through their programs, and the recorder records what it gives into the frame. Everything sits in world space under a view whose camera is emu64's position matrix V, which holds the camera Animal Crossing multiplies into the projection, so core's view-space values are GX's: models become instances, their joints transforms of V⁻¹ times their position matrices with V3⁻¹ times their normal matrices as normal matrices, except that a normal matrix that is not finite, which emu64's normalization gives a joint whose matrix is singular (an actor scaled to 0, say), is left unset, so the transform's own matrix stands in, and is no refusal; emu64's lights sit at V⁻¹ times their positions, with dirty_check's coefficients; and each draw worked out on the CPU becomes a frame mesh in world space. A view is appended before the first draw after a projection, viewport or scissor change, so a menu's orthographic projection is a view of its own; GX clears the frame buffer as it copies it out, so the first view a task appends clears colour and depth to the copy clear the port last gave (`sl_emu64_set_clear`), and no view clears before the port gives one, which a port with a GX seam never does: the GX front end's first record clears its frame, and the kit draws over it; and each rectangle is a frame mesh, with draw_rectangle's or fill_rectangle's corners and coordinates, in a view of normalized device coordinates. Identity comes from owner markers, G_NOOPs of tag `SL_EMU64_TAG_OWNER` the port writes into the frame's lists at `Actor_draw`: `w0` holds G_NOOP in bits 24 to 31 and the tag in bits 16 to 23, and `w1` the owner, or 0 to close. An object draws into several of the frame's lists, which run one after another, and core takes each owner once a frame, so the port gives an object an owner per list, the same from run to run: Animal Crossing's gives an actor in list i `(offset << 4) | (i + 1)`, offset its address less main memory's base. Where the object's drawing starts, the port writes an opening marker at the head of each list and keeps where; where it ends, it takes back the marker of each list the object wrote nothing into, setting the head back to it, and closes each other list with a marker of owner 0. So a list the object did not draw into is left as it was. When the object is removed, the port passes each of its owners to `sl_emu64_forget`, so a later object at the same address starts unmatched. The recorder gives every id itself, as core gives id 0 within an owner: instances count in recording order, transforms by the order their joints' keys (the `G_MTX` address, the joint's matrices and V) first appear, with the lights' transforms in the same count, as each owner records the lights it draws with anew, and frame meshes in recording order; a key seen again in the owner reuses its transform. Outside every owner every id is 0 ([time-and-interpolation.md](time-and-interpolation.md), Identity). The recorder counts views past `max_views`, stray closes, owners left open, a V that cannot be inverted, texture rectangles on a tile of no size, and refusals.

The port's glue calls the kit through `sonar/emu64/emu64.h` from emu64's entry points. `sl_emu64_create` makes, while the render module runs, an emu64's materials and textures objects as emu64_init leaves them, its static ranges, program cache and replay; the port adds as static ranges the executable's read-only and initialized data, which `sl_mem_image_data` gives, as emu64's own rule takes `_f_rodata` to `_e_data`, and a game linked into the executable needs no registration of its modules; `SL_EMU64_VALIDATE` makes every use of a program hash its ranges again. `sl_emu64_destroy` releases them in reverse order, before the render module stops. `sl_emu64_static_range` adds a range to the static ones, so a list in it compiles with models at its next compile, and `sl_emu64_written` marks a range written, so the programs that read it compile again at their next use. `sl_emu64_task` is emu64_init then emu64_taskstart: it calls `sl_xform_forget` for the owners `sl_emu64_forget` queued, in the order queued, starts a frame of the materials and textures objects and resets them and the replay, then runs the task's lists through a recorder into the frame, which the port begins and submits. `sl_emu64_set_clear` takes `GXSetCopyClear`'s colour and depth, which the port passes where the game sets them; as the clear is set while one task's frame is copied out, it applies from the next task, as GX's applies to the next frame. A port with a GX seam, such as Animal Crossing's since M6 step 6h, passes none: the GX front end records into the same frame and clears it. `sl_emu64_refresh`, emu64_refresh, makes every program hash its ranges again at its next use, so until it runs, or under validation, a changed static vertex draws stale. `sl_emu64_get_stats` counts from create on the compiles, transient ones included, and of those the recompiles of a list the cache dropped by a write or a changed hash; vertex holes replayed and lists compiled transiently; draws worked out on the CPU as the replay runs them; refusals, the replay's aborts, bounds, stack overflows and loads past 127 entries, the recorder's, and the kit's own: a range or a run out of memory and a forget core refuses; and views past `max_views`. It gives the programs alive, transient ones not, and the instances core took in the last task alone.

## Materials

### Classic materials

A classic material can express everything the GameCube's TEV pipeline can. It is an immutable object created from a description, usually by a format module from GX register data in an asset, by a kit at runtime, or by the transitional GX front end from state it has seen.

The description covers:

- **Combiner.** Up to 16 stages, each with color and alpha inputs, operation, bias, scale, clamp, output register, constant selection, swap tables, and texture and rasterized-color sources.
- **Indirect texturing.** Up to 4 indirect stages, 3 matrices with scale exponents, bias, wrap, bump alpha, and coordinate accumulation.
- **Texture coordinate generation.** Up to 8 generators: source, matrix, normalization, post-transform matrix, emboss.
- **Lighting channels.** Two color and two alpha channels: material and ambient sources, up to 8 lights, diffuse function, attenuation (spot and specular). The transitional GX front end lights both channels on the CPU, per vertex, as Dolphin's software renderer does (`sl_gxf_channel_color`), and draws them as the vertex's two colors, which each stage's combiner picks between.
- **Alpha test.** Two comparisons and a logic combination; early or late depth relative to the test.
- **Fog.** Linear, exponential, squared exponential and their reverse forms, with range adjustment.
- **Blend.** Blend factors, subtract, logic operations, color and alpha write masks, destination alpha.
- **Depth.** Compare function, write, depth from texture.
- **Cull mode.**

Core takes the combiner today. `sl_material_desc.combiner` describes the stages, swap tables, alpha test and fog (`sl_combiner_desc` in `render.h`), numbered as the GX API numbers them, with the fields of the material decoder's TEV stages in the same meanings, so a format module copies them across. A draw of such a material gives the registers' starting values, the konst colors and the fog's values in `sl_draw_desc.combiner_params`, laid out as the decoder's per-draw parameters but for the fog's range table, which runs from the viewport's edge to its center. `sl_material_create` refuses a combiner with a value outside its field's range. The alpha test is GX's: two comparisons of the output alpha with 8-bit references, combined by AND, OR, XOR or XNOR. Fog is Dolphin's: each function on the 24-bit depth, perspective or orthographic, with the range adjustment across the viewport's width, blended into the color in 256ths. `sl_combiner_desc.output` quantizes what the combiner writes as an RGBA6 EFB keeps it, 6 bits a channel read back with their top bits repeated below, optionally after Dolphin's 2 x 2 ordered dither of the color, which comes before fog. `constant_alpha` is GX's destination alpha: the target's alpha is written as a constant while the color still blends by the combiner's alpha. Without dual-source blending, which SDL_GPU lacks, the GPU sink draws a draw whose color blends by the source's alpha twice, as Dolphin once did: the color with alpha masked, then the constant alone where the first passed the depth test. Indirect texturing is Dolphin's too: every stage's coordinates are fixed point, in 128ths of a texel of the span `sl_combiner_params.texcoord_size` gives (the texture's size by default), and each stage may offset them by one of up to 4 lookups through a matrix or the S and T forms, wrap them, add the previous stage's, and take a bump alpha that the rasterized color can read. `depth_texture` is GX's z texture, as Dolphin emulates it: the last texel sampled, read as 8, 16 or 24 bits of depth, plus a bias, replaces the 24-bit depth or adds to it, wrapped to 24 bits, and fog reads the result; `early_depth` tests and writes depth before the combiner, so the fragments it discards keep their depth and a z texture changes only fog. The GPU sink draws these with two variants of the combiner's fragment shader, one writing depth and one with early fragment tests. Coordinate generation is GX's as Dolphin generates coordinates: up to eight generators (`sl_combiner_desc.texgens`) replace the mesh's coordinates, each the position, normal, binormal, tangent, color 0 or a set of texture coordinates through its texture matrix and then its post matrix, optionally normalized between them, or color 0's or color 1's red and green, or an emboss generator, GX's bump mapping, which moves an earlier generator's coordinates toward one of the draw's lights along the tangent and binormal. A draw gives the matrices as transforms of its frame (`sl_draw_desc.texture_xforms`), so they blend by id and snap with a cut of the draw's view; a missing one is the identity. A projected generator's s and t are divided by its q in the fragment shader unless q is 0, and a source the mesh lacks reads 0. The GPU sink reads a combiner draw's generators and blended matrices from its generate block in the present's records (GPU sink, Draws); particles take none. The `combiner_texgen` scene checks each source, flag and matrix against the texel it must land on. Lighting channels are GX's as Dolphin's software renderer lights them, per vertex (`sl_combiner_lighting`): `sl_combiner_desc.channel_count` sets how many of the rasterized colors the channels give, each from its material and ambient sources, the lights in its mask, its diffuse function and its attenuation. A light is the frame's (`sl_frame_light`): it sits at its transform's translation and points along its z axis, so it blends, snaps and cuts with that transform, and a draw names up to 8 of them (`sl_draw_desc.lights`), which its channels and emboss generators number from 0. The ambient and material registers are per-draw parameters. The GPU sink lights in the vertex shader, in view space, from the channels, registers and lights in the draw's light block in the records; particles are never lit. The `combiner_lighting` scene checks each source, diffuse function, attenuation and channel count against the color it must give. The material's blend, cull, depth flags, depth compare and alpha cutoff still apply. The transitional GX front end copies each GX material's stages with their indirect lookups, alpha test and fog into a combiner (`sl_gxf_material`), binds the lookups' maps, passes each coordinate's span from its SU scale, leaving a test that keeps every alpha off and the cutoff at 0, and gives each draw the registers' parameters; a draw whose fog A or C is not finite is drawn without fog. Blending is taken too, as `SL_BLEND_CUSTOM` equations and write masks: the front end maps GX's factors, subtraction and color and alpha updates as Dolphin's `BlendingState` does, writing alpha to an RGBA6 EFB alone. An RGBA6 EFB sets the combiner's output to 6 bits, dithered when the material dithers, and the clears keep the bits the pixel format does: RGBA6's 6 a channel, RGB565's 5, 6 and 5, and Z16's top 16 of depth, and a format without alpha an alpha of 255, as Dolphin's EFB holds it. Destination alpha writes its constant to an RGBA6 EFB through the combiner. `sl_combiner_desc.write` replaces what the combiner writes with 0, 255 or its value inverted, and the front end draws logic ops with it as Dolphin draws them without logic ops: CLEAR, SET, INVERT and COPY_INVERTED by the write, NOOP as no color write, and the rest approximated by blend factors, exact only where the op is. A logic op with destination alpha writes the constant too, which Dolphin leaves undone. The front end takes each material's z texture and early depth test, and passes the z texture's bias in the draw's parameters.

**Depth offset.** `sl_material_desc.depth_offset` moves a material's fragments' depth by a constant, as GX's decal offset in emu64's projections does: clip z gains the offset times w, so the depth moves by the offset itself; 0 moves nothing. `sl_material_create` refuses an offset that is not finite. The material cache keys it by its bits, with or without `SL_MATERIAL_NO_DEPTH_TEST`, as the depth written moves too. The GPU sink folds it into every clip matrix a draw uses, adding the offset times row 3 to row 2: a rigid, skinned or frame mesh draw's current and previous clip matrices, and a particle draw's, with the projection's columns that make its quad. The offset is constant: nothing scales it by the slope.

The material decoder (`sonar/gx/material.h`) builds a description from GX register state. It tracks the BP and XF registers a display list or FIFO log writes, applying BP masks as the GPU does. A combiner register and a konst color share each of their BP addresses; the state keeps the last write of each kind. The decode covers the combiner stages with their indirect lookups, swap tables, alpha test, blend, depth, fog and framebuffer format, the texture coordinate generators and the lighting channels' controls. The XF unit counts generators and channels apart from the BP, and the material keeps both counts. Its values are numbered as the GX API numbers them. Two states describe the same material exactly when their decoded bytes are equal, so a decoded material can key a cache directly. The combiner registers' starting values, the konst colors, the channels' ambient and material colors, the indirect matrices and the fog's coefficients decode separately, as per-draw parameters.

**Materials made at runtime.** A kit whose middleware sets GX's material state while it runs keeps that state in the middleware's terms and describes the material the state draws as. Core's material cache (`sl_material_cache` in `render.h`) makes one material per description as it draws. It leaves out the debug name, the stages, indirect stages, generators and lighting channels past their counts, the blend equation outside a custom blend and the depth compare without a depth test. A material nothing has found for 30 frames is released. `kits/emu64` keeps emu64's combine mode, othermode, geometry mode, colors, fog factors, projection and lights, and marks dirty what each command changes, as emu64 does. Before each draw it makes GX's state as emu64's `dirty_check` and its rectangles leave it, and gets the draw's material from the cache; the registers, ambient color and fog values are the draw's parameters. emu64's GX state has history: a combine mode sets only the stages it uses, and a fill rectangle's stage orders stay until the combine mode is mapped again. So the same N64 words can draw two ways and different words one way, and the kit keys a material by its description.

**emu64's rewritten combines.** emu64 draws a `G_SETCOMBINE` by its N64 words, then writes over the command in its display list (`replace_combine_to_tev`): a `G_SETCOMBINE_TEV` whose words name GX's inputs directly, when neither cycle reads TEXEL1 and each cycle's color and alpha `b` input is zero or its `d` input, or else a `G_SETCOMBINE_NOTEV`, which draws by the N64 words again. A later run of the list reads the rewrite, and the two paths can make different stages from one mode. The kit draws as emu64 does without writing the game's lists. Its program cache remembers, by address, each `G_SETCOMBINE` of a static list that has run, whatever program ran it, so two programs over one list share it. A command not remembered draws by its words and is remembered; a remembered one draws by `G_SETCOMBINE_TEV`'s words where the test passes and by its own otherwise. A range marked written (`sl_emu64_written`), or a program whose ranges hash differently, forgets the commands in it, as the game's write undoes emu64's rewrite. What the cache remembers lasts across tasks and `sl_emu64_task`'s resets, as emu64's rewrites outlive emu64_init. A list that is not static is the game's to build again, so its commands draw by their words each time. A list the console's emu64 has already rewritten, as the reference under the port's `--diff` does ([validation.md](validation.md), Differential tests), holds the rewrite itself, which the kit reads as it reads any command. A static command the cache has no memory to remember is counted among the refusals.

Values that change per draw live outside the material, in per-draw parameters, which can be interpolated:

- constant colors;
- combiner register colors;
- texture matrices;
- references to the frame's lights;
- fog color and range;
- material and ambient colors.

The presenter blends the draw color, the combiner registers and konst colors, the fog values, the indirect matrices and the channels' ambient and material colors ([time-and-interpolation.md](time-and-interpolation.md), Model). Texture matrices are transforms of the frame, and a light moves with its transform, so both blend by id; a light's color and coefficients are the current frame's.

**Integer precision.** In the Exact tier, the combiner reproduces the original's integer precision: 8-bit inputs a, b and c, signed 11-bit registers and d (-1024 to 1023), and the original rounding and clamping. It also reproduces the 6-bit color quantization of the RGB6 and RGBA6 framebuffer formats when the kit declares one. A Liberty-tier setting switches to floating-point math for HDR enhancements. The GPU sink's ubershader does the integer math today, as Dolphin's pixel shader generator writes it out; the RGBA6 quantization is in the combiner's output, and the Liberty setting comes later.

### Programmable materials

A programmable material is a set of precompiled shader modules plus reflection data (resource bindings and constant buffer layout). Uses:

- enhancement passes;
- native content a port adds;
- Switch games, whose materials are compiled shaders with game code filling constant buffers by offset.

## Copies, render targets and readbacks

GameCube games copy framebuffer regions into textures for:

- reflections, refraction and heat haze;
- blur and bloom;
- shadows, by packing depth into color;
- motion blur and screen transitions.

A copy operation has:

- a source view region;
- a destination texture;
- a conversion: color formats, intensity conversion, depth as Z8/Z16/Z24 reinterpreted as color, as in Twilight Princess's depth copy read back as IA8;
- an optional 2x box downsample;
- an optional clear.

Copies stay on the GPU. They scale with render scale by default. A kit can mark a copy *native size* when the game samples it at fixed texel positions.

**In core today.** `sl_frame_copy` records a copy after a view's draws, into a texture created with `SL_TEXTURE_COPY_TARGET`. That texture is RGBA8 of one level, and a draw later in the frame or in a later frame samples it. The GPU sink ends the view's pass and runs `copy.frag` over the copy's size. It then resumes the pass and clears the source rectangle when the copy asks for it. The copy follows Dolphin's copy shader, in integers:

- each pixel's color, or its 24-bit depth as three bytes;
- the 2 x 2 average for a half copy, or the block's bottom-right pixel for depth;
- the filter's three rows in 64ths, kept to 9 bits and then to 255, with the rows past the source clamped when asked and those past the target always;
- the gamma;
- the Y, U and V of an intensity copy;
- the channels and bits of the format, written back as a texture of that format decodes them.

GX's depth formats are its color formats applied to the depth's bytes, so Z8 is R8 of a depth copy and Z16 is RG8. The null sink checks each copy's texture and source against the main target, in logical pixels, and the frame's hash covers the copies. Copies scale with the render scale, as Dolphin's do at its internal resolution: a copy target is made at the render scale, with any texels it starts with repeated over its pixels, and after a change of scale each copy target a present uses is made again at the new one, its texels resampled to the nearest, before the present draws. A copy reads and writes render pixels, so a half copy averages 2 × 2 of them and the filter reads the render rows next to each. A copy keeps its logical source on a wider display: it reads the logical pixels where its view's anchor put them, and a stretched view's copies read the logical size in the middle of the display, so a copy target's size never depends on the aspect ratio. Copies of native size are not taken yet, and copies read only the main target. The `copies` scene checks every format and flag against values worked out by hand.

The transitional GX front end turns each EFB copy to a texture (BP 0x52) into a copy after the draws before it, with the source, format, clamps, gamma, halving, intensity, filter rows and clears from the copy registers, and depth for the Z24 pixel format. The draws after a copy start a view. It keeps one copy target per address and size, and a texture map at that address, of that size and in the format the copy is read back as (I8 for R8, IA8 for RG8 and so on), binds the target instead of decoding memory. Nothing tells it when a game writes over that memory, so the target wins until it is released, 30 frames after anything last used it. Copies to the XFB are left to `sl_gxf_record`.

**Display copies.** The copy of the final image to the video output becomes presentation. Its vertical filter and gamma are applied in the Exact tier and are optional otherwise.

**Readbacks.** The CPU reading pixels back can affect gameplay. Twilight Princess uses `GXPeekZ` for visibility checks. sonarlib offers:

- **`sl_query_depth`.** Results arrive a fixed number of ticks later, set per port (one by default). The kit or port adapts the caller to the delay. The delay never depends on GPU load: when the GPU is behind, the tick that receives the result waits for it, so behavior driven by queries is the same on every host.
- **`sl_query_occlusion`.** For "is this point visible" checks, the more common reason for a depth read.
- **Synchronous reads.** Allowed only at 1x without interpolation, as an Exact-tier fallback for validation. They stall the GPU.

## Captures

A capture is a submitted frame flattened into what its combiners read, for comparing two recorders that draw the same thing in different ways: a kit that skins, lights and generates on the GPU, and the GX front end that does all of it on the CPU ([validation.md](validation.md), Differential tests). It depends only on what was recorded, not on the sink.

**The flag.** `SL_RENDER_CAPTURE_FRAMES` (render.h) turns captures on. With it, the renderer keeps a copy of each mesh's vertices and indices from `sl_mesh_create`, hashes each texture's content at `sl_texture_create`, and builds each frame's capture on the game thread at `sl_frame_submit`, after the sink's checks. `sl_capture_take` gives the last frame's capture to the caller, who frees it with `sl_capture_free`; one not taken is freed at the next submit. Building a capture allocates, the one exception to nothing allocating after init besides creating resources. Without the flag nothing is kept, hashed or built, and `sl_capture_take` gives NULL. The frame hash is the same either way, and the sinks never see captures.

**What a capture holds** (render_capture.h):

- **Triangles.** Every draw's triangles, lines and points in the order its range gives them, each vertex as the combiner reads it: its position in clip space, its normal in view space, its rasterized colors 0 and 1, and its texture coordinates 0 to 7, divided by q where projected. Positions take the current frame's matrices, as a present at alpha 1 shows them, with the material's depth offset folded in as the GPU sink folds it (clip z gains the offset times w), and without anchors or the display's aspect. Lighting channels and coordinate generators are evaluated per vertex as the GPU sink's vertex shader evaluates them (`shaders/mesh.hlsli`), and attributes and lights are read as `gpu_sink.cpp` reads them, so a format the GPU sink treats as absent is absent here too.
- **Draws by description.** Each draw's view, label, primitive, material, combiner, parameters, draw color, textures and samplers, normalized so nothing evaluated into the vertices is compared twice: the material without its depth offset, which is in the positions, so that an offset and vertices moved by it compare equal, the combiner without its generators and lighting, the parameters without the ambient and material registers and with each texture coordinate size of 0 replaced by its texture's, and the draw color zeroed for a combiner material. What no sink reads, and recorders fill differently, is left out too: the material's `SL_MATERIAL_UNLIT` flag; the combiner's alpha reference where its comparison is always or never true; with the combiner's fog `SL_FOG_NONE`, every `fog_` parameter; and without a depth texture, `depth_bias`. These are not `SL_CAPTURE_IGNORE_*` flags, since no sink shows them whatever the caller asks.
- **Textures by content.** A texture's hash covers its size, its level count and every level as RGBA8 as the GPU sink samples it, so equal texels in different formats hash equal. A copy target's hash is 0, and copy targets compare by size.
- **What is left out.** Particle sets, draws the sink's checks refused and draws of a mesh without a position the GPU sink can draw are counted in `skipped`; copies are counted in `copies`. Clears and per-fragment work (the stages, fog, the alpha test and the blend) are compared by description only, and the division by q is per vertex, not per fragment.

**Comparing.** `sl_capture_compare` walks two captures' triangles together, not their draws, since the GX front end merges consecutive equal draws and a kit may split them. For each triangle it compares the primitive and vertex count, the view's target, viewport and scissor, the material and combiner, the parameters, the draw color, the textures slot by slot and the samplers of the bound slots, each exactly, then the vertices within tolerance. A triangle agrees in any rotation of its vertices that keeps the winding. Normals are compared only where both draws have them, and colors and texture coordinates only where the first capture's combiner reads them: a color no stage reads is not on screen, and recorders make it differently. The first difference is named by triangle, vertex, field and index, with both captures' draws. Each part can be ignored with an `SL_CAPTURE_IGNORE_*` flag; the default tolerances are 1/1024 of the larger of 1 and |w| in clip space, 1/256 for normals, 1 for colors and 1/4096 for texture coordinates.

**Labels.** `sl_frame_label` labels the draws recorded after it with a recorder's own value, such as the address of the command that made them, until the next label; each frame starts at 0, and an instance's draws take the label current at `sl_frame_instance`. Captures report the label with each draw, so a difference leads back to the command that made it. Sinks and the frame hash ignore labels. `kits/emu64` labels an instance's draws with the address of its model's first command, a draw worked out on the CPU with its command's, and a rectangle with its first command's.

## Logical coordinates, resolution and widescreen

Views are recorded in *logical* coordinates: the console's framebuffer space, for example 640×480 or 640×528. The renderer maps logical space to:

- the **render resolution**: logical size × render scale, or set by dynamic resolution;
- the **output resolution**: the window's drawable size.

**In core today.** `sl_render_desc.render_scale` sets an integer render scale, 1 to 16, and `sl_render_set_scale` changes it from the next present, as one change of the main target and the copy targets: views, viewports, scissors and copies stay in logical pixels, and the frame's hash is the same at every scale. Dynamic resolution and the `sonar.video.*` setting that would apply a scale are not taken yet. Core's own lines and points stay one render pixel wide; the GX front end's are drawn as quads of logical pixels, so they scale.

**Widescreen** is a Presentation-tier feature with three parts:

1. **Wider logical space.** The main 3D view gets a wider logical width, and its projection widens horizontally. Vertical field of view is unchanged.
2. **Anchored 2D.** Each 2D layer item carries an anchor: left, center or right keep its shape against that part of the display, and stretch stretches it across the display as the game drew it. Kits set these for each middleware's 2D system, and ports override them per element where a game draws HUD elements through 3D views.
3. **Wider culling.** A culling hook draws objects at the new edges that the game culls, without changing what game code sees ([Distance and detail](#distance-and-detail)). This needs a port edit, of the Enhancement kind.

**In core today.** `sl_render_desc.aspect_width` and `aspect_height`, or `sl_render_set_aspect` from the next present, set the display's aspect ratio. The GPU sink widens the main target to it by an even number of logical columns, half on each side: 640 × 480 at 16:9 is 854 × 480. A ratio no wider than the logical size's shows the logical size. Each view carries an anchor (`sl_anchor`). A centered view, the default, sits at its logical size in the middle of the display, and a left or right one against that edge, with black beside it. A stretched view's viewport and scissor stretch across the display and its projection widens, so its vertical field of view holds and shapes keep their proportions. In a stretched view each draw carries an anchor too: centered, the default, it is drawn as the widened projection shows it, so 3D sees further to the sides; left and right keep its shape against that edge, for HUD elements a game draws in its 3D views; and stretched, it stretches across the display as the game drew it. The null sink checks the anchors, and the frame's hash covers them but not the aspect ratio. Views of the 2D layer (`SL_TARGET_LAYER`) are placed the same way, at the window's resolution (see GPU sink). Items of the 2D layer other than views and draws, and the wider culling hook, are not taken yet.

**The 2D layer composites after upscaling**, at output resolution. HUD text and icons are never blurred by the upscaler or by temporal anti-aliasing.

## Distance and detail

On the console, draw distance and detail were fixed. The game culls objects by distance and screen bounds, picks a level of detail, and hides the edge with fog. Players expect to change these, and the library provides the settings, the overlay page and the hooks.

| Option | Changes | Hook | Tier |
|---|---|---|---|
| Object draw distance | Scales the game's distance and screen-bounds culling | The game's cull check (port), or the middleware's (kit) | Presentation in draw-only mode; Liberty in draw-and-update mode |
| Far plane | Moves each view's far clip plane out | None: views carry the camera ([decisions.md](decisions.md) D30) | Presentation |
| Level of detail | Biases model detail choices toward the detailed model | Where the game or middleware picks a model | Presentation |
| Effect distance | Scales particle and effect culling | The particle kit (JPA, HSD particles) | Presentation |
| Fog | Moves fog start and end with draw distance, or turns fog off | None: fog is a per-draw parameter | Liberty |
| Texture detail | Mip LOD bias and anisotropy | None: samplers | Presentation |
| Shadow distance and resolution | Shadow maps from extra views | None | Liberty |

**Drawing and updating.** In many games one check decides both what is drawn and what is simulated. Animal Crossing computes each actor's cull flag in its draw pass from the projection matrix. The next update pass skips culled actors unless they are flagged to keep moving or are NPCs. Culled actors with a field id, such as villagers and placed structures, are deleted when they are outside the player's current map block. Widening that check, for draw distance or for widescreen, would change simulation. A culling or detail hook therefore returns two results ([decisions.md](decisions.md) D40):

- **The game's result**, computed with the original camera and distances. Game code keeps reading this one.
- **The drawing result**, computed with the options applied. Only drawing reads it.

A draw distance option has two modes. In **draw-only** mode, simulation is unchanged. Game draw code that runs only because of the drawing result must not write state that simulation reads. The sweep checks this ([validation.md](validation.md)), and a port lists any draw function that does; its objects keep the game's result. Objects shown only because of the option can stand still, because the game does not update them, and objects the game deletes or has not created yet cannot be shown. In **draw-and-update** mode, game code reads the widened result too: distant objects move, and the run is no longer Exact. A port offers it only where it has checked the effect on gameplay, and replays record the mode, like the mod set.

Detail choices made by game code stay at tick rate, like other discrete outputs ([time-and-interpolation.md](time-and-interpolation.md)). A port whose game has a distance or detail decision outside these hooks, such as grass density or animation detail for distant actors, adds an option for it under `port.*`.

## Post-processing and upscaling

The post chain runs between the 3D scene and the 2D layer. Every stage is optional and ordered by the chain description.

| Stage | Options | Tier | Backends |
|---|---|---|---|
| Upscale | Point, bilinear, area, bicubic, sharp bilinear, FSR 1 (EASU), NVIDIA Image Scaling | Presentation | All |
| Sharpen | RCAS, CAS | Presentation | All |
| Anti-aliasing | MSAA on scene targets, SMAA, FXAA | Presentation | All |
| Temporal (later) | TAA, temporal upscaling (FSR 2 sources, Snapdragon GSR 2) | Presentation | `sdlgpu` first |
| Color | Tone mapping, color grading lookup tables, gamma, color-vision filters | Liberty | All |
| Effects | Bloom, ambient occlusion, depth of field, screen-space reflections | Liberty | All; some `sdlgpu` only |
| Output | SDR, HDR10, extended linear | Platform | `sdlgpu` |

**In core today.** `sl_render_desc.post`, or `sl_render_set_post` from each window's next present, sets an antialias, an upscale and a sharpen (`sl_post_desc`), in the order they run; the null sink refuses it. The GPU sink draws the main target into each window's letterbox through them, in place of the swapchain's blit, and the 2D layer and the UI over that. SMAA 1x antialiases the main target at its own size first, with luma edges, at its high preset or its ultra one (`SL_ANTIALIAS_SMAA_ULTRA`), which finds edges of half the contrast and searches twice as far along lines and diagonals: `smaa_edges.frag`, `smaa_weights.frag` and `smaa_blend.frag`, the first two also built at the ultra preset, around Jorge Jimenez et al.'s `SMAA.hlsl`, vendored unmodified in `third_party/smaa` under MIT, with its area and search textures, uploaded on first use. It blends the target's stored values, which are gamma-encoded, and runs at each window's present, so two windows antialias the same image twice. Point, bilinear, sharp bilinear (whole-texel scaling, then bilinear for the remainder), area (each window pixel averages the texels it covers, for windows smaller than the target) and bicubic (Catmull-Rom) are `upscale.frag`; FSR 1's EASU is `fsr_easu.frag`, and a letterbox smaller than the target in either axis takes area instead, since EASU only upscales. RCAS (`fsr_rcas.frag`) sharpens the upscale at the letterbox's size, from `sharpness`, 0 to 1, defaulting to FSR 1's 0.2 stops. Both FSR 1 shaders are adapted from AMD's FidelityFX SDK v2.4.0, from `ffx_fsr1.h` and `ffx_core_gpu_common.h`, which its license lists under MIT. RCAS has two changes: its limiters cannot divide 0 by 0 on black or white, and its resolve divides exactly, so flat colors stay as they are. Bilinear without sharpening is the blit, as before. The chain changes only what windows show, never the main target, its readback or the frame's hash. What the device cannot make leaves the window to the blit, logged once. NIS waits for compute shaders in the gpu layer, since NVIDIA ships it only as compute shaders. MSAA is the main target's (see GPU sink, Main target). CAS, FXAA, the later stages, and the `sonar.video.*` settings that would choose a chain are not taken yet.

**Motion vectors.** The interpolation system already keeps previous and current transforms for every tagged draw. The vertex shader can write per-pixel motion vectors from them at small cost. This is what makes temporal upscaling feasible without per-game work. The 2D layer stays outside it, and so does content without identity, which is marked reactive.

**In core today.** Motion is between two presents, not two ticks, so the presenter keeps what each present showed: the presented matrix of every transform whose id the frame has once, and every view's presented camera. The next present hands them back in `sl_resolved_frame` as `previous_xforms` and `previous_cameras`, with a history flag per transform and per view (`xform_history`, `view_history`). History holds while the pair is the same, and across a new pair for the transforms and views the pair matched (time-and-interpolation.md, Snapping). Snaps, cuts, gaps, repeated ids, transforms without identity, and transforms or views new since the last present have none; their previous is their current, so they have no motion and are reactive. A frame the display never showed as current is not judged, so a snap inside it goes unseen. With `SL_RENDER_MOTION_VECTORS` in `sl_render_desc.flags`, the GPU sink keeps an RG16 float target beside the main target, at its size, and `sl_render_read_motion` reads it back as two floats per pixel: where each pixel was at the last present minus where it is now, in the main target's pixels, y down. Opaque draws that write depth and color write it, from the previous matrix and camera the vertex shader is given beside the current ones; blended draws, draws that write no depth, and the 2D layer leave it alone, and a view's color clear writes 0. A transform without history moves with its camera alone. A device without the format runs without the target, with a warning, and the null sink has none. Nothing reads the target yet: temporal upscalers come later.

**Dynamic resolution.** A controller adjusts render scale within configured bounds to meet a GPU frame-time target, measured with fences. An upscaler is required when it is on.

**Licensing.** Upscalers and filters are included only from source under GPLv3-compatible licenses: FSR 1, CAS, NIS, SMAA and Snapdragon GSR qualify. AMD's FidelityFX SDK is mixed: most of it ships binary-only by default, and only listed source files are MIT. Vendor upscalers that ship only as proprietary binaries (DLSS, XeSS, FSR 4) load as plugins through the upscaler interface, under the license permission in [decisions.md](decisions.md) D28. They are never linked into the library.

## Scene understanding

Shadows, reflections, dynamic lights and fog volumes need to know what is in the scene: which draws are terrain, which are characters, which lights exist, which surfaces are water. pso-rewritten showed these effects work well on GameCube content once surfaces are tagged, but its tags were placed by hand. sonarlib builds the same knowledge without per-game code ([decisions.md](decisions.md) D30), from four sources:

1. **The hardware model.** The frame already states the lights and which materials they light, fog, blend and depth modes, indirect texturing, and the copy graph: which copies feed which later draws.
2. **Kits.** The middleware knows model kinds (map, character, effect), skinning, particle systems, 2D and cameras.
3. **Analysis.** At import, static geometry, normals and texture statistics. At runtime, across ticks: objects that never move, meshes that follow the camera (sky), multiply-blended quads under characters (blob shadows).
4. **Rule files.** Data that assigns or corrects classes by asset, material or texture. An analysis tool proposes rules, and the overlay shows each draw's class and edits rules live. Rules ship like texture packs.

Each draw ends with a class, such as world, character, sky, water, effect, blob shadow or HUD, and flags: static, lit, casts shadows, receives shadows, reflective.

sonarlib provides the passes that read them:

- shadow maps, rendered from the frame's own lights;
- planar, probe and screen-space reflections for reflective classes;
- per-pixel lighting from the game's own light parameters;
- clustered dynamic lights;
- volumetric fog.

All of them are Liberty tier and off by default. With replacement shadows on, the game's blob shadows can be hidden by class. [capabilities.md](capabilities.md) covers extra views of a recorded frame, which shadow maps and planar reflections use, and their limits.

## Texture replacement

- **Replacement packs** use Dolphin's naming scheme and hashing, so existing packs work. A replacement may be a different size; render-to-texture copies are never replaced.
- **Custom mip chains.** Some textures hold hand-made mip levels that create distance effects, such as fog cards and water. The importer flags them in asset metadata instead of detecting them at runtime. At higher render scales, the shader adds a log2(render scale) LOD bias for flagged textures so their look holds.

## Debugging

- Every view, pass and resource carries a debug name for RenderDoc and other GPU debuggers.
- The overlay shows:
  - draw, pipeline and copy counts;
  - ubershader fallbacks;
  - pipelines compiling;
  - render scale;
  - a heat map of interpolation snaps.
