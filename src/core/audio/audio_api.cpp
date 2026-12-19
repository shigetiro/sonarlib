// SPDX-License-Identifier: GPL-3.0-or-later
// The C API of audio.h over the library's one Engine.
//
// Every call holds the instance for its length, as render_api.cpp's do: it counts itself in `users` before it loads
// the pointer, and a shutdown clears the pointer before it waits for `users` to reach zero.
#include "audio/audio.hpp"
#include "audio/polyphase.hpp"
#include "os/cpu.hpp"
#include "os/hold.h"
#include "os/host_thread.hpp"
#include "platform/platform.hpp"

#include <sonar/dev/audio.h>
#include <sonar/base/handle_pool.hpp>
#include <sonar/base/sized.h>
#include <sonar/base/memory.hpp>

#include <sonar/log.h>
#include <sonar/rate.h>
#include <sonar/time.h>
#include <sonar/settings.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <system_error>

namespace sonar::audio {
namespace {

// Set while this thread runs a frame, aux or capture callback, which may not step.
thread_local bool in_callback = false;
// Set while this thread runs an effect, with aux_mutex_ held.
thread_local bool in_aux = false;
// Set while this thread mixes, with voices_ held, where a fill callback may run.
thread_local bool in_mix = false;

// The floats a fill source may give at a time.
constexpr uint32_t fill_capacity = 1024;

class CallbackScope {
  public:
    CallbackScope() { in_callback = true; }
    ~CallbackScope() { in_callback = false; }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;
};

class MixScope {
  public:
    MixScope() { in_mix = true; }
    ~MixScope() { in_mix = false; }
    MixScope(const MixScope&) = delete;
    MixScope& operator=(const MixScope&) = delete;
};

class AuxScope {
  public:
    AuxScope() { in_aux = true; }
    ~AuxScope() { in_aux = false; }
    AuxScope(const AuxScope&) = delete;
    AuxScope& operator=(const AuxScope&) = delete;
};

// The device sink's gain (sl_audio_set_output_gain), kept across engines. `open` is set while a device is, so the
// gain reaches the platform only between audio_open and audio_close.
struct OutputGain {
    std::mutex mutex;
    float gain = 1.0f;
    bool open = false;
};

OutputGain& output_gain() {
    static OutputGain instance;
    return instance;
}

void set_output_gain(float gain) {
    OutputGain& out = output_gain();
    std::lock_guard lock(out.mutex);
    out.gain = gain;
    if (out.open)
        platform::audio_set_gain(gain);
}

float get_output_gain() {
    OutputGain& out = output_gain();
    std::lock_guard lock(out.mutex);
    return out.gain;
}

} // namespace

Engine::~Engine() {
    stop();
    if (device_) {
        {
            OutputGain& out = output_gain();
            std::lock_guard lock(out.mutex);
            out.open = false;
        }
        platform::audio_close();
    }
}

sl_result Engine::init(const sl_audio_desc& desc) {
    desc_ = desc;
    desc_.audio_driver = nullptr; // the caller's, read only here
    desc_.audio_device = nullptr;
    sl_hash_reset(&hash_, 0);
    if (raw(desc.sink) == SL_AUDIO_SINK_DEVICE) {
        platform::AudioDevice device{};
        if (const sl_result result =
                platform::audio_open(desc.audio_driver, desc.audio_device, 2, desc.output_rate, &device);
            result != SL_OK)
            return result;
        device_ = true;
        {
            // Before the device is given a frame.
            OutputGain& out = output_gain();
            std::lock_guard lock(out.mutex);
            out.open = true;
            platform::audio_set_gain(out.gain);
        }
        desc_.output_rate = device.rate;
        device_frames_ = device.buffer_frames;
    }
    desc_.polyphase_coefs = nullptr; // copied below
    setup_.liberty = raw(desc.tier) == SL_AUDIO_TIER_LIBERTY;
    setup_.console_per_output = static_cast<double>(desc_.console_rate) / desc_.output_rate;
    max_count_ =
        setup_.liberty
            ? static_cast<uint32_t>((uint64_t{desc_.frame_samples} * desc_.output_rate + desc_.console_rate - 1) /
                                    desc_.console_rate)
            : desc_.frame_samples;
#if !defined(SL_PLATFORM_DREAMCAST)
    if (!polyphase_.resize(polyphase_size))
        return SL_ERROR_OUT_OF_MEMORY;
#endif
    if (!slots_.resize(desc.max_voices) || !buses_.resize(size_t{max_count_} * SL_VOICE_SEND_COUNT) ||
        !scratch_.resize(max_count_) || !output_.resize(size_t{max_count_} * 2) || !fill_.resize(fill_capacity) ||
        !changes_.resize(size_t{desc.max_voices} * changes_per_voice))
        return SL_ERROR_OUT_OF_MEMORY;
    if (setup_.liberty) {
        if (!sinc_.resize(sinc_reach * sinc_resolution + 2) ||
            !liberty_rings_.resize(size_t{desc.max_voices} * sinc_history, 0.0f))
            return SL_ERROR_OUT_OF_MEMORY;
        for (uint32_t i = 0; i < desc.max_voices; ++i)
            slots_[i].mix.ring = liberty_rings_.data() + size_t{i} * sinc_history;
    }
    for (uint32_t n = static_cast<uint32_t>(changes_.size()); n-- > 0;) {
        changes_[n].next = free_change_;
        free_change_ = n;
    }
    // The aux returns lag two frames, and in Liberty the most samples two frames hold; the folds lag one.
    const uint32_t aux_lag =
        setup_.liberty
            ? static_cast<uint32_t>((uint64_t{desc_.frame_samples} * 2 * desc_.output_rate + desc_.console_rate - 1) /
                                    desc_.console_rate)
            : desc_.frame_samples * 2;
#if !defined(SL_PLATFORM_CONSOLE)
    for (AuxBus& bus : aux_) {
        if (!bus.sends.resize(size_t{max_count_} * 2 * aux_channels))
            return SL_ERROR_OUT_OF_MEMORY;
        for (Delay& delay : bus.returns)
            if (!delay.init(aux_lag, max_count_))
                return SL_ERROR_OUT_OF_MEMORY;
    }
#else
    (void)aux_lag;
#endif
    if (!surround_.init(max_count_, max_count_) || !rear_[0].init(max_count_, max_count_) ||
        !rear_[1].init(max_count_, max_count_))
        return SL_ERROR_OUT_OF_MEMORY;
#if !defined(SL_PLATFORM_DREAMCAST)
    int16_t coefs[polyphase_size];
    if (desc.polyphase_coefs)
        std::memcpy(coefs, desc.polyphase_coefs, sizeof coefs);
    else
        polyphase_default(coefs);
    for (uint32_t i = 0; i < polyphase_size; ++i)
        polyphase_[i] = static_cast<float>(coefs[i]) / 32768.0f;
    setup_.polyphase = polyphase_.data();
#else
    setup_.polyphase = nullptr;
#endif
    if (setup_.liberty) {
        sinc_table(sinc_.data());
        setup_.sinc = sinc_.data();
    } else {
        setup_.sinc = nullptr;
    }
    setup_.fill = fill_.data();
    setup_.fill_capacity = fill_capacity;
    if (!setup_.liberty) {
        if (const sl_result result = resampler_.init(desc_.console_rate, desc_.output_rate, 2, desc_.frame_samples);
            result != SL_OK)
            return result;
        if (desc_.console_rate != desc_.output_rate && !resampled_.resize(size_t{resampler_.max_output()} * 2))
            return SL_ERROR_OUT_OF_MEMORY;
    }
    target_ = std::max<uint64_t>(
        uint64_t{desc_.latency_frames} * desc_.frame_samples * desc_.output_rate / desc_.console_rate, device_frames_);
    const uint32_t pacing = raw(desc_.pacing);
    if (pacing == SL_AUDIO_PACE_DEVICE && sl_os_is_started()) {
        sl_os_irq_desc irq{};
        irq.fn = on_interrupt;
        irq.user = this;
        irq.name = "audio frame";
        irq_ = sl_os_irq_create(&irq);
        if (!irq_.id)
            return SL_ERROR_OUT_OF_MEMORY;
    }
    if (pacing == SL_AUDIO_PACE_ALARM) {
        sl_os_alarm_desc alarm{};
        alarm.fn = on_alarm;
        alarm.user = this;
        alarm.name = "audio frame";
        alarm_ = sl_os_alarm_create(&alarm);
        if (!alarm_.id)
            return SL_ERROR_OUT_OF_MEMORY;
        hz_ = sl_os_ns_to_ticks(SL_NS_PER_SECOND);
        alarm_start_ = os::system_now();
        arm_alarm();
    }
    if (pacing == SL_AUDIO_PACE_DEVICE) {
        try {
            thread_ = std::thread([this] { thread_main(); });
        } catch (const std::system_error& e) {
            SL_ERROR("audio", "cannot start the audio thread: %s", e.what());
            return SL_ERROR_UNSUPPORTED;
        }
    }
    return SL_OK;
}

void Engine::stop() {
    {
        std::lock_guard lock(wake_mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable())
        thread_.join();
    if (irq_.id || alarm_.id) {
        // Neither callback is running once the CPU is held, and neither runs again once removed.
        sl_os_hold_begin();
        sl_os_irq_destroy(irq_);
        sl_os_alarm_destroy(alarm_);
        sl_os_hold_end();
        irq_ = {};
        alarm_ = {};
    }
}

void Engine::thread_main() {
    os::host_thread_set_name("sonar audio");
    // Half a frame's time, to sleep when the sink has enough queued.
    const std::chrono::nanoseconds nap(uint64_t{desc_.frame_samples} * 500'000'000 / desc_.console_rate);
    std::unique_lock lock(wake_mutex_);
    while (!stopping_) {
        if (sink_queued() < target_) {
            lock.unlock();
            bool ran = false;
            {
                std::lock_guard step_lock(stepping_);
                ran = run_frame();
            }
            lock.lock();
            if (ran || stopping_)
                continue;
        }
        wake_.wait_for(lock, nap);
    }
}

bool Engine::interrupt_frame() {
    {
        std::lock_guard lock(wake_mutex_);
        interrupted_ = false;
    }
    if (sl_os_irq_raise(irq_) != SL_OK) {
        if (!irq_failed_) {
            irq_failed_ = true;
            SL_ERROR("audio", "cannot raise the audio frame interrupt: os stopped before audio");
        }
        return false;
    }
    std::unique_lock lock(wake_mutex_);
    wake_.wait(lock, [this] { return interrupted_ || stopping_; });
    return interrupted_;
}

void Engine::on_interrupt(void* user) {
    auto* engine = static_cast<Engine*>(user);
    engine->run_callbacks(engine->frames_.load(), true);
    {
        std::lock_guard lock(engine->wake_mutex_);
        engine->interrupted_ = true;
    }
    engine->wake_.notify_all();
}

void Engine::on_alarm(void* user, sl_os_alarm) {
    auto* engine = static_cast<Engine*>(user);
    {
        std::lock_guard step_lock(engine->stepping_);
        (void)engine->run_frame();
        // In real-time alarm pacing, a slow graphics frame (>33 ms on single-core consoles) delays alarm delivery past
        // multiple 5 ms audio ticks. Mix a bounded batch of overdue frames per wake so the hardware PCM ring stays fed
        // without starving audio when frame rate dips below 30 fps.
        if (!sl_os_is_deterministic() && engine->device_) {
            const uint64_t rate = engine->desc_.console_rate;
            const uint64_t cycle = uint64_t{engine->desc_.frame_samples} * engine->hz_;
            const uint64_t now = os::system_now();
            constexpr uint32_t max_batch = 10; // up to 50 ms of audio per wake
            for (uint32_t extra = 1; extra < max_batch; ++extra) {
                if (engine->sink_queued() >= 2 * engine->target_)
                    break;
                const uint64_t next_frame = engine->frames_.load() + 1;
                const uint64_t next_due =
                    engine->alarm_start_ + next_frame / rate * cycle + next_frame % rate * cycle / rate;
                if (next_due > now)
                    break;
                if (!engine->run_frame())
                    break;
            }
        }
    }
    engine->arm_alarm();
}

void Engine::arm_alarm() {
    // n frames take n * frame_samples * hz / console_rate ticks; split n by the rate so the product cannot overflow.
    const uint64_t frames = frames_.load() + 1;
    const uint64_t rate = desc_.console_rate;
    const uint64_t cycle = uint64_t{desc_.frame_samples} * hz_; // the ticks of `rate` frames
    const uint64_t ticks = frames / rate * cycle + frames % rate * cycle / rate;
    uint64_t due = alarm_start_ + ticks;
    if (!sl_os_is_deterministic()) {
        // In real-time mode, resync forward only when an I/O stall, suspend, or heavy frame puts the 5 ms audio alarm
        // far behind real time, avoiding a catch-up IRQ storm. On single-core consoles keep a 120 ms (24-frame) window
        // so brief frame dips never drop audio ticks; on desktop allow 500 ms (100 frames).
#if defined(SL_PLATFORM_CONSOLE)
        constexpr uint64_t catchup_frames = 24;
#else
        constexpr uint64_t catchup_frames = 100;
#endif
        const uint64_t now = os::system_now();
        const uint64_t frame_ticks = cycle / rate;
        if (due + frame_ticks * catchup_frames < now) {
            due = now + frame_ticks;
            alarm_start_ = due - ticks;
        }
    }
    (void)os::alarm_set_system(alarm_, due);
}

uint64_t Engine::sink_queued() {
    if (device_)
        return platform::audio_queued();
    const uint64_t now = sl_time_now_ns();
    const double played = static_cast<double>(now - null_start_ns_) * desc_.output_rate / 1e9;
    if (played >= static_cast<double>(null_written_)) {
        // Dry: it plays silence until it is given more, and its clock starts again then.
        null_start_ns_ = now;
        null_written_ = 0;
        return 0;
    }
    return null_written_ - static_cast<uint64_t>(played);
}

void Engine::sink_put(const float* samples, uint32_t frames) {
    if (!device_) {
        null_written_ += frames;
        return;
    }
    // On the time base, the device may play slower than frames come; dropping a frame keeps latency bounded.
    if (raw(desc_.pacing) == SL_AUDIO_PACE_ALARM && platform::audio_queued() > 2 * target_)
        return;
    if (!platform::audio_put(samples, frames) && !device_failed_) {
        device_failed_ = true;
        SL_WARN("audio", "the audio device refused the mix; dropping it");
    }
}

Engine::Slot* Engine::find(sl_voice voice) {
    const uint32_t index = handle_index(voice.id);
    if (voice.id == 0 || index >= slots_.size())
        return nullptr;
    Slot& slot = slots_[index];
    return slot.alive && slot.generation == handle_generation(voice.id) ? &slot : nullptr;
}

uint32_t Engine::free_slot() const {
    const auto count = static_cast<uint32_t>(slots_.size());
    for (uint32_t n = 0; n < count; ++n) {
        const uint32_t index = (next_slot_ + n) % count;
        if (!slots_[index].alive)
            return index;
    }
    return count;
}

sl_voice Engine::claim(uint32_t index) {
    Slot& slot = slots_[index];
    float* const ring = slot.mix.ring;
    slot.alive = true;
    slot.mix = VoiceMix{};
    slot.mix.ring = ring;
    if (ring)
        std::memset(ring, 0, sinc_history * sizeof(float));
    slot.state = sl_voice_state{};
    slot.state_dirty = false;
    slot.priority = 0;
    slot.stolen = nullptr;
    slot.stolen_user = nullptr;
    if (index + 1 > high_slot_)
        high_slot_ = index + 1;
    next_slot_ = (index + 1) % static_cast<uint32_t>(slots_.size());
    return to_handle<sl_voice>(handle_make_id(index, slot.generation));
}

void Engine::release(Slot& slot) {
    float* const ring = slot.mix.ring;
    if (slot.state_dirty) {
        slot.state_dirty = false;
        if (dirty_slots_ > 0)
            --dirty_slots_;
    }
    slot.alive = false;
    slot.generation = handle_next_generation(slot.generation);
    slot.mix = VoiceMix{};
    slot.mix.ring = ring;
    slot.priority = 0;
    drop_changes(slot);
    while (high_slot_ > 0 && !slots_[high_slot_ - 1].alive)
        --high_slot_;
}

sl_result Engine::queue(Slot& slot, const Change& change) {
    if (free_change_ == no_change)
        return SL_ERROR_OUT_OF_MEMORY;
    const uint32_t index = free_change_;
    Change& entry = changes_[index];
    free_change_ = entry.next;
    entry = change;
    // After every change at its sample or before.
    uint32_t* link = &slot.changes;
    while (*link != no_change && changes_[*link].sample <= change.sample)
        link = &changes_[*link].next;
    entry.next = *link;
    *link = index;
    return SL_OK;
}

void Engine::mark_dirty(Slot& slot) {
    if (!slot.state_dirty) {
        slot.state_dirty = true;
        ++dirty_slots_;
    }
}

void Engine::sync_slot_state(Slot& slot) {
    const VoiceMix& voice = slot.mix;
    sl_voice_state& state = slot.state;
    state.running = voice.running ? 1 : 0;
    state.current = voice.current;
    state.loops = voice.loops;
    state.adpcm = voice.adpcm;
    state.volume = voice.params.volume;
    std::memcpy(state.sends, voice.params.sends, sizeof state.sends);
    std::memcpy(state.last, voice.last, sizeof state.last);
    if (slot.state_dirty) {
        slot.state_dirty = false;
        if (dirty_slots_ > 0)
            --dirty_slots_;
    }
}

void Engine::drop_changes(Slot& slot) {
    while (slot.changes != no_change) {
        const uint32_t index = slot.changes;
        slot.changes = changes_[index].next;
        changes_[index].next = free_change_;
        free_change_ = index;
    }
}

sl_voice Engine::voice_create() {
    if (in_mix)
        return sl_voice{0};
    std::lock_guard lock(voices_);
    const uint32_t index = free_slot();
    return index < slots_.size() ? claim(index) : sl_voice{0};
}

sl_voice Engine::voice_acquire(uint32_t priority, sl_voice_stolen_fn stolen, void* user) {
    if (in_mix || priority == 0)
        return sl_voice{0};
    sl_voice taken{0};
    sl_voice_stolen_fn taken_fn = nullptr;
    void* taken_user = nullptr;
    sl_voice voice{0};
    {
        std::lock_guard lock(voices_);
        uint32_t index = free_slot();
        const auto count = static_cast<uint32_t>(slots_.size());
        if (index == count) {
            // As AXAcquireVoice: the lowest priority below this one, and of those the first to get it.
            for (uint32_t n = 0; n < count; ++n) {
                const Slot& slot = slots_[n];
                if (slot.priority == 0 || slot.priority >= priority)
                    continue;
                if (index == count || slot.priority < slots_[index].priority ||
                    (slot.priority == slots_[index].priority && slot.order < slots_[index].order))
                    index = n;
            }
            if (index == count)
                return sl_voice{0};
            Slot& slot = slots_[index];
            taken = to_handle<sl_voice>(handle_make_id(index, slot.generation));
            taken_fn = slot.stolen;
            taken_user = slot.stolen_user;
            release(slot);
        }
        voice = claim(index);
        Slot& slot = slots_[index];
        slot.priority = priority;
        slot.order = orders_++;
        slot.stolen = stolen;
        slot.stolen_user = user;
    }
    if (taken_fn)
        taken_fn(taken_user, taken);
    return voice;
}

void Engine::voice_destroy(sl_voice voice) {
    if (in_mix)
        return;
    std::lock_guard lock(voices_);
    if (Slot* slot = find(voice))
        release(*slot);
}

sl_result Engine::voice_set_priority(sl_voice voice, uint32_t priority) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (priority == 0)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    slot->priority = priority;
    slot->order = orders_++;
    return SL_OK;
}

sl_result Engine::voice_set_source(sl_voice voice, const sl_voice_source& source) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (const sl_result result = check_source(source); result != SL_OK)
        return result;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    VoiceMix& mix = slot->mix;
    mix.has_source = true;
    mix.source = source;
    mix.current = source.current;
    mix.adpcm = source.adpcm;
    mix.loops = 0;
    std::memset(mix.last, 0, sizeof mix.last);
    reset_history(mix);
    mark_dirty(*slot);
    return SL_OK;
}

