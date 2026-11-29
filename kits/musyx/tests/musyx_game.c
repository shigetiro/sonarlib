// SPDX-License-Identifier: GPL-3.0-or-later
/* The rest of MusyX, as far as the kit's cases need it: the globals and tables the layer reads, a heap behind
   salMalloc, an envelope that holds full volume until a case ends it, and the frame's passes, which count their
   calls. Compiled against the kit's own declarations, so each definition has the type the layer calls. */
#include "../src/internal.h"
#include "musyx_game.h"

#include <sonar/os.h>

#include <string.h>

u8 sndActive;
SynthInfo synthInfo;
/* Read only by DLS volumes and envelopes, which the cases leave alone: a ramp and zeros. */
f32 dspDLSVolTab[129];
u8 dspScale2IndexTab[1024];

sl_test_musyx_seen sl_test_musyx_game;

#define HEAP_BYTES (2u << 20)
static _Alignas(32) u8 heap[HEAP_BYTES];

void sl_test_musyx_game_reset(void) {
    u32 i;
    memset(&sl_test_musyx_game, 0, sizeof sl_test_musyx_game);
    sndActive = 0;
    memset(&synthInfo, 0, sizeof synthInfo);
    synthInfo.mix_frq = 32000;
    for (i = 0; i < 129; ++i)
        dspDLSVolTab[i] = (f32)i / 128.0f;
}

void sl_test_musyx_game_fill_heap(u8 byte) { memset(heap, byte, sizeof heap); }

u8 sl_test_musyx_voice_studio(s32 v) { return dspVoice[v].studio; }

/* Rounded up to 32 bytes, as MusyX's heap hands memory out; never freed. */
f32* salMalloc(s32 bytes) {
    const u32 size = ((u32)bytes + 31u) & ~31u;
    const u32 limit = sl_test_musyx_game.heap_limit != 0 ? sl_test_musyx_game.heap_limit : HEAP_BYTES;
    u8* p;
    if (bytes < 0 || size > limit - sl_test_musyx_game.heap_used)
        return NULL;
    p = heap + sl_test_musyx_game.heap_used;
    sl_test_musyx_game.heap_used += size;
    return (f32*)(void*)p;
}

void salFree(void* addr) { (void)addr; }

/* Full volume from the start, steady, until a case sets envelope_done. */
u32 adsrSetup(ADSR_VARS* adsr) {
    adsr->current_volume = 0x7FFF << 16;
    adsr->current_delta = 0;
    return 0;
}

u32 adsrHandle(ADSR_VARS* adsr, u16* adsr_start, u16* adsr_delta) {
    (void)adsr;
    *adsr_start = 0x7FFF;
    *adsr_delta = 0;
    return sl_test_musyx_game.envelope_done != 0;
}

u32 adsrRelease(ADSR_VARS* adsr) {
    (void)adsr;
    ++sl_test_musyx_game.releases;
    return 0;
}

u32 adsrStartRelease(ADSR_VARS* adsr, u32 rtime) {
    (void)adsr;
    (void)rtime;
    return 0;
}

u32 adsrConvertTimeCents(s32 timeCents) { return (u32)timeCents; }

static void pass(int* count) {
    ++*count;
    if (sl_os_is_started() && !sl_os_is_irq_active())
        ++sl_test_musyx_game.outside_interrupt;
}

void streamHandle(void) { pass(&sl_test_musyx_game.stream); }

void streamCorrectLoops(void) { pass(&sl_test_musyx_game.stream_loops); }

void synthHandle(u32 deltaTime) {
    pass(&sl_test_musyx_game.synth);
    sl_test_musyx_game.delta = deltaTime;
    sl_test_musyx_game.offsets |= 1 << hwGetTimeOffset();
}

void seqHandle(u32 deltaTime) {
    pass(&sl_test_musyx_game.seq);
    sl_test_musyx_game.delta = deltaTime;
}

void s3dHandle(void) { pass(&sl_test_musyx_game.s3d); }

void vsSampleUpdates(void) { pass(&sl_test_musyx_game.vs); }
