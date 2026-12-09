// SPDX-License-Identifier: GPL-3.0-or-later
/* The layer's DSP control on core: its studios and voices, and salBuildCommandList without the command list. The
   builder keeps the original's body, with what it reads and writes in each voice's parameter block (_PB), the
   patch list that changed a block at a millisecond of the frame, its studios' depop fades and its cycle budget. The
   block stays the mirror of the DSP's state that the layer reads and writes. Where the original linked a block into
   the DSP's list, the kit gives the voice to its core voice (run_voice):

   - A new voice's source, from the block's format, addresses, coefficients and contexts, in the layer's ARAM
     (sl_mx_aram); an existing voice's loop, end and loop context, when they changed (sl_voice_set_loop).
   - Its parameters at the frame's start, and again at each millisecond whose patches change the block. The block's
     ramps (the envelope, and each send the DSP mixes by mixerCtrl) are first brought to that millisecond in the
     DSP's integer steps. A patch of the block's state starts or stops the voice at that millisecond.
   - A voice the DSP no longer runs is stopped.

   At the frame's start, sl_mx_read_back writes what core's voices left into their blocks, as the DSP wrote back its
   own: the address, the loop count, the decoder's context and each mixed send's last sample, for the depop fades.
   The heard studio's fades start core's buses (sl_audio_set_bus_start).

   Core plays the first active master studio. What it does not play is counted in sl_musyx_stats:
   - the other studios, whose voices play with their sends at 0 (unheard_voices);
   - studio inputs (lost_inputs);
   - the interaural delay (itd_voices);
   - the HRTF;
   - voices the budget drops (budget_drops).
   A refusal by core is counted (voice_errors) and logged once.

   The cache operations are gone. The command list's memory is still taken, so the game's heap is laid out as on the
   console.

   Kept from the original (docs/kits-and-formats.md, "MusyX"):
   - a voice whose envelope ends in the patch loop gets message 0 twice (bug 2);
   - compression types 1, 2 and 3 set no loopType (bug 3);
   - a non-looping voice's end address is one past its last sample (bug 4);
   - salInitDspCtrl leaks what it took when it fails (bug 7);
   - the budget's overrun sends message 1 to a voice it had just ended with message 0 (bug 16).

   Changed:
   - an unknown compression type's addresses are 0, where the original's were whatever was left (bug 6);
   - salInitDspCtrl checks the block and patch list allocations (bug 7);
   - the sort's list holds 256 voices, where the original's 64 could overflow (bug 9);
   - salInitDspCtrl sets each voice's studio to 0, where the original left what the heap held (bug 17).

   Adapted from pso-decomp (https://github.com/zeroz41/pso-decomp, commit af26353e60, MIT, copyright 2026 zeroz41
   and all pso-decomp contributors): src/musyx/runtime/hw_dspctrl.c. Its notice is in internal.h. */
#include "internal.h"

#include <sonar/adpcm.h>

#include <string.h>

static const char* const log_module = "musyx";

DSPstudioinfo dspStudio[8];
u32 dspARAMZeroBuffer;
u16* dspCmdList;
u32 dspHRTFOn;
void* dspHrtfHistoryBuffer;
s32* dspSurround;
void* dspITDBuffer;
DSPvoice* dspVoice;
SND_MESSAGE_CALLBACK salMessageCallback;

static int voice_logged;

/* A refusal by core: counted, and the first logged. */
static void voice_error(sl_result result, const char* what) {
    ++sl_mx_stats.voice_errors;
    if (!voice_logged) {
        voice_logged = 1;
        SL_ERROR(log_module, "core refused a voice's %s: %s; counted in voice_errors, logged once", what,
                 sl_result_string(result));
    }
}

static void salInitHRTFBuffer(void);

/* u32 salInitDspCtrl(u8 numVoices, u8 numStudios, u32 defaultStudioDPL2) */
u32 salInitDspCtrl(u8 numVoices, u8 numStudios, u32 defaultStudioDPL2) {
    u32 i;
    u32 j;
    uaddr itdPtr;

    salNumVoices = numVoices;
    salMaxStudioNum = numStudios;

    dspARAMZeroBuffer = aramGetZeroBuffer();
    if ((dspCmdList = (u16*)salMalloc(SL_MX_CMD_LIST_BYTES))) {
        if ((dspSurround = (s32*)salMalloc(SL_MX_SURROUND_BYTES))) {
            memset(dspSurround, 0, SL_MX_SURROUND_BYTES);
            if ((dspVoice = (DSPvoice*)salMalloc((s32)(salNumVoices * sizeof(DSPvoice))))) {
                if ((dspITDBuffer = salMalloc((s32)(salNumVoices * SL_MX_ITD_BYTES_PER_VOICE)))) {
                    itdPtr = (uaddr)dspITDBuffer;
                    for (i = 0; i < salNumVoices; ++i) {
                        dspVoice[i].state = 0;
                        dspVoice[i].postBreak = 0;
                        dspVoice[i].startupBreak = 0;
                        dspVoice[i].lastUpdate.pitch = 0xff;
                        dspVoice[i].lastUpdate.vol = 0xff;
                        dspVoice[i].lastUpdate.volA = 0xff;
                        dspVoice[i].lastUpdate.volB = 0xff;
                        dspVoice[i].pb = (_PB*)salMalloc(sizeof(_PB));
                        /* Changed: the original wrote through these unchecked (bug 7). */
                        if (dspVoice[i].pb == NULL)
                            return 0;
                        memset(dspVoice[i].pb, 0, sizeof(_PB));
                        dspVoice[i].patchData = salMalloc(SL_MX_PATCH_BYTES);
                        if (dspVoice[i].patchData == NULL)
                            return 0;
                        /* The block's own address and its patch list's, which the DSP read; the console's 32 bits
                           of the host's. */
                        dspVoice[i].pb->currHi = (u16)((uaddr)dspVoice[i].pb >> 16);
                        dspVoice[i].pb->currLo = (u16)(uaddr)dspVoice[i].pb;
                        dspVoice[i].pb->update.dataHi = (u16)((uaddr)dspVoice[i].patchData >> 16);
                        dspVoice[i].pb->update.dataLo = (u16)(uaddr)dspVoice[i].patchData;
                        dspVoice[i].pb->itd.bufferHi = (u16)((u32)itdPtr >> 16);
                        dspVoice[i].pb->itd.bufferLo = (u16)itdPtr;
                        dspVoice[i].itdBuffer = (void*)itdPtr;
                        itdPtr += SL_MX_ITD_BYTES_PER_VOICE;
                        dspVoice[i].virtualSampleID = 0xFFFFFFFF;
                        /* Changed: the original left it as the heap held it, and hwSetVolume reads it before the
                           voice's first hwStart sets it (bug 17). */
                        dspVoice[i].studio = 0;
                        for (j = 0; j < 5; ++j) {
                            dspVoice[i].changed[j] = 0;
                        }
                        /* The kit's: its core voice is made by sl_mx_start_audio. */
                        dspVoice[i].voice.id = 0;
                        dspVoice[i].linked = 0;
                        dspVoice[i].linking = 0;
                        dspVoice[i].sends_mixed = 0;
                        dspVoice[i].loops_base = 0;
                        memset(&dspVoice[i].loop_sent, 0, sizeof dspVoice[i].loop_sent);
                    }

                    for (i = 0; i < salMaxStudioNum; ++i) {
                        dspStudio[i].state = 0;
                        if (!(dspStudio[i].spb = (_SPB*)salMalloc(sizeof(_SPB)))) {
                            return 0;
                        }

                        if (!(dspStudio[i].main[0] = (s32*)salMalloc(SL_MX_STUDIO_MAIN_BYTES))) {
                            return 0;
                        }

                        memset(dspStudio[i].main[0], 0, SL_MX_STUDIO_MAIN_BYTES);
                        dspStudio[i].main[1] = dspStudio[i].main[0] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxA[0] = dspStudio[i].main[1] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxA[1] = dspStudio[i].auxA[0] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxA[2] = dspStudio[i].auxA[1] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxB[0] = dspStudio[i].auxA[2] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxB[1] = dspStudio[i].auxB[0] + SL_MX_STUDIO_BUFFER_WORDS;
                        dspStudio[i].auxB[2] = dspStudio[i].auxB[1] + SL_MX_STUDIO_BUFFER_WORDS;
                        memset(dspStudio[i].spb, 0, sizeof(_SPB));
                        dspStudio[i].hostDPopSum.l = dspStudio[i].hostDPopSum.r = dspStudio[i].hostDPopSum.s = 0;
                        dspStudio[i].hostDPopSum.lA = dspStudio[i].hostDPopSum.rA = dspStudio[i].hostDPopSum.sA = 0;
                        dspStudio[i].hostDPopSum.lB = dspStudio[i].hostDPopSum.rB = dspStudio[i].hostDPopSum.sB = 0;
                    }
                    salActivateStudio(0, 1, defaultStudioDPL2 ? SND_STUDIO_TYPE_DPL2 : SND_STUDIO_TYPE_STD);
                    if (!(dspHrtfHistoryBuffer = salMalloc(SL_MX_HRTF_BYTES))) {
                        return 0;
                    }

                    salInitHRTFBuffer();
                    return 1;
                }
            }
        }
    }

    return 0;
}

/* void salInitHRTFBuffer(void) */
static void salInitHRTFBuffer(void) { memset(dspHrtfHistoryBuffer, 0, SL_MX_HRTF_BYTES); }