sl_result Engine::voice_set_params(sl_voice voice, const sl_voice_params& params) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (const sl_result result = check_params(params); result != SL_OK)
        return result;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    slot->mix.params = params;
    mark_dirty(*slot);
    return SL_OK;
}

sl_result Engine::voice_run(sl_voice voice, bool run) {
    if (in_mix)
        return SL_ERROR_BUSY;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    if (run && !slot->mix.has_source)
        return SL_ERROR_INVALID_ARGUMENT;
    slot->mix.running = run;
    mark_dirty(*slot);
    return SL_OK;
}

sl_result Engine::voice_get_state(sl_voice voice, sl_voice_state& state) {
    if (in_mix)
        return SL_ERROR_BUSY;
    std::lock_guard lock(voices_);
    const Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    state = slot->state;
    return SL_OK;
}

sl_result Engine::voice_set_params_at(sl_voice voice, uint32_t sample, const sl_voice_params& params, uint32_t keep) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (sample >= desc_.frame_samples || (keep & ~(SL_VOICE_KEEP_VOLUME | SL_VOICE_KEEP_SENDS)) != 0)
        return SL_ERROR_INVALID_ARGUMENT;
    if (const sl_result result = check_params(params); result != SL_OK)
        return result;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    Change change;
    change.sample = sample;
    change.kind = Change::Kind::params;
    change.keep = keep;
    change.block = params;
    return queue(*slot, change);
}

