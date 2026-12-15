// SPDX-License-Identifier: GPL-3.0-or-later
// MusyX 2.0 studios and aux bus effects on sonar::core.
//
// Performance design:
// - Recognizes sndAuxCallbackReverbHI and sndAuxCallbackChorus directly and runs sonarlib's native float
//   sl_audio_effect_process without float<->s32 conversion or triple ring buffers.
// - Auto-bypasses native ReverbHI/Chorus when input is silent and the tail has decayed below the noise floor
//   (counted in stats.aux_bypassed_frames).
// - Supports SL_NEWSYX_NO_AUX to skip all aux processing cleanly on constrained consoles.
// - Preserves full custom SND_AUX_CALLBACK support (e.g. game-specific effects and tests) via an exact s32 bridge.
#include "internal.hpp"

#include <sonar/log.h>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sonar::newsyx {
namespace {

constexpr const char* kLogModule = "newsyx.aux";
// Noise floor threshold for native reverb/chorus tail dormancy (~-96 dB = 1/65536).
constexpr float kTailEpsilon = 1.5e-5f;
// Consecutive silent output frames before suspending native effect processing until new input arrives.
constexpr int32_t kTailQuietFrames = 8;

StudioState* heard_studio(Engine& e) {
    for (uint8_t i = 0; i < e.num_studios; ++i) {
        if (e.studios[i].active && e.studios[i].is_master)
            return &e.studios[i];
    }
    return nullptr;
}

int32_t to_dsp_s32(float x) {
    const float scaled = x * 32768.0f;
    if (!(scaled == scaled))
        return 0;
    if (scaled >= 2147483648.0f)
        return INT32_MAX;
    if (scaled <= -2147483648.0f)
        return INT32_MIN;
    if (scaled >= 8388608.0f || scaled <= -8388608.0f)
        return static_cast<int32_t>(scaled);
    const auto t = static_cast<int32_t>(scaled);
    const float frac = scaled - static_cast<float>(t);
    if (frac >= 0.5f)
        return t + 1;
    if (frac <= -0.5f)
        return t - 1;
    return t;
}

bool channels_have_signal(float* const* channels, uint32_t ch_count, uint32_t frames, float eps) {
    for (uint32_t c = 0; c < ch_count; ++c) {
        const float* const ch = channels[c];
        for (uint32_t i = 0; i < frames; ++i) {
            if (std::fabs(ch[i]) > eps)
                return true;
        }
    }
    return false;
}

void zero_channels(float* const* channels, uint32_t ch_count, uint32_t frames) {
    for (uint32_t c = 0; c < ch_count; ++c)
        std::memset(channels[c], 0, static_cast<size_t>(frames) * sizeof(float));
}

PreparedEffect* find_prepared(Engine& e, const void* key) {
    if (!key)
        return nullptr;
    for (auto& p : e.prepared_fx) {
        if (p.key == key && p.effect != nullptr)
            return &p;
    }
    return nullptr;
}

void store_prepared(Engine& e, const void* key, AuxKind kind, sl_audio_effect* fx) {
    if (!key)
        return;
    PreparedEffect* free_slot = nullptr;
    for (auto& p : e.prepared_fx) {
        if (p.key == key) {
            if (p.effect)
                sl_audio_effect_destroy(p.effect);
            p.kind = kind;
            p.effect = fx;
            return;
        }
        if (!free_slot && !p.key)
            free_slot = &p;
    }
    if (free_slot) {
        free_slot->key = key;
        free_slot->kind = kind;
        free_slot->effect = fx;
    } else if (fx) {
        sl_audio_effect_destroy(fx);
    }
}

void run_core_aux(void* user, float* const* channels, uint32_t channel_count, uint32_t frames, uint32_t rate) {
    Engine& e = engine();
    const auto bus = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(user));
    StudioState* st = heard_studio(e);
    if (!st || !e.initialized || bus >= 2 || (e.flags & SL_NEWSYX_NO_AUX) != 0) {
        zero_channels(channels, channel_count, frames);
        return;
    }
    AuxBinding& b = st->aux[bus];
    if (b.kind == AuxKind::none) {
        zero_channels(channels, channel_count, frames);
        return;
    }