/* void salActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type) */
void salActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type) {
    memset(dspStudio[studio].main[0], 0, SL_MX_STUDIO_MAIN_BYTES);
    memset(dspStudio[studio].spb, 0, sizeof(_SPB));
    dspStudio[studio].hostDPopSum.l = dspStudio[studio].hostDPopSum.r = dspStudio[studio].hostDPopSum.s = 0;
    dspStudio[studio].hostDPopSum.lA = dspStudio[studio].hostDPopSum.rA = dspStudio[studio].hostDPopSum.sA = 0;
    dspStudio[studio].hostDPopSum.lB = dspStudio[studio].hostDPopSum.rB = dspStudio[studio].hostDPopSum.sB = 0;
    memset(dspStudio[studio].auxA[0], 0, 0x780);
    memset(dspStudio[studio].auxB[0], 0, 0x780);
    dspStudio[studio].voiceRoot = NULL;
    dspStudio[studio].alienVoiceRoot = NULL;
    dspStudio[studio].state = 1;
    dspStudio[studio].isMaster = (u8)isMaster;
    dspStudio[studio].numInputs = 0;
    dspStudio[studio].type = type;
    dspStudio[studio].auxAHandler = dspStudio[studio].auxBHandler = NULL;
}

/* void salDeactivateStudio(u8 i) */
void salDeactivateStudio(u8 i) { dspStudio[i].state = 0; }

/* u32 salCheckVolErrorAndResetDelta(u16* dsp_vol, u16* dsp_delta, u16* last_vol, u16 targetVol, u16* resetFlags,
                                     u16 resetMask) */
static u32 salCheckVolErrorAndResetDelta(u16* dsp_vol, u16* dsp_delta, u16* last_vol, u16 targetVol, u16* resetFlags,
                                         u16 resetMask) {
    s16 d;
    s16 x;

    if (targetVol != *last_vol) {
        d = (s16)((s16)targetVol - (s16)*last_vol);
        if (d >= 32 && d < 160) {
            x = (s16)(d >> 5);
            if (x < 5) {
                resetFlags[x] |= resetMask;
            }

            *dsp_delta = 1;
            *last_vol = (u16)(*last_vol + (x << 5));
            return 1;
        }

        if (-32 >= d && -160 < d) {
            x = (s16)(-d >> 5);
            if (x < 5) {
                resetFlags[x] |= resetMask;
            }
            *dsp_delta = 0xFFFF;
            *last_vol = (u16)(*last_vol - (x << 5));
            return 1;
        }

        if (targetVol == 0 && d > -32) {
            *dsp_vol = *last_vol = 0;
        }
    }

    *dsp_delta = 0;
    return 0;
}

/* static inline void AddDpop(s32* sum, s16 delta) */
static void AddDpop(s32* sum, s16 delta) {
    *sum += (int)delta;
    *sum = (*sum > 0x7fffff) ? 0x7fffff : (*sum < -0x7fffff ? -0x7fffff : *sum);
}

/* void HandleDepopVoice(DSPstudioinfo* stp, DSPvoice* dsp_vptr) */
static void HandleDepopVoice(DSPstudioinfo* stp, DSPvoice* dsp_vptr) {
    _PB* pb;
    dsp_vptr->postBreak = 0;
    dsp_vptr->pb->state = 0;
    pb = dsp_vptr->pb;

    AddDpop(&stp->hostDPopSum.l, pb->dpop.aL);
    AddDpop(&stp->hostDPopSum.r, pb->dpop.aR);

    if ((pb->mixerCtrl & 0x04) != 0) {
        AddDpop(&stp->hostDPopSum.s, pb->dpop.aS);
    }

    if ((pb->mixerCtrl & 0x01) != 0) {
        AddDpop(&stp->hostDPopSum.lA, pb->dpop.aAuxAL);
        AddDpop(&stp->hostDPopSum.rA, pb->dpop.aAuxAR);

        if ((pb->mixerCtrl & 0x14) != 0) {
            AddDpop(&stp->hostDPopSum.sA, pb->dpop.aAuxAS);
        }
    }

    if ((pb->mixerCtrl & 0x12) != 0) {
        AddDpop(&stp->hostDPopSum.lB, pb->dpop.aAuxBL);
        AddDpop(&stp->hostDPopSum.rB, pb->dpop.aAuxBR);

        if ((pb->mixerCtrl & 0x4) != 0) {
            AddDpop(&stp->hostDPopSum.sB, pb->dpop.aAuxBS);
        }
    }
}

/* void SortVoices(DSPvoice** v, s32 left, s32 right) */
static void SortVoices(DSPvoice** v, s32 left, s32 right) {
    DSPvoice** pm;
    s32 i;
    s32 last;
    DSPvoice* t;
    DSPvoice* e;
    DSPvoice** pl;

    if (left >= right) {
        return;
    }
    pl = &v[left];
    pm = &v[(left + right) / 2];
    t = *pl;
    *pl = *pm;
    *pm = t;
    last = left;
    for (i = left + 1; i <= right; i++) {
        e = v[i];
        if (e->prio < (*pl)->prio) {
            last++;
            t = v[last];
            v[last] = e;
            v[i] = t;
        }
    }
    pm = &v[last];
    t = *pl;
    *pl = *pm;
    *pm = t;
    SortVoices(v, left, last - 1);
    SortVoices(v, last + 1, right);
}

/* The DSP's cycles for a voice by its mixerCtrl, and by its source type and pitch's integer part. */
static const u16 dspMixerCycles[32] = {
    1470, 2940, 2940, 4410, 2230, 4460, 4460, 6690, 2470, 4940, 4940, 7410, 3735, 7470, 7470, 11205,
    2940, 3386, 2940, 3386, 2940, 3386, 2940, 3386, 4940, 5687, 4940, 5687, 4940, 5687, 4940, 5687,
};
/* Each send's delta in the block, by halfword, in sl_voice_send's order; its volume is the halfword before. */
static const u16 pbOffsets[9] = {10, 12, 24, 14, 16, 26, 18, 20, 22};
static const u16 dspSRCCycles[3][3] = {
    {2990, 2990, 1115},
    {3300, 3300, 1115},
    {3700, 3700, 1115},
};

/* ---- The kit's: the block given to core ----------------------------------------------------------------------- */

/* Each send's last sample in the block's _PBDPOP, by sl_voice_send. */
static const u8 dpop_index[SL_VOICE_SEND_COUNT] = {0, 3, 6, 1, 4, 7, 2, 5, 8};

#define SEND_BIT(send) (1u << (send))

/* The sends the DSP mixes a block into, by bit of sl_voice_send, as HandleDepopVoice reads its mixerCtrl: bit 0
   aux A, 1 aux B, 2 surround, 4 Pro Logic II's rears (aux B's left and right) with aux A's surround. */
static u16 mixed_sends(u16 mixerCtrl) {
    u32 mask = SEND_BIT(SL_VOICE_SEND_MAIN_L) | SEND_BIT(SL_VOICE_SEND_MAIN_R);
    if ((mixerCtrl & 0x04) != 0)
        mask |= SEND_BIT(SL_VOICE_SEND_MAIN_S);
    if ((mixerCtrl & 0x01) != 0) {
        mask |= SEND_BIT(SL_VOICE_SEND_AUX_A_L) | SEND_BIT(SL_VOICE_SEND_AUX_A_R);
        if ((mixerCtrl & 0x14) != 0)
            mask |= SEND_BIT(SL_VOICE_SEND_AUX_A_S);
    }
    if ((mixerCtrl & 0x12) != 0) {
        mask |= SEND_BIT(SL_VOICE_SEND_AUX_B_L) | SEND_BIT(SL_VOICE_SEND_AUX_B_R);
        if ((mixerCtrl & 0x04) != 0)
            mask |= SEND_BIT(SL_VOICE_SEND_AUX_B_S);
    }
    return (u16)mask;
}

static u32 pb_address(u16 hi, u16 lo) { return ((u32)hi << 16) | lo; }

/* The block's parameters for core, in core's units, where the DSP's volumes and deltas are 1.15: 0x8000 is 1.0.
   A send the DSP does not mix, and every send of a studio core does not play, is 0. Returns the mixed sends. */
static u16 make_params(const _PB* pb, int heard, sl_voice_params* params) {
    const u16* hw = (const u16*)pb;
    u16 mask = mixed_sends(pb->mixerCtrl);
    f32 pitch;
    u32 i;

    memset(params, 0, sizeof *params);
    params->struct_size = sizeof *params;
    /* The ratio is 16.16; the layer's pitches stay under 4.0, and core's limit is 64. */
    pitch = (f32)pb_address(pb->src.ratioHi, pb->src.ratioLo) / 65536.0f;
    params->pitch = pitch > 64.0f ? 64.0f : pitch;
    switch (pb->srcSelect) {
    case 0:
        params->interpolation = SL_VOICE_INTERPOLATION_POLYPHASE;
        /* The layer selects banks 0 to 2 only. */
        params->polyphase_bank = pb->coefSelect <= 3 ? pb->coefSelect : 0;
        break;
    case 1: params->interpolation = SL_VOICE_INTERPOLATION_LINEAR; break;
    default: params->interpolation = SL_VOICE_INTERPOLATION_NONE; break;
    }
    params->volume.value = (f32)pb->ve.currentVolume / 32768.0f;
    params->volume.delta = (f32)(s16)pb->ve.currentDelta / 32768.0f;
    for (i = 0; i < SL_VOICE_SEND_COUNT; ++i) {
        if (!heard || (mask & SEND_BIT(i)) == 0)
            continue;
        params->sends[i].value = (f32)hw[pbOffsets[i] - 1] / 32768.0f;
        params->sends[i].delta = (pb->mixerCtrl & 8) != 0 ? (f32)(s16)hw[pbOffsets[i]] / 32768.0f : 0.0f;
    }
    return mask;
}

/* Brings the block's ramps on by `ms` milliseconds of 32 samples, as the DSP ran them: the envelope, and with
   mixerCtrl's bit 3 each mixed send, in 16-bit steps. A stopped block does not run. */
static void advance(_PB* pb, u16 mask, u32 ms) {
    u16* hw = (u16*)pb;
    u32 i;

    if (pb->state == 0 || ms == 0)
        return;
    if ((pb->mixerCtrl & 8) != 0) {
        for (i = 0; i < SL_VOICE_SEND_COUNT; ++i) {
            if ((mask & SEND_BIT(i)) != 0)
                hw[pbOffsets[i] - 1] = (u16)((s32)hw[pbOffsets[i] - 1] + (s32)(s16)hw[pbOffsets[i]] * 32 * (s32)ms);
        }
    }
    pb->ve.currentVolume = (u16)((s32)pb->ve.currentVolume + (s32)(s16)pb->ve.currentDelta * 32 * (s32)ms);
}

