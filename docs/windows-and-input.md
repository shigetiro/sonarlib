# Windows and input

This page covers the window system in `sonar/window.h` and the input module in `sonar/input.h`. It explains how a port
opens windows, finds displays and runs its main loop, and how events go to a port's own keys, the overlay and the
game. Then it covers controllers: devices and ports, bindings, the GameCube stick and triggers, rumble, and recording
and replaying input. These are native modules of the library, not models of the console's video or serial hardware.
The window's `sonar.video.*` settings have a page of their own, [Video settings](video-settings.md).

## The window system

The window system runs on SDL3. No type in the library's headers comes from SDL, so a port never includes it. Start
the window system after `sl_init`:

```c
sl_window_init_desc wdesc = {SL_SIZE(sl_window_init_desc)};
if (sl_window_init(&wdesc) != SL_OK)
    return 1; /* SL_ERROR_UNSUPPORTED: no video driver started */
```

`sl_window_shutdown` stops it, and so does `sl_shutdown`. Stopping it destroys every window and removes its devices
from input.

| `sl_window_init_desc` field | Default | Meaning |
|---|---|---|
| `video_driver` | the environment's choice, else the platform's default | the platform's video driver by name, such as `x11`, `wayland`, `windows` or `cocoa`; it overrides the `SDL_VIDEO_DRIVER` environment variable |
| `flags` | none | `SL_WINDOW_INIT_NO_FULLSCREEN_KEYS`: F11 and Alt+Return are keys like any other |

Gamepads are optional: when they cannot start, windows still work. A build with `SONAR_WITH_SDL3=OFF` has no window
system. There `sl_window_init` returns `SL_ERROR_UNSUPPORTED`, and the rest of the library works headless.

Every function in `sonar/window.h` is for the main thread, since SDL requires windows and events there on macOS.

## Displays

`sl_display_list` writes the connected displays, the primary first, and returns how many there are.
`sl_display_get_info` reads one display's current state from the platform:

| `sl_display_info` field | Meaning |
|---|---|
| `name` | UTF-8, cut to `SL_DISPLAY_NAME_SIZE` bytes |
| `x`, `y`, `width`, `height` | the display's area on the desktop, in screen coordinates |
| `pixel_width`, `pixel_height` | the current mode, in pixels |
| `refresh_rate` | the current mode's rate as an exact `sl_rate`; `{0, 0}` when unknown |
| `content_scale` | the desktop's UI scale: 1 at 96 DPI on Windows, 2 on a Retina display |
| `vrr` | whether the display follows presents with a variable refresh rate |

A display handle stays valid while the display is connected; after that, `sl_display_get_info` returns
`SL_ERROR_NOT_FOUND`. SDL 3.4 reports variable refresh rate nowhere, so `vrr` is always `SL_DISPLAY_VRR_UNKNOWN`.

## Opening a window

```c
sl_window_desc desc = {SL_SIZE(sl_window_desc)};
desc.title = "My port";
desc.flags = SL_WINDOW_MAXIMIZED;
sl_window window = sl_window_create(&desc);
if (!window.id)
    return 1;
```

`sl_window_create` opens the window, shows it and returns its handle. It returns the zero handle when the window
system is stopped, `SL_WINDOW_MAX` (8) windows are open, the descriptor is invalid or the platform refuses.
`sl_window_destroy` closes a window.

