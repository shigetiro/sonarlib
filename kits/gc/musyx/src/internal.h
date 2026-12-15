// SPDX-License-Identifier: GPL-3.0-or-later
/* What the kit's units share: MusyX's types under its names, the layer's own records, and the kit's state. Private
   to the kit.

   Adapted from pso-decomp (https://github.com/zeroz41/pso-decomp, commit af26353e60, MIT, copyright 2026 zeroz41
   and all pso-decomp contributors): src/musyx/runtime/hw_dspctrl.h and src/musyx/runtime/musyx_internal.h. Its
   notice, for each of the kit's units that says it is adapted from pso-decomp:

   MIT License

   Copyright (c) 2026 https://github.com/zeroz41/pso-decomp zeroz41 and all pso-decomp contributors

   Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated
   documentation files (the "Software"), to deal in the Software without restriction, including without limitation
   the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to
   permit persons to whom the Software is furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in all copies or substantial portions of
   the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO
   THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
   CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS
   IN THE SOFTWARE. */
#ifndef SONAR_KIT_MUSYX_INTERNAL_H
#define SONAR_KIT_MUSYX_INTERNAL_H

#include <sonar/audio.h>
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>

#include <stddef.h>
#include <stdint.h>

/* ---- MusyX's types, under its names ---------------------------------------------------------------------- */

typedef uint8_t u8;
typedef int8_t s8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;
typedef int32_t s32;
typedef uint64_t u64;
typedef int64_t s64;
typedef float f32;
typedef double f64;
/* An address: the console's u32, the host's uintptr_t, as the port's MusyX declares it. */
typedef uintptr_t uaddr;

typedef sl_musyx_studio_type SND_STUDIO_TYPE;
#define SND_STUDIO_TYPE_STD SL_MUSYX_STUDIO_TYPE_STD
#define SND_STUDIO_TYPE_DPL2 SL_MUSYX_STUDIO_TYPE_DPL2
typedef sl_musyx_sample_info SAMPLE_INFO;
typedef sl_musyx_adsr_vars ADSR_VARS;
typedef sl_musyx_adsr_info ADSR_INFO;
typedef sl_musyx_adpcm_info SNDADPCMinfo;
typedef sl_musyx_adpcm_plus_info DSPADPCMplusInfo;
typedef sl_musyx_aux_info SND_AUX_INFO;
typedef sl_musyx_aux_fn SND_AUX_CALLBACK;
typedef sl_musyx_studio_input SND_STUDIO_INPUT;
typedef sl_musyx_hooks SND_HOOKS;
typedef sl_musyx_synth_info SynthInfo;
typedef sl_musyx_sample_header SynthSampleHeader;
typedef sl_musyx_message_fn SND_MESSAGE_CALLBACK;
typedef sl_musyx_transfer_fn ARAMTransferCallback;

/* ---- The layer's records: hw_dspctrl.h's ----------------------------------------------------------------- */

/* The DSP's parameter block, AX's in MusyX's layout: 94 halfwords, which the kit keeps as the layer did, as the
   mirror of the DSP's state the layer reads and writes. The patch lists name its fields by halfword. */