static sl_adpcm_dsp_context loop_context(const _PB* pb) {
    sl_adpcm_dsp_context context;
    context.pred_scale = pb->adpcmLoop.loop_pred_scale;
    context.yn1 = (s16)pb->adpcmLoop.loop_yn1;
    context.yn2 = (s16)pb->adpcmLoop.loop_yn2;
    return context;
}

/* The block's loop, as sl_voice_loop. */
static sl_voice_loop block_loop(const _PB* pb) {
    sl_voice_loop loop = {SL_SIZE(sl_voice_loop)};
    loop.loop = pb_address(pb->addr.loopAddressHi, pb->addr.loopAddressLo);
    loop.end = pb_address(pb->addr.endAddressHi, pb->addr.endAddressLo);
    loop.looping = pb->addr.loopFlag != 0;
    loop.loop_adpcm = loop_context(pb);
    return loop;
}

static int same_loop(const sl_voice_loop* a, const sl_voice_loop* b) {
    return a->loop == b->loop && a->end == b->end && a->looping == b->looping &&
           a->loop_adpcm.pred_scale == b->loop_adpcm.pred_scale && a->loop_adpcm.yn1 == b->loop_adpcm.yn1 &&
           a->loop_adpcm.yn2 == b->loop_adpcm.yn2;
}

/* Refills a 256-byte aligned burst buffer from callback-backed ARAM only when crossing a 256-byte boundary. */
static inline void mx_aram_burst_load(u32 byte_off, u8 chunk[256], u32* chunk_base) {
    const u32 want_base = byte_off & ~255u;
    if (want_base != *chunk_base) {
        const u32 avail = sl_mx_aram_size - want_base;
        const u32 n = avail < 256u ? avail : 256u;
        sl_mx_aram_read_cb(sl_mx_aram_user, want_base, chunk, n);
        if (n < 256u)
            memset(chunk + n, 0, 256u - n);
        *chunk_base = want_base;
    }
}

/* Streaming fill callback used when MusyX ARAM is callback-backed (AICA SPU RAM / VFS / demand pages).
   Decodes contiguous ADPCM frame runs and PCM runs inside a 256-byte stack burst cache, matching
   sonar::audio::read_samples() bit-for-bit. */
static uint32_t mx_aram_voice_fill(void* user, float* out, uint32_t count) {
    DSPvoice* v = (DSPvoice*)user;
    u8 chunk[256];
    u32 chunk_base = 0xFFFFFFFFu;
    u32 produced = 0;

    if (v == NULL || v->fill.stopped || sl_mx_aram_read_cb == NULL || count == 0)
        return 0;

    if (v->fill.format == 0x00) {
        const u64 nibbles = (u64)sl_mx_aram_size * 2u;
        const s16* const coefs = v->fill.coefs;
        u32 at = v->fill.current;
        u8 pred_scale = (u8)(v->fill.adpcm.pred_scale & 0xffu);
        s32 predictor = (pred_scale >> 4) & 7;
        s32 c1 = coefs[predictor * 2];
        s32 c2 = coefs[predictor * 2 + 1];
        s32 scale = 1 << (pred_scale & 0xf);
        s32 yn1 = v->fill.adpcm.yn1;
        s32 yn2 = v->fill.adpcm.yn2;

        while (produced < count) {
            if ((at & 15u) < 2u) {
                const u32 hdr_byte = (at >> 1) & ~7u;
                if ((at >> 1) >= sl_mx_aram_size) {
                    v->fill.stopped = 1;
                    break;
                }
                mx_aram_burst_load(hdr_byte, chunk, &chunk_base);
                pred_scale = chunk[hdr_byte - chunk_base];
                predictor = (pred_scale >> 4) & 7;
                c1 = coefs[predictor * 2];
                c2 = coefs[predictor * 2 + 1];
                scale = 1 << (pred_scale & 0xf);
                at = (at & ~15u) + 2u;
            }
            if ((u64)at >= nibbles) {
                v->fill.stopped = 1;
                break;
            }
            const u32 frame_byte = (at >> 4) << 3;
            mx_aram_burst_load(frame_byte, chunk, &chunk_base);
            const u8* frame = chunk + (frame_byte - chunk_base);

            u32 limit = (at & ~15u) + 16u;
            if ((u64)limit > nibbles)
                limit = (u32)nibbles;
            if (at <= v->fill.end && v->fill.end + 1u < limit)
                limit = v->fill.end + 1u;
            u32 run = limit - at;
            if (run > count - produced)
                run = count - produced;

            for (u32 k = 0; k < run; ++k) {
                const u32 local = at & 15u;
                const u8 byte = frame[local >> 1];
                s32 value = (local & 1u) ? (byte & 0xf) : (byte >> 4);
                if (value >= 8)
                    value -= 16;
                s32 raw_sample = value * scale + ((0x400 + c1 * yn1 + c2 * yn2) >> 11);
                if (raw_sample > 32767)
                    raw_sample = 32767;
                else if (raw_sample < -32768)
                    raw_sample = -32768;
                yn2 = yn1;
                yn1 = raw_sample;
                out[produced++] = (f32)raw_sample * (1.0f / 32768.0f);
                ++at;
            }

            const u32 read = at - 1u;
            if ((at & 15u) == 0 && (at >> 1) < sl_mx_aram_size) {
                const u32 hdr_byte = at >> 1;
                mx_aram_burst_load(hdr_byte, chunk, &chunk_base);
                pred_scale = chunk[hdr_byte - chunk_base];
                predictor = (pred_scale >> 4) & 7;
                c1 = coefs[predictor * 2];
                c2 = coefs[predictor * 2 + 1];
                scale = 1 << (pred_scale & 0xf);
                at += 2u;
            }
            if (read == v->fill.end) {
                at = v->fill.loop;
                if (v->fill.looping) {
                    pred_scale = (u8)(v->fill.loop_adpcm.pred_scale & 0xffu);
                    predictor = (pred_scale >> 4) & 7;
                    c1 = coefs[predictor * 2];
                    c2 = coefs[predictor * 2 + 1];
                    scale = 1 << (pred_scale & 0xf);
                    if (v->fill.stream) {
                        ++v->fill.loops;
                    } else {
                        yn1 = v->fill.loop_adpcm.yn1;
                        yn2 = v->fill.loop_adpcm.yn2;
                    }
                } else {
                    v->fill.stopped = 1;
                    break;
                }
            }
        }
        v->fill.current = at;
        v->fill.adpcm.pred_scale = pred_scale;
        v->fill.adpcm.yn1 = (s16)yn1;
        v->fill.adpcm.yn2 = (s16)yn2;
        return produced;
    }

    if (v->fill.format == 0x0A) {
        const u32 max_samples = sl_mx_aram_size >> 1;
        u32 cur = v->fill.current;
        while (produced < count) {
            if (cur >= max_samples) {
                v->fill.stopped = 1;
                break;
            }
            const u32 byte_off = cur << 1;
            mx_aram_burst_load(byte_off, chunk, &chunk_base);
            const u32 chunk_end_samples = (chunk_base + 256u) >> 1;
            u32 limit = chunk_end_samples < max_samples ? chunk_end_samples : max_samples;
            if (cur <= v->fill.end && v->fill.end + 1u < limit)
                limit = v->fill.end + 1u;
            u32 run = limit - cur;
            if (run > count - produced)
                run = count - produced;
            const u8* p = chunk + (byte_off - chunk_base);
            if (v->fill.host_order) {
                for (u32 k = 0; k < run; ++k, p += 2) {
                    const s16 s = (s16)((u16)p[0] | ((u16)p[1] << 8));
                    out[produced++] = (f32)s * (1.0f / 32768.0f);
                }
            } else {
                for (u32 k = 0; k < run; ++k, p += 2) {
                    const s16 s = (s16)(((u16)p[0] << 8) | p[1]);
                    out[produced++] = (f32)s * (1.0f / 32768.0f);
                }
            }
            cur += run;
            if (cur - 1u == v->fill.end) {
                cur = v->fill.loop;
                if (v->fill.looping) {
                    if (v->fill.stream)
                        ++v->fill.loops;
                } else {
                    v->fill.stopped = 1;
                    break;
                }
            }
        }
        v->fill.current = cur;
        return produced;
    }

    if (v->fill.format == 0x19) {
        u32 cur = v->fill.current;
        while (produced < count) {
            if (cur >= sl_mx_aram_size) {
                v->fill.stopped = 1;
                break;
            }
            mx_aram_burst_load(cur, chunk, &chunk_base);
            u32 limit = chunk_base + 256u;
            if (limit > sl_mx_aram_size)
                limit = sl_mx_aram_size;
            if (cur <= v->fill.end && v->fill.end + 1u < limit)
                limit = v->fill.end + 1u;
            u32 run = limit - cur;
            if (run > count - produced)
                run = count - produced;
            const u8* p = chunk + (cur - chunk_base);
            for (u32 k = 0; k < run; ++k)
                out[produced++] = (f32)(s8)p[k] * (1.0f / 128.0f);
            cur += run;
            if (cur - 1u == v->fill.end) {
                cur = v->fill.loop;
                if (v->fill.looping) {
                    if (v->fill.stream)
                        ++v->fill.loops;
                } else {
                    v->fill.stopped = 1;
                    break;
                }
            }
        }
        v->fill.current = cur;
        return produced;
    }

    v->fill.stopped = 1;
    return 0;
}

