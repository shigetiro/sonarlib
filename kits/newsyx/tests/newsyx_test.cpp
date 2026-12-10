// SPDX-License-Identifier: GPL-3.0-or-later
// Comprehensive unit, behavioral parity, VFS streaming, aux effect, and performance tests for kits/newsyx.
#include <sonar/audio.h>
#include <sonar/dev/audio.h>
#include <sonar/endian.h>
#include <sonar/fs.h>
#include <sonar/kit/newsyx/layouts.h>
#include <sonar/kit/newsyx/newsyx.h>
#include <sonar/os.h>
#include <sonar/runtime.h>

#include "sl_test.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

extern "C" {
int sl_test_newsyx_c(void);

int32_t sndInit(uint8_t voices, uint8_t music, uint8_t sfx, uint8_t studios, uint32_t flags, uint32_t aram_size);
void sndQuit(void);
uint32_t sndPushGroup(void* prj_data, uint16_t gid, void* samples, void* sdir, void* pool);
uint32_t sndPopGroup(void);
uint32_t sndFXStart(uint16_t fid, uint8_t vol, uint8_t pan);
uint32_t sndFXStartParaInfo(uint16_t fid, uint8_t vol, uint8_t pan, uint8_t studio,
                            sl_newsyx_parameter_info* para_info);
uint32_t sndFXCheck(uint32_t vid);
int32_t sndFXCtrl(uint32_t vid, uint8_t ctrl, uint8_t value);
int32_t sndFXCtrl14(uint32_t vid, uint8_t ctrl, uint16_t value);
int32_t sndFXKeyOff(int32_t vid);
void sndVolume(uint8_t volume, uint16_t time, uint8_t vgroup);
void sndOutputMode(int32_t mode);
void sndSetAuxProcessingCallbacks(uint8_t studio, sl_newsyx_aux_callback aux_a, void* user_a, uint8_t midi_a,
                                  uint32_t seq_id_a, sl_newsyx_aux_callback aux_b, void* user_b, uint8_t midi_b,
                                  uint32_t seq_id_b);
void sndAuxCallbackPrepareReverbHI(sl_newsyx_reverb_hi* rev);
void sndAuxCallbackReverbHI(uint8_t reason, sl_newsyx_aux_info* info, void* user);
uint32_t sndAuxCallbackPrepareChorus(sl_newsyx_aux_chorus* chorus);
void sndAuxCallbackChorus(uint8_t reason, sl_newsyx_aux_info* info, void* user);
uint32_t sndStreamAllocLength(uint32_t samples, uint32_t flags);
uint32_t sndStreamAllocEx(uint8_t prio, void* buffer, uint32_t samples, uint32_t frq, uint8_t vol, uint8_t pan,
                          uint8_t span, uint8_t auxa, uint8_t auxb, uint8_t studio, uint32_t flags,
                          sl_newsyx_stream_update_callback update_fn, uint32_t user,
                          sl_newsyx_adpcm_stream_info* adpcm_info);
void sndStreamARAMUpdate(uint32_t stid, uint32_t off1, uint32_t len1, uint32_t off2, uint32_t len2);
void sndStreamMixParameterEx(uint32_t stid, uint8_t vol, uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb);
void sndStreamFrq(uint32_t stid, uint32_t frq);
void sndStreamFree(uint32_t stid);
uint32_t sndStreamActivate(uint32_t stid);
void sndStreamDeactivate(uint32_t stid);
uint16_t sndRand(void);
int16_t sndSin(uint16_t angle);
void sndConvertMs(uint32_t* time);
uint32_t sndConvert2Ms(uint32_t time);
uint32_t sndGetPitch(uint8_t note, uint32_t smp_info);
void* sndBSearch(void* key, void* base, int32_t num, int32_t len, int32_t (*cmp)(void*, void*));
}

namespace {

constexpr uint32_t kFrame = 160;
constexpr uint32_t kRate = 32029;
constexpr uint32_t kInvalidId = 0xFFFFFFFFu;

struct Env {
    Env() {
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        init.flags = SL_INIT_NO_LOG_FILE;
        ok = sl_init(&init) == SL_OK;
    }
    ~Env() {
        sl_newsyx_shutdown();
        sl_audio_shutdown();
        sl_shutdown();
    }
    Env(const Env&) = delete;
    Env& operator=(const Env&) = delete;

    bool ok = false;
    std::vector<float> captured;

    static void capture_cb(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t) {
        auto* self = static_cast<Env*>(user);
        if (channels == 2)
            self->captured.insert(self->captured.end(), samples, samples + static_cast<size_t>(frames) * 2u);
    }

    bool start_audio(uint32_t max_voices = 64) {
        sl_audio_desc ad{};
        ad.struct_size = sizeof ad;
        ad.tier = SL_AUDIO_TIER_EXACT;
        ad.pacing = SL_AUDIO_PACE_MANUAL;
        ad.console_rate = kRate;
        ad.frame_samples = kFrame;
        ad.max_voices = max_voices;
        ad.sink = SL_AUDIO_SINK_NULL;
        ad.frame_fn = [](void*, uint64_t) { sl_newsyx_frame(); };
        ad.capture_fn = capture_cb;
        ad.capture_user = this;
        return sl_audio_init(&ad) == SL_OK;
    }

