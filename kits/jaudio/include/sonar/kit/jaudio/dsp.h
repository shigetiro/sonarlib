// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The DSP microcode of JAudio's jaudio_NES, rendered on the host. The game keeps its DSP channel interface: it writes
   a parameter block per channel and sends the microcode a frame at a time, and the port's DSP glue calls this kit
   where the microcode rendered. Each call renders one 80-sample frame of the channels into a left and a right buffer,
   which the game mixes and plays as it did; on the port that is the stream voice its audio interface plays.

   The microcode is the light version of the one Dolphin identifies by CRC 0x4BE6A5CB: no Dolby mixing, six mixing
   destinations, and target volumes that each frame ramps to. The kit renders what Dolphin's renderer does for it:
   samples from ARAM as AFC (5 and 9 bytes per 16 samples), PCM8 and PCM16, and the oscillators, resampled through the
   coefficient table the game gives, then the low-pass and biquad filters, the volume ramps to the destinations, and
   the frame's output volume. The effect blocks, the variable FIR filter and samples from main memory are not
   rendered, as Dolphin does not render them for this microcode.

   One thread calls the kit at a time: the one that sends the DSP its mail. */
#ifndef SONAR_KIT_JAUDIO_DSP_H
#define SONAR_KIT_JAUDIO_DSP_H

#include <sonar/config.h>
#include <sonar/result.h>

#include <stdint.h>

SL_EXTERN_C_BEGIN

#define SL_JAUDIO_DSP_FRAME_SAMPLES 80u /**< the samples of one frame, in each of the left and right buffers */

/** @name Output buses */
/** @{ */
/** The destinations a channel mixes to, by the address of the microcode's buffer: the two the frame's output is.
    The microcode's other buffers (0x0B00, 0x09A0, 0x0C00, 0x0C50, 0x0CA0, 0x0DC0, 0x0E20, 0x0E80, 0x0EE0, 0x0F40,
    0x0FA0) take a channel's volume ramp but are never heard; any other address, and 0, is skipped. */
#define SL_JAUDIO_DSP_BUS_LEFT 0x0D00u
#define SL_JAUDIO_DSP_BUS_RIGHT 0x0D60u
/** @} */

/** Where a channel's samples come from (sl_jaudio_dsp_voice.source). Any other value renders silence. */
typedef enum sl_jaudio_dsp_source {
    SL_JAUDIO_DSP_SOURCE_SQUARE = 0,          /**< a square wave at half scale, its frequency the ratio's */
    SL_JAUDIO_DSP_SOURCE_SAW = 1,             /**< a saw wave at full scale */
    SL_JAUDIO_DSP_SOURCE_SQUARE_25 = 3,       /**< the square wave with a quarter duty cycle */
    SL_JAUDIO_DSP_SOURCE_PATTERN_1 = 4,       /**< the constant patterns setup gives, each 64 samples */
    SL_JAUDIO_DSP_SOURCE_AFC_LQ = 5,          /**< AFC from ARAM, 16 samples in 5 bytes */
    SL_JAUDIO_DSP_SOURCE_PATTERN_0 = 7,       /**< pattern 0 */
    SL_JAUDIO_DSP_SOURCE_PCM8 = 8,            /**< PCM8 from ARAM */
    SL_JAUDIO_DSP_SOURCE_AFC_HQ = 9,          /**< AFC from ARAM, 16 samples in 9 bytes */
    SL_JAUDIO_DSP_SOURCE_PATTERN_0_STEP = 10, /**< pattern 0, its step moved by the 0x0CA0 buffer */
    SL_JAUDIO_DSP_SOURCE_PATTERN_2 = 11,      /**< patterns 2 and 3 change every frame */
    SL_JAUDIO_DSP_SOURCE_PATTERN_3 = 12,      /**< pattern 3 */
    SL_JAUDIO_DSP_SOURCE_PCM16 = 16           /**< big-endian PCM16 from ARAM */
} sl_jaudio_dsp_source;

/** One of a channel's mixing destinations. */
typedef struct sl_jaudio_dsp_mix {
    uint16_t bus;           /**< SL_JAUDIO_DSP_BUS_* or another of the microcode's buffers; 0 for none */
    int16_t target_volume;  /**< the volume the frame ramps to, 1.15; while end_requested, half the current one */
    int16_t current_volume; /**< ramped to the target over a frame, 1.15 */
    uint16_t reserved;      /**< not read */
} sl_jaudio_dsp_mix;

/** A channel's parameter block, 0x180 bytes, as the game declares it and its compiler lays it out on the host: each
    field in host byte order, a 32-bit field one value. The kit reads the whole block and writes back the first 0x100
    bytes, as the microcode did; the rest is the game's to set. Positions and lengths count samples, and addresses
    are offsets into ARAM. */