/* A new voice's source, from its block. Returns 1, or 0 when core refused it. */
static int give_source(DSPvoice* dsp_vptr) {
    const _PB* pb = dsp_vptr->pb;
    sl_voice_source source = {SL_SIZE(sl_voice_source)};
    sl_result result;
    u32 i;

    if (sl_mx_aram == NULL && sl_mx_aram_read_cb != NULL) {
        if (pb->addr.format != 0x00 && pb->addr.format != 0x0A && pb->addr.format != 0x19) {
            voice_error(SL_ERROR_INVALID_ARGUMENT, "sample format");
            return 0;
        }
        dsp_vptr->fill.format = (u8)pb->addr.format;
        dsp_vptr->fill.host_order = dsp_vptr->host_order;
        dsp_vptr->fill.looping = pb->addr.loopFlag != 0 ? 1u : 0u;
        dsp_vptr->fill.stream = pb->loopType != 0 ? 1u : 0u;
        dsp_vptr->fill.stopped = 0;
        dsp_vptr->fill.current = pb_address(pb->addr.currentAddressHi, pb->addr.currentAddressLo);
        dsp_vptr->fill.loop = pb_address(pb->addr.loopAddressHi, pb->addr.loopAddressLo);
        dsp_vptr->fill.end = pb_address(pb->addr.endAddressHi, pb->addr.endAddressLo);
        dsp_vptr->fill.loops = 0;
        for (i = 0; i < 8; ++i) {
            dsp_vptr->fill.coefs[2 * i] = (s16)pb->adpcm.a[i][0];
            dsp_vptr->fill.coefs[2 * i + 1] = (s16)pb->adpcm.a[i][1];
        }
        dsp_vptr->fill.adpcm.pred_scale = (uint8_t)pb->adpcm.pred_scale;
        dsp_vptr->fill.adpcm.yn1 = (s16)pb->adpcm.yn1;
        dsp_vptr->fill.adpcm.yn2 = (s16)pb->adpcm.yn2;
        dsp_vptr->fill.loop_adpcm = loop_context(pb);
        source.format = SL_VOICE_FORMAT_FILL;
        source.fill = mx_aram_voice_fill;
        source.fill_user = dsp_vptr;
        result = sl_voice_set_source(dsp_vptr->voice, &source);
        if (result != SL_OK) {
            voice_error(result, "sample");
            return 0;
        }
        dsp_vptr->loops_base = pb->streamLoopCnt;
        dsp_vptr->loop_sent = block_loop(pb);
        return 1;
    }

    switch (pb->addr.format) {
    case 0x00: source.format = SL_VOICE_FORMAT_DSP_ADPCM; break;
    case 0x0A: source.format = dsp_vptr->host_order ? SL_VOICE_FORMAT_PCM16_LE : SL_VOICE_FORMAT_PCM16_BE; break;
    case 0x19: source.format = SL_VOICE_FORMAT_PCM8; break;
    default:
        /* The builder sets no other. */
        voice_error(SL_ERROR_INVALID_ARGUMENT, "sample format");
        return 0;
    }
    /* The gains the builder sets, 0x800 for 16 bits and 0x100 for 8, are the formats' full scale, core's own. */
    source.data = sl_mx_aram;
    source.size = sl_mx_aram_size;
    source.current = pb_address(pb->addr.currentAddressHi, pb->addr.currentAddressLo);
    source.loop = pb_address(pb->addr.loopAddressHi, pb->addr.loopAddressLo);
    source.end = pb_address(pb->addr.endAddressHi, pb->addr.endAddressLo);
    source.looping = pb->addr.loopFlag != 0;
    /* A stream's loop takes the loop's header only, and counts. */
    source.stream = pb->loopType != 0;
    for (i = 0; i < 8; ++i) {
        source.coefs[2 * i] = (s16)pb->adpcm.a[i][0];
        source.coefs[2 * i + 1] = (s16)pb->adpcm.a[i][1];
    }
    source.adpcm.pred_scale = pb->adpcm.pred_scale;
    source.adpcm.yn1 = (s16)pb->adpcm.yn1;
    source.adpcm.yn2 = (s16)pb->adpcm.yn2;
    source.loop_adpcm = loop_context(pb);
    result = sl_voice_set_source(dsp_vptr->voice, &source);
    if (result != SL_OK) {
        voice_error(result, "sample");
        return 0;
    }
    dsp_vptr->loops_base = pb->streamLoopCnt;
    dsp_vptr->loop_sent = block_loop(pb);
    return 1;
}

static void check(sl_result result, const char* what) {
    if (result != SL_OK)
        voice_error(result, what);
}

/* The block given to core, where the original linked it into the DSP's list for the frame. */
static void run_voice(DSPvoice* dsp_vptr, u32 newVoice, int heard) {
    _PB* pb = dsp_vptr->pb;
    sl_voice_params params;
    const u16* pptr = (const u16*)dsp_vptr->patchData;
    u32 fresh = newVoice != 0 || !dsp_vptr->linked;
    u16 mask;
    u32 last = 0;
    u32 s;
    u32 k;

    if (!heard)
        ++sl_mx_stats.unheard_voices;
    if (fresh) {
        if (!give_source(dsp_vptr))
            return;
    } else {
        sl_voice_loop loop = block_loop(pb);
        if (!same_loop(&loop, &dsp_vptr->loop_sent)) {
            if (sl_mx_aram == NULL && sl_mx_aram_read_cb != NULL) {
                dsp_vptr->fill.loop = loop.loop;
                dsp_vptr->fill.end = loop.end;
                dsp_vptr->fill.looping = loop.looping ? 1u : 0u;
                dsp_vptr->fill.loop_adpcm = loop.loop_adpcm;
            } else {
                check(sl_voice_set_loop(dsp_vptr->voice, &loop), "loop");
            }
            /* Refused or not, once a change. */
            dsp_vptr->loop_sent = loop;
        }
    }
    dsp_vptr->linking = 1;
    mask = make_params(pb, heard, &params);
    dsp_vptr->sends_mixed = mask;
    check(sl_voice_set_params(dsp_vptr->voice, &params), "parameters");
    if (fresh)
        check(pb->state != 0 ? sl_voice_start(dsp_vptr->voice) : sl_voice_stop(dsp_vptr->voice), "start");
    /* The patch list, a millisecond at a time: the DSP took each millisecond's patches at its start. */
    for (s = 0; s < 5; ++s) {
        u32 n = pb->update.updNum[s];
        int changed = 0;
        int state = -1;

        if (n == 0)
            continue;
        advance(pb, mask, s - last);
        last = s;
        for (k = 0; k < n; ++k, pptr += 2) {
            u16 off = pptr[0];
            if (off >= sizeof(_PB) / sizeof(u16))
                continue;
            ((u16*)pb)[off] = pptr[1];
            if (off == SL_MX_PB_STATE)
                state = pptr[1] != 0;
            else
                changed = 1;
        }
        if (changed) {
            make_params(pb, heard, &params);
            check(sl_voice_set_params_at(dsp_vptr->voice, s * 32u, &params, 0), "parameters");
        }
        if (state == 1)
            check(sl_voice_start_at(dsp_vptr->voice, s * 32u), "start");
        else if (state == 0)
            check(sl_voice_stop_at(dsp_vptr->voice, s * 32u), "stop");
    }
    advance(pb, mask, 5 - last);
}

/* static inline void DoDepopFade(s32* dspStart, s16* dspDelta, s32* hostSum) */
static void DoDepopFade(s32* dspStart, s16* dspDelta, s32* hostSum) {
    if (*hostSum <= -160) {
        *dspDelta = (*hostSum <= -3200) ? 0x14 : (s16)(-*hostSum / 160);
    } else if (*hostSum >= 160) {
        *dspDelta = (*hostSum >= 3200) ? -0x14 : (s16)(-*hostSum / 160);
    } else {
        *dspDelta = 0;
    }
    *dspStart = *hostSum;
    *hostSum += *dspDelta * 160;
}

/* A bus's depop fade, into the studio's block as the original wrote it, and for the heard studio core's bus start,
   in the buses' 16-bit units. */
static void depop_fade(u16* startHi, s32* hostSum, sl_voice_send send, int heard) {
    s32 start;
    s16 delta;

    DoDepopFade(&start, &delta, hostSum);
    startHi[0] = (u16)((u32)start >> 16);
    startHi[1] = (u16)start;
    startHi[2] = (u16)delta;
    if (heard && (start != 0 || delta != 0)) {
        sl_voice_ramp ramp;
        ramp.value = (f32)start / 32768.0f;
        ramp.delta = (f32)delta / 32768.0f;
        check(sl_audio_set_bus_start(send, ramp), "depop fade");
    }
}

/* static inline void sal_setup_dspvol(u16* dsp_delta, u16* last_vol, u16 vol) */
static void sal_setup_dspvol(u16* dsp_delta, u16* last_vol, u16 vol) {
    *dsp_delta = (u16)(((s16)vol - (s16)*last_vol) / 160);
    *last_vol = (u16)(*last_vol + (s16)*dsp_delta * 160);
}

/* static inline void sal_update_hostplayinfo(DSPvoice* dsp_vptr) */
static void sal_update_hostplayinfo(DSPvoice* dsp_vptr) {
    u32 old_lo;
    u32 pitch;
    if (dsp_vptr->smp_info.loop_length != 0) {
        return;
    }
    if (dsp_vptr->pb->srcSelect != 2) {
        pitch = dsp_vptr->playInfo.pitch << 5;
    } else {
        pitch = 0x200000;
    }
    old_lo = dsp_vptr->playInfo.posLo;
    dsp_vptr->playInfo.posLo += pitch * 0x10000;
    if (old_lo > dsp_vptr->playInfo.posLo) {
        dsp_vptr->playInfo.posHi += (pitch >> 16) + 1;
    } else {
        dsp_vptr->playInfo.posHi += (pitch >> 16);
    }
}

/* void salBuildCommandList(s16* dest, u32 nsDelay): the kit's callers' nsDelay was 0, and dest the command list's
   output, which core's mix is. */
