# Platform

## Windows and displays

SDL3 provides windows and display information through `include/sonar/window.h`. The SDL code sits in a private backend (`src/platform/`); games never include SDL. sonarlib adds:

- **Window modes.** Windowed, borderless fullscreen, and exclusive fullscreen, with display selection. Exclusive fullscreen uses the display mode closest to the desktop's.
- **High-DPI.** On unless a window opts out. Rendering uses the drawable size (`pixel_width`, `pixel_height`). Logical-to-output mapping is described in [rendering.md](rendering.md).
- **Size.** The player resizes a window unless it opts out (`SL_WINDOW_FIXED_SIZE`), and `sl_window_set_size` resizes one from code: a platform window in screen coordinates, as a request the platform may apply later, change or, for a fullscreen or maximized window, ignore; a virtual window in pixels, at once. Neither makes a platform window smaller than 320 x 240 screen coordinates, or than its size when it opened smaller: swapchains rebuilt at a few pixels while the player drags trip drivers and layers (a lost GPU device on NVIDIA with MangoHud's layer), and nothing can be seen there. The GPU sink's main target follows the window bound to the video settings, in aspect ratio and render scale, from the frame after its size changes, and the game's 2D is placed again with it ([rendering.md](rendering.md), Logical coordinates, resolution and widescreen).
- **Refresh rate.** Read per display as an exact rate, and re-read when the window moves to another display or the displays change. Variable refresh rate is reported as unknown: SDL 3.4 does not report it.
- **Present-mode fallback.** Covered in [time-and-interpolation.md](time-and-interpolation.md).
- **Events.** `sl_window_pump`, on the main thread, takes SDL's events: the keyboard, mouse and gamepads go to the overlay first while it runs, then to input, and window close and quit requests to the port. A press or a gamepad axis the overlay takes goes no further; every release reaches input. While the overlay wants the keyboard or the gamepads, input sees them let go, and when it stops wanting them, input gets what each device holds then, so a key still held as the overlay closes acts at once. The pointer, the wheel, typed text and window focus go to the overlay alone, and text input is on while it wants the keyboard. Input that starts after the devices appeared, or starts again, gets every device at the next pump, with the keys and buttons held at that moment.
- **When a pump drains.** A pump drains SDL's queue only when the next input partition is near: the earlier of the next tick's and the next retrace's deadline within two of the pump's intervals of now on the runtime's clock, the interval being the time since the last pump, taken longer at once and shortened by an eighth a pump. It also drains while no partition is due (the runtime stopped or its clock paused), while the overlay is shown, when input started since the last pump, and at its clock's first pump or after the clock went back. A pump that does not drain still takes a device script's close and runs `sl_input_update`. The last pump before a deadline drains, so every event SDL delivered by then is in its partition, and a game-thread port that pumps at each present drains about once a tick at any presentation rate, where `SDL_PumpEvents` is mostly system calls. Window changes are seen at most one partition later. In callback mode the runtime pumps at or past each deadline, so that pump always drains.
- **Fullscreen keys.** While a window is bound to the video settings (`sl_window_settings_bind`), F11, or Return or keypad Enter with either Alt held, switches it between windowed and the last fullscreen mode the platform took since the window system started, borderless at first, through `sonar.video.mode`: the change applies at the next presented frame. When the setting already holds the mode a press sets, as after a window manager's own switch or a refused `exclusive`, the press applies it at once. The press reaches neither the overlay nor input, so Alt+Return never presses what Return is bound to. The pointer is hidden over the bound window while it is fullscreen and the overlay takes no input.
- **Event times.** SDL stamps events on its own clock. The pump keeps each event's age as of the pump and measures it back from the runtime's clock. The error is the time between two clock reads, well under a millisecond. Before the runtime runs, every event is stamped 0, the runtime's start, so it holds back no later event: input's times only grow.
- **Scripted runs.** While a [device script](#device-scripts) is loaded, the pump adds no host keyboard or gamepad to input, so the script's devices take the ports a player's would.
- **Virtual displays.** A window created with `SL_WINDOW_VIRTUAL` has no platform window: it is an image of a size in pixels that only `sl_window_set_size` changes, on a display of its own with the refresh rate its descriptor gives (60 Hz by default). Each present draws into the image as into a swapchain, and `sl_window_read_pixels` reads the latest one back. It opens nothing on the desktop, even with a real video driver, so tests and port goldens use it ([validation.md](validation.md)). It presents immediately, so VSync paces with the limiter at its refresh rate, on the host clock; a deterministic run that needs no real-time pacing picks `SL_PACING_IMMEDIATE`. A present without `sl_window_frame_begin` is recorded as beginning when it was submitted.
- **No SDL.** A build without SDL3 (`SONAR_WITH_SDL3=OFF`) keeps the API, whose initialization returns `SL_ERROR_UNSUPPORTED`; the rest of core builds and tests headless.

## Input

### Devices

SDL3 gamepads, keyboard, mouse and touch. Devices can be plugged in and removed at any time; ports are assigned automatically, and the player can reassign them.

- **Removal.** A controller removed during play is reported to the game as disconnected, as the console reported a pulled cable, so the game's own handling runs. Reconnecting restores it to the same port.
- **Identity.** A gamepad's persistent id hashes its SDL GUID with its serial number, or its device path when it has none, so the same pad finds its port again after reconnecting.
- **Rumble.** The game's motor commands (start, stop, hard stop) drive the device's rumble, scaled by a strength setting that can be zero. Devices without rumble ignore them. SDL caps one rumble request at about 65 seconds, so the backend renews a running rumble every 30 seconds.
- **Rumble strength.** `sl_input_settings_bind` makes the strength a setting, `sonar.input.rumble`, 0 to 100, which sets every port's strength at once; 0 stops a running rumble at the next update. The strength, and so the setting, may change on any thread. A restarted input starts at full strength, so the port binds again after each `sl_input_init`.

### Virtual controllers

Games see a *virtual controller profile*, never a device. Bindings map device inputs onto profile inputs, and the player can rebind them.

| Profile | Inputs |
|---|---|
| GameCube | A, B, X, Y, Z, Start, D-pad, main stick, C-stick, analog L and R with digital clicks, rumble |
| Wii | Wii Remote (buttons, pointer, motion), Nunchuk, Classic Controller, and the GameCube profile for games that accept it. The pointer maps from the mouse or a gyro. |
| Switch | Pro Controller layout, with Joy-Con pairs as one controller; motion later |

### GameCube stick fidelity

Competitive and timing-sensitive play depends on how stick values reach the game. sonarlib reproduces the console's value range (signed 8-bit around a calibrated origin) and its quantization. An optional octagonal gate restricts a round modern stick to the original's reachable positions. Deadzones apply in device space, before quantization, so the game's own deadzones behave as on hardware.

### Timing, recording and text

- **Timing.** Events carry timestamps and are partitioned per tick and per retrace, as described in [time-and-interpolation.md](time-and-interpolation.md).
- **Recording and replay.** The input stream per tick can be recorded and replayed. Tests use this for goldens and determinism checks, and players can use it for replays where the game is deterministic. A recording holds partitions, not times: what the game saw at each tick and each retrace (`src/core/input/replay.hpp`). It also holds its start: the program, the packages mounted, the calendar os started at, every TICK setting in effect and the port's own bytes, such as a random seed. Each change to a TICK setting is held with the tick boundary it applied at, and a replay gives it back there; while a replay runs, the player's own changes to those settings wait ([settings.h](../include/sonar/settings.h)). A replay is refused when a recorded package is not mounted as it was, and warns when another program recorded it. Tests write their input as [replay scripts](#replay-scripts), which `sl-replay` builds into recordings, or record a run that a [device script](#device-scripts) drives.
- **Text input.** Uses SDL3's text input and on-screen keyboard where available, for games with name entry.
- **Accessibility.** Any profile input can be bound to any device input or combination, and a hold can become a toggle. The post-processing chain has color-vision filters ([rendering.md](rendering.md)). Changes that need game code, such as subtitles or slower timing windows, are port Changes.

Kits map profiles to the SDK's pad reads (`kits/pad`, [decisions.md](decisions.md) D44), which `JUTGamePad`, HSD's pad code and Animal Crossing's `padmgr` all reach. On the GameCube, games often read pads from a retrace callback, a retrace loop such as Animal Crossing's `padmgr`, or an alarm. Those reads sample at each virtual retrace's deadline; a game that reads once per frame samples at the tick deadline. That gives the same values the original saw.

`kits/pad` reads each channel n as port n in the GameCube profile, through `sl_input_gc_read`, and gives it in the SDK's `PADStatus` layout: the profile's buttons, sticks and triggers, as the SDK's analog mode 3 gives them, with analog A and B 0. A read takes one of the two views: the retrace view by default, for games that read from a retrace callback or a retrace loop, or the tick view (`sl_pad_desc.tick_view`), for games that read once per frame. A button pressed and released within the read's partition reads as held in that read and released in the next, so a tap shorter than a retrace is never lost. The motor goes to `sl_input_rumble`.

### Replay scripts

A replay script is a text file of a controller's connections, presses and moves, each at a retrace. `sl-replay build <script> <recording>` builds it into a recording, SLIR version 2 with an empty start block, as `sl_input_replay_start` plays it. The tool is generic: any port's tests write their input as text, in any profile. A recording built from a script needs no device, clock or window, and replays the same headless at any rate.

```
# Start at the title, then A.
ticks 2000
0 0 connect
1000 0 press start 6
1080 0 press a 6
1850 0 move stick-y=-100 8
```

- **Lines.** One statement a line. `#` starts a comment. Words are separated by spaces or tabs; a line may end in CR LF.
- **Directives,** each at most once, before the first timed line:
  - `ticks <n>`, required: the recording holds ticks 0 to n-1. A replay of it ends when tick n begins.
  - `retraces-per-tick <n>`, by default 1: the recording holds retraces 0 to n·R-1.
  - `ports <n>`, 1 to 8, by default 4: the recording's port count, which must equal the replaying module's.
  - `profile <name>`, by default `gamecube`: every port's profile, by its name in lowercase. Every port starts at rest and disconnected in it, as the input module starts.
- **Timed lines,** `<retrace> <port> <action>`, in retrace order. The retrace is a decimal count from the replay's start.
  - `connect` and `disconnect`: the port goes to rest, connected or not, in the profile.
  - `press <button>... <hold>`: each button goes down, and up `hold` retraces later.
  - `move <axis>=<value>... <hold>`: each axis goes to its value, and back to 0 `hold` retraces later.
- **Names** are the profile's (`ProfileDesc`'s tables). The GameCube's buttons are `left`, `right`, `down`, `up`, `z`, `r`, `l`, `a`, `b`, `x`, `y` and `start`; its axes are `stick-x`, `stick-y`, `substick-x`, `substick-y`, `trigger-l` and `trigger-r`.
- **Values are the profile's,** as the game reads them: a stick from its minimum to its maximum, -128 to 127 on the GameCube, with y positive up; a trigger from 0 to its maximum, 255. A trigger's travel and its click are two controls, so a script that wants both writes both.
- **Placement,** as live input places an event at a retrace's deadline: retrace r takes the events at retrace r, and tick k those at retraces up to k·R. For each retrace in order, the tool writes its events, then the marker of tick r/R when R divides r, then the retrace's marker. So an event at a tick's first retrace reaches both views at that tick, and one at another retrace reaches the retrace view first and the tick view at the next tick.
- **At one retrace,** the ends of holds come first, in the order of the lines that began them, then the retrace's lines in order. An event that changes nothing, such as an axis moved to the value it has, is not written.
- **Refused,** with `<script>:<line>: <reason>`:
  - an unknown directive, action, button, axis or profile; a directive after a timed line, or twice; no `ticks`; a line missing a word, or with one too many;
  - a number that is not one; a port of the recording's count or more; `ticks` or `retraces-per-tick` 0, or their product 2^32 or more;
  - a line at an earlier retrace than the line before it; a retrace, or the end of a hold, past the last retrace; a hold below 1;
  - a button pressed while held, or an axis moved while a move holds it; a press or move on a disconnected port; a connected port connected, or a disconnected one disconnected; a connect or disconnect while a hold on the port runs;
  - a value outside its axis's range.
- **Exits.** 0 when the recording is written, with `sl-replay: <recording>: <ticks> ticks, <retraces> retraces, <events> events`. 1 when the script is refused, or a file cannot be read or written, with `sl-replay: <file>: <reason>`; no recording is then left. 2 on wrong arguments. The recording's bytes are the input module's own writer's, written once the whole script is read.

`sl-replay show <recording>` prints a recording of version 1 or 2 as text: the version, the port count and the counts of ticks, retraces and events; then each start chunk (`program`, `packages` and a `package` line each, `calendar`, `sets` and a `set` line each, `port-data`, `saves` and a `save <name> <size> hash <hash>` line each, the hash `sl_hash64` of the save's container bytes in 16 hex digits); then a line an event, `event <n> tick <t> retrace <r> port <p> <control> down|up`, an axis with its value and a connection with its profile, and `settings tick <t> <key>=<value>` for each setting changed at a boundary. An event's tick and retrace are the first that published it. It exits 1 for bytes that are not a recording or a version it doesn't read.

A replay plays in a window as it does headless, paced ([roadmap.md](roadmap.md), step 11c). A window run's input is recorded live from step 11d, which a [device script](#device-scripts) drives in tests. From step 11e a recording carries the saves of the store the port gives `sl_input_record_start`, as they were at the start, and `sl_input_replay_import_saves` seeds a replay's memory store from them ([Saves](#the-save-store)).

### Device scripts

A device script drives a run as a player would, where a replay script writes a recording past the devices: `sl_input_script_load` ([input.h](../include/sonar/input.h)) adds and removes gamepads and keyboards, and presses, releases and moves their controls, at given retraces of a deterministic run. Each step goes through the bindings, the profiles and the ports as a device's event does, so a test of recording records what a player's run would. A script also sets settings at given retraces.

```
# A gamepad, the clock 12 hours on, then Start at the title.
0 0 add gamepad
300 set sonar.system.clock_offset=1749600000000
1000 0 press start
1006 0 release start
```

- **Lines,** a step each: `<retrace> <device> add gamepad|keyboard`, `<retrace> <device> remove`, `<retrace> <device> press|release <control>`, `<retrace> <device> axis <axis> <value>`, `<retrace> set <key>=<value>`, and `<retrace> close`. A device is 0 to 15, the script's own number. Controls and axes are input.h's device names after their prefix, lowercase with hyphens: `south`, `start`, `dpad-up`, `left-x`; `a`, `return`, `space`. `#` starts a comment, CR LF ends a line as LF does, and retraces never decrease from one line to the next.
- **Placement.** The load delivers every device step at once, each stamped at its retrace's virtual time, so it lands in its retrace's partition and its tick's, paced or not, retrace 0 included. A `set` step is made at the boundary of the first tick whose partition takes its retrace, before the TICK settings apply: after that tick's retrace callbacks, and before the game's code for it. A `close` step is made there too, and closes the window as a player's close does: the window system's next pump takes it as the platform's quit, so `sl_window_quit_requested` returns nonzero. Without a window system it does nothing. Neither is a device step.
- **The run.** A script loads on the main thread after `sl_input_init` and before the runtime starts, and stays loaded until input stops. The runtime then runs only deterministic, at the script's video rate. No host device takes a port meanwhile.
- **Refused,** with the line and why: a malformed line, an unknown control, axis or setting, a value out of range, a step on a device not added or an add of one already there, and a retrace before the line before's. A script whose device steps could fill input's queue is refused whole.

## Files

### Virtual file system

| Mount | Contents |
|---|---|
| `game:` | The imported native package for the running port, written by the build's import step ([Packages](#packages)) |
| `disc:` | The user's disc image or extracted disc files, read by the importer and by ports that load some data directly |
| `user:` | Saves, caches, logs. Lives in the platform's per-user data directory. |
| `config:` | The settings file. The platform's per-user config directory (`$XDG_CONFIG_HOME` on Linux); elsewhere the same directory as `user:`. |
| `mods:` | Files from enabled mods, layered over `game:` in load order ([Mods](#mods)) |

### Packages

A package is the single file a port's importer writes from the player's disc ([porting-model.md](porting-model.md), Import). The program mounts it as `game:` with `SL_MOUNT_PACKAGE` and the importer id and version it expects. Its entries are files, the prefixes of their paths are directories, and reads go into the package file in place, from any thread. A mount with `SL_MOUNT_CASE_INSENSITIVE` finds entries under ASCII case folding, as on a host directory, and a host directory or another package mounted later layers over it.

The mount checks the header's hash, the tables' hash and the layout before it succeeds, and each entry's data hash at the entry's first open. A damaged package, or entry, is `SL_ERROR_IO`. A package from a newer format, from another importer id or version, or for another ABI than the running build's (pointer and `long` sizes, byte order) is `SL_ERROR_VERSION_MISMATCH`, and the build imports again. A package is read only: writes, removals, new directories and atomic writes are `SL_ERROR_UNSUPPORTED`. `sl-package` (`tools/package`) lists a package's entries and provenance, verifies everything the mount checks but the importer's id and version, and extracts the entries as files.

### Reads

Reads can be synchronous or asynchronous. Asynchronous reads complete either:

- on the game thread, at the next tick; or
- in interrupt context, matching how console disc callbacks fired.

The kit chooses per middleware: `JKRDvdFile`, HSD's archive loads, `DVDReadAsync` sites. Reads are fast on PC, but completion still never happens before the call returns, because game code was written for callbacks that come later.

### Disc images

The optional `formats/disc` module reads GameCube images (GCM, often named .iso), including trimmed and scrubbed ones, so the importer can read a disc without extracting it first. It reads the header, the system areas and the file system table, and finds files by path without regard to case, as the console's DVD library did. Wii images and the compressed and container formats (RVZ, WIA, GCZ, CISO, WBFS, TGC) are recognized but not read yet; `sl-disc` tells the player to convert them to a plain image with Dolphin or nodtool. `sl-disc` (`tools/disc`) shows an image, verifies it, and extracts it into the `sys/` and `files/` layout that Dolphin and decomp-toolkit read.

## Saves

Ports store saves in a modern store, and can still read and write the original formats ([decisions.md](decisions.md) D36).

### The save store

`sl_save` keeps each save as one file under `user:saves`:

- **Sections.** The game's data, the port's additions, and one section per mod, each with its own version. A port that changes the game (D34) keeps its additions in sections of its own, so the original data keeps its original shape.
- **Metadata.** The port and its build, the mod list, play time, the time of the last save, and an image for the save manager.
- **Atomic writes.** A save is written to a temporary file, flushed, and renamed over the old one. Earlier versions are kept as rolling backups, and a damaged file falls back to the newest good copy.
- **Migrations.** A port registers one function per section version step, so saves from older builds of the port keep loading.
- **Deterministic mode.** Replays and tests use an in-memory store that starts from the save recorded with the replay, so they never read or change the player's saves. A recording holds every save of the store its run started with, each as `sl_save_export` gives its newest good copy, and `sl_input_replay_import_saves` writes them into the store the port opens for the replay, with `SL_SAVE_STORE_MEMORY` ([input.h](../include/sonar/input.h)). A save's time is the virtual clock's, so a replay at its recording's calendar writes the same containers.
- **Cloud sync.** One file per save, written only when the game saves, suits Steam Cloud and similar services.

The game's data section can stay in the console's layout and byte order, converted at the copy by schema-generated converters ([porting-model.md](porting-model.md)). That layout does not depend on host or pointer size, and it exports to an original save file without loss.

### Original formats

`formats/card` reads and writes original save files:

| Format | Use |
|---|---|
| GameCube card files: GCI, one file's directory entry and its 8 KB blocks; GCS and SAV, the same entry and blocks under another header, which `formats/card` reads | Dolphin's GCI folders, the GCI, GCS and SAV files its card manager exports, and the save tools that move saves to and from a console |
| GameCube card images | Dolphin's card images and dumps of real cards: the card header, directory and block table, each with its backup copy and checksums |
| Banners, icons and comments | Shown in the save manager, written on export |
| Wii save files (later) | The plain files a Wii game keeps on its internal storage, in Dolphin's folder layout (`title/<high>/<low>/data`). The console's own export file is encrypted and signed with console keys. sonarlib ships no keys, so that export works only with keys the player supplies. |
| Switch save data (later) | The plain directory tree of a game's save mount, as emulators and save managers such as JKSV and Checkpoint store it |

`sl-card`, a command-line tool, imports from and exports to these formats today ([Moving saves](#moving-saves)), and the save manager in the overlay will later. A save file dropped on the game window is imported.

Some games bind a save to the card that holds it through the card's serial number, among them Phantasy Star Online and F-Zero GX. Importing such a save needs the game's rule for binding it again, which the port passes to `formats/card` with each import. Until a port of such a game brings its rule, `sl-card` moves those files unchanged.

### Moving saves

`sl-card` (`tools/card`) reads and changes the cards in a port's save store, for any port on `kits/card`:

```
sl-card (--app <name> [--org <name>] | --user-dir <dir> | --saves <dir>) <command>
  cards                                   the store's cards
  files <card>                            a card's files
  new <card> [--mbits <n>] [--encoding ansi|sjis]
  import <card> <image | folder> [--replace] [--mbits <n>] [--encoding ansi|sjis]
  add <card> <file | folder | image>... [--game <code>] [--replace]
  export <card> <image> [--replace]
  extract <card> <folder> [<slot>...] [--game <code>] [--replace]
  remove <card> [<slot>...]
```

It finds the store as the port does: by `--app` and `--org` as the port names them, which each port's README gives, by the port's `--user-dir`, or by `--saves` and the store's directory. `add` reads GCI, GCS and SAV files. Nothing is replaced without `--replace`: a card, a file of the same game, maker and name, or a file on the host.

Dolphin keeps a card one of two ways, and `sl-card` reads and writes both:

- **A GCI folder,** one `.gci` file per card file, which slot A is unless the player picks an image: `GC/<USA|EUR|JAP>/Card A` in Dolphin's user folder. `import` makes a card from the folder, loading its files as Dolphin does, and `extract` writes a card's files into it, each over the file Dolphin loads with its game, maker and name.
- **A card image,** `GC/MemoryCardA.<region>.raw`, or `GC/MemoryCardA.<region>.<blocks>.raw` for a card smaller than 2,043 blocks. `import` makes a card from the image, with its header and slots, and `export` writes a card as one.

Quit the game first. A running port holds the cards its slots name, and nothing locks a card across processes: a card changed while the game runs is not seen by the game, which can write over the change, and a card read while the game saves can hold half a save.

### Two ways to port save code

**Keep the game's card code.** `kits/card` provides a virtual memory card with the semantics of the console's card library: two slots, block allocation, free-block counts, file names and permissions, error codes, and completions in interrupt context. The port maps the game's card calls to it in its platform glue. Each card file is kept in the save store in its original layout, so exporting it is a copy. Animal Crossing takes this path: its card code is 7,280 lines with about 160 card-library calls, and it reads another player's town from the second slot.

Each card operation that changes the card (write, create, rename, delete) is written atomically to the save store before its completion reaches the game. A crash or power loss leaves the card as it was before or after the operation, never a state the console could not have had.

The card in each slot is a setting, once the port binds them with `sl_memcard_settings_bind`: `kit.card.slot_a` and `kit.card.slot_b` name a card in the kit's store, empty for none, and `sl_memcard_init` puts in the cards they name. A change while the game runs is a hand pulling one card and pushing in another, in the kit's interrupt after the tick boundary that applies it. A completion already pending is delivered first, with its card's result, as a transfer that finished before the card came out. Each changed slot's card is then ejected, a card the store does not hold is made at 16 Mbit, and the detach callback of a card the game had mounted runs with `SL_MEMCARD_NO_CARD`. A change of either setting compares both with the cards the kit took, and every changed slot is ejected before any is filled, so changing both at one tick boundary exchanges their cards, under either clock. A name that is not a card name, the other slot's card or a card the store cannot read leaves the slot empty, with a warning in the log, and the setting keeps the player's text. `sl_memcard_get_card` gives the card in a slot, for the window and the overlay.

The game reads and writes card buffers as its own structures, and computes its checksums over them. In a 64-bit little-endian build those bytes are in native layout. To keep files that Dolphin and the console accept, `kits/card` keeps each file in the console's bytes, and gives the game the files a view covers in the host's layout, whole or in parts. A view is two functions the port gives at init, for the game's files whose names start with a prefix, that convert a whole file between the console's bytes and the host's. They are written with `sl-schema`'s converters ([porting-model.md](porting-model.md)). The kit converts at the card, the one place every byte passes, so the game's card code, its checksum sites and its partial reads stay unchanged. The view carries the game's checksums: a checksum is valid in the console's bytes exactly when it is valid in the host's. A port proves its schemas' coverage with `sonar_add_schema_check`, which checks each structure whose port type has the console's layout against the port's own DWARF, member by member.

**Replace the save seam.** The port's save code calls `sl_save` directly, for example in place of `m_Do_MemCard` in Twilight Princess. It writes the game's data in the original layout and adds its own sections. Original files are made on export by `formats/card`.

Prompts and error screens for missing or full cards are handled by:

- an always-present virtual card; or
- the port's own messages.

## Mods

sonarlib owns the parts of a mod system that are the same in every game, and ports add the parts that are not ([decisions.md](decisions.md) D37). Dusklight shows the split: about four fifths of its 23,000-line mod system names no game type. [reference-projects.md](reference-projects.md) compares how other projects support mods.

### Kinds

| Kind | Contains | Can do | Runs on |
|---|---|---|---|
| Data | Files layered over the game's, texture packs, rule files, audio packs | Replace assets and their look | Every platform |
| Script | Scripts and data | Call services and handle events, sandboxed | Every platform |
| Native | A library built per platform, plus scripts and data | Everything above, hooks on any game function, and direct access to game state | Platforms that allow loading code |

A mod is one package with a manifest that gives:

- an id and version;
- the port and port versions it supports;
- dependencies, with version ranges;
- the permissions it asks for;
- its entry points.

Mods are enabled, disabled and reloaded while the game runs, and every change applies at a tick boundary.

The package format and the script language are settled at [roadmap.md](roadmap.md) M8 ([decisions.md](decisions.md) Q16). Nothing before M8 depends on them.

Files in a data mod can be in the disc's formats, so mods made for the original game keep working: the importer converts them when the mod is installed and caches the result. Files already in native form are used directly.

### Services and events

- **Services** are versioned C function tables:
  - sonarlib provides logging, settings, files, save sections ([Saves](#saves)), input, drawing (frames, the 2D layer, overlay pages) and audio;
  - kits add middleware services, such as loading a J3D model;
  - ports add game services, such as spawning an actor or giving an item;
  - mods can export services to other mods.
- **Events** are named points declared by sonarlib, kits and ports: tick start and end, frame recorded, save loaded and written, and the port's own, such as actor created or item received. An event either notifies, or asks a question whose default answer is the original behavior, so a mod can change one decision without replacing a function; Ship of Harkinian's `REGISTER_VB_SHOULD` works this way. Handlers run in order, and a handler can stop the event so later handlers do not see it. In the port, an event is one line through a macro that expands to nothing in the matching build.

Events and services are the stable interface, and they survive port updates. A mod that uses only sonarlib and kit services runs on every port built on them: a photo mode, an input display, a speedrun timer, a free camera.

### Function hooks

Native mods can hook any function of the port by name, to run before it, after it, or in its place with the original still callable. Any number of mods can run before and after one function. Only one can replace it: the loader refuses a second replacement and names both mods, unless one of them declares that it yields. Names resolve through a symbol manifest generated when the port links. A hook is installed in one of two ways:

- by patching the function's entry, where the platform allows code to be written (Windows, Linux);
- through a gateway compiled into each function entry, where it does not (macOS on ARM64).

Port builds that allow hooks compile with patchable function entries and keep identical-code folding off, so every function has its own entry. A function the compiler inlined everywhere cannot be hooked, and the manifest lists those. A native mod is tied to the port build it was compiled against, and the loader refuses it on any other build. On macOS, a port that loads native mods is signed with library validation off, as Zelda64Recomp is. Function hooks are the escape hatch for what no event covers.

### Mods and the rest of sonarlib

- **Drawing.** Mod content drawn through kits or the sonarlib API is recorded like the game's, so interpolation, render scale, classes and extra views apply to it.
- **Threads.** Event and hook handlers run on the game thread under the CPU token, in a fixed order: dependencies first, then priority, then mod id.
- **Determinism.** Replays, online play, state dumps and saves record the mod set, with ids, versions and content hashes. Online play compares every player's mod set and simulation settings before a session starts. Data that reaches game state from outside, such as a multiworld randomizer's network messages, enters as recorded input per tick, like controller input, so replays still reproduce the game.
- **Saves.** Each mod has its own sections in the save store.
- **Trust.** Native mods run with the game's full rights, and the mod manager says so. Scripts are sandboxed: access to files outside the mod, or to the network, needs a permission named in the manifest and shown when the mod is installed.
- **Distribution.** sonarlib loads mods from the mods folder and nothing more: no store, hosting or signing.

## Console CPU model

GameCube and Wii code was written for one CPU core:

- threads with priority-based preemption;
- interrupts that could be disabled around critical sections;
- alarms and callbacks that fired in interrupt context.

Much decompiled code is only correct under those rules.

sonarlib's `os` module runs GameCube and Wii game threads under a single **CPU token**:

- Only the thread holding the token runs game code.
- Threads hand the token over where the console would switch threads: sleeping, yielding, waiting on a message queue or a mutex, waking a higher-priority thread, and returning from interrupt context.
- **Interrupt context** includes the audio frame callback, alarms, disc completions and retrace callbacks. It takes the token ahead of any thread. `sl_os_irq_disable` and `sl_os_irq_restore` keep interrupt context out, exactly where the game disabled interrupts.
- Message queues, mutexes, condition variables, alarms and a console-rate time base are provided under neutral names. `kits/dolphin_os` binds the Dolphin SDK's OS objects to them once ([decisions.md](decisions.md) D41), so the thread wrappers built on the SDK, such as `JKRThread` and Animal Crossing's libultra threads and message queues, run as the decompilation has them.

This removes data races that the original code never had to guard against, at the cost of running game code on one core at a time. Work that is safe to run in parallel moves off the token explicitly: asset decoding, render-list preparation, audio mixing.

### Game thread backends

GameCube and Wii game threads are host threads that wait for the token ([decisions.md](decisions.md) D33). Debuggers, profilers, sanitizers and third-party libraries see ordinary threads. The thread interface hides the backend, so kits and ports would not change if a fiber backend were added.

| | Host threads | Fibers (not built) |
|---|---|---|
| A game thread is | An operating system thread that waits for the token | A stack and saved registers, switched by sonarlib on one host thread |
| Switch cost | A kernel wake-up: microseconds. At a few hundred to a few thousand switches per second, a small part of one core. | A register swap: tens of nanoseconds |
| Stacks | Outside the arena | Inside the arena, so snapshots could restore them |
| Debuggers, profilers and crash dumps | Show every game thread | Show one host thread, unless each tool is taught about fibers |
| Host locks and thread-local storage | Work as usual | A lock held across a switch belongs to the wrong game thread. Thread-local storage is shared by every game thread. |
| Platform code | None | A context switch per ABI |

Rules:

- **Stacks.** sonarlib sizes every game thread's stack and ignores the memory the game passes to `OSCreateThread`. Native code needs more stack than the PowerPC original, especially under sanitizers, and some games give a thread 4 KB.
- **Blocking host calls.** A game thread that blocks in the host, for example on a file read, gives up the token first, so other game threads keep running.
- **Handoff points.** The token changes hands only at handoff points: the switch points above, and every other `os` call. sonarlib never suspends a thread that holds the token, because it may hold a host lock. Interrupt context waits for the next handoff point, and in deterministic mode the fixed points in the table below are handoff points. Audio is mixed off the token, so a late audio callback delays the game's sound changes, not the output already queued.
- **Spin loops.** A loop that spins on a hardware register, or on a flag that interrupt context sets, never reaches a handoff point. It becomes a Portability edit that calls `sl_os_thread_sleep(1)`, which waits for the next fixed point in deterministic mode and one console tick in normal mode. A yield (`sl_os_thread_yield`) is not enough: it lets threads of equal and higher priority run but never moves time, so a loop waiting for another thread or for interrupt context must block. A kit whose result a game polls makes the poll a dispatch point instead: in deterministic mode, a call on a game thread, outside interrupt context, that finds its work pending delivers os's pending interrupts first (`sl_os_irq_dispatch`), as normal mode delivered them at the raise. The card kit does this for a busy slot ([memcard.h](../kits/card/include/sonar/card/memcard.h)), so a game that spins on `CARDGetResultCode` goes on. With interrupts disabled the result stays busy, as on the console. Debug builds report, once per hold, a game thread that holds the token across a whole retrace without reaching a handoff point.

### Deterministic mode

In normal play, interrupt context follows real time: the audio device's clock, the display's retrace, the disk. Game code can observe that timing, for example when an audio callback advances music-synced logic, or when the game seeds random numbers from the time base. Replays, online play and determinism tests need the same state from the same inputs, so deterministic mode ([decisions.md](decisions.md) D29) moves every observable time source onto virtual time derived from the tick counter:

| Source | In deterministic mode |
|---|---|
| `sl_os_ticks` and the calendar | Advance by exactly one tick's worth of console time per tick, from the date and time recorded with the replay |
| Alarms | Fire at their virtual time, at fixed points within the tick |
| Audio frame callback | A fixed, rational number of audio frames per tick, so the game never sees device timing. The device's drift from virtual time is dropped or filled with silence, not resampled ([audio.h](../include/sonar/audio.h), Interrupt context). |
| Retrace callbacks | At fixed points within the tick |
| Read and card completions | At the next tick boundary |
| Depth and occlusion query results | After the port's fixed delay in ticks ([rendering.md](rendering.md)) |

Presentation, audio output and input sampling stay on real time. Only what the game can observe moves. A window shows a deterministic run paced ([time-and-interpolation.md](time-and-interpolation.md), Paced runs): virtual time waits for the host to reach each deadline's time on the run's schedule, so the run plays at the game's speed and is still the unpaced run, frame for frame. Presentation still decides nothing the game sees: the frames a release waits for change only at tick boundaries, so which handle a create returns after a release follows the ticks ([rendering.md](rendering.md)).

Time keeps moving while every game thread waits, as the console's video interrupt kept coming while its CPU idled. When the tick thread waits in `os`, on a queue, a mutex, a condition, a sleep or a join, or is suspended, and no game thread is ready, running, in interrupt context or in a blocking host call, the runtime moves time to the next retrace exactly as the tick thread's own retrace wait would: due alarms fire, a tick begins if one falls due, the retrace's interrupt runs, and the threads it woke run. It repeats retrace by retrace until a game thread can run, so a boot that sleeps on its main thread, or a loader that waits there for an alarm, wakes at the first retrace fixed point at or after its time. A deadlock the game made, every game thread waiting on another, no longer hangs: time runs on with nothing woken. A thread in a blocking host call holds time until it returns, because when it returns depends on the host, and so does a tick thread outside `os`, which only it knows about. In normal mode, time is the host's and moves anyway, and the runtime fires the retraces on time while the tick thread waits in `os` ([time-and-interpolation.md](time-and-interpolation.md), The retrace clock).

**Switch.** Switch games are written for several cores, with real synchronization. They use real threads and fibers directly; Xenoblade 2's job system uses fibers. The token model does not apply to them.

### Time base

`sl_os_ticks` returns time in the console's timer units, so game code that measures intervals in console ticks keeps working: 40.5 MHz for the GameCube, 60.75 MHz for the Wii, 19.2 MHz for the Switch system tick.

### Calendar and system settings

GameCube and Wii time counts from 2000-01-01 in local time, and the calendar functions convert it. sonarlib starts the time base from the host's local date and time, so games that follow the real calendar, such as Animal Crossing, see the player's date. A game that sets the clock changes an offset kept in settings, never the host clock.

The console kept system settings in battery-backed memory, and games read them at boot. Each has a sonarlib setting: language, which also picks the language of a PAL disc; sound mode; progressive scan; the component-cable status that games check before offering progressive scan; and the PAL 60 Hz mode (EuRGB60). The font encoding, ANSI or Shift JIS, follows the disc's region. `sl_os_settings_bind` registers them under `sonar.system.*`, with the clock offset a game set, so the settings file keeps them. A player's change reaches the game at the next tick boundary, and a game's change takes effect at once and is saved.

### Reset

Games reset by calling `OSResetSystem` with a reset code. A hot reset keeps a save region of memory, and the game reads the code and region back at boot: Animal Crossing keeps its emulated N64 reset buffer there. `sl_os_reset` re-launches the process and passes the code and the region's contents to the new one, so the game boots fresh with what the console would have kept. Replays record a reset as an input event. Where a platform cannot re-launch a process, a port handles reset as a Change, such as a return to the title screen.

## Memory

Console games manage their own heaps: `JKRHeap`, HSD's heaps, `zelda_malloc` in the Zelda64 engine. They carve those heaps from a fixed arena. A port gives the game one large arena from `sl_mem_arena_create`, and the game's heap code runs unchanged inside it.

| Arena | Size |
|---|---|
| GameCube | 24 MB main memory |
| GameCube ARAM | 16 MB, as its own arena. Kits keep the middleware's ARAM addresses as offsets into it. |
| Wii | MEM1 (24 MB) and MEM2 (64 MB), as two arenas, because game heaps are placed in a specific one |
| Switch | 4 GB, with title-dependent limits |

64-bit pointers make some structures bigger, and the original heap sizes were exact. A port therefore scales each heap the game creates by a factor of its own, as a Portability edit, and arenas are sized to match; Dusklight scales some of Twilight Princess's heaps twentyfold. sonarlib records each heap's high-water mark, and the overlay shows them. Running out of a heap stops the game with an error that names the heap, its size and its high-water mark, through the heap manager's own error handler where it has one.

A debug option fills freed memory and guards arena edges, which catches widening mistakes early.

## State dumps

A state dump ([decisions.md](decisions.md) D31) holds the executable image's writable data, every arena and where each game thread's stack lies, written at a tick boundary (`sl_dump_request`) or on demand (`sl_dump_write`) through the file system. It holds no symbols. The build writes a symbol manifest beside the executable (`sonar_add_symbol_manifest` in CMake, which runs `sl-symbols`), and `sl-dump-compare` reads two dumps with their manifests and names the first variable that differs, with its byte offset and both values.

- **Addresses.** The image is stored at its link addresses with the load bias beside it, so ASLR and position-independent executables need nothing. A game thread's stack is recorded from its lowest address, as the host gives it, to an anchor that os takes before the thread's game code, so offsets below the anchor are the same in two runs of one build. Pointers compare by target: the same symbol and offset, the same arena and offset, or the same game thread and offset below its anchor. A pointer into the image, an arena or a stack on one side only differs, even with equal bits. The exception is equal bits in dumps from two processes, which have two load biases, when the other dump holds that place at another address: its image, the arena of the same index at another base, or the same thread's stack at another anchor. Those bits are data that one run's layout happens to lie under, such as texture bytes that read as an address in that run's image, as the other process cannot have pointed there.
- **What is compared.** By default, every object in the image's writable data except the C and C++ runtimes', the sanitizers' and sonarlib's own, which are told apart by name, and, in an image that links it, Clang's counting runtime's, by name and by its objects' names, as a profile-generating build counts as it runs ([architecture.md](architecture.md), A profile-guided build). A port narrows the set with include and exclude patterns, usually to its game's globals. A pattern matches a variable's name or its demangled name, and a pattern with a `:` also matches a file-local variable as `FILE:NAME`, FILE being the source file its object names, its base name with GCC and Clang: `adapter.c:*` matches every file-local variable of `adapter.c` and no other file's of the same name, and no global, which has no file. When more than one object's source has the file name a pattern matches by, `sl-symbols` writes a warning naming it, as the pattern matches the variables of each, and still writes the manifest. Pointers into a game thread's stack compare by thread and offset, as on the console, where the stack is in main memory. Only pointers into the host heap or another stack, such as a host thread's or a finished game thread's, compare by value, so a port excludes variables that hold them.
- **Builds.** A dump records the image's build ID. Dumps of one build compare by address; dumps of two builds pair variables by name and file, and compare a pointer into a stack by its thread alone, as a frame's layout is the compiler's.
- **Format.** A versioned header, then chunks: one per writable segment, then one per arena with its heaps and its bytes, the trailing run of equal bytes left out, then one per game thread's stack, its range without its bytes. `src/core/dump/format.hpp` has the layout.
- **Hosts.** ELF executables only for now. Writing fails with `SL_ERROR_UNSUPPORTED` elsewhere; `sl-symbols` is structured for PE with PDB and Mach-O readers.

## State hashes

A state hash (`state.h`) is one 64-bit value at each tick boundary, of the structures a port registers, so two runs that diverge are found at the first tick that differs. A state dump of that tick then names the variable.

- **Registering.** `sl_state_add` registers a structure once, under a unique name, from any thread. Either its bytes are hashed as they lie, padding and all, or a function of the port's adds what it chooses with `sl_state_hash_bytes`: its fields without their pointers and the gaps between them, or a list it walks. An entry counts from the first boundary that begins after it is added, and stays until `sl_shutdown`.
- **The hash.** At each tick boundary, once anything is registered, the thread running the boundary hashes the entries in the order added: `sl_hash_reset` with seed 0, `sl_hash_update` with each entry's bytes, then `sl_hash_digest`. It is XXH3, the same on every host. Names and sizes are not hashed. It comes right after a requested dump is written, while no game thread runs, so the hash at tick n is of the state the game left at the end of tick n-1, the state a dump of tick n holds.
- **The listener.** `sl_state_listen` sets a function called with each boundary's tick and hash, on the boundary's thread, and `sl_state_hash` gives the latest from any thread. The listener must not wait for a game thread. It may change the game's state, which the tick then sees.
- **Cost.** With nothing registered, a boundary reads one count.

## Settings

Settings live in a TOML file, `config:settings.toml`, with four namespaces:

- `sonar.*` for library settings: video, distance and detail, audio, input, interpolation, enhancements;
- `port.*` for game-specific settings;
- `kit.*` for kit options;
- `mod.<id>.*` for each mod's settings.

The overlay is the settings UI ([decisions.md](decisions.md) D39). sonarlib provides pages for its own settings, and ports add pages for theirs. Settings that change simulation, such as draw-and-update mode or a port's Changes, are marked in the overlay. They take effect at a tick boundary, and replays record each change with its tick.

The overlay (`sonar/ui.h`) starts with `sl_ui_init` after `sl_init`. RmlUi draws it as a sheet over the game: a rail of pages at its left, the page, a strip of details about the focused setting, and a footer with Undo and Reset page. sonarlib's pages come first: Picture, Display, Audio and input, and Console (sonarlib's settings in a layout of its own, each page left off the rail while none of its settings is registered), Other (every other visible `sonar.*` setting, grouped by the key's second part), then the port's pages and Saves (the save manager, on the store the port names), then Statistics and Classes (the scene's classes, [rendering.md](rendering.md#scene-understanding)). A port adds a page with `sl_ui_add_page`, which takes a title and a list of items: setting keys, section headers and lines of text. Each setting gets a control by its type: a switch, a segmented control or a select for a choice, a slider or a number field, or a text field. A key may be registered after its page is added, and its row shows from then on. A port makes the overlay its own as below ([ui-3](steps/ui-3.md)), and its effects have a setting of their own ([ui-4](steps/ui-4.md)); the HUD, toasts, the saves' cards and the pad's glyphs came in [ui-5](steps/ui-5.md).

Changes go through the settings API and apply as they are made, each when its apply mode says. Settings with `SL_SETTING_APPLY_TICK` carry a SIM tag, and a change still waiting for its tick shows as pending. A row changed since the overlay opened is marked; Undo sets every such setting back, and Reset page sets the page's settings to their defaults. Hidden settings never show.

A setting's descriptor may also say how the overlay presents it, in fields appended to `sl_setting_desc` and read back by getters of their own ([ui-2](steps/ui-2.md)):

- **a choice's labels,** `choice_labels`, one for each name, which the overlay shows in its controls in place of the name: "SMAA ultra" for `smaa_ultra`, "4×" for `4x`. `sl_settings_choice_label` gives one, or NULL when the descriptor gave none, and the overlay then capitalizes the name and shows '_' as a space;
- **a number's unit and zero,** `unit` and `zero_label` on an INT or FLOAT: the unit follows the value in the row ("87%", "120 Hz"), and the zero label stands for 0, such as "Window" for `render_scale` 0 or "Muted" for the volume's. A number field edits the number alone. `sl_settings_get_unit` and `sl_settings_get_zero_label` give "" when the descriptor gave none;
- **the cost to the GPU,** `gpu_cost` for the setting and `choice_costs` for each of a choice's choices, as an `sl_setting_cost`: Free (under a tenth of the frame's GPU time more than with the setting off), Light (a tenth to three tenths), Moderate (three tenths to the frame's time again), Heavy (more), or Saves (it costs less than off), on the scene the port measured; Unknown when not given. `sl_settings_get_cost` gives a choice's or else the setting's. The overlay shows a band's colored dot beside each choice in a select and a GPU cost fact in the details: "Up to heavy" for a number, the band "when on" for a switch, and the current choice's band. A band is a share of the frame, not a time, so it holds on a faster or slower host. It isn't a prediction for every GPU, though: a CPU rasterizer such as lavapipe pays differently.

Each label, unit and zero label is at most `SL_SETTINGS_MAX_LABEL` (63) bytes, and registration refuses a presentation that doesn't fit its type: labels on anything but a choice, a unit on anything but a number, a zero label on a range without 0, or a cost out of range. The library copies them all at registration. sonarlib's own settings carry labels, units and costs measured on the town walk at 2560×1369 by GPU timestamps ([ui-2](steps/ui-2.md), sonarlib's settings).

A port makes the overlay its own through C, each call on the main thread after `sl_ui_init` ([ui-3](steps/ui-3.md)):

- **pages shown:** `sl_ui_set_page_hidden` takes any page off the rail, sonarlib's or the port's, and puts it back; a hidden page can't be selected or opened;
- **settings shown and locked,** a rule a key at a time with `sl_ui_set_setting_rule`, registered or not yet: a hidden setting has no row anywhere, and a layout page whose settings are all hidden leaves the rail; a locked one shows its row marked "SET BY PORT", with the rule's note in its details, and its control changes nothing, Undo and Reset page included. A rule is the overlay's alone: the settings API, `settings.toml`, the command line and replays change the setting as before, so a port that locks a setting sets the value it keeps itself;
- **the theme:** `sl_ui_set_theme_token` sets one of the stylesheet's colors (`accent`, `accent-ink`, `accent-soft`, `sheet`, `raise`, `raise-2`, `line`, `fg`, `fg-2`, `fg-3`, `warn`, `warn-soft`, `good`, `bad`, `well`) or lengths (`radius`, `radius-box`, `radius-nav`, `radius-mark`); `accent-soft`, `warn-soft` and the smaller radii follow theirs until set. `sl_ui_set_stylesheet` adds RCSS after sonarlib's, so the port's rule wins a tie; a sheet RmlUi reports an error in, or one that would read a file, is refused and the one before kept. A port's sheet may name what is kept from release to release once 1.0 holds the API: the ids `sheet`, `rail`, `brand`, `brand-mark`, `brand-name`, `page`, `page-title`, `page-lede`, `page-body`, `details` and `foot`; the classes `compact` (on `#sheet`), `plain` (on `body`, with the effects off), `nav`, `current`, `navlabel`, `section`, `rows`, `row`, `focus`, `locked`, `tag`, `btn`, `toggle`, `seg`, `sel`, `slider`, `field` and `cost-*`; and what its markup pages write. Anything else is sonarlib's to change;
- **opening it from the game's menus:** `sl_ui_open` opens the sheet at a page, or, with `SL_UI_OPEN_COMPACT`, the compact sheet: narrower, without the rail, with the pages it lists (the port's own by default, Saves by `sl_ui_find_page`), until the overlay is hidden. The port reads `sl_ui_is_visible` to know when the player closed it;
- **pages it writes:** `sl_ui_add_markup_page` adds a page whose `write` callback builds its body each frame it shows, through the `sl_ui_write_*` calls: containers, text, sections, sonarlib's setting rows, and buttons, toggles and fields of the port's own, whose `act` and `field` callbacks the mouse, keys and gamepad reach as they reach a setting. Its ids are written `port-<id>`. Written the same, its elements are kept from frame to frame, so it costs what one of sonarlib's pages does; written wrong, it shows one line and logs its first fault once. Inside the callbacks, pages can't be added or removed.

Hidden, the overlay still does nothing and allocates nothing with all of these set.

The sheet is glass over the game ([ui-4](steps/ui-4.md)): the game blurred behind it, its shadow, a scrim, rounded corners that clip what is in them, gradients, and motion as it opens and as a page or a control changes. The GPU renderer draws them through RmlUi's layers, clip mask, filters and gradients while the overlay shows, and holds none of their textures while it is hidden. `sonar.ui.effects`, "Overlay effects" in the Display page's Overlay section, on by default and applied at the next frame, turns them all off: the sheet is then drawn flat, as ui-3 drew it, which costs the GPU less. Off, `body` has the class `plain`; a port that wants the flat sheet for good locks the setting off.

Two more settings are in the Display page's Overlay section, both applied at the next frame ([ui-5](steps/ui-5.md)):

- **`sonar.ui.hud`,** "Performance HUD", off by default: while the sheet is closed, a panel in the top right corner shows the frames a second and the frame's time, the GPU's time a frame and its share of the interval, and the output's size, draw scale and antialiasing, as averages over the last half second. It is glass with the effects on and flat with them off. Its cost is moderate: at 2560×1369, about 0.1 ms of GPU time a frame as glass and 15 µs flat, the clock included. Between its changes, twice a second, the overlay draws the stream it kept and RmlUi is not called. While it shows, the GPU sink times its presents with its GPU clock, as for dynamic resolution, and the frame records' `gpu_ns` gets the latest timed present, which the Statistics page shows too. The Statistics page's details turn it on and off as well;
- **`sonar.ui.toasts`,** "Notices", on by default: a short message at the bottom centre says what the overlay just did: a setting applied (with "at the next tick" for one that waits for it), an Undo, a page reset, a save exported, imported or removed, or its error. A newer one replaces the one showing, and one still showing as the sheet closes finishes over the game.

With the HUD off and no toast showing, the hidden overlay still does nothing and allocates nothing. The Saves page shows its saves as cards with their pictures (a save's `image_rgba8`, made into a texture while the page shows); the card kit gives each file's banner as its save's picture. While a gamepad drives the overlay, the hints name its own buttons: Xbox's A, B, Y, LB and RB, PlayStation's shapes with L1 and R1, Nintendo's labels with L and R, and the words Bottom, Right and Top, with L and R, for other pads.

Keys and the gamepad move the overlay's focus between the page's rows and buttons: the arrows or the D-pad (Tab and Shift+Tab too), Return, Space or South to change or act, Q and E or the shoulders for the page before and after, North for Undo, and Escape or East to close a list or a confirmation, else the overlay. The mouse clicks, drags sliders and scrolls the page, and a field takes text until Return or a click elsewhere.

The overlay sees input before the game. On the window system, `sl_ui_init` installs it in `sl_window_pump`, which routes each event to it before input ([Windows and displays](#windows-and-displays), Events); a port with a platform layer of its own hands its events to `sl_ui_handle_event` before the game sees them. Events the overlay takes go no further: not to `sl_input`, its recording or a replay. Each presented frame, the port calls `sl_ui_frame`, after `sl_render_present` and before `sl_window_present`. With the GPU sink, each window's present draws the overlay over the game's letterboxed frame at the window's own resolution, so its text stays sharp whatever the game's resolution; a window on its software surface shows no overlay. F1 toggles the overlay unless the port names another key or none.

The library's settings so far, each registered by the call that binds it, which the port makes after the module it needs has started:

| Key | Values | Applies | Bound by |
|---|---|---|---|
| `sonar.video.mode` | windowed, borderless, exclusive | next presented frame | `sl_window_settings_bind`, with the window |
| `sonar.video.pacing` | vsync, mailbox, immediate, limiter | next presented frame | `sl_window_settings_bind` |
| `sonar.video.frame_limit` | 0 to 1000 Hz, 0 the display's rate | next presented frame | `sl_window_settings_bind` |
| `sonar.video.interpolation` | on, off: each frame presented once, at alpha 1 ([time-and-interpolation.md](time-and-interpolation.md), Presentation and pacing) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.widescreen` | on, off: the console's 4:3, with bars at the sides ([rendering.md](rendering.md), Logical coordinates, resolution and widescreen) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.render_scale` | 0 to 16: 0 follows the window's size, 1 is the console's resolution | next presented frame | `sl_window_settings_bind` |
| `sonar.video.ui_scale` | 50 to 100 percent: the size of menus, text and HUD, 100 the game's own ([rendering.md](rendering.md), UI scale) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.antialiasing` | off, smaa, smaa_ultra: smooths edges after the frame is drawn ([rendering.md](rendering.md), Post-processing and upscaling) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.upscale` | bilinear, point, sharp_bilinear, area, bicubic, fsr1: how the frame is scaled to the window's size | next presented frame | `sl_window_settings_bind` |
| `sonar.video.sharpen` | off, rcas: sharpens the frame after it is scaled | next presented frame | `sl_window_settings_bind` |
| `sonar.video.sharpness` | 1 to 100 percent, 87 by default: the strength of sharpening | next presented frame | `sl_window_settings_bind` |
| `sonar.video.supersampling` | 1 to 4: draws the game at this many times the window's resolution a side and averages it down, 1 off ([rendering.md](rendering.md), Supersampling) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.msaa` | off, 2x, 4x, 8x: smooths the edges of shapes as they are drawn, with this many samples a pixel, or the most below it the GPU has ([rendering.md](rendering.md), Multisampling) | next presented frame | `sl_window_settings_bind` |
| `sonar.video.specialized_shaders` | on or off, on by default: on a GPU that takes SPIR-V, draws each classic material with its own native shaders, made in the background; off draws them all by the general shader, the same picture for more of the GPU's time ([rendering.md](rendering.md), Native shaders). M6 step 16y removes it with the general shader | next presented frame | `sl_window_settings_bind` |
| `sonar.video.exact_materials` | on or off, off by default: off, the native shaders compute each material's colors, fog and alpha test in floats, which costs the GPU less and differs from the original by a level or two; on computes GX's 8-bit steps, the general shader's picture byte for byte, the Exact tier ([rendering.md](rendering.md), Native shaders) | next presented frame | `sl_window_settings_bind` |
| `sonar.audio.volume` | 0 to 100; the output gain is its square | at once | `sl_audio_settings_bind`, after `sl_init` |
| `sonar.input.rumble` | 0 to 100, every port's rumble strength | at once | `sl_input_settings_bind`, after `sl_input_init` |

Command-line flags override any setting. Changes that need resources rebuilt, such as render scale or MSAA, apply as one transaction at the start of the next presented frame.

## Logging and crashes

- **Logging.** Structured, with per-module levels, written to `user:logs` and to the console. Each run writes one file, `log-<UTC date>-<time>-<pid>.log`, that begins with the log tail, so records from before the file system started are in it. The last 5 runs' files are kept. Records are buffered without allocating and written at once at warn and above; otherwise when the buffer fills, when a record comes a second or more after the last write, and by the crash handler.
- **Crashes.** A crash handler writes:
  - the log tail;
  - the active settings;
  - the port's version and package version;
  - a stack trace;
  - a platform minidump where available.

  The report is `user:logs/crash-<the log file's stamp>.txt`, or stderr while no log file is open; on Windows the minidump goes beside it. The last 5 of each are kept. The crash then proceeds as it would without the handler, so a debugger, a sanitizer or the host's core dump still sees it. POSIX hosts use signal handlers on an alternate stack and Windows an unhandled-exception filter; [log.h](../include/sonar/log.h) has the details.