typedef struct _PBMIX {
    u16 vL;
    u16 vDeltaL;
    u16 vR;
    u16 vDeltaR;
    u16 vAuxAL;
    u16 vDeltaAuxAL;
    u16 vAuxAR;
    u16 vDeltaAuxAR;
    u16 vAuxBL;
    u16 vDeltaAuxBL;
    u16 vAuxBR;
    u16 vDeltaAuxBR;
    u16 vAuxBS;
    u16 vDeltaAuxBS;
    u16 vS;
    u16 vDeltaS;
    u16 vAuxAS;
    u16 vDeltaAuxAS;
} _PBMIX;
typedef struct _PBITD {
    u16 flag;
    u16 bufferHi;
    u16 bufferLo;
    u16 shiftL;
    u16 shiftR;
    u16 targetShiftL;
    u16 targetShiftR;
} _PBITD;
typedef struct _PBUPDATE {
    u16 updNum[5];
    u16 dataHi;
    u16 dataLo;
} _PBUPDATE;
typedef struct _PBDPOP {
    s16 aL;
    s16 aAuxAL;
    s16 aAuxBL;
    s16 aR;
    s16 aAuxAR;
    s16 aAuxBR;
    s16 aS;
    s16 aAuxAS;
    s16 aAuxBS;
} _PBDPOP;
typedef struct _PBVE {
    u16 currentVolume;
    u16 currentDelta;
} _PBVE;
typedef struct _PBFIR {
    u16 numCoefs;
    u16 coefsHi;
    u16 coefsLo;
} _PBFIR;
typedef struct _PBADDR {
    u16 loopFlag;
    u16 format;
    u16 loopAddressHi;
    u16 loopAddressLo;
    u16 endAddressHi;
    u16 endAddressLo;
    u16 currentAddressHi;
    u16 currentAddressLo;
} _PBADDR;
typedef struct _PBADPCM {
    u16 a[8][2];
    u16 gain;
    u16 pred_scale;
    u16 yn1;
    u16 yn2;
} _PBADPCM;
typedef struct _PBSRC {
    u16 ratioHi;
    u16 ratioLo;
    u16 currentAddressFrac;
    u16 last_samples[4];
} _PBSRC;
typedef struct _PBADPCMLOOP {
    u16 loop_pred_scale;
    u16 loop_yn1;
    u16 loop_yn2;
} _PBADPCMLOOP;
typedef struct _PB {
    u16 nextHi;
    u16 nextLo;
    u16 currHi;
    u16 currLo;
    u16 srcSelect;
    u16 coefSelect;
    u16 mixerCtrl;
    u16 state;
    u16 loopType;
    _PBMIX mix;
    _PBITD itd;
    _PBUPDATE update;
    _PBDPOP dpop;
    _PBVE ve;
    _PBFIR fir;
    _PBADDR addr;
    _PBADPCM adpcm;
    _PBSRC src;
    _PBADPCMLOOP adpcmLoop;
    u16 streamLoopCnt;
} _PB;
_Static_assert(sizeof(_PB) == 188, "the DSP's parameter block is 94 halfwords");
_Static_assert(offsetof(_PB, state) == 7 * 2, "a patch's halfword 7 is the state");
_Static_assert(offsetof(_PB, mix.vDeltaL) == 10 * 2, "pbOffsets names the sends' deltas by halfword");
_Static_assert(offsetof(_PB, mix.vDeltaAuxAS) == 26 * 2, "pbOffsets names the sends' deltas by halfword");
_Static_assert(offsetof(_PB, ve) == 50 * 2, "a patch's halfwords 0x32 and 0x33 are the envelope");
_Static_assert(offsetof(_PB, src.ratioHi) == 83 * 2, "a patch's halfwords 0x53 and 0x54 are the pitch");
_Static_assert(offsetof(_PB, streamLoopCnt) == 93 * 2, "the loop count is the block's last halfword");

/* A patch's halfword offsets, the ones the layer writes. */
#define SL_MX_PB_STATE 7u
#define SL_MX_PB_VE_VOLUME 0x32u
#define SL_MX_PB_VE_DELTA 0x33u
#define SL_MX_PB_RATIO_HI 0x53u
#define SL_MX_PB_RATIO_LO 0x54u

typedef struct VSampleInfo {
    u32 loopBufferAddr; /* the stream buffer's ARAM address */
    u32 loopBufferLength;
    u8 inLoopBuffer;
} VSampleInfo;

/* A studio's depop fade: each bus's start, two halfwords, and its delta. */
typedef struct _SPB {
    u16 dpopLHi;
    u16 dpopLLo;
    u16 dpopLDelta;
    u16 dpopRHi;
    u16 dpopRLo;
    u16 dpopRDelta;
    u16 dpopSHi;
    u16 dpopSLo;
    u16 dpopSDelta;
    u16 dpopALHi;
    u16 dpopALLo;
    u16 dpopALDelta;
    u16 dpopARHi;
    u16 dpopARLo;
    u16 dpopARDelta;
    u16 dpopASHi;
    u16 dpopASLo;
    u16 dpopASDelta;
    u16 dpopBLHi;
    u16 dpopBLLo;
    u16 dpopBLDelta;
    u16 dpopBRHi;
    u16 dpopBRLo;
    u16 dpopBRDelta;
    u16 dpopBSHi;
    u16 dpopBSLo;
    u16 dpopBSDelta;
} _SPB;
_Static_assert(sizeof(_SPB) == 0x36, "a studio's depop block is 27 halfwords");