sl_result Engine::voice_run_at(sl_voice voice, uint32_t sample, bool run) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (sample >= desc_.frame_samples)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    // A voice keeps a source once it has one, so it has one where the start lands.
    if (run && !slot->mix.has_source)
        return SL_ERROR_INVALID_ARGUMENT;
    Change change;
    change.sample = sample;
    change.kind = run ? Change::Kind::start : Change::Kind::stop;
    return queue(*slot, change);
}

sl_result Engine::voice_set_loop(sl_voice voice, const sl_voice_loop& loop) {
    if (in_mix)
        return SL_ERROR_BUSY;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    VoiceMix& mix = slot->mix;
    if (!mix.has_source)
        return SL_ERROR_INVALID_ARGUMENT;
    if (const sl_result result = check_loop(mix.source, mix.current, loop); result != SL_OK)
        return result;
    mix.source.loop = loop.loop;
    mix.source.end = loop.end;
    mix.source.looping = loop.looping;
    mix.source.loop_adpcm = loop.loop_adpcm;
    return SL_OK;
}

sl_result Engine::set_bus_start(uint32_t send, sl_voice_ramp ramp) {
    if (in_mix)
        return SL_ERROR_BUSY;
    if (send >= SL_VOICE_SEND_COUNT || !std::isfinite(ramp.value) || !std::isfinite(ramp.delta))
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(voices_);
    bus_start_[send] = ramp;
    bus_starts_ |= 1u << send;
    return SL_OK;
}

