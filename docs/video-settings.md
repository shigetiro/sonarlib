# Video settings

The `sonar.video.*` settings hold the window's mode and pacing and the picture's size, quality and enhancements. A port
binds its main window to them with one call. The settings file then keeps them, the overlay's video page shows them,
the command line can override them, and the GPU sink follows them at each present.
[Settings and the overlay](settings-and-overlay.md) covers settings in general.

## Binding a window

```c
sl_window_desc desc = {SL_SIZE(sl_window_desc)};
desc.title = "My port";
sl_window window = sl_window_create(&desc);
if (window.id)
    (void)sl_window_settings_bind(window);
```

The first `sl_window_settings_bind` registers the settings below, with the window's mode, pacing and limiter rate as
defaults and any value from the settings file or the command line adopted. Each call applies the mode, pacing, frame
limit and interpolation to the window at once and unbinds the window bound before: one window follows the settings at
a time. A window that is not bound always interpolates. The contract and errors are in `sonar/window.h`.

To give a setting another default, range or choice list, a port registers it with `sl_settings_register` under the
same key before the bind, and the bind keeps it. The library reads choices by name, so a port may drop or reorder
them; an unknown name reads as off, or bilinear for `upscale`. Numbers are held to the library's ranges. For 4x
multisampling by default, register `sonar.video.msaa` with the default `4x` before binding.

### Settings the GPU cannot honor

When the render module starts or stops, and at the bind, settings the GPU sink can't honor on this device are marked
unavailable (`sl_settings_set_available`), and the overlay shows them disabled with the reason.

| Settings | Unavailable when |
|---|---|
| `specialized_shaders`, `exact_materials`, `smooth_text`, `smooth_cutouts`, `pixel_lighting`, `made_normals`, `added_lights` | The device can't run native shaders (SPIR-V) |
| `improved_effects` | Temporarily disabled as experimental WIP |
| `shadows` | No native shaders or no shadow maps |
| `msaa` | One sample a pixel only |
| `antialiasing`, `upscale`, `sharpen`, `sharpness` | No post chain |
| `bloom`, `ambient_occlusion` | The backend can't draw the effects or read the depth they need |
| `dynamic_resolution` | The backend can't time its frames |

A single choice can be unavailable too (`sl_settings_set_choice_available`). `rays` under `shadows` and under
`reflections` is, when the sink can't build a ray scene (`SL_RENDER_FEATURE_RAYS`); medium shadow maps, or screen
reflections, are drawn instead, and a stored `rays` stays stored. With the null sink everything is available.

## When changes apply

Every setting but the preset applies at the start of the next presented frame (`SL_SETTING_APPLY_FRAME`), with every
other change made since. The window takes its mode, pacing and interpolation at `sl_window_frame_begin`, and the GPU
sink takes the rest at the next `sl_render_present`. A change that needs other shaders is drawn by the general shader
until the new pipelines are made.

None of these settings changes what the game simulates. A recording holds none of them.

## Costs

The overlay shows each setting's GPU cost (`sl_setting_cost`), measured against the same scene with the setting off:
free adds under 10% to the frame's GPU time, light 10 to 30%, moderate 30 to 100%, heavy 100% or more, and saves
lowers it. The tables give a choice setting's heaviest choice; a blank means the overlay shows none.

## The settings

Keys drop the `sonar.video.` prefix.

### The window

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `mode` | `windowed`, `borderless`, `exclusive` | the window's | | Window or fullscreen, on the window's display |
| `pacing` | `vsync`, `mailbox`, `immediate`, `limiter` | the window's | | How presents wait for the display |
| `frame_limit` | 0 to 1000 Hz | the limiter's rate | | The limiter's rate; 0 follows the display |
| `interpolation` | on, off | on | | Blends the game's last two frames at each present |
| `present_delay` | on, off | on | | Shows the game slightly late so a present finds the frames it blends |
| `smooth_motion` | on, off | on | | Carries looping motions and 2D smoothly between ticks |

