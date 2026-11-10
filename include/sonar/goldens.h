/* Port goldens (validation.md, Port goldens): a port's capture of the frames its scenes name, on the GPU sink, for
   sl-capture to compare with the reference's. A run opens no window on the desktop: it has no display, and the main
   target keeps the logical size, or it has a display of a size it gives (sl_goldens_display), which the main target
   follows as it follows a player's window.

   Scenes. A scenes file names the frames captured, one scene a line, `<name> <key>=<hex> ...`, '#' to the line's
   end a comment, as sl-capture reads it (tools/capture). A scene is the first frame whose keys hold every value its
   line gives. `port:<key>=<hex>` applies to the port only, so it is read here; `ref:<key>=<hex>` applies to the
   reference only, so it is skipped. A key a frame does not have matches nothing.

   Frames. The game thread hands each frame's keys to sl_goldens_frame, after the frame's sl_frame_submit and before
   the next. A frame that is the first to match a scene waits there while the main thread, in sl_goldens_serve,
   presents it at alpha 1, reads back the main target (sl_render_read_pixels: without a post chain, layer or
   overlay) and writes the scene; no later frame can be submitted meanwhile.

   Files, under the output directory:
   - frames.tsv: one line a frame, tab-separated: its number, from 1, then each key as `<name>=<hex>`;
   - <scene>.ppm: the scene's shown rectangle as binary PPM (P6), RGB, 8 bits a channel, from the top row down, with
     the columns a wider display adds beside it (sl_golden_rect);
   - scenes.tsv: one line a scene written, tab-separated: `<scene> <frame> <x> <y> <width> <height>`, decimal: the
     shown rectangle, whatever the display adds.

   Paths are the host's, UTF-8. */
#ifndef SONAR_GOLDENS_H
#define SONAR_GOLDENS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* A key of a frame: a name and its value as the console reads it. */
typedef struct sl_golden_key {
    const char* name;
    uint32_t value;
} sl_golden_key;

/* The part of the frame buffer the VI shows: a rectangle of the logical frame, in its pixels at the render scale
   from the logical frame's top-left (sl_render_get_target_layout), inside it.

   On a main target wider than the logical size, by a display or by sl_render_set_aspect, a scene's PPM holds the
   rectangle's rows, and the target's columns from x for width plus the added columns at the render scale: the
   rectangle in the middle and half the added columns on each side. So the margin the rectangle leaves of the logical
   frame is left at each edge of the display. With no added columns the PPM is the rectangle. */
typedef struct sl_golden_rect {
    uint32_t x, y;
    uint32_t width, height;
} sl_golden_rect;

/* Reads the scenes file and starts the captures into out_dir, which is created when missing; frames.tsv and
   scenes.tsv are replaced. SL_ERROR_NOT_INITIALIZED while render is stopped, SL_ERROR_ALREADY_INITIALIZED while
   open, SL_ERROR_UNSUPPORTED on the null sink, SL_ERROR_INVALID_ARGUMENT for a NULL scenes or out_dir, SL_ERROR_IO
   for a file it cannot read, create or write or a line it cannot parse, which it names in the log,
   SL_ERROR_OUT_OF_MEMORY. Main thread, after sl_render_init. */
SL_API sl_result sl_goldens_open(const char* scenes, const char* out_dir);

/* Gives the run a display of width x height pixels: a virtual window (window.h, SL_WINDOW_VIRTUAL), which opens
   nothing on the desktop, made SL_PACING_IMMEDIATE and bound to the video settings (sl_window_settings_bind). Its
   pacing is then sonar.video.pacing's, which takes the window's as its default: no capture waits for a refresh
   unless the run set that setting or registered it first. The main target follows it through sonar.video.widescreen and
   sonar.video.render_scale as it follows a player's window, so a capture at a display's ratio runs what a window of
   that ratio runs, and widescreen off in it is the setting itself. Each capture begins a frame of the display
   (sl_window_frame_begin) before its present, so the settings apply and the target follows from the first capture.
   A capture still reads the main target; nothing presents the window.

   SL_ERROR_NOT_INITIALIZED while the goldens are not open or the window system is stopped: it starts before the
   render module, as for any window. SL_ERROR_ALREADY_INITIALIZED for a second display,
   SL_ERROR_INVALID_ARGUMENT for a side of 0 or above 16384, SL_ERROR_UNSUPPORTED when the window system makes no
   window, which it logs, and sl_window_settings_bind's error as it comes, with the window destroyed.
   sl_goldens_close destroys the window. Main thread, after sl_goldens_open, once. */
SL_API sl_result sl_goldens_display(uint32_t width, uint32_t height);

/* The frame submitted last, with its keys: appends its line to frames.tsv. When it is the first frame to match one or
   more scenes still to capture, waits until sl_goldens_serve has written them, or until sl_goldens_stop when the
   capture has not begun. After a stop or a failure it captures nothing. keys and the names are read during the
   call. SL_ERROR_NOT_INITIALIZED while not open, SL_ERROR_INVALID_ARGUMENT for a NULL shown, a shown of no area,
   NULL keys with a count or a NULL name, and the capture's error: SL_ERROR_INVALID_ARGUMENT for a shown that is not
   inside the logical frame, SL_ERROR_IO for a file it cannot write. Game thread, after each sl_frame_submit and
   before the next; one thread at a time. */
SL_API sl_result sl_goldens_frame(const sl_golden_key* keys, uint32_t count, const sl_golden_rect* shown);

/* Does the captures sl_goldens_frame asks for until every scene is written: SL_OK then, at once when none is left.
   SL_ERROR_NOT_FOUND after sl_goldens_stop with scenes left, which it names in the log; a capture begun is finished
   first. A failed capture's error, after which it captures nothing. SL_ERROR_NOT_INITIALIZED while not open. Main
   thread. */
SL_API sl_result sl_goldens_serve(void);

/* Stops the captures: sl_goldens_serve returns, and a frame waiting for a capture not begun returns. Ignored while
   not open. Any thread. */
SL_API void sl_goldens_stop(void);

/* Stops the captures, waits for sl_goldens_frame calls to return, closes the files and destroys the display's
   window. sl_shutdown does this too. Main thread, not while sl_goldens_serve runs. */
SL_API void sl_goldens_close(void);

SL_EXTERN_C_END

#endif