uint32_t Engine::frame_count_of(uint64_t frame) const {
    if (!setup_.liberty)
        return desc_.frame_samples;
    // The output samples n frames end; n split by the console rate so the product cannot overflow.
    const uint64_t rate = desc_.console_rate;
    const uint64_t cycle = uint64_t{desc_.frame_samples} * desc_.output_rate;
    const auto ends = [&](uint64_t n) { return n / rate * cycle + n % rate * cycle / rate; };
    return static_cast<uint32_t>(ends(frame + 1) - ends(frame));
}

void Engine::run_callbacks(uint64_t frame, bool call_aux) {
    run_aux(frame, call_aux);
    if (desc_.frame_fn) {
        CallbackScope scope;
        desc_.frame_fn(desc_.frame_user, frame);
    }
}

void Engine::run_aux(uint64_t frame, bool call) {
    const auto parity = static_cast<uint32_t>(frame % 2);
    const uint32_t rate = setup_.liberty ? desc_.output_rate : desc_.console_rate;
    std::lock_guard lock(aux_mutex_);
    for (AuxBus& bus : aux_) {
        if (!bus.sent[parity])
            continue;
        bus.sent[parity] = false;
        const uint32_t count = bus.count[parity];
        const uint32_t channels = bus.channels[parity];
        float* data[aux_channels];
        for (uint32_t c = 0; c < aux_channels; ++c)
            data[c] = bus.sends.data() + (size_t{parity} * aux_channels + c) * max_count_;
        const bool run = call && bus.fn;
        bool nonzero = false;
        if (run) {
            CallbackScope scope;
            AuxScope aux;
            bus.fn(bus.user, data, channels, count, rate);
            for (uint32_t c = 0; c < channels && !nonzero; ++c) {
                for (uint32_t i = 0; i < count; ++i) {
                    if (data[c][i] != 0.0f) {
                        nonzero = true;
                        break;
                    }
                }
            }
        } else {
            for (uint32_t c = 0; c < channels; ++c)
                std::memset(data[c], 0, size_t{count} * sizeof(float));
        }
        if (nonzero)
            bus.return_active = 4; // covers 2-frame aux return delay + 1-frame surround/rear fold with margin
        else if (bus.return_active > 0)
            --bus.return_active;
        for (uint32_t c = 0; c < channels; ++c)
            bus.returns[c].put(data[c], count);
    }
}

