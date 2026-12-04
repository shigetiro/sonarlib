# Changelog

All notable changes to sonarlib are recorded here. The format follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and versions follow
[semantic versioning](https://semver.org). Before 1.0, a minor release may change the API and the ABI; each such
change is listed with what callers have to do.

## [Unreleased]

### Added

- CodeWarrior's fused multiply-add intrinsics in `sonar/legacy/compiler.h`: `__fmadds`, `__fmsubs`, `__fnmadds` and
  `__fnmsubs` on floats and `__fmadd`, `__fmsub`, `__fnmadd` and `__fnmsub` on doubles, each through `sonar/legacy/fp.h`,
  rounded once as the console's instruction rounds it. A decompilation that spells each of the console's fused
  multiply-adds as the intrinsic builds as a port with no edit and gets the console's bits, where `fmaf` would call the
  C library on a host without fused multiply-add.

- Draws over the scene that stay in the world between ticks: the Ninja kit's `sl_ninja_screen_state` gains
  `scene_view`, appended, the scene's view matrix by which a draw of the kind `SL_NINJA_SCREEN_OVER_SCENE` was placed
  in that camera's eye space, as a particle's sprite the game projects from the world. The kit records such a draw in
  that view's world under that camera (a matrix that cannot be inverted is refused), and core shows a view marked
  `SL_VIEW_OVER_SCENE` with the view matrix of the scene view before it through the camera that view shows at a
  present between two ticks ([frame.h](include/sonar/render/frame.h), `SL_VIEW_OVER_SCENE`). A caller built before
  has NULL in it: the draw where the tick's camera put it, as before.

- Shape motions in the Ninja kit: `sl_ninja_shape_create` makes a morph of a chunk compile from a shape motion's rows
  of vertex and normal keys (`sl_ninja_shape_desc`, `sl_ninja_shape_row`, `sl_ninja_shape_key`), once, and
  `sl_ninja_shape_weights` gives a frame's weights as Ninja's shape draw picks its two keys, which a chunk desc draws
  the morph (`sl_ninja_shape_morph`) at on the GPU, in place of the game's blend of every record on the CPU each draw.

- `sonar_port_tree_lock(test...)` in `SonarPort.cmake`: the tests given take one ctest lock named by the build's tree,
  for tests that build a target or run `sl_port.py` on the build's `sl_port` folder while ctest runs. The tests of
  `sonar_port_declarations` and `sonar_port_puns` take it, so a port's tests can run in parallel (`ctest -j`).

- Lights of the scene from a kit, in `sonar/render/frame.h`: `sl_frame_scene_light` adds to a view a point light that
  the game's own data says gives light, a lamp a map places, a spell's or a blast's light, an item's glow, as a kit's
  light record (`sl_scene_light_desc`: a position, optionally in a transform of the frame, a radius and a linear color;
  `SL_SCENE_LIGHT_FIXED` for a map's lamp; a radius of 0 takes the reach the library gives a glow of its kind by
  `world_meter`, refused without it; `SL_SCENE_LIGHT_OWNER_ONLY` for an actor's light, which lights only the draws of
  the owner open around the call, up to 15 such owners a frame). With added lights on (`sonar.video.added_lights`) it
  lights the view's world, walls, floors and characters, as the lights the scene's glows give do; with them off it does
  nothing. Up to 256 a frame; past them `SL_ERROR_BUSY`, counted as an overflow. `sl_render_desc` gains `world_meter`,
  appended: the game's world units in a meter, by which the scene's glows reach (0, as a desc of the size before it
  takes: by their glows' sizes, as before). With added lights on, the console's positional lights the drawn draws bind
  (`sl_frame_light` with a distance attenuation, no spot) light the prelit surfaces of the world too, which GX's
  lighting left unlit, out to where their attenuation leaves a 32nd of their light.

- A view of the game's 2D at a UI scale and offset of its own: `sl_view_desc` gains `ui_scale` (0, the display's
  rule, or 50 to 150 percent) and `ui_offset_x` and `ui_offset_y` (whole logical pixels after the scale), and the
  ninja kit's `sl_ninja_screen_state` the same three marks for its 2D views. A port draws its menus at a size of
  their own while its HUD follows `sonar.video.ui_scale`, and lays a menu out anew where the game's places would
  overlap ([Rendering](docs/rendering.md#the-games-2d-and-the-ui-scale)). Both structs grow at their ends: a caller
  built before has 0 in each, the rule as before. A frame without them keeps its null sink hash.

- `sl_panel_layout` (`sonar/render/frame.h`): the rule a game's windows are drawn by on any display and UI scale, which
  gives those marks. A port gives each frame's windows as the game rests them, marked only as a menu's, the HUD's or a
  balloon, and takes each one's place back: the HUD at the display's rule and never moved when a menu opens, the menus
  at 100 or the setting up to 150, at the greatest scale that clears the HUD, moved by the fewest pixels where they
  would overlap, and the console's layout at 100. `sl_panel_layout_place_rect` places what the game draws outside its
  windows by the window it falls in ([Rendering](docs/rendering.md#a-games-windows-the-hud-and-the-menus)). Seven new
  functions; nothing a caller has to change.

- `sl_mem_console_size_next`, `sl_mem_console_size`, `sl_mem_console_size_done` and `sl_mem_console_size_overruns`,
  in `sonar/mem.h`, and the `layout` pass's `[rewrite.layout] pools`: a game's pool that counts the console's bytes
  fills where the console's filled. The port names the pool's allocators, `pools = ["Heap::alloc(n)"]`; a function
  that gives its own size to one is one too, as a class's `operator new` over it is. Before each allocation from one of
  a record the host sizes otherwise, a new-expression of a class whose `operator new` is a pool's or a call given
  `sizeof` of the record, the pass says the console's size,
  `(sl_mem_console_size_next(sizeof(Enemy), 0x2c), new Enemy(3))`: in an override's text, in the copy of it the tree
  holds, and in a macro's body, once for all its uses where they allocate records of one console size, by `sizeof` of
  the type as the body spells it. The allocator, the port's override, reads it by
  `sl_mem_console_size(size, scale)` and counts it, holding the host's record in `scale` times its console size,
  `sizeof(void *) / 4`, which holds any record a host of 64 bits lays out from scalars aligned to their size. A record
  its slot does not hold is counted at the fewest bytes whose slot does, logged as an error and counted by
  `sl_mem_console_size_overruns`. The report counts every allocation from a pool, of a record both size alike, of one
  the host sizes otherwise and of a size that is not one record's, which it lists. Where a pool counted the host's
  larger records it refused effects, enemies or messages the console made, or made more where a portability edit grew
  it ([Porting](docs/porting.md#pools), [Threads and memory](docs/threads-and-memory.md#arenas-and-heaps)).

- `sl_dolphin_sdk_start_program`, in the Dolphin SDK kit: a port's seam for a game that starts another program of its
  disc, a launcher or a web browser, by reading the program's image and jumping into it, which no host can run. It
  logs a warning that names the program and restarts through `OSResetSystem`, which launches the game again at its
  start, as the console booted the disc again when that program ended; a port no longer stops or crashes there
  ([Threads and memory](docs/threads-and-memory.md#the-sdks-os-calls)).

- Added lights shadowed by rays: at `sonar.video.shadows` `rays` with `sonar.video.added_lights` on, each receiver
  traces one ray toward each added light that lights it and takes none of that light, diffuse and highlight, where the
  ray meets a draw, so a fire's or a lamp's light stays on its side of a wall. A glow is an area light: the ray stops
  short of its light by the sphere around the glow, half its box's diagonal, a merged light's by the sphere that holds
  the glows it merges, so a panel's glow is not shadowed by the floor or the lintel it sits in; by the light's source
  sphere or half a meter by `world_meter` where that is more; a light of its owner alone is not traced. A layer, a flat
  cut-out of the world laid on a flat solid part of it under the same transform (a floor's painted marks), stops none of
  these rays nor the key light's: its marks would shadow the floor under it, which stops them itself.
  `sonar/dev/render.h` gains `SL_RAY_MASK_OCCLUDES` (0x80), appended: the draws these rays stop at, every caster and the
  prelit opaque world that writes depth, whose makers shaded no added light; a rule file's `-casts_shadows` removes it.
  No new setting; the receivers' programs at every other level are unchanged.

- Cut-out casters under rays: at `sonar.video.shadows` `rays`, a draw whose material keeps fragments by an alpha test or
  cutoff (a leaf, a fence, a grate) casts through its holes as under the maps, where it cast nothing before. It goes
  into the scene of rays as not opaque, and each receiver's ray reads the alpha the material's test would read at the
  hit: at most one texture's alpha through the mesh's first coordinates, the vertex's alpha and constants, found from
  the combiner once, when the material is made ([Rendering](docs/rendering.md#lighting-and-shadows)). Each texture's
  alpha is kept when it is made, on a device with ray queries whether rays are chosen or not, so that rays chosen in
  play cast by it too; at the nearest texel, at most 256 texels a side, in one storage buffer, with the meshes'
  positions, coordinates and colors; the receivers' native programs at rays read it and a buffer of each cut-out draw's
  record as their third and fourth fragment storage buffers. A material whose alpha is more than that product, a texture
  copied from the screen or in BC7, and projected or normal-made coordinates leave their draws out of the shadows under
  rays, as before. Other settings' programs are unchanged. The material IR gains `ray_candidates`,
  `ray_candidate_barycentrics` and `ray_candidates_end`, a ray query's candidate loop.

- Morphed meshes in the scene of rays: a draw of a mesh with morph targets (a character's proportions) casts under
  rays and is traced by `sl_render_trace_rays` at its weights, where it was left out before. It is skinned on the GPU
  from the vertices its frame's morph pass wrote, by its joints, or by its first transform without joints; the
  transforms are written for it in a frame without other skinned draws.

- `sl_settings_set_choice_available` and `sl_settings_get_choice_note`, in `sonar/settings.h`: a module marks one
  choice of a `CHOICE` setting unavailable on this system, with a note of what it does instead, while the setting
  stays available and the choice selectable and stored. The overlay dims the choice and shows the note
  ([Settings and overlay](docs/settings-and-overlay.md#hidden-transient-and-unavailable-settings)).

- `SL_RENDER_FEATURE_RAYS` (`sonar/render/device.h`): the running sink can make the scene of rays, on a GPU with ray
  queries in a build with `SONAR_SDL3_RAYS`. Without it the renderer marks `sonar.video.shadows`'s `rays`
  unavailable, with a note that says whether the build or GPU has no ray queries and that medium shadow maps are
  drawn instead, and the log says so once; it no longer falls back silently. The shadows help says the same.

- `sonar.video.smooth_motion`, a bool, on by default: while frames blend, a looping motion that restarts between two
  ticks (a gate's beams, a light's pulse; `sl_xform_set_phase`) goes on at the rate of the tick before up to its loop's
  last pose, then comes in from its start, instead of holding the new pose for the whole pair. A motion at a constant
  rate moves as the console would have drawn it at each present's time
  ([time-and-frames.md](docs/time-and-frames.md)). Off, the hold as before. `sl_render_set_smooth_motion`, in
  `sonar/dev/render.h`, sets it for a renderer that follows no window. No shader changes.

- `SL_DRAW_SMOOTH_2D`, a draw flag (`sonar/render/frame.h`): the draw's frame mesh is 2D a kit records each tick under
  an id of its own making. With `sonar.video.smooth_motion` on, the presenter pairs such meshes by their ids and blends
  their vertex colors as well as their positions, so menus slide, fades fade and a chat balloon moves into place
  between ticks and follows the head it is placed on; off, each tick's 2D shows as recorded, as before. The GPU sink
  blends the colors in two new vertex programs, `mesh_combiner_blend_color` and `mesh_combiner_blend_color_motion`,
  and in the native shaders' blended-color variant; programs already built are byte-identical. The Ninja kit's screen
  draws mark their runs with it and give each an id made from its view, material, texture, kind, vertex count and
  texture coordinates ([time-and-frames.md](docs/time-and-frames.md#2d)).

- Marked 2D (`SL_DRAW_SMOOTH_2D`) that changed what it draws pairs by its place: with `sonar.video.smooth_motion` on, a
  marked frame mesh whose id matched none pairs with a marked one of the previous frame that matched none, drawn alike,
  where their boxes lie near and each triangle or line shows its texture at a crop of the other's; of two vertex counts,
  triangle by triangle, where one that pairs with none but has each vertex at a paired one's grows out of that seam and
  any other shows as recorded. So a window or chat balloon whose corners a game crops anew each tick while it opens,
  which changed its kit's id each tick and stepped at the tick rate, opens smoothly, and text that types out keeps its
  glyphs. Such a mesh, and one paired by id, blends its texture coordinates 0 too where it has no coordinates 1, in two
  new vertex programs, `mesh_combiner_blend_uv` and `mesh_combiner_blend_uv_motion`, and in the native shaders'
  blended-coordinates variant (its text's blended field 3); programs already built are byte-identical, and with smooth
  motion off nothing changes. `sl_resolved_frame.previous_frame_meshes` (`sonar/dev/render.h`) gives a mesh paired with
  one of another count previous vertices made for it. The Ninja kit's runs of draws marked `unordered` are no longer
  marked `SL_DRAW_SMOOTH_2D`, so they pair neither by id nor by place.

- `unordered`, appended to `sl_ninja_screen_state` (`sonar/kit/ninja/screen.h`): a seam's mark for draws of a list the
  game rebuilds each tick in an order of its own, such as its particles' sprites. Their run takes a frame mesh id of
  its frame alone, pairs with no run of the last frame and shows as recorded, where with smooth motion on its sprites
  were blended with the last tick's sprites of the same place in the list, unrelated ones, and drew bursts collapsed or
  strewn between the ticks. A caller that does not give it is unchanged.

- `sl_gx_texture_cache_prepare` and `sl_gx_texture_cache_prepare_hashed`, in `sonar/fmt/gx/texture_cache.h`: a kit
  makes a GX texture when the game loads it, under its load screen, so that the texture's first draw decodes nothing.
  The cache holds such a texture however long nothing draws it, until `sl_gx_texture_cache_texels_changed` says its
  texels changed or were freed, and releases it 30 frames after that unless found again. `sl_gx_texture_cache_get`
  and `sl_gx_texture_cache_get_hashed` find it as one they made.

- `sonar.video.present_delay`, a bool, on by default: while frames blend, a presenter that is not the tick thread
  shows the game a little late, by how far into their ticks the latest frames were submitted, up to a quarter of a
  tick. A present no longer holds the latest frame at alpha 1 while the current tick's frame is still being made, which
  made short stutters in stretches. `sl_window_alpha` takes the delay off its alpha and `sl_render_present` blends the
  pair of the tick that alpha is in. Off, both behave as before; an unpaced virtual run and a game-thread presenter
  never delay ([Presentation delay](docs/time-and-frames.md#presentation-delay)). `sl_render_stats` gains
  `presents_held`, the presents that held.

- `SONAR_SDL3_RAYS`, off by default: SDL built from source with sonarlib's own patches on SDL_GPU for ray queries on
  Vulkan (acceleration structures, their builds and refits, read by compute and fragment shaders), and
  `sonar_add_shaders(... RAY_SOURCES ...)` for GLSL ray query shaders. `acceleration_structures`, appended to
  `sl_shader_blob_resources` in `sonar/base/shader_blob.h`. With the option off nothing changes.

- `SL_RENDER_RAY_SCENE`, a development flag in `sonar/dev/render.h`: where the device has ray queries, the GPU sink
  keeps the scene's ray structures, each rigid triangle mesh's positions decoded once at its creation, a bottom level
  for each range drawn built once; each skinned mesh's (joints, weights or terms) skinned on the GPU at each present by
  the transforms it blended, a bottom level for each of its draws refit to them; and at each present a top level of
  the world's draws in views from the main camera, placed as that present blends them. Meshes with morph targets are
  not seen yet. `sl_render_trace_rays` traces rays through the latest one for tests and tools,
  seeing the kinds of draw its `SL_RAY_MASK_*` mask names. Frames and their hashes do not change; without the flag
  nothing is built.

- `SL_SHADOWS_RAYS`, appended to `sl_shadows` in `sonar/dev/render.h`, and `rays`, appended to
  `sonar.video.shadows`' choices: shadows with no maps, each pixel that receives tracing rays toward the key light
  through the scene of rays, against the draws that cast (`SL_RAY_MASK_CASTS_SHADOWS`, appended), spread so that a
  shadow is sharp at its caster and softens away from it, at any distance
  ([Lighting and shadows](docs/rendering.md#lighting-and-shadows)). The scene of rays is made at `sl_render_init` when
  rays are chosen there; chosen later, at the next frame. Without ray queries it is medium. The shaders at the other
  levels are unchanged. The pipeline list's key version is now 14: a list an older build wrote is not read, and is
  written again.

- `sl_xform_set_phase`, in `sonar/render/frame.h`: the frame and length of the looping motion that posed a
  transform. A pair whose phase wrapped and whose step restarts against the step before it holds the current pose
  between the two ticks instead of blending the loop backward; a loop whose last key leads into its first blends on
  ([Looping motions](docs/time-and-frames.md#looping-motions)). A frame's hash covers the phases it was given.
  `motion_frame` and `motion_frames`, appended to `sl_ninja_chunk_desc` and `sl_ninja_ginja_desc`: a motion draw
  gives its joints that phase. A desc of the size before them, or one that gives no length, draws as before.

- `sonar.video.reflections`, a choice of off, planar and screen, off by default, and `sl_render_set_reflections` in
  `sonar/dev/render.h`: with planar reflections the GPU sink draws the frame again, mirrored about the plane of the
  largest reflective draw in view (`SL_DRAW_REFLECTIVE`, which core sets on flat, level water), into a target half the
  main target's size, and that draw blends the mirror in by Fresnel's share. A plane stays chosen until another is
  1.5 times larger. `reflection_strength`, appended to `sl_effects_tuning`, scales the share, 1 by default, 0 to 2; a
  tuning of the size before it is read as before, with 1. `sl_render_stats` gains `reflect_presents`,
  `reflect_planeless`, `reflect_batches` and `reflect_unmade`. With reflections off nothing changes.
  A glossy surface reflects too, at any angle, a floor or a wall alike: an opaque part of the world, at a dielectric's
  Fresnel share times a strength its own data gives. Where its material reads environment maps (texture coordinates from
  the normals) or lights a specular channel, that strength makes what it reflects at a grazing angle the share of what
  it shows that those give; otherwise its paint's gloss, all of it on the smoothest paint, none on paint as busy as a
  rough floor's (measured once per texture as it is made). One whose most is under a 32nd reflects nothing. Water is
  what the game draws as water: a still draw it scrolls under a blend, or one whose stage reads a scrolled texture or a
  copy of the frame offset by an indirect lookup, opaque or blended; it reflects sharp, at all of water's share, its
  ripple warping what it reflects. No draw that reads a copy of the frame reflects: the game's own mirror or refraction
  is there. A copy of a view marked `SL_VIEW_SHADOW_MAP` is not one: a floor its shadows fall on reflects. Only a
  reflective draw that is flat and level, or flat and sharp, has a plane to mirror; a glossy wall reads the screen in
  both modes, a step rougher than a floor of its paint, and is drawn in the mirror. Planar reflections turned on while
  the game runs draw the mirror at the present that takes them, as a start's first present does: the frames recorded
  from the choice on list their planes and have their pipelines made.
  `SL_REFLECTIONS_SCREEN`, the choice screen: every reflective draw reflects the previous present's scene, its color and
  depth kept at the effect point at bloom's first level's size, which a pass of its own marches at half the main
  target's size for the reflective draws' surfaces, drawn once more there, stopping at the first step that lands, fewer
  steps on a rougher floor, faded over the outer twelfth of the view; with planar, every reflective draw off the
  mirror's plane does so ([Reflections](docs/rendering.md#reflections)). `sl_render_stats` gains
  `reflect_screen_presents`. A glossy surface's roughness comes from its paint's busyness (0.45 to 0.6, paint alone
  never as glossy as a shine its maker gave, 0.3): polish and wet, not mirrors. Fresnel's share at that roughness times
  its gloss (1 less the roughness), and what it reflects read blurred from its levels, the mirror's or the march's, only
  those the roughest reads made; water and a draw a rule file marks reflective stay sharp.

- With added lights on (`sonar.video.added_lights`), more draws give light, and they light a prelit surface: core sets
  `SL_DRAW_GIVES_LIGHT` on frame meshes and particle sets whose material adds its color and lights no channel, as on
  other such effects, on parts of the world that move whose material adds its color and lights no channel, and on static
  parts of the world whose material adds its color, lights no channel and is fogged. A light's color is now also its
  mesh's vertex colors' mean, and a particle set's reach at least four times its largest particle. A light reads each
  texture's glow, the luminance-weighted mean of the colors its texels add, where before it read their mean scaled by
  their mean alpha, which made a glow sprite's light dim and grey. A draw of a mesh made ahead whose triangles lie in
  groups apart from each other gives a light at each group, up to 32, where before it gave one at its box's center,
  reaching four times the box. A light that is not a static part of the world adds its color in full to a surface whose
  material lights no channel, where before every light scaled such a surface's color by up to twice. Such a surface of
  the world receives the added lights by its mesh's own normals too, where before it received them only by made ones.
  With added lights off nothing changes.

- Keyed owners, in `sonar/render/frame.h`: `sl_owner_begin_keyed` opens an owner that may be begun any number of
  times in a frame, and `sl_owner_id(frame, key)` gives a draw's id from the innermost owner, the port's key for what
  it draws and how many came before it with both in the frame, so an object walked more than once a frame, or before
  or after another that draws the same model, keeps its ids frame to frame. `sl_owner_retire(owner)` gives an owner
  that ended new ids from its next begin, as for an object made where another was freed. The counts live in a table
  sized by `max_xforms + max_draws + max_frame_meshes`, made at `sl_render_init`. Plain owners are unchanged.

- `sonar.video.draw_distance`, a choice of `game`, the default, and `far_plane`, on the overlay's Picture page under
  Distance, and `sl_render_get_draw_distance` in `sonar/render/present.h`: the factor a port's culling hooks put on
  the game's distances for their drawing result, 1 for the game's and `INFINITY` to the view's far plane, while game
  code keeps the game's result ([Distance and detail](docs/rendering.md#distance-and-detail)).

- `sonar.video.smooth_cutouts`, on by default, and `sl_render_set_smooth_cutouts` in `sonar/dev/render.h`: on a
  multisampled target the GPU sink smooths the edge an opaque classic material's alpha test or alpha cutoff cuts, by
  writing each pixel to the share of its samples the edge covers. With multisampling off nothing changes. The pipeline
  list's key version is now 13: a list an older build wrote is not read, and is written again. A goldens run with a
  display smooths them from its first capture (below, under Fixed).
- `shadow_prelit`, appended to `sl_effects_tuning`: how much of its color the key light's shadow takes from a draw
  whose material lights no channel, 0 to 1; 0, the default, takes the key light's share of the light of the lit draws
  it lights, its luminance against the mean of their ambient's, or a half where none are. A tuning of the size before
  it is read as before, with the default.
- `SL_VIEW_OVER_SCENE`, in `sonar/render/frame.h`: a kit marks a view it draws over the finished scene at places the
  game projects from it, a lens flare, a glare or a particle's sprite the game projects itself. The GPU sink draws
  such views that come after the first view of the scene and before the effect point at the point, after the bloom and
  the ambient occlusion, so the occlusion no longer darkens a fireball's sprites where the floor under them is
  occluded, while the scene's views after them keep their effects; one that a copy, a clear or a fade across the scene
  follows stays in its place. The view is otherwise the scene's, placed, classed, lit and paired as without the flag.
  The ninja kit marks its `SL_NINJA_SCREEN_OVER_SCENE` views so, which changes their frames' null sink hashes
  ([Rendering](docs/rendering.md#bloom-and-ambient-occlusion)).
- `SL_VIEW_SHADOW_MAP`, in `sonar/render/frame.h`: a kit or port marks the view in which a game renders its own shadow
  map, the casters from its light, for a copy its receivers project onto the scene. Its draws are classed blob shadows,
  cast, receive and give no light, and lend no camera to the lights, the effects or the shadows. While
  `sonar.video.shadows` is on they are hidden, so the copy holds the view's clear and the scene has one set of shadows;
  with shadows off the view draws as the game drew it ([Lighting and shadows](docs/rendering.md#lighting-and-shadows)).
- The `layout` pass names the counts of bytes a decompilation clears, copies and compares objects by, where the host
  sizes the objects otherwise than the console: at each call of `memcpy`, `memmove`, `memset`, `memcmp`, `bcopy` or
  `bzero`, and of the game's own functions that `[rewrite.layout] byte_counts` names with their arguments' roles,
  `copy_bytes(p, p, n)`, a count over pointers or records that hold one becomes a count of the same objects by
  `sizeof`: `memset(table, 0, 0x1000)` over 1,024 pointers becomes `memset(table, 0, (1024 * sizeof(void *)))`, and
  `(count - lo) * 4`, `4 * n` and `n << 2` are named the same way, through a condition's two values, a local variable
  set once and the parameter of a function `byte_counts` names. A constant count over a run of a record's members is
  named by `__builtin_offsetof` of the member the run ends before. A count built on `sizeof`, and one over bytes of no
  type or objects both size alike, stays. Any other is listed with its file, line and reason, and
  `sl_port.py rewrite --faults` fails on it, on a count in an override's text that is not spelled by `sizeof`, and on
  a `[rewrite.layout] bytes` entry, which names a count a review found is of bytes, that names no call. The report
  counts the calls judged and each outcome, and lists the functions that hand their own pointer and count on and are
  not named ([The layout pass](docs/porting.md#counts-of-bytes)).
- `sl_schema_walk_gaps`, with `sl_schema_walk_gap` and `sl_schema_walk_gaps_free`, in `sonar/import_walk.h`: the walk
  for a region that holds bytes its root does not reach, such as a model no pointer of the file's root leads to.
  Each run of such bytes between two reached objects, slots in it or not, is a gap: the copy holds it at its console
  size between the same objects, filled with a byte the caller chooses, and the gaps are listed with their console
  and host offsets, so a port can keep a read of one from passing unseen. A slot the root does not reach inside an
  object it does reach is still refused, by the object's type. `SL_SCHEMA_WALK_GAP_EXTENT`, appended to
  `sl_schema_walk_result`: such a walk refuses an `[extent]` count, whose end would be the next reached object. A
  region `sl_schema_walk` lays out has no gap and gives the same copy. Tested on hand-built regions.
- `uv_offsets` and `uv_offset_count`, appended to `sl_ninja_chunk_desc` and `sl_ninja_ginja_desc`, with
  `sl_ninja_uv_offset`, `SL_NINJA_UV_UNCLAMP` and `SL_NINJA_UV_SNAP`, and `texture_writes` and `texture_write_count`,
  appended to `sl_ninja_ginja_desc`, with `sl_ninja_texture_write`, `SL_NINJA_TEXTURE_WRITE_INDEX` and
  `SL_NINJA_TEXTURE_WRITE_REPEAT`, in `sonar/kit/ninja/ninja.h`: a game's writes into a model's data (a texture
  scrolled by a step added to the stored coordinates, as `scroll_chunk_plist_uvs` and `scroll_ginja_mesh_uvs` do, or
  a Ginja record's texture index or wraps set in its parameters) are given to the draw as values in place of the
  write, so a compiled model is never read again and never changes. A scroll is a texture transform core blends
  between ticks. A desc of the size before the fields, or one that gives none, draws as before. The compile's version
  (`sl_ninja_compile_version`) is 4: a model written by an older kit is refused by `sl_ninja_model_read`, and an
  importer compiles it again.
- `card_store`, appended to `sl_dolphin_sdk_desc`: the save store `CARDInit`'s card kit keeps the cards in, for a
  port whose run is not on the player's saves, as a test's or a replay's. Zero opens `user:saves` as before.
- `sl_import_leave`, with `sl_import_left` and `SL_IMPORT_REASON_SIZE`, in `sonar/import.h`: an importer records a
  path of the disc that it leaves out of the package, as not converted yet (`SL_IMPORT_LEFT_PENDING`), as of no use
  to the port (`SL_IMPORT_LEFT_UNUSED`) or as not converted yet and asked for by the game ahead of its use
  (`SL_IMPORT_LEFT_DEFERRED`), with a reason. The path is claimed as an entry's is. The package's
  provenance holds a `left` line for each after its `source` line, in path order; the format's version does not
  change, and a package without them reads as before. `sl-package list --provenance` prints them.
- `sl_fs_left_out` and `sl_fs_left_info`, appended to `sonar/fs.h`: whether a package mounted under a path's name
  recorded the path as left out, and why, the newest layer's record first, without regard to ASCII case.
- The game's own frame rate on the performance HUD (`Game 30 fps`, under the presented rate) and on the Statistics
  page (Game rate): the frames the game submitted over about two seconds of presents. With interpolation on, the
  presented rate is the display's and says nothing of the game's.
- `extra_stage_count`, `extra_texgen_count`, `stages`, `stage_count`, `texgens` and `texgen_count`, appended to
  `sl_ninja_ginja_desc`, with `sl_ninja_ginja_stage`, `sl_ninja_ginja_texgen` and `sl_ninja_tev_mode`, and
  `extra_drawn`, appended to `sl_ninja_ginja_result`: under `SL_NINJA_DRAW_EXTRA_STAGES` a Ginja draw adds the game's
  post stages and generators (`set_ginja_channel_counts` under the render flag 0x80000) after each record's own, each
  stage with its `GXSetTevOp` mode (MODULATE, DECAL, BLEND, REPLACE or PASSCLR) and its texture, which may be a copy
  target. A desc or result of the size before them is read as before, its new fields zero; a draw without the flag
  makes the same keys as before.
- `sl_ninja_model_check_skin` and `sl_ninja_skin_check`, appended to `sonar/kit/ninja/ninja.h`: a chunk model's
  GPU vertices in one pose as core's skinning draws them from the joints a draw sets, against the console's sum of
  their cache entries' writes, both in eye space: the vertices compared, those off by more than a tolerance, and the
  largest position and normal distances. For tests and tools, such as a port's sweep of every model it compiles.
- `sl_mesh_term`, and `term_starts`, `terms` and `term_count`, appended to `sl_mesh_desc` in
  `sonar/render/resources.h`: a triangle mesh whose vertex is the sum of its terms, each a joint's transform of the
  term's own point and normal times its weight, any number of them, in place of joints and weights. The GPU sink draws
  such a mesh through vertex shader variants of its own and frame captures sum them the same way; a mesh without terms
  draws through the same shaders' bytes as before. A desc of the size before the fields has no terms.
- Morph targets, appended to `sonar/render/resources.h`, `frame.h` and `device.h`: `sl_mesh_desc` takes each target's
  position deltas and optional normal deltas (`morph_positions`, `morph_normals`, `morph_target_count` up to
  `SL_MESH_MAX_MORPH_TARGETS`, 64, and `morph_flags` with `SL_MESH_MORPH_NORMALIZE`), and `sl_draw_desc` and
  `sl_instance_desc` take the targets' weights (`morph_weights`, `morph_weight_count`), an instance's stored once for
  all its draws; `sl_render_desc.max_morph_weights` bounds a frame's weights, 4096 by default. Each vertex, or each term
  of a mesh with terms, is drawn from its position plus each target's weight times its delta, and so its normal, made
  unit length again with the flag; a mesh with terms morphs each term before they are summed. The GPU sink morphs on the
  GPU, once a frame for each mesh and set of weights it draws, by a compute shader of its own (`morph.comp`); a frame
  without weights runs nothing, and a mesh without targets draws through the same shaders' bytes as before.
  `SL_RENDER_FEATURE_MORPH` says the sink morphs; without compute shaders it does not, and meshes draw as given. Frame
  captures and their hashes morph and count the weights the same way. Weights do not blend between frames.
- Ninja morphs, appended to `sonar/kit/ninja/ninja.h`: `sl_ninja_morph_create`, `sl_ninja_morph_destroy` and
  `sl_ninja_morph_get_counts` make a chunk model's shapes into morph targets, a key a target, for a game that writes a
  weighted sum of models' vertex records into one model, and `sl_ninja_chunk_desc` takes `morph`, `morph_weights` and
  `morph_weight_count` to draw it at those weights on core's morph targets: each part of a vertex, as the compile makes
  it, moved by its writes' moves, a rigid vertex in the rigid mesh and a part in the terms mesh. A mesh no key moves
  takes no targets. `sl_ninja_morph_desc.moved_nodes` limits the moves to the nodes the game writes, and
  `SL_NINJA_MORPH_NORMALIZE` makes a moved normal unit length again. A chunk desc of the size before the fields draws as
  before.
- `sl_port.py puns` and `sonar_port_puns(NAME SAFE [JOBS])`, a check of a port's byte-order puns: each place the
  code the build compiles reads a value's bytes at another width than they were written, by a pointer cast, a byte
  of a wider value, a copy or a union's member, keyed by its function, pattern, types and ordinal. The test fails on
  each the port's safe list does not name and on each entry no finding matches. `port.toml`'s `[puns]` names the
  port's copy helpers and the types it lays out in the host's order. The check reports and never edits.
- `SL_VIEW_EDGES`, appended to `sonar/render/frame.h`: a view of the game's 2D (`SL_VIEW_2D`) whose content reaches
  the frame's left or right edge. On a wider display its viewport and scissor reach the display's sides, a vertex
  within one logical pixel of the frame's edge is drawn at the display's edge and one past it moves as far as the
  edge does; every other vertex is placed as without the flag. The GPU sink draws such a view through a vertex shader
  variant of its own; a view without the flag draws through the same shaders' bytes as before. The Ninja kit's
  `SL_NINJA_SCREEN_EDGES` kind marks its view with it.
- `sl-capture compare --uniform-rows` fails a scene whose added columns on a side are not one color along each row,
  for a wider run whose rules reach the display's sides; a scene whose line gives `sides=any` has its added columns
  left unchecked by it and by `--uniform-sides`, which the port's goldens skip as not a key.
- `sl_port.py puns` follows a byte or `void *` parameter into its function, over every unit: a call is judged by how
  the callee reads what it passes, so a callee that reads back the type its callers give, or a base of it, is no
  finding though the type's own members overlap, and a call whose callee reads its bytes at another width is one,
  "through" the callee. A union's write of a constant whose bytes are all one (`0`, `0xFFFFFFFF`) is no access.
  `[puns.macros]` names the macros a port has made the host's, each with its reason, whose text is no finding, and
  `[puns] units` the port's directories whose own units the check walks too: `seam`, `adapter` and `importer` by
  default. A port's safe list follows the findings: entries of the calls it now judges by their callees go, and the
  seams' findings come in.
- `drawn_nodes`, `cls` and `draw_flags`, appended to `sl_ninja_chunk_desc` and `sl_ninja_ginja_desc`, and
  `hidden_sections`, appended to their results: a draw leaves out the sections of the nodes the game's walk did not
  draw, their strips or records setting none of the state the draw follows, and gives its instance a class and
  flags. `cls` and `flags`, appended to `sl_instance_desc`: an instance's class replaces each section's and its flags
  add to theirs. A desc or result of the size before them is read as before, its new fields zero.
- `SL_NINJA_GINJA_QUEUED`, a bit of `sl_ninja_ginja_desc.ginja_flags` of the kit's own: the Ginja draw draws a tree
  as Ginja's model queue does (`draw_ginja_object`, `draw_ginja_model_with_motion`), each node's normals taking its
  matrix itself and, with `SL_NINJA_DRAW_ENVIRONMENT`, texture matrix 4 its own environment matrix, a motion walk's
  too, and nothing resetting GX's depth and alpha test after it. A static walk draws the same with it or without it.
  The chunk draw refuses it.
- `sl_ninja_model_textures`, appended to `sonar/kit/ninja/ninja.h`: the indices into a draw's texture list that a
  compiled model's strips, or its Ginja records' texture parameters, bind, each once and ascending. A draw reads the
  list's entries at those indices, and at its desc's start texture, and no others, so a port can fill those alone.
  The store writes nothing new for them: a model read back lists the same.
- The bindings, appended to `sonar/kit/ninja/ninja.h`: an `sl_ninja_bindings` table binds a tree's root, under the
  walk it was compiled for, to a compiled model, with each node's model address and index (`sl_ninja_bindings_bind`),
  finds a binding by its root (`sl_ninja_bindings_find`), its nodes by a model's address
  (`sl_ninja_binding_find_node`), counts the nodes bound at a model address (`sl_ninja_bindings_model_count`), and
  unbinds every root in a range of memory in their order, calling the port back for each (`sl_ninja_bindings_unbind`),
  so a port binds the models its importer compiled when the game loads their bytes and unbinds them when it frees
  them, a free costing a search, not a walk.
- `OSReferentSize` in the `dolphin_sdk` kit's heaps: a block's size, its cell's less the header, which the SDK's
  heap gave; a pointer outside the arena or not on a cell's boundary logs once and gives 0.
- `sl_import_write_entry`, appended to `sonar/import.h`: a convert adds entries it derives from the same inputs,
  each at a path of its own, beside the entry it converts. They are cached with its output, so an add that reuses
  the output gives them again without running the convert, and the provenance names them with the convert's recipe
  and inputs. A port finds a part of a converted file by a name the part gives, such as its hash, without an index
  of its own. A part several files share, at the same path with the same bytes, is one entry.
- `sl-capture compare --region NAME,X,Y,W,H,ANCHOR` compares only the rectangles of the game's picture it names, each
  at the place its anchor, `left`, `center` or `right`, gives a draw in a wider display's frame, so a port's HUD at the
  display's sides is checked against its run at the console's size.
- `sonar_legacy_runtime`, CodeWarrior's runtime helpers for the host, which `sonar::legacy` links:
  `__construct_array`, `__construct_new_array`, `__destroy_arr`, `__destroy_new_array`, `__register_global_object`,
  `__cvt_fp2unsigned` and `__copy`, with C linkage and 32-bit sizes, declared in `sonar/legacy/runtime.h`. The global
  destructor chain runs when the port calls `sl_legacy_run_global_destructors()`. The library stays static in a
  shared build and is installed as `sonar::legacy_runtime`.
- `SL_CW_CTOR(name)` in `sonar/legacy/compiler.h`, which runs a `.ctors` entry's function before `main`. A port's
  overlay rewrites each `__declspec(section ".ctors") [static|extern] void *const name = ...;` to use it, on the same
  line; any other `.ctors` form and any `.dtors` entry fail the configure, but in a unit the port does not compile.
- `sl_port.py update` retires the edits the decompilation's new commit makes: an override whose merged or resolved
  definition reads as its new original, the note before it aside, and a shadow that reads as its new original,
  but a stand-in's, are deleted and reported as `retired`.
- `sl_port.py census` lists the compiled units the console's `.ctors` table ran that have no host initializer, and,
  as a warning, those with a host initializer the console had not.
- The `layout` rewrite pass, which names the fields and records a decompilation reads at the console's raw offsets
  and sizes: an offset at a field's start becomes `__builtin_offsetof`, an index into a record becomes the field's
  offset over the element's size, and an allocator's size of whole records becomes `sizeof`. It lays records out as
  CodeWarrior did, and reports the offsets it leaves and the sizes of whole records it cannot name, given to a function
  not known to allocate. `[rewrite.layout] allocators` in port.toml names the game's own allocators. `sonar_decomp_add_units` adds `-Wno-invalid-offsetof` to C++ units when a port runs it.
- The `layout` pass aligns each of the decompilation's definitions of static storage whose type is an array or a
  record of 32 bytes or more to 32, as GCC aligns them on x86-64 and the console's linker placed them, so Clang's
  build gives a disc read's buffer the alignment the game checks. A variable aligned by an attribute of its own keeps
  it; one spelled by a macro, and a class template's static member that each instantiation sizes, are listed. The
  size is the type's as the decompilation declares it, before `host64` widens it. `[rewrite.layout]
  aggregate_alignment` sets the size, and 0 turns the rule off.
- The `layout` pass lists each cast of a variable's address, or of an array that decays to it, to a pointer to a
  larger type, which on the host reads past the variable where the console's linker had placed its neighbors.
  `[rewrite.layout] in_bounds` names the casts a review found stay in the variable, and
  `sl_port.py rewrite --faults`, the build's parse writing nothing, fails on any other cast no override replaces
  and on an `in_bounds` entry that names no cast.
- The `layout` pass checks each object the game reads as another type than it declares, where the host's layout of the
  two differs: every object of static storage, and every object a call passes by a byte or `void *` pointer, followed as
  `puns` follows it, through casts, calls across units and a method called through a cast to an unrelated class. A
  variable of static storage read only as one other type of its size is declared as that type in the build's tree, its
  initializer's values placed where the console had them, and an array of words as an array of as many of the type as
  its bytes hold; a step past a record by its console size becomes `sizeof`. A member read through a pointer member
  whose object is of another type, `model->chunk_model->r`, becomes that type's member at the bytes the console read
  where `[rewrite.layout] data` names its type; byte storage cast to a record the host lays out past its end is listed.
  `[rewrite.layout] punned` names the reads a review found safe, and `rewrite --faults` fails on any other read no
  override replaces and on a `punned` or `data` entry that names no read.
- The `layout` pass names the field a scalar read at a record's start through a cast of its pointer reads on the
  console, `*(u16 *)entry` becoming `*(u16 *)((char *)(entry) + __builtin_offsetof(Entry, flags))`, where the host
  puts a vtable pointer there and the field elsewhere.
- The `layout` pass names the field a count of bytes into an object passed by a byte or `void *` pointer reads on the
  console, `(char *)p + 0xd4` becoming `(char *)p + (__builtin_offsetof(Chara, hp))`, where the host places the field
  elsewhere and every call passes a record whose base at its start holds it; a count no such base names is a finding.
- The `convert` rewrite pass, which wraps each conversion of a floating value to an unsigned 32-bit integer in a
  decompilation's functions in `__cvt_fp2unsigned`, as CodeWarrior's compiler called its runtime, so a value below 0
  or past the range converts as on the console, not as x86-64; and each to a signed integer of 32 bits or fewer, or
  to an unsigned one of 8 or 16 bits, in `sl_fp_fctiwz_i32`, the integer of the `fctiwz` the compiler made them by,
  saturated at the signed 32-bit range. A compound assignment to a variable or a member of one is written out, and a
  braced initializer's elements are converted to their fields' types. The pass proves each function's counts of each
  kind against the console's calls and `fctiwz` instructions in the decompilation's split objects, inlined callees
  and each expansion of a macro's argument included; `[rewrite.convert] reviewed` and `fctiwz_reviewed` name the
  functions a review found the console converts another way, and `sl_port.py rewrite --faults` fails on any other
  count that differs, on a console's function no definition matches and on a review no longer needed. Each file
  includes the declarations of the kinds it converts by alone. The build's depfile lists the objects it read.
- `sonar_port_declarations`, a port's test that its units agree on each name's declarations: GCC 15's LTO link of
  the targets' bytecode, `-Wlto-type-mismatch` and `-Wodr`, written as SARIF, checked by `sl_port.py declarations`
  against a reviewed list of TOML entries, each with its reason, the port's files that fix it when it changes a
  value, and a count when warnings share a key. A warning not listed fails, and so does an entry no warning
  matches. The targets compile with fat LTO objects and their programs link without LTO; by another compiler the
  test is skipped.
- `sl_fp_fctiwz_i32` in `sonar/legacy/fp.h`: the integer `fctiwz` gives for a double, saturated as the hardware does.
- Audio changes within a frame, as the console's DSP took a voice's updates at a millisecond of its frame:
  `sl_voice_set_params_at`, `sl_voice_start_at` and `sl_voice_stop_at` at a console sample of the next frame, with
  `SL_VOICE_KEEP_VOLUME` and `SL_VOICE_KEEP_SENDS` to keep the ramps' values. In Exact a frame split by changes that
  keep everything renders byte for byte as the frame unsplit. The queue holds eight changes per voice.
- `sl_voice_set_loop` and `sl_voice_loop`, which change where a playing voice loops and ends, and its loop's DSP-ADPCM
  context, keeping its place, history and loop count.
- `SL_AUDIO_MODE_SURROUND_REARS`, the surround mode's fold with Dolby Pro Logic II's rear channels, as MusyX's Pro
  Logic II studio mixed.
- `sl_voice_state.last`, each send's last sample of the last frame mixed, and `sl_audio_set_bus_start`, which starts a
  bus in the next frame at a ramp: the two halves of a middleware's depop fade.
- `sl_dolphin_sdk_get_aram` in `kits/dolphin_sdk`, ARAM's host memory, which AR's and ARQ's addresses index, for a
  kit that plays from it.
- `kits/dolphin_sdk` defines the SDK's globals in low memory that a host has values for, `__OSPhysicalMemSize`,
  `__OSSimulatedMemSize`, `__OSBusClock` and `__OSCoreClock`, so `OS_BUS_CLOCK` and the SDK's tick conversions read
  the time base's clocks, not a port's zero. `OSInit` sets them from the time base and main memory; until then they
  hold the console's values. A port's headers declare them `extern`, or weak.
- Under AddressSanitizer the SDK's heaps in `kits/dolphin_sdk` poison what the game did not ask for: each free cell,
  each cell's header, and each block's bytes past the size `OSAllocFromHeap` was given. A read or write of them is
  reported where it is made, as when a game sizes a block in the console's bytes for structures the host lays out
  larger. The addresses and sizes are those of any other build: the headers are the red zones, and nothing is added.
  `OSDestroyHeap`, a new `OSInitAlloc` and the kit's shutdown make the range addressable again. Without the sanitizer
  the marks are not compiled, and the object is that of a source without them.
- `kits/musyx`, MusyX's hardware layer on core audio: the functions the rest of MusyX calls to drive the DSP, under
  MusyX's names with C linkage, as the static library `sonar::kit_musyx`. A port leaves the layer's six units out and
  links it. `sl_musyx_init` optionally gives it the ARAM to play from, and the byte order of the game's 16-bit PCM
  streams, the host's unless `SL_MUSYX_STREAMS_CONSOLE_ORDER` says the console's; `sl_musyx_get_stats` counts what it
  does not play, and `sonar/kit/musyx/layout_check.h` checks a port's MusyX headers. The original layer's bugs, which
  it keeps or changes, are listed in [Kits and formats](docs/kits-and-formats.md#musyx).
- Weighted skinning: a triangle mesh with joints and weights (`SL_VERTEX_WEIGHTS`, `FLOAT1` to `FLOAT4` or
  `UNORM8X4`) draws each vertex as the sum of its weights times its position, normal, binormal and tangent taken
  by up to four of the draw's transforms, on the GPU sink, in frame captures, with motion vectors and through
  specialized shaders. Weights are used as given; a joint of weight 0 adds nothing and is not checked. A mesh with
  joints and no weights draws as before, by joint x, through the same shaders. Pipeline lists keep their version:
  a weighted pipeline is marked at a byte that old lists hold as 0.
- `kits/ninja`, Sega's Ninja library and Ginja on core, as the static library `sonar::kit_ninja`, read from the
  console's bytes with no GX call: resources' chunks; GVR textures, GVM directories and GVPL palettes, as the GX format
  module's texture levels with the sampler Ginja's binding leaves; object trees and their nodes' matrices, with the
  console's paired-single arithmetic in its order; the chunk compile (`sl_ninja_compile_chunk`), which makes one core
  model of what a tree's chunk models draw, each vertex in the space of the node that wrote it or blended from up to
  four nodes' rest poses, with the CPU summing what core's skinning cannot; and the chunk draw
  (`sl_ninja_draw_chunk`), which records a compiled model as one core instance with materials built from the strips'
  flags and chunks as Ginja's draw sets them; and Ginja's own models: the Ginja compile (`sl_ninja_compile_ginja`),
  which decodes each record's display list once with the GX format module's decoder under the vertex state its
  parameters set, and the Ginja draw (`sl_ninja_draw_ginja`), which records each record's lighting channels, TEV
  stages, texture generators, textures, blend, depth and alpha test as its parameters and Ginja's list masks set
  them, logic ops as Dolphin approximates them. Tested on models built to the console's layout, not yet on a game's;
  see [Kits and formats](docs/kits-and-formats.md#ninja).
- The Ninja kit's screen draws (`sonar/kit/ninja/screen.h`): an `sl_ninja_screen` records the 2D a Ninja or Ginja
  game draws straight to GX, its quads, triangles, strips, fans, lines and line strips, as core's views and frame
  meshes, from the vertices and the GX state a port's seam keeps from the game's own calls. Vertices are transformed
  on the CPU and drawn through the game's projection, so 2D keeps its depth; the materials are one stage, GX_MODULATE
  or GX_PASSCLR, with GX's blend, logic ops, depth, early depth, alpha test and cull mapped as the Ginja draw maps
  them. Draws batch into runs by view, material, texture and kind; a quad that covers the frame is a stretched fill
  by the JSystem kit's rule and every other view is `SL_VIEW_2D`. Tested on the null sink, and drawing Phantasy Star
  Online's boot to its title in that game's port, checked by eye, not against the console's frames.
- The `kits_no_gx` test, on ELF hosts: no kit's library names a GX function or the GX front end's.
- A port's shadowed header may stand at a stand-in folder's include path, as `include/stdlib.h` for a
  decompilation's `include/clib/stdlib.h`: the console's C library header, for a name the host's lacks.
  `sl_port.py update` keeps each shadow under the root it has.
- The network module, `sonar/net.h`, for a kit that stands in for a console's network stack: non-blocking TCP and
  UDP sockets on the host's, IPv4 and IPv6 (`sl_net_tcp_connect`, `sl_net_tcp_listen`, `sl_net_udp_open`, sends and
  receives, `sl_net_get_status`), one-shot readiness call backs on net's thread (`sl_net_watch`), name lookups on a
  thread of their own (`sl_net_lookup_begin`), the host's own address (`sl_net_local_address`), numeric addresses as
  text, and the setting `sonar.net.hosts` (`sl_net_settings_bind`), which sends a game's server names to addresses
  the player chooses. `sl_shutdown` stops it before the CPU model. In deterministic mode no socket is made. POSIX
  sockets and Winsock; tested on Linux only. See [Networking](docs/networking.md).
- `kits/avetcp`, AVE-TCP, the TCP/IP stack GameCube games linked for the broadband adapter, on the network module, as
  the static library `sonar::kit_avetcp`: the 55 functions a game calls, under AVE-TCP's names with C linkage, its
  TCP and UDP sockets, its DNS queries and its set-up, with the console's handles, argument checks, codes and
  completions, which run on the stack's own thread in core os. The host's sockets carry the connections; PPP and the
  modem are left out. `sl_avetcp_init` starts the network if the port has not, `sl_avetcp_get_stats` counts what the
  kit did otherwise than the console, and `layouts.h` and `layout_check.h` give and check the records a game shares
  with the stack. Tested on the host's loopback, not yet against a game's server; see
  [Kits and formats](docs/kits-and-formats.md#ave-tcp).
- `sl_dolphin_sdk_set_exi_type`, the type `EXIGetType` gives for an EXI device a kit stands in for, such as the
  broadband adapter; with none set, EXI still finds no device.
- The importer's look at its source, before or between adds: `sl_import_get_source_info` (the disc's id, number,
  revision and kind), its files with their sizes in byte order of path (`sl_import_source_count`,
  `sl_import_source_file`), `sl_import_source_find` and `sl_import_source_read`, which find a path as an input's is.
  `sl_import_verify` checks files' SHA-1s and reports each file's own; a failed check does not fail the finish.
- `sl_import_add_copy`, an entry of a file's bytes or a range of them, unconverted: the copy is read from the source
  as the package is written, in pieces of a MiB, so a file of any size costs no cache space and no more memory than a
  piece. Its package entry and provenance are those of a `"copy"` recipe of version 1 whose convert writes its input.
- `sl_disc_system_from_path` and `sl_disc_locate` in `formats/disc`: `sys/` and a system area's file name, in any
  case, name that area before any file of the table, as the extracted layout has them. `sl-disc verify` and the
  importer both find paths so.
- `formats/prs`, the library `sonar::fmt_prs`: PRS, the LZ77 compression of Sega's games, decoded
  (`sl_prs_decoded_size`, `sl_prs_decode`) and encoded (`sl_prs_encode`, `sl_prs_encode_bound`) as the console's
  decoder reads it. Decoding allocates nothing and refuses a copy from before the output's start; the encoder is
  greedy with a look one byte ahead and gives the same stream for the same data.
- `formats/afs`, the library `sonar::fmt_afs`: AFS, the archives of the games built on CRI's ADX, read
  (`sl_afs_read`, `sl_afs_get_member`, `sl_afs_get_name`) and written (`sl_afs_write_size`, `sl_afs_write`) with the
  members packed as ADXF reads them, from a given first offset and with or without a name table, whose offset and
  size are after the members' or, as some tools wrote them, before the first member (`sl_afs_names`). An archive
  the disc's tools wrote writes back to the same bytes. Nothing allocates.
- Pointer targets in schemas, for an importer that lays a file's tree of structures out again at the host's sizes: a
  `ptr` line may name what it points to after `->`, a structure declared before or after it, a scalar type,
  `string`, or `ptr` for an array of pointers with a further `->`, 4 levels at most, and how many, `[N]`,
  `[by PATH]`, `[until PATH == VALUE]`, `[until == VALUE]`, `[extent]` or `[call NAME]`. For such a schema
  `sl-schema` also writes each structure's type description, `PREFIX_NAME_type`, and the visitor of each with a ptr,
  `PREFIX_NAME_visit`, which reports every ptr field of a converted structure with its console and host offsets,
  target and counts, a union's in the case its member chose. Their header includes `sonar::import`'s
  `sonar/import_walk.h`. `--describe` prints each field's target. A schema without a target gets the same output as
  before. See [File formats](docs/file-formats.md#pointer-targets).
- `order le` on a schema's `struct` line, for a structure whose console bytes are little-endian, and
  `sl_load_le_f32`, `sl_load_le_f64`, `sl_store_le_f32` and `sl_store_le_f64` in `sonar/endian.h`, which its
  converters use.
- `sl_schema_walk` in `sonar::import` (`sonar/import_walk.h`): from a region's console bytes, its relocation slots and
  a root, it reaches every object through the visitors, lays each out once however many pointers share it, counts
  each target, and checks that every slot was reached, every other pointer is 0 or of policy `null`, and every byte
  is inside an object or zero padding at an alignment. It gives back the objects at their host sizes and alignments
  in the console's order, each pointer a host offset, and the host's slots; a failure names its check, the console
  offset, and the type and field there. Its `objects` list where each console object lies in the copy, for a format
  whose own code converts a target. `sl_schema_walk_free` frees the result and `sl_schema_walk_result_string`
  describes a result. Tested on hand-built regions and on Phantasy Star Online's level table, text pairs and line
  groups; see [Porting a game](docs/porting.md#assets-and-the-importer).
- What an importer needs of Ninja's resources, in `kits/ninja`: `sl_ninja_chunk_list_size`, a vertex or polygon chunk
  list's bytes up to and including its end, and `sl_ninja_chunk_list_to_host`, which puts a list's words in the
  host's order in place by each chunk's layout, the 16-bit halves of the vertex types that have them included, so the
  kit reads it with `SL_NINJA_SOURCE_HOST_ORDER`. Both refuse a chunk type Ninja does not define and a list that runs
  past its buffer. `sl_ninja_pof0_read` and `sl_ninja_pof0_write` turn a POF0 table into ascending relocation slots
  and back, written in the shortest entries and padded to 4 bytes, as every table on Phantasy Star Online's disc is.
- `sl_musyx_group_to_host` and `sl_musyx_group_release` in `kits/musyx`: a group as `sndPushGroup` takes it, its
  project, sample directory and pool in the console's form, as host copies MusyX 2.0's runtime reads on the host.
  The fields it reads are in the host's order, the directory's entries at `SynthSDirData`'s host size with each
  extraData moved to follow its data, and each pool entry has room for all the runtime reads of it. The console's
  buffers are only read, and the samples stay as they are. `sl_musyx_sdir_entry` in `sonar/kit/musyx/layouts.h` is
  the host's `SynthSDirData`, which `layout_check.h` checks with the SYNTH group.
- Marks on `kits/ninja`'s screen draws, in the three bytes `sl_ninja_screen_state` reserved, so the struct's size and
  offsets are as before: `anchor`, the `sl_anchor` of the game's 2D view, or of draws over the scene; `kind`,
  `SL_NINJA_SCREEN_AUTOMATIC` or `SL_NINJA_SCREEN_OVER_SCENE`, the latter a stretched view whose projection widens as
  the scene's does; and `text`, for a font's glyphs. Each is 0 for the game's 2D centered, as before. A seam marks
  what the console's 4:3 frame cannot say: a HUD at a corner of a wider display, bars across it, a flare over the 3D.
  `views_over` is appended to `sl_ninja_screen_stats`.
- `sl-capture compare --port-reference DIR` compares a run of the port with another of its runs, such as a wider
  display's with the console's size, by scene name; `--uniform-sides` fails a scene whose added columns are not one
  color.
- `sl-capture trace` plays a port's pad, a trace of the words the game read each tick, into the original in Dolphin
  through its Pipes controller, each row on the game tick the port read it at, and writes a trace of the same named
  values read by MemoryWatcher, a row at each tick; `sl-capture compare-trace` names the first tick at which each of
  their values parts ([State traced in Dolphin](docs/testing.md#state-traced-in-dolphin)). `sl-capture dolphin`'s
  `--watch` and a trace's watches take `NAME:8=` and `NAME:16=`, the byte or the half-word at the location.
- `SL_DRAW_TEXT`, a draw flag for a font's glyphs, which core passes to the sinks as given. `kits/jsys`'s glyph runs
  and `kits/ninja`'s text marks set it.
- `sonar.video.smooth_text`, off by default, and `sl_render_set_smooth_text` in `sonar/dev/render.h`: the GPU sink's
  native shaders read a text draw's (`SL_DRAW_TEXT`) direct lookups by a Catmull-Rom cubic of the 4 by 4 texels
  around each, sixteen reads at level 0, in place of the console's bilinear read. A draw whose first texture a pack's
  replacement stands in for is read as before, and so is every draw the general shader draws. Off, every pipeline
  key, module and listed pipeline is as before.
- `align N` on a schema's `struct` line, N a power of two, for a structure the console placed wider than its
  fields need, such as a Ginja display list at 32 bytes: a walk takes up to N less one zero bytes before it, or before
  the first of an array of it, as padding. N need not divide the structure's size. `--describe` prints it.
- `sl_view_ids` in `sonar/render/frame.h` (`sl_view_ids_create`, `sl_view_ids_destroy`, `sl_view_ids_begin`,
  `sl_view_ids_next`): the ids of a frame's views by their kind, its target, orthographic or not, `SL_VIEW_2D` or not,
  its anchor and a recorder's tag, with the count of that kind before it in the frame, under the recorder's owner;
  past 16 kinds in a frame a view has the id 0. It is emu64's scheme, which the kit now takes from core with the same
  ids.
- `sl_gx_projection_to_core` in `sonar/fmt/gx/projection.h`: the matrix and type a game hands `GXSetProjection` as a
  view's projection, the six values GX reads of its type with its last row added to the third for core's depth.
  `kits/ninja`'s screen draws take theirs from it, as before.
- The Ninja kit's store, for an importer that compiles its models once: `sl_ninja_model_write` writes a compiled
  model, chunk or Ginja, as bytes that are the same on every host, 32-bit or 64-bit, and in every write (fixed
  little-endian fields, no pointers, no padding from memory), headed by the magic `SLNM` and
  `sl_ninja_compile_version`; `sl_ninja_model_read` checks the bytes whole, never reading past their size, and makes a
  model that draws as the one written did, its core mesh and model made when the render module is running.
  `SL_ERROR_VERSION_MISMATCH` refuses the bytes of another version, which the importer compiles again. The nodes'
  addresses are written as the compile read them. See [Kits and formats](docs/kits-and-formats.md#ninja).
- `SL_NINJA_COMPILE_ALL_NODES`, a flag of both compiles: every node's lists are compiled, a hidden node's too, so that
  a draw can leave out the nodes the game does not draw. `hidden_reads` is appended to `sl_ninja_model_counts`: the
  strips that read a cache entry a hidden node wrote. A compile without the flag makes the same model as before.
- `sl_anchor_of_rect` in `sonar/render/frame.h`: the anchor nearest a rectangle in a logical frame, by the thirds of
  the frame its center is in, for a kit that marks a HUD window by where the game placed it on the console's frame: a
  corner's window against the display's corner, a middle one centered.
- `sl_view_tie_to_rect` in `sonar/render/frame.h`: ties a view to a rectangle of the game's 2D, by `SL_VIEW_2D` and
  the rectangle's anchor (`sl_anchor_of_rect`), so a 3D view a game draws inside a HUD window, a radar's map or a
  portrait, keeps to the window's edge or corner at its UI scale. The view's camera, viewport and scissor stay as given.
- `flags`, appended to `sl_save_write_desc`, and `SL_SAVE_WRITE_KEEP_BACKUPS`: a write that continues the save the
  last one began replaces the save alone and keeps the backups as they are, so a save made in several writes keeps
  the backups of the saves before it. A copy from a newer build is still kept. A desc of the size before the field is
  read as before, its flags zero.
- `sl_ninja_screen_draw_world` and `sl_ninja_screen_world`, appended to `sonar/kit/ninja/screen.h`: the 3D a game
  writes with GXBegin each frame, its trails, particle strips, lines and fans in the camera's space, drawn into the
  port's scene view as one frame mesh under an id the port gives, so the presenter blends it with the last frame's,
  in the state's material as the screen's 2D draws have theirs. Its vertices are recorded in the view's world, as
  handed where the position matrix is the view's. A line of a width (GXSetLineWidth's sixths of a pixel) is drawn as
  quads that wide, each segment widened across its longer axis on the screen and cut at the near plane. It closes the
  screen's open run first, so the frame keeps the draws' order.
- `swapped`, `ras_swap` and `texture_swap`, appended to `sl_ninja_screen_state`: GX's swap tables for the screen
  draw's stage, the rasterized color's and the sample's channel selects (GXSetTevSwapModeTable as GXSetTevSwapMode
  picked them), so a seam draws what a game's swap makes, such as alpha read in every channel. A swapped draw is a
  material of its own. A state of the size before them, or unswapped, draws as before.
- `swapped`, `ras_swap` and `texture_swap`, appended to `sl_ninja_chunk_desc` and `sl_ninja_ginja_desc`: GX's swap
  tables for a model draw's stage 0, as `sl_ninja_screen_state` gives them, so a game that reads a model's alpha in
  every channel draws it so. A swapped draw is a material of its own. A desc of the size before them, or unswapped,
  draws as before.
- `tev`, appended to `sl_ninja_screen_world`, with `sl_ninja_screen_tev` in `sonar/kit/ninja/screen.h` and
  `sl_ninja_indirect_stage` and `sl_ninja_tev_indirect` in `sonar/kit/ninja/ninja.h`: a draw of the game's 3D past
  the state's one TEV stage, its further stages, texture generators (a projected `GX_TG_POS` one among them), indirect
  stages, the stages' uses of them and the indirect matrices, as GX numbers them, drawn through core's combiner as on
  the console: a refraction that samples a copy of the frame, its coordinates offset by an indirect lookup. Each
  generator's matrix is a transform of the frame, so the presenter blends it. A tev GX would misread is refused, and a
  stage or lookup whose map has no texture draws nothing (`empty`). A world of the size before the field, or a NULL
  tev, draws as before, with the same materials.
- `indirects`, `indirect_count`, `stage_indirects`, `stage_indirect_count`, `indirect_matrices`,
  `indirect_scale_exp` and `map_sizes`, appended to `sl_ninja_ginja_desc`: GX's indirect stages as the game set them
  before a Ginja draw, which its records' stages read as `sl_ninja_screen_tev`'s are, their coordinates offset by the
  lookups and scaled by their maps' sizes as GX scales them: a river or a seabed warped by its scrolled lookup, or a
  ring that samples a copy of the frame. A desc of the size before them, or with no indirect stage, draws as before,
  with the same materials.
- `complete` and `tick_count`, appended to `sl_input_replay_info`: whether a recording's run ended it, and the ticks
  it holds. An info of the size before them is written as before.
- `SL_MATERIAL_INDIRECT_STATED`, a material flag: its combiner states the game's indirect lookups as its format gives
  them, none where the game has none. A kit whose format has GX's indirect stages sets it, and the library then tells
  that material's water from its stages alone, not from a texture the game scrolls ([Rendering](docs/rendering.md)).
  It changes nothing drawn, and captures leave it out.

- `sl_ninja_bindings_find_inner`, in `sonar/kit/ninja/ninja.h`: finds a bound tree by one of its NJS_OBJECTs other
  than its root, under its walk, for a game whose walk begins at a node inside a tree it loaded whole (a draw of one
  node's subtree). `sl_ninja_binding_desc` gains `inner` and `inner_count`, appended, the nodes a binding is found by;
  a desc of the size before them gives none, as before. Where several bound trees hold a node, the first bound of them
  still bound is found.

- `sl_ninja_compile_chunk_host`, with `sl_ninja_host_object`, `sl_ninja_host_chunk_model` and `sl_ninja_host_node`,
  in `sonar/kit/ninja/ninja.h`: compiles a chunk tree a port's host build keeps in its own memory as host structures,
  with pointers of the host's size, such as a model in a game's own data that no load brought from the console's
  bytes, as `sl_ninja_compile_chunk` compiles the same tree from the console's memory, the same key included, and
  gives each node's object and model where the host keeps them, for a binding by host addresses.

- `sl_ninja_screen_state` gains `tev_mode`, appended: GXSetTevOp's mode of the screen's one stage, `SL_NINJA_TEV_DECAL`
  for the texture over the vertex color by the texture's alpha with the vertex alpha kept (a copy of the frame drawn
  back over it), or `SL_NINJA_TEV_PASSCLR`, which reads no texture. 0 is `GX_MODULATE`, as before.
- `sl_render_save_pipelines` in `sonar/render/device.h` writes the GPU sink's pipeline list and pipeline cache now,
  where they changed, for a program that ends without `sl_render_shutdown`, as one that ends with `_Exit`, or at a
  point the game knows is quiet ([Rendering](docs/rendering.md)).

### Changed

- The tools work on Windows and macOS as on Linux, where the host has what they read. `sl-capture` builds on every
  host with SDL 3, its `compare` and `compare-trace` everywhere and its `dolphin` and `trace` on POSIX hosts, as
  Dolphin's MemoryWatcher is; elsewhere those two exit 2 and say why. `sl_port.py libm` and `sdk` read the names
  Mach-O's nm prints with an underscore before them, `sl_port.py update` links a disc's files by hard links or
  copies where the host makes no symbolic links, a `port.toml` command that starts with `python3` or `python` runs
  with the Python that runs `sl_port.py`, and the rewrite passes find libclang's resource directory beside the
  library they loaded. `sl_port.py census`, `sl-symbols`, `sl-dump-compare` and `gpu_timestamps` run on Linux only
  ([Building](docs/building.md#what-the-build-needs)).

- The MusyX kit's ARAM addresses are the console's `u32`, as a decompilation declares them: `sl_musyx_sample_info`'s
  `addr` (was `void*`), `hwGetStreamPlayBuffer`'s result and `hwSetVirtualSampleLoopBuffer`'s `addr` (were `uaddr`). A
  port whose `SAMPLE_INFO` keeps a pointer there fails `layout_check.h`; it declares the field `u32`, as the console
  does. `uaddr` stays for `hwSaveSample`, which takes the sample's host bytes.

- `sonar/legacy/fp.h`'s single-precision arithmetic (`sl_fp_adds` to `sl_fp_nmsubs`) and double fused forms
  (`sl_fp_madd` to `sl_fp_nmsub`) are inline under GCC and Clang without fast-math or x87 math: the common case in a
  few instructions, and a NaN result, a denormal multiplier or a fused result on a single's rounding tie through the
  library's functions, so every result is the same, bit for bit. The names are macros there; `(sl_fp_madds)(a, c, b)`
  or `&sl_fp_madds` still reaches the exported function, which stays, and `SONAR_LEGACY_FP_NO_INLINE` turns the
  inline forms off. A port's line-for-line translations of assembly (pre:burst's MusyX reverb and resamplers, vector
  routines) need no edit: pre:burst's forest replay took 9.9% fewer instructions and 7 to 9% fewer cycles for its game
  and audio, with the same state at every tick.

- The draws a frame classes as the HUD's (`SL_DRAW_CLASS_HUD`) never take the scene's bloom or ambient occlusion,
  wherever their view is: the GPU sink draws those in the views of the scene before the effect point at the point,
  after the effects, in their views' order with the views marked `SL_VIEW_OVER_SCENE`, and the views' other draws
  where they were. What a copy, a later clear or a fade across the scene follows before the point stays where it is.
  A game's 3D markers drawn in perspective among the scene's views no longer take the occlusion's darkening. While
  bloom or the occlusion is on, the frames' draws are classed
  ([Rendering](docs/rendering.md#bloom-and-ambient-occlusion)).
- A run no player drives ends at its reset: `sl_os_reset` logs the reset, then ends the program with status 0 before
  any handler runs when a device script or a replay drives the run, or the runtime runs headless, on virtual time no
  host clock paces. Such a run launched again would play the same input from its first tick and reset again without
  end. A player's run boots again as before, and a port's reset handler now runs only for a player's run
  ([Threads and memory](docs/threads-and-memory.md#reset)).
- `sonar.video.preset`'s `original` is the console's picture: it turns off everything the library adds to the game's
  look, where before it set only the picture's quality and left widescreen, frame interpolation, the effects, the
  lighting, smooth text, texture packs and the draw distance as they were. It draws at render scale 1, the console's
  resolution, in 4:3 without blended frames, at the game's UI scale, with bloom, ambient occlusion, per-pixel and added
  lights, made normals, shadows and reflections off and the game's draw distance. A new level, `standard`, second in
  the list, is what `original` was: every setting at its default. `performance`, `enhanced` and `ultra` set widescreen
  and interpolation to their defaults too, and still leave the effects as they are
  ([Video settings](docs/video-settings.md#the-preset)). Settings at their defaults now read `standard`, not
  `original`. The preset's choices gain one: a port that registered it first is read by name, as before.
- Added lights (`sonar.video.added_lights`) follow pso-rewritten's lights; this entry supersedes what the other entries
  of this release on added lights say of reaches, merging, the lights kept and how a surface takes them. A map's static
  glow (a fixed light, a lamp) gives 0.6 of the color it shows, in linear light, out to 11 meters
  (`sl_render_desc.world_meter`), less for a dim one, down to 0.4 of it, and none below a peak of 0.01; a glow that
  moves (an effect's, a spark's) gives its full color out to 5 meters, its texture's glow times its tint as the tint is,
  and none from a glow wider than that. A texture's glow is the mean of the light its texels add in linear light
  (decoded by the power 2.2), each weighted by its luminance. A light's coverage, its glow's area against a fifth of its
  reach squared, weights it as lights merge: lights of one view and kind within half the smaller reach of each other are
  one, at their places weighted by their brightest part times their coverage, its color their colors times their
  coverages over the coverages' sum or 1, its reach the largest of theirs, so that many small sparks light as one glow
  of their area does. The 256 lights kept a frame are the brightest at the camera, their brightest part times their
  coverage over 1 + (d/r)^2, where before they were the nearest. The lights add in linear light: a lit channel's color
  gains its material's color times their light, as one more of the game's lights would give; a prelit surface's (one
  whose material lights no channel) gains a moving light's in full and a fixed light's by how lit its colors are, half
  where their luminance is 0.3 or more, as the lamp's light is in them already, down to none where its maker baked them
  black. Before, a static glow reached twenty times its largest side and scaled the prelit surfaces' colors by up to
  twice, which washed whole rooms, and every light's color was added in display levels. A draw that lights a channel
  keeps the console's lighting at its vertices under added lights alone, as pso-rewritten keeps it, the added lights
  added at each pixel, with its material color from the register; where no added light reaches, its pixels are the
  ones it has with them off, to the bit. Before, added lights moved its lighting to each pixel, which darkened a
  character's edges and lit its middle against the console's picture. Per-pixel lighting, shadows, or a lit channel's
  material color from the vertices still light it at each pixel; such a channel, whose vertex colors hold its paint and
  shade, gains the lights' light in full. Every draw of triangles of the world, characters or water whose material has a
  channel receives them, walls and ceilings as floors, by its mesh's normals, made ones, or else its faces' at each
  pixel, where before a prelit draw without normals got none. Each light but the console's own adds its specular light
  too, as pso-rewritten's do: GGX at roughness 0.6 from a surface of no metal (0.04), Smith's height-correlated
  visibility, Schlick's Fresnel, the light a sphere 0.03 of its reach across, after the stages and before the fog, a
  fixed light's on a prelit surface by how lit its colors are. With added lights off nothing changes.

- A frame's transform, texture and light references and its morph weights grow as a frame needs them: `sl_render_desc`'s
  `max_xform_refs`, `max_texture_refs`, `max_light_refs` and `max_morph_weights` are their starting sizes, doubled in
  the recording call that needs more and kept by the frame slot. Before, a draw past them was refused `SL_ERROR_BUSY`:
  Seabed Upper at `sonar.video.draw_distance=far_plane` binds two textures or more on most of its 3,596 draws, and the
  default 4,096 texture references dropped every draw past them. A frame's other limits still refuse, and the first refusal
  of each logs the `sl_render_desc` field to raise and its value.
- A kit's `world` draw that the game scrolls under a blend that does not add, standing still, is classed water, as the
  frame finds water in a draw no kit classes, where before the kit's class stood. A kit that draws a map from its
  format, as the Ninja kit does, so has its map's water receive shadows as water and marked reflective when flat and
  level. A rule file's class still comes first.
- A draw whose material states the game's indirect lookups (`SL_MATERIAL_INDIRECT_STATED`, which the Ninja kit now
  sets on every material) is water only by its stages: an indirect read that warps scrolled coordinates or a copy of
  the frame. A texture the game scrolls under a blend, standing still, no longer makes it water: in pre:burst's walks
  that rule found only layers of the map, Forest 2's mist among them, rated water and reflective. Draws of kits that
  do not state them (Emu64, J3D) are found by the scroll as before.

- Shadows fall on a prelit world. A world, character or water draw whose material lights no channel, with its shade
  in its colors, now receives the key light's shadow: its color is darkened where the maps shadow it and its surface
  faces the light, by half by default (`sl_effects_tuning.shadow_prelit`). Before, only draws in a material that
  lights a channel received, so a game with a prelit world showed shadows on its characters alone. Draws in a
  material that lights a channel receive as before.
- Shadows follow the scene. The key light rises at least about 12 degrees over the camera's level; where every far
  light rises less, as in a cave lit from the side, the sky stands in for it, a light straight down whose shadow takes
  0.6 of the ambient light, so characters keep a soft shadow on the ground. The first cascade ends at twice the far
  side of the casting character nearest the camera, rounded up to a quarter power of 2, and the others grow from it by
  one ratio; before, the cascades split the view by a fixed mean of the logarithmic and uniform splits, which holds
  where no character casts. A shadow's edge is as soft in the world at any distance, a thirtieth of that character's
  size under a key light, where before it was a texel or two of each cascade. With shadows off nothing changes.
- A prelit part of the world no longer casts shadows by default. `SL_DRAW_CASTS_SHADOWS` is found for a character's
  opaque draw that writes depth, as before, and for the world's only in a material that lights a channel; before,
  for every opaque world draw that writes depth. A rule file's `+casts_shadows` makes a prelit draw cast, and
  `-receives_shadows` keeps one as the game shaded it. A port's record of its draws' flags changes where a prelit
  world draw listed `casts_shadows`.
- Bloom takes only what a pixel has over its threshold. A pixel whose largest channel is `e` over
  `sl_effects_tuning.bloom_threshold` gives `e * e / (e + bloom_knee)` of its light, and one at the threshold or under
  it gives nothing; before, a pixel over the threshold gave its whole color, so a strong bloom washed a light floor
  or wall out to white. The defaults are now a threshold of 0.8 and a knee of 0.1 (they were 0.6 and 0.2, the middle
  and half the width of a ramp). White now gives 2/15 of its light where it gave all of it, so the default strengths
  are higher: faint 1, subtle 2 and strong 4 (they were 0.3, 0.6 and 1.5). A port that set any of these fields should
  choose its values again.
- The `convert` pass wraps the conversions in a port's overrides as it wraps the decompilation's; before, it listed
  them and left each override to call the console's conversion itself. The file in `override/` is not edited: the
  pass's edits are made in a copy under the build's `sl_port/tree/.port/`, which begins with a `#line` that names the
  override and which the unit compiles in the override's place. `rewrite --check` reads the copies as the build does.
  An override that wraps its own conversions by name is unchanged; one that relied on the host's conversion of a
  value past the integer's range, which C leaves undefined, now gets the console's.
- An input recording is written as the game runs, and one without its end replays. A recording's `write` receives
  the bytes at the start and as each tick and each retrace begins, and a boundary's settings at the boundary; before,
  it received them 4096 bytes at a time and the last of them at the end, so a program that crashed, hung or was
  killed left a recording without the partitions that led there. `sl_input_replay_start`,
  `sl_input_replay_read_info` and `sl-replay show` now take a recording whose bytes run out before its `END` record
  as one cut short: it replays to its last whole record, the start logs a warning, `complete` is 0 and the tool
  prints a `cut short` line. Before, they refused it. `sl_input_replay_read_info` now checks the records too, and
  returns `SL_ERROR_INVALID_ARGUMENT` for a recording whose records are not valid, which only
  `sl_input_replay_start` did. The format and its version do not change. A port that must have a whole recording
  checks `complete`.
- The Dolphin SDK kit's DVD library reports each path the disc's mount does not have, once for a name and up to 256
  names a run, from `DVDOpen`, `DVDConvertPathToEntrynum` and `DVDChangeDir`: an error and the end of the program for
  a file the package's importer recorded as not converted yet (`SL_IMPORT_LEFT_PENDING`), an error and a failed open
  for one it recorded as asked for ahead of its use (`SL_IMPORT_LEFT_DEFERRED`), a line with the reason for one it
  recorded as of no use to the port, and a warning for any other. Before, only the first missing path of a
  run was logged, so a game that asks for a file it can do without at boot hid every later miss, and a game went on
  without a file the disc has until it crashed somewhere else. A port whose importer records nothing sees one warning
  for each missing name in place of one a run.
- A crash report's stack on Linux with glibc names the executable's functions, static ones too, from the
  executable's own symbol table (`.symtab` of `/proc/self/exe`), which the handler reads while it writes the report;
  nothing is read at start-up. Such a frame's line is `path(name+0xoffset) [0xaddress]`, the shape
  `backtrace_symbols_fd` gives an exported function, with the name as the table has it, so a C++ name is mangled.
  Before, a frame of an executable that exports no symbols was `path(+0xoffset) [0xaddress]`; a stripped
  executable's frames and frames in other modules still are. A return address is looked up one byte earlier, so a
  function that ends in a call that never returns is named and not the function after it. A crash at an address
  without code, as after a call through a null pointer, no longer ends the stack at the signal's frame: the stack
  has the line `(no code at this address: it was called or jumped to through a bad pointer; the frames from its
  return address follow) [0xaddress]` and goes on with the caller's frames, from the return address on the stack
  (x86-64, i386) or in `x30` (AArch64). Tested on x86-64; i386 and AArch64 are not tested, and the AArch64 code has
  not been compiled. Callers need no change: a port keeps its executable's symbol table (does not strip it) to have
  its frames named, and need not export its symbols (`-rdynamic`).
- `kits/ninja`'s chunk compile draws a vertex that weighted writes add up as the console's sum in every pose, on the
  GPU by core's terms: each node's writes by its joint, at their weighted mean in its space where their weights share
  a sign, and what their weights leave of 1 by the view joint, any number of nodes. Before, it blended up to four
  nodes' rest poses, a vertex of several nodes' writes that do not meet at rest was summed on the CPU each draw, and
  one of more than four nodes too. Only a vertex whose writes read their matrix scrambled, or a strip that names more
  than 256 joints, is still the CPU's. A chunk model has two core meshes, one of its rigid sections and one of the
  sections drawn by terms. `term_vertices`, appended to `sl_ninja_model_counts`, counts the vertices drawn by terms.
  `sl_ninja_compile_version` is 3: an importer compiles its models again. Callers need no change.
- The import cache lays a convert's file out anew, listing the entries the convert derived, and every key holds the
  layout's version: a port's first import after this release converts every entry again, and the files of the
  earlier layout stay in the cache unused until it is cleared. Packages are unchanged. Callers need no change.
- `sonar.video.ui_scale` and `sl_render_set_ui_scale` take 50 to 150 percent; 101 to 150 were refused before, so
  this is a minor release's change. Above 100 only what stands at a corner grows about its corner: a 2D view
  (`SL_VIEW_2D`), or a draw in a stretched view, anchored `SL_ANCHOR_LEFT` or `SL_ANCHOR_RIGHT` and
  `SL_ANCHOR_TOP` or `SL_ANCHOR_BOTTOM`. Everything else is drawn at 100. At 100 and below nothing changes: frames,
  their hashes and the shaders are as before. A port that registers its own range for the setting has it held to 50
  to 150. A placed scissor is held inside the target, and in the 2D layer inside the window's picture, so a grown
  corner is cut at the edge. Callers need no change.
- `kits/ninja`'s screen draws give each view the id of its kind, SL_VIEW_2D or not, its anchor and whether its
  projection is orthographic, with its order among the frame's views of that kind, so a view pairs with the last
  frame's of its kind when the game's 2D changes its order; past 16 kinds in a frame a view has the id 0, as before.
  Their draws in the game's 2D views are `SL_DRAW_CLASS_HUD`, the class core already found for them.

- `string` names no structure in a schema, since it is a pointer's target: a schema with a `struct string` renames
  it.
- An importer's input path of `sys/` and a system area's name, in any case, names that system area, from an image
  and from an extracted directory; before, it named the disc's file of that path, if any. `sl-disc verify` named the
  area only for the path in lower case with no `.` or `..`, and now finds it so too. A disc file a system area's path
  hides stays out of the importer's listing; no GameCube game's table is known to have one.

- `SL_VERTEX_WEIGHTS` in a format other than `FLOAT1` to `FLOAT4` or `UNORM8X4`, without `SL_VERTEX_JOINTS`, or on
  lines or points makes an `sl_mesh_desc` invalid; before, weights were accepted in any form and ignored. A caller
  with such a desc drops the weights or gives them in one of those formats. Valid weights, ignored before, now
  blend the vertex: a caller that gave weights it did not mean drops them.
- A voice's `loop` may lie after its `end`, anywhere in the data, as a console sample's may when it loops into a
  buffer of its own placed after it, such as MusyX's virtual samples: `sl_voice_set_source` and `sl_voice_set_loop`
  refuse only a loop past the data. The voice reads on from such a loop until an end moved after it, or stops at the
  data's end. Callers need no change.

### Removed

- `CONTRIBUTING.md`, for now, while the library is in early development. The presets a change must pass are in
  [sonarlib's own tests](docs/testing.md#sonarlibs-own-tests); third-party licenses moved from the README to
  [`third_party/README.md`](third_party/README.md).

### Fixed

- A decompilation that defines a class's key function `inline` in a source file, where CodeWarrior placed the weak
  copy and the vtable with it, as `inline TDrawableModel::~TDrawableModel() {}`, failed to link under Clang: other
  units found no vtable. The `layout` pass now removes `inline` from a definition in a source file of a function its
  class or a header declares without it, so the host emits it and the vtable for every unit, and lists one defined
  inline in more than one file ([The layout pass](docs/porting.md#the-layout-pass)).
- `sl_port.py update` follows a decompilation that renames units: a unit gone whose source moved to a new unit's, by
  git's rename detection or, for a source cut to a stub or turned from C++ to C, by its file's name where one gone and
  one new unit alone share it, or stayed as one renamed, takes the new name in `port.toml`'s `units.replace`,
  `units.leave_out` and the other tables that name the decompilation's units and files, and a moved file its new path,
  as a shadowed header already followed its header. It failed before with "fix port.toml first", which a port could
  not do: its check at the old pin needs the old names.
- With smooth motion on, at a present between two ticks the sprites a game draws over the scene, particles, sparks
  and glows, stood where the tick's camera had put them while the world moved with the blended camera: they ran a
  part of a tick ahead of the world and jumped back at each tick, left and right as the player strafed. Such a
  sprite, given its scene camera (`scene_view` above), now moves with the world
  ([Kits and formats](docs/kits-and-formats.md)).
- A cut-out the game tests after GX's early depth, a leaf, a fence or a grate whose alpha test runs after its depth is
  written, cast its shadow whole, its holes filled, under the shadow maps, where under rays the light passed them. A
  shadow caster's depth is now written after its discards, so the maps keep its holes as the rays do; its color still
  keeps the depth of what its test discards, as on the console, and with shadows off nothing changes
  ([Rendering](docs/rendering.md)).
- Characters took no shadow: a person standing in a building's shadow or another's stayed fully lit while the ground
  around them darkened. A game may light each character by a distant light of its own, not the scene's key light, as
  Phantasy Star Online lights its players, people and enemies, and only the key light's share was shadowed. Where none
  of a draw's lights is the key, its distant lights now stand in for it, each losing the share the key would give, the
  cosine of the surface's normal to the key light, where the maps shadow it; a draw the key lights, and a near light,
  are as before, and with shadows off nothing changes ([Rendering](docs/rendering.md)).
- A giant dark shape lay over the floor, walls and sky of a scene lit only from its side, such as the Dragon's arena,
  and slid as the player moved: where no far light rises enough to be the key and the sky stands in for it straight
  down, the world the game lights, rocks and roofs enclosing the scene, cast with the characters. Under the sky's
  stand-in only characters cast now, so a character keeps its soft shadow on the ground; under a key light nothing
  changes, and with shadows off nothing is drawn ([Rendering](docs/rendering.md)).
- Planar reflections popped as the camera moved: the mirrored plane switched from one floor to another at once as one
  grew past the other, turning a whole floor from the mirror to the screen's reflection and the other back in one
  present; a plane's height was its first piece's, so a floor whose tiles lie a little apart in height moved with the
  order the game drew them in; and a pixel took the mirror or the screen by a hard edge in its distance from the plane.
  The plane now fades over a quarter of a second of the game's time, out before the next one fades in, it is its
  pieces' mean by area in any order, and a pixel blends from the mirror to the screen over a narrow band off the plane
  ([Rendering](docs/rendering.md)).
- Huge wedges and boxes of shadow fell over floors and walls of caves, mines and ruins: a lit model the game parks inside the
  prelit world, a door shut into a wall or a gate's leaf in its frame, cast its shadow through the wall onto the floor
  beside it, where the console shows only the wall's baked light. The prelit world, which casts no shadow, now stops
  one: each cascade draws it into a map of its own at half the maps' side, beyond the nearest caster only, and a
  surface it lies in front of, back from the caster by more than a few of the cascade's texels, takes no shadow from
  that caster. A character under a prelit roof keeps its own, and with shadows off nothing more is drawn
  ([Rendering](docs/rendering.md)).
- Lit walls, gates and boulders turned from the sun went dark with shadows on where the console lights them: the game
  lights them by normals that face the light, smoothed across a box's corners or set by a slope, while the shadow maps
  see the face itself turned away, in its own shadow. A lit surface now takes the shadow as a prelit one does, by how
  its face turns to the light, and none where it turns away; where both face the light the shadow is the maps' as
  before ([Rendering](docs/rendering.md)).
- A game whose pipeline list had grown over many runs kept drawing new materials with the general shader, with no
  shadows, lights or reflections: the GPU sink made every listed pipeline at start and wrote every pipeline it held
  back, so the list never lost one, and once it filled three quarters of the sink's table, no specialized pipeline
  found room. The list now fills at most half the table at start, a list that names more is rewritten with the
  pipelines the run drew first, then the others while under the half, and `max_pipelines` defaults to 4096 (was
  1024), so a run's own draws always find room ([Rendering](docs/rendering.md)).
- Ambient occlusion shook and flickered as the camera moved: each present drew it anew from a few taps turned by a
  pattern fixed to the screen, so foliage and its ground took another estimate every present and a crease's
  half-size texels flipped between its sides. A scene view that continues from the last present now keeps 85% of the
  darkening the last one had at each surface it saw, reprojected through the two cameras and held between the least
  and the most of the surface's darkening about it this present, so nothing trails behind a character; the
  estimator's pattern turns only while the camera moves. A cut (a view with no previous), the first present with the
  occlusion on or a new scene size draws its present's own, as before. No setting: the occlusion's switch covers it
  ([Bloom and ambient occlusion](docs/rendering.md#bloom-and-ambient-occlusion)).
- A game compiled its pipelines again at every start whenever the driver's own cache did not hold them: NVIDIA's, one
  folder for every program on the host, stores no new shader once full (1 GB by default), and other drivers keep
  their own caches by their own rules, or none. The GPU sink now keeps the driver's compiled pipelines itself, on any
  GPU: a pipeline cache that every pipeline the device makes goes through, saved beside the pipeline list
  (`pipelines.slpd`, [Pipeline cache](docs/file-formats.md#pipeline-cache)) and given back at the next start on the
  same GPU and driver; a file of another one, or a damaged one, is left out and written anew. It needs SDL built from
  source with sonarlib's patches (`0004-gpu-sonar-pipeline-cache.patch`) and the Vulkan backend; Direct3D 12, Metal
  and an installed SDL keep none yet, as before. A first start after the change compiles once more. The `driver`
  folder beside the list, which an earlier build of this change pointed NVIDIA's cache at through
  `__GL_SHADER_DISK_CACHE_PATH`, is neither used nor set any more and may be deleted.
- Shadows changed their pattern every few steps of a walk. The first cascade's split was held within two quarter powers
  of 2, but the size its softness and its offsets follow was the nearest character's each frame, so it jumped as
  characters came into and left the view's sides, and the character fitted to changed with whichever was nearest. The
  fit now holds the character, by its owner, while its center stays in view, holds the size, at the nearest quarter
  power of 2, together with the split, and keeps the last fit where no character is in view ([Lighting and shadows](docs/rendering.md#lighting-and-shadows)).
- A port's build compiled again only the files that changed when a header was newly shadowed under the port's
  `include/`, not the units that include it: their dependency files named the decompilation's copy, which had not
  changed, so they kept the original header. `sl_port.py configure` now ends `<PREFIX>_PORT_INCLUDE_DIRS` with an empty
  folder named by the set of shadowed headers, so a header shadowed or no longer shadowed changes every compile command
  that uses them and compiles them all again ([porting.md](docs/porting.md)). Ports need no change.
- A game that copies a string onto itself, its source after its destination (a line trimmed of its leading spaces in
  place), got the host's `strcpy`, undefined there: glibc's copies such a string in blocks and can drop or repeat its
  bytes. `sonar/legacy/libc.h` now names `strcpy`, `strncpy`, `strcat` and `strncat` `sl_legacy_strcpy` and the rest,
  which `sonar::legacy`'s runtime defines as MSL's do: first byte to last, so such a copy moves them as `memmove` would.
- `sl_port.py rewrite --check` with `--pass layout` ends with a line saying that a check does not take the
  pass, whose edits are made at every build, where it ended in a traceback.
- A shadow's softness changed in one present when the character the first cascade fits to left the view and a smaller
  or larger one was fitted to, as much as five times narrower in one step. The size the softness and the
  offsets follow now goes from the old one to the new over eight ticks of the frames' clock, and at once only at a cut
  of the view ([Lighting and shadows](docs/rendering.md#lighting-and-shadows)).
- Under a key light, a character's shadow was as soft at `sonar.video.shadows` `medium` and `high` as at `low`: its
  filter was a thirtieth of the character's size at every level, more than 1.5 texels of each level's first cascade, so
  the larger maps drew it no sharper (2.3 times medium's least filter and 6.1 times high's for a character 1.04 across).
  It is now a thirtieth at `low`'s maps and half as much each time the maps' side doubles, so each level filters across
  as many of its texels; it still follows the held, blended size. Under the sky it stays the sky's spread at every
  level ([Lighting and shadows](docs/rendering.md#lighting-and-shadows)).
- A frame with a copy that no present showed, drawn by the game's next submit, was drawn while a worker prepared the
  next frame. SDL_GPU's Vulkan backend (3.4) defragments its memory in any submit while no window is claimed, as in a
  goldens run: it moves a block's buffers and textures to new memory and re-points them, and a command buffer
  another thread is still recording goes on writing their old memory, so its uploads are lost to later readers. A
  skinned draw then read its joints' handles from another frame's list, which faulted on lavapipe. That draw now waits
  for every preparation, and the next frame's starts after it ([Copies](docs/rendering.md#copies)).
- SDL built from source carries sonarlib's fixes to SDL, not only with `SONAR_SDL3_RAYS`: the patches in
  `third_party/sdl3/patches` apply in name order, those named `*-rays-*` only with the rays. The first fix,
  `0003-gpu-vulkan-defrag-alone.patch`, lets SDL_GPU's Vulkan backend defragment its memory only in a submit that
  leaves no other command buffer being recorded, and holds off acquires and releases while it does. SDL 3.4 (and its
  main branch when read, 2026-12-01) defragments in any submit, and a command buffer recorded meanwhile on any thread,
  or another open one on the same thread, writes into the moved resources' old memory, and pushes uniform data to a
  new uniform buffer its descriptor sets do not read. Its defragmentation also took the allocator's lock before the
  release lock, the reverse of its cleanup's order; the fix takes them in the cleanup's order. An installed SDL lacks
  the fix; the renderer's wait above covers the path sonarlib met it on. `gpu_device` checks it where SDL is built
  from source: targets cleared in a command buffer kept open across submits that defragment their memory keep the
  clears ([Building](docs/building.md)).
- Added lights (`sonar.video.added_lights`) are placed in the space of their draw's view: a light an effect gave in a
  view whose camera does not move, its vertices in eye space, was placed by another view's camera as if in its world, so
  a spell lit a fixed spot or nothing. Views of one target, projection and viewport now take a light at its place in the
  eye, and the 256 nearest are those nearest the eye of each light's view, where before they were those nearest the
  first 3D view's camera. Lights of one view within half the smaller reach of each other are one, their colors' mean,
  where before a glow drawn in several layers lit with the sum of them. A per-frame mesh of triangles in groups apart
  from each other gives a light at each group, up to 32, its color by the group's vertex colors, where before it gave
  one at its box's center. A light falls off as w^2 / (1 + 8 (d/r)^2), w = 1 - (d/r)^4, where before it fell off as (1 -
  (d/r)^2)^2. A static glow of the world's, a map's fixture, reaches twenty times its largest side, where before it
  reached four and lit nothing around a lamp. A made normal is turned where a pixel shows its triangle's back, so a mesh
  whose game winds its fronts the other way receives the lights on the side seen. A prelit surface whose colors are near
  white keeps the added light its channel's clamp at 255 took: its stages' color is scaled by the sum over 255, where
  before a spell lit no sunlit floor. With added lights off nothing changes.
- A goldens run's display (`sl_goldens_display`) was followed only from the first capture's present, so the frame
  that capture showed had been submitted, and its draws' pipelines chosen, under the settings before the display's:
  with `sonar.video.msaa` set, an opaque cutout drew with its general shader and its edge stayed hard, so
  `sonar.video.smooth_cutouts` changed none of the capture's pixels, and with `sonar.video.smooth_text` on its text
  drew unsmoothed. The main target now follows the display from `sl_goldens_display`, at its size, samples and
  settings, as it follows a player's window from its first frame, and every capture's draws take the pipelines the
  settings choose.
- A transform with a single axis, the other two scaled to nothing, as a light's direction alone is, could snap as a
  turn of more than 90 degrees when its axis turned by a fraction of a degree. The two hidden axes that decomposing
  it picks around the axis switch where the axis crosses a fixed direction, and the presenter judged and blended the
  turn between those picks. Such a transform now takes the other frame's rotation, turned along the shortest arc that
  carries the axis onto its own, so its turn is the axis's own and it blends along that arc, in the judgment, the
  presenter's blend and the GPU sink's alike ([Snapping](docs/time-and-frames.md#snapping)).
- `sl_port.py`'s rewrite passes and checks took sonarlib's own headers as the port's text when the port's build had
  fetched sonarlib into a build directory under the port's root, as FetchContent does: `rewrite --faults` listed the
  counts of bytes in `sonar/endian.h`, `sonar/legacy/fp.h` and `sonar/legacy/math.h` as the port's faults. The
  passes, `puns`, `declarations` and `headers` each told a file's place by an order of folders of their own. A file
  is now the decompilation's, the port's or neither's by the nearest folder that holds it, in all of them alike:
  sonarlib's tree, by the place of the tool that runs, and the build's directories, those the compile commands run
  in, are neither's wherever they lie ([The build](docs/porting.md#the-build)).
- Generated mipmaps (`sonar.video.mipmaps`, `sl_render_set_mipmaps`) gave no levels to a block-compressed texture
  of the game's: only a texture of one level held as RGBA8, R8, RG8 or B5G6R5 took them, so a GameCube game whose
  textures are mostly CMPR, held as BC1, looked the same with the setting on, and anisotropic filtering had no
  levels to read on them. A BC1, BC2, BC3 or BC7 texture of one level now takes them too, where the device's blit
  reads a compressed texture: its levels are held in RGBA8 beside it, the first the device's decoding of it and the
  rest made from that as any texture's. While the setting is on they take 8 times a BC1 texture's bytes of video
  memory, or 4 times another's, and a third more; with it off nothing is made or held, as before.
- A game thread that waited for a retrace or a tick with interrupts disabled (`sl_os_irq_disable`) came back from
  the wait, in normal mode, before the retrace's interrupt had run: `sl_retrace_count` and the retrace callbacks were
  one retrace behind until the thread next let interrupts in, while deterministic mode delivered them. A game that
  ends its frame by counting retraces with interrupts off, as PSO does, waited three retraces for two and ran at 20
  frames a second in a window and 30 in a headless test. The wait now delivers what its retraces raised before it
  returns in both modes (`sl_tick_wait`, `sl_retrace_wait`, runtime.h). A port's frame end is still better made the
  runtime's own wait, `sl_tick_wait`, than left as the console's count.
- `kits/ninja`'s chunk compile drew a vertex whose weighted writes' weights do not add up to 1 off by what they leave
  of 1 times the view's translation: the console sums the writes in eye space, where that share stays at the eye, and
  the compile blended them in world space. PSO's principal, whose arms and coat are two nodes' writes at 127/256 each,
  had his arms stand out about ten feet toward the view in his talk, and his coat's skirt and legs drawn as a dark
  panel in front of the desk he stands behind. The view joint's term now leaves that share at the eye, so the vertex is
  the console's sum.
- The card kit made every write a backup, so a game that writes a save in several steps pushed every earlier save out
  of the store's backups with the steps of the one it was making. The game's writes of a file's blocks less than 5
  seconds apart, up to a minute after the first, are now one save: the first keeps the copy it replaces as a backup
  and the rest replace the newest copy alone, as does a change to a file's entry alone. The backups hold the earlier
  saves whole.
- A model's section drawn from its own mesh was checked against the mesh's highest joint, so sections of one skinned
  mesh that each had a map of their own joints alone, as a compiled Ninja chunk model's, counted a problem and drew
  nothing. Each section now needs more transforms than the highest joint its range's vertices name, which the model
  finds at its creation; a plain draw still needs more than the mesh's.
- `sl_port.py update` lost merges resolved in its own `.sl_port/update` folder when the gate then failed. It now puts
  them back there. Its conflict message names that folder after `--resolved`.
- `sl_port.py update` without a commit moved the pin back when port.toml's branch was behind it, as when the pin is
  on a branch not yet merged, taking the decompilation's newer work away. It now refuses and asks for a commit.
- `sl_port.py census` listed names that the host's linker and start files define, such as `__dso_handle` and
  `_GLOBAL_OFFSET_TABLE_`, as missing. It now counts them as defined.
- A port's rewrite step ran again on every build after a reconfigure. libclang can name the host C++ library's headers
  through a `..` after a symbolic link, and the step's dependency file named them by the text with the `..` taken out,
  files that are not there. It now names each by the file system's path.
- A port's rewrite step ran again on every build after a configure, which writes `compile_commands.json` again with
  the same text. The step now reads a copy that changes only when that text does.
- `sl_emu64_get_stats` wrote four bytes nothing had initialized, the padding after `struct_size`, so two reads of the
  same counts could compare unequal byte for byte. It now writes zeros there.
- A port's `host64` pass narrowed an address a variadic function reads, such as a string given to printf's `%s` from
  a 32-bit integer, to 32 bits, so the function read a cut-short pointer on a 64-bit host. An argument read as an
  address by a literal format's `%s`, `%p` or `%n`, by any of a scanf's, or by any where the format is not a literal
  now makes its integer an address slot, widened as any other.
- A game unit built where the toolchain sets `_FORTIFY_SOURCE` to 2 or 3 by default, as Ubuntu's GCC does, aborted at
  a copy past an array into the rest of its structure, which the console's memory allowed. `sonar/legacy/compiler.h`
  now takes the level down to 1 in the game's units, which checks the whole object.
- A game's C++ unit ran a constructor on null when the class's `operator new` returned null, as a full pool's does,
  and crashed. CodeWarrior tests the result before it constructs, and the game's code tests what `new` gave it;
  GCC and Clang assume an `operator new` not declared `noexcept` never returns null. `sonar::legacy` now compiles the
  game's C++ units with `-fcheck-new`.
- A game's `rand` returned the host's range, up to 2147483647 on glibc, where the console's MSL returns 0 to 32767, so
  a game that indexes a table by it read past the table. `sonar/legacy/libc.h`, which `sonar::legacy` now forces into
  the game's units after `libm.h`, renames `rand` and `srand` to `sl_legacy_rand` and `sl_legacy_srand`, which a port
  defines by compiling MSL's `rand.c`, and sets `RAND_MAX` to 32767. A port that does not compile it fails to link.
- A game's pointer moved by a negative unsigned index, as Phantasy Star Online's heap reaches a block's header with
  `&p[-sizeof(header)]`, adds 2⁶⁴ less the size on a 64-bit host, which Clang marks as not wrapping: UBSan reports it,
  and under ASan Clang 23 folds the header's shadow address to a constant and faults. `sonar::legacy` now compiles the
  game's units with `-fno-strict-overflow`, which is `-fwrapv` and `-fwrapv-pointer`, in place of `-fwrapv`.
- A game's `memcpy` between overlapping bytes could copy them in the host's order, where the console's, CodeWarrior's
  runtime's, moves them as `memmove` does. `sonar/legacy/libc.h` makes it `memmove` in the game's units.
- In normal mode a game thread that waited on the retrace, or on a message its retrace callback sends, could wait
  for good. When the tick thread drove a retrace, the os interrupt the runtime raises handed off to the game's other
  threads while the runtime's lock was held, and a thread that reached the runtime waited on it. The raise is now only
  pended under the lock, and the fixed point after the retrace delivers it.
- Ambient occlusion (`sonar.video.ambient_occlusion`) flickered on cut-out leaves and fences, and on the ground near
  them, as they moved by less than one of its texels, and showed its texels' steps on sloped ground. Each texel of the
  half-size w it works from held the w of the one pixel under its center, which flipped between a leaf and what lay
  behind it; and the full-size picture took each pixel's darkening almost wholly from the one texel whose w was nearest
  the pixel's. Each texel now holds the w of the nearest surface among all the pixels it covers, the mean of those
  within 1/20 of the nearest, read with four gathers (`effects_occlusion_depth.frag`); and each pixel blends,
  bilinearly, the texels whose w is within 1/20 of its own, or all of them where none is. It reads all of the main
  depth once a present where it read one pixel a texel. With it off nothing changes, and the screen reflections' kept
  w is as before ([Bloom and ambient occlusion](docs/rendering.md#bloom-and-ambient-occlusion)).
- Ambient occlusion still flickered at a canopy's edge, where leaves smaller than one of its texels share it with
  the sky: the texel took the nearest leaf's w and all of its darkening, or the sky's and none, as they moved. Each
  texel now also holds the share of its pixels its surface covers, counted in full within the occlusion's reach behind
  the nearest and less to twice that, and the estimator weighs the texels it samples by their shares and darkens each
  by its own, so such leaves darken the less the less of a texel they cover, and about as much as they move. The
  texels an outline crosses, of a near surface against a far one, darken by their share too: a rim a texel wide is
  lighter than before. The half-size w takes two channels of 32-bit float where it took one, twice the GPU memory:
  7.4 MB at 1280 x 720 texels. With it off nothing changes
  ([Bloom and ambient occlusion](docs/rendering.md#bloom-and-ambient-occlusion)).
- `shader_cross` writes ESSL 310 for a shader that gathers texels, which ESSL 300 cannot, and SPIRV-Cross's GLSL 330
  asks for `GL_ARB_texture_gather` for it. The ambient occlusion's depth pass is the first built-in shader that does;
  a backend that cannot make it has the occlusion read one pixel a texel, as before, and logs a warning.
- `sl_ninja_screen_draw` and its world draw take a strip or fan of fewer than three vertices, or a line strip of fewer
  than two, and draw nothing for it, as GX does, where they refused it as an invalid argument.

## [0.3.1] - 2026-11-25

### Fixed

- The `host64` pass respells a cast written with type keywords, `(int)p` or `static_cast<unsigned int>(p)`, by its
  type name alone. Before, it took the cast's operand as part of the type and left the cast, and every slot joined to
  it, as narrow integers. In Project OSP, 39 more slots are typed as addresses, and the sites it leaves fall from 73
  to 46.

## [0.3.0] - 2026-11-25

### Added

- Rewrite passes: `sl_port.py rewrite` writes every unit's file of a port's build with the overrides, the shadows and
  each chosen pass's edits, reusing what it parsed before, and reports what each pass left. `sonar_port_read` takes
  `REWRITE pass...` and adds the build step that runs it, the target `prefix_rewrite`. `--check` fails where a pass
  would still edit. The passes need libclang's Python bindings.
- The `host64` pass: on a host whose pointers are wider than 32 bits, it types each integer of the decompilation that
  holds an address and is used as one as the port's address type, so a port needs no edit for it and can leave the
  pass out for a 32-bit target. `[rewrite.host64]` in `port.toml` names the address types and the files it leaves.

### Changed

- `sonar_decomp_add_units` compiles a decompilation's C units as `gnu17` on GCC and Clang, since newer compilers
  default to C23, where `f()` means `f(void)`.

## [0.2.0] - 2026-11-25

The first release, 0.2.0. Earlier development was not released.

### Added

- `CONTRIBUTING.md`, this changelog and `.editorconfig`.
- An SPDX license identifier at the top of every source file.
- `sonar/version.h`, generated from the project's version: `SL_VERSION_MAJOR`, `SL_VERSION_MINOR`, `SL_VERSION_PATCH`,
  `SL_VERSION_STRING`, `SL_VERSION`, `SL_MAKE_VERSION`, the `SL_VERSION_GET_*` macros and `SL_VERSION_AT_LEAST`.
- `sl_get_version` and `sl_get_version_string`: the version of the library a program runs on.
- `sl_init_versioned`, which takes the version of the caller's headers. `sl_init` is now a macro that passes
  `SL_VERSION` to it.
- `SL_DEPRECATED(message)`, which marks a declaration deprecated.
- The whole USB HID keyboard table as `sl_input_key`: letters, digits, the punctuation and editing keys, F1 to F24,
  the keypad and the modifiers, where only the keys of the default bindings were named. Device scripts take each
  key by its name, such as `f1` or `kp-enter`, and `SL_UI_DEFAULT_TOGGLE_KEY` is `SL_INPUT_KEY_F1`.
- The installed package installs the Dolphin SDK kit's headers and `sonar/version.h`.
- `SL_SIZE(T)` and a `struct_size` field first in each struct that may grow, so later versions can add fields without
  breaking callers built against older headers. The library refuses a struct whose `struct_size` it does not know with
  `SL_ERROR_INVALID_ARGUMENT`. C callers add `SL_SIZE(T)` first in every initializer of these structs, including
  outputs: `sl_window_info info = {SL_SIZE(sl_window_info)};`. A struct zeroed with `memset` or `{0}` is refused. In
  C++ the field starts at the struct's size, so `T x{}` and designated initializers need no change; a positional
  initializer names its fields instead. The sized structs so far are:
  - app: `sl_init_desc`, `sl_runtime_desc`, `sl_tick_info`, `sl_loop_desc`, `sl_window_init_desc`, `sl_window_desc`,
    `sl_window_info`, `sl_display_info`, `sl_setting_desc`, `sl_setting_info`, the `sl_ui_*_desc` structs,
    `sl_input_desc`, `sl_input_backend`, `sl_input_device_desc`, `sl_input_record_desc` and `sl_input_replay_info`;
  - os: `sl_os_desc`, `sl_os_thread_desc`, `sl_os_thread_info`, `sl_os_irq_desc`, `sl_os_queue_desc`,
    `sl_os_mutex_desc`, `sl_os_cond_desc`, `sl_os_alarm_desc`, `sl_os_reset_desc` and `sl_os_settings`;
  - memory: `sl_mem_arena_desc`, `sl_mem_arena_info`, `sl_mem_heap_desc` and `sl_mem_heap_stats`;
  - files and saves: `sl_fs_desc`, `sl_mount_desc`, `sl_read_desc`, `sl_file_info`, `sl_read_result`,
    `sl_save_store_desc`, `sl_save_write_desc`, `sl_save_metadata` and `sl_save_info`;
  - audio: `sl_audio_desc`, `sl_voice_source`, `sl_voice_params`, `sl_voice_state` and `sl_audio_effect_desc`;
  - render: `sl_render_desc`, `sl_post_desc`, `sl_effects_tuning`, `sl_mesh_desc`, `sl_material_desc`,
    `sl_texture_desc`, `sl_view_desc`, `sl_draw_desc`, `sl_light_desc`, `sl_model_desc`, `sl_instance_desc`,
    `sl_copy_desc`, `sl_render_stats` and `sl_target_layout`;
  - kits: `sl_memcard_desc`, `sl_memcard_card_desc`, `sl_dolphin_sdk_desc`, `sl_dolphin_sdk_dsp`, `sl_emu64_desc`,
    `sl_emu64_stats`, `sl_jaudio_dsp_desc`, `sl_jaudio_dsp_setup`, `sl_jaudio_file_desc`, `sl_jaudio_nas_rom_desc`,
    `sl_jsys_j2d_desc`, `sl_jsys_j2d_stats`, `sl_pad_desc` and `sl_vi_desc`;
  - formats: `sl_card_format_desc`, `sl_disc_source`, `sl_gx_dl_callbacks` and `sl_gx_copy`.
- A check in `sonar/result.h` that stops a build whose enums are not int-sized, as `-fshort-enums` makes them.
- `sl_disc_get_system` and `sl_disc_system_name`: a system area's range on the disc, and its file name.
- `SL_CARD_OUT_OF_MEMORY`, from `sl_card_image_open` when the image's state cannot be allocated.
- `sl_settings_set_available`, with `unavailable` and `unavailable_note` in `sl_setting_info`: the module that applies
  a setting marks it while this system cannot honor it. The value stays stored, saved and returned, and the overlay
  disables the setting's row and shows the reason.
- `sl_render_get_features` and the `SL_RENDER_FEATURE_*` bits: what the running sink can draw. Each GPU backend
  declares the features it was written to carry, and the GPU sink keeps those whose parts it makes on the device. The
  video settings that need a missing feature are marked unavailable while the renderer runs.
- `sl_ui_add_font` and `sl_ui_font_desc`: a port adds font faces to the overlay, for its stylesheet and markup pages to
  name, or as fallbacks for characters the overlay's own text font lacks (it has Latin script alone).
- `sl_gx_dl_result_string`: a display list decode's result described, as the disc and card formats' are.
- The package's `Tools` component, when sonarlib is built with its tools: `find_package(sonarlib COMPONENTS Tools)`
  adds the programs `sonar::sl-schema`, `sonar::sl-seam-audit`, `sonar::sl-disc`, `sonar::sl-card` and
  `sonar::sl-package` and the functions `sonar_add_schema` and `sonar_add_schema_check`, and `sonar::import` with
  `sonar/import.h` installs with them. A cross build takes the tools from a host install through
  `SONARLIB_HOST_TOOLS_DIR`. With sonarlib as a subdirectory, the tools have the same `sonar::` names.
- `--help` and `--version` for each of those tools.
- `sl_window_set_input_hook`: a port's hook sees each keyboard, mouse button and gamepad event before the
  fullscreen keys, the overlay and input, with the modifier keys held, and takes the presses it wants, for its own
  keys and gamepad chords. `sl_window_toggle_fullscreen` does what F11 does, and `SL_WINDOW_INIT_NO_FULLSCREEN_KEYS`
  in the new `sl_window_init_desc.flags` leaves F11 and Alt+Return to the overlay and input.
- `sl_fs_mount_backend` mounts a port's own `sl_mount_backend`, the calls of a mount whose files the port serves
  itself, such as an archive in its game's format, a disc image read through `sonar/fmt/disc/disc.h` or data in
  memory. It layers with the other mounts of its name.
- `sl_render_desc.max_pipelines`, `max_samplers` and `max_specializations`: the GPU sink's tables of pipelines,
  samplers and specialized shaders, fixed at 1024, 256 and 1024 before, are sized by the port. A pipeline list written
  with larger tables still reads; the sink keeps what fits.
- `sl_init_desc.app_id` names the program to the desktop by a reverse-domain ID, the Wayland app ID and X11 window
  class that match its windows to its desktop entry and icon; `app_name` and `port_version` now go to the platform
  too. `sl_window_set_icon` gives a window an icon from RGBA pixels. `SL_WINDOW_AT_POSITION` with
  `sl_window_desc.x` and `y` opens a window at a place on the desktop, `sl_window_set_position` moves it, and
  `sl_window_info.x` and `y` say where it is. `SL_WINDOW_MAXIMIZED` opens it maximized, and
  `sl_window_info.maximized` says whether it is.
- `sl_init_desc.log_dir` puts the log files and crash reports in a host directory of the port's, from `sl_init` on,
  and `log_files_kept` and `crash_reports_kept` set how many of each are kept. `sl_init_desc.crash_fn` adds the
  port's own lines to a crash report, through `sl_crash_info.write`.
- `sl_render_desc.frames_in_flight` sets how many presents to windows the GPU may be working on at once.
- `sl_audio_desc.audio_device` plays on a device chosen by name, and `sl_audio_get_device_name` lists them.
- A shared library: with `SONAR_BUILD_SHARED`, sonarlib builds as one shared library, `libsonar`, versioned
  `0.<minor>` before 1.0, which exports only the names the installed headers declare `SL_API`. Its install has it in
  place of the static libraries, under the same target names, the Dolphin SDK kit as a static library on it, and a
  pkg-config file, `sonarlib.pc`. The `shared` preset builds it. Tested on Linux only.
- `sonar::sonar`, the whole library as one target, static or shared.
- `abi/libsonar.exports`, the list of `libsonar`'s exported names, and the `abi_exports` test, which checks it against
  the library and the headers.
- `abi/libsonar-linux-x86_64.abi`, a record of `libsonar`'s binary interface, and the `abi_check` test, which compares
  each shared build against it with libabigail. While the version stays, it fails on anything but new functions, new
  enum values and fields appended to structs that may grow. The `abi_baseline` target records a new one.
- `SL_DEV_API`, which marks the functions of the `sonar/dev/` headers. `libsonar` does not export them.
- The user guides in `docs/`: getting started, porting a game, a guide for each area of the library, every video
  setting, the file formats, testing a port, building and packaging, and the architecture for contributors.
- The `docs` target, where Doxygen 1.10 or newer is installed: the guides and the API reference, read from the public
  headers, as HTML. The `api_docs` test runs it and fails on any warning, such as a public name without its comment
  or a link to a page that does not exist.
- The examples in `examples/`, whole programs on the stable API: `first`, the getting-started guide's program, in
  callback mode; `game_thread`, the same quad in game-thread mode; and `saves`, files and the save store with a
  section migration. Given a tick count, the two that draw run that many ticks in a virtual window and exit 1 when no
  frame was presented or the renderer reported a problem. The `gpu` preset runs them headless, the `dev` preset runs
  `saves`, and the `shared` preset builds all three on `libsonar`. The `guide_examples` test fails when a guide's code
  block marked as an example's differs from that example.

### Changed

- The `sonar/dev/` headers declare their functions with `SL_DEV_API` instead of `SL_API`, and the internal headers,
  which are not installed, with neither. `sl_dolphin_sdk_init`, `sl_dolphin_sdk_shutdown` and
  `sl_dolphin_sdk_set_dsp` no longer carry `SL_API`, since the Dolphin SDK kit is always a static library. Static
  builds do not change.
- `SL_GPU_BACKEND_AUTO` and `SL_GPU_BACKEND_GL` say what is built: AUTO is SDL_GPU, and GL is not built yet, so
  `sl_render_init` returns `SL_ERROR_UNSUPPORTED` for it.
- The README describes the library, its build and its use. The development notes and plans are no longer part of the
  repository.
- `sl_init` refuses headers of another major version, of another minor version before 1.0, or of a newer minor
  version from 1.0, with `SL_ERROR_VERSION_MISMATCH`. The check can no longer be skipped. Callers remove the
  `api_version` line from their `sl_init_desc`.
- `sl_replay_info.api_version` is now `library_version`, the `sl_get_version` of the library that recorded the
  replay. The recording format is unchanged.
- `sl-replay show` prints the recording library's version as `library 0.2.0`.
- The installed package's version file accepts only the same minor version before 1.0, and the same major version
  from 1.0, the rule `sl_init` applies.
- Headers are grouped by kind, and their include guards follow their paths. Callers change their includes:
  - base's C headers moved up from `sonar/base/` to `sonar/`, such as `sonar/base/endian.h` to `sonar/endian.h`;
  - `sonar/base/log.h` and core's `sonar/log.h` are one header, `sonar/log.h`;
  - the legacy headers moved from `sonar/legacy_<name>.h` to `sonar/legacy/<name>.h`;
  - the format modules' headers moved under `sonar/fmt/`: `sonar/gx/*.h` to `sonar/fmt/gx/`, `sonar/disc/disc.h` to
    `sonar/fmt/disc/disc.h` and `sonar/card/format.h` to `sonar/fmt/card/card.h`;
  - the kits' headers moved under `sonar/kit/`, such as `sonar/pad/pad.h` to `sonar/kit/pad/pad.h`, and a kit's main
    header is named after it: `sonar/card/memcard.h` is `sonar/kit/card/card.h`, `sonar/dolphin_os/os.h` is
    `sonar/kit/dolphin_os/dolphin_os.h` and `sonar/dolphin_sdk/sdk.h` is `sonar/kit/dolphin_sdk/dolphin_sdk.h`;
  - the save store moved from `sonar/fs.h` to its own header, `sonar/save.h`;
  - the test, measurement and porting tools' headers moved under `sonar/dev/`: `goldens.h`, `measure.h`,
    `render_capture.h`, `dump.h`, `state.h` and `gx_frontend.h` keep their names, and `sonar/gx/dff.h` is
    `sonar/dev/gx_dff.h`.
- `sonar/render.h` is split into `sonar/render/device.h`, `combiner.h`, `resources.h`, `frame.h` and `present.h`, and
  includes them all. It no longer includes `sonar/sonar.h`: a caller that uses `sl_init` includes it.
- `sl_input_desc.backend` is a pointer, `const sl_input_backend*`, copied by `sl_input_init`; NULL still means the
  window system's gamepads. `desc.backend.rumble = f` becomes a `sl_input_backend` of the caller's with
  `desc.backend = &backend`.
- `sl_save_write_desc.metadata` is a pointer, `const sl_save_metadata*`, copied by `sl_save_write`; NULL writes no
  metadata, as a zeroed one did. `desc.metadata.port_id = id` becomes a `sl_save_metadata` of the caller's with
  `desc.metadata = &metadata`.
- `sl_os_settings_get` returns `sl_result`: `SL_ERROR_INVALID_ARGUMENT` for a NULL output or one without its
  `struct_size`.
- `sl_render_desc.post` is a pointer, `const sl_post_desc*`, read during `sl_render_init`; NULL is the default chain,
  as a zeroed one was. `desc.post.upscale = u` becomes a `sl_post_desc` of the caller's with `desc.post = &post`.
  `max_models` moved up beside the other resource limits.
- `sl_render_get_stats` returns `sl_result`: `SL_ERROR_NOT_INITIALIZED` while the render module is stopped, with the
  counters zeroed as before, and `SL_ERROR_INVALID_ARGUMENT` for a NULL output or one without its `struct_size`.
- `sl_emu64_get_stats` and `sl_jsys_j2d_get_stats` return `sl_result`: `SL_ERROR_INVALID_ARGUMENT` for a NULL
  object, with the counters zeroed as before, and for a NULL output or one without its `struct_size`, which is left
  as it was.
- `sl_pad_init` fails with `SL_ERROR_INVALID_ARGUMENT` for a desc without its `struct_size`. The format and kit
  functions that report their own results refuse an unsized struct with theirs: `SL_CARD_INVALID_ARGUMENT`,
  `SL_DISC_INVALID_ARGUMENT`, `SL_GX_DL_INVALID_ARGUMENT`, and `SL_GX_COPY_NONE` from `sl_gx_copy_decode`, whose
  output must carry its `struct_size`.
- `sl_render_present` takes the alpha alone: `sl_render_present(alpha, NULL)` becomes `sl_render_present(alpha)`. The
  blended frame it resolves is the development call `sl_render_present_resolved` (`sonar/dev/render.h`).
- `sl_frame_label` moved from `sonar/dev/render_capture.h` to `sonar/render/frame.h`.
- `sl_render_read_pixels`, `sl_window_read_pixels` and `sl_render_read_motion` take the buffer's size in bytes
  before `row_bytes`, and refuse a buffer smaller than the pixels with `SL_ERROR_INVALID_ARGUMENT`:
  `sl_render_read_pixels(out, 0)` becomes `sl_render_read_pixels(out, size, 0)`.
- Renamed, with no old names kept: `sl_xform_forget` to `sl_owner_forget`, `sl_render_widening` to
  `sl_render_get_widening`, `sl_texture_pack_generation` to `sl_texture_get_pack_generation`,
  `sl_texture_names_generation` to `sl_texture_get_names_generation`, `sl_material_cache_frame` to
  `sl_material_cache_advance`, `sl_view_wide_anchor` to `sl_view_default_anchor` and `sl_camera_cut` to
  `sl_view_snap`.
- Getters and predicates are named `get_` and `is_`, with no old names kept: `sl_clock_rate` and
  `sl_clock_video_rate` to `sl_clock_get_rate` and `sl_clock_get_video_rate`, `sl_settings_choice_name` and
  `sl_settings_choice_label` to `sl_settings_get_choice_name` and `sl_settings_get_choice_label`,
  `sl_input_device_port` to `sl_input_device_get_port`, `sl_input_port_bindings` to `sl_input_port_get_bindings`,
  `sl_input_port_rumble_strength` to `sl_input_port_get_rumble_strength`, `sl_input_port_connected` to
  `sl_input_port_is_connected`, `sl_input_replay_active` to `sl_input_replay_is_active`, `sl_audio_output_gain` to
  `sl_audio_get_output_gain`, `sl_os_ticks` to `sl_os_get_ticks`, `sl_os_irq_active` to `sl_os_is_irq_active`,
  `sl_log_enabled` to `sl_log_is_enabled` and `sl_mem_host_scope` to `sl_mem_is_in_host_scope`. `sl_log_console`
  is `sl_log_set_console` and `sl_ui_write_section_end` is `sl_ui_write_section_close`.
- `sl_input_port_stick` and `sl_input_port_trigger` are `sl_input_port_get_stick` and `sl_input_port_get_trigger`,
  beside `sl_input_port_set_stick` and `sl_input_port_set_trigger`, and `sl_input_stick_settings` and
  `sl_input_trigger_settings` start with `struct_size`, the stick's without its `reserved` byte. A port's settings
  last, whatever devices join or leave, until input stops.
- In the `sonar/dev/` headers: `sl_state_hash` is `sl_state_get_hash`, `sl_state_listener` is `sl_state_listen_fn`,
  `sl_dump_pending` is `sl_dump_get_pending`, `sl_capture_free` is `sl_capture_destroy`, `SL_CAPTURE_COUNT` is
  `SL_CAPTURE_COUNTS_DIFFER`, and `sl_golden_key` and `sl_golden_rect` are `sl_goldens_key` and `sl_goldens_rect`.
- Names carry their module's prefix, with no old names kept:
  - input: the GameCube pad's `SL_GC_*` buttons, bits, sticks, triggers and axes are `SL_INPUT_GC_*`;
  - audio: `sl_sample_format` is `sl_voice_format`, and `SL_SAMPLE_DSP_ADPCM`, `PCM16_BE`, `PCM16_LE`, `PCM8` and
    `FILL` are `SL_VOICE_FORMAT_*`; in `sonar/adpcm.h`, `sl_dsp_adpcm_*` and `SL_DSP_ADPCM_*` are `sl_adpcm_dsp_*` and
    `SL_ADPCM_DSP_*`, and `sl_stream_adpcm_*` and `SL_STREAM_ADPCM_*` are `sl_adpcm_stream_*` and
    `SL_ADPCM_STREAM_*`;
  - file system: `SL_OPEN_WRITE` is `SL_FS_OPEN_WRITE`, `sl_user_dir` is `sl_user_dir_kind`, `sl_read` is
    `sl_read_request` and `sl_read_callback` is `sl_read_request_fn`;
  - log: `SL_DEBUGLOG` is `SL_DEBUG`, a name the build check no longer uses, and `SL_CRASH_REPORTS_KEPT` is
    `SL_LOG_CRASH_REPORTS_KEPT`;
  - hash: `sl_hash64` is `sl_hash_xxh3` and `sl_xxh64` is `sl_hash_xxh64`;
  - window: `sl_pacing` is `sl_window_pacing`, its `SL_PACING_*` values `SL_WINDOW_PACING_*`, and `sl_frame_record`
    is `sl_window_frame_record`;
  - render: `sl_compare` is `sl_alpha_compare` and its `SL_COMPARE_*` values `SL_ALPHA_COMPARE_*`; `SL_XF_LERP` and
    `SL_XF_SNAP` are `SL_XFORM_LERP` and `SL_XFORM_SNAP`; `SL_SECTION_SKIP` and `SL_SECTION_ORDER_INDEPENDENT` are
    `SL_INSTANCE_SECTION_*`; and the copy flags `SL_COPY_HALF`, `DEPTH`, `INTENSITY`, `NO_ALPHA`, `CLAMP_TOP`,
    `CLAMP_BOTTOM`, `FILTER`, `CLEAR_COLOR` and `CLEAR_DEPTH` are `SL_COPY_FLAG_*`, apart from the `SL_COPY_*`
    formats;
  - legacy: `SL_EA` is `SL_PS_EA`, and the helpers `sl_fp_fcti_`, `sl_ps_quant_scale_`, `sl_ps_gqr_scale_`,
    `sl_ps_load_int_`, `sl_ps_store_int_`, `sl_ps_sign_op_` and `sl_legacy___fpclassifyf` and `d` are
    `sl_fp_detail_fcti`, `sl_ps_detail_*` and `sl_legacy_fpclassifyf` and `d`.
- Length limits name what they count: a `_SIZE` counts the terminating NUL and a `_MAX_LEN` does not. Their values
  are unchanged. `SL_FS_MAX_PATH` is `SL_FS_PATH_SIZE`, `SL_SETTINGS_MAX_KEY` is `SL_SETTINGS_KEY_SIZE`,
  `SL_DISPLAY_NAME_MAX` is `SL_DISPLAY_NAME_SIZE`, `SL_UI_MAX_TITLE` and `SL_UI_MAX_NOTE` are `SL_UI_TITLE_SIZE` and
  `SL_UI_NOTE_SIZE`, and `SL_CARD_GCI_NAME_MAX` is `SL_CARD_GCI_NAME_SIZE`; `SL_SETTINGS_MAX_LABEL` is
  `SL_SETTINGS_LABEL_MAX_LEN`, `SL_UI_MAX_WRITER_ID`, `VALUE` and `TEXT` are `SL_UI_WRITER_*_MAX_LEN`,
  `SL_UI_MAX_STYLESHEET` is `SL_UI_STYLESHEET_MAX_LEN`, `SL_SAVE_MAX_NAME` and `SL_SAVE_MAX_SECTION` are
  `SL_SAVE_NAME_MAX_LEN` and `SL_SAVE_SECTION_MAX_LEN`, `SL_MEMCARD_CARD_NAME_MAX` is `SL_MEMCARD_CARD_NAME_MAX_LEN`
  and `SL_CARD_NAME_MAX` is `SL_CARD_NAME_MAX_LEN`.
- `sl_emu64_part` is an exported function rather than an inline one.
- `sl_memcard_result_string` moved from `sonar/kit/card/store.h` to `sonar/kit/card/card.h`, beside the results it
  describes. `store.h` includes `card.h`, so its callers change nothing.
- Callbacks take their `user` pointer first: `sl_os_alarm_fn` is `(void* user, sl_os_alarm alarm)`, and in
  `sonar/dev/state.h` `sl_state_hash_fn` is `(void* user, sl_state_hasher* hasher)` and `sl_state_listen_fn` is
  `(void* user, uint64_t tick, uint64_t hash)`. Callers swap their callbacks' parameters.
- `sl_read_request_fn` is `(void* user, const sl_read_result* result)`, and `sl_read_result` no longer has a `user`
  field: callers take the request's `user` from the new first parameter.
- `sl_save_list`, `sl_memcard_store_cards` and `sl_memcard_store_files` take named callback types,
  `sl_save_list_fn`, `sl_memcard_store_cards_fn` and `sl_memcard_store_files_fn`, of the same signatures as before.
- `sl_clock_alpha` returns a `float`, and `sl_loop_desc.present` takes its alpha as a `float`, the type
  `sl_render_present` takes. Callers change their present callback's `double alpha` to `float alpha`.
- `sl_window_frame_records` returns how many records the window holds, which may be more than `capacity`, and a
  NULL `out` asks for that count alone. Callers that took the return as the count written take the smaller of it
  and `capacity`.
- `sl_ui_frame` takes the size of `sl_ui_frame_desc.window` when `width` and `height` are 0, and its pixel density
  when `framebuffer_scale` is 0 or less. A port that copied them from `sl_window_get_info` may leave them 0.
  `sonar/ui.h` no longer includes `sonar/render.h`.
- `sl_input_record_status` is `sl_input_record_get_state`, which returns an `sl_input_record_state`:
  `SL_INPUT_RECORD_NONE`, `RECORDING`, `ENDING`, `DONE` or `FAILED`, where it returned `SL_ERROR_NOT_FOUND` (and
  `SL_ERROR_NOT_INITIALIZED`), `SL_ERROR_BUSY`, `SL_OK` and `SL_ERROR_IO`.
- `sl_log_add_sink(fn, user, &sink)` returns an `sl_result` and writes an `sl_log_sink` handle, which
  `sl_log_remove_sink` takes, where it returned a table index: `SL_ERROR_BUSY` when the table is full,
  `SL_ERROR_INVALID_ARGUMENT` for a NULL `fn` or `out`. Removing a handle twice, or after the slot was reused, does
  nothing.
- Flags in structs are `int32_t`, nonzero for yes: `sl_window_info.focused`, `minimized`, `close_requested` and
  `present_wait` (were `uint8_t`), `sl_file_info.is_directory` (was `uint32_t`), and `sl_setting_info.pending` and
  `overridden` and `sl_input_replay_info.has_program`, `has_calendar` and `has_saves` (were `int`).
- The memory card kit's calls return an `sl_memcard_result`, `sl_memcard_callback` takes its result as one, and
  `sl_memcard_result_string` takes one; the values are unchanged, so C callers change nothing and C++ callers that
  kept results in an `int32_t` may keep them there.
- `sl_memcard_get_card(slot, name, capacity)` takes its buffer's size and refuses one smaller than
  `SL_MEMCARD_CARD_NAME_MAX_LEN + 1` with `SL_MEMCARD_FATAL_ERROR`: callers add `sizeof name`.
- `sl_emu64_create` and `sl_jsys_j2d_create` take a desc: `sl_emu64_create(flags)` becomes `sl_emu64_create(&desc)`
  with `sl_emu64_desc.flags`, and a NULL desc takes the defaults; `sl_jsys_j2d_create(width, height, output)` becomes
  `sl_jsys_j2d_create(&desc)` with an `sl_jsys_j2d_desc` of `frame_width`, `frame_height` and `output`.
- `sl_jaudio_ibnk_layout`, `sl_jaudio_wsys_layout` and `sl_jaudio_nas_rom_layout` take their desc as `const`.
- `SL_TEV_COMP_A8_GT` and `SL_TEV_COMP_A8_EQ` are `sl_combiner_op` enumerators, not macros; their values are
  unchanged.
- `sonar/legacy/libm.h` defines `__LITTLE_ENDIAN` only in the math library's own units (`SONAR_LEGACY_LIBM_UNIT`),
  not in every unit that includes it.
- `sonar/kit/pad/pad.h` no longer includes `<assert.h>` and `<stddef.h>`, and its compile-time checks of
  `sl_pad_status`'s layout moved into the kit's tests, so it no longer needs C11's `static_assert` from includers.
- On Windows, a shared build marks exports with `__attribute__((dllexport))` under GCC and Clang, so game units that
  include `sonar/legacy/compiler.h`, which redefines `__declspec`, still import correctly.
- `sl_card_image` is opaque, like `sl_disc`: `sl_card_image_open(data, size, &image)` takes an `sl_card_image**`,
  allocates the opened image and sets it to NULL on failure, `sl_card_image_close` frees it, and
  `sl_card_image_get_info` returns its `sl_card_image_info`. Callers keep a pointer, read `image.info.x` as
  `sl_card_image_get_info(image)->x`, pass `image` where they passed `&image`, and close it.
- `sl_disc_info` no longer holds the system areas, and it may gain fields at its end: callers read it through the
  pointer the disc gives and do not copy it. `info->system[area]` becomes `sl_disc_get_system(disc, area, &range)`,
  which returns `SL_DISC_NOT_FOUND` after the last area the library knows.
- `sonar/config.h` states the rule for structs without `struct_size` once: they keep their layout until the next
  major version, apart from structs the library owns and gives out by const pointer, `sl_log_record` and
  `sl_disc_info`, which may gain fields at their end.
- `sonar_add_symbol_manifest` is in `cmake/SonarDevTools.cmake`, since its tools are development tools, which the
  package does not install. A port that adds sonarlib as a subdirectory has it as before.
- The public headers' comments are Doxygen comments, and every public name has one: what it does, what its
  arguments mean, each error it returns and which threads may call it.
- `sl_window_settings_bind`'s list of the video settings and how the picture follows them is the Video settings
  guide, `docs/video-settings.md`, and the README's build and packaging details are `docs/building.md`.
- The general shader, which runs any material's stages at every pixel, is documented as what it is: an interpreter
  against the library's design, a temporary fallback planned for removal with `sonar.video.specialized_shaders`,
  `sl_render_set_specialized_shaders` and its counts. The setting's help in the overlay says so.
- An `sl_view`, `sl_xform` or `sl_light` names its frame as well as its place in it. A frame refuses one from an
  earlier frame as a problem, where it took whatever of its own had that number. Their ids no longer count from 1:
  callers treat them as opaque. `sl_resolved_frame` still holds the numbers in the frame, and `sl_frame_number` in
  `sonar/dev/render.h` reads one from a handle. `max_views`, `max_xforms` and `max_lights` above 1048575 are taken
  as 1048575.
- `tick30`, the frame-rate sweep's and the state dumps' program, is a test program in `tests/synthetic/tick30`, built
  with the synthetic tests, where it was the only example.

### Removed

- `sl_init_desc.api_version`, `SL_API_VERSION`, `SL_API_VERSION_MAJOR`, `SL_API_VERSION_MINOR` and `sl_api_version`.
  `sonar/version.h` and `sl_get_version` replace them.
- The GX front end is no longer installed. Only sonarlib's own tests use it.
- base's C++ headers and its internal C headers (`sonar/base/`) are no longer installed; they were never part of the
  API.
- The `sonar/dev/` headers are not installed.
- The render module's controls for tests, measurements and hosts without a window moved to `sonar/dev/render.h`,
  outside the stable API: `sl_render_set_samples`, `specialized_shaders`, `exact_materials`, `texture_packs`,
  `mipmaps`, `anisotropy`, `lod_bias`, `bloom`, `ambient_occlusion`, `lighting`, `shadows`, `shader_wait`, `scale`,
  `draw_scale`, `dynamic_resolution`, `aspect`, `ui_scale`, `post` and `hidden_classes`, `sl_render_get_samples`,
  `sl_render_read_motion`, `sl_render_wait_gpu`, `sl_resolved_frame` with its causes, and the flags
  `SL_RENDER_MOTION_VECTORS` and `SL_RENDER_CAPTURE_FRAMES`. A port sets what they set through a window's
  `sonar.video.*` settings (`sl_window_settings_bind`, `sonar/window.h`).
- Moved to headers under `sonar/dev/`, outside the stable API: `sl_window_read_pixels` to `sonar/dev/window.h`; the
  device scripts, `sl_input_script_load` with `sl_input_script_desc` and `sl_input_script_error`, to
  `sonar/dev/input_script.h`, where `sl_input_script_loaded` is now `sl_input_script_is_loaded`;
  `sl_audio_get_mix_stats` and `sl_audio_mix_stats` to `sonar/dev/audio.h`; the allocation counters, `sl_mem_stats`,
  `sl_mem_thread_allocations`, `sl_mem_thread_reset` and `sl_alloc_stats`, to `sonar/dev/alloc.h`; and the arena
  directory a state dump reads, `sl_mem_arena_directory` with its types and macros, to `sonar/dev/mem.h`.
- `sonar/config.h` keeps only what the headers use: `SL_EXTERN_C_BEGIN` and `SL_EXTERN_C_END`, `SL_API`,
  `SL_DEPRECATED`, `SL_PRINTF_LIKE` and `SL_ALIGNAS`. The compiler and platform macros `SL_COMPILER_*` and
  `SL_PLATFORM_*`, the build check `SL_DEBUG`, `SL_ASSERT`, `SL_ASSERT_FAIL` and `sl_assert_failed` are internal, and
  `SL_FORCE_INLINE`, `SL_NOINLINE` and `SL_UNREACHABLE` are gone. Callers test the compiler's own macros, such as
  `_WIN32` and `_MSC_VER`.
- Made internal, since only the library and its tests call them: `sl_os_hold_begin` and `sl_os_hold_end`,
  `sl_fs_dispatch`, `sl_mem_set_allocator` (a program installs its allocator through `sl_init_desc.allocator`),
  `sl_muldiv_u64`, `SL_UI_MAX_SAVES` and `SL_UI_MAX_HEAPS`.
- The emu64 kit's `sonar/kit/emu64/material.h` and `sonar/kit/emu64/texture.h`, with their functions, types and
  `SL_EMU64_*` macros, are internal to the kit. A port drives emu64 through `sonar/kit/emu64/emu64.h` alone.
- `sl_ui_frame_desc.resolved`. The overlay reads the snap counts from the render module's latest present.
- Three input functions that nothing called or tested: `sl_input_device_set_port`, `sl_input_port_set_profile` and
  `sl_input_port_set_rumble_strength`. The rumble strength is set through `sl_input_settings_bind`.
- `SL_CARD_RESULT_COUNT`, `SL_DISC_RESULT_COUNT` and `SL_DISC_SYSTEM_COUNT`, which a later version's values would
  have changed. A loop over the system areas calls `sl_disc_get_system` until it returns `SL_DISC_NOT_FOUND`.

### Fixed

- `sl_memcard_init` and `sl_jaudio_dsp_init` document every error they return, and `sonar/fmt/card/card.h` no longer
  says that nothing in it allocates: `sl_card_image_open` does.
- With specialized shaders off, `sonar.video.shadows` no longer hides blob shadows, and added lights no longer collect
  the lights draws give: the general shader draws neither shadows nor added lights, so both wait for specialized
  shaders. A renderer started after the GPU sink stops no longer finds blob shadows hidden.
- A material cache makes one material, not several, for descriptions that differ only in what their draws ignore: a
  combiner's alpha test compares, references and op with the test off, its depth format without a depth texture, its
  constant alpha's value without a constant alpha, `SL_MATERIAL_UNLIT` and flag bits that name no flag.
