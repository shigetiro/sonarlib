# Video settings

The library's video settings are the `sonar.video.*` settings: the window's mode and frame pacing, and the picture's
size, quality and enhancements. A port binds its main window to them with one call. From then on the settings file
keeps them, the overlay shows them on its video page, the command line may override them, and the GPU sink follows
them at each present. This page lists every setting, says what it does and what it costs, and explains how the
picture follows the window. [Settings and the overlay](settings-and-overlay.md) covers settings in general, and
[Rendering](rendering.md) the GPU sink.

## Binding a window

```c
sl_window_desc desc = {SL_SIZE(sl_window_desc)};
desc.title = "My port";
sl_window window = sl_window_create(&desc);
if (window.id)
    (void)sl_window_settings_bind(window);
```

The first call to `sl_window_settings_bind` registers the settings below. Their defaults come from the window: its
mode as the platform reports it, its pacing, and its limiter's rate rounded to whole Hz. A value the settings file
(`config:settings.toml`) or the command line (`sl_settings_override`) holds for a setting is adopted at its
registration. The call then applies the mode, the pacing, the frame limit and interpolation to the window at once.

Each call binds the given window and unbinds the one bound before: one window at a time follows the settings. A
window destroyed while bound is unbound, and so is any window when the window system stops. The settings stay
registered until `sl_shutdown`. A window that is not bound interpolates.

### A port's own defaults

The bind registers only the settings that are not registered yet. A port that wants another default, range or list
of choices registers that setting itself with `sl_settings_register` before it binds, under the same key, and the bind
keeps it as the port registered it:

- The choice settings `sonar.video.antialiasing`, `upscale`, `sharpen`, `msaa`, `anisotropy`, `bloom` and `shadows`
  are read by their choices' names, so a port may list fewer choices, in another order or with another default. A
  name the library does not know is read as off, and as bilinear for `sonar.video.upscale`.
- A number outside the library's range is held to the nearest end of it: the UI scale to 50 to 150, the LOD bias to
  -200 to 200, the sharpness to 1 to 100 and supersampling to 1 to 4.

For example, a port that wants multisampling on by default registers `sonar.video.msaa` with the default `4x` before
the bind.

### Settings the GPU cannot honor

When the render module starts and stops, and at the bind, the settings that the GPU sink cannot honor on this device
are marked unavailable (`sl_settings_set_available`). The overlay shows them disabled, with the reason:

| Settings | Unavailable when |
|---|---|
| `specialized_shaders`, `exact_materials`, `smooth_text`, `smooth_cutouts`, `pixel_lighting`, `made_normals`, `added_lights` | The backend or device cannot run native shaders (SPIR-V). |
| `shadows` | The device has no native shaders or cannot draw shadow maps. |
| `msaa` | The device draws one sample a pixel. |
| `antialiasing`, `upscale`, `sharpen`, `sharpness` | The backend cannot run the post chain. |
| `bloom`, `ambient_occlusion` | The backend cannot draw the effects, or for ambient occlusion read the depth it needs. |
| `dynamic_resolution` | The backend cannot time its frames beside its submits. |

One choice can be unavailable while its setting is not (`sl_settings_set_choice_available`): the overlay shows it
dimmed in its list, with the reason as its note (`sl_settings_get_choice_note`). `shadows`'s `rays` is so when the
running sink cannot make the scene of rays (`SL_RENDER_FEATURE_RAYS`): its note says that this build or GPU has no
ray queries, and that medium shadow maps are drawn instead. A stored `rays` stays stored.

With the null sink every setting is available, since nothing is drawn.

### What the settings never change

None of the picture's settings changes what the game simulates: they change what is shown and how it is drawn. A
recording holds none of them, and a replay may set them as it likes.

## When changes apply

Every setting on this page but the preset applies at the start of the next presented frame
(`SL_SETTING_APPLY_FRAME`), together with every other change made since, as one change. The window takes its mode,
pacing and interpolation at `sl_window_frame_begin`. The GPU sink takes the rest at the next `sl_render_present`, so a
resize, a move to a display of another pixel density, a switch to fullscreen and a change of settings all show from
the frame after they happen.