void Engine::set_aux(uint32_t bus, sl_audio_aux_fn fn, void* user) {
    // An effect that changes effects already holds the lock.
    std::unique_lock lock(aux_mutex_, std::defer_lock);
    if (!in_aux)
        lock.lock();
    AuxBus& b = aux_[bus];
#if defined(SL_PLATFORM_CONSOLE)
    if (fn && b.sends.empty()) {
        const uint32_t aux_lag =
            setup_.liberty ? static_cast<uint32_t>(
                                 (uint64_t{desc_.frame_samples} * 2 * desc_.output_rate + desc_.console_rate - 1) /
                                 desc_.console_rate)
                           : desc_.frame_samples * 2;
        bool ok = b.sends.resize(size_t{max_count_} * 2 * aux_channels);
        for (Delay& delay : b.returns)
            ok = ok && delay.init(aux_lag, max_count_);
        if (!ok) {
            b.sends.clear();
            return;
        }
    }
#endif
    if (!b.fn && fn)
        effects_.fetch_add(1);
    else if (b.fn && !fn)
        effects_.fetch_sub(1);
    b.fn = fn;
    b.user = user;
}

void Engine::mix_buses(uint64_t frame, uint32_t count, uint32_t mode, const bool* with_aux, float* const* buses) {
    const bool dpl2 = mode == SL_AUDIO_MODE_DPL2;
    const bool rears = dpl2 || mode == SL_AUDIO_MODE_SURROUND_REARS;
    if (mode != mixed_mode_) {
        for (AuxBus& bus : aux_)
            bus.live = false;
        for (Delay& delay : rear_)
            delay.reset();
        mixed_mode_ = mode;
    }
    const auto parity = static_cast<uint32_t>(frame % 2);
    for (uint32_t b = 0; b < 2; ++b) {
        AuxBus& bus = aux_[b];
        const bool on = with_aux[b] && !(rears && b == SL_AUDIO_AUX_B);
        if (!on || !bus.live) {
            bus.sent[0] = bus.sent[1] = false;
            bus.return_active = 0;
            if (!bus.sends.empty()) {
                for (Delay& delay : bus.returns)
                    delay.reset();
            }
        }
        bus.live = on;
        if (!on)
            continue;
        // The bus's sends, and where its returns go: with Dolby Pro Logic II, aux A carries aux B's surround send
        // as its fourth channel, and its last two return to the rear channels.
        const uint32_t first = b == SL_AUDIO_AUX_A ? SL_VOICE_SEND_AUX_A_L : SL_VOICE_SEND_AUX_B_L;
        const uint32_t sources[aux_channels] = {first, first + 1, first + 2, SL_VOICE_SEND_AUX_B_S};
        uint32_t targets[aux_channels] = {SL_VOICE_SEND_MAIN_L, SL_VOICE_SEND_MAIN_R, SL_VOICE_SEND_MAIN_S, 0};
        uint32_t channels = 3;
        if (dpl2) {
            channels = 4;
            targets[2] = SL_VOICE_SEND_AUX_B_L;
            targets[3] = SL_VOICE_SEND_AUX_B_R;
        }
        for (uint32_t c = 0; c < channels; ++c)
            std::memcpy(bus.sends.data() + (size_t{parity} * aux_channels + c) * max_count_, buses[sources[c]],
                        size_t{count} * sizeof(float));
        bus.count[parity] = count;
        bus.channels[parity] = channels;
        bus.sent[parity] = true;
        for (uint32_t c = 0; c < channels; ++c)
            bus.returns[c].take_add(buses[targets[c]], count, 1.0f);
    }

    // The output stage: last frame's surround and rear channels join left and right; Dolby Pro Logic II drops the
    // surround.
    float* left = buses[SL_VOICE_SEND_MAIN_L];
    float* right = buses[SL_VOICE_SEND_MAIN_R];
    float* folded = scratch_.data();
    std::memset(folded, 0, size_t{count} * sizeof(float));
    surround_.take_add(folded, count, 1.0f);
    if (rears) {
        rear_[0].take_add(left, count, 1.0f);
        rear_[1].take_add(right, count, 1.0f);
        rear_[0].put(buses[SL_VOICE_SEND_AUX_B_L], count);
        rear_[1].put(buses[SL_VOICE_SEND_AUX_B_R], count);
    }
    if (!dpl2) {
        const float sign = mode == SL_AUDIO_MODE_STEREO ? 1.0f : -1.0f;
        for (uint32_t i = 0; i < count; ++i) {
            left[i] += sign * folded[i];
            right[i] += folded[i];
        }
    }
    surround_.put(buses[SL_VOICE_SEND_MAIN_S], count);
}