    double step_frames(uint32_t n, std::vector<float>* stereo_out = nullptr) {
        captured.clear();
        const sl_result r = sl_audio_step(n);
        CHECK_EQ(r, SL_OK);
        double energy = 0.0;
        for (float s : captured)
            energy += static_cast<double>(s) * static_cast<double>(s);
        if (stereo_out)
            stereo_out->insert(stereo_out->end(), captured.begin(), captured.end());
        return energy;
    }
};

// ---- Big-Endian Synthetic MusyX 2.0 Bank Builder ----------------------------------------------------------------

struct BeBuf {
    std::vector<uint8_t> data;
    void u8(uint8_t v) { data.push_back(v); }
    void u16(uint16_t v) {
        uint8_t b[2];
        sl_store_be16(b, v);
        data.insert(data.end(), b, b + 2);
    }
    void le16(uint16_t v) {
        data.push_back(static_cast<uint8_t>(v & 0xFFu));
        data.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    }
    void u32(uint32_t v) {
        uint8_t b[4];
        sl_store_be32(b, v);
        data.insert(data.end(), b, b + 4);
    }
    void i16(int16_t v) { u16(static_cast<uint16_t>(v)); }
    void pad_to(size_t align) {
        while (data.size() % align != 0)
            data.push_back(0);
    }
    void step(uint32_t p0, uint32_t p1) {
        u32(p0);
        u32(p1);
    }
};

struct SyntheticBank {
    std::vector<uint8_t> proj;
    std::vector<uint8_t> pool;
    std::vector<uint8_t> sdir;
    std::vector<uint8_t> samp;
};

// Build a synthetic MusyX 2.0 SFX bank exercising samples, ADSR, macros, keymaps, layers, and FX tables.
SyntheticBank build_synthetic_bank(uint16_t gid = 1) {
    SyntheticBank bank;

    // ---- 1. .samp ----
    BeBuf samp;
    // Sample 1: 1600 samples PCM16 big-endian 440 Hz sine (non-looping)
    const uint32_t s1_off = static_cast<uint32_t>(samp.data.size());
    for (uint32_t i = 0; i < 1600; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        samp.i16(static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 440.0 * t) * 20000.0));
    }
    samp.pad_to(32);

    // Sample 2: 1600 samples looping PCM16 big-endian 880 Hz sine
    const uint32_t s2_off = static_cast<uint32_t>(samp.data.size());
    for (uint32_t i = 0; i < 1600; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        samp.i16(static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 880.0 * t) * 16000.0));
    }
    samp.pad_to(32);

    // Sample 3: 40 DSP-ADPCM frames (560 samples, 320 bytes), predictor 0 (coefs = 0), scale 10
    const uint32_t s3_off = static_cast<uint32_t>(samp.data.size());
    for (uint32_t f = 0; f < 40; ++f) {
        samp.u8(0x0Au);
        for (uint32_t b = 0; b < 7; ++b)
            samp.u8(0x3Du);
    }
    samp.pad_to(32);
    bank.samp = std::move(samp.data);

    // ---- 2. .sdir ----
    BeBuf sdir;
    const uint32_t adpcm_extra_off = 3u * 32u + 4u;
    auto emit_sdir = [&](uint16_t id, uint32_t off, uint32_t info, uint32_t len, uint32_t loff, uint32_t llen,
                         uint32_t extra) {
        sdir.u16(id);
        sdir.u16(0);
        sdir.u32(off);
        sdir.u32(0);
        sdir.u32(info);
        sdir.u32(len);
        sdir.u32(loff);
        sdir.u32(llen);
        sdir.u32(extra);
    };
    const uint32_t info60 = (60u << 24) | kRate;
    emit_sdir(1, s1_off, info60, (2u << 24) | 1600u, 0, 0, 0);
    emit_sdir(2, s2_off, info60, (2u << 24) | 1600u, 0, 1600u, 0);
    emit_sdir(3, s3_off, info60, (0u << 24) | 560u, 0, 0, adpcm_extra_off);
    sdir.u16(0xFFFFu);
    sdir.u16(0);
    // ADPCM extra info (40 bytes: 8-byte header + 16 big-endian i16 coefs)
    sdir.u32(0);
    sdir.u32(0);
    for (int i = 0; i < 16; ++i)
        sdir.i16(0);
    bank.sdir = std::move(sdir.data);

    // ---- 3. .pool ----
    // Header: 4 big-endian u32 offsets (macro_chain, curve_chain, keymap_chain, layer_chain).
    BeBuf pool;
    pool.u32(0); // [0] p_macro (patched)
    pool.u32(0); // [4] p_curve (patched)
    pool.u32(0); // [8] p_keymap (patched)
    pool.u32(0); // [12] p_layer (patched)

    auto begin_node = [&](uint16_t id) -> size_t {
        const size_t pos = pool.data.size();
        pool.u32(0); // nextOff (patched)
        pool.u16(id);
        pool.u16(0);
        return pos;
    };
    auto end_node = [&](size_t pos) {
        pool.pad_to(4);
        const auto len = static_cast<uint32_t>(pool.data.size() - pos);
        sl_store_be32(pool.data.data() + pos, len);
    };

    // -- Macro chain --
    const auto p_macro = static_cast<uint32_t>(pool.data.size());
    {
        // Macro 1: StartSample(1) -> WaitMs(80) -> EndOfMacro
        const size_t n = begin_node(1);
        pool.step((1u << 8) | 0x10u, 0u);
        pool.step(0x07u, 80u << 16);
        pool.step(0x00u, 0u);
        end_node(n);
    }
    {
        // Macro 2: SetADSR(linear, curve=1) -> StartSample(2) -> WaitMs(keyoff=1, 0xFFFF) -> KeyOff -> WaitMs(40) ->
        // End
        const size_t n = begin_node(2);
        pool.step((1u << 8) | 0x0Cu, 0u);
        pool.step((2u << 8) | 0x10u, 0u);
        pool.step((1u << 8) | 0x07u, 0xFFFFu << 16);
        pool.step(0x12u, 0u);
        pool.step(0x07u, 40u << 16);
        pool.step(0x00u, 0u);
        end_node(n);
    }
    {
        // Macro 3: StartSample(3, ADPCM) -> WaitMs(40) -> EndOfMacro
        const size_t n = begin_node(3);
        pool.step((3u << 8) | 0x10u, 0u);
        pool.step(0x07u, 40u << 16);
        pool.step(0x00u, 0u);
        end_node(n);
    }
    {
        // Macro 4: PlayMacro(1) -> StartSample(1) -> WaitMs(60) -> EndOfMacro
        const size_t n = begin_node(4);
        pool.step((1u << 16) | 0x08u, 0u);
        pool.step((1u << 8) | 0x10u, 0u);
        pool.step(0x07u, 60u << 16);
        pool.step(0x00u, 0u);
        end_node(n);
    }
    pool.u32(0xFFFFFFFFu);

    // -- Curve chain (holds ADSR 1: linear attack 5 ms, decay 10 ms, sustain 2048, release 20 ms, little-endian) --
    const auto p_curve = static_cast<uint32_t>(pool.data.size());
    {
        const size_t n = begin_node(1);
        pool.le16(5);
        pool.le16(10);
        pool.le16(2048);
        pool.le16(20);
        end_node(n);
    }
    pool.u32(0xFFFFFFFFu);

    // -- Keymap chain (id 0x4001) --
    const auto p_keymap = static_cast<uint32_t>(pool.data.size());
    {
        const size_t n = begin_node(0x4001u);
        for (int k = 0; k < 128; ++k) {
            pool.u16(k == 60 ? 1u : (k == 62 ? 3u : 0xFFFFu));
            pool.u8(0);
            pool.u8(64);
            pool.u16(0);
            pool.u16(0);
        }
        end_node(n);
    }
    pool.u32(0xFFFFFFFFu);

    // -- Layer chain (id 0x8001: 2 entries, Macro 1 + Macro 3) --
    const auto p_layer = static_cast<uint32_t>(pool.data.size());
    {
        const size_t n = begin_node(0x8001u);
        pool.u32(2);
        // LayerEntry (12 bytes): u16 id, u8 key_lo, u8 key_hi, s8 transpose, u8 vol, s16 prio, u8 pan, u8 pad[3]
        auto emit_layer_entry = [&](uint16_t mid) {
            pool.u16(mid);
            pool.u8(0);
            pool.u8(127);
            pool.u8(0);
            pool.u8(127);
            pool.u16(0);
            pool.u8(64);
            pool.u8(0);
            pool.u16(0);
        };
        emit_layer_entry(1);
        emit_layer_entry(3);
        end_node(n);
    }
    pool.u32(0xFFFFFFFFu);

    sl_store_be32(pool.data.data() + 0, p_macro);
    sl_store_be32(pool.data.data() + 4, p_curve);
    sl_store_be32(pool.data.data() + 8, p_keymap);
    sl_store_be32(pool.data.data() + 12, p_layer);
    bank.pool = std::move(pool.data);

    // ---- 4. .proj ----
    BeBuf proj;
    proj.u32(0);   // [0] nextOff (patched to trailing 0xFFFFFFFF sentinel)
    proj.u16(gid); // id
    proj.u16(1);   // type = SFX
    proj.u32(0);   // [8]  macro_list_off
    proj.u32(0);   // [12] sample_list_off
    proj.u32(0);   // [16] curve_list_off
    proj.u32(0);   // [20] keymap_list_off
    proj.u32(0);   // [24] layer_list_off
    proj.u32(0);   // [28] fx_off

    const auto macro_list_off = static_cast<uint32_t>(proj.data.size());
    proj.u16(1);
    proj.u16(2);
    proj.u16(3);
    proj.u16(4);
    proj.u16(0xFFFFu);
    proj.pad_to(4);

    const auto sample_list_off = static_cast<uint32_t>(proj.data.size());
    proj.u16(1);
    proj.u16(2);
    proj.u16(3);
    proj.u16(0xFFFFu);
    proj.pad_to(4);

    const auto curve_list_off = static_cast<uint32_t>(proj.data.size());
    proj.u16(1);
    proj.u16(0xFFFFu);
    proj.pad_to(4);

    const auto keymap_list_off = static_cast<uint32_t>(proj.data.size());
    proj.u16(1);
    proj.u16(0xFFFFu);
    proj.pad_to(4);

    const auto layer_list_off = static_cast<uint32_t>(proj.data.size());
    proj.u16(1);
    proj.u16(0xFFFFu);
    proj.pad_to(4);

    const auto fx_off = static_cast<uint32_t>(proj.data.size());
    // FX_TAB: u16 num, u16 pad, then num * 10 bytes (id, macro, maxVoices, prio, vol, pan, key, vgroup)
    auto emit_fx = [&](uint16_t id, uint16_t macro, uint8_t maxv, uint8_t prio, uint8_t vol, uint8_t pan, uint8_t key,
                       uint8_t vg) {
        proj.u16(id);
        proj.u16(macro);
        proj.u8(maxv);
        proj.u8(prio);
        proj.u8(vol);
        proj.u8(pan);
        proj.u8(key);
        proj.u8(vg);
    };
    proj.u16(6);
    proj.u16(0);
    emit_fx(1, 1, 2, 100, 127, 64, 60, 0);
    emit_fx(2, 2, 32, 100, 127, 64, 60, 0);
    emit_fx(3, 3, 4, 100, 127, 64, 60, 0);
    emit_fx(4, 4, 4, 100, 127, 64, 60, 0);
    emit_fx(5, 0x4001u, 4, 100, 127, 64, 60, 0);
    emit_fx(6, 0x8001u, 4, 100, 127, 64, 60, 0);

    proj.pad_to(4);
    const auto end_off = static_cast<uint32_t>(proj.data.size());
    proj.u32(0xFFFFFFFFu);

    sl_store_be32(proj.data.data() + 0, end_off);
    sl_store_be32(proj.data.data() + 8, macro_list_off);
    sl_store_be32(proj.data.data() + 12, sample_list_off);
    sl_store_be32(proj.data.data() + 16, curve_list_off);
    sl_store_be32(proj.data.data() + 20, keymap_list_off);
    sl_store_be32(proj.data.data() + 24, layer_list_off);
    sl_store_be32(proj.data.data() + 28, fx_off);
    bank.proj = std::move(proj.data);
    return bank;
}

