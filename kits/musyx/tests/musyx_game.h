// SPDX-License-Identifier: GPL-3.0-or-later
/* The kit's cases' view of MusyX: the layer's functions under MusyX's names, as a port's MusyX headers declare
   them, and the fake rest of MusyX in musyx_game.c, with what it saw. */
#ifndef SL_TEST_MUSYX_GAME_H
#define SL_TEST_MUSYX_GAME_H

#include <sonar/kit/musyx/layouts.h>

SL_EXTERN_C_BEGIN

/* ---- The layer, the kit's ---------------------------------------------------------------------------------- */

int32_t hwInit(uint32_t* frq, int32_t numVoices, int32_t numStudios, uint32_t flags);
void hwInitSampleMem(uint32_t baseAddr, uint32_t length);
void hwSaveSample(sl_musyx_sample_header** header, uintptr_t* data);
void hwRemoveSample(sl_musyx_sample_header* header, uint32_t data);
void hwInitSamplePlayback(int32_t v, uint16_t smpID, sl_musyx_sample_info* newsmp, uint32_t set_defadsr, int32_t prio,
                          int32_t callbackUserValue, uint32_t setSRC, uint8_t itdMode);
void hwSetVolume(int32_t v, uint8_t table, float vol, uint32_t pan, int32_t span, float auxa, float auxb);
void hwSetPitch(int32_t v, uint16_t speed);
void hwStart(int32_t v, uint8_t studio);
void hwKeyOff(int32_t v);
void hwBreak(int32_t vid);
void hwOff(int32_t vid);
uint32_t hwIsActive(int32_t v);
uint32_t hwGetPos(int32_t v);
uint32_t hwFrq2Pitch(uint32_t frq);
uint8_t hwGetTimeOffset(void);
void hwSetMesgCallback(sl_musyx_message_fn callback);
void hwSetAUXProcessingCallbacks(uint8_t studio, sl_musyx_aux_fn auxA, void* userA, sl_musyx_aux_fn auxB, void* userB);
void hwActivateStudio(uint8_t studio, uint32_t isMaster, sl_musyx_studio_type type);
void hwDeactivateStudio(uint8_t studio);
void hwAddInput(uint8_t studio, sl_musyx_studio_input* in_desc);
void hwRemoveInput(uint8_t studio, sl_musyx_studio_input* in_desc);
uint8_t hwInitStream(uint32_t size);
void hwExitStream(uint8_t id);
uintptr_t hwGetStreamPlayBuffer(uint8_t hwStreamHandle);
void hwFlushStream(uint8_t* base, uint32_t offset, uint32_t len, uint8_t hwStreamHandle, sl_musyx_transfer_fn callback,
                   uint32_t user);
void sndSetHooks(sl_musyx_hooks* hooks);
extern sl_musyx_hooks salHooks;
extern int8_t salTimeOffset;

/* ---- The rest of MusyX, musyx_game.c's ---------------------------------------------------------------------- */

extern uint8_t sndActive;
extern sl_musyx_synth_info synthInfo;

/* What the fake rest of MusyX saw since sl_test_musyx_game_reset. */
typedef struct sl_test_musyx_seen {
    int seq;               /* seqHandle's calls */
    int synth;             /* synthHandle's */
    int s3d;               /* s3dHandle's */
    int stream;            /* streamHandle's */
    int stream_loops;      /* streamCorrectLoops' */
    int vs;                /* vsSampleUpdates' */
    int outside_interrupt; /* passes that ran outside interrupt context while os was started */
    uint32_t delta;        /* the last deltaTime seqHandle and synthHandle were given */
    int offsets;           /* the bits of the time offsets synthHandle saw */
    int releases;          /* adsrRelease's calls */
    int envelope_done;     /* set by a case: adsrHandle then reports the envelope ended */
    uint32_t heap_limit;   /* set by a case: salMalloc's bytes, 0 for the whole heap */
    uint32_t heap_used;    /* salMalloc's bytes handed out */
} sl_test_musyx_seen;
extern sl_test_musyx_seen sl_test_musyx_game;

/* Clears what the fake saw, sndActive and its heap. */
void sl_test_musyx_game_reset(void);
/* Fills the heap's bytes with byte, as a heap that was not zeroed holds what was there. */
void sl_test_musyx_game_fill_heap(uint8_t byte);
/* The studio voice v's block holds, which hwSetVolume reads. */
uint8_t sl_test_musyx_voice_studio(int32_t v);

SL_EXTERN_C_END

#endif
