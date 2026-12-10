// SPDX-License-Identifier: GPL-3.0-or-later
// One channel delayed by a fixed number of samples: what goes in comes out `lag` samples later, after silence. The
// engine delays the aux buses' returns and the surround fold with it. A ring of samples, put to, taken from and reset
// by blocks: at most two copies or loops a call. Allocates only in init.
#pragma once

#include <sonar/base/vector.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace sonar::audio {

class Delay {
  public:
    // Room for the lag and `most` samples beyond it, the most one put adds before the next take.
    [[nodiscard]] bool init(uint32_t lag, uint32_t most) {
        lag_ = lag;
        if (!ring_.resize(size_t{lag} + most))
            return false;
        reset_ = false;
        reset();
        return true;
    }

    // Back to `lag` samples of silence; nothing to do when nothing was put or taken since the last reset.
    void reset() {
        if (reset_)
            return;
        head_ = 0;
        size_ = ring_.empty() ? 0 : lag_;
        if (size_)
            std::memset(ring_.data(), 0, size_ * sizeof(float));
        reset_ = true;
    }

    // Appends `count` samples; past its room, the rest are dropped.
    void put(const float* in, uint32_t count) {
        const size_t room = ring_.size() - size_, n = count < room ? count : room;
        if (n == 0)
            return;
        reset_ = false;
        size_t tail = head_ + size_;
        if (tail >= ring_.size())
            tail -= ring_.size();
        const size_t first = n < ring_.size() - tail ? n : ring_.size() - tail;
        std::memcpy(ring_.data() + tail, in, first * sizeof(float));
        if (n > first)
            std::memcpy(ring_.data(), in + first, (n - first) * sizeof(float));
        size_ += n;
    }

    // Takes the next `count` samples, times `gain`, and adds them to `out`; past what it holds, silence.
    void take_add(float* out, uint32_t count, float gain) {
        const size_t n = count < size_ ? count : size_;
        if (n == 0)
            return;
        reset_ = false;
        const size_t first = n < ring_.size() - head_ ? n : ring_.size() - head_;
        const float* a = ring_.data() + head_;
        for (size_t i = 0; i < first; ++i)
            out[i] += gain * a[i];
        const float* b = ring_.data();
        float* rest = out + first;
        for (size_t i = 0; i < n - first; ++i)
            rest[i] += gain * b[i];
        head_ += n;
        if (head_ >= ring_.size())
            head_ -= ring_.size();
        size_ -= n;
    }

    // Discards the next `count` samples without mixing them into a buffer.
    void drop(uint32_t count) {
        const size_t n = count < size_ ? count : size_;
        if (n == 0)
            return;
        reset_ = false;
        head_ += n;
        if (head_ >= ring_.size())
            head_ -= ring_.size();
        size_ -= n;
    }

  private:
    Vector<float> ring_;
    size_t head_ = 0; // the oldest sample's place
    size_t size_ = 0; // the samples held
    uint32_t lag_ = 0;
    bool reset_ = false; // as reset() left it
};

} // namespace sonar::audio