typedef struct DSPvoice {
    _PB* pb;
    void* patchData;
    void* itdBuffer;
    struct DSPvoice* next;
    struct DSPvoice* prev;
    struct DSPvoice* nextAlien;
    u32 mesgCallBackUserValue;
    u32 prio;
    u32 currentAddr;
    u32 changed[5];
    u32 pitch[5];
    u16 volL;
    u16 volR;
    u16 volS;
    u16 volLa;
    u16 volRa;
    u16 volSa;
    u16 volLb;
    u16 volRb;
    u16 volSb;
    u16 lastVolL;
    u16 lastVolR;
    u16 lastVolS;
    u16 lastVolLa;
    u16 lastVolRa;
    u16 lastVolSa;
    u16 lastVolLb;
    u16 lastVolRb;
    u16 lastVolSb;
    u16 smp_id;
    SAMPLE_INFO smp_info;
    VSampleInfo vSampleInfo;
    u8 streamLoopPS;
    ADSR_VARS adsr;
    u16 srcTypeSelect;
    u16 srcCoefSelect;
    u16 itdShiftL;
    u16 itdShiftR;
    u8 singleOffset;
    struct {
        u32 posHi;
        u32 posLo;
        u32 pitch;
    } playInfo;
    struct {
        u8 pitch;
        u8 vol;
        u8 volA;
        u8 volB;
    } lastUpdate;
    u32 virtualSampleID;
    u8 state;
    u8 postBreak;
    u8 startupBreak;
    u8 studio;
    u32 flags;
    /* The kit's, which the DSP's command list was: */
    sl_voice voice;          /* the core voice that plays it */
    u8 linked;               /* in the frame the kit last gave core: the DSP's voice list */
    u8 linking;              /* in the frame being built */
    u16 sends_mixed;         /* the sends, by bit of sl_voice_send, core mixed in the frame the kit last gave it */
    u8 host_order;           /* a 16-bit PCM stream's voice: its samples are in the host's byte order */
    u32 loops_base;          /* the block's loop count when its source was given */
    sl_voice_loop loop_sent; /* the loop core plays */
} DSPvoice;

typedef struct DSPhostDPop {
    s32 l;
    s32 r;
    s32 s;
    s32 lA;
    s32 rA;
    s32 sA;
    s32 lB;
    s32 rB;
    s32 sB;
} DSPhostDPop;
typedef struct DSPinput {
    u8 studio;
    u16 vol;
    u16 volA;
    u16 volB;
    SND_STUDIO_INPUT* desc;
} DSPinput;
typedef struct DSPstudioinfo {
    _SPB* spb;
    DSPhostDPop hostDPopSum;
    s32* main[2];
    s32* auxA[3];
    s32* auxB[3];
    DSPvoice* voiceRoot;
    DSPvoice* alienVoiceRoot;
    u8 state;
    u8 isMaster;
    u8 numInputs;
    SND_STUDIO_TYPE type;
    DSPinput in[7];
    SND_AUX_CALLBACK auxAHandler;
    SND_AUX_CALLBACK auxBHandler;
    void* auxAUser;
    void* auxBUser;
} DSPstudioinfo;

typedef struct SAL_VOLINFO {
    f32 volL;
    f32 volR;
    f32 volS;
    f32 volAuxAL;
    f32 volAuxAR;
    f32 volAuxAS;
    f32 volAuxBL;
    f32 volAuxBR;
    f32 volAuxBS;
} SAL_VOLINFO;

