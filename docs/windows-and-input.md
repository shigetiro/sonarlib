# Windows and input

The window system (`sonar/window.h`) opens windows, finds displays and runs the main loop's events. The input module
(`sonar/input.h`) turns device events into the GameCube controller state the game reads, and records and replays it.
Neither models the console's video or serial hardware. The window's `sonar.video.*` settings are in
[Video settings](video-settings.md).

## The window system

The window system runs on SDL3, but no library header exposes an SDL type, so a port never includes SDL. Start it
after `sl_init`; `sl_window_shutdown` or `sl_shutdown` stops it and destroys every window.

```c
sl_window_init_desc wdesc = {SL_SIZE(sl_window_init_desc)};
if (sl_window_init(&wdesc) != SL_OK)
    return 1; /* SL_ERROR_UNSUPPORTED: no video driver started */
```

`video_driver` picks the platform's driver by name over `SDL_VIDEO_DRIVER`. Gamepads are optional: windows work when
they can't start. A build with `SONAR_WITH_SDL3=OFF` has no window system, and the rest of the library runs headless.

Every function in `sonar/window.h` is main-thread only, because SDL requires windows and events there on macOS.

`sl_display_list` lists the connected displays, primary first, and `sl_display_get_info` reads one's area, pixel
mode, refresh rate and content scale. SDL 3.4 doesn't report variable refresh rate, so `vrr` is always
`SL_DISPLAY_VRR_UNKNOWN`.

## Opening a window

```c
sl_window_desc desc = {SL_SIZE(sl_window_desc)};
desc.title = "My port";
desc.flags = SL_WINDOW_MAXIMIZED;
sl_window window = sl_window_create(&desc);
if (!window.id)
    return 1;
```

`sl_window_create` opens and shows the window, or returns the zero handle when it can't (at most `SL_WINDOW_MAX`
windows). A zeroed `sl_window_desc` opens a 1280 by 960 window on the primary display with vsync. The flags ask for a
fixed size, a position (`SL_WINDOW_AT_POSITION`), a maximized start, no high-DPI drawing, or a virtual window with no
platform window at all, for tests ([Testing a port](testing.md)).

`SL_WINDOW_REMEMBER` opens the window where the player left it last time. Each presented frame records the windowed
size, the position, whether it's maximized and the display's name in hidden settings, `sonar.window.*`, which the
settings file saves with the rest. The next create with the flag reads them back, and the window opens in the mode
`sonar.video.mode` holds, so it doesn't open windowed and then switch. Load the settings file before the create.
The restore falls back safely. A window left partly off its display opens moved just enough to be whole on it. A
position whose middle is off every connected display opens the window centered on the remembered display, and a
display that is no longer connected opens it on the asked one. A remembered size bigger than its display opens at
the desc's size, and any size that still doesn't fit shrinks to nine tenths of the display. A Wayland desktop never
reports positions, so there only the size, the maximized state and the display are remembered. Leave the flag off
for a run whose size comes from the command line.

`sl_window_set_size`, `sl_window_set_position`, `sl_window_set_mode`, `sl_window_set_pacing` and
`sl_window_set_icon` change an open window. Size and position are requests the platform may adjust, and a Wayland
desktop refuses positions. Exclusive fullscreen uses the display's desktop resolution and rate; it never switches
modes. A window bound to the video settings should change its mode and pacing through `sonar.video.mode` and
`sonar.video.pacing` instead, so the settings file keeps them.

`sl_init_desc.app_id` is the desktop ID, a reverse-domain name such as `org.example.Game`. It is the Wayland app ID and
the X11 window class, so the desktop matches windows to `org.example.Game.desktop` and may show that entry's icon
instead of `sl_window_set_icon`'s.

`sl_window_get_info` gives the window's state: its size in screen coordinates and in pixels (rendering uses
`pixel_width` and `pixel_height`), mode, display, focus, and `close_requested`. The library never closes a window
itself; what a close request means is the port's choice. `sl_window_quit_requested` turns nonzero once the platform
asks the program to quit. The library doesn't pause the game when the window loses focus; a port that wants that calls
`sl_clock_pause` and `sl_clock_resume`.

