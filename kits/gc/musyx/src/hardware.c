// SPDX-License-Identifier: GPL-3.0-or-later
/* The layer's interface to the rest of MusyX, hardware.c's functions, with hw_dolphin.c's audio interface and
   interrupt level, on core. The functions keep the original's bodies: what a voice's change sets in its record and
   which of its changed bits it raises, at the millisecond salTimeOffset names; the builder (dspctrl.c) gives those
   to core. What the console's hardware did becomes the kit's:

   - The audio interface: salInitAi takes its four buffers from the game's heap as the original did, so the game's
     heap is laid out as on the console, and plays nothing from them; core's frame callback is the audio interface's
     interrupt, and the frame is snd_handle_irq's (sl_musyx_frame).
   - The DSP: salInitDsp makes the layer's core voices and starts core audio (sl_mx_start_audio) in place of loading
     the microcode, and salCtrlDsp is the builder, which reads back what core left and gives it the frame's changes
     in place of mailing a command list. The frame runs in interrupt context with interrupts disabled, so the
     original's critical sections around each pass are kept as places only.
   - The interrupt level: hwDisableIrq and hwEnableIrq count as the original did, and disable and restore os's
     interrupts at the outermost, as OSDisableInterrupts and OSRestoreInterrupts did; without os they only count.

   Kept from the original: hwInit's failure leaves the level at 1, interrupts disabled (bug 10 in
   docs/kits-and-formats.md, "MusyX"). Changed: hwGetPos returns 0 for an unknown compression type, where the
   original returned what was in a register (bug 6), and works in the console's 32 bits; a pan past 0x7FFFFF takes
   the interaural table's last entry, where the original read past it (bug 13).

   Adapted from pso-decomp (https://github.com/zeroz41/pso-decomp, commit af26353e60, MIT, copyright 2026 zeroz41
   and all pso-decomp contributors): src/musyx/runtime/hardware.c and src/musyx/runtime/hw_dolphin.c. Its notice is
   in internal.h. */
#include "internal.h"

#include <sonar/os.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- The layer's globals ------------------------------------------------------------------------------------ */

s8 salTimeOffset;
SND_HOOKS salHooks;
u8 salMaxStudioNum;
u8 salNumVoices;
u8 salAuxFrame;
u8 salFrame;

static const u16 dspSRCType[3] = {0, 1, 2};
static const u16 dspCoefSel[3] = {0, 1, 2};

/* The interaural delay's shift, by the pan's top byte. */
static const u16 itdOffTab[128] = {
    0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  0,  1,  1,  1,  1,  1,  1,  1,  2,  2,  2,  2,  2,  3,  3,  3,
    3,  3,  4,  4,  4,  4,  5,  5,  5,  6,  6,  6,  7,  7,  7,  8,  8,  8,  9,  9,  9,  10, 10, 10, 11, 11,
    12, 12, 12, 13, 13, 13, 14, 14, 15, 15, 15, 16, 16, 17, 17, 17, 18, 18, 19, 19, 19, 20, 20, 20, 21, 21,
    22, 22, 22, 23, 23, 23, 24, 24, 24, 25, 25, 25, 26, 26, 26, 27, 27, 27, 28, 28, 28, 28, 29, 29, 29, 29,
    29, 30, 30, 30, 30, 30, 31, 31, 31, 31, 31, 31, 31, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32, 32,
};

/* hw_dolphin.c's: the audio interface's buffers, and the interrupt level and the state it saved. */
static u8* salAIBufferBase;
static u16 hwIrqLevel;
static int oldState;

/* ---- hw_dolphin.c: the audio interface, the DSP and the interrupt level -------------------------------------- */

/* hwInitIrq: interrupts off, at level 1, until hwInit's success enables them. */
static void hwInitIrq(void) {
    oldState = sl_os_irq_disable();
    hwIrqLevel = 1;
}

void hwEnableIrq(void) {
    if (--hwIrqLevel == 0)
        sl_os_irq_restore(oldState);
}

