// SPDX-License-Identifier: GPL-3.0-or-later
/* The SDK library AI, the audio interface, under its own names, on core audio's frames. The console's interface played
   a block of interleaved 16-bit samples from main memory, right then left, and as it took each block it raised its DMA
   interrupt, whose callback gave it the next with AIInitDMA. Here each block is one audio frame: at each frame, in
   interrupt context, the glue takes the block AIInitDMA gave last and runs the callback, and two fill voices play the
   block's right and left samples to the main bus, the block over again if no other comes. The interface's 32 kHz is
   32028.5 Hz, which audio takes as 32029.

   AIStartDMA starts core audio when the port has not: frames the size of the first block, paced by an os alarm (by
   sl_audio_step while core os is not started), to the host's audio device, or with none, or in deterministic mode, to
   no device. Audio the port started has another frame callback, so the blocks never advance; the glue says so once. */
#include "internal.h"

#include <sonar/audio.h>
#include <sonar/os.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define AI_RATE 32029u
#define AI_FRAME_BYTES 4u /* a right and a left 16-bit sample */

typedef void (*AIDCallback)(void);

/* void AIInit(u8* stack) */
void AIInit(uint8_t* stack);
/* AIDCallback AIRegisterDMACallback(AIDCallback callback) */
AIDCallback AIRegisterDMACallback(AIDCallback callback);
/* void AIInitDMA(u32 start_addr, u32 length), start_addr a uaddr */
void AIInitDMA(uintptr_t start_addr, uint32_t length);
/* void AIStartDMA(void) */
void AIStartDMA(void);
/* void AIStopDMA(void) */
void AIStopDMA(void);
/* void AISetDSPSampleRate(u32 rate) */
void AISetDSPSampleRate(uint32_t rate);
/* u32 AIGetDSPSampleRate(void) */
uint32_t AIGetDSPSampleRate(void);

static const char* const log_module = "ai";

typedef struct ai_block {
    const int16_t* samples;
    uint32_t frames;
} ai_block;

static AIDCallback dma_callback;
static int dma_running;
static uint32_t dsp_sample_rate;
/* Nonzero when AIStartDMA started core audio, which shutdown then stops. */
static int started_audio;
static uint32_t frame_samples;
static ai_block next_block;
static ai_block playing;
/* Where each channel's voice reads in the block playing: right, then left. */
static uint32_t position[2];
static sl_voice voices[2];
static int not_ours_logged;
static int size_logged;
static int start_failed_logged;

static void frame(void* user, uint64_t index) {
    (void)user;
    (void)index;
    if (!dma_running)
        return;
    playing = next_block;
    position[0] = position[1] = 0;
    if (playing.frames != frame_samples && playing.frames != 0 && !size_logged) {
        size_logged = 1;
        SL_WARN(log_module, "a block of %u samples on frames of %u", (unsigned)playing.frames, (unsigned)frame_samples);
    }
    if (dma_callback != NULL)
        dma_callback();
}

/* Silence before the first block. */
static uint32_t fill(void* user, float* samples, uint32_t count) {
    const uint32_t channel = (uint32_t)(uintptr_t)user;
    uint32_t i;
    if (playing.samples == NULL || playing.frames == 0) {
        memset(samples, 0, count * sizeof *samples);
        return count;
    }
    for (i = 0; i < count; ++i) {
        samples[i] = (float)playing.samples[2 * position[channel] + channel] / 32768.0f;
        if (++position[channel] == playing.frames)
            position[channel] = 0;
    }
    return count;
}

static void destroy_voices(void) {
    int channel;
    for (channel = 0; channel < 2; ++channel) {
        if (voices[channel].id != 0)
            sl_voice_destroy(voices[channel]);
        voices[channel].id = 0;
    }
}