TEST_CASE("newsyx/c11_headers_and_layout_check") {
    Env env;
    REQUIRE(env.ok);
    CHECK_EQ(sl_test_newsyx_c(), 0);
}

TEST_CASE("newsyx/init_shutdown_budget_caps_and_math") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));

    sl_newsyx_desc desc{};
    desc.struct_size = sizeof desc;
    desc.max_voices = 16;
    desc.max_studios = 2;
    REQUIRE_EQ(sl_newsyx_init(&desc), SL_OK);
    REQUIRE_EQ(sndInit(64, 8, 8, 4, 0, 0x200000), 0);

    sl_newsyx_stats stats{};
    stats.struct_size = sizeof stats;
    REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.active_voices, 0u);
    CHECK_EQ(stats.groups_pushed, 0u);

    env.step_frames(20);
    REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.frames, 20u);
    CHECK_EQ(stats.idle_frames, 20u);

    CHECK(sndRand() != 0u);
    CHECK_EQ(sndSin(0), 0);
    CHECK(sndSin(1024) > 4000);
    CHECK(sndSin(3072) < -4000);
    uint32_t t = 50;
    sndConvertMs(&t);
    CHECK_EQ(t, 50u << 8);
    CHECK_EQ(sndConvert2Ms(t), 50u);
    CHECK(sndGetPitch(60, (60u << 24) | kRate) > 0u);

    int32_t sorted[4] = {10, 20, 30, 40};
    int32_t key = 30;
    auto* found = static_cast<int32_t*>(sndBSearch(&key, sorted, 4, sizeof(int32_t), [](void* a, void* b) -> int32_t {
        return *static_cast<int32_t*>(a) - *static_cast<int32_t*>(b);
    }));
    REQUIRE(found != nullptr);
    CHECK_EQ(*found, 30);

    sndQuit();
}