void hwDisableIrq(void) {
    if (hwIrqLevel++ == 0)
        oldState = sl_os_irq_disable();
}

/* hwIRQEnterCritical and hwIRQLeaveCritical: the frame's passes ran each with interrupts off, and between them on.
   The kit's frame keeps them off throughout, so these mark the places. */
static void hwIRQEnterCritical(void) {}
static void hwIRQLeaveCritical(void) {}

/* salInitAi: the four buffers of 0x280 bytes the audio interface played, taken from the game's heap as the
   original took them; the synthesizer then works in blocks of 0x20 samples at 32 kHz. */
static u32 salInitAi(u32* outFreq) {
    if ((salAIBufferBase = (u8*)salMalloc((s32)SL_MX_AI_BYTES)) != NULL) {
        memset(salAIBufferBase, 0, SL_MX_AI_BYTES);
        synthInfo.num_samples = 0x20;
        *outFreq = SL_MX_MIX_RATE;
        return 1;
    }
    return 0;
}

/* salInitDsp: the DSP's start, here the layer's core voices and core audio. */
static u32 salInitDsp(void) { return sl_mx_start_audio() ? 1u : 0u; }

/* salStartAi: the audio interface's start; the frame runs from here on. */
static void salStartAi(void) { sl_mx_running = 1; }

/* ---- hardware.c ---------------------------------------------------------------------------------------------- */

static void hwSetTimeOffset(s8 offset) { salTimeOffset = offset; }

/* snd_handle_irq. */
void sl_musyx_frame(void) {
    u8 j;
    u8 i;
    u8 v;

    if (!sl_mx_running || sndActive == 0)
        return;
    ++sl_mx_stats.frames;
    /* What the DSP wrote back into the voices' blocks while it ran the last frame. */
    sl_mx_read_back();
    streamCorrectLoops();
    hwIRQEnterCritical();
    sl_mx_update_studio();
    salBuildCommandList();
    hwIRQLeaveCritical();
    /* salHandleAuxProcessing ran here; the aux callbacks run as core's aux effects, just before this. */
    hwIRQEnterCritical();
    salFrame ^= 1;
    salAuxFrame = (u8)((salAuxFrame + 1) % 3);
    for (v = 0; v < salNumVoices; ++v) {
        for (i = 0; i < 5; ++i)
            dspVoice[v].changed[i] = 0;
    }
    hwIRQLeaveCritical();
    for (j = 0; j < 5; ++j) {
        hwIRQEnterCritical();
        hwSetTimeOffset((s8)j);
        seqHandle(0x100);
        synthHandle(0x100);
        hwIRQLeaveCritical();
    }
    hwIRQEnterCritical();
    hwSetTimeOffset(0);
    s3dHandle();
    hwIRQLeaveCritical();
    hwIRQEnterCritical();
    streamHandle();
    hwIRQLeaveCritical();
    hwIRQEnterCritical();
    vsSampleUpdates();
    hwIRQLeaveCritical();
}

s32 hwInit(u32* frq, s32 numVoices, s32 numStudios, u32 flags) {
    if (!sl_mx_ready && sl_mx_setup_default() != SL_OK)
        return -1;
    hwInitIrq();
    salFrame = 0;
    salAuxFrame = 0;
    salMessageCallback = NULL;
    if (salInitAi(frq) != 0 && salInitDspCtrl((u8)numVoices, (u8)numStudios, (flags & 1) != 0) != 0 &&
        salInitDsp() != 0) {
        hwEnableIrq();
        salStartAi();
        return 0;
    }
    return -1;
}

u8 hwGetTimeOffset(void) { return (u8)salTimeOffset; }

u32 hwIsActive(s32 v) { return dspVoice[v].state != 0; }

void hwSetMesgCallback(SND_MESSAGE_CALLBACK callback) { salMessageCallback = callback; }

void hwSetPriority(s32 v, s32 prio) { dspVoice[v].prio = (u32)prio; }

