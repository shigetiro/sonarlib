// SPDX-License-Identifier: GPL-3.0-or-later
/* The console's ADPCM decoders, shared by voices, the importer and format modules. */
#ifndef SONAR_BASE_ADPCM_H
#define SONAR_BASE_ADPCM_H

#include <sonar/base/config.h>

#include <stddef.h>

SL_EXTERN_C_BEGIN

/* ---- DSP-ADPCM ----

   A sample is a run of 8-byte frames. Each frame is a header byte, the predictor in bits 4 to 6 and the scale in bits
   0 to 3, then 14 four-bit samples, the high nibble of each byte first. Positions are nibble addresses as the DSP's
   accelerator counts them, from 0 at the first byte's high nibble: frame f's header is nibbles 16f and 16f + 1, and
   its samples are nibbles 16f + 2 to 16f + 15. The coefficient table holds the 8 predictors' pairs, in host order. */

#define SL_DSP_ADPCM_FRAME_BYTES 8
#define SL_DSP_ADPCM_FRAME_SAMPLES 14

/* What the decoder carries from one sample to the next, as the accelerator's registers held it. A voice's loop
   context is one of these, restored at the loop start. */
typedef struct sl_dsp_adpcm_context {
    uint16_t pred_scale; /* the header of the frame being decoded */
    int16_t yn1;         /* the last sample decoded */
    int16_t yn2;         /* the one before it */
} sl_dsp_adpcm_context;

/* The nibble address of sample `index`, counting samples from the first frame's first. */
static inline uint32_t sl_dsp_adpcm_nibble(uint32_t index) {
    return index / SL_DSP_ADPCM_FRAME_SAMPLES * 16 + index % SL_DSP_ADPCM_FRAME_SAMPLES + 2;
}

/* The index of the sample at nibble address `nibble`; a header's nibbles give the index of their frame's first
   sample. */
static inline uint32_t sl_dsp_adpcm_index(uint32_t nibble) {
    return nibble / 16 * SL_DSP_ADPCM_FRAME_SAMPLES + (nibble % 16 < 2 ? 0 : nibble % 16 - 2);
}

/* Decodes up to `count` samples into `out`, from nibble address *nibble of the `size` bytes at `data`, the way the
   accelerator does. Each sample is the nibble, signed, times 2 to the scale, plus (1024 + c1 * yn1 + c2 * yn2) >> 11
   with c1 and c2 the predictor's pair, saturated to 16 bits. Reaching a frame's header loads it into
   context->pred_scale and skips it; so does starting on one. Updates *context and leaves *nibble at the next
   sample's address. Stops early at the end of the data; returns the number of samples decoded. Any thread. */
SL_API uint32_t sl_dsp_adpcm_decode(const uint8_t* data, size_t size, const int16_t coefs[16],
                                    sl_dsp_adpcm_context* context, uint32_t* nibble, int16_t* out, uint32_t count);

/* ---- Disc-stream ADPCM ----

   The format of CD-quality music streamed from the disc: 32-byte blocks of 28 stereo frames. Byte 0 is the left
   channel's header and byte 1 the right's, each a filter in bits 4 and 5 and a shift in bits 0 to 3; bytes 2 and 3
   repeat them. Each of bytes 4 to 31 holds a frame, the left sample in its low nibble and the right in its high. */

#define SL_STREAM_ADPCM_BLOCK_BYTES 32
#define SL_STREAM_ADPCM_BLOCK_FRAMES 28

/* Each channel's last two values, kept at 6 more bits of precision than the samples. Zero to start a stream. */
typedef struct sl_stream_adpcm_context {
    int32_t hist1[2]; /* left, right */
    int32_t hist2[2];
} sl_stream_adpcm_context;

/* Decodes one block into 28 frames, 56 samples, left then right in each. Any thread. */
SL_API void sl_stream_adpcm_decode_block(sl_stream_adpcm_context* context,
                                         const uint8_t block[SL_STREAM_ADPCM_BLOCK_BYTES], int16_t out[56]);

SL_EXTERN_C_END

#endif