TEST_CASE("newsyx/bank_push_pop_and_sample_playback") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
    REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

    SyntheticBank bank = build_synthetic_bank(1);
    const std::vector<uint8_t> proj_orig = bank.proj;
    const std::vector<uint8_t> pool_orig = bank.pool;
    const std::vector<uint8_t> sdir_orig = bank.sdir;

    REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);

    // Caller's big-endian buffers must never be mutated in place.
    CHECK(bank.proj == proj_orig);
    CHECK(bank.pool == pool_orig);
    CHECK(bank.sdir == sdir_orig);

    // Immediately wipe caller's samp buffer (just like PSO frees file_data[3] right after sndPushGroup).
    std::memset(bank.samp.data(), 0, bank.samp.size());

    sl_newsyx_stats stats{};
    stats.struct_size = sizeof stats;
    REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.groups_pushed, 1u);
    CHECK(stats.sample_ram_bytes > 0u);
    CHECK_EQ(stats.sample_vfs_bytes, 0u);

    // PCM16 SFX 1.
    const uint32_t vid = sndFXStart(1, 127, 64);
    REQUIRE(vid != kInvalidId);
    CHECK_EQ(sndFXCheck(vid), vid);
    CHECK(env.step_frames(10) > 1.0);
    env.step_frames(15);
    CHECK_EQ(sndFXCheck(vid), kInvalidId);

    // DSP-ADPCM SFX 3.
    const uint32_t vid_adpcm = sndFXStart(3, 127, 64);
    REQUIRE(vid_adpcm != kInvalidId);
    CHECK(env.step_frames(8) > 0.01);

    // Looping SFX 2 with ADSR + keyoff wait + KeyOff release.
    const uint32_t vid_loop = sndFXStart(2, 127, 64);
    REQUIRE(vid_loop != kInvalidId);
    CHECK(env.step_frames(10) > 0.5);
    CHECK_EQ(sndFXCheck(vid_loop), vid_loop);
    CHECK(sndFXKeyOff(static_cast<int32_t>(vid_loop)) != 0);
    env.step_frames(20);
    CHECK_EQ(sndFXCheck(vid_loop), kInvalidId);

    // Popping group kills active voices and frees sample RAM slab.
    const uint32_t vid_pop = sndFXStart(2, 127, 64);
    REQUIRE(vid_pop != kInvalidId);
    env.step_frames(3);
    REQUIRE(sndPopGroup() != 0u);
    CHECK_EQ(sndFXCheck(vid_pop), kInvalidId);

    REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
    CHECK_EQ(stats.groups_pushed, 0u);
    CHECK_EQ(stats.sample_ram_bytes, 0u);
}

