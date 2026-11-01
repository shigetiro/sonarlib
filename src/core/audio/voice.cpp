// A voice's frame, after the console's DSP as Dolphin models it (https://github.com/dolphin-emu/dolphin, commit
// 613db73a, GPL-2.0-or-later, copyright 2008 Dolphin Emulator Project): the accelerator's reads and loop from
// Source/Core/Core/DSP/DSPAccelerator.cpp and Source/Core/Core/HW/DSPHLE/UCodes/AXVoice.h, and the resampling,
// envelope, low-pass and sends from AXVoice.h, and the polyphase resampler from AXVoice.h at commit 86d55480. The
// console worked in 16-bit integers; this works in floats with the same clamps.
#include "audio/voice.hpp"
#include "audio/polyphase.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sonar::audio {
namespace {

// The Liberty kernel's window shape: its sidelobes about 70 dB down.
constexpr double sinc_beta = 7.0;
// Its cutoff at a step of one, as a fraction of the lower rate's Nyquist frequency: the transition band of eight
// crossings a side ends about at Nyquist.
constexpr double sinc_cutoff = 0.9;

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

// Resamples `count` console samples as the console did: the position is its 16.16, whole samples push into the
// history, and the output lies `phase` of the way past its oldest.
void resample_exact(VoiceMix& voice, const MixSetup& setup, uint32_t count, float* out, bool& reads_stopped) {
    const sl_voice_params& params = voice.params;
    const uint32_t interpolation = raw(params.interpolation);
    if (interpolation == SL_VOICE_INTERPOLATION_NONE) {
        for (uint32_t i = 0; i < count; ++i) {
            out[i] = read_sample(voice, reads_stopped);
            push_history(voice, out[i]);
        }
        return;
    }
    const auto ratio = static_cast<uint32_t>(std::lround(static_cast<double>(params.pitch) * 65536.0));
    const float* bank = setup.polyphase + size_t{params.polyphase_bank} * polyphase_phases * 4;
    uint32_t position = voice.phase;
    for (uint32_t i = 0; i < count; ++i) {
        position += ratio;
        while (position >= 0x10000) {
            push_history(voice, read_sample(voice, reads_stopped));
            position -= 0x10000;
        }
        const float* h = voice.history;
        if (interpolation == SL_VOICE_INTERPOLATION_POLYPHASE) {
            // Four taps over the whole history, one of 128 phases, clamped to 16 bits.
            const float* c = bank + (position >> 9) * 4;
            out[i] = clamp_sample(h[0] * c[0] + h[1] * c[1] + h[2] * c[2] + h[3] * c[3]);
        } else {
            const float t = static_cast<float>(position) / 65536.0f;
            out[i] = position ? h[0] + (h[1] - h[0]) * t : h[0];
        }
    }
    voice.phase = position;
}

// Resamples `count` output samples by the windowed sinc. Output n lies at the source's n * step, with no lag: the
// reads run ahead of it by the taps a side.
void resample_liberty(VoiceMix& voice, const MixSetup& setup, uint32_t count, float* out, bool& reads_stopped) {
    const sl_voice_params& params = voice.params;
    // Without interpolation the console read one source sample per console sample, whatever the pitch.
    const double pitch = raw(params.interpolation) == SL_VOICE_INTERPOLATION_NONE ? 1.0 : params.pitch;
    const double step = pitch * setup.console_per_output;
    const auto step_fixed = static_cast<uint64_t>(std::llround(step * 4294967296.0));
    const double cutoff = sinc_cutoff / std::clamp(step, 1.0, static_cast<double>(sinc_max_stretch));
    // Taps d from the position's whole sample, -reach < d <= reach, where the kernel is nonzero.
    const auto reach = static_cast<int64_t>(std::ceil(sinc_reach / cutoff));
    const auto scale = static_cast<float>(cutoff * sinc_resolution);
    constexpr uint64_t mask = sinc_history - 1;
    constexpr float last = static_cast<float>(sinc_reach * sinc_resolution);
    for (uint32_t i = 0; i < count; ++i) {
        while (voice.pushed <= voice.at + static_cast<uint64_t>(reach))
            voice.ring[voice.pushed++ & mask] = read_sample(voice, reads_stopped);
        const float fraction = static_cast<float>(voice.at_fraction) / 4294967296.0f;
        float sum = 0.0f;
        float weights = 0.0f;
        for (int64_t d = 1 - reach; d <= reach; ++d) {
            const float x = std::fabs(static_cast<float>(d) - fraction) * scale;
            if (x >= last)
                continue;
            const auto index = static_cast<uint32_t>(x);
            const float t = x - static_cast<float>(index);
            const float w = setup.sinc[index] + (setup.sinc[index + 1] - setup.sinc[index]) * t;
            sum += w * voice.ring[(voice.at + static_cast<uint64_t>(d)) & mask];
            weights += w;
        }
        // The weights sum to 1, so a constant passes unchanged.
        out[i] = weights > 0.0f ? sum / weights : 0.0f;
        const uint64_t moved = uint64_t{voice.at_fraction} + step_fixed;
        voice.at += moved >> 32;
        voice.at_fraction = static_cast<uint32_t>(moved);
    }
}

double bessel_i0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 64; ++k) {
        const double half = x / (2.0 * k);
        term *= half * half;
        sum += term;
        if (term < sum * 1e-17)
            break;
    }
    return sum;
}

} // namespace