void salBuildCommandList(void) {
    /* Changed: the original's 64 could overflow (bug 9); the layer has at most 255 voices. */
    static DSPvoice* voices[SL_MX_VOICES_MAX];
    u8 s;
    u8 mix_start;
    u8 st;
    u8 st1;
    u16 rampResetOffsetFlags[5];
    DSPvoice* dsp_vptr;
    DSPvoice* next_dsp_vptr;
    u32 tmp_addr;
    u32 addr;
    u32 base;
    u32 voiceNum;
    u32 cyclesUsed;
    u16* pptr;
    u16 adsr_start;
    u16 adsr_delta;
    u16 old_adsr_delta;
    s32 current_delta;
    s32 v;
    _PB* pb;
    u32 VoiceDone;
    u32 needsDelta;
    u32 newVoice;
    _SPB* spb;
    DSPstudioinfo* stp;
    DSPstudioinfo* heard = sl_mx_heard_studio();
    u32 offset;
    u32 endAddr;
    u32 loopAddr;
    u32 zeroAddr;

    /* nsDelay below 200. */
    cyclesUsed = 10430;
    if (dspHRTFOn != 0) {
        cyclesUsed += 45000;
    }
    rampResetOffsetFlags[0] = 0;
    for (st = 0; st < salMaxStudioNum; st++) {
        if (dspStudio[st].state == 1) {
            stp = &dspStudio[st];
            for (dsp_vptr = stp->voiceRoot; dsp_vptr; dsp_vptr = next_dsp_vptr) {
                next_dsp_vptr = dsp_vptr->next;
                if ((dsp_vptr->postBreak != 0) || ((dsp_vptr->changed[0] & 0x20) != 0)) {
                    HandleDepopVoice(stp, dsp_vptr);
                    if (dsp_vptr->virtualSampleID != 0xFFFFFFFF) {
                        salSynthSendMessage(dsp_vptr, 3);
                    }
                    if ((dsp_vptr->state != 1) || (dsp_vptr->startupBreak != 0)) {
                        salDeactivateVoice(dsp_vptr);
                        dsp_vptr->startupBreak = 0;
                    }
                }
            }
            dsp_vptr = stp->alienVoiceRoot;
            while (dsp_vptr) {
                HandleDepopVoice(stp, dsp_vptr);
                dsp_vptr = dsp_vptr->nextAlien;
            }
            stp->alienVoiceRoot = 0;
            cyclesUsed += 0x2C62;
            cyclesUsed += 0x294D * (u32)stp->numInputs;
            for (v = 0, dsp_vptr = stp->voiceRoot; dsp_vptr && v < (s32)SL_MX_VOICES_MAX;
                 v++, dsp_vptr = dsp_vptr->next) {
                voices[v] = dsp_vptr;
            }
            voiceNum = (u32)v;
            SortVoices(voices, 0, (s32)voiceNum - 1);
            for (v = (s32)voiceNum; v > 0; v--) {
                dsp_vptr = voices[v - 1];
                if (dsp_vptr->state != 0) {
                    u8 i;
                    pb = dsp_vptr->pb;
                    for (s = 1; s < 5; s++) {
                        rampResetOffsetFlags[s] = 0;
                    }
                    if (dsp_vptr->state == 1) {
                        dsp_vptr->virtualSampleID = 0xFFFFFFFF;
                        dsp_vptr->pb->ve.currentDelta = 0x8000;
                        if (adsrSetup(&dsp_vptr->adsr) != 0) {
                            salSynthSendMessage(dsp_vptr, 0);
                            salDeactivateVoice(dsp_vptr);
                            continue;
                        }
                        dsp_vptr->virtualSampleID = 0xFFFFFFFF;
                        switch (dsp_vptr->smp_info.comp_type) {
                        case 5:
                            dsp_vptr->vSampleInfo.loopBufferLength = 0;
                            dsp_vptr->virtualSampleID = salSynthSendMessage(dsp_vptr, 2);
                            if (dsp_vptr->vSampleInfo.loopBufferLength == 0) {
                                salSynthSendMessage(dsp_vptr, 1);
                                salDeactivateVoice(dsp_vptr);
                                continue;
                            }
                            break;
                        }
                        pb->src.currentAddressFrac = 0;
                        pb->src.last_samples[0] = 0;
                        pb->src.last_samples[1] = 0;
                        pb->src.last_samples[2] = 0;
                        pb->src.last_samples[3] = 0;
                        if ((dsp_vptr->flags & 0x80000000) != 0) {
                            memset(dsp_vptr->itdBuffer, 0, SL_MX_ITD_BYTES_PER_VOICE);
                            pb->itd.targetShiftL = dsp_vptr->itdShiftL;
                            pb->itd.shiftL = dsp_vptr->itdShiftL;
                            pb->itd.targetShiftR = dsp_vptr->itdShiftR;
                            pb->itd.shiftR = dsp_vptr->itdShiftR;
                            pb->itd.flag = 1;
                            /* Core has no interaural delay. */
                            ++sl_mx_stats.itd_voices;
                        } else {
                            pb->itd.flag = 0;
                        }
                        /* Changed: an unknown compression type's were whatever was left (bug 6). */
                        addr = base = tmp_addr = zeroAddr = 0;
                        switch (dsp_vptr->smp_info.comp_type) {
                        case 0:
                        case 4:
                        case 5: {
                            const SNDADPCMinfo* adpcmInfo;
                            pb->addr.format = 0;
                            pb->adpcm.gain = 0;
                            adpcmInfo = (const SNDADPCMinfo*)dsp_vptr->smp_info.extra_data;
                            pb->adpcm.yn2 = 0;
                            pb->adpcm.yn1 = 0;
                            pb->adpcm.pred_scale = adpcmInfo->initial_ps;
                            for (i = 0; i < 8; i++) {
                                pb->adpcm.a[i][0] = (u16)adpcmInfo->coef_tab[i][0];
                                pb->adpcm.a[i][1] = (u16)adpcmInfo->coef_tab[i][1];
                            }
                            addr = (base = dsp_vptr->smp_info.addr * 2) + 2;
                            dsp_vptr->playInfo.posHi = dsp_vptr->playInfo.posLo = 0;
                            if ((dsp_vptr->smp_info.comp_type == 4) || (dsp_vptr->smp_info.comp_type == 5)) {
                                pb->loopType = 1;
                            } else {
                                pb->adpcmLoop.loop_yn2 = (u16)adpcmInfo->loop_y0;
                                pb->adpcmLoop.loop_yn1 = (u16)adpcmInfo->loop_y1;
                                pb->adpcmLoop.loop_pred_scale = adpcmInfo->loop_ps;
                                pb->loopType = 0;
                            }
                        } break;
                        case 1: {
                            const DSPADPCMplusInfo* adpcmInfo;
                            pb->addr.format = 0;
                            pb->adpcm.gain = 0;
                            offset = (dsp_vptr->smp_info.offset + 0xD) / 14;
                            adpcmInfo = (const DSPADPCMplusInfo*)dsp_vptr->smp_info.extra_data;
                            pb->adpcm.yn2 = (u16)adpcmInfo->blk[offset].y0;
                            pb->adpcm.yn1 = (u16)adpcmInfo->blk[offset].y1;
                            pb->adpcm.pred_scale = adpcmInfo->blk[offset].ps;
                            pb->adpcmLoop.loop_yn2 = (u16)adpcmInfo->loop_y0;
                            pb->adpcmLoop.loop_yn1 = (u16)adpcmInfo->loop_y1;
                            pb->adpcmLoop.loop_pred_scale = adpcmInfo->loop_ps;
                            for (i = 0; i < 8; i++) {
                                pb->adpcm.a[i][0] = (u16)adpcmInfo->coef_tab[i][0];
                                pb->adpcm.a[i][1] = (u16)adpcmInfo->coef_tab[i][1];
                            }
                            addr = (base = dsp_vptr->smp_info.addr * 2) + offset * 16 + 2;
                            dsp_vptr->playInfo.posHi = offset * 0xE;
                            dsp_vptr->playInfo.posLo = 0;
                        } break;
                        case 3: {
                            pb->addr.format = 0x19;
                            pb->adpcm.gain = 0x100;
                            for (i = 0; i < 8; i++) {
                                pb->adpcm.a[i][0] = 0;
                                pb->adpcm.a[i][1] = 0;
                            }
                            addr = dsp_vptr->smp_info.offset + (base = dsp_vptr->smp_info.addr);
                            dsp_vptr->playInfo.posHi = dsp_vptr->smp_info.offset;
                            dsp_vptr->playInfo.posLo = 0;
                        } break;
                        case 2: {
                            pb->addr.format = 0xA;
                            pb->adpcm.gain = 0x800;
                            for (i = 0; i < 8; i++) {
                                pb->adpcm.a[i][0] = 0;
                                pb->adpcm.a[i][1] = 0;
                            }
                            addr = dsp_vptr->smp_info.offset + (base = dsp_vptr->smp_info.addr >> 1);
                            dsp_vptr->playInfo.posHi = dsp_vptr->smp_info.offset;
                            dsp_vptr->playInfo.posLo = 0;
                        } break;
                        default: break;
                        }
                        pb->addr.currentAddressHi = (u16)(addr >> 0x10);
                        pb->addr.currentAddressLo = (u16)addr;
                        dsp_vptr->currentAddr = addr;
                        if (dsp_vptr->smp_info.loop_length != 0) {
                            pb->addr.loopFlag = 1;
                            switch (dsp_vptr->smp_info.comp_type) {
                            case 0:
                            case 1:
                            case 4: {
                                u32 bn;
                                u32 bo;
                                bn = dsp_vptr->smp_info.loop / 14;
                                bo = dsp_vptr->smp_info.loop - (bn * 0xE);
                                loopAddr = base + bn * 16 + 2 + bo;
                                endAddr = dsp_vptr->smp_info.loop + dsp_vptr->smp_info.loop_length - 1;
                                bn = endAddr / 14;
                                bo = endAddr - (bn * 0xE);
                                endAddr = base + bn * 16 + 2 + bo;
                            } break;
                            case 5: {
                                u32 bn;
                                u32 bo;
                                loopAddr = (dsp_vptr->vSampleInfo.loopBufferAddr * 2) + 2;
                                endAddr = dsp_vptr->smp_info.loop + dsp_vptr->smp_info.loop_length - 1;
                                bn = endAddr / 14;
                                bo = endAddr - (bn * 0xE);
                                endAddr = base + bn * 16 + 2 + bo;
                                dsp_vptr->vSampleInfo.inLoopBuffer = 0;
                            } break;
                            case 2:
                            case 3:
                            default:
                                loopAddr = base + dsp_vptr->smp_info.loop;
                                endAddr = base + dsp_vptr->smp_info.loop + dsp_vptr->smp_info.loop_length - 1;
                                break;
                            }
                            pb->addr.loopAddressHi = (u16)(loopAddr >> 16);
                            pb->addr.loopAddressLo = (u16)loopAddr;
                            pb->addr.endAddressHi = (u16)(endAddr >> 16);
                            pb->addr.endAddressLo = (u16)endAddr;
                            pb->streamLoopCnt = 0;
                        } else {
                            pb->addr.loopFlag = 0;
                            switch (dsp_vptr->smp_info.comp_type) {
                            case 0:
                            case 1:
                            case 4:
                            case 5: {
                                u32 bn;
                                u32 bo;
                                /* Kept: one past the last sample (bug 4). */
                                bn = dsp_vptr->smp_info.length / 14;
                                bo = dsp_vptr->smp_info.length - (bn * 0xE);
                                tmp_addr = base + bn * 16 + 2 + bo;
                                zeroAddr = (dspARAMZeroBuffer * 2) + 2;
                            } break;
                            case 3:
                                tmp_addr = base + dsp_vptr->smp_info.length;
                                zeroAddr = dspARAMZeroBuffer;
                                break;
                            case 2:
                                tmp_addr = base + dsp_vptr->smp_info.length;
                                zeroAddr = dspARAMZeroBuffer >> 1;
                                break;
                            }
                            pb->addr.loopAddressHi = (u16)(zeroAddr >> 16);
                            pb->addr.loopAddressLo = (u16)zeroAddr;
                            pb->addr.endAddressHi = (u16)(tmp_addr >> 16);
                            pb->addr.endAddressLo = (u16)tmp_addr;
                        }
                        pb->srcSelect = dsp_vptr->srcTypeSelect;
                        pb->coefSelect = dsp_vptr->srcCoefSelect;
                        pb->state = (mix_start = dsp_vptr->singleOffset) ? 0 : 1;
                        pb->mix.vL = dsp_vptr->lastVolL = dsp_vptr->volL;
                        pb->mix.vR = dsp_vptr->lastVolR = dsp_vptr->volR;
                        pb->mix.vS = dsp_vptr->lastVolS = dsp_vptr->volS;
                        pb->mix.vAuxAL = dsp_vptr->lastVolLa = dsp_vptr->volLa;
                        pb->mix.vAuxAR = dsp_vptr->lastVolRa = dsp_vptr->volRa;
                        pb->mix.vAuxAS = dsp_vptr->lastVolSa = dsp_vptr->volSa;
                        pb->mixerCtrl = (pb->mix.vAuxAS | (pb->mix.vAuxAL | pb->mix.vAuxAR)) != 0 ? 1 : 0;
                        pb->mix.vAuxBL = dsp_vptr->lastVolLb = dsp_vptr->volLb;
                        pb->mix.vAuxBR = dsp_vptr->lastVolRb = dsp_vptr->volRb;
                        pb->mix.vAuxBS = dsp_vptr->lastVolSb = dsp_vptr->volSb;
                        pb->mix.vDeltaL = 0;
                        pb->mix.vDeltaR = 0;
                        pb->mix.vDeltaS = 0;
                        pb->mix.vDeltaAuxAL = 0;
                        pb->mix.vDeltaAuxAR = 0;
                        pb->mix.vDeltaAuxAS = 0;
                        pb->mix.vDeltaAuxBL = 0;
                        pb->mix.vDeltaAuxBR = 0;
                        pb->mix.vDeltaAuxBS = 0;
                        if (stp->type == SND_STUDIO_TYPE_STD) {
                            if ((pb->mix.vAuxBS | (pb->mix.vAuxBL | pb->mix.vAuxBR)) != 0) {
                                pb->mixerCtrl |= 2;
                            }
                            if ((pb->mix.vAuxBS | (pb->mix.vS | pb->mix.vAuxAS)) != 0) {
                                pb->mixerCtrl |= 4;
                            }
                        } else if ((pb->mix.vAuxAS | (pb->mix.vAuxBL | pb->mix.vAuxBR)) != 0) {
                            pb->mixerCtrl |= 0x10;
                        }
                        dsp_vptr->state = 2;
                        newVoice = 1;
                        goto block_186;
                    }
                    if ((dsp_vptr->smp_info.comp_type == 4) || (dsp_vptr->smp_info.comp_type == 5)) {
                        pb->adpcmLoop.loop_pred_scale = dsp_vptr->streamLoopPS;
                        if ((dsp_vptr->smp_info.comp_type == 5) && (dsp_vptr->vSampleInfo.inLoopBuffer == 0) &&
                            (pb->streamLoopCnt != 0)) {
                            u32 bn;
                            u32 bo;
                            bn = (dsp_vptr->vSampleInfo.loopBufferLength - 1) / 14;
                            bo = (dsp_vptr->vSampleInfo.loopBufferLength - 1) - (bn * 14);
                            tmp_addr = (dsp_vptr->vSampleInfo.loopBufferAddr * 2) + bn * 16 + 2 + bo;
                            dsp_vptr->smp_info.addr = dsp_vptr->vSampleInfo.loopBufferAddr;
                            pb->addr.endAddressHi = (u16)(tmp_addr >> 0x10);
                            pb->addr.endAddressLo = (u16)tmp_addr;
                            dsp_vptr->vSampleInfo.inLoopBuffer = 1;
                        }
                    }
                    if ((dsp_vptr->smp_info.loop_length == 0) &&
                        (dsp_vptr->playInfo.posHi >= dsp_vptr->smp_info.length)) {
                        salSynthSendMessage(dsp_vptr, 0);
                        salDeactivateVoice(dsp_vptr);
                        continue;
                    }
                    if (((dsp_vptr->changed[0] & 0x10) != 0) && (adsrSetup(&dsp_vptr->adsr) != 0)) {
                        salSynthSendMessage(dsp_vptr, 0);
                        salDeactivateVoice(dsp_vptr);
                        continue;
                    }
                    if ((dsp_vptr->changed[0] & 1) != 0) {
                        sal_setup_dspvol(&pb->mix.vDeltaL, &dsp_vptr->lastVolL, dsp_vptr->volL);
                        sal_setup_dspvol(&pb->mix.vDeltaR, &dsp_vptr->lastVolR, dsp_vptr->volR);
                        sal_setup_dspvol(&pb->mix.vDeltaS, &dsp_vptr->lastVolS, dsp_vptr->volS);
                        needsDelta = 1;
                    } else {
                        needsDelta = salCheckVolErrorAndResetDelta(&pb->mix.vL, &pb->mix.vDeltaL, &dsp_vptr->lastVolL,
                                                                   dsp_vptr->volL, rampResetOffsetFlags, 1);
                        needsDelta |= salCheckVolErrorAndResetDelta(&pb->mix.vR, &pb->mix.vDeltaR, &dsp_vptr->lastVolR,
                                                                    dsp_vptr->volR, rampResetOffsetFlags, 2);
                        needsDelta |= salCheckVolErrorAndResetDelta(&pb->mix.vS, &pb->mix.vDeltaS, &dsp_vptr->lastVolS,
                                                                    dsp_vptr->volS, rampResetOffsetFlags, 4);
                    }
                    if ((dsp_vptr->changed[0] & 2) != 0) {
                        sal_setup_dspvol(&pb->mix.vDeltaAuxAL, &dsp_vptr->lastVolLa, dsp_vptr->volLa);
                        sal_setup_dspvol(&pb->mix.vDeltaAuxAR, &dsp_vptr->lastVolRa, dsp_vptr->volRa);
                        sal_setup_dspvol(&pb->mix.vDeltaAuxAS, &dsp_vptr->lastVolSa, dsp_vptr->volSa);
                        if ((pb->mix.vDeltaAuxAS | (pb->mix.vDeltaAuxAL | pb->mix.vDeltaAuxAR)) != 0) {
                            pb->mixerCtrl |= 1;
                            needsDelta = 1;
                        } else if ((pb->mix.vAuxAS | (pb->mix.vAuxAL | pb->mix.vAuxAR)) != 0) {
                            pb->mixerCtrl |= 1;
                        } else {
                            pb->mixerCtrl &= (u16)~1u;
                        }
                    } else if ((pb->mixerCtrl & 1) != 0) {
                        u32 localNeedsDelta;
                        localNeedsDelta =
                            salCheckVolErrorAndResetDelta(&pb->mix.vAuxAL, &pb->mix.vDeltaAuxAL, &dsp_vptr->lastVolLa,
                                                          dsp_vptr->volLa, rampResetOffsetFlags, 8);
                        localNeedsDelta |=
                            salCheckVolErrorAndResetDelta(&pb->mix.vAuxAR, &pb->mix.vDeltaAuxAR, &dsp_vptr->lastVolRa,
                                                          dsp_vptr->volRa, rampResetOffsetFlags, 0x10);
                        localNeedsDelta |=
                            salCheckVolErrorAndResetDelta(&pb->mix.vAuxAS, &pb->mix.vDeltaAuxAS, &dsp_vptr->lastVolSa,
                                                          dsp_vptr->volSa, rampResetOffsetFlags, 0x20);
                        if ((localNeedsDelta | (pb->mix.vAuxAS | (pb->mix.vAuxAL | pb->mix.vAuxAR))) == 0) {
                            pb->mixerCtrl &= (u16)~1u;
                        } else {
                            needsDelta = 1;
                        }
                    } else {
                        pb->mix.vDeltaAuxAL = 0;
                        pb->mix.vDeltaAuxAR = 0;
                        pb->mix.vDeltaAuxAS = 0;
                    }
                    if ((dsp_vptr->changed[0] & 4) != 0) {
                        if (stp->type == SND_STUDIO_TYPE_STD) {
                            sal_setup_dspvol(&pb->mix.vDeltaAuxBL, &dsp_vptr->lastVolLb, dsp_vptr->volLb);
                            sal_setup_dspvol(&pb->mix.vDeltaAuxBR, &dsp_vptr->lastVolRb, dsp_vptr->volRb);
                            sal_setup_dspvol(&pb->mix.vDeltaAuxBS, &dsp_vptr->lastVolSb, dsp_vptr->volSb);
                            if ((pb->mix.vDeltaAuxBS | (pb->mix.vDeltaAuxBL | pb->mix.vDeltaAuxBR)) != 0) {
                                pb->mixerCtrl |= 2;
                                needsDelta = 1;
                            } else if ((pb->mix.vAuxBS | (pb->mix.vAuxBL | pb->mix.vAuxBR)) != 0) {
                                pb->mixerCtrl |= 2;
                            } else {
                                pb->mixerCtrl &= (u16)~2u;
                            }
                        } else {
                            sal_setup_dspvol(&pb->mix.vDeltaAuxBL, &dsp_vptr->lastVolLb, dsp_vptr->volLb);
                            sal_setup_dspvol(&pb->mix.vDeltaAuxBR, &dsp_vptr->lastVolRb, dsp_vptr->volRb);
                            if ((pb->mix.vDeltaAuxBL | pb->mix.vDeltaAuxBR) != 0) {
                                pb->mixerCtrl |= 0x10;
                                needsDelta = 1;
                            } else if ((pb->mix.vAuxBL | pb->mix.vAuxBR) != 0) {
                                pb->mixerCtrl |= 0x10;
                            } else {
                                pb->mixerCtrl &= (u16)~0x10u;
                            }
                        }
                    } else if (stp->type == SND_STUDIO_TYPE_STD) {
                        if ((pb->mixerCtrl & 2) != 0) {
                            u32 localNeedsDelta;
                            localNeedsDelta = salCheckVolErrorAndResetDelta(&pb->mix.vAuxBL, &pb->mix.vDeltaAuxBL,
                                                                            &dsp_vptr->lastVolLb, dsp_vptr->volLb,
                                                                            rampResetOffsetFlags, 0x40);
                            localNeedsDelta |= salCheckVolErrorAndResetDelta(&pb->mix.vAuxBR, &pb->mix.vDeltaAuxBR,
                                                                             &dsp_vptr->lastVolRb, dsp_vptr->volRb,
                                                                             rampResetOffsetFlags, 0x80);
                            localNeedsDelta |= salCheckVolErrorAndResetDelta(&pb->mix.vAuxBS, &pb->mix.vDeltaAuxBS,
                                                                             &dsp_vptr->lastVolSb, dsp_vptr->volSb,
                                                                             rampResetOffsetFlags, 0x100);
                            if ((localNeedsDelta | (pb->mix.vAuxBS | (pb->mix.vAuxBL | pb->mix.vAuxBR))) == 0) {
                                pb->mixerCtrl &= (u16)~2u;
                            } else {
                                needsDelta = 1;
                            }
                        } else {
                            pb->mix.vDeltaAuxBL = 0;
                            pb->mix.vDeltaAuxBR = 0;
                            pb->mix.vDeltaAuxBS = 0;
                        }
                    } else if ((pb->mixerCtrl & 0x10) != 0) {
                        u32 localNeedsDelta;
                        localNeedsDelta =
                            salCheckVolErrorAndResetDelta(&pb->mix.vAuxBL, &pb->mix.vDeltaAuxBL, &dsp_vptr->lastVolLb,
                                                          dsp_vptr->volLb, rampResetOffsetFlags, 0x40);
                        localNeedsDelta |=
                            salCheckVolErrorAndResetDelta(&pb->mix.vAuxBR, &pb->mix.vDeltaAuxBR, &dsp_vptr->lastVolRb,
                                                          dsp_vptr->volRb, rampResetOffsetFlags, 0x80);
                        if ((localNeedsDelta | (pb->mix.vAuxBL | pb->mix.vAuxBR)) == 0) {
                            if ((pb->mix.vAuxAS | pb->mix.vDeltaAuxAS) == 0) {
                                pb->mixerCtrl &= (u16)~0x10u;
                            }
                        } else {
                            needsDelta = 1;
                        }
                    } else {
                        pb->mix.vDeltaAuxBL = 0;
                        pb->mix.vDeltaAuxBR = 0;
                    }
                    if (needsDelta != 0) {
                        pb->mixerCtrl |= 8;
                    } else {
                        pb->mixerCtrl &= (u16)~8u;
                    }
                    if (stp->type == SND_STUDIO_TYPE_STD) {
                        if ((pb->mix.vS != 0) || (pb->mix.vDeltaS != 0) || (pb->mix.vAuxAS != 0) ||
                            (pb->mix.vDeltaAuxAS != 0) || (pb->mix.vAuxBS != 0) || (pb->mix.vDeltaAuxBS != 0)) {
                            pb->mixerCtrl |= 4;
                        } else {
                            pb->mixerCtrl &= (u16)~4u;
                        }
                    }
                    if ((dsp_vptr->changed[0] & 0x200) != 0) {
                        pb->itd.targetShiftL = dsp_vptr->itdShiftL;
                        pb->itd.targetShiftR = dsp_vptr->itdShiftR;
                    }
                    if ((dsp_vptr->changed[0] & 0x100) != 0) {
                        pb->srcSelect = dsp_vptr->srcTypeSelect;
                    }
                    if ((dsp_vptr->changed[0] & 0x80) != 0) {
                        pb->coefSelect = dsp_vptr->srcCoefSelect;
                    }
                    mix_start = 0;
                    newVoice = 0;
                    dsp_vptr->currentAddr = ((u32)pb->addr.currentAddressHi << 0x10) | pb->addr.currentAddressLo;
                block_186:
                    if ((dsp_vptr->changed[mix_start] & 0x40) != 0) {
                        adsrRelease(&dsp_vptr->adsr);
                    }
                    if ((dsp_vptr->changed[mix_start] & 8) != 0) {
                        pb->src.ratioHi = (u16)(dsp_vptr->pitch[mix_start] >> 0x10);
                        pb->src.ratioLo = (u16)dsp_vptr->pitch[mix_start];
                        dsp_vptr->playInfo.pitch = dsp_vptr->pitch[mix_start];
                    }
                    VoiceDone = adsrHandle(&dsp_vptr->adsr, &pb->ve.currentVolume, &pb->ve.currentDelta);
                    old_adsr_delta = pb->ve.currentDelta;
                    for (s = 0; s < 5; s++) {
                        pb->update.updNum[s] = 0;
                    }
                    /* At most 27 pairs: the list's 0x80 bytes hold 32. */
                    pptr = (u16*)dsp_vptr->patchData;
                    if (mix_start != 0) {
                        pptr[0] = SL_MX_PB_STATE;
                        pptr[1] = 1;
                        pptr += 2;
                        pb->update.updNum[mix_start]++;
                    }
                    sal_update_hostplayinfo(dsp_vptr);
                    for (s = (u8)(mix_start + 1); s < 5; s++) {
                        if (VoiceDone != 0) {
                            pptr[0] = SL_MX_PB_STATE;
                            pptr[1] = 0;
                            pptr += 2;
                            pb->update.updNum[s]++;
                            salSynthSendMessage(dsp_vptr, 0);
                            salDeactivateVoice(dsp_vptr);
                            break;
                        } else {
                            if (rampResetOffsetFlags[s] != 0) {
                                for (i = 0; i < 9; i++) {
                                    if (((1 << i) & rampResetOffsetFlags[s]) != 0) {
                                        pptr[0] = pbOffsets[i];
                                        pptr[1] = 0;
                                        pptr += 2;
                                        pb->update.updNum[s]++;
                                    }
                                }
                            }
                            if ((dsp_vptr->changed[s] & 0x20) != 0) {
                                adsrStartRelease(&dsp_vptr->adsr, 10);
                                dsp_vptr->postBreak = 1;
                            } else if (dsp_vptr->postBreak == 0) {
                                if ((dsp_vptr->changed[s] & 0x40) != 0) {
                                    adsrRelease(&dsp_vptr->adsr);
                                }
                                if ((dsp_vptr->changed[s] & 8) != 0) {
                                    pptr[0] = SL_MX_PB_RATIO_HI;
                                    pptr[1] = (u16)(dsp_vptr->pitch[s] >> 16);
                                    pptr[2] = SL_MX_PB_RATIO_LO;
                                    pptr[3] = (u16)dsp_vptr->pitch[s];
                                    pptr += 4;
                                    pb->update.updNum[s] += 2;
                                    dsp_vptr->playInfo.pitch = dsp_vptr->pitch[s];
                                }
                            }
                            current_delta = dsp_vptr->adsr.current_delta;
                            VoiceDone = adsrHandle(&dsp_vptr->adsr, &adsr_start, &adsr_delta);
                            if (old_adsr_delta == adsr_delta) {
                                if (current_delta != 0) {
                                    pptr[0] = SL_MX_PB_VE_VOLUME;
                                    pptr[1] = adsr_start;
                                    pptr += 2;
                                    pb->update.updNum[s]++;
                                }
                            } else {
                                pptr[0] = SL_MX_PB_VE_VOLUME;
                                pptr[1] = adsr_start;
                                pptr[2] = SL_MX_PB_VE_DELTA;
                                pptr[3] = adsr_delta;
                                pptr += 4;
                                pb->update.updNum[s] += 2;
                                old_adsr_delta = adsr_delta;
                            }
                            sal_update_hostplayinfo(dsp_vptr);
                        }
                    }
                    /* Kept: after the loop's own, a second message 0 (bug 2). */
                    if (VoiceDone != 0) {
                        salSynthSendMessage(dsp_vptr, 0);
                        salDeactivateVoice(dsp_vptr);
                    }
                    cyclesUsed += dspMixerCycles[pb->mixerCtrl & 0x1F] + 0x4FE;
                    switch (pb->src.ratioHi) {
                    case 0:
                    case 1: cyclesUsed += dspSRCCycles[pb->src.ratioHi][pb->srcSelect < 3 ? pb->srcSelect : 2]; break;
                    default: cyclesUsed += dspSRCCycles[2][pb->srcSelect < 3 ? pb->srcSelect : 2]; break;
                    }
                    for (s = 0; s < 5; s++) {
                        cyclesUsed += pb->update.updNum[s] * 4u;
                    }
                    if (cyclesUsed > (SL_MX_BUS_CLOCK / 400)) {
                        /* Kept: a voice that ended above has message 1 too (bug 16). */
                        if ((newVoice == 0) && (VoiceDone == 0)) {
                            HandleDepopVoice(stp, dsp_vptr);
                        }
                        salDeactivateVoice(dsp_vptr);
                        salSynthSendMessage(dsp_vptr, 1);
                        ++sl_mx_stats.budget_drops;
                        for (v = v - 1; v > 0; v--) {
                            if (voices[v - 1]->state == 2) {
                                HandleDepopVoice(stp, voices[v - 1]);
                            }
                            salDeactivateVoice(voices[v - 1]);
                            salSynthSendMessage(voices[v - 1], 1);
                            ++sl_mx_stats.budget_drops;
                        }
                        for (st1 = (u8)(st + 1); st1 < salMaxStudioNum; st1++) {
                            if (dspStudio[st1].state == 1) {
                                for (dsp_vptr = dspStudio[st1].voiceRoot; dsp_vptr; dsp_vptr = next_dsp_vptr) {
                                    next_dsp_vptr = dsp_vptr->next;
                                    if (dsp_vptr->state == 2) {
                                        HandleDepopVoice(&dspStudio[st1], dsp_vptr);
                                    }
                                    salDeactivateVoice(dsp_vptr);
                                    salSynthSendMessage(dsp_vptr, 1);
                                    ++sl_mx_stats.budget_drops;
                                }
                            }
                        }
                        break;
                    } else {
                        /* Where the original linked the block into the DSP's list. */
                        run_voice(dsp_vptr, newVoice, stp == heard);
                    }
                }
            }
            /* The aux buffers' commands: the aux callbacks run as core's aux effects (kit.c). */
            spb = stp->spb;
            depop_fade(&spb->dpopLHi, &stp->hostDPopSum.l, SL_VOICE_SEND_MAIN_L, stp == heard);
            depop_fade(&spb->dpopRHi, &stp->hostDPopSum.r, SL_VOICE_SEND_MAIN_R, stp == heard);
            depop_fade(&spb->dpopSHi, &stp->hostDPopSum.s, SL_VOICE_SEND_MAIN_S, stp == heard);
            depop_fade(&spb->dpopALHi, &stp->hostDPopSum.lA, SL_VOICE_SEND_AUX_A_L, stp == heard);
            depop_fade(&spb->dpopARHi, &stp->hostDPopSum.rA, SL_VOICE_SEND_AUX_A_R, stp == heard);
            depop_fade(&spb->dpopASHi, &stp->hostDPopSum.sA, SL_VOICE_SEND_AUX_A_S, stp == heard);
            depop_fade(&spb->dpopBLHi, &stp->hostDPopSum.lB, SL_VOICE_SEND_AUX_B_L, stp == heard);
            depop_fade(&spb->dpopBRHi, &stp->hostDPopSum.rB, SL_VOICE_SEND_AUX_B_R, stp == heard);
            depop_fade(&spb->dpopBSHi, &stp->hostDPopSum.sB, SL_VOICE_SEND_AUX_B_S, stp == heard);
        }
    }
    /* The voices the DSP ran last frame and does not run in this one. */
    for (v = 0; v < (s32)salNumVoices; ++v) {
        dsp_vptr = &dspVoice[v];
        if (dsp_vptr->linked && !dsp_vptr->linking && dsp_vptr->voice.id != 0)
            check(sl_voice_stop(dsp_vptr->voice), "stop");
        dsp_vptr->linked = dsp_vptr->linking;
        dsp_vptr->linking = 0;
    }
}