static void hwSetITDMode(s32 v, u8 mode) {
    if (mode == 0) {
        dspVoice[v].flags |= 0x80000000u;
        dspVoice[v].itdShiftL = 0x10;
        dspVoice[v].itdShiftR = 0x10;
        return;
    }
    dspVoice[v].flags &= 0x7FFFFFFFu;
}

void hwInitSamplePlayback(s32 v, u16 smpID, SAMPLE_INFO* newsmp, u32 set_defadsr, s32 prio, s32 callbackUserValue,
                          u32 setSRC, u8 itdMode) {
    u8 i;
    u32 flags = 0;
    for (i = 0; i <= (u8)salTimeOffset; i++) {
        flags |= dspVoice[v].changed[i] & 0x20u;
        dspVoice[v].changed[i] = 0;
    }
    dspVoice[v].changed[0] = flags;
    dspVoice[v].prio = (u32)prio;
    dspVoice[v].mesgCallBackUserValue = (u32)callbackUserValue;
    dspVoice[v].flags = 0;
    dspVoice[v].smp_id = smpID;
    dspVoice[v].smp_info = *newsmp;
    /* MusyX starts a stream's voice with no sample (id 0xFFFF) at its stream buffer, which hwFlushStream filled
       from the game's buffer as it was: a 16-bit PCM stream's samples, its code's values, are in the host's order. */
    dspVoice[v].host_order = smpID == 0xFFFFu && newsmp->comp_type == 2 &&
                             (sl_mx_flags & SL_MUSYX_STREAMS_CONSOLE_ORDER) == 0 && sl_mx_aram_is_stream(newsmp->addr);
    if (set_defadsr != 0) {
        dspVoice[v].adsr.mode = 0;
        dspVoice[v].adsr.data.linear.a_time = 0;
        dspVoice[v].adsr.data.linear.d_time = 0;
        dspVoice[v].adsr.data.linear.s_level = 0x7FFF;
        dspVoice[v].adsr.data.linear.r_time = 0;
    }
    dspVoice[v].lastUpdate.pitch = 0xFF;
    dspVoice[v].lastUpdate.vol = 0xFF;
    dspVoice[v].lastUpdate.volA = 0xFF;
    dspVoice[v].lastUpdate.volB = 0xFF;
    if (setSRC != 0) {
        hwSetSRCType(v, 0);
        hwSetPolyPhaseFilter(v, 1);
    }
    hwSetITDMode(v, itdMode);
}

void hwBreak(s32 vid) {
    if (dspVoice[vid].state == 1 && (u8)salTimeOffset == 0)
        dspVoice[vid].startupBreak = 1;
    dspVoice[vid].changed[(u8)salTimeOffset] |= 0x20u;
}

void hwSetADSR(s32 v, void* _adsr, u8 mode) {
    u32 sl;
    ADSR_INFO* adsr = (ADSR_INFO*)_adsr;
    switch (mode) {
    case 0:
        dspVoice[v].adsr.mode = 0;
        dspVoice[v].adsr.data.linear.a_time = adsr->data.linear.atime;
        dspVoice[v].adsr.data.linear.d_time = adsr->data.linear.dtime;
        if ((sl = (u32)adsr->data.linear.slevel << 3) > 0x7FFFu)
            sl = 0x7FFF;
        dspVoice[v].adsr.data.linear.s_level = (u16)sl;
        dspVoice[v].adsr.data.linear.r_time = adsr->data.linear.rtime;
        break;
    case 1:
    case 2:
        dspVoice[v].adsr.mode = 1;
        dspVoice[v].adsr.data.dls.a_mode = 0;
        if (mode == 1) {
            dspVoice[v].adsr.data.dls.a_time = adsrConvertTimeCents(adsr->data.dls.atime) & 0xFFFFu;
            dspVoice[v].adsr.data.dls.d_time = adsrConvertTimeCents(adsr->data.dls.dtime) & 0xFFFFu;
            if ((sl = (u32)adsr->data.dls.slevel >> 2) > 0x3FFu)
                sl = 0x3FF;
            dspVoice[v].adsr.data.dls.s_level = (u16)(0xC1 - dspScale2IndexTab[sl]);
        } else {
            dspVoice[v].adsr.data.dls.a_time = (u16)adsr->data.dls.atime;
            dspVoice[v].adsr.data.dls.d_time = (u16)adsr->data.dls.dtime;
            dspVoice[v].adsr.data.dls.s_level = adsr->data.dls.slevel;
        }
        dspVoice[v].adsr.data.dls.r_time = adsr->data.dls.rtime;
        break;
    }
    dspVoice[v].changed[0] |= 0x10u;
}

