// SPDX-License-Identifier: GPL-3.0-or-later
// The console SDK's aux effects (audio.h, Effects), written from the behavior of its AXFX library as decomps show it:
// reverb_std.c, reverb_hi.c, reverb_hi_4ch.c, chorus.c and delay.c. Nothing of it is copied, since sonarlib holds no
// Nintendo code or data; the chorus's interpolation table is the DSP coefficient ROM's second bank (polyphase.hpp), the
// one the SDK's table holds. Samples are in the SDK's 16-bit units, 32768 to a float's 1.0. Where the SDK fused a
// multiply and an add, so does this; where it rounded to an integer, so does this.
#include "audio/polyphase.hpp"
#include "audio/voice.hpp"

#include <sonar/audio.h>
#include <sonar/base/sized.h>
#include <sonar/base/memory.hpp>
#include <sonar/base/vector.hpp>

#include <cmath>
#include <cstring>

namespace sonar::audio::effects {

constexpr float scale = 32768.0f;
constexpr uint32_t sdk_rate = 32000;
constexpr uint32_t max_channels = 4;

// Samples at `rate` for `samples` at the SDK's 32 kHz, at least `least`.
uint32_t at_rate(uint64_t samples, uint32_t rate, uint32_t least) {
    const uint64_t scaled = rate == sdk_rate ? samples : (samples * rate + sdk_rate / 2) / sdk_rate;
    return static_cast<uint32_t>(scaled < least ? least : scaled);
}

// The reverbs' delay line: what was written `lag` samples ago comes back, and `last` keeps it for the next sample.
// Its ring is lag + 2 long, read two past where it writes, as the SDK's was.
struct DelayLine {
    Vector<float> data;
    uint32_t in = 0;
    uint32_t out = 2;
    float last = 0.0f;

    bool init(uint32_t lag) { return data.resize(size_t{lag} + 2, 0.0f); }
    void put(float value) {
        const auto size = static_cast<uint32_t>(data.size());
        data[in] = value;
        if (++in == size)
            in = 0;
        last = data[out];
        if (++out == size)
            out = 0;
    }
    // An allpass of coefficient g on this line.
    float allpass(float x, float g) {
        const float w = std::fma(g, last, x);
        const float y = std::fma(-g, w, last);
        put(w);
        return y;
    }
};

// Both reverbs. Each channel: a pre-delay, combs in parallel, then allpasses with a one-pole low-pass after the
// first (standard) or second (high quality), and the wet and dry mixed.
class Reverb {
  public:
    bool init(const sl_audio_effect_desc& desc, uint32_t rate) {
        hi_ = desc.type == SL_AUDIO_EFFECT_REVERB_HI;
        static constexpr uint32_t comb_lags[3] = {1789, 1999, 2333};
        static constexpr uint32_t allpass_lags[2] = {433, 149};
        static constexpr uint32_t last_lags[max_channels] = {47, 73, 67, 71}; // the high quality's third allpass
        combs_ = hi_ ? 3 : 2;
        allpasses_ = hi_ ? 3 : 2;
        for (uint32_t c = 0; c < max_channels; ++c) {
            Channel& channel = channels_[c];
            for (uint32_t i = 0; i < combs_; ++i) {
                const uint32_t lag = at_rate(comb_lags[i], rate, 1);
                if (!channel.combs[i].init(lag))
                    return false;
                comb_coefs_[i] = std::pow(10.0f, static_cast<float>(-3 * static_cast<int32_t>(lag)) /
                                                     (static_cast<float>(rate) * desc.time));
            }
            for (uint32_t i = 0; i < allpasses_; ++i)
                if (!channel.allpasses[i].init(at_rate(i < 2 ? allpass_lags[i] : last_lags[c], rate, 1)))
                    return false;
        }
        coloration_ = desc.coloration;
        damping_ = 1.0f - (0.05f + 0.8f * (desc.damping < 0.05f ? 0.05f : desc.damping));
        if (rate != sdk_rate) {
            // The same pole in time, and the same gain at DC.
            const float pole = std::pow(damping_, static_cast<float>(sdk_rate) / static_cast<float>(rate));
            lowpass_gain_ *= (1.0f - pole) / (1.0f - damping_);
            damping_ = pole;
        }
        wet_ = desc.mix * 0.6f;
        dry_ = 0.6f - wet_;
        crosstalk_ = hi_ ? desc.crosstalk : 0.0f;
        // The standard reverb's ring is one short of its time, and under two samples it has none. The high
        // quality's never moves: the SDK keeps its position in the line itself and reads it back from where it
        // started, so any pre-delay is one sample.
        const auto predelay = static_cast<int32_t>(static_cast<float>(rate) * desc.predelay);
        predelay_ = hi_ ? (predelay != 0 ? 1 : 0) : (predelay > 1 ? static_cast<uint32_t>(predelay) - 1 : 0);
        for (Channel& channel : channels_)
            if (predelay_ && !channel.predelay.resize(predelay_, 0.0f))
                return false;
        return true;
    }