static sl_result create_voices(void) {
    int channel;
    for (channel = 0; channel < 2; ++channel) {
        sl_voice_source source = {SL_SIZE(sl_voice_source)};
        sl_voice_params params = {SL_SIZE(sl_voice_params)};
        sl_result result;
        source.format = SL_VOICE_FORMAT_FILL;
        source.fill = fill;
        source.fill_user = (void*)(uintptr_t)channel;
        params.pitch = 1.0f;
        params.interpolation = SL_VOICE_INTERPOLATION_NONE;
        params.volume.value = 1.0f;
        params.sends[channel == 0 ? SL_VOICE_SEND_MAIN_R : SL_VOICE_SEND_MAIN_L].value = 1.0f;
        voices[channel] = sl_voice_create();
        result = voices[channel].id == 0 ? SL_ERROR_OUT_OF_MEMORY : sl_voice_set_source(voices[channel], &source);
        if (result == SL_OK)
            result = sl_voice_set_params(voices[channel], &params);
        if (result == SL_OK)
            result = sl_voice_start(voices[channel]);
        if (result != SL_OK) {
            destroy_voices();
            return result;
        }
    }
    return SL_OK;
}

static sl_result start_audio(void) {
    sl_audio_desc desc = {SL_SIZE(sl_audio_desc)};
    sl_result result;
    desc.tier = SL_AUDIO_TIER_EXACT;
    desc.pacing = sl_os_is_started() ? SL_AUDIO_PACE_ALARM : SL_AUDIO_PACE_MANUAL;
    desc.console_rate = AI_RATE;
    desc.frame_samples = frame_samples;
    desc.frame_fn = frame;
    desc.frame_user = NULL;
    desc.sink = SL_AUDIO_SINK_DEVICE;
    if (sl_os_is_started() && sl_os_is_deterministic())
        desc.sink = SL_AUDIO_SINK_NULL;
    result = sl_audio_init(&desc);
    if (result != SL_OK && desc.sink == SL_AUDIO_SINK_DEVICE) {
        desc.sink = SL_AUDIO_SINK_NULL;
        result = sl_audio_init(&desc);
    }
    if (result != SL_OK)
        return result;
    result = create_voices();
    if (result != SL_OK) {
        sl_audio_shutdown();
        return result;
    }
    started_audio = 1;
    return SL_OK;
}

void AIInit(uint8_t* stack) { (void)stack; }

AIDCallback AIRegisterDMACallback(AIDCallback callback) {
    const int disabled = sl_os_irq_disable();
    const AIDCallback previous = dma_callback;
    dma_callback = callback;
    sl_os_irq_restore(disabled);
    return previous;
}

void AIInitDMA(uintptr_t start_addr, uint32_t length) {
    const int disabled = sl_os_irq_disable();
    next_block.samples = (const int16_t*)start_addr;
    next_block.frames = length / AI_FRAME_BYTES;
    sl_os_irq_restore(disabled);
}

void AIStartDMA(void) {
    dma_running = 1;
    if (!started_audio) {
        if (sl_audio_is_initialized()) {
            if (!not_ours_logged) {
                not_ours_logged = 1;
                SL_ERROR(log_module, "AIStartDMA: audio was started without the glue's frame callback, so the "
                                     "game's blocks never advance");
            }
        } else {
            sl_result result;
            frame_samples = next_block.frames != 0 ? next_block.frames : 160u;
            result = start_audio();
            if (result != SL_OK && !start_failed_logged) {
                start_failed_logged = 1;
                SL_ERROR(log_module, "AIStartDMA: audio did not start (%s)", sl_result_string(result));
            }
        }
    }
}

void AIStopDMA(void) { dma_running = 0; }

void AISetDSPSampleRate(uint32_t rate) { dsp_sample_rate = rate ? 1u : 0u; }

uint32_t AIGetDSPSampleRate(void) { return dsp_sample_rate; }

void sl_dsdk_ai_shutdown(void) {
    if (started_audio) {
        destroy_voices();
        sl_audio_shutdown();
    }
    started_audio = 0;
    dma_callback = NULL;
    dma_running = 0;
    dsp_sample_rate = 0;
    frame_samples = 0;
    memset(&next_block, 0, sizeof next_block);
    memset(&playing, 0, sizeof playing);
    position[0] = position[1] = 0;
    not_ours_logged = 0;
    size_logged = 0;
    start_failed_logged = 0;
}