/* The console's sizes of the layer's buffers, which it takes through salMalloc in the console's bytes. */
#define SL_MX_CMD_LIST_BYTES (1024u * 2u) /* the command list's two halves; built in by the kit no longer */
#define SL_MX_SURROUND_BYTES (160u * 4u)  /* the surround buffer */
#define SL_MX_ITD_BYTES_PER_VOICE 64u     /* a voice's interaural delay line */
#define SL_MX_PATCH_BYTES 0x80u           /* a voice's patch list */
#define SL_MX_STUDIO_MAIN_BYTES 0x3c00u   /* a studio's main and aux buffers, 8 of 0x1e0 s32 */
#define SL_MX_STUDIO_BUFFER_WORDS 0x1e0u  /* one of them: 160 samples of three channels */
#define SL_MX_HRTF_BYTES 0x100u           /* the HRTF history */
#define SL_MX_AI_BYTES 0xa00u             /* the audio interface's buffers */
#define SL_MX_FRAME_SAMPLES 160u          /* a frame */
#define SL_MX_MIX_RATE 32000u             /* the DSP's rate */
#define SL_MX_CONSOLE_RATE 32029u         /* the rate the console's audio interface played at */
#define SL_MX_ZERO_BYTES 1280u            /* the zero buffer at MusyX's ARAM base */
#define SL_MX_BUS_CLOCK 162000000u        /* __OSBusClock, which the cycle budget divides */
#define SL_MX_VOICES_MAX 256u             /* the voices a studio sorts: the layer's 64 overflowed past them */

/* ---- The layer's state, shared between the kit's units --------------------------------------------------- */

/* The names the layer shared between its units, mapped to the kit's own, so none is defined twice in a port whose
   game links MusyX. */
#define dspVoice sl_mx_voices
#define dspStudio sl_mx_studios
#define salMessageCallback sl_mx_message_fn
#define dspHrtfHistoryBuffer sl_mx_hrtf_history
#define dspSurround sl_mx_surround
#define dspITDBuffer sl_mx_itd_buffer
#define dspCmdList sl_mx_cmd_list
#define dspARAMZeroBuffer sl_mx_aram_zero_buffer
#define salCalcVolume sl_mx_calc_volume
#define salInitDspCtrl sl_mx_init_dsp_ctrl
#define salActivateStudio sl_mx_activate_studio
#define salDeactivateStudio sl_mx_deactivate_studio
#define salBuildCommandList sl_mx_build
#define salActivateVoice sl_mx_activate_voice
#define salDeactivateVoice sl_mx_deactivate_voice
#define salAddStudioInput sl_mx_add_studio_input
#define salRemoveStudioInput sl_mx_remove_studio_input
#define salSynthSendMessage sl_mx_send_message
#define aramInit sl_mx_aram_init
#define aramStoreData sl_mx_aram_store
#define aramRemoveData sl_mx_aram_remove
#define aramAllocateStreamBuffer sl_mx_aram_alloc_stream
#define aramFreeStreamBuffer sl_mx_aram_free_stream
#define aramGetZeroBuffer sl_mx_aram_zero
#define aramUploadData sl_mx_aram_upload
#define aramSyncTransferQueue sl_mx_aram_sync

extern DSPvoice* dspVoice;
extern DSPstudioinfo dspStudio[8];
extern SND_MESSAGE_CALLBACK salMessageCallback;
extern void* dspHrtfHistoryBuffer;
extern s32* dspSurround;
extern void* dspITDBuffer;
extern u16* dspCmdList;
extern u32 dspARAMZeroBuffer;

/* ---- The layer's globals the rest of MusyX's headers declare, which the kit defines ---------------------- */

extern s8 salTimeOffset;
extern SND_HOOKS salHooks;
extern u8 salMaxStudioNum;
extern u8 salNumVoices;
extern u8 salAuxFrame;
extern u8 salFrame;
extern u32 dspHRTFOn;

/* ---- What the kit needs of the rest of MusyX, as musyx_internal.h declares it --------------------------- */

