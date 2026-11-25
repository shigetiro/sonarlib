// SPDX-License-Identifier: GPL-3.0-or-later
/* Windows and displays and presentation pacing. Part of the runtime module; the header is its own because it is the
   platform-facing half: windows, displays and the platform's event queue, and the presenter each window has.

   The window system runs on SDL3, which no header of the library names. sl_window_init starts it after sl_init;
   sl_window_shutdown or sl_shutdown stops it. While it is stopped, calls fail with SL_ERROR_NOT_INITIALIZED or
   return zero. A build without SDL3 (SONAR_WITH_SDL3=OFF) has no window system: sl_window_init returns
   SL_ERROR_UNSUPPORTED, and the rest of the library works headless.

   Events. sl_window_pump drains the platform's event queue when the next input partition is near, and is called
   once per main loop iteration (sl_window_pump, below). Window and display changes update what the queries below
   return. Keyboard, mouse and gamepad events go to the input module (input.h) as one of its backends: every keyboard is
   one keyboard device and every mouse one mouse device, and each gamepad is a device of its own. Devices join input
   when they appear, or at the first pump after sl_input_init for those already present, with what they hold at that
   moment. Event times are converted from the platform's clock to the runtime's (sl_runtime_time_ns, or the host clock
   while the runtime is stopped): an event keeps its age, measured at the pump, so the time the platform stamped it with
   survives the conversion.

   Each keyboard, mouse button and gamepad event goes first to the port's input hook (sl_window_set_input_hook),
   then to the fullscreen keys, while a window is bound to the video settings (sl_window_settings_bind), then to the
   overlay (ui.h) while it runs, then to input. A press the hook or the overlay takes, and a gamepad axis the overlay
   takes, go no further; a release always reaches input. While the overlay
   takes a keyboard's or the gamepads' input (sl_ui_wants_input), input sees them let go: as it starts taking
   them, input gets a release for each key and button it was told is held and each axis at rest, and as it stops,
   what each device holds then, without the press that made it stop. The pointer, the wheel, typed text and
   window focus go to the overlay alone, and text input is on while the overlay wants the keyboard. Without the
   overlay, or while it is hidden, every keyboard, mouse and gamepad event reaches input, except the presses the hook
   takes and those of the fullscreen keys and of the overlay's toggle key.

   Presentation. Each window has a presenter: sl_window_frame_begin waits as the window's pacing requires and picks the
   frame's presentation time, and sl_window_present presents and records the frame. A window with no GPU swapchain
   presents its black software surface, paced the same way. Presenter times are on the host clock (sl_time_now_ns), the
   runtime's clock outside deterministic mode. Callback mode can drive both calls itself (sl_loop_desc.window in
   runtime.h).

   Threads. Every function here is for the main thread: SDL requires windows and events there on macOS. */
#ifndef SONAR_WINDOW_H
#define SONAR_WINDOW_H

#include <sonar/input.h>
#include <sonar/rate.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* Most windows open at once. */
#define SL_WINDOW_MAX 8
/* Presented frames each window keeps records of. */
#define SL_WINDOW_FRAME_RECORDS 256
/* Longest display name kept, including the terminating NUL. */
#define SL_DISPLAY_NAME_SIZE 64

/* A window. A zero handle is invalid. */
typedef struct sl_window {
    uint32_t id;
} sl_window;

/* A display, for as long as it stays connected. A zero handle is invalid; in descriptors it means the primary
   display. */
typedef struct sl_display {
    uint32_t id;
} sl_display;

/* ---- Lifetime ---------------------------------------------------------------------------------------------- */

/* sl_window_init_desc.flags. NO_FULLSCREEN_KEYS: F11 and Alt+Return are keys like any other, and the port calls
   sl_window_toggle_fullscreen. */
#define SL_WINDOW_INIT_NO_FULLSCREEN_KEYS 0x1u

/* A zeroed field means its documented default. */
typedef struct sl_window_init_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_window_init_desc); /* in C: SL_SIZE(sl_window_init_desc) */
    /* The platform's video driver by name, such as "x11", "wayland", "windows" or "cocoa", or "dummy" and
       "offscreen" for no output at all (tests); it overrides the SDL_VIDEO_DRIVER environment variable. NULL: the
       environment's choice, else the platform's default. */
    const char* video_driver;
    uint32_t flags; /* SL_WINDOW_INIT_* */
} sl_window_init_desc;

/* Starts the window system; NULL desc means every default. SL_ERROR_NOT_INITIALIZED before sl_init,
   SL_ERROR_ALREADY_INITIALIZED while started, SL_ERROR_INVALID_ARGUMENT for a desc of an unknown struct_size or with
   unknown flags, SL_ERROR_UNSUPPORTED in a build without SDL3 or when no video driver starts. Gamepads are optional:
   when they cannot start, windows still work. Main thread. */
SL_API sl_result sl_window_init(const sl_window_init_desc* desc);
/* Destroys every window, removes the window system's devices from input, and stops it. sl_shutdown does this too.
   Main thread. */
SL_API void sl_window_shutdown(void);
/* Nonzero while started. Main thread. */
SL_API int sl_window_is_initialized(void);

/* ---- Displays ---------------------------------------------------------------------------------------------- */