void Engine::mix_slot(Slot& slot, uint32_t count, float* const* buses) {
    VoiceMix& voice = slot.mix;
    const uint32_t frame = desc_.frame_samples;
    Reads reads;
    bool mixing = voice.running; // a voice that ends within the frame mixes silence for the rest of it
    uint32_t done = 0;           // console samples mixed
    uint32_t done_out = 0;       // and output samples
    const auto mix_to = [&](uint32_t sample) {
        // In Liberty a console sample lands on the output sample it maps to, as the frame's end does.
        const uint32_t out = setup_.liberty ? static_cast<uint32_t>(uint64_t{sample} * count / frame) : sample;
        if (mixing && sample > done) {
            float* part[SL_VOICE_SEND_COUNT];
            for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send)
                part[send] = buses[send] + done_out;
            mix_voice(voice, setup_, out - done_out, sample - done, part, scratch_.data(), reads);
        }
        done = sample;
        done_out = out;
    };
    while (slot.changes != no_change) {
        const uint32_t index = slot.changes;
        Change& change = changes_[index];
        mix_to(change.sample);
        switch (change.kind) {
        case Change::Kind::params: {
            sl_voice_params& params = voice.params;
            const sl_voice_ramp volume = params.volume;
            sl_voice_ramp sends[SL_VOICE_SEND_COUNT];
            std::memcpy(sends, params.sends, sizeof sends);
            params = change.block;
            if (change.keep & SL_VOICE_KEEP_VOLUME)
                params.volume.value = volume.value;
            if (change.keep & SL_VOICE_KEEP_SENDS)
                for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send)
                    params.sends[send].value = sends[send].value;
            break;
        }
        case Change::Kind::start:
            if (!voice.running) {
                voice.running = true;
                reads = Reads{};
            }
            mixing = true;
            break;
        case Change::Kind::stop:
            voice.running = false;
            mixing = false;
            break;
        }
        slot.changes = change.next;
        change.next = free_change_;
        free_change_ = index;
    }
    mix_to(frame);
}

void Engine::mix(uint64_t frame, uint32_t count, uint32_t mode, const bool* with_aux) {
    bool any_active = false;
    for (uint32_t idx = 0; idx < high_slot_; ++idx) {
        const Slot& slot = slots_[idx];
        if (slot.alive && (slot.mix.running || slot.changes != no_change)) {
            any_active = true;
            break;
        }
    }
    const bool aux_returns_active =
        (with_aux[0] && aux_[0].return_active > 0) || (with_aux[1] && aux_[1].return_active > 0);
    if (!any_active && bus_starts_ == 0 && !aux_returns_active && fold_active_frames_ == 0 && mode == mixed_mode_) {
        if (dirty_slots_ > 0) {
            for (uint32_t idx = 0; idx < high_slot_; ++idx) {
                Slot& slot = slots_[idx];
                if (slot.alive && slot.state_dirty)
                    sync_slot_state(slot);
            }
        }
        const bool dpl2 = mode == SL_AUDIO_MODE_DPL2;
        const bool rears = dpl2 || mode == SL_AUDIO_MODE_SURROUND_REARS;
        const auto parity = static_cast<uint32_t>(frame % 2);
        for (uint32_t b = 0; b < 2; ++b) {
            AuxBus& bus = aux_[b];
            const bool on = with_aux[b] && !(rears && b == SL_AUDIO_AUX_B);
            if (!on || !bus.live) {
                bus.sent[0] = bus.sent[1] = false;
                bus.return_active = 0;
                for (Delay& delay : bus.returns)
                    delay.reset();
            }
            bus.live = on;
            if (!on)
                continue;
            const uint32_t channels = dpl2 ? 4u : 3u;
            for (uint32_t c = 0; c < channels; ++c)
                std::memset(bus.sends.data() + (size_t{parity} * aux_channels + c) * max_count_, 0,
                            size_t{count} * sizeof(float));
            bus.count[parity] = count;
            bus.channels[parity] = channels;
            bus.sent[parity] = true;
            for (uint32_t c = 0; c < channels; ++c)
                bus.returns[c].drop(count);
        }
        std::memset(output_.data(), 0, size_t{count} * 2 * sizeof(float));
        return;
    }

    std::memset(buses_.data(), 0, buses_.size() * sizeof(float));
    float* buses[SL_VOICE_SEND_COUNT];
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send)
        buses[send] = buses_.data() + size_t{send} * count;
    const bool had_bus_starts = bus_starts_ != 0;
    if (had_bus_starts && count != 0) {
        // In Liberty a start's ramp covers the frame's output samples as a voice's does.
        const float scale = setup_.liberty ? static_cast<float>(desc_.frame_samples) / static_cast<float>(count) : 1.0f;
        for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send) {
            if ((bus_starts_ & (1u << send)) == 0)
                continue;
            const sl_voice_ramp ramp = bus_start_[send];
            const float step = ramp.delta * scale;
            for (uint32_t i = 0; i < count; ++i)
                buses[send][i] = ramp.value + step * static_cast<float>(i);
        }
    }
    bus_starts_ = 0;

    for (uint32_t idx = 0; idx < high_slot_; ++idx) {
        Slot& slot = slots_[idx];
        if (!slot.alive)
            continue;
        if (!slot.mix.running && slot.changes == no_change) {
            if (slot.state_dirty)
                sync_slot_state(slot);
            continue;
        }
        mix_slot(slot, count, buses);
        sync_slot_state(slot);
    }
    mix_buses(frame, count, mode, with_aux, buses);
    if (any_active || had_bus_starts || aux_returns_active)
        fold_active_frames_ = 2;
    else if (fold_active_frames_ > 0)
        --fold_active_frames_;

    const float* left = buses[SL_VOICE_SEND_MAIN_L];
    const float* right = buses[SL_VOICE_SEND_MAIN_R];
    for (uint32_t i = 0; i < count; ++i) {
        output_[size_t{i} * 2] = clamp_sample(left[i]);
        output_[size_t{i} * 2 + 1] = clamp_sample(right[i]);
    }
}