    // Native ReverbHI / Chorus fast path (direct float processing, zero s32 conversion, tail dormancy bypass!).
    if (b.kind == AuxKind::native_reverb_hi || b.kind == AuxKind::native_chorus) {
        if (b.kind == AuxKind::native_reverb_hi && b.user != nullptr) {
            const auto* rev = static_cast<const sl_newsyx_reverb_hi*>(b.user);
            if (rev->disabled != 0) {
                ++e.stats.aux_bypassed_frames;
                zero_channels(channels, channel_count, frames);
                return;
            }
        }
        sl_audio_effect* fx = b.native_fx;
        if (!fx) {
            if (PreparedEffect* p = find_prepared(e, b.user))
                fx = b.native_fx = p->effect;
        }
        if (!fx) {
            zero_channels(channels, channel_count, frames);
            return;
        }
        const uint32_t use_ch = std::min<uint32_t>(channel_count, 4u);
        const bool in_sig = channels_have_signal(channels, use_ch, frames, 0.0f);
        if (in_sig) {
            b.ever_active = true;
            b.tail_active = true;
            b.silent_frames = 0;
        } else if (!b.tail_active) {
            ++e.stats.aux_bypassed_frames;
            zero_channels(channels, channel_count, frames);
            return;
        }

        sl_audio_effect_process(fx, channels, use_ch, frames, rate);
        for (uint32_t c = use_ch; c < channel_count; ++c)
            std::memset(channels[c], 0, static_cast<size_t>(frames) * sizeof(float));

        if (!in_sig) {
            if (channels_have_signal(channels, use_ch, frames, kTailEpsilon)) {
                b.silent_frames = 0;
            } else if (++b.silent_frames >= kTailQuietFrames) {
                b.tail_active = false;
            }
        }
        return;
    }

    // Custom SND_AUX_CALLBACK path (exact MusyX s32 bufferUpdate interface).
    if (!b.cb || frames != kFrameSamples || channel_count < 3) {
        zero_channels(channels, channel_count, frames);
        return;
    }
    const bool in_nonzero = channels_have_signal(channels, 3u, frames, 0.0f);
    if (in_nonzero) {
        b.ever_active = true;
    } else if (!b.ever_active) {
        ++e.stats.aux_bypassed_frames;
        zero_channels(channels, channel_count, frames);
        return;
    }

    int32_t* lines[3] = {e.aux_scratch_s32, e.aux_scratch_s32 + kFrameSamples, e.aux_scratch_s32 + 2u * kFrameSamples};
    if (in_nonzero) {
        for (uint32_t c = 0; c < 3u; ++c) {
            for (uint32_t i = 0; i < kFrameSamples; ++i)
                lines[c][i] = to_dsp_s32(channels[c][i]);
        }
    } else {
        std::memset(e.aux_scratch_s32, 0, sizeof e.aux_scratch_s32);
    }

    sl_newsyx_aux_info info{};
    info.data.buffer_update.left = lines[0];
    info.data.buffer_update.right = lines[1];
    info.data.buffer_update.surround = lines[2];
    b.cb(0, &info, b.user);

    for (uint32_t c = 0; c < 3u; ++c) {
        for (uint32_t i = 0; i < kFrameSamples; ++i)
            channels[c][i] = static_cast<float>(lines[c][i]) * (1.0f / 32768.0f);
    }
    for (uint32_t c = 3u; c < channel_count; ++c)
        std::memset(channels[c], 0, static_cast<size_t>(frames) * sizeof(float));
}

} // namespace

// Declared with C linkage in api.cpp; compared by function pointer to detect native fast-path bindings.
extern "C" {
void sndAuxCallbackReverbHI(uint8_t reason, sl_newsyx_aux_info* info, void* user);
void sndAuxCallbackChorus(uint8_t reason, sl_newsyx_aux_info* info, void* user);
}

void aux_init(Engine& e) {
    for (auto& s : e.studios)
        s = StudioState{};
    for (auto& p : e.prepared_fx)
        p = PreparedEffect{};
    e.studio_synced = false;
    e.synced_mode = SL_AUDIO_MODE_STEREO;
    e.synced_aux[0] = e.synced_aux[1] = false;
}

void aux_shutdown(Engine& e) {
    if (sl_audio_is_initialized()) {
        for (uint32_t b = 0; b < 2; ++b) {
            if (e.synced_aux[b])
                (void)sl_audio_set_aux(static_cast<sl_audio_aux>(b), nullptr, nullptr);
        }
    }
    for (auto& p : e.prepared_fx) {
        if (p.effect)
            sl_audio_effect_destroy(p.effect);
        p = PreparedEffect{};
    }
    for (auto& s : e.studios)
        s = StudioState{};
    e.studio_synced = false;
    e.synced_aux[0] = e.synced_aux[1] = false;
}