A mode the window can't take is logged once and the window keeps its own; the setting keeps the choice for the next
run. With interpolation off, each frame is presented once, and `sl_window_frame_begin` waits up to 100 ms for a new
one. Smooth motion needs looping motions marked with `sl_xform_set_phase`; a renderer that follows no window sets it
with `sl_render_set_smooth_motion`. See [Presentation and pacing](time-and-frames.md#presentation-and-pacing),
[Looping motions](time-and-frames.md#looping-motions) and [2D](time-and-frames.md#2d).

### Picture size and shape

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `widescreen` | on, off | on | free | Widens the 3D to the window's shape; off keeps 4:3 with side bars |
| `render_scale` | 0 to 16 | 0 | heavy | Multiple of the console's resolution; 0 follows the window |
| `dynamic_resolution` | on, off | off | saves | Lowers the resolution while the GPU can't keep up |
| `supersampling` | 1 to 4 | 1 | heavy | Draws at this many times the window's resolution a side, then averages down |
| `ui_scale` | 50 to 150 % | 100 | | Size of the game's 2D; above 100 only the HUD in the corners grows |

### Edges and the post chain

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `msaa` | `off`, `2x`, `4x`, `8x` | `off` | heavy | Samples a pixel in the main target |
| `smooth_cutouts` | on, off | on | light | Smooths alpha-tested edges, such as leaves, with multisampling's samples |
| `antialiasing` | `off`, `smaa`, `smaa_ultra` | `off` | heavy | SMAA 1x on the drawn frame; ultra finds fainter edges |
| `upscale` | `bilinear`, `point`, `sharp_bilinear`, `area`, `bicubic`, `fsr1` | `bilinear` | moderate | Filter that scales the frame to the window |
| `sharpen` | `off`, `rcas` | `off` | moderate | FSR 1's contrast-adaptive sharpening after scaling |
| `sharpness` | 1 to 100 % | 87 | free | Sharpening strength; 87 is nearest FSR 1's default |

Smooth cutouts acts only with multisampling on, on opaque alpha-tested materials drawn by native shaders. Of the
filters, bilinear, point and sharp bilinear are free and the rest moderate; `sl_upscale` in `sonar/render/device.h`
describes each. The post settings make the sink's post chain (`sl_post_desc`): antialiasing, then scaling, then
sharpening. The chain belongs to the sink, so every window showing the main target goes through it.

### Shaders and textures

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `backend` | `auto`, platform native (`vulkan` / `metal` / `direct3d12`), `opengl` | `auto` | | Graphics API used to render; switches live without restarting |
| `specialized_shaders` | on, off | on | saves | Each material gets shaders of its own; off draws all with the general shader |
| `exact_materials` | on, off | off | light | Materials compute in GX's 8-bit steps, as the console does |
| `texture_packs` | on, off | off | free | Replaces textures from Dolphin texture packs |
| `mipmaps` | on, off | off | free | Generates the missing levels of one-level textures |
| `anisotropy` | `off`, `2x`, `4x`, `8x`, `16x` | `off` | free | Anisotropic filtering on linear samplers |
| `lod_bias` | -200 to 200 | 0 | free | Added to each texture's LOD bias, in hundredths of a level |
| `smooth_text` | on, off | off | light | Text drawn with a cubic filter, sharper when scaled up |

The general shader interprets each material's stages. It draws a material until its own shaders are compiled, and
every material on a device that can't run them; on Direct3D 12 and Metal it draws every material for now. It is a
fallback that will be removed, with `specialized_shaders`, once the material compiler covers every backend. With
`exact_materials` off, the native shaders compute in floats: cheaper, and a level or two off the console's colors.

Texture packs are found in `user:textures` by the game ID (`sl_init_desc.game_id`), as Dolphin finds them: a folder
named by the ID or its first three characters, or any folder holding a marker file named by either or `all`, with
`.txt` after it. Packs hold `.png` and `.dds` files under Dolphin's names. Only textures made through the GX texture
cache are replaced, and with no game ID no pack is used. [Texture replacement](rendering.md#texture-replacement)
covers the port's side.

Generated mipmaps cost no frame time but do cost video memory: a third more for an uncompressed texture, and several
times its size for a block-compressed one such as CMPR, whose levels are kept uncompressed. Smooth text applies to
draws a kit marks `SL_DRAW_TEXT`, in the native shaders only.

### Effects and lighting

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `bloom` | `off`, `faint`, `subtle`, `strong` | `off` | heavy | The brightest parts glow into their surroundings |
| `ambient_occlusion` | on, off | off | heavy | Darkens corners, creases and the ground under things |
| `bounce_lighting` | on, off | off | moderate | Bounces indirect colored light from bright surfaces and the surrounding room |
| `vibrancy` | on, off | off | free | Subtle filmic contrast, adaptive color vibrancy and highlight roll-off on the 3D scene |
| `hdr` | on, off | off | free | Outputs high dynamic range (scRGB or HDR10) on HDR-capable displays |
| `pixel_lighting` | on, off | off | moderate | Lights each pixel, where the console lights each vertex |
| `made_normals` | on, off | off | free | Makes normals for shapes the game made without them |
| `added_lights` | on, off | off | moderate | Dynamic point lights from glowing effects, fixtures, console lights and scene lights, with soft-depth particle blending |
| `improved_effects` | on, off | off | moderate | Experimental WIP (temporarily disabled): HDR/volumetric effect shader pipeline |
| `shadows` | `off`, `low`, `medium`, `high`, `rays` | `off` | heavy | Shadows from the key light, in place of the game's round ones |
| `reflections` | `off`, `planar`, `screen`, `rays` | `off` | heavy | Water and glossy surfaces reflect the scene |

Shadow maps are 2 cascades of 1024 texels a side at `low`, 3 of 2048 at `medium` and 4 of 4096 at `high`. `rays`
traces each shadow toward the light instead. It needs a GPU with ray queries and a library built with
`SONAR_SDL3_RAYS`, which patches SDL's Vulkan backend; otherwise `medium` is drawn. A world whose shading is painted
into its vertex colors receives shadows but casts none unless the port's rule file marks it, and added lights reach it
only while made normals are on. Those normals then follow the relief of its textures, which the added lights and
its painted shading show.

`screen` reflections reflect what is on the screen and are moderate. `planar` draws the world again, mirrored in the
largest reflecting surface in view, and is heavy. `rays` traces each reflective pixel's reflection through the scene,
so a floor, a wall or a pillar shows what is off the screen or hidden, lit by the key light, at a ray a pixel at half
size; it needs ray queries as shadows' `rays` does, and is `screen` without them. It is heavy. A port tunes the
effects' strength and which draws are world, sky or effect: see
[Lighting and shadows](rendering.md#lighting-and-shadows) and [Reflections](rendering.md#reflections).

### Distance

| Key | Values | Default | Cost | What it does |
|---|---|---|---|---|
| `draw_distance` | `game`, `far_plane` | `game` | not measured | `far_plane` draws what the game hides by distance out to the far plane |

Only the picture changes. It works through the port's culling hooks, which read `sl_render_get_draw_distance`
([Distance and detail](rendering.md#distance-and-detail)); a port without them draws as at `game`.

## The preset

`sonar.video.preset` sets the picture's quality and effects together. `original` is the console's look: every
enhancement off. The other levels tier resolution scaling, draw distance, texture filtering, anti-aliasing, dynamic
lighting, shadows, reflections and post effects while leaving user preferences for UI scale and texture packs intact.

| Level | Its settings |
|---|---|
| `original` | Render scale 1, bilinear scaling, LOD bias 0, UI scale 100, draw distance `game`, sharpness at its default, and every other setting it sets off. These values are fixed, whatever a port's defaults. |
| `standard` | Every shared setting at its registered default. |
| `performance` | `standard` with dynamic resolution on, SMAA, mipmaps on, 4x anisotropy, smooth text, far-plane draw distance, per-pixel lighting and low shadows. |
| `enhanced` | `standard` with 2x multisampling, smooth cutouts, mipmaps on, 8x anisotropy, smooth text, far-plane draw distance, per-pixel lighting, made normals, added lights, medium shadows, screen reflections, faint bloom, ambient occlusion, bounce lighting and vibrancy. |
| `ultra` | `standard` with 2x multisampling, smooth cutouts, SMAA ultra, FSR 1 scaling, RCAS sharpening, mipmaps on, 4x anisotropy, smooth text, far-plane draw distance, per-pixel lighting, made normals, added lights, bounce lighting, vibrancy, high shadows, planar reflections and faint bloom. |
| `rays` | `ultra` with ray-traced shadows and ray-traced reflections (labeled `Ray traced`; marked unavailable without ray queries). |
| `custom` | Any other mix; choosing it changes nothing. |

Every level sets the shared settings: `render_scale`, `dynamic_resolution`, `supersampling`, `msaa`, `smooth_cutouts`,
`antialiasing`, `upscale`, `sharpen`, `sharpness`, `mipmaps`, `anisotropy`, `lod_bias`, `widescreen`, `interpolation`,
`smooth_motion`, `smooth_text`, `draw_distance`, `bloom`, `ambient_occlusion`, `bounce_lighting`, `vibrancy`,
`pixel_lighting`, `made_normals`, `added_lights`, `improved_effects`, `shadows` and `reflections`. Only `original` also sets `ui_scale`
and `texture_packs`, so custom HUD size and packs survive the other levels. No level sets timing, the window, `hdr`,
`exact_materials`, `specialized_shaders`, or `present_delay`. A port's own enhancement setting can follow `original` by
watching the preset.

The preset applies at once (`SL_SETTING_APPLY_NOW`) and is never saved (`SL_SETTING_TRANSIENT`): it shows the first
level whose values its settings all hold, or `custom`. Given on the command line, a level overrides its settings for
the session, except those the command line names itself.

## How the picture follows the window

From the bound window's first `sl_window_frame_begin`, the GPU sink's main target follows it. A present remakes the
target when the window's pixel size, widescreen, render scale, supersampling or multisampling has changed. When the
window shows the target pixel for pixel, with one sample, no copy in the frame and no post effect, the main pass draws
straight into the window's image.

The target has the window's shape with widescreen on and the logical size's shape with it off. A render scale above 0
draws at that multiple of the logical size. At 0 the target is the display box (the letterboxed display) drawn at the
smallest whole scale that covers its height, so it matches the window pixel for pixel: 640 by 480 draws at scale 3 in
a 1920 by 1080 window. No side exceeds 16384 pixels; a wider target is narrowed, with bars beside it.

Supersampling replaces the render scale: the target is the factor times the display box, shown averaged down by area
filtering whatever filter is chosen. It costs the square of the factor in pixels and memory. Multisampling holds the
target's color and depth at the chosen count, or the most the GPU can draw below it, so its memory grows with scale
and supersampling. `sl_render_desc.samples` holds only until the bound window's first frame.

Dynamic resolution times each present's GPU work against the window's frame period and lowers the drawn resolution
while frames miss it. The game's frames and their hashes don't change. It costs a thread polling GPU fences, one or two
empty submits a present and, while lowered, a copy for each window.

Each present places the 2D views (`SL_VIEW_2D`) on the display: anchored views at its edges, scaled by `ui_scale`,
with only the corner views growing above 100. How a port marks views and anchors is in
[Resolution, widescreen and the game's 2D](rendering.md#resolution-widescreen-and-the-games-2d).

A target the GPU can't make at a new size or sample count stays as it was, logged once.

## The fullscreen keys

While a window is bound, F11 and Alt+Return (or Alt with keypad Enter) call `sl_window_toggle_fullscreen`. It sets
`mode` to `windowed` when the window is fullscreen, and otherwise to the last fullscreen mode the platform accepted,
`borderless` until one was. The press reaches neither the overlay nor the game, so Alt+Return never presses what
Return is bound to. A port with its own keys starts the window system with `SL_WINDOW_INIT_NO_FULLSCREEN_KEYS` and
calls `sl_window_toggle_fullscreen` itself. The pointer is hidden while the bound window is fullscreen and the overlay
takes no input.

## Hosts without a window

A test or tool with no window sets the same things through the development controls in `sonar/dev/render.h`, which
are outside the version promise; see [Testing a port](testing.md). While a window is bound they return
`SL_ERROR_BUSY`, so the settings and a test never both drive the sink.
