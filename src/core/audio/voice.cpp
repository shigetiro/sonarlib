// A voice's frame, after the console's DSP as Dolphin models it (https://github.com/dolphin-emu/dolphin, commit
// 613db73a, GPL-2.0-or-later, copyright 2008 Dolphin Emulator Project): the accelerator's reads and loop from
// Source/Core/Core/DSP/DSPAccelerator.cpp and Source/Core/Core/HW/DSPHLE/UCodes/AXVoice.h, and the resampling,
// envelope, low-pass and sends from AXVoice.h. The console worked in 16-bit integers; this works in floats with
// the same clamps.
#include "audio/voice.hpp"

#include <cmath>

namespace sonar::audio {
namespace {

// Units in the source's data: nibbles, samples or bytes.
uint64_t source_units(const sl_voice_source& source) {
    switch (raw(source.format)) {
    case SL_SAMPLE_DSP_ADPCM: return uint64_t{source.size} * 2;
    case SL_SAMPLE_PCM16_BE:
    case SL_SAMPLE_PCM16_LE: return source.size / 2;
    case SL_SAMPLE_PCM8: return source.size;
    default: return 0;
    }
}

// Reads the sample at the voice's address and moves past it, as the accelerator did: past a frame's last nibble it
// loads the next header, and past `end` it loops or, without a loop, stops the voice and `reads_stopped` until the
// frame ends.
float read_sample(VoiceMix& voice, bool& reads_stopped) {
    if (reads_stopped)
        return 0.0f;
    const sl_voice_source& source = voice.source;
    const auto* data = static_cast<const uint8_t*>(source.data);
    uint32_t read = voice.current;
    float sample = 0.0f;
    switch (raw(source.format)) {
    case SL_SAMPLE_DSP_ADPCM: {
        int16_t value = 0;
        uint32_t at = voice.current;
        if (sl_dsp_adpcm_decode(data, source.size, source.coefs, &voice.adpcm, &at, &value, 1) != 1) {
            // Only a source changed under a running voice can get here: check_source keeps `end` in the data.
            reads_stopped = true;
            voice.running = false;
            return 0.0f;
        }
        read = at - 1;
        if (at % 16 == 0 && at / 2 < source.size) {
            voice.adpcm.pred_scale = data[at / 2];
            at += 2;
        }
        voice.current = at;
        sample = static_cast<float>(value) / 32768.0f;
        break;
    }
    case SL_SAMPLE_PCM16_BE: {
        const uint8_t* p = data + size_t{read} * 2;
        sample = static_cast<float>(static_cast<int16_t>((p[0] << 8) | p[1])) / 32768.0f;
        voice.current = read + 1;
        break;
    }
    case SL_SAMPLE_PCM16_LE: {
        const uint8_t* p = data + size_t{read} * 2;
        sample = static_cast<float>(static_cast<int16_t>(p[0] | (p[1] << 8))) / 32768.0f;
        voice.current = read + 1;
        break;
    }
    case SL_SAMPLE_PCM8:
        sample = static_cast<float>(static_cast<int8_t>(data[read])) / 128.0f;
        voice.current = read + 1;
        break;
    default: break;
    }
    if (read == source.end) {
        voice.current = source.loop;
        if (source.looping) {
            voice.adpcm.pred_scale = source.loop_adpcm.pred_scale;
            if (source.stream) {
                ++voice.loops;
            } else {
                voice.adpcm.yn1 = source.loop_adpcm.yn1;
                voice.adpcm.yn2 = source.loop_adpcm.yn2;
            }
        } else {
            voice.running = false;
            reads_stopped = true;
        }
    }
    return sample;
}

void push_history(VoiceMix& voice, float sample) {
    voice.history[0] = voice.history[1];
    voice.history[1] = voice.history[2];
    voice.history[2] = voice.history[3];
    voice.history[3] = sample;
}

} // namespace

sl_result check_source(const sl_voice_source& source) {
    const uint64_t units = source_units(source);
    if (!source.data || units == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (source.end >= units || source.current > source.end || source.loop > source.end)
        return SL_ERROR_INVALID_ARGUMENT;
    // The accelerator treats an end on a frame header as a special case of its own, which no encoder writes.
    if (raw(source.format) == SL_SAMPLE_DSP_ADPCM && source.end % 16 < 2)
        return SL_ERROR_INVALID_ARGUMENT;
    return SL_OK;
}

void mix_voice(VoiceMix& voice, uint32_t count, float* const* buses, float* scratch) {
    bool reads_stopped = false;
    sl_voice_params& params = voice.params;

    // Resample. The position is the console's 16.16: whole samples push into the history, and the output lies
    // between its oldest two, `phase` of the way.
    if (raw(params.interpolation) == SL_VOICE_INTERPOLATION_NONE) {
        for (uint32_t i = 0; i < count; ++i) {
            scratch[i] = read_sample(voice, reads_stopped);
            push_history(voice, scratch[i]);
        }
    } else {
        const auto ratio = static_cast<uint32_t>(std::lround(static_cast<double>(params.pitch) * 65536.0));
        uint32_t position = voice.phase;
        for (uint32_t i = 0; i < count; ++i) {
            position += ratio;
            while (position >= 0x10000) {
                push_history(voice, read_sample(voice, reads_stopped));
                position -= 0x10000;
            }
            const float t = static_cast<float>(position) / 65536.0f;
            scratch[i] = position ? voice.history[0] + (voice.history[1] - voice.history[0]) * t : voice.history[0];
        }
        voice.phase = position;
    }

    // The envelope, then the filter, each clamped to 16 bits.
    for (uint32_t i = 0; i < count; ++i) {
        scratch[i] = clamp_sample(scratch[i] * params.volume.value);
        params.volume.value += params.volume.delta;
    }
    if (params.lowpass) {
        float y = voice.lowpass;
        for (uint32_t i = 0; i < count; ++i)
            y = scratch[i] = clamp_sample(params.lowpass_a0 * scratch[i] + params.lowpass_b0 * y);
        voice.lowpass = y;
    }

    // The sends, each clamped to 16 bits before it is added.
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
        sl_voice_ramp& ramp = params.sends[send];
        if (ramp.value == 0.0f && ramp.delta == 0.0f)
            continue;
        float* bus = buses[send];
        for (uint32_t i = 0; i < count; ++i) {
            bus[i] += clamp_sample(scratch[i] * ramp.value);
            ramp.value += ramp.delta;
        }
    }
}

} // namespace sonar::audio
