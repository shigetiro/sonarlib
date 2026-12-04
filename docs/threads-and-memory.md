# Threads, time and memory

The API for the console's CPU model, time, reset and memory is in `sonar/os.h` (the CPU model), `sonar/mem.h` (arenas
and heaps) and `sonar/alloc.h` (the allocator); the headers give each call's contract.

## The CPU model

GameCube code was written for one CPU core. Its threads never ran at the same time, a higher-priority thread ran as
soon as it was ready, and interrupts ran between any two instructions where the game had not disabled them. A
decompiled game depends on all of this without saying so, and the CPU model keeps it true on a multi-core host.

Game threads are host threads that run game code only while they hold the CPU token. The token changes hands only at
handoff points, which are the calls in `sonar/os.h` a game thread makes. sonarlib never preempts the holder, so a loop
that never calls into the model keeps the token. A larger priority number runs first; a newly ready thread that
outranks the holder takes the token at the holder's next handoff point, and threads of equal priority are never
time-sliced. A kit whose SDK counts 0 as most urgent maps priority `p` to `-p`.

Alarms and raised interrupts run their callbacks in interrupt context, on the host thread that delivers them, while
the interrupted thread stays held. Interrupt context takes the token ahead of every thread, at the next handoff point
of a thread whose interrupts are enabled, and uses only the non-blocking forms of the calls. Each function's comment
names who may call it. A host thread outside the model, such as the main thread, reaches game threads only by raising
interrupts and setting alarms.

### Starting and stopping

`sl_os_start` starts the model, from a thread that is not a game thread, after `sl_init` and before the runtime. Its
`deterministic` must match the runtime's.

```c
sl_os_desc os = {SL_SIZE(sl_os_desc)};
os.time_base_hz = SL_OS_TIME_BASE_GAMECUBE; /* 0 means the same; SL_OS_TIME_BASE_WII for a Wii game */
sl_result result = sl_os_start(&os);
```

`sl_shutdown` stops the model after the runtime. A thread still blocked with game code on its stack never runs again:
its host thread is parked, so its stack objects are never destroyed, as on the console.

### Game threads