Where a change needs other shaders (specialized shaders, exact materials or the lighting), the frame that applies it
is drawn by the general shader, and the next waits for the new native pipelines or draws by them. Pipelines made for
either choice stay made, so switching back is quick.

## Costs

The overlay shows each setting's cost to the GPU, measured on a scene against the same scene with the setting off, as a
share of the frame's GPU time (`sl_setting_cost`):

| Cost | Added GPU time |
|---|---|
| Free | Under 10% |
| Light | 10% to 30% |
| Moderate | 30% to 100% |
| Heavy | 100% and over: the frame's GPU time at least doubles |
| Saves | Lowers the GPU's time |

A choice setting's cost is per choice. The tables below give each setting's cost at its heaviest value; "none" means
the overlay shows no cost for it.

## The window

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.mode` | Window mode | `windowed`, `borderless`, `exclusive` | the window's mode | none |
| `sonar.video.pacing` | Frame pacing | `vsync`, `mailbox`, `immediate`, `limiter` | the window's pacing | none |
| `sonar.video.frame_limit` | Frame limit | 0 to 1000 Hz; 0 shows as "Display" | the limiter's rate | none |
| `sonar.video.interpolation` | Frame interpolation | on, off | on | none |
| `sonar.video.present_delay` | Presentation delay | on, off | on | none |
| `sonar.video.smooth_motion` | Smooth motion | on, off | on | none |

- `sonar.video.mode` is `sl_window_mode`: a window, a borderless window over the whole display, or exclusive
  fullscreen. It applies to the display the window is on. A mode the window cannot take, because the platform refuses
  it or the window is virtual, is logged once and the window keeps its own mode. The setting keeps the choice, so the
  next run tries it again.
- `sonar.video.pacing` is `sl_window_pacing`: how presents wait for the display. See
  [Ticks, frames and interpolation](time-and-frames.md).
- `sonar.video.frame_limit` is the limiter's rate while the pacing is `limiter`. 0 follows the display's refresh rate.
- `sonar.video.interpolation` blends the game's last two frames at each present, so the picture moves smoothly at any
  frame rate. Off, each frame the game drew is presented once, at alpha 1: `sl_window_frame_begin` first waits until a
  frame newer than the last one presented is submitted. The wait ends sooner when a tick ends without a frame, as in a
  load, and after 100 ms at most.
- `sonar.video.present_delay` works while frames blend, on a presenter that is not the tick thread. The game's frame
  for a tick is submitted some time after the tick begins. A present in that time has no frame to blend towards, so
  it holds the latest frame, and the picture stops for a moment. On, the window shows the game a little late instead,
  by the time the latest frames took, up to a quarter of a tick (8 ms at 30 ticks a second). Each present then finds
  its frames. It shows only frames the game made, blended as before. Off, the window shows the game as soon as it can,
  with those short stops. See [Ticks, frames and interpolation](time-and-frames.md).
- `sonar.video.smooth_motion` works while frames blend. A looping motion, such as a gate's beams or a light's pulse,
  starts over between two of the game's frames, and blending the two would play it backward. Off, the new frame's
  pose is held for the whole pair, a small hitch at each loop. On, the motion goes on at the rate of the frame before
  up to its loop's last pose, then comes in from its start. A motion at a steady rate moves as the game would draw it
  at the presents' times. A port marks the motions with `sl_xform_set_phase`. On, too, the 2D a kit pairs from tick to
  tick, a menu's windows, the HUD, a chat balloon, moves, fades and opens between the ticks and follows the 3D it is
  placed on; off, it steps at each tick as the game drew it ([2D](time-and-frames.md#2d)).
  `sl_render_set_smooth_motion` sets it for a renderer that follows no window.

## Picture size and shape

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.widescreen` | Widescreen | on, off | on | free |
| `sonar.video.render_scale` | Render scale | 0 to 16 ×; 0 shows as "Window" | 0 | heavy |
| `sonar.video.dynamic_resolution` | Dynamic resolution | on, off | off | saves |
| `sonar.video.supersampling` | Supersampling | 1 to 4 × | 1 | heavy |
| `sonar.video.ui_scale` | UI scale | 50% to 150% | 100% | none |

