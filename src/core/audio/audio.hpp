// SPDX-License-Identifier: GPL-3.0-or-later
// The audio module (include/sonar/audio.h): the voice engine's slots, the mixer and the frame loop.
//
// Voices. A fixed array of max_voices slots, addressed by generational ids (handle_pool.hpp's packing). One mutex
// covers every slot and is held for the whole mix, so a change made between two mixes is in place when the next one
// starts, and a voice whose source changes or is destroyed never reads its old data once the call returns. Each slot
// keeps the state its voice was left in by the last mix apart from its working state, so sl_voice_get_state shows
// no change before it is mixed.
//
// Frames. A frame runs the frame callback, then mixes every running voice into the buses with the lock held, then
// resamples the main bus's left and right, clamped, to the output rate and hands them to the capture callback. In
// Liberty the voices mix at the output rate, and the frame's output samples are those its console samples end:
// frame n ends at floor((n + 1) * frame_samples * output_rate / console_rate).
// Neither callback runs with the lock held, so both may call the voice functions.
//
// Changes within a frame. A change at a sample waits in a pool of eight per voice, engine-wide, on its slot's list in
// order of sample and then of the call; the next mix splits the voice's frame at each, mixing up to its sample and
// then applying it, and gives the pool back. Release gives a slot's list back at once.
//
// Buses. Frame k's aux step, just before its frame callback and in the same context, runs each aux bus's effect on what
// mix k - 2 sent the bus, and queues the result; mix k adds the queue's next samples to the main bus. Each bus keeps
// two frames' sends, by frame parity, and a return Delay primed with two frames of silence: exactly two frames in
// Exact, and in Liberty the most two frames hold, ceil(2 * frame_samples * output_rate / console_rate), so the queue
// never runs dry and the lag is fixed. A mix with no effect on a bus, or with a mode it did not have, starts the bus
// over. The surround fold and the rear channels are a frame's Delay in the same way.
//
// Pacing. sl_audio_step runs frames on its caller. With SL_AUDIO_PACE_DEVICE, the audio thread runs one whenever
// the sink has less than latency_frames' worth queued, or than the device takes at a time, and otherwise sleeps half
// a frame. The device sink's queue is the platform's (platform.hpp, Audio). The null sink keeps a clock: it has
// played the output rate's worth of frames per second since it last ran dry, and what it was given beyond that is
// queued. With SL_AUDIO_PACE_ALARM, an os alarm on the system time base, which the game's clock offset never moves,
// runs each frame in interrupt context and arms itself for the next: frame n ends at floor(n * frame_samples * hz /
// console_rate) ticks after init.
//
// Interrupt context. With os started and device pacing, the frame callback runs from an os interrupt the audio thread
// raises; it then waits on wake_ until the callback is done or the engine stops. stop() removes the interrupt or the
// alarm while holding the CPU, so none of the engine's callbacks is running or runs later.
#pragma once

#include "audio/delay.hpp"
#include "audio/resampler.hpp"
#include "audio/voice.hpp"

#include <sonar/dev/audio.h>
#include <sonar/hash.h>
#include <sonar/base/vector.hpp>
#include <sonar/os.h>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace sonar::audio {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // structure was padded due to alignment specifier: holds alignas(64) sl_hash_state
#endif
class Engine {
  public:
    Engine() = default;
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Fills its rates and callbacks from a checked desc, allocates its slots and buses, and starts the audio thread
    // when pacing calls for it.
    sl_result init(const sl_audio_desc& desc);
    // Lets the audio thread finish its frame and joins it. Before shutdown, so its callbacks still reach the voices.
    void stop();

    sl_result step(uint32_t frames);
    uint64_t frame_count() const { return frames_.load(); }
    bool has_device() const { return device_; }
    sl_audio_mix_stats mix_stats();

