// The platform backend: windows, displays, the platform's event queue and gamepads, behind neutral types so that
// nothing above it names SDL (architecture.md, rule 7). The runtime's window system (src/core/runtime/window.cpp)
// is its one user; it turns these events into window state and input.h calls, so the backend never links core.
//
// Two builds: SDL3 (sdl3/sdl3_platform.cpp), and none (null_platform.cpp), where init fails with
// SL_ERROR_UNSUPPORTED and the rest of the library runs headless.
//
// Times are on the host clock (sl_time_now_ns). Ids: a window is SDL's window id and a display SDL's display id,
// both nonzero; a device is its backend id as input.h's sl_input_device_desc carries it.
//
// Threads: the main thread only, between init and shutdown. Never throws; nothing allocates per event.
#pragma once

#include <sonar/base/rate.h>
#include <sonar/base/result.h>
#include <sonar/input.h>

#include <cstdint>

namespace sonar::platform {

// ---- Lifetime -----------------------------------------------------------------------------------------------------

// Starts video and, when it can, gamepads. video_driver forces a driver by name; null leaves the choice to the
// environment. SL_ERROR_UNSUPPORTED when no video driver starts or the build has no platform.
sl_result init(const char* video_driver);
// Closes every gamepad and window still open and stops the platform.
void shutdown();

// ---- Displays -----------------------------------------------------------------------------------------------------

struct DisplayInfo {
    char name[64];
    int32_t x, y;
    uint32_t width, height;
    uint32_t pixel_width, pixel_height;
    sl_rate refresh; // {0, 0}: unknown
    float content_scale;
    uint8_t vrr; // sl_display_vrr
};

// Writes up to cap displays, the primary first, and returns how many are connected. Allocates inside SDL: not for
// every frame.
uint32_t displays(uint32_t* out, uint32_t cap);
uint32_t primary_display();
bool display_info(uint32_t display, DisplayInfo* out);

// ---- Windows ------------------------------------------------------------------------------------------------------

enum class WindowMode : uint8_t { windowed, borderless, exclusive };

struct WindowDesc {
    const char* title;
    uint32_t width, height; // screen coordinates
    WindowMode mode;
    uint32_t display; // nonzero
    bool high_dpi;
    bool resizable;
};

struct WindowState {
    uint32_t width, height;
    uint32_t pixel_width, pixel_height;
    float pixel_density;
    WindowMode mode;
    uint32_t display; // 0 when the platform cannot tell
    bool focused;
    bool minimized;
};

// Opens and shows a window; 0 on failure, logged.
uint32_t create_window(const WindowDesc& desc);
void destroy_window(uint32_t window);
// Fullscreen on another display moves the window there first. SL_ERROR_UNSUPPORTED when the platform refuses.
sl_result set_window_mode(uint32_t window, WindowMode mode, uint32_t display);
bool window_state(uint32_t window, WindowState* out);
// The window's native handle for the GPU layer (src/gpu), opaque above the platform; null for no such window.
void* native_window(uint32_t window);

// ---- Events -------------------------------------------------------------------------------------------------------

enum class EventKind : uint8_t {
    device_added,     // device, device_kind, caps, persistent_id
    device_removed,   // device
    input,            // device, input
    window_close,     // window: the player asked to close it
    window_display,   // window: it moved to another display, or its display's scale changed
    displays_changed, // a display was added, removed, or changed its mode
    quit              // the application was asked to quit
};

struct Event {
    EventKind kind;
    uint32_t window;
    uint64_t device;
    sl_input_device_kind device_kind;
    uint32_t caps;
    uint64_t persistent_id;
    sl_input_event input; // time_ns on the host clock
};

// Gathers the platform's pending events and writes up to cap of them, in order; call again while it returns cap.
// Input times are converted from SDL's clock to the host's with an offset sampled once per call: each event keeps
// its age as of the call. The keyboard and the mouse are each one device, added at the first poll.
uint32_t poll(Event* out, uint32_t cap);

// Writes what the device holds now, as input events at time_ns, up to cap, and returns how many it wrote: for a
// device joining input after it was added. Keys and buttons held, and gamepad axes away from rest.
uint32_t device_snapshot(uint64_t device, uint64_t time_ns, sl_input_event* out, uint32_t cap);
// Runs both of a gamepad's motors at intensity, 0 to 1; 0 stops them. Keeps them running until changed: SDL's
// longest rumble is about a minute, so poll renews it.
void rumble(uint64_t device, float intensity);

// ---- The window surface -------------------------------------------------------------------------------------------

// A window's software surface, presented black: what presentation runs on until the render module (M2) brings
// swapchains. Bits of swap modes, as the presenter numbers them.
inline constexpr uint32_t swap_fifo = 1;
inline constexpr uint32_t swap_mailbox = 2;
inline constexpr uint32_t swap_immediate = 4;

// The swap modes the window's surface supports: immediate always, FIFO where SDL can set the surface's vsync.
uint32_t surface_swap_modes(uint32_t window);
// One of surface_swap_modes. False when the platform refused.
bool surface_set_swap(uint32_t window, uint32_t swap);
// Presents the surface, black. False when the platform failed.
bool surface_present(uint32_t window);
// Drops the window's surface, so a GPU swapchain can take the window; surface_swap_modes makes a new one. False
// when no swapchain may take the window after its surface, which then must not be tried.
bool surface_release(uint32_t window);

} // namespace sonar::platform
