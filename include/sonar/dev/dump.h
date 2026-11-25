// SPDX-License-Identifier: GPL-3.0-or-later
/* State dumps: the game's global data and its arenas written to a file at a chosen tick, for finding the first
   variable where two runs diverge. Dumps are read-only: nothing restores
   them, and they place no rules on ports.

   A dump holds the executable image's writable data as raw bytes at their link addresses (the addresses the
   build's symbol table states), the image's load bias and build ID, every arena (mem.h) with its registered heaps,
   and each game thread's stack range (os.h) without its bytes. It holds no symbols: sl-symbols writes a manifest
   of the build's symbol table, and sl-dump-compare names the variables that differ by reading each dump with its
   build's manifest. Pointers compare by what they point to, a symbol and offset, an arena and offset, or a game
   thread and an offset in its stack, so dumps from runs with different load addresses, arena addresses or stack
   addresses compare equal when their state is.

   Writing a dump allocates a buffer the size of the image's writable data. Requests cost one atomic load per tick
   while none is pending. Only executables on ELF hosts are supported; elsewhere writing fails with
   SL_ERROR_UNSUPPORTED. */
#ifndef SONAR_DEV_DUMP_H
#define SONAR_DEV_DUMP_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* Requests that may wait at once. */
#define SL_DUMP_MAX_REQUESTS 8

typedef struct sl_dump_desc {
    /* required: the virtual path written (fs.h), such as "user:dumps/tick600.sldump". The file is replaced, and
       the directory holding it created when missing. Copied. */
    const char* path;
    /* sl_dump_request: the tick whose boundary writes the dump. sl_dump_write ignores it. */
    uint64_t tick;
} sl_dump_desc;

/* Writes a dump now. The game's state should be quiet: call it from the game's frame thread between ticks, or
   from a thread holding the CPU token (os.h). The dump records the tick in progress. SL_ERROR_UNSUPPORTED where
   the image cannot be read, the file system's errors for the path. Game thread. */
SL_DEV_API sl_result sl_dump_write(const sl_dump_desc* desc);

/* Writes a dump at the boundary that begins tick desc->tick, before the boundary's other work (runtime.h), so it
   holds the state the game left at the end of the tick before. The tick thread writes it while it holds the CPU
   token, so no other game thread runs meanwhile. A request for a tick already begun fails with
   SL_ERROR_INVALID_ARGUMENT; SL_ERROR_BUSY when SL_DUMP_MAX_REQUESTS are waiting. A write that fails is logged.
   Requests are forgotten by sl_shutdown. Any thread. */
SL_DEV_API sl_result sl_dump_request(const sl_dump_desc* desc);

/* Requests still waiting. Any thread. */
SL_DEV_API uint32_t sl_dump_get_pending(void);

SL_EXTERN_C_END

#endif