extern SynthInfo synthInfo;
extern u8 sndActive;
extern u8 dspScale2IndexTab[];
extern f32 dspDLSVolTab[];
u32 adsrSetup(ADSR_VARS* adsr);
u32 adsrHandle(ADSR_VARS* adsr, u16* adsr_start, u16* adsr_delta);
u32 adsrRelease(ADSR_VARS* adsr);
u32 adsrStartRelease(ADSR_VARS* adsr, u32 rtime);
u32 adsrConvertTimeCents(s32 timeCents);
f32* salMalloc(s32 bytes);
void salFree(void* addr);
void streamHandle(void);
void streamCorrectLoops(void);
void synthHandle(u32 deltaTime);
void seqHandle(u32 deltaTime);
void s3dHandle(void);
void vsSampleUpdates(void);

/* ---- The layer's functions between its units ------------------------------------------------------------- */

/* volume.c: hw_volconv.c */
void salCalcVolume(u8 voltab_index, SAL_VOLINFO* vi, f32 vol, u32 pan, u32 span, f32 auxa, f32 auxb, u32 itd, u32 dpl2);

/* dspctrl.c: hw_dspctrl.c */
u32 salInitDspCtrl(u8 numVoices, u8 numStudios, u32 defaultStudioDPL2);
void salActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type);
void salDeactivateStudio(u8 i);
/* The frame's voices: salBuildCommandList without the list, its voices' changes given to core. */
void salBuildCommandList(void);
void salActivateVoice(DSPvoice* dsp_vptr, u8 studio);
void salDeactivateVoice(DSPvoice* dsp_vptr);
s32 salAddStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc);
s32 salRemoveStudioInput(DSPstudioinfo* stp, SND_STUDIO_INPUT* desc);
u32 salSynthSendMessage(DSPvoice* dsp_vptr, u32 mesg);

/* aram.c: hw_aramdma.c */
void aramInit(u32 length);
s32 aramStoreData(u8* src, u32 size);
void aramRemoveData(s32 addr, s32 size);
u8 aramAllocateStreamBuffer(u32 len);
void aramFreeStreamBuffer(u8 id);
u32 aramGetZeroBuffer(void);
u32 aramGetStreamBufferAddress(u8 i, u32* out);
void aramUploadData(u8* src, u32 dst, u32 len, s32 dir, ARAMTransferCallback callback, u32 user);
void aramSyncTransferQueue(void);

/* ---- The kit's own ---------------------------------------------------------------------------------------- */

/* kit.c: the ARAM the layer's addresses index from 0, its bytes, and where MusyX's starts. */
extern u8* sl_mx_aram;
extern u32 sl_mx_aram_size;
extern u32 sl_mx_aram_base;
extern void (*sl_mx_aram_read_cb)(void* user, uint32_t ar_addr, void* dst, uint32_t size);
extern void (*sl_mx_aram_write_cb)(void* user, uint32_t ar_addr, const void* src, uint32_t size);
extern void (*sl_mx_aram_zero_cb)(void* user, uint32_t ar_addr, uint32_t size);
extern sl_result (*sl_mx_aram_map_cb)(void* user, uint32_t ar_addr, uint32_t size, const char* vfs_path,
                                      uint64_t file_offset);
extern void (*sl_mx_aram_unmap_cb)(void* user, uint32_t ar_addr, uint32_t size);
extern u32 sl_mx_aram_spu_size;
extern void* sl_mx_aram_user;
#include <sonar/fs.h>

/* Private base token returned by sl_musyx_bind_samp_file() and recognized by aramStoreData() when sndPushGroup()
   passes `samples + sample_offset` for a VFS-backed `.samp` slice. Uses a non-canonical address on 64-bit hosts and
   unmapped high space on 32-bit targets so it never collides with heap allocations. */
#if UINTPTR_MAX > UINT32_MAX
#define SL_MX_SAMP_VFS_BASE ((uintptr_t)0xF000000000000000ull)
#else
#define SL_MX_SAMP_VFS_BASE ((uintptr_t)0xF0000000u)
#endif

extern const char* sl_mx_samp_vfs_path;
extern sl_file sl_mx_samp_vfs_file;
extern uint64_t sl_mx_samp_vfs_offset;
extern u32 sl_mx_samp_vfs_size;
/* sl_musyx_desc.flags. */
extern u32 sl_mx_flags;
/* Nonzero once the kit is set up, by sl_musyx_init or hwInit. */
extern int sl_mx_ready;
/* Nonzero from hwInit's success to sl_musyx_shutdown: the voices exist and the frame runs. */
extern int sl_mx_running;
extern sl_musyx_stats sl_mx_stats;