- `sonar.video.widescreen` widens the game's 3D to the window's shape. Off keeps the logical size's shape, the
  console's 4:3, with bars at the sides of a wider window.
- `sonar.video.render_scale` is the resolution the game is drawn at, as a multiple of the console's: 1 is the
  console's resolution. 0 follows the window's size.
- `sonar.video.dynamic_resolution` lowers the resolution while the GPU cannot keep up with the window's frame rate,
  and raises it back as it can, never above the render scale.
- `sonar.video.supersampling` draws the game at this many times the window's resolution a side and averages it down.
  1 is off.
- `sonar.video.ui_scale` is the size of the game's 2D (its menus, text and HUD) in percent of the game's own.
  Above 100 only the HUD in the display's corners grows; menus and text in the middle and at the edges stay at the
  game's size.

[How the picture follows the window](#how-the-picture-follows-the-window) gives the details of each.

## Edges and the post chain

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.msaa` | Multisampling | `off`, `2x`, `4x`, `8x` | `off` | heavy |
| `sonar.video.smooth_cutouts` | Smooth cutouts | on, off | on | light |
| `sonar.video.antialiasing` | Anti-aliasing | `off`, `smaa`, `smaa_ultra` | `off` | heavy |
| `sonar.video.upscale` | Scaling filter | `bilinear`, `point`, `sharp_bilinear`, `area`, `bicubic`, `fsr1` | `bilinear` | moderate |
| `sonar.video.sharpen` | Sharpening | `off`, `rcas` | `off` | moderate |
| `sonar.video.sharpness` | Sharpness | 1% to 100% | 87% | free |

- `sonar.video.msaa` draws the main target with that many samples a pixel, which smooths the edges of shapes as they
  are drawn. Every choice but off is heavy.
- `sonar.video.smooth_cutouts` smooths the edges a texture cuts inside a shape, as of leaves, fences and grates, which
  multisampling alone leaves a pixel hard: the game keeps or drops each pixel of such a draw whole, by its alpha. On,
  a pixel on the cut's edge is written to the share of its samples that the edge covers. It acts only while
  multisampling is on, and on opaque materials whose alpha test keeps what is over a threshold, drawn by the native
  shaders; blended draws, draws with early depth, particles and shadow casters are tested as before. Off, or with
  multisampling off, no shader and no pipeline changes. It is light: two derivatives and a few instructions on those
  draws. The edge is an estimate from the alpha's slope at the pixel, so where the slope changes within a pixel, as
  beside a texel read by the nearest, the band is a little wider or narrower than the true edge.
- `sonar.video.antialiasing` smooths edges after the frame is drawn, at the target's own resolution: SMAA 1x at its
  high preset, or at its ultra preset, which finds edges of half the contrast. Both are heavy.
- `sonar.video.upscale` is the filter that scales the frame to the window (`sl_upscale`). Bilinear, point and sharp
  bilinear are free; area, bicubic and FSR 1 are moderate.

  | Choice | What it does |
  |---|---|
  | `bilinear` | Linear filtering. |
  | `point` | Each window pixel takes the target pixel under its center. |
  | `sharp_bilinear` | Point scaling to the largest whole multiple that fits, then linear: square pixels with soft edges. |
  | `area` | Each window pixel is the average of the target pixels it covers: for a target larger than the window. |
  | `bicubic` | Catmull-Rom filtering. |
  | `fsr1` | AMD FidelityFX Super Resolution 1's edge-adaptive upsampling; area where the window shows the target smaller. |

- `sonar.video.sharpen` sharpens the frame after it is scaled. `rcas` is FSR 1's robust contrast-adaptive sharpening.
- `sonar.video.sharpness` is the sharpening's strength. The default, 87%, is the nearest percent to FSR 1's own
  default.

The four post settings make the GPU sink's post chain (`sl_post_desc`), which runs in that order: antialiasing,
scaling, sharpening. The chain is the sink's, not a window's: every window that shows the main target shows it through
the chain the bound window's settings give.

## Shaders and textures

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.specialized_shaders` | Specialized shaders | on, off | on | saves |
| `sonar.video.exact_materials` | Exact materials | on, off | off | light |
| `sonar.video.texture_packs` | Texture packs | on, off | off | free |
| `sonar.video.mipmaps` | Generated mipmaps | on, off | off | free |
| `sonar.video.anisotropy` | Anisotropic filtering | `off`, `2x`, `4x`, `8x`, `16x` | `off` | free |
| `sonar.video.lod_bias` | LOD bias | -200 to 200 hundredths of a level | 0 | free |
| `sonar.video.smooth_text` | Smooth text | on, off | off | light |

- `sonar.video.specialized_shaders` draws each GX material with shaders of its own, which do that material's work
  alone, compiled in the background. Off draws every material with one general shader, which runs the material's
  stages at every pixel and costs the GPU more; the picture is the same. The general shader also draws a material
  until its own shaders are made, and every material on a device that cannot run them. The general shader is an
  interpreter, which goes against the library's design: a temporary fallback, planned for removal together with this
  setting once the material compiler writes shaders for every backend. Do not rely on it.
- `sonar.video.exact_materials` computes each material's colors, fog and alpha test in GX's 8-bit steps, as the
  console does: the general shader's picture, byte for byte. Off, the native shaders compute in floats, which costs the
  GPU less and differs from the original by a level or two.
- `sonar.video.texture_packs` replaces the game's textures with those of Dolphin texture packs, where a pack holds
  them, drawn at the pack textures' sizes. Packs are found in `user:textures` by the game's ID
  (`sl_init_desc.game_id`), as Dolphin finds them: the folder named by the ID or by its first three characters, and
  each folder that holds a marker file named by the ID, its first three characters, or `all`, with `.txt` after it.
  The textures are `.png` and `.dds` files named as Dolphin names them. Only textures the game makes through the GX
  format's texture cache are replaced. With no game ID no pack is used.
- `sonar.video.mipmaps` gives each texture made with one level, the game's or a pack's, the rest of its levels, made
  by the GPU or when a pack's file loads. Far and slanted surfaces then shimmer less, and the GPU reads less. A
  frame costs no more with it on, but video memory does: an uncompressed texture's levels take a third of its bytes
  more. Turned on in play, it gives every texture already made its levels in the next frame, a cost that frame
  alone pays; the textures the game makes later get theirs at most 8 MiB a frame. A block-compressed texture of the
  game's, as a GameCube's CMPR, has its levels held uncompressed beside it, since no device draws into a compressed
  one: 8 times a BC1 texture's bytes, or 4 times a BC2, BC3 or BC7 one's, and a third more. Their first level is the
  device's decoding of the texture, rounded to 8 bits a channel. A device whose blit reads no compressed texture
  leaves those as they are. With the setting off none of this is made or held.
- `sonar.video.anisotropy` is the anisotropic filtering of every sampler with a linear filter: it keeps textures sharp
  on surfaces seen at a slant.
- `sonar.video.lod_bias` is added to each texture's own LOD bias, in hundredths of a level: below 0 sharper, above 0
  softer.
- `sonar.video.smooth_text` draws text, the draws a kit marks `SL_DRAW_TEXT`, from a Catmull-Rom cubic of the 4 by 4
  texels around each read of its font's page, where the console blends the nearest four: glyphs drawn larger than
  their page keep sharper edges. Only the native shaders smooth it, so a text draw is drawn as before by the general
  shader, while its own pipeline is made, and where a texture pack's replacement stands in for its page. A material's
  indirect lookups are read as before. Its cost is sixteen texture reads for each one, on text draws alone; the band
  is an estimate, not measured.

## Effects and lighting

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.bloom` | Bloom | `off`, `faint`, `subtle`, `strong` | `off` | heavy |
| `sonar.video.ambient_occlusion` | Ambient occlusion | on, off | off | heavy |
| `sonar.video.pixel_lighting` | Per-pixel lighting | on, off | off | moderate |
| `sonar.video.made_normals` | Made normals | on, off | off | free |
| `sonar.video.added_lights` | Added lights | on, off | off | moderate |
| `sonar.video.shadows` | Shadows | `off`, `low`, `medium`, `high`, `rays` | `off` | heavy |
| `sonar.video.reflections` | Reflections | `off`, `planar`, `screen` | `off` | planar heavy, screen moderate |

- `sonar.video.bloom` makes the scene's brightest parts, those near white, glow into what is around them, by that
  strength. The rest of the picture keeps its brightness.
- `sonar.video.ambient_occlusion` darkens the scene's corners and creases and the ground under things, where less
  light would reach.
- `sonar.video.pixel_lighting` lights each pixel by the game's own lights, where the console lights each vertex and
  blends between them: smoother highlights and spots.
- `sonar.video.made_normals` gives each shape the game makes without normals ones made from its triangles, for
  per-pixel lighting to light it by. They are made with each shape, on or off, so turning it on lights the shapes
  already made too.
- `sonar.video.added_lights` makes what gives light in the game, a lamp the map places, a fire, a spell or a blast,
  light the walls, floors and characters around it, in linear light as a real light would, from what the game draws
  and the lights it sets ([Rendering](rendering.md#lighting-and-shadows)). A map's lamp adds less to the surfaces whose
  colors hold its light already. A world whose shade is painted into its colors and whose shapes have no normals, as
  many a game's maps, is lit by them only while made normals are on.
- `sonar.video.shadows` makes things cast shadows from the key light, the sun or the brightest far light, onto
  themselves and what is under them, in place of the game's round shadows. Each level is sharper and reaches farther:
  low draws 2 cascades of 1024 by 1024 texels, medium 3 of 2048, and high 4 of 4096. Characters always cast. The
  world casts where the game lights it; a world whose shade is painted into its colors receives shadows but casts
  none, unless the port marks what should ([Rendering](rendering.md#lighting-and-shadows)). `rays` draws no maps but
  traces each shadow toward the light, sharp where a caster meets the ground and softer the farther it falls, at any
  distance, on a GPU with ray queries and a library built with `SONAR_SDL3_RAYS`; on a GPU without them, shadows
  are medium.
- `sonar.video.reflections` makes water and glossy floors and walls reflect the scene, each as strongly as its own
  material and paint give. `screen` reflects what is on the screen, the cheaper; `planar` also mirrors the whole world
  in the largest such surface in view, so it shows what is off the screen too, at the cost of drawing the world twice
  ([Rendering](rendering.md#reflections)).

How strong the effects are, and which of a game's draws they treat as world, sky or effect, is the port's to tune; see
[Rendering](rendering.md).

## Distance

| Key | Label | Values | Default | Cost |
|---|---|---|---|---|
| `sonar.video.draw_distance` | Draw distance | `game`, `far_plane` | `game` | none |

- `sonar.video.draw_distance` is how far the game draws what it hides by its distance from the camera or a player,
  such as enemies, boxes and marks on the ground. `game` keeps the game's own distances, the console's picture.
  `far_plane` draws each such thing out to the view's far plane. Only the picture changes: the game plays as it does
  at `game`. It takes the port's culling hooks, which read it through `sl_render_get_draw_distance`
  ([Rendering](rendering.md#distance-and-detail)); a port without them draws as at `game`. Its cost is the draws of
  what the game hid, which depends on the scene, and is not measured.

## The preset

The last setting the bind registers is `sonar.video.preset`, labelled "Preset". It sets the picture's settings
together. `original` turns everything the library adds to the game's look off, so the game looks as the console shows
it; the other levels set the picture's quality and leave the effects as they are.

| Level | Its settings |
|---|---|
| `original` | The console's picture, by value, so a port's own default for one of its settings does not count: render scale 1 (the console's resolution); dynamic resolution, supersampling, multisampling, antialiasing, sharpening, generated mipmaps and anisotropic filtering off; the bilinear scaling filter and LOD bias 0; widescreen and frame interpolation off; UI scale 100; smooth text and texture packs off; bloom, ambient occlusion, per-pixel lighting, made normals and added lights off; shadows and reflections `off`; draw distance `game`. The sharpness, unused with sharpening off, is at its default. |
| `standard` | Each of the shared settings at its registered default, so a port's own defaults count: the library's picture at the window's size and shape, with frames blended. |
| `performance` | `standard` with dynamic resolution on. |
| `enhanced` | `standard` with multisampling 4x, generated mipmaps on and anisotropic filtering 8x. |
| `ultra` | `standard` with supersampling 2, generated mipmaps on and anisotropic filtering 16x. |
| `custom` | Chosen by nothing: any other mix. |

Every level sets the shared settings: `render_scale`, `dynamic_resolution`, `supersampling`, `msaa`, `antialiasing`,
`upscale`, `sharpen`, `sharpness`, `mipmaps`, `anisotropy`, `lod_bias`, `widescreen` and `interpolation`. `original`
alone also sets `ui_scale`, `smooth_text`, `texture_packs`, `bloom`, `ambient_occlusion`, `pixel_lighting`,
`made_normals`, `added_lights`, `shadows`, `reflections` and `draw_distance`; the other levels leave them as they are,
so effects chosen one by one stay on under `standard`, `enhanced` or `ultra`; after `original` they stay off until
turned on one by one. All are under `sonar.video.`. The settings that only matter while another one
is on are not its settings: `smooth_cutouts` (multisampling), `present_delay` and `smooth_motion` (interpolation).
Timing, the window and the materials' precision (`exact_materials`, `specialized_shaders`) are not the look, and no
level sets them. A port's own enhancement setting can follow `original` by watching the preset.

The preset applies at once (`SL_SETTING_APPLY_NOW`) and is never written to the settings file
(`SL_SETTING_TRANSIENT`): it is read from its settings. At its registration, and after any of its settings changes, it
shows the first level, in its own list, whose values its settings all hold, and `custom` where none does.

- Choosing a level sets each of its settings to the level's value, so they apply at the next present as one change.
  Chosen on the overlay or with `sl_settings_set_choice`, the settings are stored and saved. Chosen on the command
  line, they are overridden for the session, but a setting the command line names itself keeps its own value, and the
  preset then reads `custom`. Choosing `custom` changes nothing.
- The preset is read by its levels' names: a port that registers it first may list fewer levels or another order,
  and a name the library does not know changes nothing. A level's value a setting cannot take, a choice its list lacks
  or a number outside its range, is that setting's default.

## How the picture follows the window

From the bound window's first `sl_window_frame_begin` until it is destroyed or another window is bound, the GPU sink's
main target follows it. Each `sl_render_present` makes the target again when the window's size in pixels, widescreen,
the render scale, supersampling or multisampling changed since the last, as one change.

The present's work and the bound window's are recorded into one command buffer, submitted once. Where the window
shows the main target pixel for pixel, at one sample a pixel, with no copy in the frame and no post effect that draws,
the main pass draws straight into the window's image, and the target itself is drawn only when something reads it
back. Neither changes a pixel shown.

### Render scale and widescreen

The target's shape is the window's while `sonar.video.widescreen` is on, and the logical size's while it is off.

A render scale above 0 draws the target at that whole multiple of the logical size, and the window's present filters
it into the window. At 0 the scale is the smallest whole one at which the target covers the height of the display
box, the display letterboxed in the window: a logical 640 by 480 takes 2 in a window of 1280 by 960 pixels and 3 in
one of 1920 by 1080. The target is then the display box itself, 1920 by 1079 in the window of 1920 by 1080, so it
draws what the window shows, pixel for pixel. A display box smaller than the logical size draws the target at a scale
of 1.

A scale is at most the largest at which the logical size fits 16384 pixels a side. A target that would be wider than
that at its scale is made at the widest display that fits, with bars beside it in the window.

### Supersampling

With supersampling above 1 the render scale's setting is not read. The scale is the smallest whole one at which the
target covers the factor times the display box's height: at a factor of 2, the window of 1920 by 1080 takes 5, whose
2400 rows cover twice 1080. The target is the factor times the display box, 3840 by 2158 in a window of 1920 by 1080.

The window shows the target averaged down by area filtering, whatever filter is chosen, wherever the window is smaller
than the target; elsewhere the chosen filter scales it. Supersampling costs the square of the factor, in pixels drawn
and in the target's memory. The factor gives way before the shape does: a very wide or very large window keeps its
shape and loses part of the factor, so that the target fits 16384 pixels a side.

### Multisampling

The target's samples a pixel follow `sonar.video.msaa`. A change makes the target, its clears and its pipelines again
at the new count, in the present after the frame that applied it. Where the GPU cannot draw the count, the target takes
the most below it that the GPU can. The target's color and depth are held at that many samples a pixel, so the memory
grows with the render scale and with supersampling: a weaker host leaves it off. The render module's own sample count
(`sl_render_desc.samples`) holds only until the bound window's first frame.

### Dynamic resolution

While dynamic resolution is on, each present times the GPU's work against the window's frame period: the limiter's
period under a limiter, otherwise the display's refresh period (60 Hz where the platform does not say), and at least a
tick while interpolation is off, since each frame then waits for one. The drawn resolution falls below the render scale
while frames miss that period and rises back as they fit. The frames the game submits and their hashes do not change.
It costs a thread that polls the GPU's fences, one or two empty submits a present, and, while lowered, a copy of the
drawn region for each window's present.

### The game's 2D

Each present places the game's 2D views (`SL_VIEW_2D`) on the display the window's size gives: left- and
right-anchored views at the display's edges, and every view scaled by `sonar.video.ui_scale`, above 100 only the
views at the corners. A view a port marks `SL_VIEW_EDGES` reaches the display's sides with the rules and bars it draws
to the frame's edges. With widescreen off no columns are added, so every element is at its place on the console, and
the UI scale still applies. See [Rendering](rendering.md) for how a port marks its 2D views and anchors.

### When the GPU cannot make the target

A target the GPU cannot make at a new size or sample count stays as it was, logged once, until the window or the
settings ask for another.

## The fullscreen keys

While a window is bound, F11, and Return or keypad Enter with either Alt key held, toggle fullscreen as
`sl_window_toggle_fullscreen` does. It sets `sonar.video.mode` to `windowed` when the platform reports the window
fullscreen, and otherwise to the last fullscreen mode the platform took for the window, `borderless` until it has
taken one, so an exclusive mode the platform refused is not asked for again. Where the setting already holds that
mode, as after the window manager's own switch, the key applies it to the window at once.

The key press reaches neither the overlay nor the game's input, so Alt+Return never presses what Return is bound to.
A port that wants its own keys starts the window system with `SL_WINDOW_INIT_NO_FULLSCREEN_KEYS`, and calls
`sl_window_toggle_fullscreen` from its own key, a menu item or its input hook.

The pointer is hidden while the bound window is fullscreen and the overlay takes no input, and shown otherwise.

## Hosts without a window

A test or tool that draws with no window sets the same things through the render module's development controls
(`sonar/dev/render.h`), which are outside the version promise; see [Testing a port](testing.md). While a window is
bound and followed, those controls return `SL_ERROR_BUSY`, so the settings and a test cannot both drive the sink.

## Errors

`sl_window_settings_bind` returns:

- `SL_ERROR_NOT_INITIALIZED` while the window system is stopped;
- `SL_ERROR_INVALID_ARGUMENT` for a window that does not exist;
- an error of `sl_settings_register` or `sl_settings_add_watch`, as it comes.

A call after one that failed keeps the settings the failed one registered, registers the rest and installs the watch,
which is never installed twice.

`sl_window_toggle_fullscreen` returns `SL_ERROR_NOT_INITIALIZED` while the window system is stopped,
`SL_ERROR_NOT_FOUND` while no window is bound, and the error of `sl_settings_set_choice` as it comes.