/* Whether the display varies its refresh rate to follow presents. */
typedef enum sl_display_vrr {
    SL_DISPLAY_VRR_UNKNOWN = 0, /* the platform does not say; SDL 3.4 reports it nowhere */
    SL_DISPLAY_VRR_OFF = 1,
    SL_DISPLAY_VRR_ON = 2
} sl_display_vrr;

typedef struct sl_display_info {
    uint32_t struct_size SL_SIZE_INIT(sl_display_info); /* in C: SL_SIZE(sl_display_info) */
    char name[SL_DISPLAY_NAME_SIZE]; /* UTF-8, cut to fit */
    int32_t x, y;                    /* the display's desktop area, in screen coordinates */
    uint32_t width, height;
    uint32_t pixel_width, pixel_height; /* the current mode, in pixels */
    sl_rate refresh_rate;               /* the current mode's, exact where the platform gives it; {0, 0} unknown */
    float content_scale;                /* the desktop's UI scale: 1 at 96 DPI on Windows, 2 on a Retina display */
    sl_display_vrr vrr;
} sl_display_info;

/* Writes up to `capacity` connected displays, the primary first, and returns how many are connected. Main
   thread. */
SL_API uint32_t sl_display_list(sl_display* out, uint32_t capacity);
/* The display's current information, read from the platform now. SL_ERROR_NOT_FOUND for a display no longer
   connected. Main thread. */
SL_API sl_result sl_display_get_info(sl_display display, sl_display_info* out);

/* ---- Windows ----------------------------------------------------------------------------------------------- */

typedef enum sl_window_mode {
    SL_WINDOW_WINDOWED = 0,
    SL_WINDOW_BORDERLESS = 1, /* fullscreen at the desktop's own mode: no mode switch */
    SL_WINDOW_EXCLUSIVE = 2   /* fullscreen, owning the display, in the display's desktop resolution and rate */
} sl_window_mode;

/* sl_window_desc.flags */
#define SL_WINDOW_NO_HIGH_DPI 0x1u /* render at the logical size on high-DPI displays, scaled up by the platform */
#define SL_WINDOW_FIXED_SIZE 0x2u  /* the player cannot resize the window */
/* A virtual display: no platform window, only an image of width x height pixels that each present draws and
   sl_window_read_pixels (sonar/dev/window.h) reads back, for tests and goldens. It opens nothing on the desktop,
   whatever the video driver. Its sides are at most 16384 pixels. Mode, display and the other flags are ignored; the
   display's refresh rate is refresh_rate. It presents immediately, so VSync and Mailbox pace with the limiter at that
   rate. */
#define SL_WINDOW_VIRTUAL 0x4u
/* Opens the window with its top-left corner at x, y in desktop coordinates, the space sl_display_info's x and y are
   in, instead of centered on display; a fullscreen mode fills the display that corner is on. A request, as
   sl_window_set_position is: a Wayland desktop places windows itself. */
#define SL_WINDOW_AT_POSITION 0x8u
/* Opens the window maximized, where the desktop allows it; width and height are then its size when restored. */
#define SL_WINDOW_MAXIMIZED 0x10u

/* How each presented frame is paced. */
typedef enum sl_window_pacing {
    SL_WINDOW_PACING_VSYNC = 0,     /* FIFO present: one frame per refresh */
    SL_WINDOW_PACING_MAILBOX = 1,   /* low-latency vsync; FIFO plus the limiter at the refresh rate where it is
                                       missing */
    SL_WINDOW_PACING_IMMEDIATE = 2, /* present without waiting, tearing allowed */
    SL_WINDOW_PACING_LIMITER = 3    /* sleep, then spin, to a target rate, presenting without waiting: for variable
                                       refresh rate displays and frame caps */
} sl_window_pacing;

/* A zeroed field means its documented default. */
typedef struct sl_window_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_window_desc); /* in C: SL_SIZE(sl_window_desc) */
    const char* title;       /* UTF-8; NULL: "sonarlib" */
    uint32_t width;          /* the windowed size, in screen coordinates; 0: 1280 by 960 */
    uint32_t height;         /* 0: 960 when width is 0, else width * 3 / 4 */
    sl_window_mode mode;     /* default windowed */
    sl_display display;      /* where it opens; 0: the primary display */
    uint32_t flags;          /* SL_WINDOW_* */
    sl_window_pacing pacing; /* default VSync */
    sl_rate frame_limit;     /* the limiter's target rate; {0, 0}: the display's refresh rate */
    sl_rate refresh_rate;    /* SL_WINDOW_VIRTUAL: the virtual display's; {0, 0}: 60 Hz. Else ignored */
    int32_t x, y; /* SL_WINDOW_AT_POSITION: the top-left corner, each at most 16777216 from 0 either way. Else
                     ignored */
} sl_window_desc;

/* Opens a window and shows it. No resize, the player's or sl_window_set_size's, makes a platform window smaller than
   320 x 240 screen coordinates, or than its desc's size where that is smaller. The zero handle when the window
   system is stopped, SL_WINDOW_MAX windows are open, desc is invalid or the platform refuses. Main thread. */
SL_API sl_window sl_window_create(const sl_window_desc* desc);
/* Closes the window. Main thread. */
SL_API void sl_window_destroy(sl_window window);

/* Switches between windowed, borderless and exclusive, on `display` (0: the display the window is on).
   Fullscreen on another display moves the window there first. SL_ERROR_UNSUPPORTED when the platform refuses the
   mode, and for a virtual window. Main thread. */