/* Sets the kit up with every default when sl_musyx_init was not called. Returns SL_OK or sl_musyx_init's error. */
sl_result sl_mx_setup_default(void);
/* Starts core audio when the port has not, and makes the layer's core voices. Returns 1, or 0 with it logged. */
int sl_mx_start_audio(void);
/* Gives the heard studio's mode and aux effects to core, when they change. */
void sl_mx_update_studio(void);

/* dspctrl.c: reads what core's voices left back into their blocks, at the frame's start. */
void sl_mx_read_back(void);
/* dspctrl.c: the studio core plays, or NULL: the first active master studio. */
DSPstudioinfo* sl_mx_heard_studio(void);
/* aram.c: delivers the transfers' callbacks. */
void sl_mx_aram_deliver(void);
/* aram.c: nonzero when `addr` is where the allocator placed a stream buffer. */
int sl_mx_aram_is_stream(u32 addr);

/* Each unit's part of sl_musyx_shutdown: forgets its state and its logs. */
void sl_mx_hardware_shutdown(void);
void sl_mx_dspctrl_shutdown(void);
void sl_mx_aram_shutdown(void);

/* ---- The prototypes the rest of MusyX declares (musyx_internal.h, musyx.h), with the host's types ------------ */

/* void hwDisableIrq(void) */
void hwDisableIrq(void);
/* void hwEnableIrq(void) */
void hwEnableIrq(void);
/* void hwDisableHRTF(void) */
void hwDisableHRTF(void);
/* void hwSetAUXProcessingCallbacks(u8 studio, SND_AUX_CALLBACK auxA, void* userA, SND_AUX_CALLBACK auxB,
                                    void* userB) */
void hwSetAUXProcessingCallbacks(u8 studio, SND_AUX_CALLBACK auxA, void* userA, SND_AUX_CALLBACK auxB, void* userB);
/* void hwActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type) */
void hwActivateStudio(u8 studio, u32 isMaster, SND_STUDIO_TYPE type);
/* void hwDeactivateStudio(u8 studio) */
void hwDeactivateStudio(u8 studio);
/* u32 hwIsActive(s32 v) */
u32 hwIsActive(s32 v);
/* void hwOff(s32 vid) */
void hwOff(s32 vid);
/* void hwAddInput(u8 studio, SND_STUDIO_INPUT* in_desc) */
void hwAddInput(u8 studio, SND_STUDIO_INPUT* in_desc);
/* void hwRemoveInput(u8 studio, SND_STUDIO_INPUT* in_desc) */
void hwRemoveInput(u8 studio, SND_STUDIO_INPUT* in_desc);
/* void hwSetVolume(s32 v, u8 table, f32 vol, u32 pan, s32 span, f32 auxa, f32 auxb) */
void hwSetVolume(s32 v, u8 table, f32 vol, u32 pan, s32 span, f32 auxa, f32 auxb);
/* u32 hwGetStreamPlayBuffer(u8 hwStreamHandle) */
u32 hwGetStreamPlayBuffer(u8 hwStreamHandle);
/* void hwInitSamplePlayback(s32 v, u16 smpID, SAMPLE_INFO* newsmp, u32 set_defadsr, s32 prio,
                             s32 callbackUserValue, u32 setSRC, u8 itdMode) */
void hwInitSamplePlayback(s32 v, u16 smpID, SAMPLE_INFO* newsmp, u32 set_defadsr, s32 prio, s32 callbackUserValue,
                          u32 setSRC, u8 itdMode);