void hwSetVirtualSampleLoopBuffer(s32 voice, u32 addr, u32 len) {
    dspVoice[voice].vSampleInfo.loopBufferAddr = addr;
    dspVoice[voice].vSampleInfo.loopBufferLength = len;
}

u32 hwGetVirtualSampleState(s32 voice) { return dspVoice[voice].vSampleInfo.inLoopBuffer; }

u8 hwGetSampleType(s32 voice) { return dspVoice[voice].smp_info.comp_type; }

u16 hwGetSampleID(s32 voice) { return dspVoice[voice].smp_id; }

void hwSetStreamLoopPS(s32 voice, u8 ps) { dspVoice[voice].streamLoopPS = ps; }

void hwStart(s32 v, u8 studio) {
    dspVoice[v].singleOffset = (u8)salTimeOffset;
    if (getenv("SL_DEBUG_HWSTART") != NULL) {
        fprintf(stderr, "hwStart frame=%llu v=%d smp=0x%04x comp=%u len=%u loop=%u studio=%u vol=(%u,%u) pitch=%u\n",
                (unsigned long long)sl_mx_stats.frames, (int)v, (unsigned)dspVoice[v].smp_id,
                (unsigned)dspVoice[v].smp_info.comp_type, (unsigned)dspVoice[v].smp_info.length,
                (unsigned)dspVoice[v].smp_info.loop_length, (unsigned)studio, (unsigned)dspVoice[v].volL,
                (unsigned)dspVoice[v].volR, (unsigned)dspVoice[v].pitch[(u8)salTimeOffset]);
    }
    salActivateVoice(&dspVoice[v], studio);
}

void hwKeyOff(s32 v) { dspVoice[v].changed[(u8)salTimeOffset] |= 0x40u; }

void hwSetPitch(s32 v, u16 speed) {
    DSPvoice* dsp_vptr = &dspVoice[v];
    u32 pitch;
    if (speed >= 0x4000u)
        speed = 0x3FFF;
    pitch = ((u32)speed * 0x10u) & 0xFFFF0u;
    if (dsp_vptr->lastUpdate.pitch == 0xFF || dsp_vptr->pitch[dsp_vptr->lastUpdate.pitch] != pitch) {
        dsp_vptr->pitch[(u8)salTimeOffset] = pitch;
        dsp_vptr->changed[(u8)salTimeOffset] |= 8u;
        dsp_vptr->lastUpdate.pitch = (u8)salTimeOffset;
    }
}

void hwSetSRCType(s32 v, u8 salSRCType) {
    DSPvoice* dsp_vptr = &dspVoice[v];
    dsp_vptr->srcTypeSelect = dspSRCType[salSRCType];
    dsp_vptr->changed[0] |= 0x100u;
}

void hwSetPolyPhaseFilter(s32 v, u8 salCoefSel) {
    DSPvoice* dsp_vptr = &dspVoice[v];
    dsp_vptr->srcCoefSelect = dspCoefSel[salCoefSel];
    dsp_vptr->changed[0] |= 0x80u;
}

/* A bus group's three volumes, as the console's 32767.0f * x converted them (fctiwz), each kept as 16 bits. */
static s32 vol16(f32 x) {
    const f32 scaled = 32767.0f * x;
    return sl_mx_f2i(scaled);
}

