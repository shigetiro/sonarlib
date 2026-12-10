// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The public records MusyX's C interface shares with game code, in the kit's own types: checked against the game's
   MusyX headers at compile time by sonar/kit/newsyx/layout_check.h. Unlike kits/musyx, newsyx replaces the entire
   MusyX runtime (synthesizer, macro VM, streams, studios, effects and data tables), so no internal runtime or DSP
   layer structs cross the boundary—only the public MusyX API structs. */
#ifndef SONAR_KIT_NEWSYX_LAYOUTS_H
#define SONAR_KIT_NEWSYX_LAYOUTS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** MusyX's SND_FVECTOR. */
typedef struct sl_newsyx_fvector {
    float x;
    float y;
    float z;
} sl_newsyx_fvector;

/** MusyX's SND_FMATRIX. */
typedef struct sl_newsyx_fmatrix {
    float m[3][3];
    float t[3];
} sl_newsyx_fmatrix;

/** MusyX's SND_AUX_INFO: the buffers of an aux bus (reason 0) or four MIDI parameters (reason 1). */
typedef struct sl_newsyx_aux_info {
    union {
        struct {
            int32_t* left;
            int32_t* right;
            int32_t* surround;
        } buffer_update;
        struct {
            uint16_t para[4];
        } parameter_update;
    } data;
} sl_newsyx_aux_info;

/** MusyX's SND_AUX_CALLBACK. */
typedef void (*sl_newsyx_aux_callback)(uint8_t reason, sl_newsyx_aux_info* info, void* user);

/** MusyX's SND_STUDIO_INPUT. */
typedef struct sl_newsyx_studio_input {
    uint8_t vol;
    uint8_t vol_a;
    uint8_t vol_b;
    uint8_t src_studio;
} sl_newsyx_studio_input;

/** MusyX's SND_PARAMETER: a MIDI controller number and its 7-bit or 14-bit value. */
typedef struct sl_newsyx_parameter {
    uint8_t ctrl;
    union {
        uint8_t value7;
        uint16_t value14;
    } para_data;
} sl_newsyx_parameter;

/** MusyX's SND_PARAMETER_INFO: initial controllers applied by sndFXStartParaInfo. */
typedef struct sl_newsyx_parameter_info {
    uint8_t num_para;
    sl_newsyx_parameter* para_array;
} sl_newsyx_parameter_info;

/** MusyX's SND_ADPCMSTREAM_INFO: eight predictor coefficient pairs for an ADPCM stream. */
typedef struct sl_newsyx_adpcm_stream_info {
    int16_t coef_tab[8][2];
} sl_newsyx_adpcm_stream_info;

/** MusyX's SND_STREAM_UPDATE_CALLBACK. */
typedef uint32_t (*sl_newsyx_stream_update_callback)(void* buffer1, uint32_t len1, void* buffer2, uint32_t len2,
                                                     uint32_t user);

/** MusyX's SND_HOOKS: heap allocator callbacks passed to sndSetHooks. */
typedef struct sl_newsyx_hooks {
    void* (*malloc)(uint32_t size);
    void (*free)(void* ptr);
} sl_newsyx_hooks;

/** MusyX's SoundReverbDelay (SoundReverb.h). */
typedef struct sl_newsyx_reverb_delay {
    int32_t write_offset;
    int32_t read_offset;
    int32_t byte_length;
    float* samples;
    float last;
} sl_newsyx_reverb_delay;

/** MusyX's SoundReverb (SoundReverb.h), passed to sndAuxCallbackPrepareReverbHI and sndAuxCallbackReverbHI. */
typedef struct sl_newsyx_reverb_hi {
    sl_newsyx_reverb_delay all_pass[9];
    sl_newsyx_reverb_delay comb[9];
    float coloration;
    float feedback[9];
    float low_pass_last[3];
    float mix;
    float damping;
    int32_t pre_delay_frames;
    float cross_talk;
    float* pre_delay[3];
    float* pre_delay_current[3];
    uint8_t disabled;
    float parameter_coloration;
    float parameter_mix;
    float parameter_time;
    float parameter_damping;
    float parameter_pre_delay;
    float parameter_cross_talk;
} sl_newsyx_reverb_hi;

/** MusyX's _SND_CHORUS_SRCINFO (musyx.h). */
typedef struct sl_newsyx_chorus_src_info {
    int32_t* dest;
    int32_t* smp_base;
    int32_t* old;
    uint32_t pos_lo;
    uint32_t pos_hi;
    uint32_t pitch_lo;
    uint32_t pitch_hi;
    uint32_t trigger;
    uint32_t target;
} sl_newsyx_chorus_src_info;

/** MusyX's _SND_CHORUS_WORK (musyx.h). */
typedef struct sl_newsyx_chorus_work {
    int32_t* last_left[3];
    int32_t* last_right[3];
    int32_t* last_sur[3];
    uint8_t current_last;
    int32_t old_left[4];
    int32_t old_right[4];
    int32_t old_sur[4];
    uint32_t current_pos_lo;
    uint32_t current_pos_hi;
    int32_t pitch_offset;
    uint32_t pitch_offset_period_count;
    uint32_t pitch_offset_period;
    sl_newsyx_chorus_src_info src;
} sl_newsyx_chorus_work;

/** MusyX's SND_AUX_CHORUS (musyx.h), passed to sndAuxCallbackPrepareChorus and sndAuxCallbackChorus. */
typedef struct sl_newsyx_aux_chorus {
    sl_newsyx_chorus_work work;
    uint32_t base_delay;
    uint32_t variation;
    uint32_t period;
} sl_newsyx_aux_chorus;

SL_EXTERN_C_END

#endif
