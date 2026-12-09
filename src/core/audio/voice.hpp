// SPDX-License-Identifier: GPL-3.0-or-later
// One voice's work for a frame: read the source as the DSP's accelerator did, step through it at the voice's pitch,
// apply the envelope and filter, and add it to the buses. Pure: the engine owns the voices and the buses and calls this
// with its lock held.
#pragma once

#include <sonar/audio.h>

#include <cstdint>
#include <cstring>

namespace sonar::audio {

// An enum from C, read as its bits: C may store any int in it, which C++ must not load as the enum.
template <class E>
uint32_t raw(const E& value) {
    static_assert(sizeof(E) == sizeof(uint32_t));
    uint32_t bits;
    std::memcpy(&bits, &value, sizeof bits);
    return bits;
}

// The Liberty tier's resampler: a Kaiser-windowed sinc, `sinc_reach` zero crossings a side, read from a table of
// `sinc_resolution` points per crossing. Above a step of one source sample per output sample its cutoff falls with the
// step, as far as sinc_max_stretch steps, so the taps a side grow to sinc_reach times the step. sinc_history holds the
// source samples they read.
constexpr uint32_t sinc_reach = 8;
constexpr uint32_t sinc_resolution = 512;
constexpr uint32_t sinc_max_stretch = 8;
constexpr uint32_t sinc_history = 256;

// What every voice's mix shares.
struct MixSetup {
    const float* polyphase = nullptr; // polyphase_size weights (polyphase.hpp), as fractions of 1
    // Liberty: voices mix at the output rate, console_rate / output_rate console samples per output sample.
    bool liberty = false;
    double console_per_output = 1.0;
    const float* sinc = nullptr; // sinc_reach * sinc_resolution + 2 points of the kernel from its center
    float* fill = nullptr;       // fill_capacity floats a fill source writes into
    uint32_t fill_capacity = 0;
};

// What a voice carries from one frame to the next, as the DSP's parameter block did.
struct VoiceMix {
    bool has_source = false;
    bool running = false;
    sl_voice_source source{};
    uint32_t current = 0; // the address of the next sample read
    uint32_t loops = 0;
    sl_adpcm_dsp_context adpcm{};
    float history[4] = {}; // the last four source samples read, oldest first
    uint32_t phase = 0;    // the position past history[0], in 2^-16 of a source sample
    // The filters' history, newest first: the low-pass's last output, the distortion's last input and output, the
    // FIR's last inputs, and the biquad's last two inputs and outputs.
    float lowpass = 0.0f;
    float distortion_x = 0.0f;
    float distortion_y = 0.0f;
    float fir[SL_VOICE_FIR_TAPS] = {};
    float biquad_x[2] = {};
    float biquad_y[2] = {};
    sl_voice_params params{};
    // Each send's last sample added to its bus, after the volume and the send's gain, in the last mix that ran the
    // voice: what the DSP left in the parameter block for the middleware's depop fade.
    float last[SL_VOICE_SEND_COUNT] = {};
    // Liberty: the source samples read, by their count from the start in a ring of sinc_history (owned by Engine when
    // Liberty is active, nullptr in Exact tier), the count read so far, and the next output's position as a count and a
    // fraction in 2^-32. Reads run sinc_history / 2 ahead of the position from the start, as silence, so the earliest
    // taps are there.
    float* ring = nullptr;
    uint64_t pushed = sinc_history / 2;
    uint64_t at = sinc_history / 2;
    uint32_t at_fraction = 0;
};

// Clears what a voice's resampling remembers, for a new source.
void reset_history(VoiceMix& voice);

// The Liberty kernel's table, sinc_reach * sinc_resolution + 2 floats.
void sinc_table(float* table);

// A frame's reads of one voice, carried across the parts of a frame split at its changes: whether they have
// stopped, and from a fill source, the samples given and not yet read, and how many more the part reads.
struct Reads {
    bool stopped = false;
    const float* filled = nullptr;
    uint32_t left = 0;
    uint64_t want = 0;
};

// Mixes `count` samples of a running voice into `buses`, one per send, each `count` long, and moves the voice on:
// console samples, or in Liberty output samples standing for `frame` console samples, which its ramps move by; a
// part of a frame split at a change may have none. `scratch` holds `count` floats. `reads` starts each frame, and
// each start of the voice, empty; a voice that ends within the frame mixes silence for the rest of it.
void mix_voice(VoiceMix& voice, const MixSetup& setup, uint32_t count, uint32_t frame, float* const* buses,
               float* scratch, Reads& reads);

// SL_OK when the source's format, data and addresses are ones a voice can play.
sl_result check_source(const sl_voice_source& source);
// SL_OK when a playing voice of `source`, now at `current`, can take `loop`'s addresses in place of its own.
sl_result check_loop(const sl_voice_source& source, uint32_t current, const sl_voice_loop& loop);
// SL_OK when a voice can take the block: its pitch, interpolation, bank and FIR taps in range.
sl_result check_params(const sl_voice_params& params);

// The largest sample the console's 16-bit stages keep: 32767 / 32768. Its least is -1.
constexpr float sample_max = 32767.0f / 32768.0f;

inline float clamp_sample(float v) { return v < -1.0f ? -1.0f : (v > sample_max ? sample_max : v); }

} // namespace sonar::audio