`sl_os_thread_create` makes a game thread and `sl_os_thread_start` makes it ready. The game's own main usually runs on
one, which then starts the runtime and owns the ticks ([Game-thread mode](time-and-frames.md#game-thread-mode)):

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

`sl_os_thread_attach` makes the calling host thread a game thread instead, as the console's boot thread was; it must
call `sl_os_thread_exit` before the model stops. A thread that exits parks with the game's frames on its stack,
unwinding nothing. sonarlib sizes every game thread's host stack, 1 MiB by default: the stack a game passes to the
SDK is too small for native code, so the kits ignore it.

A game thread that makes a blocking host call, such as a synchronous file read, gives the token up for it so the other
game threads keep running. Between the two calls it must not touch game state or call the model:

```c
sl_os_token_release();
result = sl_fs_read(file, offset, buffer, size, &read);
sl_os_token_acquire();
```

### Interrupts

An interrupt source, made with `sl_os_irq_create`, is a callback that runs in interrupt context once for each
`sl_os_irq_raise`, which any thread may call without blocking. The retrace, the audio frames and the kits' disc and
card completions are sources.

`sl_os_irq_disable`, `sl_os_irq_enable` and `sl_os_irq_restore` keep interrupt context out of the calling thread
exactly where the game disabled interrupts. The state belongs to the thread, as the console saved it with the
thread's registers, so a thread that waits with interrupts disabled lets interrupts run while others hold the token.
The retrace that ends a `sl_retrace_wait` or `sl_tick_wait` has run its interrupt by the time the wait returns, even
with the thread's interrupts disabled, so a game that counts retraces counts each one once.

### Queues, mutexes, conditions and alarms

Message queues never allocate and can keep their messages in the array the game passed. Mutexes are recursive with
priority inheritance. `SL_OS_BLOCK` waits, on game threads only; `SL_OS_NOBLOCK` returns `SL_ERROR_BUSY` instead and
is the form interrupt context and outside threads use.

An alarm runs its callback in interrupt context at a time base value, set with `sl_os_alarm_set` at an absolute time
or `sl_os_alarm_set_in` after a delay. A periodic alarm fires at `due + n * period`, computed from `n`, so it never
drifts.

## Deterministic mode

With `sl_os_desc.deterministic` set, the same inputs give the same interleaving of game threads and interrupts on every
run. Time is by default the runtime's virtual time, which moves only with its ticks and retraces; interrupts and alarms
arrive only at `sl_os_irq_dispatch`, which the runtime calls once per retrace; and the calendar starts at
`start_calendar`, which a replay takes from its recording. While no game thread can run, the runtime moves time on
retrace by retrace, so a sleep or an alarm still comes. A thread in a blocking host call holds time until it returns.

A yield never moves time. A loop that spins until another thread or an interrupt sets a flag must call
`sl_os_thread_sleep(1)` instead, which waits for the next fixed point, or it spins forever.
[Deterministic and paced runs](time-and-frames.md#deterministic-and-paced-runs) covers the runtime's side.

## Time, the calendar and system settings

`sl_os_get_ticks` is the console's time base: ticks since 2000-01-01 00:00 local time, plus the clock offset the game
set. `sl_os_set_ticks` changes that offset and never the host's clock.

`sl_os_settings` holds the console's battery-backed settings: the language, the sound mode, progressive scan, the
component cable, PAL60, the font encoding and the clock offset. `sl_os_settings_bind` makes them the library settings
`sonar.system.*` ([The library's settings](settings-and-overlay.md#the-librarys-settings)). Call it on the main thread
after loading the settings file and before the game boots. The font encoding has no setting: it follows the disc's
region, and the port sets it with `sl_os_settings_set`.

## Reset

A game resets by booting again with a reset code and, for a hot reset, a region of memory it keeps. `sl_os_reset`
re-launches the process with the code and up to `SL_OS_RESET_REGION_MAX` bytes of region, and returns only on
failure. In the new process `sl_os_boot_reset` gives them back, and returns 0 after a cold boot:

```c
uint32_t code = 0;
size_t region_size = 0;
if (sl_os_boot_reset(&code, reset_buffer, sizeof reset_buffer, &region_size)) {
    /* booted from a reset: code and reset_buffer hold what the old process gave */
}
```

The default handler re-executes the program on Linux. Elsewhere `sl_os_reset` is `SL_ERROR_UNSUPPORTED` until the
port installs a handler with `sl_os_set_reset_handler`; reset is not tested on Windows or macOS.

A run no player drives ends at its reset with status 0 instead of booting again: one a device script or a replay
drives, or a headless run on unpaced virtual time. Launched again it would play the same input to the same reset
forever, so a scripted test of a path that resets ends there cleanly.

## The SDK's OS calls

A port that keeps the game's OS calls links the Dolphin SDK kit
([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)). Its OS functions are thin glue onto the model through
the dolphin_os kit (`sonar/kit/dolphin_os/dolphin_os.h`). Nothing emulates the console's processor.

Each SDK object, an `OSMessageQueue`, `OSMutex`, `OSCond`, `OSAlarm` or thread queue, stays the game's own struct at
the game's address, bound to a model object by that address. The port checks that its SDK headers declare the kit's
layouts with `sonar/kit/dolphin_sdk/layout_check.h`. Threads are the exception: the kit keeps each thread's state
itself and copies into the game's `OSThread` only the fields game code reads.

`OSInit` creates main memory and binds the calling game thread as the SDK's default thread, so the game's main must
already run on a game thread when it calls `OSInit`. `OSGetTime` and `OSGetTick` read the model's time base. The caches
have nothing to do, contexts hold no registers, and `OSLink` links nothing. `OSResetSystem` runs the game's reset
functions in priority order, then resets through `sl_os_reset`; a reset that forces the console's menu ends the
program instead, since a host has no such menu.

A seam that replaces a game's jump into another program of its disc, such as a launcher, calls
`sl_dolphin_sdk_start_program`, which logs the program's name and restarts the game.

## Memory

### The allocator

Every allocation the library makes goes through the allocator `sl_init_desc.allocator` gives, or the system's when it
is NULL. Its two functions are called from several threads at once:

```c
static void* port_alloc(void* user, size_t size, size_t align) { return game_heap_alloc(size, align); }
static void port_free(void* user, void* ptr, size_t size, size_t align) { game_heap_free(ptr, size); }

static const sl_allocator allocator = {port_alloc, port_free, NULL};
sl_init_desc desc = {SL_SIZE(sl_init_desc)};
desc.allocator = &allocator;
```

A port that replaces the global `operator new` with its game's also serves every C++ library in the process, such as
a GPU driver's shader compiler. sonarlib opens a host scope around calls that may reach such code, every call into the
render module among them. The port's `operator new` checks `sl_mem_is_in_host_scope` and sends those requests to the
host's allocator. Glue that calls platform code opens its own scope with `sl_mem_host_scope_begin` and
`sl_mem_host_scope_end`.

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

Create arenas after `sl_init` and destroy them before `sl_shutdown`. `sl_mem_scale_size` grows a console size by a
ratio, the edit that makes room for 64-bit pointers. Guards around the arena and after each registered heap hold a
pattern that `sl_mem_arena_check` verifies, logging the first damaged byte and its owner. The debug option `fill`
fills the arena with a pattern at creation, and blocks freed through `sl_mem_arena_note_free`, so reads of memory
nobody wrote stand out.

`place_align` and `place_offset` put the arena's first byte at a host address that is `place_offset` past a multiple
of `place_align`, so its low bits are the same on every run. The arena is then reserved from the host's address
space and only its own pages are committed, so it costs no more memory. Where the host cannot reserve that much, as a
32-bit host cannot for 2^32, the arena comes from the allocator, unplaced.

A port's heap code registers each heap it carves with `sl_mem_heap_register`, reports its use with
`sl_mem_heap_note_used`, and on failure logs what `sl_mem_heap_describe_failure` gives: the heap, its size, its
high-water mark and the request.

A pool the game sizes in console bytes fills where the console's did only if its allocator counts each record at its
console size. The port's `layout` pass says that size before each such allocation ([Pools](porting.md#pools)), and the
pool's allocator reads it:

```c
/* the size said for this allocation, else size; the pool holds 2 host bytes for each it counts */
size_t console = sl_mem_console_size(size, 2);
/* ... find a node of `console` bytes in the pool's count, its slot 2 * console bytes, holding the host's `size` ... */
sl_mem_console_size_done(); /* before the record's constructor allocates */
```

A scale of `sizeof(void *) / 4` holds every record whose scalars are aligned to their size. A record its slot does
not hold is logged as an error and counted by `sl_mem_console_size_overruns`, which a port's tests expect to be 0.

### Main memory and ARAM

The dolphin_os kit makes the console's main memory one arena whose first byte stands for physical address 0, so the
SDK's physical addresses are offsets into it. The Dolphin SDK kit's `OSInit` creates it at
`sl_dolphin_sdk_desc.main_memory_size`, 24 MB by default and already scaled; a port without the SDK kit calls
`sl_dolphin_os_memory_create`. The SDK's own heaps run in it as the SDK's did, and are no safer between threads than
they were.

On a 64-bit host the kit places the memory so that physical 0 lies at a host address whose low 32 bits are
0x80000000 (`SL_DOLPHIN_OS_BASE_CACHED`). A pointer into it, cast to 32 bits, is then the console's address, and
game code that keeps one, as a key or mixed into a value, does the same on every run, so state hashes match across
runs with address randomization. A 32-bit host has no such address free: there the memory comes from the allocator
and such values follow the host's addresses.

Under AddressSanitizer the kit poisons these heaps' free cells, headers and the bytes past each block's requested
size, so a write past a block, a use after `OSFree`, or a structure the host lays out larger than the game asked for
is reported where it happens.

ARAM is host memory of `sl_dolphin_sdk_desc.aram_size`, allocated at the first `ARInit`. Its addresses stay the
console's offsets, and an `ARQ` request copies at once, with its callback in interrupt context after
`ARQPostRequest` returns ([Audio](audio.md#the-dolphin-sdk-kit)).

`sl_mem_image_data` and `sl_mem_image_zero_data` give the address ranges of the executable's static data. They read
ELF executables only and return 0 on other hosts.
