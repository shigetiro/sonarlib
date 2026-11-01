// One channel delayed by a fixed number of samples (audio.md, Buses): what goes in comes out `lag` samples later,
// after silence. The engine delays the aux buses' returns and the surround fold with it. Allocates only in init.
#pragma once

#include <sonar/base/ring_buffer.hpp>

#include <cstdint>

namespace sonar::audio {

class Delay {
  public:
    // Room for the lag and `most` samples beyond it, the most one put adds before the next take.
    [[nodiscard]] bool init(uint32_t lag, uint32_t most) {
        lag_ = lag;
        if (!ring_.init(size_t{lag} + most))
            return false;
        reset();
        return true;
    }

    // Back to `lag` samples of silence.
    void reset() {
        ring_.clear();
        for (uint32_t i = 0; i < lag_; ++i)
            (void)ring_.push(0.0f);
    }

    // Appends `count` samples; past its room, the rest are dropped.
    void put(const float* in, uint32_t count) {
        for (uint32_t i = 0; i < count; ++i)
            (void)ring_.push(in[i]);
    }

    // Takes the next `count` samples, times `gain`, and adds them to `out`; past what it holds, silence.
    void take_add(float* out, uint32_t count, float gain) {
        for (uint32_t i = 0; i < count; ++i) {
            float v;
            if (ring_.pop(v))
                out[i] += gain * v;
        }
    }

  private:
    RingBuffer<float> ring_;
    uint32_t lag_ = 0;
};

} // namespace sonar::audio