typedef struct sl_jaudio_dsp_voice {
    uint16_t enabled;             /**< 0x000: rendered when set and done is not */
    uint16_t done;                /**< 0x002: set by the kit when the samples end or an end ramp reaches silence */
    uint16_t resampling_ratio;    /**< 0x004: source samples per output sample, 4.12 */
    uint16_t reserved_006;        /**< 0x006 */
    uint16_t reset;               /**< 0x008: start over from the base address; the kit clears it */
    uint16_t end_reached;         /**< 0x00A */
    uint16_t use_constant_sample; /**< 0x00C: play constant_sample in place of the source */
    uint16_t samples_to_keep;     /**< 0x00E */
    sl_jaudio_dsp_mix mix[6];     /**< 0x010 */
    uint16_t reserved_040[8];     /**< 0x040 */
    uint16_t dolby_position;      /**< 0x050: the Dolby fields, which the light microcode has no table for */
    int16_t dolby_reverb;         /**< 0x052 */
    int16_t dolby_volume_current; /**< 0x054 */
    int16_t dolby_volume_target;  /**< 0x056 */
    uint16_t use_dolby_volume;    /**< 0x058 */
    uint16_t reserved_05a[3];     /**< 0x05A */
    uint16_t position_frac;       /**< 0x060: the fraction of the next source sample, 0.12 */
    uint16_t reserved_062;        /**< 0x062 */
    uint16_t afc_decoded_left;    /**< 0x064: decoded AFC samples in afc_samples not yet played */
    int16_t constant_sample;      /**< 0x066: the last sample rendered, after each frame */
    uint32_t position;            /**< 0x068: the PCM sources' position */
    uint16_t samples_before_loop; /**< 0x06C */
    uint16_t reserved_06e;        /**< 0x06E */
    uint32_t aram_address;        /**< 0x070: where the next source bytes are */
    uint32_t remaining;           /**< 0x074: source samples left before the end or the loop */
    int16_t resample_history[4];  /**< 0x078: the last four source samples */
    int16_t fir_history[20];      /**< 0x080 */
    int16_t biquad_history[4];    /**< 0x0A8: x[n-1], x[n-2], y[n-1], y[n-2] */
    int16_t afc_samples[16];      /**< 0x0B0: the last AFC block decoded; its last two are the decoder's history */
    int16_t low_pass_history[2];  /**< 0x0D0: y[n-1], x[n-1] */
    uint16_t reserved_0d4[22];    /**< 0x0D4 */
    uint16_t source;              /**< 0x100: sl_jaudio_dsp_source */
    uint16_t looping;             /**< 0x102 */
    int16_t loop_yn1;             /**< 0x104: the AFC decoder's history at the loop start */
    int16_t loop_yn2;             /**< 0x106 */
    uint16_t filter_mode;         /**< 0x108: bit 5 the biquad filter, bits 0-4 the FIR filter's size */
    uint16_t end_requested;       /**< 0x10A: ramp to silence, then set done */
    uint32_t reserved_10c;        /**< 0x10C */
    uint32_t loop_position;       /**< 0x110: the loop start, in samples from the base address */
    uint32_t end_position;        /**< 0x114: the samples before the end, or before the loop start's return */
    uint32_t base_address;        /**< 0x118 */
    uint32_t reserved_11c;        /**< 0x11C */
    int16_t fir_coeffs[20];       /**< 0x120 */
    int16_t biquad_coeffs[4];     /**< 0x148: b1, b2, a1, a2, 1.15 */
    uint16_t low_pass_coeff;      /**< 0x150: 0 for none */
    uint16_t reserved_152[23];    /**< 0x152 */
} sl_jaudio_dsp_voice;

/** How sl_jaudio_dsp_init starts the renderer. */
typedef struct sl_jaudio_dsp_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_dsp_desc); /**< in C: SL_SIZE(sl_jaudio_dsp_desc) */
    /** The console's audio RAM as the port holds it, read in place until shutdown. Samples outside it read as
        silence. */
    const uint8_t* aram;
    uint32_t aram_size; /**< the ARAM's size in bytes; not 0 */
} sl_jaudio_dsp_desc;

/** Starts the renderer, with no channels and silent buffers. SL_ERROR_ALREADY_INITIALIZED while started, else
    SL_ERROR_INVALID_ARGUMENT for a NULL desc, a NULL aram or an aram_size of 0. The thread that sends the DSP its
    mail. */
SL_API sl_result sl_jaudio_dsp_init(const sl_jaudio_dsp_desc* desc);
/** Stops it, dropping the setup. Nothing happens while stopped. The thread that sends the DSP its mail. */
SL_API void sl_jaudio_dsp_shutdown(void);

/** The microcode's setup command: the game's channel blocks, and its tables as 16-bit values in the order the
    microcode read them, which a port unpacks from the game's words. The blocks stay the game's and are read at each
    frame; the tables are copied. */
typedef struct sl_jaudio_dsp_setup {
    uint32_t struct_size SL_SIZE_INIT(sl_jaudio_dsp_setup); /**< in C: SL_SIZE(sl_jaudio_dsp_setup) */
    sl_jaudio_dsp_voice* voices;    /**< the game's channel blocks; NULL only with voice_count 0 */
    uint32_t voice_count;           /**< how many blocks voices holds */
    const int16_t* resample_coeffs; /**< 256: 64 sets of 4 taps, by the fraction's top 6 bits */
    const int16_t* patterns;        /**< 256: the constant patterns 0 to 3 */
    const int16_t* afc_coeffs;      /**< 32: 16 pairs */
} sl_jaudio_dsp_setup;

/** Takes the setup, replacing any earlier one. Fails with SL_ERROR_NOT_INITIALIZED before sl_jaudio_dsp_init, and
    with SL_ERROR_INVALID_ARGUMENT for a NULL setup, a table missing, or channels without blocks. The thread that sends
    the DSP its mail. */
SL_API sl_result sl_jaudio_dsp_set_up(const sl_jaudio_dsp_setup* setup);

/** Renders one frame of every channel: SL_JAUDIO_DSP_FRAME_SAMPLES samples into left and right, scaled by
    output_volume (4.12). Neither buffer may be NULL. Silence before init, and before a setup with blocks. The thread
    that sends the DSP its mail. */
SL_API void sl_jaudio_dsp_render(int16_t* left, int16_t* right, uint16_t output_volume);

SL_EXTERN_C_END

#endif