TEST_CASE("newsyx/keymap_layer_playmacro_and_voice_stealing") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
    REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

    SyntheticBank bank = build_synthetic_bank(1);
    REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);

    // Keymap FX 5 -> Macro 1.
    const uint32_t km_vid = sndFXStart(5, 127, 64);
    REQUIRE(km_vid != kInvalidId);
    CHECK(env.step_frames(5) > 0.5);

    // Layer FX 6 -> 2 voices (Macro 1 + Macro 3).
    const uint32_t lay_vid = sndFXStart(6, 127, 64);
    REQUIRE(lay_vid != kInvalidId);
    CHECK(env.step_frames(5) > 0.5);

    // PlayMacro FX 4 -> spawns child Macro 1.
    const uint32_t pm_vid = sndFXStart(4, 127, 64);
    REQUIRE(pm_vid != kInvalidId);
    CHECK(env.step_frames(5) > 0.5);

    // FX 1 has maxVoices = 2: launching 3 instances must steal the oldest.
    env.step_frames(20);
    const uint32_t v1 = sndFXStart(1, 127, 64);
    const uint32_t v2 = sndFXStart(1, 127, 64);
    const uint32_t v3 = sndFXStart(1, 127, 64);
    REQUIRE(v1 != kInvalidId);
    REQUIRE(v2 != kInvalidId);
    REQUIRE(v3 != kInvalidId);
    CHECK_EQ(sndFXCheck(v1), kInvalidId);
    CHECK_EQ(sndFXCheck(v2), v2);
    CHECK_EQ(sndFXCheck(v3), v3);
}

TEST_CASE("newsyx/midi_controllers_master_volume_and_output_mode") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
    REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

    SyntheticBank bank = build_synthetic_bank(1);
    REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);

    // Hard-right pan (127).
    const uint32_t vid = sndFXStart(2, 127, 127);
    REQUIRE(vid != kInvalidId);
    std::vector<float> right_out;
    env.step_frames(6, &right_out);
    double l_energy = 0.0, r_energy = 0.0;
    for (size_t i = 0; i < right_out.size(); i += 2) {
        l_energy += static_cast<double>(right_out[i]) * static_cast<double>(right_out[i]);
        r_energy += static_cast<double>(right_out[i + 1]) * static_cast<double>(right_out[i + 1]);
    }
    CHECK(r_energy > l_energy * 4.0);

    // Switch to mono -> L and R must match.
    sndOutputMode(0);
    std::vector<float> mono_out;
    env.step_frames(4, &mono_out);
    double diff = 0.0;
    for (size_t i = 0; i < mono_out.size(); i += 2)
        diff += std::fabs(mono_out[i] - mono_out[i + 1]);
    CHECK(diff < 1e-3);
    sndOutputMode(1);

    // Pitch bend + CC7 volume mute.
    CHECK(sndFXCtrl14(vid, 0x80, 0x3000) != 0);
    CHECK(sndFXCtrl(vid, 7, 0) != 0);
    env.step_frames(2);
    CHECK(env.step_frames(4) < 1e-4);

    // Restore CC7, then fade master volume to 0 over 20 ms.
    CHECK(sndFXCtrl(vid, 7, 127) != 0);
    CHECK(env.step_frames(4) > 0.1);
    sndVolume(0, 20, 0);
    env.step_frames(6);
    CHECK(env.step_frames(4) < 1e-4);
}

