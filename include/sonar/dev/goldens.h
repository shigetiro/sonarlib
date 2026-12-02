// SPDX-License-Identifier: GPL-3.0-or-later
/* Port goldens: a port's capture of the frames its scenes name, on the GPU sink, for sl-capture to compare with the
   reference's. A run opens no window on the desktop: it has no display, and the main target keeps the logical size,
   or it has a display of a size it gives (sl_goldens_display), which the main target follows as it follows a
   player's window.

   Scenes. A scenes file names the frames captured, one scene a line, `<name> <key>=<hex> ...`, '#' to the line's
   end a comment, as sl-capture reads it. A scene is the first frame whose keys hold every value its
   line gives. `port:<key>=<hex>` applies to the port only, so it is read here; `ref:<key>=<hex>` applies to the
   reference only, so it is skipped. A key a frame does not have matches nothing. `sides=any` is not a key: it tells
   sl-capture compare not to check the scene's added columns, so it is skipped too.

   Frames. The game thread hands each frame's keys to sl_goldens_frame, after the frame's sl_frame_submit and before
   the next. A frame that is the first to match a scene waits there while the main thread, in sl_goldens_serve,
   presents it at alpha 1, reads back the main target (sl_render_read_pixels: without a post chain, layer or
   overlay) and writes the scene, and then with a display presents the display's window and writes what it showed,
   the scene's window picture; no later frame can be submitted meanwhile.

   Settings changed during a run, by a device script's set steps (input_script.h) or any sl_settings_set_*, reach the
   main target and the display when the display's next frame begins, which with a display is at the next capture, as
   a player's window's next refresh takes them: the frames the game submitted before it were drawn under the old
   values. So a test that compares a frame after a change made live with the frame of a run started with the value
   (--set) captures one frame after the change, which takes it, and compares the frames after that one. A run is
   started with a value as a window launched with it is only when it overrides the setting before sl_render_init
   (sl_settings_override), where a window's settings file is loaded: the GPU sink decides as it starts whether it
   keeps a scene of rays, by sonar.video.shadows (rays), before any bind registers the video settings.

   Files, under the output directory:
   - frames.tsv: one line a frame, tab-separated: its number, from 1, then each key as `<name>=<hex>`;
   - <scene>.ppm: the scene's shown rectangle as binary PPM (P6), RGB, 8 bits a channel, from the top row down, with
     the columns a wider display adds beside it, in the main target's pixels (sl_goldens_rect);
   - <scene>.window.ppm, with a display only: the display's window's whole image at that frame, its pixel width by
     its pixel height, in the same format, bars and all. It is what a player's window of that size shows under the
     run's settings, the post chain's work in it (window.h, sl_window_settings_bind). It is the port's own:
     sl-capture reads none, and a port's tests compare them with each other;
   - scenes.tsv: one line a scene written, tab-separated: `<scene> <frame> <x> <y> <width> <height>`, decimal: the
     shown rectangle as the port gave it, whatever the display adds and whatever the render scale.

   Paths are the host's, UTF-8. */
#ifndef SONAR_DEV_GOLDENS_H
#define SONAR_DEV_GOLDENS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* A key of a frame: a name and its value as the console reads it. */
typedef struct sl_goldens_key {
    const char* name;
    uint32_t value;
} sl_goldens_key;

/* The part of the frame buffer the VI shows: a rectangle of the logical frame, in logical pixels from its top-left,
   inside it, at any render scale. A capture multiplies it by the render scale the main target has
   (sl_render_get_target_layout) for the pixels it writes, so a port gives the same rectangle whatever scale a
   display asks for. At scale 1 the two are the same.

   On a main target wider than the logical size, by a display or by sl_render_set_aspect, a scene's PPM holds the
   rectangle's rows, and the target's columns from x for width plus the added columns, each times the render scale:
   the rectangle in the middle and half the added columns on each side. So the margin the rectangle leaves of the
   logical frame is left at each edge of the display. With no added columns the PPM is the rectangle.

   scenes.tsv keeps the rectangle as given, so above scale 1 a scene's image is larger than its line says and
   sl-capture compare refuses it: a run above scale 1 is not compared with the reference. */
typedef struct sl_goldens_rect {
    uint32_t x, y;
    uint32_t width, height;
} sl_goldens_rect;

/* Reads the scenes file and starts the captures into out_dir, which is created when missing; frames.tsv and
   scenes.tsv are replaced. SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while
   open, SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL scenes or out_dir, SL_ERROR_IO
   for a file it cannot read, create or write or a line it cannot parse, which it names in the log,
   SL_ERROR_OUT_OF_MEMORY.

   A run draws with specialized shaders, as a player's frames do, and never with one still compiling: the call
   turns sl_render_set_shader_wait on, and sl_render_set_specialized_shaders on as that call does, so a run with a
   display (sl_goldens_display) takes its window's sonar.video.specialized_shaders instead. Every run draws GX's
   exact steps, the Exact tier, whatever sl_render_set_exact_materials or the window's sonar.video.exact_materials
   asks, and the game's own textures, texture packs held off whatever sl_render_set_texture_packs asks, until
   sl_goldens_close; a run with a display takes its window's sonar.video.texture_packs instead, off unless the run
   sets it. Generated mipmaps, anisotropy and the LOD bias are held off the same way, and a run with a display takes
   its window's sonar.video.mipmaps, anisotropy and lod_bias; so are bloom and ambient occlusion, and a run with a
   display takes its window's sonar.video.bloom and ambient_occlusion; and so are the lighting (sl_render_set_lighting)
   and shadows (sl_render_set_shadows), and a run with a display takes its window's sonar.video.pixel_lighting,
   made_normals, added_lights and shadows. Main thread, after sl_render_init. */