bool Engine::run_frame() {
    const uint64_t frame = frames_.load();
    if (irq_.id && (desc_.frame_fn || effects_.load() != 0)) {
        if (!interrupt_frame())
            return false;
    } else {
        // With os's interrupt, an effect given since the check above waits for the next frame's.
        run_callbacks(frame, !irq_.id);
    }
    const uint32_t count = frame_count_of(frame);
    bool with_aux[2];
    {
        std::lock_guard lock(aux_mutex_);
        for (uint32_t b = 0; b < 2; ++b)
            with_aux[b] = aux_[b].fn != nullptr;
    }
    const uint32_t mode = mode_.load();
    {
        std::lock_guard lock(voices_);
        MixScope scope;
        mix(frame, count, mode, with_aux);
    }
    const float* samples = output_.data();
    uint32_t out = count;
    if (!setup_.liberty && desc_.console_rate != desc_.output_rate) {
        out = resampler_.process(output_.data(), count, resampled_.data());
        samples = resampled_.data();
    }
    sink_put(samples, out);
#if defined(SL_PLATFORM_CONSOLE)
    if (sl_os_is_deterministic())
        count_output(samples, out);
#else
    count_output(samples, out);
#endif
    if (desc_.capture_fn && out) {
        CallbackScope scope;
        desc_.capture_fn(desc_.capture_user, samples, out, 2, desc_.output_rate);
    }
    frames_.store(frame + 1);
    return true;
}

void Engine::count_output(const float* samples, uint32_t frames) {
    constexpr float loud = 1.0f / 256.0f;
    uint64_t loud_frames = 0;
    for (uint32_t i = 0; i < frames; ++i) {
        if (std::fabs(samples[2 * i]) >= loud || std::fabs(samples[2 * i + 1]) >= loud)
            ++loud_frames;
    }
    std::lock_guard lock(stats_mutex_);
    out_frames_ += frames;
    loud_frames_ += loud_frames;
    sl_hash_update(&hash_, samples, size_t{frames} * 2 * sizeof *samples);
}

sl_audio_mix_stats Engine::mix_stats() {
    std::lock_guard lock(stats_mutex_);
    return {out_frames_, loud_frames_, sl_hash_digest(&hash_)};
}

sl_result Engine::step(uint32_t frames) {
    if (raw(desc_.pacing) != SL_AUDIO_PACE_MANUAL)
        return SL_ERROR_UNSUPPORTED;
    if (in_callback || in_mix)
        return SL_ERROR_BUSY;
    std::lock_guard step_lock(stepping_);
    for (uint32_t n = 0; n < frames; ++n)
        (void)run_frame();
    return SL_OK;
}

} // namespace sonar::audio

namespace sonar {
namespace {

using audio::Engine;

struct State {
    std::mutex lifetime; // init and shutdown, one at a time
    std::atomic<Engine*> instance{nullptr};
    std::atomic<uint32_t> users{0};
};

State& state() {
    static State instance;
    return instance;
}

// The instance for one call, or null before init and after shutdown.
class Use {
  public:
    Use() {
        state().users.fetch_add(1);
        engine_ = state().instance.load();
    }
    ~Use() { state().users.fetch_sub(1); }
    Use(const Use&) = delete;
    Use& operator=(const Use&) = delete;

    explicit operator bool() const { return engine_ != nullptr; }
    Engine* operator->() const { return engine_; }

