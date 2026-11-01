// One voice's work for a frame (audio.md, Voice engine): read the source as the DSP's accelerator did, step through
// it at the voice's pitch, apply the envelope and filter, and add it to the buses. Pure: the engine owns the
// voices and the buses and calls this with its lock held.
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

// What a voice carries from one frame to the next, as the DSP's parameter block did.
struct VoiceMix {
    bool has_source = false;
    bool running = false;
    sl_voice_source source{};
    uint32_t current = 0; // the address of the next sample read
    uint32_t loops = 0;
    sl_dsp_adpcm_context adpcm{};
    float history[4] = {}; // the last four source samples read, oldest first
    uint32_t phase = 0;    // the position past history[0], in 2^-32 of a source sample
    float lowpass = 0.0f;  // the filter's last output
    sl_voice_params params{};
};

// Mixes `count` console samples of a running voice into `buses`, one per send, each `count` long, and moves the voice
// on. `scratch` holds `count` floats.
void mix_voice(VoiceMix& voice, uint32_t count, float* const* buses, float* scratch);

// SL_OK when the source's format, data and addresses are ones a voice can play.
sl_result check_source(const sl_voice_source& source);

// The largest sample the console's 16-bit stages keep: 32767 / 32768. Its least is -1.
constexpr float sample_max = 32767.0f / 32768.0f;

inline float clamp_sample(float v) { return v < -1.0f ? -1.0f : (v > sample_max ? sample_max : v); }

} // namespace sonar::audio