void aux_activate_studio(Engine& e, uint8_t studio, bool is_master, uint8_t type) {
    if (studio >= kMaxStudios)
        return;
    StudioState& s = e.studios[studio];
    s = StudioState{};
    s.active = true;
    s.is_master = is_master;
    s.type = type;
    e.studio_synced = false;
}

void aux_deactivate_studio(Engine& e, uint8_t studio) {
    if (studio >= kMaxStudios)
        return;
    e.studios[studio].active = false;
    e.studio_synced = false;
}

void aux_set_callbacks(Engine& e, uint8_t studio, sl_newsyx_aux_callback aux_a, void* user_a, uint8_t midi_a,
                       uint32_t seq_id_a, sl_newsyx_aux_callback aux_b, void* user_b, uint8_t midi_b,
                       uint32_t seq_id_b) {
    if (studio >= kMaxStudios)
        return;
    auto bind_one = [&](AuxBinding& b, sl_newsyx_aux_callback cb, void* user, uint8_t midi, uint32_t seq_id) {
        b = AuxBinding{};
        b.cb = cb;
        b.user = user;
        b.midi = midi;
        b.midi_set = (midi != 0xFF) ? seq_get_private_id(e, seq_id) : 0xFF;
        if (!cb || (e.flags & SL_NEWSYX_NO_AUX) != 0) {
            b.kind = AuxKind::none;
            return;
        }
        if (cb == sndAuxCallbackReverbHI) {
            b.kind = AuxKind::native_reverb_hi;
            if (PreparedEffect* p = find_prepared(e, user))
                b.native_fx = p->effect;
        } else if (cb == sndAuxCallbackChorus) {
            b.kind = AuxKind::native_chorus;
            if (PreparedEffect* p = find_prepared(e, user))
                b.native_fx = p->effect;
        } else {
            b.kind = AuxKind::custom_callback;
        }
    };
    bind_one(e.studios[studio].aux[0], aux_a, user_a, midi_a, seq_id_a);
    bind_one(e.studios[studio].aux[1], aux_b, user_b, midi_b, seq_id_b);
    e.studio_synced = false;
}

void aux_sync_studio(Engine& e) {
    if (e.studio_synced || !sl_audio_is_initialized())
        return;
    const StudioState* heard = heard_studio(e);
    sl_audio_mode mode = SL_AUDIO_MODE_SURROUND;
    bool want_aux[2] = {false, false};
    if (heard) {
        mode = (heard->type == 0) ? SL_AUDIO_MODE_SURROUND : SL_AUDIO_MODE_SURROUND_REARS;
        if ((e.flags & SL_NEWSYX_NO_AUX) == 0) {
            want_aux[0] = heard->aux[0].kind != AuxKind::none;
            want_aux[1] = (heard->type == 0) && (heard->aux[1].kind != AuxKind::none);
        }
    }
    sl_result r = SL_OK;
    if (mode != e.synced_mode || !e.studio_synced) {
        r = sl_audio_set_mode(mode);
        if (r == SL_OK)
            e.synced_mode = mode;
    }
    for (uint32_t b = 0; b < 2 && r == SL_OK; ++b) {
        if (want_aux[b] != e.synced_aux[b] || !e.studio_synced) {
            r = sl_audio_set_aux(static_cast<sl_audio_aux>(b), want_aux[b] ? run_core_aux : nullptr,
                                 reinterpret_cast<void*>(static_cast<uintptr_t>(b)));
            if (r == SL_OK)
                e.synced_aux[b] = want_aux[b];
        }
    }
    if (r == SL_OK) {
        e.studio_synced = true;
    } else if (!e.aux_err_logged) {
        e.aux_err_logged = true;
        SL_ERROR(kLogModule, "failed to sync studio mode/aux with core audio (%s)", sl_result_string(r));
    }
}