| `sl_window_desc` field | Default | Meaning |
|---|---|---|
| `title` | `sonarlib` | UTF-8 |
| `width`, `height` | 1280 by 960 | the windowed size in screen coordinates; with only `width` given, `height` is `width * 3 / 4` |
| `mode` | windowed | `SL_WINDOW_WINDOWED`, `SL_WINDOW_BORDERLESS` or `SL_WINDOW_EXCLUSIVE` |
| `display` | the primary display | where the window opens |
| `flags` | none | see below |
| `pacing` | VSync | how presents are paced; see [pacing modes](time-and-frames.md#pacing-modes) |
| `frame_limit` | the display's refresh rate | the limiter's target rate |
| `x`, `y` | centered on `display` | the top-left corner, with `SL_WINDOW_AT_POSITION` |

| Flag | Effect |
|---|---|
| `SL_WINDOW_NO_HIGH_DPI` | render at the logical size on high-DPI displays and let the platform scale it up |
| `SL_WINDOW_FIXED_SIZE` | the player cannot resize the window |
| `SL_WINDOW_AT_POSITION` | open with the top-left corner at `x`, `y` in desktop coordinates, the space of `sl_display_info`'s `x` and `y`; a fullscreen mode fills the display that corner is on |
| `SL_WINDOW_MAXIMIZED` | open maximized where the desktop allows it; `width` and `height` are the size when restored |
| `SL_WINDOW_VIRTUAL` | no platform window, only an image in memory, for tests; see [Testing a port](testing.md) |

No resize, by the player or by `sl_window_set_size`, makes a window smaller than 320 by 240 screen coordinates, or
than its descriptor's size where that is smaller.

### Size, position and icon

These calls change an open window. Size and position are requests: the window takes them, or what the platform
allows, when the platform applies them, and `sl_window_get_info` shows them from then. A fullscreen or maximized
window ignores both.

| Function | Does |
|---|---|
| `sl_window_set_size` | resizes the window, in screen coordinates |
| `sl_window_set_position` | moves its top-left corner, in desktop coordinates; a Wayland desktop places windows itself and refuses it |
| `sl_window_set_icon` | gives it an icon: RGBA8, straight alpha, top row first, copied |
| `sl_window_set_mode` | switches between windowed, borderless and exclusive on a display |
| `sl_window_set_pacing` | sets the pacing and the limiter's rate |

Borderless fullscreen keeps the desktop's own mode. Exclusive fullscreen owns the display, at the display's desktop
resolution and rate; it never switches to another resolution. Going fullscreen on another display moves the window
there first. `sl_window_set_mode` returns `SL_ERROR_UNSUPPORTED` when the platform refuses the mode.

A port whose window is bound to the video settings changes the mode and the pacing through `sonar.video.mode` and
`sonar.video.pacing` instead, so the settings file keeps them. While a window is bound, F11 and Alt+Return toggle
fullscreen; see [the fullscreen keys](video-settings.md#the-fullscreen-keys).

### The program's name and desktop ID

Three `sl_init_desc` fields name the program to the desktop:

| Field | Use |
|---|---|
| `app_name` | the program's name, which the desktop may show, as for its audio streams |
| `port_version` | the program's version, given to the platform with the others |
| `app_id` | the desktop ID, a reverse-domain name such as `org.example.Game` |

The desktop ID is the Wayland app ID and the X11 window class. The desktop matches the program's windows to a desktop
entry by it, and takes the entry's icon and settings from there, so name the entry after it:
`org.example.Game.desktop`. A Wayland desktop may show that entry's icon instead of the one `sl_window_set_icon` gave.
An ID that is not two or more dot-separated parts of ASCII letters, digits, `_` and `-`, none empty or starting with
a digit, or longer than 255 bytes, is logged by `sl_init` and ignored.

### Window state

`sl_window_get_info` fills an `sl_window_info`. Its main fields:

| Field | Meaning |
|---|---|
| `width`, `height` | the window's size in screen coordinates |
| `pixel_width`, `pixel_height` | the drawable size in pixels, which rendering uses |
| `pixel_density` | pixels per screen coordinate |
| `mode`, `display`, `refresh_rate`, `vrr` | as the platform reports them now |
| `pacing`, `frame_limit` | the pacing asked for, and the limiter's rate in effect after fallbacks |
| `focused`, `minimized`, `maximized` | nonzero while the window is so |
| `close_requested` | the player asked to close the window |
| `present_wait` | nonzero when presents wait for the display |
| `x`, `y` | the top-left corner; 0, 0 where the platform does not say, as on Wayland |

The library never closes a window on its own: what `close_requested` means is the port's choice.
`sl_window_quit_requested` turns nonzero once the platform asks the program to quit: the last window closed, a
signal, or the OS's quit command. The library does not pause the game when the window loses focus. A port that wants
that calls `sl_clock_pause` and `sl_clock_resume` from `sonar/runtime.h`.

## The main loop

In game-thread mode the game runs on its own thread, and the main thread pumps events and presents. A loop with the
overlay looks like this:

```c
sl_ui_frame_desc ui = {SL_SIZE(sl_ui_frame_desc)};
ui.window = window;
while (!sl_window_quit_requested()) {
    sl_window_pump();
    const uint64_t present_ns = sl_window_frame_begin(window); /* waits as the pacing requires */
    const float alpha = sl_window_alpha(window, present_ns);
    sl_render_present(alpha);
    sl_ui_frame(&ui);
    sl_window_present(window, alpha);
}
```

| Function | Does |
|---|---|
| `sl_window_pump` | drains the platform's events, routes them, then calls `sl_input_update`; once per iteration |
| `sl_window_frame_begin` | applies pending frame settings, waits as the pacing requires and returns the frame's presentation time |
| `sl_window_alpha` | the blend factor for that time, or 1 while interpolation is off |
| `sl_window_present` | presents the frame and records it |
| `sl_window_frame_records` | the latest presented frames' times, up to `SL_WINDOW_FRAME_RECORDS` |

`sl_window_pump` drains the platform's queue only when the next input deadline is near, so every event delivered
before a deadline reaches that deadline's partition at any frame rate. [Ticks, frames and
interpolation](time-and-frames.md) covers the loop modes, [input timing](time-and-frames.md#input-timing), the pacing
modes and the frame records. In callback mode, `sl_runtime_run` can call these window functions itself through
`sl_loop_desc.window`.

## How events are routed

Each keyboard, mouse button and gamepad event that `sl_window_pump` drains goes through these steps in order:

1. The port's input hook, if one is installed.
2. The fullscreen keys, while a window is bound to the video settings.
3. The overlay, while it runs.
4. Input, which turns it into the game's controller state.

A press that the hook or the overlay takes goes no further. A gamepad axis the overlay takes goes no further either.
A release always reaches input, so a key held as the overlay opens is let go.

While the overlay takes the keyboard or the gamepads (`sl_ui_wants_input`), input sees them let go: as the overlay
starts taking them, input gets a release for every key and button it holds and every axis at rest. As the overlay
stops, input gets what each device holds then, without the press that closed the overlay. The pointer, the wheel,
typed text and window focus go to the overlay alone; the game never sees them.

Without the overlay, or while it is hidden, every event reaches input except the presses the hook takes, the
fullscreen keys and the overlay's toggle key. The pointer is hidden while the bound window is fullscreen and the
overlay takes no input.

### The input hook

The input hook is for a port's own keys: a screenshot key, a chord of gamepad buttons, or its own fullscreen key.

```c
static int port_keys(void* user, const sl_window_input_record* record) {
    (void)user;
    if (record->event.type == SL_INPUT_EVENT_KEY && record->event.code == SL_INPUT_KEY_F12 && record->event.value) {
        port_save_screenshot();
        return 1; /* taken: the game never sees this press */
    }
    return 0;
}

sl_window_set_input_hook(port_keys, NULL);
```

The record holds the event as input would get it, the input device, its kind and the modifier keys held
(`SL_WINDOW_MOD_CTRL`, `SL_WINDOW_MOD_SHIFT`, `SL_WINDOW_MOD_ALT` and `SL_WINDOW_MOD_GUI`). A nonzero return takes a
press; the return is ignored for releases and gamepad axes. The hook runs inside `sl_window_pump`, so it may set
settings, call `sl_ui_toggle` or `sl_window_toggle_fullscreen`, and install another hook. It must not pump, destroy a
window, or stop the window system, input or the library. A `NULL` function removes the hook, and the window system
forgets it when it stops.

## Input

The input module turns device events into the state of virtual controllers, which the game reads once a tick or once
a retrace. It has four layers:

| Layer | Does |
|---|---|
| backend | reports devices and their timestamped raw events on the main thread; the window system is the usual one |
| bindings | map device inputs, or combinations of them, onto a port's controls; deadzones apply here |
| profile | the virtual controller the game sees; the GameCube's is the only one |
| partitions | the game reads each port's state as of a deadline: the tick's scheduled start, or the retrace's |

An event belongs to the first partition whose deadline is at or after its timestamp. The partitions depend on event
times and deadlines alone, so the same physical input gives the same ticks at any display rate.

### Starting input

```c
sl_input_desc idesc = {SL_SIZE(sl_input_desc)};
idesc.port_count = 4;
if (sl_input_init(&idesc) != SL_OK)
    return 1;
sl_input_settings_bind(); /* sonar.input.rumble */
```

| `sl_input_desc` field | Default | Meaning |
|---|---|---|
| `port_count` | 4 | controller ports, 1 to `SL_INPUT_MAX_PORTS` (8) |
| `profile` | GameCube | every port's profile |
| `event_capacity` | 4096 | profile events in flight from the main thread to the game |
| `keyboard_port` | port 0 | the port keyboards and mice join; `SL_INPUT_PORT_NONE` for none |
| `backend` | the window system's gamepads | a custom backend's rumble callback |

`sl_input_shutdown` stops input, and so does `sl_shutdown`. The order of `sl_input_init` and `sl_window_init` does
not matter: devices already present join input at the first pump after both have started.

### Ports and devices

With the window system as the backend, every keyboard is one keyboard device, every mouse one mouse device, and each
gamepad a device of its own. Ports are assigned automatically:

- Keyboards and mice join `keyboard_port`. With the default, port 0 reads as connected whenever a keyboard is
  present.
- A gamepad that reconnects returns to the port it left, matched by its persistent ID.
- Another gamepad takes the lowest port with no gamepad, preferring ports that no removed gamepad is waiting for.

A controller port reads as connected while it has a device, and keeps its place for a removed device until it comes
back. `sl_input_device_get_port` gives a device's controller port, and `sl_input_port_device_count` the number of
devices on one.

A program with a platform layer of its own reports devices and events itself with `sl_input_device_add`,
`sl_input_device_remove` and `sl_input_device_event`, calls `sl_input_update` once per main loop iteration, and gives
an `sl_input_backend` whose `rumble` callback drives its motors.

### Reading pads

The runtime begins each tick's and each retrace's partition itself. The game reads a port in one of two views:

| View | State as of | Read it |
|---|---|---|
| `SL_INPUT_VIEW_TICK` | the current tick's deadline | for games that read their pads once a frame |
| `SL_INPUT_VIEW_RETRACE` | the latest retrace's deadline | in retrace callbacks and loops that wait for retraces |

```c
sl_input_gc_pad pad;
if (sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad) == SL_OK && pad.connected) {
    if (pad.pressed & SL_INPUT_GC_BUTTON_A)
        start_jump();
    walk(pad.stick_x, pad.stick_y);
}
```

`sl_input_gc_pad` holds the values of the SDK's `PADStatus`, and `buttons` uses the bit layout of `PADStatus.button`.
The sticks are signed 8-bit, up and right positive, and the triggers 0 to 255. A pad whose port is not connected reads
`connected` 0, the SDK's `PAD_ERR_NO_CONTROLLER`, and every other field 0. `sl_input_read` gives the same state in a
profile-neutral `sl_input_state`.

`buttons` is the state at the deadline, as polling the controller at that instant would return it. `pressed` and
`released` hold every change during the partition, so a tap shorter than one partition shows in them even though
`buttons` no longer has it.

The tick view may be read on the thread that drives ticks, on a game thread holding the CPU token, or in a retrace
callback; the retrace view only in a retrace callback or on a game thread holding the CPU token. [Threads, time and
memory](threads-and-memory.md) explains the CPU token. `sl_input_begin_tick` and `sl_input_begin_retrace` are for
loops the runtime does not drive, and for tests.

### The SDK's PAD calls

A port does not rewrite the game's pad code. The Dolphin SDK glue, `kits/dolphin_sdk`, defines the SDK's `PADInit`,
`PADRead`, `PADControlMotor` and the rest once, under their own names with C linkage, for every port that links it.
Game code that calls them, and wrappers such as JSystem's `JUTGamePad`, stay as the decompilation has them. The glue
is thin: the same calls in every game, passed to the pad kit, `kits/pad`, which reads input and fills the
`PADStatus` layout. It does not emulate the controller's hardware; nothing models the serial interface's registers or
the pad's protocol. The glue's `SIProbe` reports a standard controller on each channel where the pad kit reads one and
no device elsewhere, and every SI transfer fails as one to an empty channel does.

| SDK call | What the glue does |
|---|---|
| `PADInit` | starts the pad kit's four channels, on input's ports 0 to 3 |
| `PADRead` | fills four `PADStatus` from the chosen view; analog A and B read 0 |
| `PADControlMotor` | sends the command to `sl_input_rumble`; a hard stop is a plain stop while the pad spec is below 2 |
| `PADSetSpec` | keeps the spec, which only decides what a hard stop is |
| `PADReset`, `PADRecalibrate` | succeed and do nothing, as input's bindings own calibration |

`PADRead` reads the retrace view, for games that read their pads from a retrace callback or a loop that waits for
retraces. A game that reads them once a frame sets `sl_dolphin_sdk_desc.pad_tick_view` to read the tick view
instead. A button pressed and released within one partition reads as held, so a tap shorter than a retrace is never
lost. A port that does not link the glue calls the pad kit's `sl_pad_read` and `sl_pad_control_motor`, or input
itself. [Kits and formats](kits-and-formats.md) covers the glue and the kits.

### Bindings

Each port starts with its profile's default bindings:

| GameCube control | Gamepad | Keyboard |
|---|---|---|
| A | South | Space |
| B | West | Left Shift |
| X | East | E |
| Y | North | Q |
| Z | right shoulder | R |
| Start | Start | Return |
| D-pad | D-pad | arrow keys |
| Main stick | left stick | W, A, S, D |
| C stick | right stick | I, J, K, L |
| L trigger | left trigger | 1 |
| R trigger | right trigger | 3 |

A binding drives one control from up to `SL_INPUT_MAX_COMBO` (4) device inputs:

| Control | Macro |
|---|---|
| a button | `SL_INPUT_CONTROL_BUTTON(bit)` with `SL_INPUT_GC_BIT_*` |
| a stick, from an axis pair | `SL_INPUT_CONTROL_STICK(n)`: X from `sources[0]`, Y from `sources[1]` |
| a stick pushed fully one way | `SL_INPUT_CONTROL_STICK_DIR(n, dir)` with `SL_INPUT_DIR_*` |
| an analog trigger | `SL_INPUT_CONTROL_TRIGGER(n)`: an axis's value, or full while a digital source is held |

A source is a gamepad button, a gamepad axis, a key (a USB HID usage, `SL_INPUT_KEY_*`) or a mouse button. A button,
stick direction or trigger with several sources is a combination: it is active while all of them are held. An axis
drives a button when it is pushed at least halfway in its `direction`, and a `direction` of -1 inverts an axis that
drives a stick or trigger. Several bindings may drive one control: buttons are ORed, and the stick or trigger pushed
furthest wins. `SL_INPUT_BINDING_TOGGLE` turns a digital control's binding into a toggle that flips at each press.

This adds Z on the keyboard's Z key to the defaults:

```c
sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
uint32_t count = sl_input_default_bindings(SL_INPUT_PROFILE_GAMECUBE, bindings, SL_INPUT_MAX_BINDINGS);
const sl_input_binding z_key = {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_Z), 0,
                                {{SL_INPUT_SOURCE_KEY, 0, SL_INPUT_KEY_Z}}};
bindings[count++] = z_key;
const uint64_t now = sl_runtime_is_running() ? sl_runtime_time_ns() : sl_time_now_ns();
sl_input_port_set_bindings(0, bindings, count, now);
```

`sl_input_port_set_bindings` replaces a port's bindings, at most `SL_INPUT_MAX_BINDINGS` (64), from the given time,
and `sl_input_port_get_bindings` reads them. Bindings live only in memory: the library does not save them, and the
overlay has no page to change them. A port that lets the player rebind keeps the bindings itself.

### Sticks and triggers

The GameCube profile shapes each stick the way a real controller reports it:

1. A radial deadzone and saturation, in device space: deflections at or below the deadzone read as rest, those at or
   past the saturation read as full, and those between rescale from 0.
2. The gate: round by default, or the GameCube's octagonal gate.
3. The deflection in counts: about 101 counts at full for the main stick and 92 for the C stick, the averages of
   genuine controllers that Dolphin measured, rather than the full 127.
4. The calibrated origin's offset, as a controller whose stick rested off-center shifted its values, held to the
   signed 8-bit range.

`sl_input_port_set_stick` sets a port's stick: `deadzone`, `saturation`, `octagonal_gate`, `origin_x` and `origin_y`.
The GameCube defaults are a deadzone of 0.08, a saturation of 0.95, a round gate and a centered origin.

A trigger rescales the same way to 0 to 255. Its digital click, the L or R button bit, is down while the rescaled
travel is at or past `click`. `sl_input_port_set_trigger` sets them; the defaults are a deadzone of 0.03, a saturation
of 0.95 and the click at full travel. A port keeps its stick and trigger settings whatever devices join or leave,
until input stops.

### Rumble

`sl_input_rumble` sets a port's motor with the console's three commands: `SL_INPUT_RUMBLE_START`,
`SL_INPUT_RUMBLE_STOP` and `SL_INPUT_RUMBLE_HARD_STOP`. It may be called from any thread. The latest command per port
reaches the port's rumbling devices at the next `sl_input_update`, scaled by the port's rumble strength. SDL has no
brake, so the window system's gamepads stop the same way for both stops.

`sl_input_settings_bind` registers `sonar.input.rumble`, an integer from 0 to 100 with a default of 100, and sets
every port's strength from it. A restarted input starts every port at full strength, so bind again after each
`sl_input_init`.

### Recording and replay

A recording holds the partitions the game saw, so a replay gives the game exactly the same input. Its start block
holds:

- the program: the app name, port version and package version from `sl_init_desc`, the library's version and the
  build ID;
- the packages the file system has mounted;
- the calendar the console's OS model started at;
- every registered tick setting's value in effect, and each later change at its tick boundary;
- the port's own bytes, such as a random seed;
- with a save store given, every save it holds.

`sl_input_record_start` starts a recording, game side. Its `write` callback receives the bytes in order.
`sl_input_record_stop` ends it at the next tick boundary while the runtime runs, and `sl_input_record_get_state` says
when it has ended and whether every write succeeded.

The callback receives each tick's and each retrace's bytes as it begins. A program that crashes, hangs or is killed
has therefore written the recording up to the partition the game was in, when the callback writes to the file itself
and keeps nothing in a buffer of its own. Such a recording is cut short: it has no end record, and it is still valid.
It replays to its last whole record, which brings a deterministic game back to where it stopped, so a port can record
every run and play a failure again. `sl_input_replay_read_info` gives `complete` as 0 for it, and `tick_count` is the
ticks it holds.

To replay, a port reads the start block with `sl_input_replay_read_info`, starts the OS model at the recorded calendar
and applies its own data. It seeds an empty memory save store with `sl_input_replay_import_saves`, so the replay never
reads or changes the player's saves. Then `sl_input_replay_start` publishes the recorded partitions in place of live
input, and the replay ends by itself after the last recorded tick. The recorded tick settings take effect through the
settings' replay layer; see [Settings and the overlay](settings-and-overlay.md#replays). A recorded package that is
not mounted with the same importer, version and tables gives `SL_ERROR_VERSION_MISMATCH`.

The `sl-replay` development tool, which does not install, builds a recording from a script and prints one. Tests can
also drive input from device scripts in `sonar/dev/input_script.h`, which are outside the stable API.
[Testing a port](testing.md) covers both, and [Files and saves](files-and-saves.md) covers save stores.

### Text input

The platform's text input is on only while the overlay wants the keyboard, for its text fields. The game has no text
input of its own: it reads keys through bindings like any other control.

## What is not tested

The window tests run on SDL's dummy video driver and on virtual windows. Icons, maximized windows, placement and
exclusive fullscreen on a real desktop are not tested. Input is tested through a synthetic backend, not real
controllers.
