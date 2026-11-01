#include "audio/resampler.hpp"

#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>

namespace sonar::audio {
namespace {

// The window's shape: about 80 dB down outside its main lobe.
constexpr double kaiser_beta = 8.0;
// Where the response is half down, as a fraction of the lower rate's Nyquist frequency. The transition band of 32
// taps a side is about 0.085 of the input rate wide, so this puts its far edge at Nyquist.
constexpr double cutoff = 0.91;

// The modified Bessel function of the first kind, order 0, by its series.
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

sl_result Resampler::init(uint32_t in_rate, uint32_t out_rate, uint32_t channels, uint32_t max_input) {
    // An output sample moves the input on by at most 2 * taps_per_side - 1 samples, so process() never drops input
    // it has not seen.
    if (!in_rate || !out_rate || !channels || in_rate / out_rate >= taps_per_side * 2 - 1)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t divisor = std::gcd(in_rate, out_rate);
    in_rate_ = in_rate / divisor;
    out_rate_ = out_rate / divisor;
    channels_ = channels;
    max_output_ = static_cast<uint32_t>((uint64_t{max_input} * out_rate_ + in_rate_ - 1) / in_rate_ + 1);
    if (in_rate_ == out_rate_) {
        max_output_ = max_input;
        return SL_OK;
    }

    constexpr uint32_t width = taps_per_side * 2;
    if (!table_.resize(size_t{phases + 1} * width) || !history_.resize(size_t{width + max_input} * channels))
        return SL_ERROR_OUT_OF_MEMORY;
    const double scale = cutoff * std::min(1.0, static_cast<double>(out_rate_) / in_rate_);
    const double window_norm = bessel_i0(kaiser_beta);
    for (uint32_t row = 0; row <= phases; ++row) {
        const double fraction = static_cast<double>(row) / phases;
        double weights[width];
        double sum = 0.0;
        for (uint32_t m = 0; m < width; ++m) {
            // Tap m is the input sample m - taps_per_side + 1 whole samples from the output's.
            const double x = static_cast<double>(m) - (taps_per_side - 1) - fraction;
            const double u = x / taps_per_side;
            const double window = u * u < 1.0 ? bessel_i0(kaiser_beta * std::sqrt(1.0 - u * u)) / window_norm : 0.0;
            const double arg = scale * x;
            const double sinc = arg == 0.0 ? 1.0 : std::sin(std::numbers::pi * arg) / (std::numbers::pi * arg);
            weights[m] = scale * sinc * window;
            sum += weights[m];
        }
        for (uint32_t m = 0; m < width; ++m)
            table_[size_t{row} * width + m] = static_cast<float>(weights[m] / sum);
    }
    // Silence before the first input, so the first output, at input 0, has its earlier taps.
    std::memset(history_.data(), 0, history_.size() * sizeof(float));
    buffered_ = taps_per_side - 1;
    position_ = taps_per_side - 1;
    fraction_ = 0;
    return SL_OK;
}

uint32_t Resampler::process(const float* in, uint32_t frames, float* out) {
    if (in_rate_ == out_rate_) {
        std::memcpy(out, in, size_t{frames} * channels_ * sizeof(float));
        return frames;
    }
    constexpr uint32_t width = taps_per_side * 2;
    std::memcpy(history_.data() + size_t{buffered_} * channels_, in, size_t{frames} * channels_ * sizeof(float));
    buffered_ += frames;

    uint32_t written = 0;
    while (position_ + taps_per_side < buffered_) {
        // The weights for this fraction, between the two nearest rows.
        const uint64_t scaled = uint64_t{fraction_} * phases;
        const auto row = static_cast<uint32_t>(scaled / out_rate_);
        const float blend = static_cast<float>(scaled % out_rate_) / static_cast<float>(out_rate_);
        const float* r0 = table_.data() + size_t{row} * width;
        const float* r1 = r0 + width;
        float weights[width];
        for (uint32_t m = 0; m < width; ++m)
            weights[m] = r0[m] + (r1[m] - r0[m]) * blend;

        const float* first = history_.data() + (position_ - (taps_per_side - 1)) * channels_;
        for (uint32_t c = 0; c < channels_; ++c) {
            float sum = 0.0f;
            for (uint32_t m = 0; m < width; ++m)
                sum += first[size_t{m} * channels_ + c] * weights[m];
            out[size_t{written} * channels_ + c] = sum;
        }
        ++written;

        fraction_ += in_rate_;
        while (fraction_ >= out_rate_) {
            fraction_ -= out_rate_;
            ++position_;
        }
    }

    // Keep only the frames from the oldest the next output needs.
    const auto drop = static_cast<uint32_t>(position_ - (taps_per_side - 1));
    if (drop) {
        std::memmove(history_.data(), history_.data() + size_t{drop} * channels_,
                     size_t{buffered_ - drop} * channels_ * sizeof(float));
        buffered_ -= drop;
        position_ -= drop;
    }
    return written;
}

} // namespace sonar::audio