SL_API sl_result sl_window_set_mode(sl_window window, sl_window_mode mode, sl_display display);

/* Resizes the window. A platform window takes width x height in screen coordinates, as sl_window_desc does. It is
   a request: the window reaches the size, or the one the platform allows, when the platform applies it, and
   sl_window_get_info shows it from then; a fullscreen or maximized window ignores it. A virtual window takes it in
   pixels at once: its image is made again at the size, black until its next present, and sl_window_get_info and
   sl_window_read_pixels give the new size. SL_ERROR_INVALID_ARGUMENT for a stale window, a side of 0, or a virtual
   window's side above 16384; SL_ERROR_UNSUPPORTED when the platform refuses; SL_ERROR_OUT_OF_MEMORY, the virtual
   window keeping its size and image, when its GPU device cannot make the image. Main thread. */
SL_API sl_result sl_window_set_size(sl_window window, uint32_t width, uint32_t height);

/* Moves the window's top-left corner to x, y in desktop coordinates, the space sl_display_info's x and y are in. It
   is a request, as sl_window_set_size is: the window gets there, or where the platform allows, when the platform
   applies it, and sl_window_get_info shows it from then; a fullscreen or maximized window ignores it.
   SL_ERROR_INVALID_ARGUMENT for a stale window or a coordinate more than 16777216 from 0; SL_ERROR_UNSUPPORTED for a
   virtual window and when the platform refuses: a Wayland desktop places windows itself. Main thread. */
SL_API sl_result sl_window_set_position(sl_window window, int32_t x, int32_t y);

/* Gives the window an icon: width x height pixels of RGBA8, R first in memory, straight alpha, top row first, rows
   stride bytes apart (0: width * 4). The pixels are copied. Whether and where the desktop shows it is the desktop's:
   a Wayland desktop may take the icon from the desktop entry that sl_init_desc.app_id names instead.
   SL_ERROR_INVALID_ARGUMENT for a stale window, NULL pixels, a side of 0 or above 16384, or a stride below
   width * 4; SL_ERROR_UNSUPPORTED for a virtual window and when the platform refuses. Main thread. */
SL_API sl_result sl_window_set_icon(sl_window window, uint32_t width, uint32_t height, const void* pixels,
                                    size_t stride);

/* A virtual window's info is its desc's: its size in pixels at a pixel density of 1, windowed, display 0, its
   refresh rate, VRR off, focused, never minimized, at 0, 0. */
typedef struct sl_window_info {
    uint32_t struct_size SL_SIZE_INIT(sl_window_info); /* in C: SL_SIZE(sl_window_info) */
    uint32_t width, height;             /* the window's size in screen coordinates */
    uint32_t pixel_width, pixel_height; /* the drawable size in pixels: what rendering uses */
    float pixel_density;                /* pixels per screen coordinate */
    sl_window_mode mode;                /* as the platform reports it now */
    sl_display display;                 /* the display the window is on */
    sl_rate refresh_rate;               /* that display's, re-read whenever the window moves to another display or
                                           the display's mode changes; {0, 0} unknown */
    sl_display_vrr vrr;
    sl_window_pacing pacing; /* the mode asked for */
    sl_rate frame_limit;     /* the limiter's rate in effect, after fallbacks; {0, 0}: none */
    int32_t focused;         /* nonzero while it has keyboard focus */
    int32_t minimized;
    int32_t close_requested; /* the player asked to close it; the port decides what that means */
    int32_t present_wait;    /* nonzero when presents wait for the display: FIFO */
    int32_t x, y; /* the top-left corner in desktop coordinates, as the platform reports it: 0, 0 where it does not,
                     as on Wayland */
    int32_t maximized; /* nonzero while maximized, as the platform reports it */
} sl_window_info;

/* SL_ERROR_INVALID_ARGUMENT for a stale window. Main thread. */
SL_API sl_result sl_window_get_info(sl_window window, sl_window_info* out);

/* Nonzero once the platform asked the application to quit: the last window closed, a signal, the OS's quit
   command, or a device script's close step (sonar/dev/input_script.h), from the first pump after its tick's boundary.
   Main thread. */
SL_API int sl_window_quit_requested(void);

/* Drains the platform's events: updates windows and displays, reports devices to input, hands their events to
   the port's input hook, the fullscreen keys, the overlay and input (Events, above), shows or hides the pointer,
   then calls sl_input_update. Once per main loop iteration, before the runtime waits for the next tick.
   A pump drains when the next input partition's deadline, the earlier of the next tick's and the next retrace's,
   is within two of its intervals of now on the runtime's clock (sl_runtime_time_ns), and otherwise returns after
   taking a device script's close and calling sl_input_update. Its interval is the time since the last pump: it
   takes a longer one at once and falls by an eighth a pump toward a shorter one. A pump also drains when no
   partition is due (the runtime stopped or its clock paused), while the overlay is shown, when input started
   since the last pump, and at its clock's first pump or when that clock went back. So the last pump before a
   deadline drains, and every event the platform delivered by then reaches its partition (input.h, Delivery);
   window changes are seen at most one partition later. A game-thread port that pumps at each present at
   1000 fps drains about once a tick. Never allocates. Main thread. */
SL_API sl_result sl_window_pump(void);