void hwSetVolume(s32 v, u8 table, f32 vol, u32 pan, s32 span, f32 auxa, f32 auxb) {
    DSPvoice* dsp_vptr = &dspVoice[v];
    SAL_VOLINFO vi;
    s32 il;
    s32 ir;
    s32 is;
    if (vol >= 1.0f)
        vol = 1.0f;
    if (auxa >= 1.0f)
        auxa = 1.0f;
    if (auxb >= 1.0f)
        auxb = 1.0f;
    /* A stream's first volume comes before its voice's first hwStart, with the studio salInitDspCtrl set (bug 17). */
    salCalcVolume(table, &vi, vol, pan, (u32)span, auxa, auxb, (dsp_vptr->flags & 0x80000000u) != 0,
                  dspStudio[dsp_vptr->studio].type == SND_STUDIO_TYPE_DPL2);
    il = vol16(vi.volL);
    ir = vol16(vi.volR);
    is = vol16(vi.volS);
    if (dsp_vptr->lastUpdate.vol == 0xFF || dsp_vptr->volL != (u16)il || dsp_vptr->volR != (u16)ir ||
        dsp_vptr->volS != (u16)is) {
        dsp_vptr->volL = (u16)il;
        dsp_vptr->volR = (u16)ir;
        dsp_vptr->volS = (u16)is;
        dsp_vptr->changed[0] |= 1u;
        dsp_vptr->lastUpdate.vol = 0;
    }
    il = vol16(vi.volAuxAL);
    ir = vol16(vi.volAuxAR);
    is = vol16(vi.volAuxAS);
    if (dsp_vptr->lastUpdate.volA == 0xFF || dsp_vptr->volLa != (u16)il || dsp_vptr->volRa != (u16)ir ||
        dsp_vptr->volSa != (u16)is) {
        dsp_vptr->volLa = (u16)il;
        dsp_vptr->volRa = (u16)ir;
        dsp_vptr->volSa = (u16)is;
        dsp_vptr->changed[0] |= 2u;
        dsp_vptr->lastUpdate.volA = 0;
    }
    il = vol16(vi.volAuxBL);
    ir = vol16(vi.volAuxBR);
    is = vol16(vi.volAuxBS);
    if (dsp_vptr->lastUpdate.volB == 0xFF || dsp_vptr->volLb != (u16)il || dsp_vptr->volRb != (u16)ir ||
        dsp_vptr->volSb != (u16)is) {
        dsp_vptr->volLb = (u16)il;
        dsp_vptr->volRb = (u16)ir;
        dsp_vptr->volSb = (u16)is;
        dsp_vptr->changed[0] |= 4u;
        dsp_vptr->lastUpdate.volB = 0;
    }
    if (dsp_vptr->flags & 0x80000000u) {
        const u16* itd = &itdOffTab[(u8)(pan >> 16) < 128u ? (u8)(pan >> 16) : 127u];
        dsp_vptr->itdShiftL = *itd;
        dsp_vptr->itdShiftR = (u16)(0x20 - *itd);
        dsp_vptr->changed[0] |= 0x200u;
    }
}

void hwOff(s32 vid) { salDeactivateVoice(&dspVoice[vid]); }

void hwSetAUXProcessingCallbacks(u8 studio, SND_AUX_CALLBACK auxA, void* userA, SND_AUX_CALLBACK auxB, void* userB) {
    dspStudio[studio].auxAHandler = auxA;
    dspStudio[studio].auxAUser = userA;
    dspStudio[studio].auxBHandler = auxB;
    dspStudio[studio].auxBUser = userB;
}

void hwActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type) { salActivateStudio(studio, isMaster, type); }

void hwDeactivateStudio(u8 studio) { salDeactivateStudio(studio); }

void hwAddInput(u8 studio, SND_STUDIO_INPUT* in_desc) { salAddStudioInput(&dspStudio[studio], in_desc); }

