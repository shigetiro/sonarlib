// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   JAudio2 DSP microcode renderer for Nintendo GameCube/Wii games (Twilight Princess, Super Mario Galaxy, etc.),
   part of sonar::kit_jaudio.

   Renders JASDsp::TChannel blocks (identical 0x180-byte layout to sl_jaudio_dsp_voice) from ARAM into 80-sample
   subframes (SL_JAUDIO_DSP_FRAME_SAMPLES) supporting:
   - AFC (5-byte LQ and 9-byte HQ), PCM8, big-endian PCM16, and oscillator wave sources from ARAM;
   - 4-tap polyphase resampling, low-pass filter, biquad IIR filter, and 8-tap FIR filter;
   - Both 6-bus manual mixing (with Twilight Princess's SEND_TABLE bus addresses) and JAudio2 AutoMixer stereo/surround
     panning (mAutoMixerBeenSet / use_dolby_volume);
   - Up to 4 stereo FX lines (reverb/delay taps) mixed back into the master output.

   Registers itself with <sonar/kit.h> as "jaudio2" when desc->register_kit is nonzero. */
#ifndef SONAR_KIT_JAUDIO_JAUDIO2_H
#define SONAR_KIT_JAUDIO_JAUDIO2_H

#include <sonar/config.h>
#include <sonar/kit/jaudio/dsp.h>
#include <sonar/result.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

/** Maximum FX lines supported by JAudio2 (JASDsp::FX_BUF[4]). */
#define SL_JAUDIO2_MAX_FX_LINES 4u

/** Startup descriptor for sl_jaudio2_init. */
typedef struct sl_jaudio2_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio2_desc); /**< in C: SL_SIZE(sl_jaudio2_desc) */
    const uint8_t* aram;                                /**< ARAM byte buffer from sl_dolphin_sdk_get_aram */
    uint32_t aram_size;                                 /**< ARAM byte size (> 0) */
    int32_t register_kit;                               /**< nonzero: register "jaudio2" with sl_kit_register */
} sl_jaudio2_desc;

/** Table setup mirroring JAudio2's DsetupTable. */
typedef struct sl_jaudio2_setup {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio2_setup); /**< in C: SL_SIZE(sl_jaudio2_setup) */
    sl_jaudio_dsp_voice* voices;                         /**< JASDsp::CH_BUF (64 channels) */
    uint32_t voice_count;                                /**< number of channels (typically 64) */
    const int16_t* resample_coeffs;                      /**< 256 16-bit taps (unpacked from DSPRES_FILTER) */
    const int16_t* afc_coeffs;                           /**< 32 16-bit pairs (unpacked from DSPADPCM_FILTER) */
    const int16_t* patterns; /**< optional 256-sample oscillator patterns; NULL = built-in */
} sl_jaudio2_setup;

/** Configuration for one JAudio2 FX line (reverb/delay). */
typedef struct sl_jaudio2_fx_config {
    int32_t enabled;        /**< nonzero: enable this FX line */
    uint16_t delay_samples; /**< delay buffer length in samples */
    int16_t send_gain;      /**< 1.15 feedback/return gain */
    int16_t wet_gain;       /**< 1.15 wet mix gain */
} sl_jaudio2_fx_config;

/** Starts the JAudio2 DSP renderer. */
SL_API sl_result sl_jaudio2_init(const sl_jaudio2_desc* desc);
/** Stops the JAudio2 DSP renderer and unregisters the kit if registered. */
SL_API void sl_jaudio2_shutdown(void);

/** Configures the channel buffer and filter tables (DsetupTable). */
SL_API sl_result sl_jaudio2_set_up(const sl_jaudio2_setup* setup);

/** Sets the global DSP output mixer level in 4.12 fixed point (DsetMixerLevel: 4096.0f * level; default 0x4000). */
SL_API void sl_jaudio2_set_mixer_level(uint16_t level_4_12);

/** Configures one FX line [0..3] (JASDsp::setFXLine). */
SL_API sl_result sl_jaudio2_set_fx_line(uint32_t index, const sl_jaudio2_fx_config* config);

/** Renders one 80-sample subframe into separate left and right int16 buffers. */
SL_API void sl_jaudio2_render_frame(int16_t left[SL_JAUDIO_DSP_FRAME_SAMPLES],
                                    int16_t right[SL_JAUDIO_DSP_FRAME_SAMPLES]);

/** Convenience: renders subframes * 80 stereo frames interleaved (L, R, L, R...) into out_interleaved.
    When big_endian_out is nonzero, writes big-endian int16 samples matching GC AI DMA buffers directly. */
SL_API void sl_jaudio2_render_interleaved(int16_t* out_interleaved, uint32_t subframes, int big_endian_out);

SL_EXTERN_C_END

#endif
