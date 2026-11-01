// The C API of audio.h over the library's one Engine.
//
// Every call holds the instance for its length, as render_api.cpp's do: it counts itself in `users` before it loads
// the pointer, and a shutdown clears the pointer before it waits for `users` to reach zero.
#include "audio/audio.hpp"

#include <sonar/base/handle_pool.hpp>
#include <sonar/base/memory.hpp>

#include <cstring>
#include <thread>

namespace sonar::audio {
namespace {

// Set while this thread runs a frame or capture callback, which may not step.
thread_local bool in_callback = false;

class CallbackScope {
  public:
    CallbackScope() { in_callback = true; }
    ~CallbackScope() { in_callback = false; }
    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;
};

} // namespace

sl_result Engine::init(const sl_audio_desc& desc) {
    desc_ = desc;
    if (!slots_.resize(desc.max_voices) || !buses_.resize(size_t{desc.frame_samples} * SL_VOICE_SEND_COUNT) ||
        !scratch_.resize(desc.frame_samples) || !output_.resize(size_t{desc.frame_samples} * 2))
        return SL_ERROR_OUT_OF_MEMORY;
    if (const sl_result result = resampler_.init(desc.console_rate, desc.output_rate, 2, desc.frame_samples);
        result != SL_OK)
        return result;
    return resampled_.resize(size_t{resampler_.max_output()} * 2) ? SL_OK : SL_ERROR_OUT_OF_MEMORY;
}

Engine::Slot* Engine::find(sl_voice voice) {
    const uint32_t index = handle_index(voice.id);
    if (voice.id == 0 || index >= slots_.size())
        return nullptr;
    Slot& slot = slots_[index];
    return slot.alive && slot.generation == handle_generation(voice.id) ? &slot : nullptr;
}

sl_voice Engine::voice_create() {
    std::lock_guard lock(voices_);
    const auto count = static_cast<uint32_t>(slots_.size());
    for (uint32_t n = 0; n < count; ++n) {
        const uint32_t index = (next_slot_ + n) % count;
        Slot& slot = slots_[index];
        if (slot.alive)
            continue;
        slot.alive = true;
        slot.mix = VoiceMix{};
        slot.state = sl_voice_state{};
        next_slot_ = (index + 1) % count;
        return to_handle<sl_voice>(handle_make_id(index, slot.generation));
    }
    return sl_voice{0};
}

void Engine::voice_destroy(sl_voice voice) {
    std::lock_guard lock(voices_);
    if (Slot* slot = find(voice)) {
        slot->alive = false;
        slot->generation = handle_next_generation(slot->generation);
        slot->mix = VoiceMix{};
    }
}

sl_result Engine::voice_set_source(sl_voice voice, const sl_voice_source& source) {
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
    std::memset(mix.history, 0, sizeof mix.history);
    mix.phase = 0;
    return SL_OK;
}

sl_result Engine::voice_set_params(sl_voice voice, const sl_voice_params& params) {
    // NaN fails every comparison, so it fails this one too.
    if (!(params.pitch >= 0.0f && params.pitch <= 64.0f) || raw(params.interpolation) > SL_VOICE_INTERPOLATION_NONE)
        return SL_ERROR_INVALID_ARGUMENT;
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    slot->mix.params = params;
    return SL_OK;
}

sl_result Engine::voice_run(sl_voice voice, bool run) {
    std::lock_guard lock(voices_);
    Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    if (run && !slot->mix.has_source)
        return SL_ERROR_INVALID_ARGUMENT;
    slot->mix.running = run;
    return SL_OK;
}

sl_result Engine::voice_get_state(sl_voice voice, sl_voice_state& state) {
    std::lock_guard lock(voices_);
    const Slot* slot = find(voice);
    if (!slot)
        return SL_ERROR_NOT_FOUND;
    state = slot->state;
    return SL_OK;
}

void Engine::mix() {
    const uint32_t count = desc_.frame_samples;
    std::memset(buses_.data(), 0, buses_.size() * sizeof(float));
    float* buses[SL_VOICE_SEND_COUNT];
    for (uint32_t send = 0; send < SL_VOICE_SEND_COUNT; ++send)
        buses[send] = buses_.data() + size_t{send} * count;

    for (Slot& slot : slots_) {
        if (!slot.alive)
            continue;
        VoiceMix& voice = slot.mix;
        if (voice.running)
            mix_voice(voice, count, buses, scratch_.data());
        sl_voice_state& state = slot.state;
        state.running = voice.running ? 1 : 0;
        state.current = voice.current;
        state.loops = voice.loops;
        state.adpcm = voice.adpcm;
        state.volume = voice.params.volume;
        std::memcpy(state.sends, voice.params.sends, sizeof state.sends);
    }

    const float* left = buses[SL_VOICE_SEND_MAIN_L];
    const float* right = buses[SL_VOICE_SEND_MAIN_R];
    for (uint32_t i = 0; i < count; ++i) {
        output_[size_t{i} * 2] = clamp_sample(left[i]);
        output_[size_t{i} * 2 + 1] = clamp_sample(right[i]);
    }
}

sl_result Engine::step(uint32_t frames) {
    if (in_callback)
        return SL_ERROR_BUSY;
    std::lock_guard step_lock(stepping_);
    for (uint32_t n = 0; n < frames; ++n) {
        const uint64_t frame = frames_.load();
        if (desc_.frame_fn) {
            CallbackScope scope;
            desc_.frame_fn(desc_.frame_user, frame);
        }
        {
            std::lock_guard lock(voices_);
            mix();
        }
        const uint32_t out = resampler_.process(output_.data(), desc_.frame_samples, resampled_.data());
        if (desc_.capture_fn && out) {
            CallbackScope scope;
            desc_.capture_fn(desc_.capture_user, resampled_.data(), out, 2, desc_.output_rate);
        }
        frames_.store(frame + 1);
    }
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
    if (!in)
        return SL_ERROR_INVALID_ARGUMENT;
    out = *in;
    if (audio::raw(out.pacing) != SL_AUDIO_PACE_MANUAL || audio::raw(out.sink) != SL_AUDIO_SINK_NULL)
        return SL_ERROR_INVALID_ARGUMENT;
    const uint32_t tier = audio::raw(out.tier);
    if (tier > SL_AUDIO_TIER_LIBERTY)
        return SL_ERROR_INVALID_ARGUMENT;
    if (out.frame_samples > 4096 || out.max_voices > 1024)
        return SL_ERROR_INVALID_ARGUMENT;
    const auto rate_ok = [](uint32_t rate) { return rate == 0 || (rate >= 8000 && rate <= 384000); };
    if (!rate_ok(out.console_rate) || !rate_ok(out.output_rate))
        return SL_ERROR_INVALID_ARGUMENT;
    if (!out.console_rate)
        out.console_rate = 32000;
    if (!out.frame_samples)
        out.frame_samples = 160;
    if (!out.output_rate)
        out.output_rate = out.console_rate;
    if (!out.max_voices)
        out.max_voices = 64;
    // Liberty mixes at the output rate, with its own resampling.
    if (tier == SL_AUDIO_TIER_LIBERTY)
        return SL_ERROR_UNSUPPORTED;
    return SL_OK;
}

} // namespace

