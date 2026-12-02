# Threads, time and memory

This page covers the console CPU model that runs a game's threads and interrupts, the console's time base, calendar,
system settings and reset, and the memory the game's heaps and the library's own allocations come from. Read it when
you port a game that uses the SDK's threads, message queues, alarms or interrupts, or that carves its heaps from the
console's main memory.

The API is in `sonar/os.h` (the CPU model), `sonar/mem.h` (arenas and heaps) and `sonar/alloc.h` (the allocator).
The headers give each function's full contract.

## The CPU model

GameCube code was written for one CPU core. Its threads never ran at the same time, a higher-priority thread ran as
soon as it was ready, and interrupts ran between any two instructions where the game had not disabled them. A
decompiled game depends on all of this, often without saying so. The CPU model gives the same guarantees on a
multi-core host, as native code:

- **One token.** Game threads are host threads that run game code only while they hold the CPU token. The token
  changes hands only at handoff points, which are the calls in `sonar/os.h` that a game thread makes. sonarlib never
  suspends the thread that holds the token, so a loop that never calls into the model keeps it.
- **Priorities.** A larger number runs first. The ready thread with the highest priority holds the token, and a newly
  ready thread that outranks it takes the token at the holder's next handoff point. Threads of equal priority run in
  the order they became ready and are never time-sliced. A kit whose SDK counts 0 as most urgent maps priority `p` to
  `-p`.
- **Interrupt context.** Alarms and raised interrupts run their callbacks in interrupt context, on the host thread
  that delivers them, while the interrupted thread stays held. Interrupt context takes the token ahead of every
  thread, at the next handoff point of a thread whose interrupts are enabled, or at once when no thread holds it. It
  uses only the non-blocking forms of the calls.

Each function's comment names who may call it: a game thread holding the token, interrupt context, or any thread. A
host thread outside the model, such as the main thread that pumps the window, reaches game threads only by raising
interrupts and setting alarms.

Each game thread is its own host thread. The model has no other thread backend.

### Starting and stopping

`sl_os_start` starts the model, from a thread that is not a game thread, after `sl_init` and before the runtime.
`sl_shutdown` stops it after the runtime, or `sl_os_stop` stops it earlier. The runtime's
`sl_runtime_desc.deterministic` must match the model's mode.

```c
sl_os_desc os = {SL_SIZE(sl_os_desc)};
os.time_base_hz = SL_OS_TIME_BASE_GAMECUBE; /* 0 means the same */
sl_result result = sl_os_start(&os);
```