## The main loop

In game-thread mode the game runs on its own thread, and the main thread pumps events and presents:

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

`sl_window_pump` drains the platform's events, routes them and calls `sl_input_update`; call it once per iteration. It
drains only when the next input deadline is near, so each event reaches its deadline's partition at any frame rate.
`sl_window_frame_begin` applies pending settings, waits as the pacing requires and returns the present's time, and
`sl_window_alpha` gives the blend for that time. In callback mode `sl_runtime_run` makes these calls itself through
`sl_loop_desc.window`. [Ticks, frames and interpolation](time-and-frames.md) covers the loop modes,
[input timing](time-and-frames.md#input-timing) and the [pacing modes](time-and-frames.md#pacing-modes).

## How events are routed

Each keyboard, mouse button and gamepad event goes through these steps in order:

1. The port's input hook, if one is installed.
2. The fullscreen keys, while a window is bound to the video settings
   ([The fullscreen keys](video-settings.md#the-fullscreen-keys)).
3. The overlay, while it runs.
4. Input, which turns it into the game's controller state.

A press or gamepad axis taken by the hook or the overlay goes no further. A release always reaches input, so a key held
as the overlay opens is let go. While the overlay takes the keyboard or gamepads (`sl_ui_wants_input`), input sees
them released; when it stops, input gets what each device holds then, without the press that closed the overlay. The
pointer, the wheel, typed text and focus go to the overlay alone. The game reads keys only through bindings and has no
text input.

The input hook is for a port's own keys, such as a screenshot key or a gamepad chord:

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

A nonzero return takes a press; it's ignored for releases and axes. The hook runs inside `sl_window_pump`, so it may
set settings, call `sl_ui_toggle` or `sl_window_toggle_fullscreen`, or install another hook, but it must not pump,
destroy a window, or stop the window system, input or the library.

## Input

Input turns device events into the state of virtual controllers. Bindings map device inputs onto a profile's controls
(the GameCube's is the only profile), and the game reads each port as of a deadline: the tick's scheduled start or the
retrace's. An event belongs to the first partition whose deadline is at or after its timestamp, so the same physical
input gives the same ticks at any display rate.

```c
sl_input_desc idesc = {SL_SIZE(sl_input_desc)};
idesc.port_count = 4;
if (sl_input_init(&idesc) != SL_OK)
    return 1;
sl_input_settings_bind(); /* sonar.input.rumble, sonar.input.seats */
```

`sl_input_init` and `sl_window_init` may start in either order. How devices take ports is the seating
(`sl_input_set_seating`). By plug, input's own default, keyboards and mice join `keyboard_port` (port 0 by default, so
port 0 reads as connected whenever a keyboard is present), and a new gamepad takes the lowest port without a gamepad. By
press, which `sonar.input.seats` makes the default once bound, no device has a port until it presses Start, or a
keyboard Enter: that press takes the lowest port with no device and reaches the game, so whatever presses first is
player 1 with no setup, and the overlay names the player. Until someone plays, any button or key the device's bindings
on port 0 read, such as A or Space, takes port 0 the same way, so one player never has to join; after that, a new player
joins with Start or Enter. Keyboards and mice join the port a keyboard claimed. Either way, a gamepad that reconnects
returns to its old port by its persistent ID while the port waits for it; a press gives a waiting port away only when no
other is free. `sl_input_port_swap` makes two players change places and `sl_input_device_set_port` moves one device;
each port keeps its own bindings. A device script picks its own seating (`seats press`), plug without one, so scripts
and replays stay as they were. A program with its own platform layer reports devices and events with
`sl_input_device_add`, `sl_input_device_remove` and `sl_input_device_event`, and calls `sl_input_update` once per
iteration. `sl_input_device_list` and `sl_input_device_get_info` give the devices in the order they came, each with its
port and the name and product it was added with, for a page that shows them.

### Controllers

The window system takes every controller SDL's gamepad layer knows, with SDL's HIDAPI drivers on: Xbox, PlayStation
3, 4 and 5, Switch Pro and Joy-Cons, GameCube adapters and the many in SDL's mapping database. Controls follow their
position, not their letters, so a GameCube controller's big A is A, its small B is B, and on any other pad the south
face button is A and the west one B. A controller may come and go at any time; the overlay shows a notice naming it
and its port. Mappings for a model SDL doesn't know come from `SDL_GAMECONTROLLERCONFIG` and from
`gamecontrollerdb.txt` in the config directory (`SL_USER_DIR_CONFIG`), one line each in SDL's format and read at
`sl_window_init`; a line whose `platform:` names another system is skipped. A joystick with no mapping drives nothing,
and the overlay says so. A GameCube controller's motor coasts at `SL_INPUT_RUMBLE_STOP` and brakes at
`SL_INPUT_RUMBLE_HARD_STOP`, as on the console; other pads simply stop.

### Reading pads

The runtime begins each tick's and retrace's partition itself. The game reads a port in one of two views:
`SL_INPUT_VIEW_TICK` for games that read their pads once a frame, and `SL_INPUT_VIEW_RETRACE` for retrace callbacks
and loops that wait for retraces.

```c
sl_input_gc_pad pad;
if (sl_input_gc_read(0, SL_INPUT_VIEW_TICK, &pad) == SL_OK && pad.connected) {
    if (pad.pressed & SL_INPUT_GC_BUTTON_A)
        start_jump();
    walk(pad.stick_x, pad.stick_y);
}
```

`sl_input_gc_pad` holds the values of the SDK's `PADStatus`, with `buttons` in `PADStatus.button`'s bit layout. A pad
with no device reads `connected` 0 and everything else 0. `buttons` is the state at the deadline; `pressed` and
`released` hold every change during the partition, so a tap shorter than a partition still shows.

The tick view may be read on the thread that drives ticks, on a game thread holding the CPU token, or in a retrace
callback; the retrace view only in a retrace callback or on a game thread holding the token
([Threads, time and memory](threads-and-memory.md)).

### The SDK's PAD calls

A port doesn't rewrite the game's pad code. The Dolphin SDK kit defines `PADInit`, `PADRead`, `PADControlMotor` and the
rest under their own names, so game code and wrappers such as JSystem's `JUTGamePad` stay as decompiled. The calls go
to the pad kit, `kits/gc/pad`, which reads input and fills `PADStatus`. Nothing models the serial interface: `SIProbe`
reports a standard controller where the pad kit reads one, and every SI transfer fails as to an empty channel.

`PADRead` reads the retrace view, for games that read pads from a retrace callback. A game that reads them once a frame
sets `sl_dolphin_sdk_desc.pad_tick_view`. Analog A and B read 0. `PADControlMotor` goes to `sl_input_rumble`, and
`PADReset` and `PADRecalibrate` do nothing, since bindings own calibration. A port without the SDK kit calls the pad
kit's `sl_pad_read` and `sl_pad_control_motor` directly.

### Bindings

Each port starts with its profile's defaults:

| GameCube control | Gamepad | Keyboard |
|---|---|---|
| A, B, X, Y | South, West, East, North | Space, Left Shift, E, Q |
| Z, Start | right shoulder, Start | R, Return or the keypad's Enter |
| D-pad | D-pad | arrow keys |
| Main stick, C stick | left stick, right stick | W A S D, I J K L |
| L, R triggers | left, right trigger | 1, 3 |

A binding drives one control from up to `SL_INPUT_MAX_COMBO` device inputs; a button, stick direction or trigger with
several is active while all are held. Several bindings may drive one control: buttons are ORed, and the stick or trigger
pushed furthest wins. This adds the keyboard's Z key to Z:

```c
sl_input_binding bindings[SL_INPUT_MAX_BINDINGS];
uint32_t count = sl_input_default_bindings(SL_INPUT_PROFILE_GAMECUBE, bindings, SL_INPUT_MAX_BINDINGS);
const sl_input_binding z_key = {SL_INPUT_CONTROL_BUTTON(SL_INPUT_GC_BIT_Z), 0,
                                {{SL_INPUT_SOURCE_KEY, 0, SL_INPUT_KEY_Z}}};
bindings[count++] = z_key;
const uint64_t now = sl_runtime_is_running() ? sl_runtime_time_ns() : sl_time_now_ns();
sl_input_port_set_bindings(0, bindings, count, now);
```

A device can also have bindings of its own, which it keeps on whichever port it takes, while the port's serve every
other device: `sl_input_device_set_bindings` sets them for a profile, and `SL_INPUT_PROFILE_NONE` gives the device the
port's again. Once `sl_input_settings_bind` ran, they are kept in `sonar.input.layout.<profile>.<device>`, a hidden
setting the device is named in by its product (SDL's GUID, one for each model of controller), else its name, else its
kind, so the same model of controller has them again after a restart and on any port. Each is a line of text, which
`sl_input_bindings_to_text` writes and `sl_input_bindings_from_text` reads, so a player can copy one out or paste one
in:

```text
a=pad:east b=pad:south start=pad:start stick=axis:left-x+axis:-left-y z=key:j+key:k,toggle
```

A word is a control, `=`, and one source or several joined by `+`, then `,toggle` for a button that toggles. The
GameCube's controls are `a`, `b`, `x`, `y`, `z`, `l`, `r`, `start`, `up`, `down`, `left` and `right`, the sticks `stick`
and `substick` (X from the first source, Y from the second) with their directions `stick-up` to `substick-right`, and
the triggers `trigger-l` and `trigger-r`. A source is `pad:` a gamepad button, `axis:` a gamepad axis with `-` to turn
it over, `key:` a key, each by the names device scripts use ([File formats](file-formats.md#device-scripts)) or by
number, or `mouse:` a mouse button's number. A value the file or the command line changes reaches the devices at the
next `sl_input_update`; one that does not read is logged and leaves the device as it was. Port bindings are not saved: a
port that lets the player change them keeps them itself.

The GameCube profile shapes sticks as a real controller reports them: a radial deadzone and saturation, a round or
octagonal gate, about 101 counts at full for the main stick and 92 for the C stick (Dolphin's averages of genuine
controllers), and the calibrated origin's offset. `sl_input_port_set_stick` and `sl_input_port_set_trigger` change
them; the header gives the defaults.

`sl_input_rumble` takes the console's start, stop and hard-stop commands from any thread and reaches the devices at the
next `sl_input_update`, scaled by `sonar.input.rumble`. Bind the setting again after each `sl_input_init`.

## Recording and replay

A recording holds the input partitions the game saw, so a replay gives the game exactly the same input. Its start
block holds the program's and library's versions, the mounted packages, the OS model's starting calendar, every tick
setting in effect and its later changes, the port's own bytes such as a random seed, and, with a save store given,
every save.

`sl_input_record_start` starts a recording on the game side, and its `write` callback receives the bytes in order as
each tick and retrace begins. `sl_input_record_stop` ends it at the next tick boundary. A program that crashes or is
killed has written everything up to the partition it was in, as long as the callback writes straight to the file. Such
a recording has no end record but still replays to its last whole record, so a port can record every run and replay
a failure. `sl_input_replay_read_info` reports it with `complete` 0.

To replay, a port reads the start block with `sl_input_replay_read_info`, starts the OS model at the recorded calendar
and applies its own data. It seeds an empty memory save store with `sl_input_replay_import_saves`, so the replay never
touches the player's saves. Then `sl_input_replay_start` replaces live input with the recorded partitions until the
last recorded tick. Recorded tick settings apply through the settings' replay layer
([Replays](settings-and-overlay.md#replays)). A recorded package not mounted with the same importer, version and tables
gives `SL_ERROR_VERSION_MISMATCH`.

The `sl-replay` development tool builds a recording from a script and prints one, and tests can drive input from
device scripts (`sonar/dev/input_script.h`); see [Testing a port](testing.md) and [Files and saves](files-and-saves.md).

## What is not tested

The window tests run on SDL's dummy video driver and on virtual windows. Icons, maximized windows, placement and
exclusive fullscreen on a real desktop are not tested. Input is tested through a synthetic backend, not real
controllers.