TEST_CASE("newsyx/zero_copy_streams_pcm16_and_adpcm") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
    REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

    // 1. Host-endian PCM16 stream with inactive + manual ARAM update flags (0x30000, PSO CRI ADX pattern).
    const uint32_t num_samples = 1600;
    CHECK_EQ(sndStreamAllocLength(num_samples, 0), num_samples * 2u);
    std::vector<int16_t> pcm_ring(num_samples);
    for (uint32_t i = 0; i < num_samples; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        pcm_ring[i] = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 330.0 * t) * 18000.0);
    }

    static uint32_t s_cb_calls = 0;
    static uint32_t s_cb_user = 0;
    s_cb_calls = 0;
    s_cb_user = 0;
    auto update_cb = [](void*, uint32_t, void*, uint32_t, uint32_t user) -> uint32_t {
        ++s_cb_calls;
        s_cb_user = user;
        return 0;
    };

    const uint32_t stid = sndStreamAllocEx(128, pcm_ring.data(), num_samples, kRate, 127, 64, 0, 0, 0, 0, 0x30000u,
                                           update_cb, 0x1234u, nullptr);
    REQUIRE(stid != kInvalidId);
    CHECK(env.step_frames(4) < 1e-6);
    CHECK_EQ(s_cb_calls, 0u);

    REQUIRE(sndStreamActivate(stid) != 0u);
    sndStreamARAMUpdate(stid, 0, num_samples, 0, 0);
    CHECK(env.step_frames(12) > 1.0);
    CHECK(s_cb_calls >= 2u);
    CHECK_EQ(s_cb_user, 0x1234u);

    sndStreamFrq(stid, 44100);
    sndStreamMixParameterEx(stid, 64, 64, 0, 0, 0);
    CHECK(env.step_frames(4) > 0.1);
    sndStreamDeactivate(stid);
    sndStreamFree(stid);

    // 2. DSP-ADPCM stream (flags = 1).
    const uint32_t adpcm_samples = 1120;
    const uint32_t adpcm_bytes = sndStreamAllocLength(adpcm_samples, 1);
    CHECK_EQ(adpcm_bytes, (adpcm_samples / 14u) * 8u);
    std::vector<uint8_t> adpcm_ring(adpcm_bytes);
    for (uint32_t f = 0; f < adpcm_samples / 14u; ++f) {
        adpcm_ring[f * 8] = 0x0Au;
        for (uint32_t b = 1; b < 8; ++b)
            adpcm_ring[f * 8 + b] = 0x4Cu;
    }
    sl_newsyx_adpcm_stream_info adpcm_info{};
    const uint32_t astid = sndStreamAllocEx(128, adpcm_ring.data(), adpcm_samples, kRate, 127, 64, 0, 0, 0, 0, 1u,
                                            nullptr, 0, &adpcm_info);
    REQUIRE(astid != kInvalidId);
    CHECK(env.step_frames(8) > 0.05);
    sndStreamFree(astid);
}

