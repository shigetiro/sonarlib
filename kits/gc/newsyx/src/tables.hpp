// SPDX-License-Identifier: GPL-3.0-or-later
// Mathematical lookup tables for MusyX 2.0 synthesis, volume/panning, pitch, ADSR attenuation, and LFO sine.
// Generated once at kit init from the mathematical curves (zero vendor data, tiny binary footprint for consoles).
#ifndef SONAR_KIT_NEWSYX_TABLES_HPP
#define SONAR_KIT_NEWSYX_TABLES_HPP

#include <cmath>
#include <cstdint>

namespace sonar::newsyx {

struct Tables {
    float vol_musyx[129];      // Standard MusyX volume curve (0..127 + duplicate 1.0f)
    float vol_dls[129];        // DLS quadratic volume curve (i / 127)^2
    uint16_t attenuation[194]; // Half-dB Q15 attenuation: 32767 * 10^(-i / 40)
    uint8_t scale2index[1024]; // Inverse half-dB map: round(40 * log10(1023 / i)), 193 at 0
    float tone_up[128];        // Semitone pitch up: 2^(i / 12)
    float tone_down[128];      // Semitone pitch down: 2^(-i / 12)
    int16_t sin_quarter[1024]; // Quarter-wave 12-bit sine: 0..4095
    int32_t midi_to_ms[128];   // MIDI CC 0..127 to ADSR time in ms
    bool ready = false;

    void init() {
        if (ready)
            return;
        for (uint32_t i = 0; i < 128; ++i) {
            const double x = static_cast<double>(i) / 127.0;
            vol_dls[i] = static_cast<float>(x * x);
            // MusyX standard volume curve: smooth power curve (x^2.22), 0 at 0, 1 at 127.
            vol_musyx[i] = (i == 0) ? 0.0f : static_cast<float>(std::pow(x, 2.22));
            tone_up[i] = static_cast<float>(std::pow(2.0, static_cast<double>(i) / 12.0));
            tone_down[i] = static_cast<float>(std::pow(2.0, -static_cast<double>(i) / 12.0));
        }
        vol_dls[128] = 1.0f;
        vol_musyx[128] = 1.0f;

        for (uint32_t i = 0; i < 194; ++i) {
            if (i >= 192) {
                attenuation[i] = 0;
            } else {
                const double g = 32767.0 * std::pow(10.0, -static_cast<double>(i) / 40.0);
                attenuation[i] = static_cast<uint16_t>(g);
            }
        }
        scale2index[0] = 193;
        for (uint32_t i = 1; i < 1024; ++i) {
            const double idx = 40.0 * std::log10(1023.0 / static_cast<double>(i));
            const auto r = static_cast<int32_t>(std::lround(idx));
            scale2index[i] = static_cast<uint8_t>(r < 0 ? 0 : (r > 193 ? 193 : r));
        }

        constexpr double half_pi = 1.57079632679489661923;
        for (uint32_t i = 0; i < 1024; ++i) {
            const double s = std::sin((static_cast<double>(i) / 1024.0) * half_pi) * 4095.0;
            sin_quarter[i] = static_cast<int16_t>(s);
        }

        // Standard exponential time mapping for MIDI-controlled ADSR (0..180000 ms, 127 -> 0).
        midi_to_ms[0] = 0;
        for (uint32_t i = 1; i < 127; ++i) {
            if (i <= 11) {
                midi_to_ms[i] = static_cast<int32_t>(i * 10);
            } else if (i <= 77) {
                const double ms = 100.0 * std::pow(100.0, static_cast<double>(i - 11) / 66.0);
                midi_to_ms[i] = static_cast<int32_t>(std::lround(ms / 10.0) * 10L);
            } else if (i <= 99) {
                const double ms = 10000.0 * std::pow(5.0, static_cast<double>(i - 77) / 22.0);
                midi_to_ms[i] = static_cast<int32_t>(std::lround(ms / 1000.0) * 1000L);
            } else {
                midi_to_ms[i] = 50000 + static_cast<int32_t>((i - 99) * 5000);
            }
        }
        midi_to_ms[127] = 0;

        ready = true;
    }

    int16_t sin12(uint16_t angle) const {
        const uint32_t t = angle & 0xFFFu;
        if (t < 0x400u)
            return sin_quarter[t];
        if (t < 0x800u)
            return sin_quarter[0x3FFu - (t & 0x3FFu)];
        if (t < 0xC00u)
            return static_cast<int16_t>(-sin_quarter[t & 0x3FFu]);
        return static_cast<int16_t>(-sin_quarter[0x3FFu - (t & 0x3FFu)]);
    }
};

inline constexpr float kPanTab[4] = {0.0f, 0.7079f, 1.0f, 1.0f};
inline constexpr float kPanTabDpl2[4] = {0.575f, 0.7079f, 1.0f, 1.0f};

} // namespace sonar::newsyx

#endif