    void process(float* const* channels, uint32_t count, uint32_t frames) {
        if (count >= 2 && count < 4 && crosstalk_ != 0.0f)
            cross(channels[0], channels[1], frames);
        for (uint32_t c = 0; c < count; ++c)
            run(channels_[c], channels[c], frames);
    }

  private:
    struct Channel {
        DelayLine combs[3];
        DelayLine allpasses[3];
        float lowpass = 0.0f;
        Vector<float> predelay;
        uint32_t at = 0;
    };

    // Left and right each take a share of the other, rounded to the nearest sample.
    void cross(float* left, float* right, uint32_t frames) const {
        const float share = 0.5f * crosstalk_;
        const float keep = 1.0f - share;
        for (uint32_t i = 0; i < frames; ++i) {
            const float l = left[i] * scale;
            const float r = right[i] * scale;
            const float new_l = l * keep + r * share;
            const float new_r = l * share + r * keep;
            left[i] = std::nearbyint(new_l) / scale;
            right[i] = std::nearbyint(new_r) / scale;
        }
    }

    void run(Channel& channel, float* samples, uint32_t frames) const {
        for (uint32_t i = 0; i < frames; ++i) {
            const float x = samples[i] * scale;
            float v = x;
            if (predelay_) {
                v = channel.predelay[channel.at];
                channel.predelay[channel.at] = x;
                if (++channel.at == predelay_)
                    channel.at = 0;
            }
            float y = 0.0f;
            for (uint32_t k = 0; k < combs_; ++k) {
                DelayLine& comb = channel.combs[k];
                comb.put(std::fma(comb_coefs_[k], comb.last, v));
                y = k ? y + comb.last : comb.last;
            }
            y = channel.allpasses[0].allpass(y, coloration_);
            if (hi_)
                y = channel.allpasses[1].allpass(y, coloration_);
            channel.lowpass = std::fma(damping_, channel.lowpass, y * lowpass_gain_);
            y = channel.allpasses[hi_ ? 2 : 1].allpass(channel.lowpass, coloration_);
            samples[i] = std::trunc(std::fma(wet_, y, dry_ * x)) / scale;
        }
    }

    bool hi_ = false;
    uint32_t combs_ = 2;
    uint32_t allpasses_ = 2;
    Channel channels_[max_channels];
    float comb_coefs_[3] = {};
    float coloration_ = 0.0f;
    float damping_ = 0.0f;
    float lowpass_gain_ = 0.3f;
    float wet_ = 0.0f;
    float dry_ = 0.0f;
    float crosstalk_ = 0.0f;
    uint32_t predelay_ = 0;
};

// The chorus. Each block goes into a ring three frames long, which is read back behind where it was written by a
// delay that changes speed once a block: the read position steps by 1 + or - the sweep's offset, in 16.16 then 32
// bits of fraction, the offset's sign flipping each period. Each sample is the four ring samples at the position,
// weighted by its fraction's phase of the interpolation table.
class Chorus {
  public:
    bool init(const sl_audio_effect_desc& desc, uint32_t rate) {
        int16_t coefs[polyphase_size];
        if (desc.polyphase_coefs)
            std::memcpy(coefs, desc.polyphase_coefs, sizeof coefs);
        else
            polyphase_default(coefs);
        for (uint32_t i = 0; i < polyphase_phases * 4; ++i)
            table_[i] = static_cast<float>(coefs[polyphase_phases * 4 + i]) / scale;
        size_ = at_rate(480, rate, 4);
        if (!ring_.resize(size_t{size_} * max_channels, 0.0f))
            return false;
        // The SDK reads (base_delay - 5) ms behind the start of the block it last wrote.
        const auto lag = static_cast<uint32_t>(uint64_t{desc.base_delay - 5} * rate / 1000) % size_;
        position_ = (size_ - lag) % size_;
        period_ = ((desc.period / 5) + 1) & ~1u;
        count_ = period_ >> 1;
        offset_ = static_cast<int32_t>((desc.variation << 16) / (period_ * 5));
        return true;
    }