/* Modifier keys held, either side's, in sl_window_input_record.modifiers. */
#define SL_WINDOW_MOD_CTRL 0x1u
#define SL_WINDOW_MOD_SHIFT 0x2u
#define SL_WINDOW_MOD_ALT 0x4u
#define SL_WINDOW_MOD_GUI 0x8u /* the Windows, Command or Super key */

/* A keyboard, mouse button or gamepad event as the pump hands it to the port's input hook. The library owns it and
   gives it by const pointer: it may gain fields at its end. */
typedef struct sl_window_input_record {
    sl_input_event event;      /* its time on the runtime's clock, as input gets it */
    sl_input_device device;    /* the input device it is for; zero while input is stopped */
    sl_input_device_kind kind; /* SL_INPUT_DEVICE_KEYBOARD, _MOUSE or _GAMEPAD */
    uint32_t modifiers;        /* SL_WINDOW_MOD_*: the modifier keys held, this event's change included */
} sl_window_input_record;

/* Returns nonzero to take a press: it goes no further, and the window system does not count it as held. The return
   is ignored for a release and a gamepad axis, which go on whatever the hook says. */
typedef int (*sl_window_input_fn)(void* user, const sl_window_input_record* record);

/* Installs the port's input hook, replacing the one before; NULL fn removes it. The pump calls it with each
   keyboard, mouse button and gamepad event before anything else sees it (Events, above), for a port's own keys:
   a screenshot key, a chord of gamepad buttons, its own fullscreen key. It runs inside sl_window_pump, so it may
   set settings, toggle the overlay (sl_ui_toggle) or fullscreen (sl_window_toggle_fullscreen) and install another
   hook, and must not pump, destroy a window or stop the window system, input or the library. The window system
   forgets the hook when it stops. SL_ERROR_NOT_INITIALIZED while the window system is stopped. Main thread. */
SL_API sl_result sl_window_set_input_hook(sl_window_input_fn fn, void* user);

/* ---- Presentation ------------------------------------------------------------------------------------------ */

/* Sets the window's pacing and the limiter's rate ({0, 0}: the display's refresh rate). Where the window cannot present
   as the mode asks, the nearest it can is used: VSync without FIFO, and Mailbox without mailbox, present by the other
   of the two, or else immediately, with the limiter at the refresh rate; Immediate and the limiter present immediately
   where they can, else by mailbox, else by FIFO. The limiter's schedule restarts. SL_ERROR_INVALID_ARGUMENT for an
   unknown mode, an invalid rate or a stale window. Main thread. */
SL_API sl_result sl_window_set_pacing(sl_window window, sl_window_pacing pacing, sl_rate frame_limit);

/* Begins a presented frame: applies pending SL_SETTING_APPLY_FRAME settings, waits as the pacing's limiter
   requires, and returns the frame's presentation time on the runtime's clock (runtime.h), the time to compute
   alpha for: the host's in real time or with no runtime running, the virtual time the host's falls at in a paced
   run, and the runtime's time in an unpaced deterministic one. At least 1; 0 for a stale window. Main thread.

   For the bound window with sonar.video.interpolation off (sl_window_settings_bind), it first waits, before the
   limiter, until the render module has submitted a frame newer than the last one sl_render_present resolved, so
   each frame is presented once. The wait ends sooner when a tick ends with no frame submitted in it, as in a load,
   so the held frame is presented again, once for each such tick, and after at most 100 ms on the host clock. It
   does not wait while the runtime is paused, stopped or not running, on the runtime's tick thread, while the
   overlay is shown, or with no render module running.

   For the bound window, it also records the window's size in pixels and the settings sonar.video.widescreen,
   sonar.video.render_scale, sonar.video.dynamic_resolution, sonar.video.supersampling, sonar.video.msaa,
   sonar.video.specialized_shaders, sonar.video.exact_materials, sonar.video.texture_packs, sonar.video.mipmaps,
   sonar.video.anisotropy, sonar.video.lod_bias, sonar.video.bloom, sonar.video.ambient_occlusion,
   sonar.video.pixel_lighting, sonar.video.made_normals, sonar.video.added_lights, sonar.video.shadows,
   sonar.video.ui_scale and the post
   chain's four, sonar.video.antialiasing, sonar.video.upscale, sonar.video.sharpen and sonar.video.sharpness, after
   they apply, for the GPU sink to follow: the next sl_render_present makes the main target again when the size,
   widescreen, the render scale, supersampling or the samples ask for another, times the GPU against the window's
   frame or stops, draws with specialized shaders or without and in GX's steps or floats, turns texture packs on or
   off, samples textures by the three settings of their detail, draws the effects, lights at each pixel or each
   vertex, adds lights or not and draws shadows or not, places the game's 2D by the UI scale, and takes the post
   chain for the windows' presents after it (sl_window_settings_bind). A window with no size, as when minimized, keeps
   the last it had. */
SL_API uint64_t sl_window_frame_begin(sl_window window);
/* The alpha to present the window's frame at, for present_ns from sl_window_frame_begin: sl_clock_alpha's
   (runtime.h) while the window interpolates, and 1 while it is bound with sonar.video.interpolation off, from the
   sl_window_frame_begin that applied the change. 1 for a stale window. Main thread. */