| Field | Default (0 or NULL) | What it sets |
|---|---|---|
| `time_base_hz` | `SL_OS_TIME_BASE_GAMECUBE`, 40,500,000 | the time base's ticks per second; `SL_OS_TIME_BASE_WII` is 60,750,000 |
| `deterministic` | off | [deterministic mode](#deterministic-mode) |
| `time_fn`, `time_user` | the host's monotonic clock, or the runtime's virtual time when deterministic | the model's clock, in nanoseconds |
| `start_calendar` | the host's local date and time at start | the date the time base starts from |
| `stack_size` | 1 MiB, 4 MiB under sanitizers | the host stack of a game thread that asks for none |

`sl_os_stop` destroys every object of the model. A thread still blocked with game code on its stack never runs again:
its host thread is parked, so its stack objects are never destroyed, as on the console.

### Game threads

`sl_os_thread_create` makes a game thread that has not started, and `sl_os_thread_start` makes it ready. The game's
own main usually runs on one, which then starts the runtime and owns the ticks
([Game-thread mode](time-and-frames.md#game-thread-mode)):

```c
static void* game_main(void* arg) {
    /* start the runtime, then call the game's main */
    return NULL;
}

sl_os_thread_desc desc = {SL_SIZE(sl_os_thread_desc)};
desc.entry = game_main;
desc.name = "main";
sl_os_thread thread = sl_os_thread_create(&desc);
sl_os_thread_start(thread);
```

`sl_os_thread_attach` makes the calling host thread a game thread instead, as the console's boot thread was; it
leaves the model with `sl_os_thread_exit`, which it must call before `sl_os_stop`. A created thread that exits never
returns: its host thread parks with the game's frames on its stack, unwinding nothing.

sonarlib sizes every game thread's host stack. The stack memory and size a game passes to the SDK are too small for
native code, so the kits ignore them.

| Call | What it does |
|---|---|
| `sl_os_thread_yield` | gives the token to the first ready thread of equal or higher priority |
| `sl_os_thread_sleep` | waits for a number of time base ticks; 0 yields |
| `sl_os_thread_suspend`, `sl_os_thread_resume` | count suspends; a suspended thread does not run |
| `sl_os_thread_set_priority` | sets the base priority, and hands the token over when the caller no longer outranks a ready thread |
| `sl_os_thread_join`, `sl_os_thread_cancel`, `sl_os_thread_destroy` | wait for a thread, stop it for good, free its handle |
| `sl_os_thread_get_info` | a thread's state, effective and base priority, suspend count and interrupt state |

### Blocking host calls

A game thread that makes a blocking host call, such as a synchronous file read, gives the token up for it, so the other
game threads keep running:

```c
sl_os_token_release();
result = sl_fs_read(file, offset, buffer, size, &read);
sl_os_token_acquire();
```

Between the two calls the thread must not touch game state or call the model. `sl_os_token_acquire` returns once the
thread holds the token again, ready at its priority like a woken thread.

### Interrupts

An interrupt source is a callback that runs in interrupt context once for each raise. `sl_os_irq_create` makes one,
and `sl_os_irq_raise` asks for a run from any thread, without blocking and without running game code on the caller.
The runtime's retrace, the audio frames and the kits' disc and card completions are sources of this kind. Pending
raises run in source creation order, each source's in the order raised, after the alarms that are due.

`sl_os_irq_disable`, `sl_os_irq_enable` and `sl_os_irq_restore` keep interrupt context out of the calling thread
exactly where the game disabled interrupts. The state belongs to the thread, as the console saved it with the
thread's registers: a thread that waits with interrupts disabled lets interrupts run while others hold the token.
That holds for the runtime's waits as well: the retrace that ends a game thread's `sl_retrace_wait` or `sl_tick_wait`
has run its interrupt when the wait returns, with the thread's interrupts disabled too, in both time modes, so a
game that counts retraces with interrupts off counts each one once. `sl_os_is_irq_active` says whether the caller
runs in interrupt context.

`sl_os_irq_dispatch` is a fixed point: it runs every alarm due at the current time, then every pending raise. In
deterministic mode it is the only way interrupts arrive, and the runtime calls it once per retrace.

### Queues, mutexes and conditions

| Object | Calls | Behavior |
|---|---|---|
| Message queue | `sl_os_queue_create`, `send`, `jam`, `receive`, `count`, `capacity` | fixed capacity, pointer-sized messages, never allocates; `jam` puts a message at the front |
| Mutex | `sl_os_mutex_create`, `lock`, `try_lock`, `unlock` | recursive, with priority inheritance, between game threads |
| Condition | `sl_os_cond_create`, `wait`, `broadcast` | waited on with a mutex; `broadcast` wakes every waiter |

`SL_OS_BLOCK` waits, on game threads only; `SL_OS_NOBLOCK` returns `SL_ERROR_BUSY` instead, and is the form interrupt
context and host threads outside the model use. A queue may keep its messages in storage the caller gives, such as
the array the game passes with its queue, so they sit where the game put them. Threads blocked on a queue wake highest
priority first, then in the order they blocked. Destroying an object wakes its waiters with `SL_ERROR_NOT_FOUND`.

### Alarms

An alarm runs its callback in interrupt context at a time base value. `sl_os_alarm_set` arms it at an absolute time,
and `sl_os_alarm_set_in` after a delay; a nonzero period repeats it at `due + n * period`, computed from `n`, so it
never drifts. Every occurrence fires, late ones as soon as interrupts are delivered. An alarm may set or cancel itself
from its own callback.

```c
static void on_alarm(void* user, sl_os_alarm alarm) { /* interrupt context */ }

sl_os_alarm_desc desc = {SL_SIZE(sl_os_alarm_desc)};
desc.fn = on_alarm;
sl_os_alarm alarm = sl_os_alarm_create(&desc);
sl_os_alarm_set_in(alarm, sl_os_ns_to_ticks(16666667), 0); /* once, in 1/60 s */
```

## Deterministic mode

With `sl_os_desc.deterministic` set, the same inputs give the same interleaving of game threads and interrupts on
every run:

- Time comes from `time_fn`, by default the runtime's virtual time, which moves only as its ticks and retraces do.
- Interrupts and alarms arrive only at `sl_os_irq_dispatch`, which the runtime calls once per retrace.
- The calendar starts at the date `start_calendar` gives, which a replay takes from its recording.

While the runtime's tick thread waits in the model and no game thread can run, the runtime moves time on retrace by
retrace, so a sleep, an alarm or a retrace still comes. A thread in a blocking host call holds time until it returns.
A yield never moves time, so a loop that spins until another thread or an interrupt sets a flag calls
`sl_os_thread_sleep(1)` instead, which waits for the next fixed point. [Deterministic and paced
runs](time-and-frames.md#deterministic-and-paced-runs) covers the runtime's side.

## Time and the calendar

`sl_os_get_ticks` is the console's time base: ticks since 2000-01-01 00:00 local time, at `sl_os_time_base_hz`, plus
the clock offset the game set. `sl_os_ns_to_ticks` and `sl_os_ticks_to_ns` convert exactly at the running rate, and
`sl_os_ticks_to_calendar` and `sl_os_calendar_to_ticks` convert between ticks and `sl_os_calendar`, a local date and
time from 2000 on.

A game that sets the console's clock calls `sl_os_set_ticks`, which changes the clock offset and never the host's
clock. The offset is a system setting, which the settings file keeps once the settings are bound.

## System settings

`sl_os_settings` holds the console's battery-backed settings that games read at boot: the language, the sound mode,
progressive scan, the component cable, PAL60, the font encoding and the clock offset. A zero field means its default:
English, stereo, progressive scan off, the component cable on, PAL60 off and the ANSI font.
`sl_os_settings_get` and `sl_os_settings_set` work before the model starts, and the values last across stops and
starts.

`sl_os_settings_bind` makes them library settings, `sonar.system.*`, so the settings file keeps them and the overlay
shows them ([The library's settings](settings-and-overlay.md#the-librarys-settings)). Call it on the main thread after
loading the settings file and before the game boots. A change reaches the game at the next tick boundary, and a
recording holds it with its tick ([Recording and replay](windows-and-input.md#recording-and-replay)); a replayed game
leaves the player's settings as they were. The font encoding has no setting: it follows the disc's region, and the port
sets it with `sl_os_settings_set`.

## Reset

A game resets by booting again with a reset code and, for a hot reset, a region of memory it keeps. `sl_os_reset`
re-launches the process with the code and up to `SL_OS_RESET_REGION_MAX` (64 KiB) of region, and returns only on
failure. In the new process `sl_os_boot_reset` gives the code and the region back, and returns 0 after a cold boot. A
damaged reset state logs a warning and counts as a cold boot.

```c
uint32_t code = 0;
size_t region_size = 0;
if (sl_os_boot_reset(&code, reset_buffer, sizeof reset_buffer, &region_size)) {
    /* booted from a reset: code and reset_buffer hold what the old process gave */
}
```

The default handler re-executes the program, on Linux only; on other hosts `sl_os_reset` returns
`SL_ERROR_UNSUPPORTED` until the port installs a handler with `sl_os_set_reset_handler`. A handler receives the
serialized state, carries it to the new process, and hands it to `sl_os_reset_state_parse` there. A handler that
returns has failed, and `sl_os_reset` returns its error, or `SL_ERROR_IO` in place of `SL_OK`, so a port cannot return
to its title screen from a handler. Reset is not tested on Windows or macOS.

A run no player drives ends at its reset instead of booting again: the reset is logged as always, then the program
ends with status 0 before any handler runs. Such a run is one a device script drives (`sonar/dev/input_script.h`), one
a replay drives (`sl_input_replay_is_active`), and a headless one, its runtime on virtual time that no host clock
paces (`sl_runtime_desc.deterministic` without `paced`). Launched again with the same arguments it would play the same
input from its first tick and come to the same reset, without end; a scripted test of a path that resets ends there
cleanly. A player's run, in a window on the host's clock or paced by it, boots again.

## The SDK's OS calls

A port that keeps the game's OS calls links the Dolphin SDK kit, which defines the SDK's functions under their own
names with C linkage ([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)). Its OS functions are a thin glue
onto the model, through the dolphin_os kit (`sonar/kit/dolphin_os/dolphin_os.h`), for calls that are the same in every
game. It does not emulate the console's processor.

- Each SDK object, an `OSMessageQueue`, `OSMutex`, `OSCond`, `OSAlarm` or thread queue, stays the game's own struct at
  the game's address, bound to a model object by that address. The port checks that its SDK headers declare the
  kit's layouts with `sonar/kit/dolphin_sdk/layout_check.h`.
- Threads are the exception: the kit keeps each thread's state with its binding and never reads the game's
  `OSThread`, but copies into it the fields game code reads.
- `OSInit` creates main memory and binds the calling game thread as the SDK's default thread, so the game's main runs
  on a game thread before it calls `OSInit`.
- `OSGetTime` and `OSGetTick` read the model's time base, and the bus clock is four times it.
- The caches have nothing to do on the host, contexts hold no registers, and `OSLink` links nothing and returns
  `FALSE`.
- `OSResetSystem` runs the game's reset functions in their priority order, then resets through `sl_os_reset`. A
  restart or hot reset that forces the console's menu (`forceMenu`), its calendar among it, ends the program
  instead, with status 0, since a host has no such menu and launching the game again would bring it back to the
  question that sent it there.
- `sl_dolphin_sdk_start_program` stands in for a game's start of another program of its disc, a launcher or a web
  browser whose image it read and jumped into. A port is the one program it was built from and runs no image of the
  disc, so it logs a warning that names the program and restarts through `OSResetSystem`, which launches the game
  again at its start, as the console booted the disc again when that program ended. The port calls it from the seam
  that replaces the game's own code for the jump, which no host can run.

## Memory

### The allocator

Every allocation the library makes goes through one allocator, the one `sl_init_desc.allocator` gives, or the
system's when it is NULL. `sl_shutdown` puts the system's back. An `sl_allocator` is two functions and a user pointer,
called from any thread, from several at once:

```c
static void* port_alloc(void* user, size_t size, size_t align) { return game_heap_alloc(size, align); }
static void port_free(void* user, void* ptr, size_t size, size_t align) { game_heap_free(ptr, size); }

static const sl_allocator allocator = {port_alloc, port_free, NULL};
sl_init_desc desc = {SL_SIZE(sl_init_desc)};
desc.allocator = &allocator;
```

`sl_mem_alloc` and `sl_mem_free` allocate through it, for a kit or a port's glue that wants the same accounting.
`sl_allocator_system` gives the system allocator, which never calls the global `operator new`.

### Host scopes

A port may replace the global `operator new` with its game's, which then serves every C++ library in the process,
such as a GPU driver's shader compiler. sonarlib opens a host scope on the calling thread around calls that may reach
such code, every call into the render module among them. A port's `operator new` checks `sl_mem_is_in_host_scope` and
sends what a thread asks for inside a scope to the host's allocator. A port's glue opens its own scope with
`sl_mem_host_scope_begin` and `sl_mem_host_scope_end` around platform code it calls. Scopes nest and are per thread.

### Arenas and heaps

An arena is one large block that a game's own heap code runs inside, standing in for one of the console's memories:

```c
sl_mem_arena_desc desc = {SL_SIZE(sl_mem_arena_desc)};
desc.size = sl_mem_scale_size(console_size, 3, 2); /* grown for 64-bit pointers */
desc.kind = SL_MEM_ARENA_MAIN;
desc.guard_size = 64;
desc.name = "main";
sl_mem_arena arena = sl_mem_arena_create(&desc);
```

- An arena comes from `sl_mem_alloc`, so create it after `sl_init` and destroy it before `sl_shutdown`. At most
  eight exist at once.
- `sl_mem_scale_size` grows a console size by a ratio and rounds it up to 32 bytes: the edit that makes room for
  64-bit pointers. An arena's size is already scaled.
- Guards before and after the arena, and after each registered heap, hold a pattern that `sl_mem_arena_check`
  verifies. A damaged guard is `SL_ERROR_IO`, with the first damaged byte and its owner in the log.
- `fill` fills the arena with a pattern at creation, and the blocks a heap frees with `sl_mem_arena_note_free`, so
  reads of memory nobody wrote stand out. It is a debug option.
- The arena kinds name the console memory an arena stands for: main memory, ARAM, or the Wii's MEM1 and MEM2.

A port's heap code registers each heap it carves from an arena with `sl_mem_heap_register`, with its scaled and
original sizes, reports its use with `sl_mem_heap_note_used`, and on failure writes the message
`sl_mem_heap_describe_failure` gives, naming the heap, its size, its high-water mark and the request. No kit registers
heaps. Arenas are listed for state dumps; [Testing a port](testing.md) covers dumps.

A pool the game sizes in the console's bytes fills where the console's did when its allocator counts each record at
its console size. The port's `layout` pass says that size before each allocation of a record the host sizes otherwise
([Pools](porting.md#pools)), and the allocator reads it:

```c
/* the size said for this allocation, else size; the pool holds 2 host bytes for each it counts */
size_t console = sl_mem_console_size(size, 2);
/* ... find a node of `console` bytes in the pool's count, its slot 2 * console bytes, holding the host's `size` ... */
sl_mem_console_size_done(); /* before the record's constructor allocates */
```

`sl_mem_console_size` gives the size said only for an allocation of the host's size it was said for, and leaves it
said, so a pool that falls back to another reads it again; one said for another size is forgotten. The size said is
per thread. Its second argument is the pool's scale, the host's bytes the pool holds for each byte it counts. A host of
64 bits lays a record whose scalars are aligned to their size out in at most twice its console size: each scalar is at
most twice the console's in size and alignment, so each field lands at most twice as far in, and the 8 bytes of a
vtable pointer the host moves first are the 4 the console placed later, doubled. A scale of `sizeof(void *) / 4` holds
every such record. A record the slot does not hold, as on a host of 32 bits that aligns doubles to 8 and moves a
vtable pointer first, is counted at the fewest bytes whose slot holds it, never written past its slot nor refused; the
library logs it as an error and counts it, and `sl_mem_console_size_overruns` gives the count, which a port's tests
expect to be 0.

### Main memory and ARAM

The dolphin_os kit makes the console's main memory one arena whose first byte stands for physical address 0, so the
SDK's physical addresses are offsets into it. Low memory comes first, zeroed except for the fields game code reads,
which the kit writes in the host's byte order. The rest is the arena the SDK hands out: `OSGetArenaLo` and
`OSGetArenaHi` start as the memory past low memory. The Dolphin SDK kit's `OSInit` creates it at
`sl_dolphin_sdk_desc.main_memory_size`, 24 MB by default, up to 64 MB, a multiple of 32 bytes already scaled. A port
without the SDK kit calls `sl_dolphin_os_memory_create` itself.

The SDK's own heaps (`OSCreateHeap` and `OSAlloc`) run in the arena as the SDK's did, first fit in 32-byte cells, and
are no safer between threads than the SDK's were.

In a build with AddressSanitizer the kit marks these heaps for it, since to the sanitizer the arena is one valid
block. A heap's free cells, each cell's 32-byte header and each block's bytes past the size asked for are poisoned, so
a read or write outside what the game asked for is reported where it is made, as a `use-after-poison`: a write past a
block, a use after `OSFree`, or a structure the host lays out larger than the size the game asked for. A block is
addressable for exactly the bytes asked for, and a freed block is poisoned whole. The addresses and sizes are those
of any other build, so a sanitized run is the same run. `OSDestroyHeap`, a new `OSInitAlloc` and the kit's shutdown
take the marks off. A game's own allocator that carves its blocks from one of these can mark them the same way, with
`ASAN_POISON_MEMORY_REGION` and `ASAN_UNPOISON_MEMORY_REGION` of `<sanitizer/asan_interface.h>`, in the sanitized
build only.

ARAM is host memory of `sl_dolphin_sdk_desc.aram_size`, 16 MB at most, allocated at the first `ARInit`. It is not an
arena. Addresses in it stay the console's offsets, and an `ARQ` request copies at once, with its callback in interrupt
context after `ARQPostRequest` returns ([Audio](audio.md#the-dolphin-sdk-kit)).

### The program's data

`sl_mem_image_data` gives the address ranges of the read-only and initialized data of the program's executable, and
`sl_mem_image_zero_data` those of its zero-initialized data. The executable holds the game's static data, whether
sonarlib is linked into it or is the shared `libsonar`. A game built into a shared library of its own is not read.
They read ELF executables only and return 0 on other hosts.