/* ---- The kit's: what core's voices left -------------------------------------------------------------------- */

void sl_mx_read_back(void) {
    u32 v;
    u32 i;

    if (dspVoice == NULL)
        return;
    for (v = 0; v < salNumVoices; ++v) {
        DSPvoice* dsp_vptr = &dspVoice[v];
        sl_voice_state state = {SL_SIZE(sl_voice_state)};
        _PB* pb;
        sl_result result;

        if (!dsp_vptr->linked)
            continue;
        result = sl_voice_get_state(dsp_vptr->voice, &state);
        if (result != SL_OK) {
            voice_error(result, "state");
            continue;
        }
        pb = dsp_vptr->pb;
        if (sl_mx_aram == NULL && sl_mx_aram_read_cb != NULL) {
            pb->addr.currentAddressHi = (u16)(dsp_vptr->fill.current >> 16);
            pb->addr.currentAddressLo = (u16)dsp_vptr->fill.current;
            pb->streamLoopCnt = (u16)(dsp_vptr->loops_base + dsp_vptr->fill.loops);
            if (pb->addr.format == 0) {
                pb->adpcm.pred_scale = dsp_vptr->fill.adpcm.pred_scale;
                pb->adpcm.yn1 = (u16)dsp_vptr->fill.adpcm.yn1;
                pb->adpcm.yn2 = (u16)dsp_vptr->fill.adpcm.yn2;
            }
        } else {
            pb->addr.currentAddressHi = (u16)(state.current >> 16);
            pb->addr.currentAddressLo = (u16)state.current;
            pb->streamLoopCnt = (u16)(dsp_vptr->loops_base + state.loops);
            if (pb->addr.format == 0) {
                pb->adpcm.pred_scale = state.adpcm.pred_scale;
                pb->adpcm.yn1 = (u16)state.adpcm.yn1;
                pb->adpcm.yn2 = (u16)state.adpcm.yn2;
            }
        }
        /* The DSP wrote a send's last sample only when it mixed the send. */
        for (i = 0; i < SL_VOICE_SEND_COUNT; ++i) {
            s16* dpop = (s16*)&pb->dpop;
            f32 scaled;
            s32 sample;
            if ((dsp_vptr->sends_mixed & SEND_BIT(i)) == 0)
                continue;
            scaled = state.last[i] * 32768.0f;
            sample = sl_mx_f2i(scaled);
            dpop[dpop_index[i]] = (s16)(sample > 32767 ? 32767 : sample < -32768 ? -32768 : sample);
        }
    }
}