    sl_voice voice_create();
    sl_voice voice_acquire(uint32_t priority, sl_voice_stolen_fn stolen, void* user);
    void voice_destroy(sl_voice voice);
    sl_result voice_set_priority(sl_voice voice, uint32_t priority);
    sl_result voice_set_source(sl_voice voice, const sl_voice_source& source);
    sl_result voice_set_params(sl_voice voice, const sl_voice_params& params);
    sl_result voice_run(sl_voice voice, bool run);
    sl_result voice_get_state(sl_voice voice, sl_voice_state& state);
    sl_result voice_set_params_at(sl_voice voice, uint32_t sample, const sl_voice_params& params, uint32_t keep);
    sl_result voice_run_at(sl_voice voice, uint32_t sample, bool run);
    sl_result voice_set_loop(sl_voice voice, const sl_voice_loop& loop);
    sl_result set_bus_start(uint32_t send, sl_voice_ramp ramp);
    void set_mode(uint32_t mode) { mode_.store(mode); }
    void set_aux(uint32_t bus, sl_audio_aux_fn fn, void* user);

  private:
    struct Slot {
        uint32_t generation = 1;
        bool alive = false;
        VoiceMix mix;
        sl_voice_state state{}; // as the last mix left it
        // 0 for a voice that is never taken; else which voice is taken first, the lowest priority's lowest order.
        uint32_t priority = 0;
        uint64_t order = 0;
        sl_voice_stolen_fn stolen = nullptr;
        void* stolen_user = nullptr;
        uint32_t changes = no_change; // its first change at a sample, in changes_
        bool state_dirty = false;     // mix state changed since state was last mirrored
    };

    static constexpr uint32_t no_change = ~0u;
#if defined(SL_PLATFORM_CONSOLE)
    static constexpr uint32_t changes_per_voice = 6;
#else
    static constexpr uint32_t changes_per_voice = 8;
#endif

    // A change at a sample of the next frame, on its slot's list or, unused, on the free list.
    struct Change {
        enum class Kind : uint32_t { params, start, stop };
        uint32_t next = no_change;
        uint32_t sample = 0;
        Kind kind = Kind::params;
        uint32_t keep = 0; // SL_VOICE_KEEP_*
        sl_voice_params block{};
    };

    static constexpr uint32_t aux_channels = 4;

    // An aux bus's effect, and its working state.
    struct AuxBus {
        sl_audio_aux_fn fn = nullptr; // needs aux_mutex_
        void* user = nullptr;
        Vector<float> sends;         // two frames, by parity, of aux_channels channels of max_count_
        uint32_t count[2] = {};      // each frame's samples
        uint32_t channels[2] = {};   // and channels
        bool sent[2] = {};           // the frame was mixed with the effect, and its step has not run
        Delay returns[aux_channels]; // what the effect returned, for mix k from mix k - 2
        bool live = false;           // the last mix sent to it
        uint32_t return_active = 0;  // frames until returns[] is guaranteed silent (written by run_aux, read by mix)
    };

    // The live slot `voice` names, or null. Needs voices_.
    Slot* find(sl_voice voice);
    // With voices_ held: a free slot's index, or the slots' count with none free; and a slot made a new voice.
    uint32_t free_slot() const;
    sl_voice claim(uint32_t index);
    void release(Slot& slot);
    // With voices_ held: puts a change on the slot's list, SL_ERROR_OUT_OF_MEMORY with the pool used up; and gives
    // the slot's list back to the pool.
    sl_result queue(Slot& slot, const Change& change);
    void drop_changes(Slot& slot);
    // With voices_ held: mirrors a slot's working mix state into its published readback state, and marks a slot dirty.
    void mark_dirty(Slot& slot);
    void sync_slot_state(Slot& slot);
    // One slot's frame, split at its changes, which it gives back. Needs voices_.
    void mix_slot(Slot& slot, uint32_t count, float* const* buses);
    // One frame's mix of `count` samples into output_: the voices, the aux sends and returns, and the output stage
    // in `mode`, with the effects on each bus `with_aux`. Needs voices_.
    void mix(uint64_t frame, uint32_t count, uint32_t mode, const bool* with_aux);
    // Mix's aux sends and returns, and the output stage.
    void mix_buses(uint64_t frame, uint32_t count, uint32_t mode, const bool* with_aux, float* const* buses);
    // The aux step for frame `frame`: each bus's effect on mix frame - 2's sends, called only when `call`; queues
    // silence in its place otherwise.
    void run_aux(uint64_t frame, bool call);
    // The aux step and the frame callback.
    void run_callbacks(uint64_t frame, bool call_aux);
    // The samples frame `frame` mixes: frame_samples, or in Liberty its share of the output.
    uint32_t frame_count_of(uint64_t frame) const;
    // One frame: the frame callback, the mix, the resampler, the sink and the capture callback. Needs stepping_.
    // False when the frame callback's interrupt never ran: the engine stopped, or os did.
    bool run_frame();
    // Raises the frame callback's interrupt and waits for it to run.
    bool interrupt_frame();
    static void on_interrupt(void* user);
    static void on_alarm(void* user, sl_os_alarm alarm);
    // Arms the alarm for the end of the next frame.
    void arm_alarm();
    void thread_main();
    // Output frames the sink has queued, and adds resampled_'s first `frames` to it.
    uint64_t sink_queued();
    void sink_put(const float* samples, uint32_t frames);
    // Adds `frames` interleaved stereo output frames to the mix statistics.
    void count_output(const float* samples, uint32_t frames);