TEST_CASE("newsyx/aux_reverb_chorus_custom_and_no_aux") {
    // 1. Native ReverbHI + automatic dormancy bypass once tail decays.
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

        SyntheticBank bank = build_synthetic_bank(1);
        REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);

        sl_newsyx_reverb_hi rev{};
        rev.parameter_coloration = 0.5f;
        rev.parameter_mix = 0.8f;
        rev.parameter_time = 0.3f;
        rev.parameter_damping = 0.5f;
        rev.parameter_pre_delay = 0.01f;
        rev.parameter_cross_talk = 0.2f;
        sndAuxCallbackPrepareReverbHI(&rev);
        sndSetAuxProcessingCallbacks(0, sndAuxCallbackReverbHI, &rev, 0xFF, 0, nullptr, nullptr, 0xFF, 0);

        const uint32_t vid = sndFXStart(1, 127, 64);
        REQUIRE(vid != kInvalidId);
        sndFXCtrl(vid, 91, 127);
        CHECK(env.step_frames(18) > 1.0);
        // After the 50 ms sample stops, reverb tail continues producing energy.
        CHECK(env.step_frames(10) > 1e-4);

        // After silence + tail decay, auto-bypass kicks in.
        env.step_frames(300);
        sl_newsyx_stats stats{};
        stats.struct_size = sizeof stats;
        REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
        CHECK(stats.aux_bypassed_frames > 50u);

        // Native Chorus prepare + callback check.
        sl_newsyx_aux_chorus chorus{};
        chorus.base_delay = 10;
        chorus.variation = 2;
        chorus.period = 500;
        CHECK(sndAuxCallbackPrepareChorus(&chorus) != 0u);
        sndSetAuxProcessingCallbacks(0, sndAuxCallbackChorus, &chorus, 0xFF, 0, nullptr, nullptr, 0xFF, 0);
        const uint32_t cvid = sndFXStart(1, 127, 64);
        sndFXCtrl(cvid, 91, 127);
        CHECK(env.step_frames(8) > 0.5);
    }

    // 2. Custom SND_AUX_CALLBACK bridge receives non-zero s32 sends.
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

        struct CustomAux {
            uint32_t calls = 0;
            int64_t saw_nonzero = 0;
        } aux_state;

        auto custom_cb = [](uint8_t reason, sl_newsyx_aux_info* info, void* user) {
            if (reason != 0 || !info)
                return;
            auto* st = static_cast<CustomAux*>(user);
            ++st->calls;
            for (uint32_t i = 0; i < kFrame; ++i) {
                if (info->data.buffer_update.left[i] != 0 || info->data.buffer_update.right[i] != 0)
                    ++st->saw_nonzero;
            }
        };

        sndSetAuxProcessingCallbacks(0, custom_cb, &aux_state, 0xFF, 0, nullptr, nullptr, 0xFF, 0);
        SyntheticBank bank = build_synthetic_bank(1);
        REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);
        const uint32_t vid = sndFXStart(1, 127, 64);
        sndFXCtrl(vid, 91, 127);
        env.step_frames(10);
        CHECK(aux_state.calls >= 5u);
        CHECK(aux_state.saw_nonzero > 0);
    }

    // 3. SL_NEWSYX_NO_AUX skips all aux callbacks cleanly.
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        sl_newsyx_desc desc{};
        desc.struct_size = sizeof desc;
        desc.flags = SL_NEWSYX_NO_AUX;
        REQUIRE_EQ(sl_newsyx_init(&desc), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

        static uint32_t s_should_not_run = 0;
        s_should_not_run = 0;
        sndSetAuxProcessingCallbacks(
            0, [](uint8_t, sl_newsyx_aux_info*, void*) { ++s_should_not_run; }, nullptr, 0xFF, 0, nullptr, nullptr,
            0xFF, 0);
        env.step_frames(10);
        CHECK_EQ(s_should_not_run, 0u);
    }
}

TEST_CASE("newsyx/vfs_zero_ram_sample_streaming_matches_ram_slab") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::current_path() / "tmp" / "kit_newsyx_vfs_test";
    fs::create_directories(tmp_dir);

    SyntheticBank bank = build_synthetic_bank(1);
    const fs::path samp_path = tmp_dir / "bank.samp";
    {
        std::ofstream out(samp_path, std::ios::binary);
        out.write(reinterpret_cast<const char*>(bank.samp.data()), static_cast<std::streamsize>(bank.samp.size()));
    }

    std::vector<float> ram_pcm;
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);
        REQUIRE(sl_newsyx_push_group(bank.proj.data(), bank.proj.size(), 1, bank.samp.data(), bank.samp.size(),
                                     bank.sdir.data(), bank.sdir.size(), bank.pool.data(), bank.pool.size()) != 0u);
        REQUIRE(sndFXStart(1, 127, 64) != kInvalidId);
        env.step_frames(12, &ram_pcm);
    }

    std::vector<float> vfs_pcm;
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        sl_fs_desc fs_desc{};
        fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
        REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
        sl_mount_desc mount{};
        mount.name = "newsyx_test";
        const std::string host_path = tmp_dir.string();
        mount.host_path = host_path.c_str();
        sl_mount mounted{};
        REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);
        REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);
        REQUIRE(sl_newsyx_push_group_vfs(bank.proj.data(), bank.proj.size(), 1, "newsyx_test:/bank.samp", 0,
                                         static_cast<uint32_t>(bank.samp.size()), bank.sdir.data(), bank.sdir.size(),
                                         bank.pool.data(), bank.pool.size()) != 0u);

        sl_newsyx_stats stats{};
        stats.struct_size = sizeof stats;
        REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
        CHECK_EQ(stats.sample_ram_bytes, 0u);
        CHECK(stats.sample_vfs_bytes > 0u);

        REQUIRE(sndFXStart(1, 127, 64) != kInvalidId);
        env.step_frames(12, &vfs_pcm);
        sl_newsyx_shutdown();
        sl_fs_unmount(mounted);
        sl_fs_shutdown();
    }

    REQUIRE_EQ(ram_pcm.size(), vfs_pcm.size());
    REQUIRE(ram_pcm.size() > 0u);
    double max_err = 0.0;
    for (size_t i = 0; i < ram_pcm.size(); ++i)
        max_err = std::max(max_err, static_cast<double>(std::fabs(ram_pcm[i] - vfs_pcm[i])));
    CHECK(max_err < 1e-6);

    // Also verify sl_newsyx_bind_samp_vfs intercepts legacy sndPushGroup with the opaque token!
    std::vector<float> token_pcm;
    {
        Env env;
        REQUIRE(env.ok);
        REQUIRE(env.start_audio(64));
        sl_fs_desc fs_desc{};
        fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
        REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
        sl_mount_desc mount{};
        mount.name = "newsyx_tok";
        const std::string host_path = tmp_dir.string();
        mount.host_path = host_path.c_str();
        sl_mount mounted{};
        REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);
        REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
        REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

        const void* token =
            sl_newsyx_bind_samp_vfs("newsyx_tok:/bank.samp", 0, static_cast<uint32_t>(bank.samp.size()));
        REQUIRE(token != nullptr);
        REQUIRE(sndPushGroup(bank.proj.data(), 1, const_cast<void*>(token), bank.sdir.data(), bank.pool.data()) != 0u);
        sl_newsyx_stats stats{};
        stats.struct_size = sizeof stats;
        REQUIRE_EQ(sl_newsyx_get_stats(&stats), SL_OK);
        CHECK_EQ(stats.sample_ram_bytes, 0u);
        CHECK(stats.sample_vfs_bytes > 0u);

        sl_newsyx_parameter p{};
        p.ctrl = 7;
        p.para_data.value14 = 0x3F80u;
        sl_newsyx_parameter_info pinfo{};
        pinfo.num_para = 1;
        pinfo.para_array = &p;
        REQUIRE(sndFXStartParaInfo(1, 127, 64, 0, &pinfo) != kInvalidId);
        env.step_frames(12, &token_pcm);
        sl_newsyx_shutdown();
        sl_fs_unmount(mounted);
        sl_fs_shutdown();
    }
    REQUIRE_EQ(ram_pcm.size(), token_pcm.size());
    double token_err = 0.0;
    for (size_t i = 0; i < ram_pcm.size(); ++i)
        token_err = std::max(token_err, static_cast<double>(std::fabs(ram_pcm[i] - token_pcm[i])));
    CHECK(token_err < 1e-6);

    fs::remove_all(tmp_dir);
}

