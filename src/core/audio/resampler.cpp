// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/resampler.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <numbers>
#include <numeric>
#include <utility>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#define SL_RESAMPLER_LANES 1
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
#define SL_AVX_FUNCTION
#else
#define SL_AVX_FUNCTION __attribute__((target("avx")))
#endif
#endif
#if defined(_MSC_VER) && !defined(__clang__)
#define SL_RESAMPLER_INLINE __forceinline
#else
#define SL_RESAMPLER_INLINE __attribute__((always_inline)) inline
#endif

namespace sonar::audio {
namespace {

constexpr uint32_t width = Resampler::taps_per_side * 2;

// One output's taps for `channels` channels, `stride` apart from `x`: the weights between the fraction's two rows, a
// row and its differences to the next, then each channel's sum in tap order.
SL_RESAMPLER_INLINE void taps(const float* row, float blend, const float* x, size_t stride, uint32_t channels,
                              float* out) {
    const float* diff = row + width;
    float weights[width];
    for (uint32_t m = 0; m < width; ++m)
        weights[m] = row[m] + diff[m] * blend;
    for (uint32_t c = 0; c < channels; ++c) {
        const float* in = x + c * stride;
        float sum = 0.0f;
        for (uint32_t m = 0; m < width; ++m)
            sum += in[m] * weights[m];
        out[c] = sum;
    }
}

#if defined(SL_RESAMPLER_LANES)
// A block of outputs side by side, a lane to each output's channel (Resampler::outputs_in_lanes): each output's
// products a vector's width of taps at a time, turned so each vector holds one tap of every lane, then added tap after
// tap, so every lane's sum is the plain loop's, bit for bit. Spelled out by index, so each vector stays in a register.
// x86-64 always has SSE2's four lanes; AVX's eight where the host runs it.

// One output's products with the four taps from `row`: a vector to each of its `count` channels, a tap to a lane.
template <uint32_t count>
SL_RESAMPLER_INLINE void products(const float* row, float blend, const float* x, size_t stride, __m128* p) {
    const __m128 weights = _mm_add_ps(_mm_loadu_ps(row), _mm_mul_ps(_mm_loadu_ps(row + width), _mm_set1_ps(blend)));
    p[0] = _mm_mul_ps(_mm_loadu_ps(x), weights);
    if constexpr (count == 2)
        p[1] = _mm_mul_ps(_mm_loadu_ps(x + stride), weights);
}

template <uint32_t count, uint32_t... k>
SL_RESAMPLER_INLINE __m128 add_taps(__m128 sum, const float* const* rows, const float* blends, const float* const* xs,
                                    size_t stride, uint32_t m, std::integer_sequence<uint32_t, k...>) {
    __m128 p[4];
    (products<count>(rows[k] + m, blends[k], xs[k] + m, stride, p + k * count), ...);
    _MM_TRANSPOSE4_PS(p[0], p[1], p[2], p[3]);
    sum = _mm_add_ps(sum, p[0]);
    sum = _mm_add_ps(sum, p[1]);
    sum = _mm_add_ps(sum, p[2]);
    return _mm_add_ps(sum, p[3]);
}

struct Sse {
    static constexpr uint32_t lanes = 4;
    template <uint32_t count>
    static void sums(const float* const* rows, const float* blends, const float* const* xs, size_t stride, float* out) {
        __m128 sum = _mm_setzero_ps();
        for (uint32_t m = 0; m < width; m += lanes)
            sum = add_taps<count>(sum, rows, blends, xs, stride, m,
                                  std::make_integer_sequence<uint32_t, lanes / count>{});
        _mm_storeu_ps(out, sum);
    }
};

template <uint32_t count>
SL_AVX_FUNCTION SL_RESAMPLER_INLINE void products(const float* row, float blend, const float* x, size_t stride,
                                                  __m256* p) {
    const __m256 weights =
        _mm256_add_ps(_mm256_loadu_ps(row), _mm256_mul_ps(_mm256_loadu_ps(row + width), _mm256_set1_ps(blend)));
    p[0] = _mm256_mul_ps(_mm256_loadu_ps(x), weights);
    if constexpr (count == 2)
        p[1] = _mm256_mul_ps(_mm256_loadu_ps(x + stride), weights);
}

// The eight vectors, each one lane's eight taps, turned so each holds one tap of every lane.
SL_AVX_FUNCTION SL_RESAMPLER_INLINE void transpose(__m256 (&r)[8]) {
    const __m256 t0 = _mm256_unpacklo_ps(r[0], r[1]), t1 = _mm256_unpackhi_ps(r[0], r[1]);
    const __m256 t2 = _mm256_unpacklo_ps(r[2], r[3]), t3 = _mm256_unpackhi_ps(r[2], r[3]);
    const __m256 t4 = _mm256_unpacklo_ps(r[4], r[5]), t5 = _mm256_unpackhi_ps(r[4], r[5]);
    const __m256 t6 = _mm256_unpacklo_ps(r[6], r[7]), t7 = _mm256_unpackhi_ps(r[6], r[7]);
    const __m256 u0 = _mm256_shuffle_ps(t0, t2, 0x44), u1 = _mm256_shuffle_ps(t0, t2, 0xee);
    const __m256 u2 = _mm256_shuffle_ps(t1, t3, 0x44), u3 = _mm256_shuffle_ps(t1, t3, 0xee);
    const __m256 u4 = _mm256_shuffle_ps(t4, t6, 0x44), u5 = _mm256_shuffle_ps(t4, t6, 0xee);
    const __m256 u6 = _mm256_shuffle_ps(t5, t7, 0x44), u7 = _mm256_shuffle_ps(t5, t7, 0xee);
    r[0] = _mm256_permute2f128_ps(u0, u4, 0x20);
    r[1] = _mm256_permute2f128_ps(u1, u5, 0x20);
    r[2] = _mm256_permute2f128_ps(u2, u6, 0x20);
    r[3] = _mm256_permute2f128_ps(u3, u7, 0x20);
    r[4] = _mm256_permute2f128_ps(u0, u4, 0x31);
    r[5] = _mm256_permute2f128_ps(u1, u5, 0x31);
    r[6] = _mm256_permute2f128_ps(u2, u6, 0x31);
    r[7] = _mm256_permute2f128_ps(u3, u7, 0x31);
}

template <uint32_t count, uint32_t... k>
SL_AVX_FUNCTION SL_RESAMPLER_INLINE __m256 add_taps(__m256 sum, const float* const* rows, const float* blends,
                                                    const float* const* xs, size_t stride, uint32_t m,
                                                    std::integer_sequence<uint32_t, k...>) {
    __m256 p[8];
    (products<count>(rows[k] + m, blends[k], xs[k] + m, stride, p + k * count), ...);
    transpose(p);
    sum = _mm256_add_ps(sum, p[0]);
    sum = _mm256_add_ps(sum, p[1]);
    sum = _mm256_add_ps(sum, p[2]);
    sum = _mm256_add_ps(sum, p[3]);
    sum = _mm256_add_ps(sum, p[4]);
    sum = _mm256_add_ps(sum, p[5]);
    sum = _mm256_add_ps(sum, p[6]);
    return _mm256_add_ps(sum, p[7]);
}

struct Avx {
    static constexpr uint32_t lanes = 8;
    template <uint32_t count>
    SL_AVX_FUNCTION static void sums(const float* const* rows, const float* blends, const float* const* xs,
                                     size_t stride, float* out) {
        __m256 sum = _mm256_setzero_ps();
        for (uint32_t m = 0; m < width; m += lanes)
            sum = add_taps<count>(sum, rows, blends, xs, stride, m,
                                  std::make_integer_sequence<uint32_t, lanes / count>{});
        _mm256_storeu_ps(out, sum);
    }
};

// Whether the processor and the system run AVX.
bool has_avx() {
#if defined(_MSC_VER) && !defined(__clang__)
    int info[4];
    __cpuid(info, 1);
    const bool saves = (info[2] >> 27) & 1; // the system saves the registers, by XSAVE
    return saves && ((info[2] >> 28) & 1) && (_xgetbv(0) & 6) == 6;
#else
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx");
#endif
}
#endif

std::atomic<bool> four_lanes{false}; // set_lanes_hook's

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
    step_row_ = static_cast<uint32_t>(uint64_t{in_rate_} * phases / out_rate_);
    step_rest_ = static_cast<uint32_t>(uint64_t{in_rate_} * phases % out_rate_);
    channels_ = channels;
    max_output_ = static_cast<uint32_t>((uint64_t{max_input} * out_rate_ + in_rate_ - 1) / in_rate_ + 1);
    if (in_rate_ == out_rate_) {
        max_output_ = max_input;
        return SL_OK;
    }