SL_API float sl_window_alpha(sl_window window, uint64_t present_ns);
/* Presents the frame and records it with its alpha. The bound window, presenting first after sl_render_present,
   also draws that present (Following, The present's passes). SL_ERROR_IO when the platform failed to present. Main
   thread. */
SL_API sl_result sl_window_present(sl_window window, float alpha);

/* One presented frame. */
typedef struct sl_window_frame_record {
    uint64_t index;       /* the window's presented frames, counting from 0 */
    uint64_t start_ns;    /* when the frame began, after the limiter's wait: its presentation time */
    uint64_t present_ns;  /* when the present returned */
    uint64_t cpu_ns;      /* from start_ns to the present call: the frame's CPU time */
    uint64_t gpu_ns;      /* the GPU's latest timed frame as this one presented; 0 while it is not timed */
    uint64_t interval_ns; /* present_ns minus the previous frame's; 0 for the first */
    uint64_t wait_ns;     /* how long the limiter waited before the frame began */
    float alpha;          /* as given to sl_window_present */
    uint32_t reserved;
} sl_window_frame_record;

/* Returns how many records the window holds, at most SL_WINDOW_FRAME_RECORDS, and writes the latest of them, up to
   `capacity`, oldest first; with a NULL `out` it writes none. 0 for a window that does not exist. Main thread. */
SL_API uint32_t sl_window_frame_records(sl_window window, sl_window_frame_record* out, uint32_t capacity);

/* ---- Video settings ---------------------------------------------------------------------------------------- */

