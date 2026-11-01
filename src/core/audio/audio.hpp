// The audio module (include/sonar/audio.h): the voice engine's slots, the mixer and the frame loop.
//
// Voices. A fixed array of max_voices slots, addressed by generational ids (handle_pool.hpp's packing). One mutex
// covers every slot and is held for the whole mix, so a change made between two mixes is in place when the next one
// starts, and a voice whose source changes or is destroyed never reads its old data once the call returns. Each slot
// keeps the state its voice was left in by the last mix apart from its working state, so sl_voice_get_state shows
// no change before it is mixed.
//
// Frames. A frame runs the frame callback, then mixes every running voice into the buses with the lock held, then
// resamples the main bus's left and right, clamped, to the output rate and hands them to the capture callback.
// Neither callback runs with the lock held, so both may call the voice functions. The aux buses and the surround
// channel have no consumer yet: they are mixed and dropped, as the console dropped surround without Dolby Pro Logic II.
#pragma once

#include "audio/resampler.hpp"
#include "audio/voice.hpp"

#include <sonar/base/vector.hpp>

#include <atomic>
#include <mutex>

namespace sonar::audio {

class Engine {
  public:
    // Fills its rates and callbacks from a checked desc and allocates its slots and buses.
    sl_result init(const sl_audio_desc& desc);

    sl_result step(uint32_t frames);
    uint64_t frame_count() const { return frames_.load(); }

    sl_voice voice_create();
    void voice_destroy(sl_voice voice);
    sl_result voice_set_source(sl_voice voice, const sl_voice_source& source);
    sl_result voice_set_params(sl_voice voice, const sl_voice_params& params);
    sl_result voice_run(sl_voice voice, bool run);
    sl_result voice_get_state(sl_voice voice, sl_voice_state& state);

  private:
    struct Slot {
        uint32_t generation = 1;
        bool alive = false;
        VoiceMix mix;
        sl_voice_state state{}; // as the last mix left it
    };

    // The live slot `voice` names, or null. Needs voices_.
    Slot* find(sl_voice voice);
    // One frame's mix into output_. Needs voices_.
    void mix();

    sl_audio_desc desc_{};
    std::mutex voices_;
    Vector<Slot> slots_;
    uint32_t next_slot_ = 0; // where the next create starts looking, so freed slots come back last
    Vector<float> buses_;    // SL_VOICE_SEND_COUNT buses of frame_samples
    Vector<float> scratch_;
    Vector<float> output_; // interleaved left and right
    Resampler resampler_;
    Vector<float> resampled_; // output_ at the output rate
    std::mutex stepping_;     // one sl_audio_step at a time
    std::atomic<uint64_t> frames_{0};
};

} // namespace sonar::audio

namespace sonar {

// The library's audio, for sl_shutdown.
void audio_shutdown();

} // namespace sonar