    stride_ = width + max_input;
    if (!table_.resize(size_t{phases} * width * 2) || !history_.resize(size_t{stride_} * channels))
        return SL_ERROR_OUT_OF_MEMORY;
    const double scale = cutoff * std::min(1.0, static_cast<double>(out_rate_) / in_rate_);
    const double window_norm = bessel_i0(kaiser_beta);
    float previous[width] = {};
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
        for (uint32_t m = 0; m < width; ++m) {
            const auto weight = static_cast<float>(weights[m] / sum);
            if (row < phases)
                table_[size_t{row} * width * 2 + m] = weight;
            if (row > 0)
                table_[size_t{row - 1} * width * 2 + width + m] = weight - previous[m];
            previous[m] = weight;
        }
    }
    // Silence before the first input, so the first output, at input 0, has its earlier taps.
    std::memset(history_.data(), 0, history_.size() * sizeof(float));
    buffered_ = taps_per_side - 1;
    position_ = taps_per_side - 1;
    row_ = 0;
    rest_ = 0;
    silent_frames_ = width;
#if defined(SL_RESAMPLER_LANES)
    avx_ = has_avx() && !four_lanes.load(std::memory_order_relaxed);
#endif
    return SL_OK;
}

// The next output's taps: its fraction's row, how far it lies toward the next, and its oldest input frame.
SL_RESAMPLER_INLINE Resampler::Taps Resampler::next_taps() const {
    return {table_.data() + size_t{row_} * width * 2, static_cast<float>(rest_) / static_cast<float>(out_rate_),
            static_cast<size_t>(position_ - (taps_per_side - 1))};
}