    void process(float* const* channels, uint32_t count, uint32_t frames) {
        for (uint32_t c = 0; c < count; ++c) {
            float* ring = ring_.data() + size_t{c} * size_;
            uint32_t at = written_;
            for (uint32_t i = 0; i < frames; ++i) {
                ring[at] = channels[c][i] * scale;
                if (++at == size_)
                    at = 0;
            }
        }
        const uint32_t step = static_cast<uint32_t>((offset_ >> 16) + 1);
        const uint32_t fraction = static_cast<uint32_t>(offset_ & 0xffff) << 16;
        if (--count_ == 0) {
            count_ = period_;
            offset_ = -offset_;
        }
        uint32_t position = position_;
        uint32_t phase = phase_;
        for (uint32_t c = 0; c < count; ++c) {
            const float* ring = ring_.data() + size_t{c} * size_;
            position = position_;
            phase = phase_;
            float h[4] = {history_[c][0], history_[c][1], history_[c][2], ring[position]};
            float* out = channels[c];
            for (uint32_t i = 0; i < frames; ++i) {
                const float* t = table_ + (phase >> 25) * 4;
                float y = h[0] * t[0];
                y = std::fma(h[1], t[1], y);
                y = std::fma(h[2], t[2], y);
                y = std::fma(h[3], t[3], y);
                out[i] = std::trunc(y) / scale;
                const uint32_t next = phase + fraction;
                for (uint32_t s = step + (next < phase ? 1u : 0u); s; --s) {
                    if (++position == size_)
                        position = 0;
                    h[0] = h[1];
                    h[1] = h[2];
                    h[2] = h[3];
                    h[3] = ring[position];
                }
                phase = next;
            }
            for (uint32_t k = 0; k < 3; ++k)
                history_[c][k] = std::trunc(h[k]);
        }
        position_ = position;
        phase_ = phase;
        written_ = static_cast<uint32_t>((uint64_t{written_} + frames) % size_);
    }

  private:
    float table_[polyphase_phases * 4];
    Vector<float> ring_; // max_channels rings of size_
    uint32_t size_ = 0;
    uint32_t written_ = 0;  // where the next block goes
    uint32_t position_ = 0; // the read position's whole samples
    uint32_t phase_ = 0;    // and its fraction
    float history_[max_channels][3] = {};
    uint32_t period_ = 0; // blocks between the offset's flips; the first comes half way
    uint32_t count_ = 0;
    int32_t offset_ = 0;
};

// The delay: each channel's ring, as long as the delay, gives back what went in that long ago, then takes the
// input plus the feedback's share of it.
class Echo {
  public:
    bool init(const sl_audio_effect_desc& desc, uint32_t rate) {
        for (uint32_t c = 0; c < max_channels; ++c) {
            const uint32_t from = c < 3 ? c : 2;
            const uint32_t frames = (((desc.delay[from] - 5) << 5) + 159) / 160;
            if (!channels_[c].ring.resize(at_rate(uint64_t{frames} * 160, rate, 1), 0.0f))
                return false;
            channels_[c].feedback = static_cast<float>((desc.feedback[from] << 7) / 100);
            channels_[c].output = static_cast<float>((desc.output[from] << 7) / 100);
        }
        return true;
    }

    void process(float* const* channels, uint32_t count, uint32_t frames) {
        for (uint32_t c = 0; c < count; ++c) {
            Channel& channel = channels_[c];
            const auto size = static_cast<uint32_t>(channel.ring.size());
            float* samples = channels[c];
            for (uint32_t i = 0; i < frames; ++i) {
                const float echo = channel.ring[channel.at];
                channel.ring[channel.at] = samples[i] * scale + std::floor(echo * channel.feedback / 128.0f);
                samples[i] = std::floor(echo * channel.output / 128.0f) / scale;
                if (++channel.at == size)
                    channel.at = 0;
            }
        }
    }