    sl_audio_desc desc_{};
    std::mutex voices_;
    Vector<Slot> slots_;
    uint32_t high_slot_ = 0;   // one past the highest alive slot index, so idle mixes skip unused tail slots
    uint32_t dirty_slots_ = 0; // alive slots whose published state needs mirroring on the next mix
    uint32_t next_slot_ = 0;   // where the next create starts looking, so freed slots come back last
    uint64_t orders_ = 0;      // priorities given so far
    MixSetup setup_;
    Vector<float> polyphase_;     // the polyphase weights, polyphase_size
    Vector<float> sinc_;          // the Liberty kernel (allocated only in SL_AUDIO_TIER_LIBERTY)
    Vector<float> liberty_rings_; // per-voice sinc_history rings (allocated only in SL_AUDIO_TIER_LIBERTY)
    uint32_t max_count_ = 0;      // the most samples a frame mixes
    Vector<float> buses_;         // SL_VOICE_SEND_COUNT buses of max_count_
    Vector<Change> changes_;      // changes_per_voice for each slot
    uint32_t free_change_ = no_change;
    // The buses' starts for the next mix, and which are set; need voices_.
    sl_voice_ramp bus_start_[SL_VOICE_SEND_COUNT] = {};
    uint32_t bus_starts_ = 0;
    Vector<float> scratch_;
    Vector<float> fill_;   // what a fill source gives, fill_capacity floats
    Vector<float> output_; // interleaved left and right
    Resampler resampler_;
    Vector<float> resampled_; // output_ at the output rate
    std::mutex aux_mutex_;    // the effects, held while one runs
    AuxBus aux_[2];
    std::atomic<uint32_t> effects_{0}; // the buses with an effect
    std::atomic<uint32_t> mode_{SL_AUDIO_MODE_STEREO};
    uint32_t mixed_mode_ = SL_AUDIO_MODE_STEREO; // the last mix's
    Delay surround_;                             // the main surround channel, a frame late
    Delay rear_[2];                              // Dolby Pro Logic II's rear left and right, a frame late
    std::mutex stepping_;                        // one frame at a time
    std::atomic<uint64_t> frames_{0};
    std::mutex stats_mutex_;  // the mix statistics
    uint64_t out_frames_ = 0; // needs stats_mutex_
    uint64_t loud_frames_ = 0;
    sl_hash_state hash_{};

    std::thread thread_; // the audio thread, with SL_AUDIO_PACE_DEVICE
    std::mutex wake_mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;    // needs wake_mutex_
    bool interrupted_ = false; // the frame callback's interrupt has run; needs wake_mutex_
    sl_os_irq irq_{};          // the frame callback's, with os and device pacing
    bool irq_failed_ = false;  // a raise failed, and was logged
    sl_os_alarm alarm_{};      // with SL_AUDIO_PACE_ALARM
    uint64_t alarm_start_ = 0; // the system time base at init
    uint64_t hz_ = 0;          // the time base's rate
    uint64_t target_ = 0;      // the output frames to keep queued

    bool device_ = false;        // the platform's audio device is open
    uint32_t device_frames_ = 0; // what it takes at a time
    bool device_failed_ = false; // a put failed, and was logged
    // The null sink's clock: the output frames given it since start_ns_, when it last ran dry. Audio thread.
    uint64_t null_start_ns_ = 0;
    uint64_t null_written_ = 0;
    uint32_t fold_active_frames_ = 0; // frames left until surround_/rear_ 1-frame delays are guaranteed silent
};
#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace sonar::audio

namespace sonar {

// The library's audio, for sl_shutdown.
void audio_shutdown();

} // namespace sonar
