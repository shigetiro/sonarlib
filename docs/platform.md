# Platform

## Windows and displays

SDL3 provides windows and display information. sonarlib adds:

- **Window modes.** Windowed, borderless fullscreen, and exclusive fullscreen, with display selection.
- **High-DPI.** Rendering uses the drawable size. Logical-to-output mapping is described in [rendering.md](rendering.md).
- **Refresh rate.** Detected per display, and re-read when the window changes displays. Variable refresh rate is detected where the platform reports it.
- **Present-mode fallback.** Covered in [time-and-interpolation.md](time-and-interpolation.md).

## Input

### Devices

SDL3 gamepads, keyboard, mouse and touch. Devices can be plugged in and removed at any time; ports are assigned automatically, and the player can reassign them.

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

- **Timing.** Events carry timestamps and are partitioned per tick, as described in [time-and-interpolation.md](time-and-interpolation.md).
- **Recording and replay.** The input stream per tick can be recorded and replayed. Tests use this for goldens and determinism checks, and players can use it for replays where the game is deterministic.
- **Text input.** Uses SDL3's text input and on-screen keyboard where available, for games with name entry.

Kits map profiles to middleware: `JUTGamePad` reads, HSD's pad code, and Animal Crossing's `padmgr`. On the GameCube, games often read pads from a vertical-blank or alarm callback. Under game-thread mode, the kit samples at the tick deadline instead. That gives the same per-tick values the original saw.

## Files

### Virtual file system

| Mount | Contents |
|---|---|
| `game:` | Imported native packages for the running port |
| `disc:` | The user's disc image or extracted disc files, read by the importer and by ports that load some data directly |
| `user:` | Settings, saves, caches, logs. Lives in SDL's per-user preference directory. |
| `mods:` | Optional overrides and texture replacement packs, layered over `game:` |

### Reads

Reads can be synchronous or asynchronous. Asynchronous reads complete either:

- on the game thread, at the next tick; or
- in interrupt context, matching how console disc callbacks fired.

The kit chooses per middleware: `JKRDvdFile`, HSD's archive loads, `DVDReadAsync` sites. Reads are fast on PC, but completion still never happens before the call returns, because game code was written for callbacks that come later.

### Disc images

The optional `formats/disc` module reads GCM/ISO and RVZ images, so the importer can read a disc without extracting it first.

## Saves

Console memory-card code is replaced at its seam, for example `m_Do_MemCard` in Twilight Princess or the HSD save code in Melee. The replacement uses `sl_save`: named save slots stored as files under `user:`, written atomically with a backup copy. An optional tool imports and exports Dolphin GCI files, so players can move existing saves. Memory-card prompts and error screens the game shows for missing or full cards are handled by:

- an always-present virtual card; or
- the port's own messages.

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
- Message queues, mutexes, condition variables, alarms and a console-rate time base are provided under neutral names. Kits map the middleware's thread wrappers to them: `JKRThread`, HSD's task code, Animal Crossing's thread manager.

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

### Deterministic mode

In normal play, interrupt context follows real time: the audio device's clock, the display's retrace, the disk. Game code can observe that timing, for example when an audio callback advances music-synced logic, or when the game seeds random numbers from the time base. Replays, online play and determinism tests need the same state from the same inputs, so deterministic mode ([decisions.md](decisions.md) D29) moves every observable time source onto virtual time derived from the tick counter:

| Source | In deterministic mode |
|---|---|
| `sl_os_ticks` | Advances by exactly one tick's worth of console time per tick, from a fixed start value |
| Alarms | Fire at their virtual time, at fixed points within the tick |
| Audio frame callback | A fixed, rational number of audio frames per tick. The mixer output is resampled to the device, so the game never sees device timing. |
| Retrace callbacks | At fixed points within the tick |
| Read completions | At the next tick boundary |

Presentation, audio output and input sampling stay on real time. Only what the game can observe moves.

**Switch.** Switch games are written for several cores, with real synchronization. They use real threads and fibers directly; Xenoblade 2's job system uses fibers. The token model does not apply to them.

### Time base

`sl_os_ticks` returns time in the console's timer units, so game code that measures intervals in console ticks keeps working: 40.5 MHz for the GameCube, 60.75 MHz for the Wii, 19.2 MHz for the Switch system tick.

## Memory

Console games manage their own heaps: `JKRHeap`, HSD's heaps, `zelda_malloc` in the Zelda64 engine. They carve those heaps from a fixed arena. A port gives the game one large arena from `sl_mem_arena_create`, and the game's heap code runs unchanged inside it.

| Arena | Size |
|---|---|
| GameCube | 24 MB main memory |
| Wii | MEM1 (24 MB) and MEM2 (64 MB), as two arenas, because game heaps are placed in a specific one |
| Switch | 4 GB, with title-dependent limits |

64-bit pointers make some structures bigger, so arenas are sized with headroom. A debug option fills freed memory and guards arena edges, which catches widening mistakes early.

## Settings

Settings live in a TOML file under `user:` with three namespaces:

- `sonar.*` for library settings: video, audio, input, interpolation, enhancements;
- `port.*` for game-specific settings;
- `kit.*` for kit options.

Command-line flags override any setting. Changes that need resources rebuilt, such as render scale or MSAA, apply as one transaction at the start of the next presented frame.

## Logging and crashes

- **Logging.** Structured, with per-module levels, written to `user:logs` and to the console.
- **Crashes.** A crash handler writes:
  - the log tail;
  - the active settings;
  - the port's version and package version;
  - a stack trace;
  - a platform minidump where available.