void audio_shutdown() {
    State& s = state();
    std::lock_guard lock(s.lifetime);
    Engine* engine = s.instance.exchange(nullptr);
    if (!engine)
        return;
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

sl_result sl_audio_step(uint32_t frames) {
    Use a;
    return a ? a->step(frames) : SL_ERROR_NOT_INITIALIZED;
}

uint64_t sl_audio_frame_count(void) {
    Use a;
    return a ? a->frame_count() : 0;
}

sl_voice sl_voice_create(void) {
    Use a;
    return a ? a->voice_create() : sl_voice{0};
}

void sl_voice_destroy(sl_voice voice) {
    if (Use a; a)
        a->voice_destroy(voice);
}

sl_result sl_voice_set_source(sl_voice voice, const sl_voice_source* source) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    return source ? a->voice_set_source(voice, *source) : SL_ERROR_INVALID_ARGUMENT;
}

sl_result sl_voice_set_params(sl_voice voice, const sl_voice_params* params) {
    Use a;
    if (!a)
        return SL_ERROR_NOT_INITIALIZED;
    return params ? a->voice_set_params(voice, *params) : SL_ERROR_INVALID_ARGUMENT;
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
    return state ? a->voice_get_state(voice, *state) : SL_ERROR_INVALID_ARGUMENT;
}

} // extern "C"
