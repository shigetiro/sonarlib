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
    float x; /**< X coordinate */
    float y; /**< Y coordinate */
    float z; /**< Z coordinate */
} sl_newsyx_fvector;

/** MusyX's SND_FMATRIX. */
typedef struct sl_newsyx_fmatrix {
    float m[3][3]; /**< 3x3 rotation/scale rows */
    float t[3];    /**< translation vector */
} sl_newsyx_fmatrix;

/** MusyX's SND_AUX_INFO: the buffers of an aux bus (reason 0) or four MIDI parameters (reason 1). */
typedef struct sl_newsyx_aux_info {
    /** Payload selected by the aux callback reason. */
    union {
        /** Buffer pointers supplied for reason 0 (buffer update). */
        struct {
            int32_t* left;     /**< left channel PCM buffer */
            int32_t* right;    /**< right channel PCM buffer */
            int32_t* surround; /**< surround channel PCM buffer */
        } buffer_update;       /**< buffer update payload (reason 0) */
        /** MIDI parameter values supplied for reason 1 (parameter update). */
        struct {
            uint16_t para[4]; /**< up to four 16-bit parameter values */
        } parameter_update;   /**< parameter update payload (reason 1) */
    } data;                   /**< reason-selected payload union */
} sl_newsyx_aux_info;

/** MusyX's SND_AUX_CALLBACK. */
typedef void (*sl_newsyx_aux_callback)(uint8_t reason, sl_newsyx_aux_info* info, void* user);

/** MusyX's SND_STUDIO_INPUT. */
typedef struct sl_newsyx_studio_input {
    uint8_t vol;        /**< main studio input volume */
    uint8_t vol_a;      /**< aux A send volume */
    uint8_t vol_b;      /**< aux B send volume */
    uint8_t src_studio; /**< source studio index */
} sl_newsyx_studio_input;

/** MusyX's SND_PARAMETER: a MIDI controller number and its 7-bit or 14-bit value. */
typedef struct sl_newsyx_parameter {
    uint8_t ctrl; /**< MIDI controller number */
    /** Controller value payload. */
    union {
        uint8_t value7;   /**< 7-bit controller value */
        uint16_t value14; /**< 14-bit controller value */
    } para_data;          /**< controller value union */
} sl_newsyx_parameter;

/** MusyX's SND_PARAMETER_INFO: initial controllers applied by sndFXStartParaInfo. */
typedef struct sl_newsyx_parameter_info {
    uint8_t num_para;                /**< number of entries in para_array */
    sl_newsyx_parameter* para_array; /**< array of initial parameter entries */
} sl_newsyx_parameter_info;

/** MusyX's SND_ADPCMSTREAM_INFO: eight predictor coefficient pairs for an ADPCM stream. */
typedef struct sl_newsyx_adpcm_stream_info {
    int16_t coef_tab[8][2]; /**< GC-ADPCM predictor coefficient pairs */
} sl_newsyx_adpcm_stream_info;

/** MusyX's SND_STREAM_UPDATE_CALLBACK. */
typedef uint32_t (*sl_newsyx_stream_update_callback)(void* buffer1, uint32_t len1, void* buffer2, uint32_t len2,
                                                     uint32_t user);

/** MusyX's SND_HOOKS: heap allocator callbacks passed to sndSetHooks. */
typedef struct sl_newsyx_hooks {
    void* (*malloc)(uint32_t size); /**< game allocator callback */
    void (*free)(void* ptr);        /**< game deallocator callback */
} sl_newsyx_hooks;

/** MusyX's SoundReverbDelay (SoundReverb.h). */
typedef struct sl_newsyx_reverb_delay {
    int32_t write_offset; /**< ring-buffer write offset */
    int32_t read_offset;  /**< ring-buffer read offset */
    int32_t byte_length;  /**< ring-buffer length in bytes */
    float* samples;       /**< delay line sample buffer */
    float last;           /**< last output sample */
} sl_newsyx_reverb_delay;

/** MusyX's SoundReverb (SoundReverb.h), passed to sndAuxCallbackPrepareReverbHI and sndAuxCallbackReverbHI. */
typedef struct sl_newsyx_reverb_hi {
    sl_newsyx_reverb_delay all_pass[9]; /**< all-pass filter delay lines */
    sl_newsyx_reverb_delay comb[9];     /**< comb filter delay lines */
    float coloration;                   /**< coloration coefficient */
    float feedback[9];                  /**< comb filter feedback gains */
    float low_pass_last[3];             /**< low-pass filter history per channel */
    float mix;                          /**< wet/dry mix level */
    float damping;                      /**< high-frequency damping factor */
    int32_t pre_delay_frames;           /**< pre-delay length in frames */
    float cross_talk;                   /**< inter-channel cross-talk gain */
    float* pre_delay[3];                /**< pre-delay ring buffers per channel */
    float* pre_delay_current[3];        /**< current pre-delay cursors per channel */
    uint8_t disabled;                   /**< non-zero when reverb processing is bypassed */
    float parameter_coloration;         /**< public coloration parameter */
    float parameter_mix;                /**< public mix parameter */
    float parameter_time;               /**< public decay time parameter */
    float parameter_damping;            /**< public damping parameter */
    float parameter_pre_delay;          /**< public pre-delay parameter */
    float parameter_cross_talk;         /**< public cross-talk parameter */
} sl_newsyx_reverb_hi;

/** MusyX's _SND_CHORUS_SRCINFO (musyx.h). */
typedef struct sl_newsyx_chorus_src_info {
    int32_t* dest;     /**< destination buffer pointer */
    int32_t* smp_base; /**< source sample buffer base */
    int32_t* old;      /**< previous history samples */
    uint32_t pos_lo;   /**< fractional sample cursor */
    uint32_t pos_hi;   /**< integer sample cursor */
    uint32_t pitch_lo; /**< fractional pitch step */
    uint32_t pitch_hi; /**< integer pitch step */
    uint32_t trigger;  /**< trigger flag */
    uint32_t target;   /**< target step */
} sl_newsyx_chorus_src_info;

/** MusyX's _SND_CHORUS_WORK (musyx.h). */
typedef struct sl_newsyx_chorus_work {
    int32_t* last_left[3];              /**< left channel delay buffers */
    int32_t* last_right[3];             /**< right channel delay buffers */
    int32_t* last_sur[3];               /**< surround channel delay buffers */
    uint8_t current_last;               /**< active delay buffer index */
    int32_t old_left[4];                /**< left channel resampler history */
    int32_t old_right[4];               /**< right channel resampler history */
    int32_t old_sur[4];                 /**< surround channel resampler history */
    uint32_t current_pos_lo;            /**< fractional LFO position */
    uint32_t current_pos_hi;            /**< integer LFO position */
    int32_t pitch_offset;               /**< current pitch modulation offset */
    uint32_t pitch_offset_period_count; /**< remaining samples in current modulation half-period */
    uint32_t pitch_offset_period;       /**< modulation period length */
    sl_newsyx_chorus_src_info src;      /**< embedded chorus resampler state */
} sl_newsyx_chorus_work;

/** MusyX's SND_AUX_CHORUS (musyx.h), passed to sndAuxCallbackPrepareChorus and sndAuxCallbackChorus. */
typedef struct sl_newsyx_aux_chorus {
    sl_newsyx_chorus_work work; /**< internal chorus work state */
    uint32_t base_delay;        /**< base chorus delay in milliseconds */
    uint32_t variation;         /**< delay modulation depth in milliseconds */
    uint32_t period;            /**< modulation period in milliseconds */
} sl_newsyx_aux_chorus;

SL_EXTERN_C_END

#endif