DSPstudioinfo* sl_mx_heard_studio(void) {
    u32 st;
    for (st = 0; st < salMaxStudioNum && st < 8; ++st) {
        if (dspStudio[st].state == 1 && dspStudio[st].isMaster != 0)
            return &dspStudio[st];
    }
    return NULL;
}

/* u32 salSynthSendMessage(DSPvoice* dsp_vptr, u32 mesg) */
u32 salSynthSendMessage(DSPvoice* dsp_vptr, u32 mesg) {
    return salMessageCallback == NULL ? 0 : salMessageCallback(mesg, dsp_vptr->mesgCallBackUserValue);
}

/* void salActivateVoice(DSPvoice* dsp_vptr, u8 studio) */
void salActivateVoice(DSPvoice* dsp_vptr, u8 studio) {
    if (dsp_vptr->state != 0) {
        salDeactivateVoice(dsp_vptr);
        dsp_vptr->changed[0] |= 0x20;
    }
    dsp_vptr->postBreak = 0;
    if ((dsp_vptr->next = dspStudio[studio].voiceRoot) != NULL) {
        dsp_vptr->next->prev = dsp_vptr;
    }
    dsp_vptr->prev = NULL;
    dspStudio[studio].voiceRoot = dsp_vptr;
    dsp_vptr->startupBreak = 0;
    dsp_vptr->state = 1;
    dsp_vptr->studio = studio;
}