TEST_CASE("newsyx/console_order_stream_flag") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    sl_newsyx_desc desc{};
    desc.struct_size = sizeof desc;
    desc.flags = SL_NEWSYX_STREAMS_CONSOLE_ORDER;
    REQUIRE_EQ(sl_newsyx_init(&desc), SL_OK);
    REQUIRE_EQ(sndInit(32, 4, 8, 2, 0, 0), 0);

    const uint32_t n = 1600;
    std::vector<uint8_t> be_pcm(n * 2);
    for (uint32_t i = 0; i < n; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kRate);
        const auto s = static_cast<int16_t>(std::sin(2.0 * 3.14159265358979 * 440.0 * t) * 18000.0);
        sl_store_be16(&be_pcm[i * 2], static_cast<uint16_t>(s));
    }
    const uint32_t stid = sndStreamAllocEx(128, be_pcm.data(), n, kRate, 127, 64, 0, 0, 0, 0, 0, nullptr, 0, nullptr);
    REQUIRE(stid != kInvalidId);
    CHECK(env.step_frames(8) > 1.0);
    sndStreamFree(stid);
}

TEST_CASE("newsyx/performance_budget_idle_and_32_voices") {
    Env env;
    REQUIRE(env.ok);
    REQUIRE(env.start_audio(64));
    REQUIRE_EQ(sl_newsyx_init(nullptr), SL_OK);
    REQUIRE_EQ(sndInit(64, 8, 32, 2, 0, 0), 0);

    SyntheticBank bank = build_synthetic_bank(1);
    REQUIRE(sndPushGroup(bank.proj.data(), 1, bank.samp.data(), bank.sdir.data(), bank.pool.data()) != 0u);

    const auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 2000; ++i)
        sl_newsyx_frame();
    const auto t1 = std::chrono::steady_clock::now();
    const double idle_us_per_frame = std::chrono::duration<double, std::micro>(t1 - t0).count() / 2000.0;

    for (int i = 0; i < 32; ++i)
        REQUIRE(sndFXStart(2, 100, static_cast<uint8_t>((i * 4) & 0x7F)) != kInvalidId);
    std::vector<int16_t> sbuf(1600, 1000);
    const uint32_t st0 = sndStreamAllocEx(128, sbuf.data(), 1600, kRate, 127, 64, 0, 0, 0, 0, 0, nullptr, 0, nullptr);
    const uint32_t st1 = sndStreamAllocEx(128, sbuf.data(), 1600, kRate, 127, 64, 0, 0, 0, 0, 0, nullptr, 0, nullptr);
    REQUIRE(st0 != kInvalidId);
    REQUIRE(st1 != kInvalidId);

    const auto t2 = std::chrono::steady_clock::now();
    for (int i = 0; i < 1000; ++i)
        sl_newsyx_frame();
    const auto t3 = std::chrono::steady_clock::now();
    const double active_us_per_frame = std::chrono::duration<double, std::micro>(t3 - t2).count() / 1000.0;

    std::printf("[newsyx perf] idle: %.3f us/frame | 32 voices + 2 streams: %.3f us/frame (budget: 5000 us)\n",
                idle_us_per_frame, active_us_per_frame);
    CHECK(idle_us_per_frame < 50.0);
    CHECK(active_us_per_frame < 1000.0);

    sndStreamFree(st0);
    sndStreamFree(st1);
}

} // namespace
