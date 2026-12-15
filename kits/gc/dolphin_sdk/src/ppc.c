// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library ppc, under its own names. The host orders its own memory accesses for the code it runs, so the
   processor's synchronization has nothing to do. Special-purpose register helpers keep host-side shadow state. */
#include "internal.h"

#include <sonar/log.h>

#include <stdint.h>
#include <stdlib.h>

/* void PPCSync(void) */
void PPCSync(void);
/* void PPCHalt(void) */
void PPCHalt(void);
/* u32 PPCMfmsr(void) */
uint32_t PPCMfmsr(void);
/* void PPCMtmsr(u32 newMSR) */
void PPCMtmsr(uint32_t val);
/* u32 PPCMffpscr(void) */
uint32_t PPCMffpscr(void);
/* void PPCMtfpscr(u32 newFPSCR) */
void PPCMtfpscr(uint32_t val);
/* u32 PPCMfhid2(void) */
uint32_t PPCMfhid2(void);

static uint32_t shadow_msr = 0x0000B032u;
static uint32_t shadow_fpscr = 0u;

void PPCSync(void) {}

void PPCHalt(void) {
    SL_ERROR("ppc", "PPCHalt() called");
    sl_log_flush();
    abort();
}

uint32_t PPCMfmsr(void) { return shadow_msr; }
void PPCMtmsr(uint32_t val) { shadow_msr = val; }
uint32_t PPCMffpscr(void) { return shadow_fpscr; }
void PPCMtfpscr(uint32_t val) { shadow_fpscr = val; }
uint32_t PPCMfhid2(void) { return 0u; }