// On by in_rate_ / out_rate_ input samples, the fraction kept exactly as phases rows and a rest.
SL_RESAMPLER_INLINE void Resampler::advance() {
    rest_ += step_rest_;
    if (rest_ >= out_rate_) {
        rest_ -= out_rate_;
        ++row_;
    }
    row_ += step_row_;
    position_ += row_ / phases;
    row_ %= phases;
}

uint32_t Resampler::outputs(float* out) {
    uint32_t written = 0;
    for (; position_ + taps_per_side < buffered_; ++written, advance()) {
        const Taps at = next_taps();
        taps(at.row, at.blend, history_.data() + at.first, stride_, channels_, out + size_t{written} * channels_);
    }
    return written;
}

#if defined(SL_RESAMPLER_LANES)
// Blocks of Lanes::lanes / count outputs side by side, in the order of the frames they make; the last outputs, fewer
// than a block, one at a time.
template <class Lanes, uint32_t count>
uint32_t Resampler::outputs_in_lanes(float* out) {
    static_assert(count == 1 || count == 2);
    constexpr uint32_t block = Lanes::lanes / count;
    uint32_t written = 0;
    for (;;) {
        const float* rows[block];
        float blends[block];
        const float* xs[block];
        uint32_t n = 0;
        for (; n < block && position_ + taps_per_side < buffered_; ++n, advance()) {
            const Taps at = next_taps();
            rows[n] = at.row;
            blends[n] = at.blend;
            xs[n] = history_.data() + at.first;
        }
        if (n < block) {
            for (uint32_t k = 0; k < n; ++k)
                taps(rows[k], blends[k], xs[k], stride_, count, out + size_t{written + k} * count);
            return written + n;
        }
        Lanes::template sums<count>(rows, blends, xs, stride_, out + size_t{written} * count);
        written += block;
    }
}
#endif

void set_lanes_hook(bool four) { four_lanes.store(four, std::memory_order_relaxed); }

uint32_t Resampler::process(const float* in, uint32_t frames, float* out) {
    if (in_rate_ == out_rate_) {
        std::memcpy(out, in, size_t{frames} * channels_ * sizeof(float));
        return frames;
    }
    const size_t total_samples = size_t{frames} * channels_;
    bool all_zero = true;
    for (size_t i = 0; i < total_samples; ++i) {
        if (in[i] != 0.0f) {
            all_zero = false;
            break;
        }
    }
    if (all_zero && silent_frames_ >= width) {
        buffered_ += frames;
        uint32_t written = 0;
        for (; position_ + taps_per_side < buffered_; ++written, advance()) {}
        if (written)
            std::memset(out, 0, size_t{written} * channels_ * sizeof(float));
        const auto drop = static_cast<uint32_t>(position_ - (taps_per_side - 1));
        if (drop) {
            buffered_ -= drop;
            position_ -= drop;
        }
        return written;
    }
    for (uint32_t c = 0; c < channels_; ++c) {
        float* to = history_.data() + size_t{c} * stride_ + buffered_;
        for (uint32_t i = 0; i < frames; ++i)
            to[i] = in[size_t{i} * channels_ + c];
    }
    buffered_ += frames;

    uint32_t written;
#if defined(SL_RESAMPLER_LANES)
    if (channels_ == 2)
        written = avx_ ? outputs_in_lanes<Avx, 2>(out) : outputs_in_lanes<Sse, 2>(out);
    else if (channels_ == 1)
        written = avx_ ? outputs_in_lanes<Avx, 1>(out) : outputs_in_lanes<Sse, 1>(out);
    else
#endif
        written = outputs(out);

    // Keep only the frames from the oldest the next output needs.
    const auto drop = static_cast<uint32_t>(position_ - (taps_per_side - 1));
    if (drop) {
        for (uint32_t c = 0; c < channels_; ++c) {
            float* h = history_.data() + size_t{c} * stride_;
            std::memmove(h, h + drop, size_t{buffered_ - drop} * sizeof(float));
        }
        buffered_ -= drop;
        position_ -= drop;
    }
    if (all_zero) {
        silent_frames_ = std::min<uint32_t>(width, silent_frames_ + frames);
        if (silent_frames_ >= width)
            std::memset(history_.data(), 0, history_.size() * sizeof(float));
    } else {
        silent_frames_ = 0;
    }
    return written;
}

} // namespace sonar::audio