/* void hwSetPitch(s32 v, u16 speed) */
void hwSetPitch(s32 v, u16 speed);
/* void hwStart(s32 v, u8 studio) */
void hwStart(s32 v, u8 studio);
/* void hwKeyOff(s32 v) */
void hwKeyOff(s32 v);
/* void hwFlushStream(u8* base, u32 offset, u32 len, u8 hwStreamHandle, ARAMTransferCallback callback, u32 user) */
void hwFlushStream(u8* base, u32 offset, u32 len, u8 hwStreamHandle, ARAMTransferCallback callback, u32 user);
/* void hwSetStreamLoopPS(s32 voice, u8 ps) */
void hwSetStreamLoopPS(s32 voice, u8 ps);
/* u8 hwInitStream(u32 size) */
u8 hwInitStream(u32 size);
/* void hwExitStream(u8 id) */
void hwExitStream(u8 id);
/* void hwSetPriority(s32 v, s32 prio) */
void hwSetPriority(s32 v, s32 prio);
/* u8 hwGetTimeOffset(void) */
u8 hwGetTimeOffset(void);
/* void hwFrameDone(void) */
void hwFrameDone(void);
/* void hwSetMesgCallback(SND_MESSAGE_CALLBACK callback) */
void hwSetMesgCallback(SND_MESSAGE_CALLBACK callback);
/* void* hwTransAddr(void* samples) */
void* hwTransAddr(void* samples);
/* void hwSyncSampleMem(void) */
void hwSyncSampleMem(void);
/* void hwSaveSample(SynthSampleHeader** header, uaddr* data) */
void hwSaveSample(SynthSampleHeader** header, uaddr* data);
/* void hwRemoveSample(SynthSampleHeader* header, u32 data) */
void hwRemoveSample(SynthSampleHeader* header, u32 data);
/* void hwInitSampleMem(u32 baseAddr, u32 length) */
void hwInitSampleMem(u32 baseAddr, u32 length);
/* void hwSetADSR(s32 v, void* _adsr, u8 mode) */
void hwSetADSR(s32 v, void* _adsr, u8 mode);
/* void hwSetSRCType(s32 v, u8 salSRCType) */
void hwSetSRCType(s32 v, u8 salSRCType);
/* void hwSetPolyPhaseFilter(s32 v, u8 salCoefSel) */
void hwSetPolyPhaseFilter(s32 v, u8 salCoefSel);
/* u32 hwFrq2Pitch(u32 frq) */
u32 hwFrq2Pitch(u32 frq);
/* s32 hwGetVirtualSampleID(s32 voice) */
s32 hwGetVirtualSampleID(s32 voice);
/* s32 hwInit(u32* frq, s32 numVoices, s32 numStudios, u32 flags) */
s32 hwInit(u32* frq, s32 numVoices, s32 numStudios, u32 flags);
/* void hwSetVirtualSampleLoopBuffer(s32 voice, u32 addr, u32 len) */
void hwSetVirtualSampleLoopBuffer(s32 voice, u32 addr, u32 len);
/* u16 hwGetSampleID(s32 voice) */
u16 hwGetSampleID(s32 voice);
/* u8 hwGetSampleType(s32 voice) */
u8 hwGetSampleType(s32 voice);
/* u32 hwGetVirtualSampleState(s32 voice) */
u32 hwGetVirtualSampleState(s32 voice);
/* u32 hwGetPos(s32 v) */
u32 hwGetPos(s32 v);
/* u32 hwVoiceInStartup(s32 v) */
u32 hwVoiceInStartup(s32 v);
/* void hwBreak(s32 vid) */
void hwBreak(s32 vid);
/* void sndSetHooks(SND_HOOKS* hooks) */
void sndSetHooks(SND_HOOKS* hooks);

/* __cvt_fp2unsigned, as CodeWarrior's runtime converts a float to u32 on the console: 0 below 0, 0xFFFFFFFF from
   2^32 and for NaN. */
static inline u32 sl_mx_f2u(f64 x) {
    if (x < 0.0)
        return 0u;
    if (!(x < 4294967296.0))
        return 0xFFFFFFFFu;
    if (x >= 2147483648.0)
        return (u32)(s32)(x - 2147483648.0) + 0x80000000u;
    return (u32)(s32)x;
}
/* fctiwz, as the console converts a float to s32: saturating, NaN to INT32_MIN. */
static inline s32 sl_mx_f2i(f64 x) {
    if (!(x > -2147483648.0))
        return INT32_MIN;
    if (x >= 2147483648.0)
        return INT32_MAX;
    return (s32)x;
}

#endif
