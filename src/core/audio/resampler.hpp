// Converts the mix from the console's rate to the output's once, after mixing (audio.md, Voice engine): a windowed
// sinc, linear in phase, so a tone well inside the band comes out at the same time and level it went in.
//
// Output sample k lies at k * in_rate / out_rate input samples, tracked as an exact fraction so the rate never
// drifts. Each is the sum of the 2 * taps_per_side input samples around it, weighted by a Kaiser-windowed sinc cut
// off just below the lower rate's Nyquist frequency. The weights come from a table of `phases` fractions,
// interpolated linearly between its rows, and each row sums to 1, so a constant passes unchanged. An output sample
// needs taps_per_side input samples past it, so output trails input by that many; before the first input, the
// input is taken as silence.
//
// Deterministic: the same input gives the same output however it is split into calls. Allocates only in init.
#pragma once

#include <sonar/base/result.h>
#include <sonar/base/vector.hpp>

#include <cstdint>

namespace sonar::audio {

class Resampler {
  public:
    static constexpr uint32_t taps_per_side = 32;
    static constexpr uint32_t phases = 256;

    // `max_input` bounds the frames any one process() call takes. SL_ERROR_OUT_OF_MEMORY, or SL_ERROR_INVALID_ARGUMENT
    // for a zero rate or channel count, or an input rate 63 or more times the output's.
    sl_result init(uint32_t in_rate, uint32_t out_rate, uint32_t channels, uint32_t max_input);

    // The most output frames one call can make from max_input input frames.
    uint32_t max_output() const { return max_output_; }

    // Takes `frames` interleaved input frames, at most max_input, and writes the output frames they complete to `out`,
    // which holds max_output() frames. Returns how many it wrote.
    uint32_t process(const float* in, uint32_t frames, float* out);

  private:
    uint32_t in_rate_ = 0; // both rates divided by their greatest common divisor
    uint32_t out_rate_ = 0;
    uint32_t channels_ = 0;
    uint32_t max_output_ = 0;
    Vector<float> table_;   // (phases + 1) rows of 2 * taps_per_side weights
    Vector<float> history_; // interleaved input frames from the oldest the next output needs
    uint32_t buffered_ = 0; // frames in history_
    uint64_t position_ = 0; // the next output's whole input sample, as an index into history_
    uint32_t fraction_ = 0; // and its fraction, in 1 / out_rate_
};

} // namespace sonar::audio
