// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The console's ADPCM decoders, shared by voices, the importer and format modules. */
#ifndef SONAR_ADPCM_H
#define SONAR_ADPCM_H

#include <sonar/config.h>

#include <stddef.h>

SL_EXTERN_C_BEGIN

/* ---- DSP-ADPCM ---- */

/** The bytes in a DSP-ADPCM frame. A sound is a run of these frames, each a header byte, the predictor in bits 4 to 6
    and the scale in bits 0 to 3, then 14 four-bit samples, the high nibble of each byte first. */
#define SL_ADPCM_DSP_FRAME_BYTES 8
#define SL_ADPCM_DSP_FRAME_SAMPLES 14 /**< the samples in a DSP-ADPCM frame */

/** What the decoder carries from one sample to the next, as the accelerator's registers held it. A voice's loop
    context is one of these, restored at the loop start. */
typedef struct sl_adpcm_dsp_context {
    uint16_t pred_scale; /**< the header of the frame being decoded */
    int16_t yn1;         /**< the last sample decoded */
    int16_t yn2;         /**< the one before it */
} sl_adpcm_dsp_context;

/** The nibble address of sample `index`, counting samples from the first frame's first. Nibble addresses count as
    the DSP's accelerator counts them, from 0 at the first byte's high nibble: frame f's header is nibbles 16f and
    16f + 1, and its samples are nibbles 16f + 2 to 16f + 15. Any thread. */
static inline uint32_t sl_adpcm_dsp_nibble(uint32_t index) {
    return index / SL_ADPCM_DSP_FRAME_SAMPLES * 16 + index % SL_ADPCM_DSP_FRAME_SAMPLES + 2;
}

/** The index of the sample at nibble address `nibble`; a header's nibbles give the index of their frame's first
    sample. Any thread. */
static inline uint32_t sl_adpcm_dsp_index(uint32_t nibble) {
    return nibble / 16 * SL_ADPCM_DSP_FRAME_SAMPLES + (nibble % 16 < 2 ? 0 : nibble % 16 - 2);
}

/** Decodes up to `count` samples into `out`, from nibble address *nibble of the `size` bytes at `data`, the way the
    accelerator does. Each sample is the nibble, signed, times 2 to the scale, plus (1024 + c1 * yn1 + c2 * yn2) >> 11
    with c1 and c2 the predictor's pair, saturated to 16 bits. Reaching a frame's header loads it into
    context->pred_scale and skips it; so does starting on one. Updates *context and leaves *nibble at the next
    sample's address. `coefs` is the coefficient table, the 8 predictors' pairs (c1, c2) in host order, and `out`
    holds `count` samples. Stops early at the end of the data; returns the number of samples decoded, fewer than
    `count` only there. Any thread. */
SL_API uint32_t sl_adpcm_dsp_decode(const uint8_t* data, size_t size, const int16_t coefs[16],
                                    sl_adpcm_dsp_context* context, uint32_t* nibble, int16_t* out, uint32_t count);

/* ---- Disc-stream ADPCM ---- */

/** The bytes in a disc-stream ADPCM block. Disc-stream ADPCM is the format of CD-quality music streamed from the
    disc: 32-byte blocks of 28 stereo frames. Byte 0 is the left channel's header and byte 1 the right's, each a
    filter in bits 4 to 7 and a shift in bits 0 to 3; bytes 2 and 3 repeat them. Filters 1 to 3 predict from the last
    two values, and any other filter predicts nothing, as Dolphin decodes it. Each of bytes 4 to 31 holds a frame, the
    left sample in its low nibble and the right in its high. */
#define SL_ADPCM_STREAM_BLOCK_BYTES 32
#define SL_ADPCM_STREAM_BLOCK_FRAMES 28 /**< the stereo frames in a block, 56 samples */

/** Each channel's last two values, kept at 6 more bits of precision than the samples. Zero to start a stream. */
typedef struct sl_adpcm_stream_context {
    int32_t hist1[2]; /**< the last value, left then right */
    int32_t hist2[2]; /**< the one before it, left then right */
} sl_adpcm_stream_context;

/** Decodes one block into 28 frames, 56 samples, left then right in each. `context` holds what the stream's
    previous block left and is updated for its next. Any thread. */
SL_API void sl_adpcm_stream_decode_block(sl_adpcm_stream_context* context,
                                         const uint8_t block[SL_ADPCM_STREAM_BLOCK_BYTES], int16_t out[56]);

SL_EXTERN_C_END

#endif