  private:
    struct Channel {
        Vector<float> ring;
        uint32_t at = 0;
        float feedback = 0.0f; // of 128
        float output = 0.0f;
    };
    Channel channels_[max_channels];
};

bool valid(const sl_audio_effect_desc& d) {
    const uint32_t rate = d.rate ? d.rate : sdk_rate;
    if (rate < 8000 || rate > 192000)
        return false;
    switch (raw(d.type)) {
    case SL_AUDIO_EFFECT_REVERB_STD:
    case SL_AUDIO_EFFECT_REVERB_HI:
        // Written so a NaN fails each.
        return d.coloration >= 0.0f && d.coloration <= 1.0f && d.time >= 0.01f && d.time <= 10.0f && d.mix >= 0.0f &&
               d.mix <= 1.0f && d.damping >= 0.0f && d.damping <= 1.0f && d.predelay >= 0.0f && d.predelay <= 0.1f &&
               (d.type == SL_AUDIO_EFFECT_REVERB_STD || (d.crosstalk >= 0.0f && d.crosstalk <= 1.0f));
    case SL_AUDIO_EFFECT_CHORUS:
        return d.base_delay >= 5 && d.base_delay <= 15 && d.variation <= 5 && d.period >= 500 && d.period <= 10000;
    case SL_AUDIO_EFFECT_DELAY:
        for (uint32_t c = 0; c < 3; ++c)
            if (d.delay[c] < 10 || d.delay[c] > 5000 || d.feedback[c] > 100 || d.output[c] > 100)
                return false;
        return true;
    }
    return false;
}

} // namespace sonar::audio::effects

struct sl_audio_effect {
    sl_audio_effect_type type;
    uint32_t rate;
    sonar::audio::effects::Reverb reverb;
    sonar::audio::effects::Chorus chorus;
    sonar::audio::effects::Echo echo;
};

sl_result sl_audio_effect_create(const sl_audio_effect_desc* desc, sl_audio_effect** effect) {
    using namespace sonar::audio::effects;
    if (!effect)
        return SL_ERROR_INVALID_ARGUMENT;
    *effect = nullptr;
    sl_audio_effect_desc scratch;
    if (!desc || !(desc = SL_SIZED_READ(sl_audio_effect_desc, desc, &scratch)) || !valid(*desc))
        return SL_ERROR_INVALID_ARGUMENT;
    auto* made = sonar::mem_new<sl_audio_effect>();
    if (!made)
        return SL_ERROR_OUT_OF_MEMORY;
    made->type = desc->type;
    made->rate = desc->rate ? desc->rate : sdk_rate;
    bool ok = false;
    switch (desc->type) {
    case SL_AUDIO_EFFECT_REVERB_STD:
    case SL_AUDIO_EFFECT_REVERB_HI: ok = made->reverb.init(*desc, made->rate); break;
    case SL_AUDIO_EFFECT_CHORUS: ok = made->chorus.init(*desc, made->rate); break;
    case SL_AUDIO_EFFECT_DELAY: ok = made->echo.init(*desc, made->rate); break;
    }
    if (!ok) {
        sonar::mem_delete(made);
        return SL_ERROR_OUT_OF_MEMORY;
    }
    *effect = made;
    return SL_OK;
}

void sl_audio_effect_destroy(sl_audio_effect* effect) { sonar::mem_delete(effect); }

void sl_audio_effect_process(void* user, float* const* channels, uint32_t channel_count, uint32_t frames,
                             uint32_t rate) {
    using namespace sonar::audio::effects;
    auto* effect = static_cast<sl_audio_effect*>(user);
    const uint32_t count = effect && rate == effect->rate ? (channel_count < max_channels ? channel_count : 4) : 0;
    for (uint32_t c = count; c < channel_count; ++c)
        std::memset(channels[c], 0, size_t{frames} * sizeof(float));
    if (!count)
        return;
    switch (effect->type) {
    case SL_AUDIO_EFFECT_REVERB_STD:
    case SL_AUDIO_EFFECT_REVERB_HI: effect->reverb.process(channels, count, frames); break;
    case SL_AUDIO_EFFECT_CHORUS: effect->chorus.process(channels, count, frames); break;
    case SL_AUDIO_EFFECT_DELAY: effect->echo.process(channels, count, frames); break;
    }
}