void reset_history(VoiceMix& voice) {
    std::memset(voice.history, 0, sizeof voice.history);
    voice.phase = 0;
    std::memset(voice.ring, 0, sizeof voice.ring);
    voice.pushed = voice.at = sinc_history / 2;
    voice.at_fraction = 0;
}

void sinc_table(float* table) {
    constexpr uint32_t points = sinc_reach * sinc_resolution;
    const double norm = bessel_i0(sinc_beta);
    for (uint32_t n = 0; n <= points; ++n) {
        const double x = static_cast<double>(n) / sinc_resolution;
        const double u = x / sinc_reach;
        const double window = bessel_i0(sinc_beta * std::sqrt(std::max(0.0, 1.0 - u * u))) / norm;
        const double sinc = n == 0 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
        table[n] = static_cast<float>(sinc * window);
    }
    table[points + 1] = 0.0f;
}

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

void mix_voice(VoiceMix& voice, const MixSetup& setup, uint32_t count, uint32_t frame, float* const* buses,
               float* scratch) {
    bool reads_stopped = false;
    sl_voice_params& params = voice.params;
    if (setup.liberty)
        resample_liberty(voice, setup, count, scratch, reads_stopped);
    else
        resample_exact(voice, setup, count, scratch, reads_stopped);

    // In Liberty a ramp covers the frame's console samples in its output samples, each from the frame's start, so it
    // ends each frame where the console's did; and the low-pass keeps its response at the output rate.
    const float ramp_scale = setup.liberty ? static_cast<float>(frame) / static_cast<float>(count) : 1.0f;
    float lowpass_a0 = params.lowpass_a0;
    float lowpass_b0 = params.lowpass_b0;
    if (setup.liberty && lowpass_b0 > 0.0f && lowpass_b0 < 1.0f) {
        const auto b0 = static_cast<float>(std::pow(static_cast<double>(lowpass_b0), setup.console_per_output));
        lowpass_a0 *= (1.0f - b0) / (1.0f - lowpass_b0);
        lowpass_b0 = b0;
    }

    // The envelope, then the filter, each clamped to 16 bits.
    if (setup.liberty) {
        const float start = params.volume.value;
        const float step = params.volume.delta * ramp_scale;
        for (uint32_t i = 0; i < count; ++i)
            scratch[i] = clamp_sample(scratch[i] * (start + step * static_cast<float>(i)));
        params.volume.value = start + params.volume.delta * static_cast<float>(frame);
    } else {
        for (uint32_t i = 0; i < count; ++i) {
            scratch[i] = clamp_sample(scratch[i] * params.volume.value);
            params.volume.value += params.volume.delta;
        }
    }
    if (params.lowpass) {
        float y = voice.lowpass;
        for (uint32_t i = 0; i < count; ++i)
            y = scratch[i] = clamp_sample(lowpass_a0 * scratch[i] + lowpass_b0 * y);
        voice.lowpass = y;
    }

    // The sends, each clamped to 16 bits before it is added.
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
        sl_voice_ramp& ramp = params.sends[send];
        if (ramp.value == 0.0f && ramp.delta == 0.0f)
            continue;
        float* bus = buses[send];
        if (setup.liberty) {
            const float start = ramp.value;
            const float step = ramp.delta * ramp_scale;
            for (uint32_t i = 0; i < count; ++i)
                bus[i] += clamp_sample(scratch[i] * (start + step * static_cast<float>(i)));
            ramp.value = start + ramp.delta * static_cast<float>(frame);
        } else {
            for (uint32_t i = 0; i < count; ++i) {
                bus[i] += clamp_sample(scratch[i] * ramp.value);
                ramp.value += ramp.delta;
            }
        }
    }
}

} // namespace sonar::audio