/* Binds a window to the library's video settings (settings.h), so the settings file keeps its mode and pacing
   and the overlay shows them. The first call registers:
     sonar.video.mode         choice: windowed, borderless, exclusive (sl_window_mode)
     sonar.video.pacing       choice: vsync, mailbox, immediate, limiter (sl_window_pacing)
     sonar.video.frame_limit  int, 0 to 1000: the limiter's rate in Hz, 0 the display's refresh rate
     sonar.video.interpolation  bool, on: blends the game's last two frames at each present; off presents each
                              frame once, at alpha 1 (sl_window_frame_begin, sl_window_alpha)
     sonar.video.widescreen   bool, on: the GPU sink's main target takes the window's aspect ratio; off keeps the
                              logical size, the console's 4:3, with bars at the sides of a wider window
     sonar.video.render_scale int, 0 to 16: the GPU sink's render scale; 0 follows the window's size, and 1 is
                              the console's resolution
     sonar.video.dynamic_resolution  bool, off: the GPU sink lowers the resolution while the GPU cannot keep up
                              with the window's frame rate, and raises it back as it can, never above the render
                              scale (sonar/dev/render.h, sl_render_set_dynamic_resolution)
     sonar.video.ui_scale     int, 50 to 100: the size of the game's 2D, its menus, text and HUD, in percent of
                              the game's own (render.h, SL_VIEW_2D)
     sonar.video.antialiasing choice: off, smaa, smaa_ultra: what smooths edges after the frame is drawn (render.h,
                              sl_antialias)
     sonar.video.upscale      choice: bilinear, point, sharp_bilinear, area, bicubic, fsr1: the filter that scales
                              the frame to the window's size (sl_upscale)
     sonar.video.sharpen      choice: off, rcas: what sharpens the frame after it is scaled (sl_sharpen)
     sonar.video.sharpness    int, 1 to 100: the strength of sharpening in percent, sl_post_desc.sharpness times
                              100
     sonar.video.supersampling  int, 1 to 4: the GPU sink's main target is made at that many times the window's
                              resolution a side, and each window shows it averaged down; 1 is off
     sonar.video.msaa         choice: off, 2x, 4x, 8x: the GPU sink's main target is drawn with that many samples
                              a pixel, which smooths the edges of shapes (sonar/dev/render.h, sl_render_set_samples)
     sonar.video.specialized_shaders  bool, on: the GPU sink draws each classic material with native shaders of
                              its own, made in the background; off draws them all with one general shader,
                              which costs the GPU more (sonar/dev/render.h, sl_render_set_specialized_shaders)
     sonar.video.exact_materials  bool, off: native shaders compute each material's colors, fog and alpha test
                              in floats, which costs the GPU less and differs from the original by a level or
                              two; on computes them in GX's 8-bit steps, the general shader's picture byte for
                              byte (sonar/dev/render.h, sl_render_set_exact_materials)
     sonar.video.texture_packs  bool, off: on, the files of Dolphin's texture packs for the game's ID, in
                              user:textures, replace the textures the game makes through formats/gx's cache, drawn
                              at the textures' sizes (sonar/dev/render.h, sl_render_set_texture_packs)
     sonar.video.mipmaps      bool, off: on, each texture of one level, the game's or a pack's, is drawn with the
                              rest of its levels, made by the GPU or on a pack's load (sonar/dev/render.h,
                              sl_render_set_mipmaps)
     sonar.video.anisotropy   choice: off, 2x, 4x, 8x, 16x: the anisotropic filtering of each sampler with a linear
                              filter (sonar/dev/render.h, sl_render_set_anisotropy)
     sonar.video.lod_bias     int, -200 to 200: hundredths of a level added to each texture's LOD bias, below 0
                              sharper (sonar/dev/render.h, sl_render_set_lod_bias)
     sonar.video.bloom        choice: off, faint, subtle, strong: the scene's bright parts glow into what is around
                              them, by that strength (sonar/dev/render.h, sl_render_set_bloom)
     sonar.video.ambient_occlusion  bool, off: on, the scene's corners and creases and the ground under things
                              are darkened (sonar/dev/render.h, sl_render_set_ambient_occlusion)
     sonar.video.pixel_lighting  bool, off: on, the native shaders light each pixel by the game's own lights,
                              where the original lights each vertex and blends between them (sonar/dev/render.h,
                              sl_render_set_lighting, SL_LIGHTING_PER_PIXEL)
     sonar.video.made_normals  bool, off: on, each shape the game makes without a surface direction is given one
                              made from its triangles, for per-pixel lighting to light it by; shapes made before it
                              is on have none (sonar/dev/render.h, sl_render_set_lighting, SL_LIGHTING_MADE_NORMALS)
     sonar.video.added_lights  bool, off: on, what glows in the game, a lamp, a window by night or a fire, lights
                              what is around it; textures and shapes made before it is on give none (sonar/dev/render.h,
                              sl_render_set_lighting, SL_LIGHTING_ADDED)
     sonar.video.shadows      choice: off, low, medium, high: things cast shadows from the key light, the sun or the
                              brightest far light, in place of the game's round ones, sharper and farther at each
                              level; the preset never sets it (sonar/dev/render.h, sl_render_set_shadows)
   applying at the start of the next presented frame (SL_SETTING_APPLY_FRAME). Their defaults are the window's
   mode as the platform reports it, its pacing, its limiter's rate as asked rounded to whole Hz, interpolation
   on, widescreen on, render scale 0, dynamic resolution off, UI scale 100, no antialiasing, bilinear, no sharpening, a
   sharpness of 87, supersampling 1, multisampling off, specialized shaders on, exact materials off, texture packs off,
   generated mipmaps off, anisotropy off, a LOD bias of 0, bloom off, ambient occlusion off, per-pixel lighting
   off, made normals off, added lights off and shadows off; values the settings file or the command line hold are
   adopted. One a port registered first is kept as it registered it: a UI scale outside 50 to 100 is drawn at the
   nearest of them, and a LOD bias outside -200 to 200 at the nearest of them. Antialiasing, the upscale, sharpening,
   multisampling, anisotropy, bloom and shadows are read by their chosen names too, so a port may list fewer
   modes or counts, in another order or with another default: a name that is no mode or count is read as off, and as
   bilinear for the upscale. A sharpness outside 1 to 100 and a supersampling outside 1 to 4 are held to the nearest. A
   sharpness of 87 is 0.87, the nearest percent to the chain's own default, which a 0 in sl_post_desc asks for and no
   setting does. Interpolation, widescreen, the render scale, dynamic resolution, the UI scale, the post chain's four,
   supersampling, multisampling, specialized shaders, exact materials, texture packs, the textures' detail, the
   effects and per-pixel lighting change what is shown or how it is drawn, never what is simulated: a recording
   holds none of them, and a
   replay may set them. A window that is not bound interpolates.

   The preset. Last, it registers sonar.video.preset, a choice: original, performance, enhanced, ultra, custom,
   labelled "Preset", which sets the picture's quality settings together: sonar.video.render_scale,
   dynamic_resolution, supersampling, msaa, antialiasing, upscale, sharpen, sharpness, mipmaps, anisotropy and
   lod_bias, and nothing else, never the effects. original is each of them at its registered default, so a port's
   own default counts; performance is original with dynamic resolution on; enhanced is original with msaa 4x,
   mipmaps on and anisotropy 8x; ultra is original with supersampling 2, mipmaps on and anisotropy 16x; custom is
   chosen by nothing. It applies at once (SL_SETTING_APPLY_NOW) and is never written to the settings file
   (SL_SETTING_TRANSIENT): at its registration, and after any of its settings changes, it reads the first level, in
   its own list, whose values its settings' targets all hold, and custom where none does.
     - Choosing a level sets each of its settings to the level's together, so they apply at the next present as one
       change. Set from the settings page or sl_settings_set_choice, the settings are stored and saved; overridden on
       the command line, they are overridden for the session as each would be, but a setting the command line names
       itself keeps its own value, and the preset then reads custom. Choosing custom changes nothing.
     - Read by name: a port that registers the preset first may list fewer levels or another order, and a name the
       window system does not know changes nothing. A level's value a setting cannot take, a choice its list lacks or
       a number outside its range, is that setting's default.

   Every call binds the window, replacing any window bound before, and applies the first four settings' values in
   effect to it at once: sl_window_set_mode on the display it is on, when the platform reports another mode,
   sl_window_set_pacing at {frame_limit, 1}, or {0, 0} for 0, and interpolation. Later changes apply at
   sl_window_frame_begin. A mode
   the window cannot take, as the platform refuses it or for a virtual window, is logged once, and the window keeps
   its own; the setting keeps the choice, so the next run tries it again. A window destroyed while bound is unbound,
   and so is any window when the window system stops; the settings stay registered until sl_shutdown.

   Following. The sl_render_set_* calls named from here on, but for sl_render_set_effects_tuning, and
   sl_render_get_samples are sonar/dev/render.h's, controls for tests and hosts without a window outside the stable
   API. From the bound window's first sl_window_frame_begin until it is destroyed or another window is bound, the GPU
   sink's main target (render.h) follows it: each sl_render_present makes the target again when
   the window's size in pixels, widescreen, the render scale, supersampling or the samples changed since the
   last, as one change, so a resize, a display of another pixel density and a switch to fullscreen all show from
   the frame after the platform reports them.
   The target's aspect ratio is the window's pixel width : height while sonar.video.widescreen is on, as
   sl_render_set_aspect widens it, and the logical size's while it is off. Its render scale is
   sonar.video.render_scale, or for 0 the smallest whole scale at which the target's height covers its letterbox's
   height in the window: a logical 640 x 480 takes 2 in a window of 1280 x 960 pixels and 3 in one of 1920 x 1080.
   That is the whole scale copies are made at (render.h, sl_target_layout). At 0 the target is the window's box
   itself, the display letterboxed in the window at its own size, so it draws what the window shows: 1920 x 1079 in
   the window of 1920 x 1080. A box smaller than the display keeps the whole scale's target, at 1x. A render scale
   set draws its whole scale's target, which the window's present filters into the box.
   A scale is at most the largest at which the logical size fits 16384 pixels a side; a target that would be
   wider than that at its scale is made at the widest display that fits, with bars beside it in the window.
   Supersampling. With sonar.video.supersampling above 1 the render scale's setting is not read: the scale is the
   smallest whole one at which the target's height covers the factor times its letterbox's height in the window, so at a
   factor of 2 the window of 1280 x 960 takes 4 and the one of 1920 x 1080 takes 5, whose 2400 rows cover twice 1080.
   Here the factor gives way before the aspect does: that scale is also held to the largest at which the display's
   columns fit 16384 pixels, and never below the scale the window takes with the factor off, so a very wide or very
   large window keeps its ratio and loses part of the factor. The target is the factor times the box, 3840 x 2158 in the
   window of 1920 x 1080, or where the scale gave way a lower multiple: the largest whose rows the scale covers and
   whose columns fit 16384 pixels. While the factor is above 1, a window whose letterbox is smaller than the target on
   either side shows it averaged down, by SL_UPSCALE_AREA whichever filter is chosen; a letterbox that is not smaller
   takes the chosen filter. It costs the square of the factor in pixels drawn and in the target's memory, and a target
   the GPU cannot make for it stays as it was, logged once, until the window or the settings ask for another. No call
   sets the factor: a host without a window has sl_render_set_scale and SL_UPSCALE_AREA.
   Multisampling. The target's samples a pixel follow sonar.video.msaa as the window's frame recorded it, 1, 2, 4
   or 8, as sl_render_set_samples would set them: a present whose count differs from the one asked for last makes
   the target, its clears and its pipelines again at it, as one change with the size's, and where the GPU cannot
   draw the count the target takes the most below it that it can (sl_render_get_samples). So a change of the
   setting shows in the present after the frame that applied it. sl_render_desc.samples holds until the bound
   window's first frame: a port that wants multisampling on by default registers the setting first with that
   default. The target's color and depth are held at that many samples a pixel at the target's size, so the
   memory multiplies with the render scale and with supersampling; a weaker host leaves it off. A target the GPU
   cannot make at the count stays as it was, logged once, until the window or the settings ask for another size
   or count.
   Dynamic resolution. While sonar.video.dynamic_resolution is on, as the window's frame recorded it, each
   sl_render_present times the GPU's work against the window's frame period, as sl_render_set_dynamic_resolution
   would with that target: the limiter's period under a limiter, else the refresh's (60 Hz when the platform does
   not say), and at least a tick's while sonar.video.interpolation is off, since each frame then waits for one.
   The draw scale falls below the render scale while the presents miss it and rises back as they fit, and frames
   and their hashes do not change. Off, the draw scale is the render scale's, or the one sl_render_set_draw_scale
   fixed. On a GPU whose fences cannot be queried beside its submits (none of SDL 3.4's) it holds the render scale,
   logged once. It costs a thread that polls the fences, one or two empty submits a present, and while lowered a
   copy of the drawn region for each window's present.
   Specialized shaders. The sink draws with them while sonar.video.specialized_shaders is on, as the window's
   frame recorded it and as sl_render_set_specialized_shaders would set it: each sl_render_present takes the
   switch at its start. They are on by default, so a player has them, and a host without a window has the call. A
   frame submitted while the sink's switch was off asked for no specialized pipeline, so the general shader draws
   the bound window's first frame, and the first after the setting is turned on where a pipeline is not made
   yet. The picture is the same whichever draws it; off costs the GPU more, at every pixel of the target.
   Exact materials follow the same way: each sl_render_present takes sonar.video.exact_materials as the window's
   frame recorded it, as sl_render_set_exact_materials would set it. Off, the native shaders compute in floats; the
   frame that applies a change asked for the other choice's pipelines, so the general shader draws it, and the next
   waits for or draws by the native pipelines of the choice. Pipelines made for either choice stay made.
   Texture packs and the textures' detail follow the same way: each sl_render_present takes sonar.video.texture_packs,
   sonar.video.mipmaps, sonar.video.anisotropy and sonar.video.lod_bias as the window's frame recorded them, as
   sl_render_set_texture_packs, sl_render_set_mipmaps, sl_render_set_anisotropy and sl_render_set_lod_bias would
   set them, and draws prepared before a change of the detail are prepared again with it.
   The effects follow the same way: each sl_render_present takes sonar.video.bloom and
   sonar.video.ambient_occlusion as the window's frame recorded them, as sl_render_set_bloom and
   sl_render_set_ambient_occlusion would set them. Their tuning stays the port's (sl_render_set_effects_tuning).
   The lighting follows the same way: each sl_render_present takes sonar.video.pixel_lighting,
   sonar.video.made_normals and sonar.video.added_lights as the window's frame recorded them, as
   sl_render_set_lighting would set them, and sonar.video.shadows as sl_render_set_shadows would; meshes made from
   that present on are given normals, and textures made from then on their mean colors. The frame that applies a change
   asked for the other choice's pipelines, so the general shader draws it, lit at each vertex, and the next waits for or
   draws by the native pipelines of the choice.
   The post chain follows too: each sl_render_present takes it from sonar.video.antialiasing, sonar.video.upscale,
   sonar.video.sharpen and sonar.video.sharpness as the window's frame recorded them, as sl_render_set_post would,
   for the windows' presents after it. The chain is the sink's, not a window's: every window that shows the main
   target shows it through the chain the bound window's settings give.
   The game's 2D follows too: each sl_render_present places it on the display the window's size gives, its left
   and right views at the display's edges, and scales it by sonar.video.ui_scale as the window's frame recorded it,
   as sl_render_set_ui_scale would, so a resize and a change of the setting place it again in the present that
   shows them. With widescreen off no columns are added, so every element is at the console's place, and the UI
   scale still applies.
   The present's passes. While the bound window presents, sl_render_present keeps what it draws and the bound
   window's next sl_window_present draws it, the present's work and the window's own in one command buffer
   submitted once. Where the window's image shows the main target pixel for pixel, the main pass draws straight into
   the image: the target at its ceiling scale with one sample a pixel and no copy in the frame, no post effect that
   draws, its letterbox at the image's top left, the image larger only by bars on its right or bottom, and then no
   motion vectors. The main target is then drawn only when something reads it (render.h, sl_render_read_pixels).
   Whatever needs the target before the bound window presents, another window's present, a read back, a wait for the
   GPU or a frame drawn unpresented, first draws the present into it. When the frame's first view clears color and
   depth over the whole target, its clear is the pass's load op. The main target takes the format of the bound
   window's image from its first frame, B8G8R8A8 on the desktop's GPUs, made again as at a change of samples; a
   virtual window's image takes the format a swapchain takes on the device. None of this changes a pixel shown.
   Meanwhile sl_render_set_aspect, sl_render_set_scale, sl_render_set_samples, sl_render_set_specialized_shaders,
   sl_render_set_exact_materials, sl_render_set_texture_packs, sl_render_set_mipmaps, sl_render_set_anisotropy,
   sl_render_set_lod_bias, sl_render_set_bloom, sl_render_set_ambient_occlusion, sl_render_set_lighting,
   sl_render_set_dynamic_resolution, sl_render_set_ui_scale and sl_render_set_post return SL_ERROR_BUSY, and
   sl_render_set_draw_scale does while sonar.video.dynamic_resolution is on. Afterwards the sink keeps what it
   followed last, the count and the switches with the rest, and the calls work again: sl_render_set_post replaces the
   chain whole, supersampling's averaging with it. Other windows show the target letterboxed, and the null sink
   follows nothing.

   The fullscreen keys. While a window is bound, and unless the window system started with
   SL_WINDOW_INIT_NO_FULLSCREEN_KEYS, a press of F11, or of Return or keypad Enter while either Alt key is held,
   does what sl_window_toggle_fullscreen does (below). It sets sonar.video.mode: to windowed when the platform reports
   the window fullscreen now, and otherwise to the last fullscreen mode the platform took for the bound window since the
   window system started, borderless until it has taken one, so a refused exclusive is not asked for again. When the
   setting already holds that mode, which no watch sees as a change, the press applies it to the window at once: after a
   window manager's own switch, or after the platform refused the mode the setting holds. The press reaches neither the
   overlay nor input, so Alt+Return never presses what Return is bound to; its release reaches input. The window system
   follows the modifier keys from the key events it sees and forgets them when a window loses focus.

   The pointer is hidden while the bound window is fullscreen and the overlay takes no input (it is hidden or not
   running), and shown otherwise, as each pump ends.

   SL_ERROR_NOT_INITIALIZED while the window system is stopped, SL_ERROR_INVALID_ARGUMENT for a stale window, and
   a registration's error (sl_settings_register) or the watch's (sl_settings_add_watch) as it comes. A call after
   one that failed keeps the settings that one registered, registers the rest and installs the watch, which is
   never installed twice. Main thread. */
SL_API sl_result sl_window_settings_bind(sl_window window);

/* What the fullscreen keys do (sl_window_settings_bind): sonar.video.mode to windowed when the platform reports the
   bound window fullscreen, otherwise to the last fullscreen mode the platform took for it. For a port's own key, a
   menu's item or its input hook. SL_ERROR_NOT_INITIALIZED while the window system is stopped, SL_ERROR_NOT_FOUND
   while no window is bound, and the setting's error (sl_settings_set_choice) as it comes. Main thread. */
SL_API sl_result sl_window_toggle_fullscreen(void);

SL_EXTERN_C_END

#endif
