#include "audio/resampler.hpp"

#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>

#if defined(_M_X64) || defined(__x86_64__)
#include <emmintrin.h>
#define SL_RESAMPLER_SSE 1
#endif

namespace sonar::audio {
namespace {

#if defined(SL_RESAMPLER_SSE)
// Four stereo outputs at once (audio.md, Output rate): two to a vector, left and right of one beside the other's,
// so each lane is one output's channel, summed in tap order with the same single-precision multiply and add as the
// scalar loop, which makes the sums the scalar loop's bit for bit.
void stereo_block(const float* const firsts[4], const float (*weights)[Resampler::taps_per_side * 2], float* out) {
    constexpr uint32_t width = Resampler::taps_per_side * 2;
    const auto pair = [](const float* a, const float* b) {
        return _mm_loadh_pi(_mm_loadl_pi(_mm_setzero_ps(), reinterpret_cast<const __m64*>(a)),
                            reinterpret_cast<const __m64*>(b));
    };
    __m128 sum01 = _mm_setzero_ps();
    __m128 sum23 = _mm_setzero_ps();
    for (uint32_t m = 0; m < width; m += 4) {
        // (w0[m], w1[m], w0[m+1], w1[m+1]) and (w0[m+2], ...), each spread to (wa, wa, wb, wb) for a tap.
        const __m128 low01 = _mm_unpacklo_ps(_mm_load_ps(weights[0] + m), _mm_load_ps(weights[1] + m));
        const __m128 high01 = _mm_unpackhi_ps(_mm_load_ps(weights[0] + m), _mm_load_ps(weights[1] + m));
        const __m128 low23 = _mm_unpacklo_ps(_mm_load_ps(weights[2] + m), _mm_load_ps(weights[3] + m));
        const __m128 high23 = _mm_unpackhi_ps(_mm_load_ps(weights[2] + m), _mm_load_ps(weights[3] + m));
        const __m128 w01[4] = {_mm_shuffle_ps(low01, low01, 0x50), _mm_shuffle_ps(low01, low01, 0xfa),
                               _mm_shuffle_ps(high01, high01, 0x50), _mm_shuffle_ps(high01, high01, 0xfa)};
        const __m128 w23[4] = {_mm_shuffle_ps(low23, low23, 0x50), _mm_shuffle_ps(low23, low23, 0xfa),
                               _mm_shuffle_ps(high23, high23, 0x50), _mm_shuffle_ps(high23, high23, 0xfa)};
        for (uint32_t t = 0; t < 4; ++t) {
            const size_t at = size_t{m + t} * 2;
            sum01 = _mm_add_ps(sum01, _mm_mul_ps(pair(firsts[0] + at, firsts[1] + at), w01[t]));
            sum23 = _mm_add_ps(sum23, _mm_mul_ps(pair(firsts[2] + at, firsts[3] + at), w23[t]));
        }
    }
    _mm_storeu_ps(out, sum01);
    _mm_storeu_ps(out + 4, sum23);
}
#endif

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

    // Outputs in blocks of `block`, each output's sums still in tap order, so the result is the one-at-a-time sum's
    // exactly while the block's sums run side by side.
    constexpr uint32_t block = 4;
    uint32_t written = 0;
    while (position_ + taps_per_side < buffered_) {
        const float* firsts[block];
        alignas(16) float weights[block][width];
        uint32_t count = 0;
        for (; count < block && position_ + taps_per_side < buffered_; ++count) {
            // The weights for this fraction, between the two nearest rows.
            const uint64_t scaled = uint64_t{fraction_} * phases;
            const auto row = static_cast<uint32_t>(scaled / out_rate_);
            const float blend = static_cast<float>(scaled % out_rate_) / static_cast<float>(out_rate_);
            const float* r0 = table_.data() + size_t{row} * width;
            const float* r1 = r0 + width;
            for (uint32_t m = 0; m < width; ++m)
                weights[count][m] = r0[m] + (r1[m] - r0[m]) * blend;
            firsts[count] = history_.data() + (position_ - (taps_per_side - 1)) * channels_;
            fraction_ += in_rate_;
            while (fraction_ >= out_rate_) {
                fraction_ -= out_rate_;
                ++position_;
            }
        }
        float* const frames_out = out + size_t{written} * channels_;
#if defined(SL_RESAMPLER_SSE)
        if (count == block && channels_ == 2) {
            stereo_block(firsts, weights, frames_out);
        } else
#endif
            if (count == block) {
            for (uint32_t c = 0; c < channels_; ++c) {
                float s0 = 0.0f, s1 = 0.0f, s2 = 0.0f, s3 = 0.0f;
                for (uint32_t m = 0; m < width; ++m) {
                    const size_t at = size_t{m} * channels_ + c;
                    s0 += firsts[0][at] * weights[0][m];
                    s1 += firsts[1][at] * weights[1][m];
                    s2 += firsts[2][at] * weights[2][m];
                    s3 += firsts[3][at] * weights[3][m];
                }
                frames_out[c] = s0;
                frames_out[channels_ + c] = s1;
                frames_out[size_t{2} * channels_ + c] = s2;
                frames_out[size_t{3} * channels_ + c] = s3;
            }
        } else {
            for (uint32_t k = 0; k < count; ++k)
                for (uint32_t c = 0; c < channels_; ++c) {
                    float sum = 0.0f;
                    for (uint32_t m = 0; m < width; ++m)
                        sum += firsts[k][size_t{m} * channels_ + c] * weights[k][m];
                    frames_out[size_t{k} * channels_ + c] = sum;
                }
        }
        written += count;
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