SL_DEV_API sl_result sl_goldens_open(const char* scenes, const char* out_dir);

/* Gives the run a display of width x height pixels: a virtual window (window.h, SL_WINDOW_VIRTUAL), which opens nothing
   on the desktop, made SL_WINDOW_PACING_IMMEDIATE and bound to the video settings (sl_window_settings_bind). Its pacing
   is then sonar.video.pacing's, which takes the window's as its default: no capture waits for a refresh unless the run
   set that setting or registered it first. The main target follows it through the video settings, as it follows a
   player's window, so a capture at a display's ratio runs what a window of that ratio runs, and widescreen off in it is
   the setting itself. This call begins the display's first frame (sl_window_frame_begin) and the target follows it
   from here, at its size, samples and settings, as a player's window's target follows it from its first frame: the
   game's frames are submitted under them, so the first capture's draws take the pipelines they choose, as a
   multisampled cutout's smoothed edge (sonar.video.smooth_cutouts) and smoothed text. Each capture begins a frame of
   the display before its present too, so a setting changed since applies. The texture packs follow
   sonar.video.texture_packs from this call, as a player's window has them from its first frame, and turn off at
   sl_goldens_close (sl_render_set_texture_packs), and so do generated mipmaps, anisotropy and the LOD bias, which
   follow sonar.video.mipmaps, anisotropy and lod_bias (sl_render_set_mipmaps), and bloom and ambient occlusion, which
   follow sonar.video.bloom and ambient_occlusion (sl_render_set_bloom). With packs on, a capture draws the
   replacements loaded so far, though its frame was prepared before they stood in, as a player's frames are prepared
   after them. A scene's PPM is still read from the main target. After it is written the capture
   presents the display's window at alpha 1 (sl_window_present) and writes the scene's window picture,
   <scene>.window.ppm, from what the window showed (sl_window_read_pixels): the main target through the post chain the
   settings choose, letterboxed. A failure there fails the capture as a failed read of the target does.

   SL_ERROR_NOT_INITIALIZED while the goldens are not open or the window system is stopped: it starts before the
   render module, as for any window. SL_ERROR_ALREADY_INITIALIZED for a second display,
   SL_ERROR_INVALID_ARGUMENT for a side of 0 or above 16384, SL_ERROR_UNSUPPORTED when the window system makes no
   window, which it logs, and sl_window_settings_bind's error as it comes, with the window destroyed.
   sl_goldens_close destroys the window. Main thread, after sl_goldens_open, once. */
SL_DEV_API sl_result sl_goldens_display(uint32_t width, uint32_t height);

/* The frame submitted last, with its keys: appends its line to frames.tsv. When it is the first frame to match one or
   more scenes still to capture, waits until sl_goldens_serve has written them, or until sl_goldens_stop when the
   capture has not begun. After a stop or a failure it captures nothing. keys and the names are read during the
   call. SL_ERROR_NOT_INITIALIZED while not open, SL_ERROR_INVALID_ARGUMENT for a NULL shown, a shown of no area,
   NULL keys with a count or a NULL name, and the capture's error: SL_ERROR_INVALID_ARGUMENT for a shown that is not
   inside the logical frame, SL_ERROR_IO for a file it cannot write. Game thread, after each sl_frame_submit and
   before the next; one thread at a time. */
SL_DEV_API sl_result sl_goldens_frame(const sl_goldens_key* keys, uint32_t count, const sl_goldens_rect* shown);

/* Does the captures sl_goldens_frame asks for until every scene is written: SL_OK then, at once when none is left.
   SL_ERROR_NOT_FOUND after sl_goldens_stop with scenes left, which it names in the log; a capture begun is finished
   first. A failed capture's error, after which it captures nothing. SL_ERROR_NOT_INITIALIZED while not open. Main
   thread. */
SL_DEV_API sl_result sl_goldens_serve(void);

/* Stops the captures: sl_goldens_serve returns, and a frame waiting for a capture not begun returns. Ignored while
   not open. Any thread. */
SL_DEV_API void sl_goldens_stop(void);

/* Stops the captures, waits for sl_goldens_frame calls to return, closes the files and destroys the display's
   window. It turns sl_render_set_shader_wait off, lets go of GX's exact steps and of texture packs, and leaves
   specialized shaders as they are. sl_shutdown does this too. Main thread, not while sl_goldens_serve runs. */
SL_DEV_API void sl_goldens_close(void);

SL_EXTERN_C_END

#endif