void hwRemoveInput(u8 studio, SND_STUDIO_INPUT* in_desc) { salRemoveStudioInput(&dspStudio[studio], in_desc); }

u32 hwGetPos(s32 v) {
    const DSPvoice* dsp_vptr = &dspVoice[v];
    const u32 addr = dsp_vptr->smp_info.addr;
    u32 pos = 0;
    u32 off;
    if (dsp_vptr->state != 2)
        return 0;
    switch (dsp_vptr->smp_info.comp_type) {
    case 0:
    case 1:
    case 4:
    case 5:
        pos = ((dsp_vptr->currentAddr - addr * 2u) >> 4) * 14u;
        off = dsp_vptr->currentAddr & 0xFu;
        if (off >= 2)
            pos = pos + (off - 2);
        break;
    case 3: pos = dsp_vptr->currentAddr - addr; break;
    case 2: pos = dsp_vptr->currentAddr - (addr >> 1); break;
    default: break;
    }
    return pos;
}

void hwFlushStream(u8* base, u32 offset, u32 len, u8 hwStreamHandle, ARAMTransferCallback callback, u32 user) {
    u32 length;
    u32 addr;
    u8* p;
    addr = aramGetStreamBufferAddress(hwStreamHandle, &length);
    len += offset & 0x1Fu;
    offset &= ~0x1Fu;
    len = (len + 0x1Fu) & ~0x1Fu;
    p = base + offset;
    aramUploadData(p, addr + offset, len, 1, callback, user);
}

u8 hwInitStream(u32 size) { return aramAllocateStreamBuffer(size); }

void hwExitStream(u8 id) { aramFreeStreamBuffer(id); }

u32 hwGetStreamPlayBuffer(u8 hwStreamHandle) { return aramGetStreamBufferAddress(hwStreamHandle, NULL); }

void* hwTransAddr(void* samples) { return samples; }

u32 hwFrq2Pitch(u32 frq) {
    const f32 pitch = 4096.0f * (f32)frq / (f32)synthInfo.mix_frq;
    return sl_mx_f2u(pitch);
}

void hwInitSampleMem(u32 baseAddr, u32 length) {
    (void)baseAddr;
    aramInit(length);
}

/* A sample's bytes in ARAM, by its header's compression type and samples. */
static u32 sample_bytes(u32 info) {
    u32 n = info & 0xFFFFFFu;
    switch (info >> 24) {
    case 0:
    case 1:
    case 4:
    case 5: n = (n + 13) / 14 * 8; break;
    case 2: n *= 2; break;
    default: break;
    }
    return n;
}

void hwSaveSample(SynthSampleHeader** header, uaddr* data) {
    const u32 n = sample_bytes((*header)->length);
    const s32 r = aramStoreData((u8*)*data, n);
    *data = (uaddr)(u32)r;
}

void hwRemoveSample(SynthSampleHeader* header, u32 data) {
    aramRemoveData((s32)data, (s32)sample_bytes(header->length));
}

void hwSyncSampleMem(void) { aramSyncTransferQueue(); }

void hwFrameDone(void) {}

void sndSetHooks(SND_HOOKS* hooks) { salHooks = *hooks; }

void hwDisableHRTF(void) { dspHRTFOn = 0; }

s32 hwGetVirtualSampleID(s32 voice) {
    if (dspVoice[voice].state == 0)
        return -1;
    return (s32)dspVoice[voice].virtualSampleID;
}

u32 hwVoiceInStartup(s32 v) { return dspVoice[v].state == 1; }

void sl_mx_hardware_shutdown(void) {
    salTimeOffset = 0;
    salAuxFrame = 0;
    salFrame = 0;
    salMaxStudioNum = 0;
    salNumVoices = 0;
    salAIBufferBase = NULL;
    hwIrqLevel = 0;
    oldState = 0;
    memset(&salHooks, 0, sizeof salHooks);
}
