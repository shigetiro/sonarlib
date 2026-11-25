// SPDX-License-Identifier: GPL-3.0-or-later
// The CPU hold the runtime takes at a fixed point, which audio and the tests take too. Internal; C, so the C tests
// reach it.
#pragma once

#include <sonar/config.h>

SL_EXTERN_C_BEGIN

/* Waits until no game thread holds the token or is ready, and keeps every game thread from taking it until
   sl_os_hold_end. The runtime holds the CPU at a deterministic fixed point to move virtual time and dispatch
   interrupts with nothing running. A game thread gives its token up first, and at sl_os_hold_end is ready again
   before the token passes, then returns holding it. The other threads run until each blocks, so one that spins
   without blocking delays the hold for good. Holds do not nest. Game thread, or any thread that is not a game
   thread. */
SL_API void sl_os_hold_begin(void);
SL_API void sl_os_hold_end(void);

SL_EXTERN_C_END
