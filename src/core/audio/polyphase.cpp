// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/polyphase.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace sonar::audio {
namespace {

constexpr int taps = 512; // the prototype filter's length: 128 phases of 4 taps

double bessel_i0(double x) {
    double sum = 1.0;
    double term = 1.0;
    for (int k = 1; k < 128; ++k) {
        const double half = x / (2.0 * k);
        term *= half * half;
        sum += term;
        if (term < sum * 1e-18)
            break;
    }
    return sum;
}

double sinc(double x) {
    const double y = std::numbers::pi * x;
    return x == 0.0 ? 1.0 : std::sin(y) / y;
}

// One bank: a sinc at `cutoff` times its window over x from -2 to 2 samples, cut into four quarters, one per tap,
// each read backwards so phase 0 comes first; scaled so the phase whose taps sum highest sums to 32767.
void make_bank(double cutoff, bool kaiser, int16_t* bank) {
    double prototype[taps];
    const double beta = std::numbers::pi * 9.0 / 4.0;
    const double half = (taps - 1) / 2.0;
    for (int n = 0; n < taps; ++n) {
        const double x = n == taps - 1 ? 2.0 : -2.0 + n * (4.0 / (taps - 1));
        double window;
        if (kaiser) {
            const double u = (n - half) / half;
            window = bessel_i0(beta * std::sqrt(std::max(0.0, 1.0 - u * u))) / bessel_i0(beta);
        } else {
            window = 0.54 - 0.46 * std::cos(2.0 * std::numbers::pi * n / (taps - 1));
        }
        prototype[n] = sinc(x * cutoff) * window;
    }
    constexpr int quarter = taps / 4;
    double most = -1e300;
    for (int phase = 0; phase < quarter; ++phase) {
        double sum = 0.0;
        for (int tap = 0; tap < 4; ++tap)
            sum += prototype[tap * quarter + quarter - 1 - phase];
        most = std::max(most, sum);
    }
    for (int phase = 0; phase < quarter; ++phase)
        for (int tap = 0; tap < 4; ++tap) {
            // Halves round to even, as the formula's own rounding did.
            const double value = std::nearbyint(prototype[tap * quarter + quarter - 1 - phase] / most * 32767.0);
            bank[phase * 4 + tap] = static_cast<int16_t>(static_cast<int32_t>(value));
        }
}

} // namespace

void polyphase_default(int16_t* table) {
    constexpr uint32_t bank = polyphase_phases * 4;
    make_bank(0.5, false, table);
    make_bank(0.75, true, table + bank);
    make_bank(1.0, false, table + 2 * bank);
    for (uint32_t i = 3 * bank; i < polyphase_size; ++i)
        table[i] = 0;
}

} // namespace sonar::audio