  private:
    Engine* engine_ = nullptr;
};

// The desc with its defaults filled in, or why it cannot start.
sl_result resolve(const sl_audio_desc* in, sl_audio_desc& out) {
    sl_audio_desc scratch;
    if (!in || !(in = SL_SIZED_READ(sl_audio_desc, in, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    out = *in;
    const uint32_t pacing = audio::raw(out.pacing);
    const uint32_t sink = audio::raw(out.sink);
    if (pacing < SL_AUDIO_PACE_MANUAL || pacing > SL_AUDIO_PACE_ALARM || sink > SL_AUDIO_SINK_DEVICE)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t tier = audio::raw(out.tier);
    if (tier > SL_AUDIO_TIER_LIBERTY)
        return SL_ERROR_INVALID_ARGUMENT;
    if (out.frame_samples > 4096 || out.max_voices > 1024 || out.latency_frames > 64)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto rate_ok = [](uint32_t rate) { return rate == 0 || (rate >= 8000 && rate <= 384000); };
    if (!rate_ok(out.console_rate) || !rate_ok(out.output_rate))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!out.console_rate)
        out.console_rate = 32000;
    if (!out.frame_samples)
        out.frame_samples = 160;
    // The device sink takes the device's rate.
    if (!out.output_rate && sink == SL_AUDIO_SINK_NULL)
        out.output_rate = out.console_rate;
    if (!out.max_voices)
        out.max_voices = 64;
    if (!out.latency_frames)
        out.latency_frames = 3;
    // The alarm needs os; the device's timing would reach the game in deterministic mode.
    if ((pacing == SL_AUDIO_PACE_ALARM && !sl_os_is_started()) ||
        (pacing == SL_AUDIO_PACE_DEVICE && sl_os_is_deterministic()))
        return SL_ERROR_UNSUPPORTED;
    return SL_OK;
}

// The volume setting (sl_audio_settings_bind), looked up by key on each use, as sl_shutdown forgets it.
constexpr const char* volume_key = "sonar.audio.volume";

// The gain is the volume's square: half the slider is a quarter of the amplitude, which sounds about half as loud.
void apply_volume(sl_setting volume) {
    const float level = static_cast<float>(sl_settings_get_int(volume)) / 100.0f;
    audio::set_output_gain(level * level);
}

void volume_watch(void*, sl_setting setting) {
    const sl_setting volume = sl_settings_find(volume_key);
    if (volume.id != 0 && volume.id == setting.id)
        apply_volume(volume);
}

} // namespace

void audio_shutdown() {
    State& s = state();
    std::lock_guard lock(s.lifetime);
    Engine* engine = s.instance.load();
    if (!engine)
        return;
    engine->stop();
    s.instance.store(nullptr);
    while (s.users.load() != 0)
        std::this_thread::yield();
    mem_delete(engine);
}

} // namespace sonar

using namespace sonar;

extern "C" {

sl_result sl_audio_init(const sl_audio_desc* desc) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    sl_audio_desc resolved{};
    if (const sl_result result = resolve(desc, resolved); result != SL_OK)
        return result;
    State& s = state();
    std::lock_guard lock(s.lifetime);
    if (s.instance.load())
        return SL_ERROR_ALREADY_INITIALIZED;
    Engine* engine = mem_new<Engine>();
    if (!engine)
        return SL_ERROR_OUT_OF_MEMORY;
    if (const sl_result result = engine->init(resolved); result != SL_OK) {
        mem_delete(engine);
        return result;
    }
    s.instance.store(engine);
    return SL_OK;
}

void sl_audio_shutdown(void) { audio_shutdown(); }

int sl_audio_is_initialized(void) { return state().instance.load() ? 1 : 0; }

sl_result sl_audio_get_device_name(uint32_t index, char* buffer, size_t capacity, size_t* length) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    return a->has_device() ? platform::audio_device_name(index, buffer, capacity, length) : SL_ERROR_UNSUPPORTED;
}

sl_result sl_audio_step(uint32_t frames) {
    Use a;
    return a ? a->step(frames) : SL_ERROR_NOT_INITIALIZED;
}

uint64_t sl_audio_frame_count(void) {
    Use a;
    return a ? a->frame_count() : 0;
}

void sl_audio_get_mix_stats(sl_audio_mix_stats* stats) {
    if (!stats)
        return;
    Use a;
    *stats = a ? a->mix_stats() : sl_audio_mix_stats{};
}

sl_result sl_audio_set_output_gain(float gain) {
    if (std::isnan(gain))
        return SL_ERROR_INVALID_ARGUMENT;
    audio::set_output_gain(std::clamp(gain, 0.0f, 1.0f));
    return SL_OK;
}

float sl_audio_get_output_gain(void) { return audio::get_output_gain(); }

sl_result sl_audio_settings_bind(void) {
    if (!sl_is_initialized())
        return SL_ERROR_NOT_INITIALIZED;
    if (!sl_settings_find(volume_key).id) {
        sl_setting_desc desc{};
        desc.key = volume_key;
        desc.type = SL_SETTING_INT;
        desc.apply = SL_SETTING_APPLY_NOW;
        desc.label = "Volume";
        desc.default_int = 100;
        desc.min_int = 0;
        desc.max_int = 100;
        desc.unit = "%";
        desc.zero_label = "Muted";
        sl_setting setting;
        if (const sl_result result = sl_settings_register(&desc, &setting); result != SL_OK)
            return result;
    }
    // Taken out and put back, the watch is installed once, though an earlier bind failed before installing it.
    (void)sl_settings_remove_watch(volume_watch, nullptr);
    if (const sl_result result = sl_settings_add_watch(volume_watch, nullptr); result != SL_OK)
        return result;
    apply_volume(sl_settings_find(volume_key));
    return SL_OK;
}

sl_voice sl_voice_create(void) {
    Use a;
    return a ? a->voice_create() : sl_voice{0};
}

void sl_voice_destroy(sl_voice voice) {
    if (Use a; a)
        a->voice_destroy(voice);
}

sl_voice sl_voice_acquire(uint32_t priority, sl_voice_stolen_fn stolen, void* user) {
    Use a;
    return a ? a->voice_acquire(priority, stolen, user) : sl_voice{0};
}

sl_result sl_voice_set_priority(sl_voice voice, uint32_t priority) {
    Use a;
    return a ? a->voice_set_priority(voice, priority) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_voice_set_source(sl_voice voice, const sl_voice_source* source) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    sl_voice_source scratch;
    if (!source || !(source = SL_SIZED_READ(sl_voice_source, source, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return a->voice_set_source(voice, *source);
}

sl_result sl_voice_set_params(sl_voice voice, const sl_voice_params* params) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    sl_voice_params scratch;
    if (!params || !(params = SL_SIZED_READ(sl_voice_params, params, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return a->voice_set_params(voice, *params);
}

sl_result sl_voice_start(sl_voice voice) {
    Use a;
    return a ? a->voice_run(voice, true) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_voice_stop(sl_voice voice) {
    Use a;
    return a ? a->voice_run(voice, false) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_voice_get_state(sl_voice voice, sl_voice_state* state) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    if (!state || !SL_SIZED_CHECK(sl_voice_state, state))
        return SL_ERROR_INVALID_ARGUMENT;
    sl_voice_state value{};
    const sl_result result = a->voice_get_state(voice, value);
    if (result == SL_OK)
        SL_SIZED_WRITE(sl_voice_state, state, value);
    return result;
}

sl_result sl_voice_set_params_at(sl_voice voice, uint32_t sample, const sl_voice_params* params, uint32_t keep) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    sl_voice_params scratch;
    if (!params || !(params = SL_SIZED_READ(sl_voice_params, params, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return a->voice_set_params_at(voice, sample, *params, keep);
}

sl_result sl_voice_start_at(sl_voice voice, uint32_t sample) {
    Use a;
    return a ? a->voice_run_at(voice, sample, true) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_voice_stop_at(sl_voice voice, uint32_t sample) {
    Use a;
    return a ? a->voice_run_at(voice, sample, false) : SL_ERROR_NOT_INITIALIZED;
}

sl_result sl_voice_set_loop(sl_voice voice, const sl_voice_loop* loop) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    sl_voice_loop scratch;
    if (!loop || !(loop = SL_SIZED_READ(sl_voice_loop, loop, &scratch)))
        return SL_ERROR_INVALID_ARGUMENT;
    return a->voice_set_loop(voice, *loop);
}

sl_result sl_audio_set_mode(sl_audio_mode mode) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    const uint32_t bits = audio::raw(mode);
    if (bits > SL_AUDIO_MODE_SURROUND_REARS)
        return SL_ERROR_INVALID_ARGUMENT;
    a->set_mode(bits);
    return SL_OK;
}

sl_result sl_audio_set_aux(sl_audio_aux bus, sl_audio_aux_fn fn, void* user) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    const uint32_t bits = audio::raw(bus);
    if (bits > SL_AUDIO_AUX_B)
        return SL_ERROR_INVALID_ARGUMENT;
    a->set_aux(bits, fn, user);
    return SL_OK;
}

sl_result sl_audio_set_bus_start(sl_voice_send send, sl_voice_ramp ramp) {
    Use a;
    return a ? a->set_bus_start(audio::raw(send), ramp) : SL_ERROR_NOT_INITIALIZED;
}

} // extern "C"