/* void salDeactivateVoice(DSPvoice* dsp_vptr) */
void salDeactivateVoice(DSPvoice* dsp_vptr) {
    if (dsp_vptr->state != 0) {
        if (dsp_vptr->prev != NULL) {
            dsp_vptr->prev->next = dsp_vptr->next;
        } else {
            dspStudio[dsp_vptr->studio].voiceRoot = dsp_vptr->next;
        }
        if (dsp_vptr->next != NULL) {
            dsp_vptr->next->prev = dsp_vptr->prev;
        }
        dsp_vptr->state = 0;
    }
}

/* s32 salAddStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc): kept, though core does not mix it. */
s32 salAddStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc) {
    if (stp->numInputs < 7) {
        stp->in[stp->numInputs].studio = desc->src_studio;
        stp->in[stp->numInputs].vol = (u16)(((u16)desc->vol << 8) | ((u16)desc->vol << 1));
        stp->in[stp->numInputs].volA = (u16)(((u16)desc->vol_a << 8) | ((u16)desc->vol_a << 1));
        stp->in[stp->numInputs].volB = (u16)(((u16)desc->vol_b << 8) | ((u16)desc->vol_b << 1));
        stp->in[stp->numInputs].desc = desc;
        ++stp->numInputs;
        ++sl_mx_stats.lost_inputs;
        return 1;
    }
    return 0;
}

/* s32 salRemoveStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc) */
s32 salRemoveStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc) {
    s32 i;

    for (i = 0; i < stp->numInputs; i++) {
        if (stp->in[i].desc == desc) {
            for (; i <= stp->numInputs - 2; i++) {
                stp->in[i] = stp->in[i + 1];
            }
            stp->numInputs--;
            return 1;
        }
    }
    return 0;
}

void sl_mx_dspctrl_shutdown(void) {
    memset(dspStudio, 0, sizeof dspStudio);
    dspARAMZeroBuffer = 0;
    dspCmdList = NULL;
    dspHRTFOn = 0;
    dspHrtfHistoryBuffer = NULL;
    dspSurround = NULL;
    dspITDBuffer = NULL;
    dspVoice = NULL;
    salMessageCallback = NULL;
    voice_logged = 0;
}
