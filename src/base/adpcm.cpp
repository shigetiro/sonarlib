// SPDX-License-Identifier: GPL-3.0-or-later
// The ADPCM decoders. Adapted from Dolphin (https://github.com/dolphin-emu/dolphin, commit 613db73a,
// GPL-2.0-or-later, copyright 2008 Dolphin Emulator Project): the accelerator's ADPCM step from
// Source/Core/Core/DSP/DSPAccelerator.cpp, and the disc-stream decoder from Source/Core/Core/HW/StreamADPCM.cpp,
// which Dolphin adapted from in_cube by hcs and destop.
#include <sonar/adpcm.h>

#include <algorithm>

namespace {

int16_t saturate16(int32_t v) { return static_cast<int16_t>(std::clamp<int32_t>(v, INT16_MIN, INT16_MAX)); }

// One channel's sample from its 4-bit value and header; hist1 and hist2 keep 6 extra bits.
int16_t stream_sample(int32_t bits, int32_t header, int32_t& hist1, int32_t& hist2) {
    int32_t predicted = 0;
    switch (header >> 4) {
    case 1: predicted = hist1 * 0x3c; break;
    case 2: predicted = hist1 * 0x73 - hist2 * 0x34; break;
    case 3: predicted = hist1 * 0x62 - hist2 * 0x37; break;
    default: break;
    }
    predicted = std::clamp<int32_t>((predicted + 0x20) >> 6, -0x200000, 0x1fffff);
    // The nibble signed at the top of 16 bits, then shifted down: 4096 times its value, divided by 2 to the shift.
    const int32_t current = (static_cast<int16_t>(bits << 12) >> (header & 0xf)) * 64 + predicted;
    hist2 = hist1;
    hist1 = current;
    return saturate16(current >> 6);
}

} // namespace

uint32_t sl_adpcm_dsp_decode(const uint8_t* data, size_t size, const int16_t coefs[16], sl_adpcm_dsp_context* context,
                             uint32_t* nibble, int16_t* out, uint32_t count) {
    const uint64_t nibbles = uint64_t{size} * 2;
    uint32_t at = *nibble;
    uint32_t done = 0;
    sl_adpcm_dsp_context c = *context;
    while (done < count) {
        if (at % 16 < 2) {
            if (at / 2 >= size)
                break;
            c.pred_scale = data[at / 2 & ~size_t{7}];
            at = (at & ~15u) + 2;
        }
        if (at >= nibbles)
            break;
        const uint8_t byte = data[at / 2];
        int32_t value = (at & 1) ? byte & 0xf : byte >> 4;
        if (value >= 8)
            value -= 16;
        const int32_t predictor = (c.pred_scale >> 4) & 7;
        const int32_t c1 = coefs[predictor * 2];
        const int32_t c2 = coefs[predictor * 2 + 1];
        const int16_t sample =
            saturate16(value * (1 << (c.pred_scale & 0xf)) + ((0x400 + c1 * c.yn1 + c2 * c.yn2) >> 11));
        c.yn2 = c.yn1;
        c.yn1 = sample;
        out[done++] = sample;
        ++at;
    }
    *context = c;
    *nibble = at;
    return done;
}

void sl_adpcm_stream_decode_block(sl_adpcm_stream_context* context, const uint8_t block[SL_ADPCM_STREAM_BLOCK_BYTES],
                                  int16_t out[56]) {
    constexpr int first = SL_ADPCM_STREAM_BLOCK_BYTES - SL_ADPCM_STREAM_BLOCK_FRAMES;
    for (int i = 0; i < SL_ADPCM_STREAM_BLOCK_FRAMES; ++i) {
        const uint8_t byte = block[first + i];
        out[i * 2] = stream_sample(byte & 0xf, block[0], context->hist1[0], context->hist2[0]);
        out[i * 2 + 1] = stream_sample(byte >> 4, block[1], context->hist1[1], context->hist2[1]);
    }
}