void aux_prepare_reverb_hi(Engine& e, sl_newsyx_reverb_hi* rev) {
    if (!rev)
        return;
    rev->disabled = 0;
    if ((e.flags & SL_NEWSYX_NO_AUX) != 0)
        return;

    sl_audio_effect_desc d{};
    d.struct_size = sizeof d;
    d.type = SL_AUDIO_EFFECT_REVERB_HI;
    d.rate = kConsoleRate;
    d.coloration = std::clamp(rev->parameter_coloration, 0.0f, 1.0f);
    d.time = std::clamp(rev->parameter_time, 0.01f, 10.0f);
    d.mix = std::clamp(rev->parameter_mix, 0.0f, 1.0f);
    d.damping = std::clamp(rev->parameter_damping, 0.0f, 1.0f);
    d.predelay = std::clamp(rev->parameter_pre_delay, 0.0f, 0.1f);
    d.crosstalk = std::clamp(rev->parameter_cross_talk, 0.0f, 1.0f);

    sl_audio_effect* fx = nullptr;
    if (sl_audio_effect_create(&d, &fx) == SL_OK && fx) {
        store_prepared(e, rev, AuxKind::native_reverb_hi, fx);
        // Update any existing binding pointing to this reverb struct.
        for (auto& st : e.studios) {
            for (auto& b : st.aux) {
                if (b.user == rev && b.kind == AuxKind::native_reverb_hi) {
                    b.native_fx = fx;
                    b.tail_active = false;
                }
            }
        }
    }
}

uint32_t aux_prepare_chorus(Engine& e, sl_newsyx_aux_chorus* chorus) {
    if (!chorus)
        return 0;
    if ((e.flags & SL_NEWSYX_NO_AUX) != 0)
        return 1;

    sl_audio_effect_desc d{};
    d.struct_size = sizeof d;
    d.type = SL_AUDIO_EFFECT_CHORUS;
    d.rate = kConsoleRate;
    d.base_delay = std::clamp<uint32_t>(chorus->base_delay, 5u, 15u);
    d.variation = std::clamp<uint32_t>(chorus->variation, 0u, 5u);
    d.period = std::clamp<uint32_t>(chorus->period, 500u, 10000u);

    sl_audio_effect* fx = nullptr;
    if (sl_audio_effect_create(&d, &fx) == SL_OK && fx) {
        store_prepared(e, chorus, AuxKind::native_chorus, fx);
        for (auto& st : e.studios) {
            for (auto& b : st.aux) {
                if (b.user == chorus && b.kind == AuxKind::native_chorus) {
                    b.native_fx = fx;
                    b.tail_active = false;
                }
            }
        }
        return 1;
    }
    return 0;
}

void aux_callback_reverb_hi(Engine& e, uint8_t reason, sl_newsyx_aux_info* info, void* user) {
    if (reason != 0 || !info || !user)
        return;
    const auto* rev = static_cast<const sl_newsyx_reverb_hi*>(user);
    if (rev->disabled != 0)
        return;
    PreparedEffect* p = find_prepared(e, user);
    if (!p || !p->effect)
        return;
    float buf[3][kFrameSamples];
    float* chs[3] = {buf[0], buf[1], buf[2]};
    int32_t* s32s[3] = {info->data.buffer_update.left, info->data.buffer_update.right,
                        info->data.buffer_update.surround};
    for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t i = 0; i < kFrameSamples; ++i)
            buf[c][i] = static_cast<float>(s32s[c][i]) * (1.0f / 32768.0f);
    }
    sl_audio_effect_process(p->effect, chs, 3, kFrameSamples, kConsoleRate);
    for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t i = 0; i < kFrameSamples; ++i)
            s32s[c][i] = to_dsp_s32(buf[c][i]);
    }
}

void aux_callback_chorus(Engine& e, uint8_t reason, sl_newsyx_aux_info* info, void* user) {
    if (reason != 0 || !info || !user)
        return;
    PreparedEffect* p = find_prepared(e, user);
    if (!p || !p->effect)
        return;
    float buf[3][kFrameSamples];
    float* chs[3] = {buf[0], buf[1], buf[2]};
    int32_t* s32s[3] = {info->data.buffer_update.left, info->data.buffer_update.right,
                        info->data.buffer_update.surround};
    for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t i = 0; i < kFrameSamples; ++i)
            buf[c][i] = static_cast<float>(s32s[c][i]) * (1.0f / 32768.0f);
    }
    sl_audio_effect_process(p->effect, chs, 3, kFrameSamples, kConsoleRate);
    for (uint32_t c = 0; c < 3; ++c) {
        for (uint32_t i = 0; i < kFrameSamples; ++i)
            s32s[c][i] = to_dsp_s32(buf[c][i]);
    }
}

} // namespace sonar::newsyx
