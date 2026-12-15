// SPDX-License-Identifier: GPL-3.0-or-later
// The MusyX layer under its MusyX names, with a fake rest of MusyX (musyx_game.c): the kit's set-up and its limits,
// hwInit's start of core audio and the frame's passes in interrupt context, the ARAM's zero buffer and samples, a
// PCM16 voice that plays, loops, reports its position and ends with its message, the aux callbacks on their three
// buffers, studio inputs and unheard studios counted, a port's own audio, hwInit's failure as the original's, and each
// voice's first studio.
#include <sonar/audio.h>
#include <sonar/dev/audio.h>
#include <sonar/fs.h>
#include <sonar/kit/musyx/layouts.h>
#include <sonar/kit/musyx/musyx.h>
#include <sonar/os.h>
#include <sonar/runtime.h>

#include "os/hold.h"

#include "musyx_game.h"
#include "sl_test.hpp"

#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

extern "C" int sl_test_musyx_c(void);

namespace {

constexpr uint32_t kFrame = 160;
constexpr uint32_t kConsoleRate = 32029;
// The ARAM address of the first sample stored: the zero buffer's 1280 bytes after the default base.
constexpr uint32_t kFirstSample = 0x4000 + 1280;

// The library for one case, with the fake rest of MusyX cleared; the kit's shutdown at its end.
struct Library {
    Library() {
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        init.flags = SL_INIT_NO_LOG_FILE;
        started = sl_init(&init) == SL_OK;
        sl_test_musyx_game_reset();
    }
    ~Library() {
        sl_musyx_shutdown();
        sl_shutdown();
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    bool started = false;
};

// Core os in deterministic mode on a clock the case moves, from time base 0, and the case's thread a game thread.
// hwInit then paces core audio by os alarms, into the null sink.
struct Os {
    Os() {
        sl_os_desc desc{};
        sl_os_calendar start{};
        desc.deterministic = 1;
        desc.time_fn = [](void* user) { return static_cast<std::atomic<uint64_t>*>(user)->load(); };
        desc.time_user = &ns;
        start.year = 2000;
        start.month = 1;
        start.day = 1;
        desc.start_calendar = &start;
        started = sl_os_start(&desc) == SL_OK;
        sl_os_thread_desc thread{};
        thread.name = "test-main";
        attached = started && sl_os_thread_attach(&thread, &self) == SL_OK;
    }
    ~Os() {
        sl_musyx_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
    }
    Os(const Os&) = delete;
    Os& operator=(const Os&) = delete;

    // Runs `n` more audio frames of the audio hwInit started at time 0: frame k ends at
    // floor(k * 160 * hz / 32029) ticks.
    void frames(uint64_t n) {
        done += n;
        sl_os_hold_begin();
        ns.store(sl_os_ticks_to_ns(done * kFrame * sl_os_time_base_hz() / kConsoleRate));
        sl_os_irq_dispatch();
        sl_os_hold_end();
    }

    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    uint64_t done = 0;
    bool started = false;
    bool attached = false;
};

sl_musyx_stats stats() {
    sl_musyx_stats s{};
    sl_musyx_get_stats(&s);
    return s;
}

uint64_t loud_frames() {
    sl_audio_mix_stats s{};
    sl_audio_get_mix_stats(&s);
    return s.loud_frames;
}

// `n` samples of `value` as the console's PCM16, big-endian.
std::vector<uint8_t> pcm16(uint32_t n, int16_t value) {
    std::vector<uint8_t> bytes(n * 2u);
    for (uint32_t i = 0; i < n; ++i) {
        bytes[2 * i] = static_cast<uint8_t>(static_cast<uint16_t>(value) >> 8);
        bytes[2 * i + 1] = static_cast<uint8_t>(value);
    }
    return bytes;
}

// Stores a PCM16 sample as MusyX's sample manager does, and returns its ARAM address.
uint32_t save_pcm16(const std::vector<uint8_t>& bytes) {
    sl_musyx_sample_header header{};
    header.length = (2u << 24) | static_cast<uint32_t>(bytes.size() / 2);
    sl_musyx_sample_header* p = &header;
    uintptr_t data = reinterpret_cast<uintptr_t>(bytes.data());
    hwSaveSample(&p, &data);
    return static_cast<uint32_t>(data);
}

// Starts voice `v` on the PCM16 sample at `addr` as synth does: the default envelope, polyphase source, no ITD, at
// pitch 1.0, at `vol` and `auxa` from the center front, on `studio`.
void start_pcm16(int32_t v, uint32_t addr, uint32_t length, bool loop, int32_t user, float vol, float auxa,
                 uint8_t studio = 0) {
    sl_musyx_sample_info info{};
    info.addr = addr;
    info.length = length;
    info.loop = 0;
    info.loop_length = loop ? length : 0;
    info.comp_type = 2;
    hwInitSamplePlayback(v, 7, &info, 1, 100, user, 1, 1);
    hwStart(v, studio);
    hwSetVolume(v, 0, vol, 0x400000, 0, auxa, 0.0f);
    hwSetPitch(v, 0x1000);
}

// A constant 8000 through the full envelope and the center's 0.7079 on left and right, in core's units.
const double kCenter = 8000.0 / 32768.0 * (32767.0 / 32768.0) * (23195.0 / 32768.0);

} // namespace

TEST_CASE("musyx.h and layouts.h compile as C") { CHECK_EQ(sl_test_musyx_c(), 0); }

TEST_CASE("init takes the ARAM's size and base within their limits, once until shutdown") {
    Library library;
    REQUIRE(library.started);
    std::vector<uint8_t> aram(64u << 10);
    sl_musyx_desc desc{};

    desc.struct_size = 4;
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc = sl_musyx_desc{};
    desc.aram_size = SL_MUSYX_ARAM_MAX + 1;
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc = sl_musyx_desc{};
    desc.aram = aram.data();
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.aram_size = static_cast<uint32_t>(aram.size());
    desc.aram_base = 0x4010;
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.aram_base = 0x20000;
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    // The zero buffer's 1280 bytes must fit after the base.
    desc.aram_base = desc.aram_size - 1024;
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_INVALID_ARGUMENT);
    desc.aram_base = desc.aram_size - 1280;
    CHECK_EQ(sl_musyx_init(&desc), SL_OK);
    CHECK_EQ(sl_musyx_init(&desc), SL_ERROR_ALREADY_INITIALIZED);
    CHECK_EQ(sl_musyx_init(nullptr), SL_ERROR_ALREADY_INITIALIZED);
    sl_musyx_shutdown();
    sl_musyx_shutdown();

    // Its own ARAM, the console's 16 MiB or a size the port gives.
    CHECK_EQ(sl_musyx_init(nullptr), SL_OK);
    sl_musyx_shutdown();
    desc = sl_musyx_desc{};
    desc.aram_size = 1u << 20;
    CHECK_EQ(sl_musyx_init(&desc), SL_OK);

    CHECK_EQ(sl_musyx_get_stats(nullptr), SL_ERROR_INVALID_ARGUMENT);
    sl_musyx_stats s{};
    s.struct_size = 4;
    CHECK_EQ(sl_musyx_get_stats(&s), SL_ERROR_INVALID_ARGUMENT);
    s = sl_musyx_stats{};
    s.frames = 99;
    CHECK_EQ(sl_musyx_get_stats(&s), SL_OK);
    CHECK_EQ(s.struct_size, sizeof(sl_musyx_stats));
    CHECK_EQ(s.frames, 0u);
}

TEST_CASE("hwInit starts core audio; each frame runs MusyX's passes in interrupt context while sndActive is set") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);

    uint32_t frq = 0;
    CHECK_EQ(sl_audio_is_initialized(), 0);
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    CHECK_EQ(frq, 32000u);
    CHECK_EQ(synthInfo.num_samples, 0x20u);
    REQUIRE_EQ(sl_audio_is_initialized(), 1);
    CHECK_EQ(hwFrq2Pitch(32000), 0x1000u);
    CHECK_EQ(hwFrq2Pitch(16000), 0x800u);

    // Interrupts are enabled again once hwInit succeeds.
    const int was = sl_os_irq_disable();
    CHECK_EQ(was, 0);
    sl_os_irq_restore(was);

    os.frames(2);
    CHECK_EQ(sl_audio_frame_count(), 2u);
    CHECK_EQ(sl_test_musyx_game.seq, 0);
    CHECK_EQ(stats().frames, 0u);

    sndActive = 1;
    os.frames(3);
    CHECK_EQ(sl_audio_frame_count(), 5u);
    CHECK_EQ(stats().frames, 3u);
    // Five milliseconds of sequencer and synthesizer a frame, at the offsets 0 to 4, then the rest once.
    CHECK_EQ(sl_test_musyx_game.seq, 15);
    CHECK_EQ(sl_test_musyx_game.synth, 15);
    CHECK_EQ(sl_test_musyx_game.delta, 0x100u);
    CHECK_EQ(sl_test_musyx_game.offsets, 0x1F);
    CHECK_EQ(sl_test_musyx_game.s3d, 3);
    CHECK_EQ(sl_test_musyx_game.stream, 3);
    CHECK_EQ(sl_test_musyx_game.stream_loops, 3);
    CHECK_EQ(sl_test_musyx_game.vs, 3);
    CHECK_EQ(sl_test_musyx_game.outside_interrupt, 0);
    CHECK_EQ(hwGetTimeOffset(), 0u);

    // Shutdown stops the audio hwInit started, and the frame no longer runs.
    sl_musyx_shutdown();
    CHECK_EQ(sl_audio_is_initialized(), 0);
    sl_musyx_frame();
    CHECK_EQ(sl_test_musyx_game.seq, 15);
}

TEST_CASE("a failed hwInit returns -1 and leaves interrupts disabled, as the original did") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);

    // Less heap than the audio interface's buffers.
    sl_test_musyx_game.heap_limit = 0x800;
    uint32_t frq = 0;
    CHECK_EQ(hwInit(&frq, 16, 2, 0), -1);
    CHECK_EQ(sl_audio_is_initialized(), 0);
    // Bug 10, kept: the level stays at 1, interrupts disabled.
    CHECK(sl_os_irq_enable() != 0);

    // Room for the buffers but not the voices.
    sl_test_musyx_game_reset();
    sl_test_musyx_game.heap_limit = 0x2000;
    CHECK_EQ(hwInit(&frq, 16, 2, 0), -1);
    CHECK_EQ(sl_audio_is_initialized(), 0);
    CHECK(sl_os_irq_enable() != 0);

    sl_test_musyx_game_reset();
    CHECK_EQ(hwInit(&frq, 16, 2, 0), 0);
    CHECK_EQ(sl_audio_is_initialized(), 1);
    const int was = sl_os_irq_disable();
    CHECK_EQ(was, 0);
    sl_os_irq_restore(was);
}

TEST_CASE("each voice starts on studio 0, whatever the heap held, which a stream's first volume reads (bug 17)") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);

    // 0xBE, AddressSanitizer's fill of a new block: as a studio, past the table's 8.
    sl_test_musyx_game_fill_heap(0xBE);
    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    for (int32_t v = 0; v < 16; ++v)
        CHECK_EQ(sl_test_musyx_voice_studio(v), 0);
    // The other cases' heap as it was, zeroed.
    sl_test_musyx_game_fill_heap(0);
}

TEST_CASE("a PCM16 voice plays from ARAM after the zero buffer, loops, and reports where it is") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);

    std::vector<uint8_t> aram(1u << 20, 0xAA);
    sl_musyx_desc desc{};
    desc.aram = aram.data();
    desc.aram_size = static_cast<uint32_t>(aram.size());
    REQUIRE_EQ(sl_musyx_init(&desc), SL_OK);
    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);

    // The zero buffer at the SDK's base, and nothing else touched.
    hwInitSampleMem(0, static_cast<uint32_t>(aram.size()));
    CHECK_EQ(aram[0x4000 - 1], 0xAA);
    bool zeros = true;
    for (uint32_t i = 0x4000; i < kFirstSample; ++i)
        zeros = zeros && aram[i] == 0;
    CHECK(zeros);
    CHECK_EQ(aram[kFirstSample], 0xAA);

    // A sample's bytes, and zeros to the next 32.
    const uint32_t n = 4001;
    const std::vector<uint8_t> sample = pcm16(n, 8000);
    const uint32_t addr = save_pcm16(sample);
    CHECK_EQ(addr, kFirstSample);
    CHECK(std::memcmp(&aram[addr], sample.data(), sample.size()) == 0);
    bool padded = true;
    for (uint32_t i = addr + n * 2; i < addr + 8032; ++i)
        padded = padded && aram[i] == 0;
    CHECK(padded);
    CHECK_EQ(aram[addr + 8032], 0xAA);
    CHECK_EQ(save_pcm16(pcm16(16, 1)), addr + 8032);

    sndActive = 1;
    start_pcm16(0, addr, n, true, 0, 1.0f, 0.0f);
    CHECK(hwIsActive(0) != 0u);
    CHECK_EQ(hwGetPos(0), 0u);
    os.frames(5);
    CHECK(hwIsActive(0) != 0u);
    CHECK(loud_frames() > 0u);
    // The position the DSP last wrote back, at the start of the fifth frame: four frames played.
    CHECK_EQ(hwGetPos(0), 4 * kFrame);

    // Looping: still playing well past the sample's end.
    os.frames(40);
    CHECK(hwIsActive(0) != 0u);
    CHECK(hwGetPos(0) < n);
    const sl_musyx_stats s = stats();
    CHECK_EQ(s.voice_errors, 0u);
    CHECK_EQ(s.transfer_errors, 0u);
    CHECK_EQ(s.unheard_voices, 0u);

    // Off: silent once the depop fade has run.
    hwOff(0);
    CHECK_EQ(hwIsActive(0), 0u);
    os.frames(2);
    const uint64_t loud = loud_frames();
    os.frames(3);
    CHECK_EQ(loud_frames(), loud);
}

namespace {

struct Messages {
    int count = 0;
    uint32_t mesg = 0xFFFFFFFFu;
    uint32_t data = 0;
    int outside_interrupt = 0;
};
Messages g_messages;

uint32_t on_message(uint32_t mesg, uint32_t data) {
    ++g_messages.count;
    g_messages.mesg = mesg;
    g_messages.data = data;
    if (!sl_os_is_irq_active())
        ++g_messages.outside_interrupt;
    return 0;
}

} // namespace

TEST_CASE("a voice that does not loop ends at its length with message 0 and its user value") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_messages = Messages{};

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    hwSetMesgCallback(on_message);
    const uint32_t addr = save_pcm16(pcm16(2 * kFrame, 8000));

    sndActive = 1;
    start_pcm16(3, addr, 2 * kFrame, false, 0x55, 1.0f, 0.0f);
    // Started in the first frame, at 160 samples a frame by synth's count: still playing when the third begins.
    os.frames(2);
    CHECK(hwIsActive(3) != 0u);
    CHECK_EQ(g_messages.count, 0);
    os.frames(1);
    CHECK_EQ(hwIsActive(3), 0u);
    CHECK_EQ(g_messages.count, 1);
    CHECK_EQ(g_messages.mesg, 0u);
    CHECK_EQ(g_messages.data, 0x55u);
    CHECK_EQ(g_messages.outside_interrupt, 0);
    os.frames(3);
    CHECK_EQ(g_messages.count, 1);

    // An envelope that ends ends the voice with message 0 too, twice: bug 2, kept.
    start_pcm16(4, addr, 2 * kFrame, true, 0x66, 1.0f, 0.0f);
    os.frames(2);
    CHECK(hwIsActive(4) != 0u);
    sl_test_musyx_game.envelope_done = 1;
    os.frames(1);
    CHECK_EQ(hwIsActive(4), 0u);
    CHECK_EQ(g_messages.count, 3);
    CHECK_EQ(g_messages.mesg, 0u);
    CHECK_EQ(g_messages.data, 0x66u);
    os.frames(2);
    CHECK_EQ(g_messages.count, 3);
}

namespace {

struct AuxSeen {
    int calls = 0;
    int other_reasons = 0;
    void* user = nullptr;
    int32_t* lefts[8] = {};
    int32_t peak_left = 0;
    int32_t peak_right = 0;
    int32_t peak_surround = 0;
    int32_t low_left = 0;
    int outside_interrupt = 0;
    bool pass = false;
};
AuxSeen g_aux;

int32_t peak(const int32_t* line) {
    int32_t m = 0;
    for (uint32_t i = 0; i < kFrame; ++i)
        m = std::abs(line[i]) > m ? std::abs(line[i]) : m;
    return m;
}

void on_aux(uint8_t reason, sl_musyx_aux_info* info, void* user) {
    if (reason != 0)
        ++g_aux.other_reasons;
    if (!sl_os_is_irq_active())
        ++g_aux.outside_interrupt;
    g_aux.user = user;
    if (g_aux.calls < 8)
        g_aux.lefts[g_aux.calls] = info->data.buffer_update.left;
    ++g_aux.calls;
    int32_t* const lines[3] = {info->data.buffer_update.left, info->data.buffer_update.right,
                               info->data.buffer_update.surround};
    const int32_t l = peak(lines[0]);
    g_aux.peak_left = l > g_aux.peak_left ? l : g_aux.peak_left;
    g_aux.peak_right = peak(lines[1]) > g_aux.peak_right ? peak(lines[1]) : g_aux.peak_right;
    g_aux.peak_surround = peak(lines[2]) > g_aux.peak_surround ? peak(lines[2]) : g_aux.peak_surround;
    // The steady part: the last sample of each frame once the voice plays.
    if (l != 0)
        g_aux.low_left =
            g_aux.low_left == 0 || lines[0][kFrame - 1] < g_aux.low_left ? lines[0][kFrame - 1] : g_aux.low_left;
    if (!g_aux.pass) {
        for (int32_t* line : lines)
            std::memset(line, 0, kFrame * sizeof(int32_t));
    }
}

} // namespace

TEST_CASE("the heard studio's aux A callback gets the frame before's sends in the DSP's units, on three buffers") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_aux = AuxSeen{};

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    const uint32_t addr = save_pcm16(pcm16(4000, 8000));
    hwSetAUXProcessingCallbacks(0, on_aux, &g_aux, nullptr, nullptr);

    // Sent to aux A alone.
    sndActive = 1;
    start_pcm16(0, addr, 4000, true, 0, 0.0f, 1.0f);
    os.frames(7);
    CHECK(g_aux.calls >= 5);
    CHECK_EQ(g_aux.other_reasons, 0);
    CHECK_EQ(g_aux.outside_interrupt, 0);
    CHECK_EQ(g_aux.user, &g_aux);
    // 8000 at 0.7079: about 5663 in the DSP's units.
    const int32_t expected = static_cast<int32_t>(std::lround(kCenter * 32768.0));
    CHECK(g_aux.peak_left >= expected - 60);
    CHECK(g_aux.peak_left <= expected + 60);
    CHECK(g_aux.low_left >= expected - 60);
    CHECK_EQ(g_aux.peak_right, g_aux.peak_left);
    CHECK_EQ(g_aux.peak_surround, 0);
    // salAuxFrame's three buffers in turn.
    CHECK(g_aux.lefts[0] != g_aux.lefts[1]);
    CHECK(g_aux.lefts[1] != g_aux.lefts[2]);
    CHECK(g_aux.lefts[0] != g_aux.lefts[2]);
    CHECK_EQ(g_aux.lefts[3], g_aux.lefts[0]);
    CHECK_EQ(g_aux.lefts[4], g_aux.lefts[1]);
    // The callback cleared what it got, and the voice sends nothing to the main buses.
    CHECK_EQ(loud_frames(), 0u);

    // What it leaves is mixed into the main buses.
    g_aux.pass = true;
    os.frames(4);
    CHECK(loud_frames() > 0u);
    CHECK_EQ(stats().aux_skipped, 0u);

    // With sndActive clear the layer ran no frame, so the callback is skipped and counted, once a frame.
    sndActive = 0;
    const int before_skip = g_aux.calls;
    os.frames(2);
    CHECK_EQ(g_aux.calls, before_skip);
    CHECK_EQ(stats().aux_skipped, 2u);
    sndActive = 1;

    // Without a callback the bus is dropped, as on the console.
    hwSetAUXProcessingCallbacks(0, nullptr, nullptr, nullptr, nullptr);
    os.frames(4);
    const uint64_t loud = loud_frames();
    const int calls = g_aux.calls;
    os.frames(4);
    CHECK_EQ(loud_frames(), loud);
    CHECK_EQ(g_aux.calls, calls);
    CHECK_EQ(stats().aux_skipped, 2u);
}

TEST_CASE("studio inputs and voices on a studio core does not play are counted, and those voices are silent") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    const uint32_t addr = save_pcm16(pcm16(4000, 8000));

    hwActivateStudio(1, 0, SL_MUSYX_STUDIO_TYPE_STD);
    sl_musyx_studio_input input{};
    input.vol = 127;
    input.src_studio = 1;
    hwAddInput(0, &input);
    CHECK_EQ(stats().lost_inputs, 1u);

    sndActive = 1;
    start_pcm16(0, addr, 4000, true, 0, 1.0f, 0.0f, 1);
    os.frames(3);
    CHECK(hwIsActive(0) != 0u);
    CHECK_EQ(stats().unheard_voices, 3u);
    CHECK_EQ(loud_frames(), 0u);

    hwRemoveInput(0, &input);
    hwDeactivateStudio(1);
    CHECK_EQ(stats().lost_inputs, 1u);
}

namespace {

struct Captured {
    std::vector<float> left;
    std::vector<float> right;
    uint32_t channels = 0;
    uint32_t rate = 0;
};
Captured g_captured;

void on_capture(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate) {
    (void)user;
    g_captured.channels = channels;
    g_captured.rate = rate;
    for (uint32_t i = 0; i < frames && channels >= 2; ++i) {
        g_captured.left.push_back(samples[i * channels]);
        g_captured.right.push_back(samples[i * channels + 1]);
    }
}

} // namespace

TEST_CASE("with audio the port started, hwInit uses it; the voice's level comes out, and shutdown leaves it running") {
    Library library;
    REQUIRE(library.started);
    g_captured = Captured{};

    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    REQUIRE_EQ(sl_audio_init(&audio), SL_OK);

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    const uint32_t addr = save_pcm16(pcm16(4000, 8000));
    sndActive = 1;
    start_pcm16(0, addr, 4000, true, 0, 1.0f, 0.0f);
    REQUIRE_EQ(sl_audio_step(6), SL_OK);
    CHECK_EQ(stats().frames, 6u);
    CHECK_EQ(g_captured.rate, kConsoleRate);
    REQUIRE_EQ(g_captured.left.size(), 6u * kFrame);

    // From the third frame on, the steady level on left and right.
    float low = 1.0f;
    float high = 0.0f;
    for (size_t i = 2 * kFrame; i < g_captured.left.size(); ++i) {
        low = std::fmin(low, std::fmin(g_captured.left[i], g_captured.right[i]));
        high = std::fmax(high, std::fmax(g_captured.left[i], g_captured.right[i]));
    }
    CHECK(low >= static_cast<float>(kCenter * 0.99));
    CHECK(high <= static_cast<float>(kCenter * 1.01));

    sl_musyx_shutdown();
    CHECK_EQ(sl_audio_is_initialized(), 1);
    CHECK_EQ(sl_audio_step(1), SL_OK);
    sl_audio_shutdown();
}

namespace {

// Plays a looping 16-bit PCM stream as MusyX's streamHandle starts one, on audio the case started: a stream buffer
// filled through hwFlushStream from the game's buffer of `value` as its code wrote it, the voice started with no
// sample at the buffer. Returns the left channel's level in the last frame, or -1 when a step failed.
float stream_level(uint32_t flags, int16_t value) {
    g_captured = Captured{};
    sl_musyx_desc desc{};
    desc.flags = flags;
    if (sl_musyx_init(&desc) != SL_OK)
        return -1.0f;
    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    if (sl_audio_init(&audio) != SL_OK)
        return -1.0f;
    uint32_t frq = 0;
    float level = -1.0f;
    if (hwInit(&frq, 16, 2, 0) == 0) {
        hwInitSampleMem(0, 1u << 20);
        const uint32_t n = 4000;
        std::vector<int16_t> buffer(n, value);
        const uint8_t id = hwInitStream(n * 2);
        hwFlushStream(reinterpret_cast<uint8_t*>(buffer.data()), 0, n * 2, id, nullptr, 0);
        sl_musyx_sample_info info{};
        info.addr = hwGetStreamPlayBuffer(id);
        info.length = n;
        info.loop = 0;
        info.loop_length = n;
        info.comp_type = 2;
        sndActive = 1;
        hwInitSamplePlayback(0, 0xFFFF, &info, 1, -1, 0, 1, 1);
        hwStart(0, 0);
        hwSetVolume(0, 0, 1.0f, 0x400000, 0, 0.0f, 0.0f);
        hwSetPitch(0, 0x1000);
        if (sl_audio_step(6) == SL_OK && g_captured.left.size() == 6u * kFrame)
            level = g_captured.left.back();
    }
    sl_musyx_shutdown();
    sl_audio_shutdown();
    return level;
}

} // namespace

TEST_CASE("a 16-bit PCM stream plays the game's values in the host's order, or the console's when the port says so") {
    Library library;
    REQUIRE(library.started);

    // 8000 is 0x1F40; read in the console's order, the host's bytes are 0x401F, 16415.
    const float host = stream_level(0, 8000);
    CHECK_NEAR(host, kCenter, kCenter * 0.01);
    const float console = stream_level(SL_MUSYX_STREAMS_CONSOLE_ORDER, 8000);
    CHECK_NEAR(console, kCenter * 16415.0 / 8000.0, kCenter * 0.01);

    sl_musyx_desc unknown{};
    unknown.flags = 0x2u;
    CHECK_EQ(sl_musyx_init(&unknown), SL_ERROR_INVALID_ARGUMENT);
}

namespace {

struct CallbackAram {
    std::vector<uint8_t> mem;
    uint64_t reads = 0;
    uint64_t writes = 0;
    uint64_t zeros = 0;

    static void read(void* user, uint32_t addr, void* dst, uint32_t size) {
        auto* self = static_cast<CallbackAram*>(user);
        ++self->reads;
        if (addr + size <= self->mem.size())
            std::memcpy(dst, self->mem.data() + addr, size);
        else
            std::memset(dst, 0, size);
    }
    static void write(void* user, uint32_t addr, const void* src, uint32_t size) {
        auto* self = static_cast<CallbackAram*>(user);
        ++self->writes;
        if (addr + size <= self->mem.size())
            std::memcpy(self->mem.data() + addr, src, size);
    }
    static void zero(void* user, uint32_t addr, uint32_t size) {
        auto* self = static_cast<CallbackAram*>(user);
        ++self->zeros;
        if (addr + size <= self->mem.size())
            std::memset(self->mem.data() + addr, 0, size);
    }
};

// Runs a deterministic multi-voice scenario (looping multi-burst DSP-ADPCM, PCM16 BE, PCM8, and a host-order
// PCM16 stream) using either flat ARAM or callback-backed ARAM, returning the captured stereo mix.
Captured run_callback_aram_scenario(bool use_callbacks, CallbackAram* cb_out) {
    g_captured = Captured{};
    std::vector<uint8_t> flat_mem(1u << 20, 0);
    CallbackAram cb{};
    cb.mem.assign(1u << 20, 0);

    sl_musyx_desc desc{};
    desc.aram_size = 1u << 20;
    if (use_callbacks) {
        desc.aram_read = CallbackAram::read;
        desc.aram_write = CallbackAram::write;
        desc.aram_zero = CallbackAram::zero;
        desc.aram_user = &cb;
    } else {
        desc.aram = flat_mem.data();
    }
    REQUIRE_EQ(sl_musyx_init(&desc), SL_OK);

    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    REQUIRE_EQ(sl_audio_init(&audio), SL_OK);

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);

    // Voice 0: 64 DSP-ADPCM frames (512 bytes > 256-byte burst buffer, 896 samples) looping from sample 140.
    constexpr uint32_t kAdpcmFrames = 64;
    constexpr uint32_t kAdpcmSamples = kAdpcmFrames * 14;
    std::vector<uint8_t> adpcm(kAdpcmFrames * 8);
    for (uint32_t f = 0; f < kAdpcmFrames; ++f) {
        const uint8_t pred = static_cast<uint8_t>(f & 3u);
        const uint8_t scale = static_cast<uint8_t>(4u + (f % 5u));
        adpcm[f * 8] = static_cast<uint8_t>((pred << 4) | scale);
        for (uint32_t b = 1; b < 8; ++b)
            adpcm[f * 8 + b] = static_cast<uint8_t>(((f * 19u + b * 53u) ^ 0x5Au) & 0xFFu);
    }
    sl_musyx_adpcm_info adpcm_info{};
    adpcm_info.num_coef = 8;
    adpcm_info.initial_ps = adpcm[0];
    adpcm_info.loop_ps = adpcm[10 * 8];
    adpcm_info.loop_y0 = -120;
    adpcm_info.loop_y1 = 340;
    const int16_t coefs[8][2] = {{0, 0},        {2048, 0},     {0, 2048},     {1024, 1024},
                                 {4096, -2048}, {3584, -1536}, {3072, -1024}, {4608, -2560}};
    std::memcpy(adpcm_info.coef_tab, coefs, sizeof(coefs));
    sl_musyx_sample_header adpcm_hdr{};
    adpcm_hdr.length = kAdpcmSamples; // comp_type 0 in top 8 bits
    sl_musyx_sample_header* p_hdr = &adpcm_hdr;
    uintptr_t adpcm_addr = reinterpret_cast<uintptr_t>(adpcm.data());
    hwSaveSample(&p_hdr, &adpcm_addr);

    // Voice 1: PCM16 big-endian ramp (500 samples > 256-byte burst).
    std::vector<uint8_t> p16(500 * 2);
    for (uint32_t i = 0; i < 500; ++i) {
        const int16_t v = static_cast<int16_t>((static_cast<int32_t>(i) - 250) * 30);
        p16[2 * i] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
        p16[2 * i + 1] = static_cast<uint8_t>(v);
    }
    const uint32_t p16_addr = save_pcm16(p16);

    // Voice 2: PCM8 (400 samples > 256-byte burst).
    std::vector<uint8_t> p8(400);
    for (uint32_t i = 0; i < 400; ++i)
        p8[i] = static_cast<uint8_t>(static_cast<int8_t>((static_cast<int32_t>(i % 64) - 32) * 3));
    sl_musyx_sample_header p8_hdr{};
    p8_hdr.length = (3u << 24) | 400u;
    p_hdr = &p8_hdr;
    uintptr_t p8_addr = reinterpret_cast<uintptr_t>(p8.data());
    hwSaveSample(&p_hdr, &p8_addr);

    // Voice 3: Host-order PCM16 stream (600 samples).
    std::vector<int16_t> stream_buf(600);
    for (uint32_t i = 0; i < 600; ++i)
        stream_buf[i] = static_cast<int16_t>((i & 1u) ? 4500 : -4500);
    const uint8_t stream_id = hwInitStream(600 * 2);
    hwFlushStream(reinterpret_cast<uint8_t*>(stream_buf.data()), 0, 600 * 2, stream_id, nullptr, 0);

    sndActive = 1;

    sl_musyx_sample_info s0{};
    s0.addr = static_cast<uint32_t>(adpcm_addr);
    s0.extra_data = &adpcm_info;
    s0.length = kAdpcmSamples;
    s0.loop = 140;
    s0.loop_length = kAdpcmSamples - 140;
    s0.comp_type = 0;
    hwInitSamplePlayback(0, 7, &s0, 1, 100, 0, 1, 1);
    hwStart(0, 0);
    hwSetVolume(0, 0, 0.7f, 0x200000, 0, 0.0f, 0.0f);
    hwSetPitch(0, 0x1234);

    start_pcm16(1, p16_addr, 500, true, 0, 0.5f, 0.0f);
    hwSetPitch(1, 0x0E00);

    sl_musyx_sample_info s2{};
    s2.addr = static_cast<uint32_t>(p8_addr);
    s2.length = 400;
    s2.loop = 64;
    s2.loop_length = 336;
    s2.comp_type = 3;
    hwInitSamplePlayback(2, 7, &s2, 1, 100, 0, 1, 1);
    hwStart(2, 0);
    hwSetVolume(2, 0, 0.4f, 0x600000, 0, 0.0f, 0.0f);
    hwSetPitch(2, 0x1000);

    sl_musyx_sample_info s3{};
    s3.addr = hwGetStreamPlayBuffer(stream_id);
    s3.length = 600;
    s3.loop = 0;
    s3.loop_length = 600;
    s3.comp_type = 2;
    hwInitSamplePlayback(3, 0xFFFF, &s3, 1, -1, 0, 1, 1);
    hwStart(3, 0);
    hwSetVolume(3, 0, 0.3f, 0x400000, 0, 0.0f, 0.0f);
    hwSetPitch(3, 0x1000);

    REQUIRE_EQ(sl_audio_step(16), SL_OK);
    CHECK_EQ(stats().voice_errors, 0u);
    CHECK_EQ(stats().transfer_errors, 0u);

    Captured out = g_captured;
    if (cb_out)
        *cb_out = std::move(cb);
    sl_musyx_shutdown();
    sl_audio_shutdown();
    return out;
}

} // namespace

TEST_CASE("callback-backed ARAM matches flat ARAM bit-for-bit across ADPCM, PCM16, PCM8, and streams") {
    Library library;
    REQUIRE(library.started);

    const Captured flat = run_callback_aram_scenario(false, nullptr);
    CallbackAram cb{};
    const Captured tiered = run_callback_aram_scenario(true, &cb);

    REQUIRE_EQ(flat.left.size(), 16u * kFrame);
    REQUIRE_EQ(tiered.left.size(), flat.left.size());
    REQUIRE_EQ(tiered.right.size(), flat.right.size());
    CHECK(cb.reads > 0u);
    CHECK(cb.writes > 0u);
    CHECK(cb.zeros > 0u);

    // Ensure non-silent audio actually played and matches bit-for-bit.
    float peak_val = 0.0f;
    for (size_t i = 0; i < flat.left.size(); ++i) {
        peak_val = std::fmax(peak_val, std::fabs(flat.left[i]));
        CHECK_EQ(tiered.left[i], flat.left[i]);
        CHECK_EQ(tiered.right[i], flat.right[i]);
    }
    CHECK(peak_val > 0.01f);
}

TEST_CASE("aux callbacks stay active past long silent pre-delays and never freeze or burst stale tails") {
    Library library;
    REQUIRE(library.started);
    g_captured = Captured{};

    // A 100-frame (500 ms) delay line mimicking ReverbHI's long preDelay/tail: outputs zeros for 99 frames after an
    // impulse, then emits the impulse on frame 100, then returns to exact zero forever.
    struct LongDelayAux {
        enum : uint32_t { kDelayFrames = 100 };
        std::vector<int32_t> ring = std::vector<int32_t>(kDelayFrames * kFrame, 0);
        uint32_t pos = 0;
        uint32_t calls = 0;
        int32_t max_in = 0;

        static void fn(uint8_t reason, sl_musyx_aux_info* info, void* user) {
            auto* self = static_cast<LongDelayAux*>(user);
            if (reason != 0)
                return;
            ++self->calls;
            int32_t* l = info->data.buffer_update.left;
            int32_t* r = info->data.buffer_update.right;
            int32_t* s = info->data.buffer_update.surround;
            for (uint32_t i = 0; i < kFrame; ++i) {
                if (l[i] > self->max_in)
                    self->max_in = l[i];
                const int32_t delayed = self->ring[self->pos];
                self->ring[self->pos] = l[i];
                self->pos = (self->pos + 1u) % static_cast<uint32_t>(self->ring.size());
                l[i] = delayed;
                r[i] = delayed;
                s[i] = 0;
            }
        }
    };

    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    REQUIRE_EQ(sl_audio_init(&audio), SL_OK);

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    // Short 160-sample (5 ms) menu-blip sample sent only to Aux A.
    const uint32_t blip_addr = save_pcm16(pcm16(kFrame, 12000));
    LongDelayAux aux{};
    hwSetAUXProcessingCallbacks(0, LongDelayAux::fn, &aux, nullptr, nullptr);

    sndActive = 1;
    // Frame 0: play one 5 ms blip into Aux A (dry = 0, auxA = 1).
    start_pcm16(0, blip_addr, kFrame, false, 0, 0.0f, 1.0f);
    // Step 120 frames (600 ms): the blip enters the delay line around frame 1-2, sits completely silent for 100
    // frames (500 ms > old 320 ms dormancy threshold!), and MUST emerge around frame 102-104.
    REQUIRE_EQ(sl_audio_step(120), SL_OK);
    CHECK(aux.calls >= 115u);
    CHECK(aux.max_in > 5000);

    // Check that silence holds during frames 10..95, the delayed echo emerges in frames 98..112, and silence returns
    // cleanly in frames 113..119 (zero frozen tail left in the delay line).
    float mid_peak = 0.0f;
    for (size_t i = 10 * kFrame; i < 95 * kFrame; ++i)
        mid_peak = std::fmax(mid_peak, std::fabs(g_captured.left[i]));
    float echo_peak = 0.0f;
    for (size_t i = 98 * kFrame; i < 112 * kFrame; ++i)
        echo_peak = std::fmax(echo_peak, std::fabs(g_captured.left[i]));
    float tail_peak = 0.0f;
    for (size_t i = 113 * kFrame; i < 120 * kFrame; ++i)
        tail_peak = std::fmax(tail_peak, std::fabs(g_captured.left[i]));

    CHECK_EQ(mid_peak, 0.0f);
    CHECK(echo_peak > 0.1f);
    CHECK_EQ(tail_peak, 0.0f);

    sl_musyx_shutdown();
    sl_audio_shutdown();
}

TEST_CASE("rapid menu SFX start, stop, retrigger, and depop decay cleanly to exact silence with zero errors") {
    Library library;
    REQUIRE(library.started);
    g_captured = Captured{};

    sl_audio_desc audio{};
    audio.sink = SL_AUDIO_SINK_NULL;
    audio.pacing = SL_AUDIO_PACE_MANUAL;
    audio.console_rate = kConsoleRate;
    audio.frame_samples = kFrame;
    audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
    audio.capture_fn = on_capture;
    REQUIRE_EQ(sl_audio_init(&audio), SL_OK);

    uint32_t frq = 0;
    REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
    hwInitSampleMem(0, 1u << 20);
    const uint32_t sfx_addr = save_pcm16(pcm16(kFrame * 2, 10000));
    sndActive = 1;

    // Trigger, break (depop), and immediately retrigger the same voice across 8 rapid menu presses.
    for (int press = 0; press < 8; ++press) {
        start_pcm16(0, sfx_addr, kFrame * 2, false, press, 0.9f, 0.0f);
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
        hwBreak(0);
        REQUIRE_EQ(sl_audio_step(1), SL_OK);
    }
    // Let the final depop fade finish, then step 20 silent frames and verify exact zero with no ghost retriggers.
    REQUIRE_EQ(sl_audio_step(25), SL_OK);
    CHECK_EQ(hwIsActive(0), 0u);
    CHECK_EQ(stats().voice_errors, 0u);
    CHECK_EQ(stats().transfer_errors, 0u);

    const size_t total = g_captured.left.size();
    REQUIRE(total >= 41u * kFrame);
    float burst_peak = 0.0f;
    for (size_t i = 0; i < 16u * kFrame; ++i)
        burst_peak = std::fmax(burst_peak, std::fabs(g_captured.left[i]));
    CHECK(burst_peak > 0.1f);

    // After depop finishes, MusyX's DoDepopFade leaves at most a constant < 160/32768 DC remainder with zero pops or
    // phantom retriggers across all subsequent quiet frames.
    const size_t quiet_start = total - 15u * kFrame;
    const float dc_l = g_captured.left[quiet_start];
    const float dc_r = g_captured.right[quiet_start];
    CHECK(std::fabs(dc_l) < 160.0f / 32768.0f);
    CHECK(std::fabs(dc_r) < 160.0f / 32768.0f);
    for (size_t i = quiet_start; i < total; ++i) {
        CHECK_EQ(g_captured.left[i], dc_l);
        CHECK_EQ(g_captured.right[i], dc_r);
    }

    sl_musyx_shutdown();
    sl_audio_shutdown();
}

TEST_CASE("sl_musyx_bind_samp_file streams samples via opaque token and matches flat ARAM bit-for-bit") {
    Library library;
    REQUIRE(library.started);

    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::current_path() / "tmp" / "kit_musyx_samp_vfs";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    // Write a 1024-byte file with a 128-byte header followed by a 400-sample big-endian PCM16 blob.
    std::vector<uint8_t> pcm(400 * 2);
    for (uint32_t i = 0; i < 400; ++i) {
        const int16_t v = static_cast<int16_t>((static_cast<int32_t>(i) - 200) * 40);
        pcm[2 * i] = static_cast<uint8_t>(static_cast<uint16_t>(v) >> 8);
        pcm[2 * i + 1] = static_cast<uint8_t>(v);
    }
    std::vector<uint8_t> file_bytes(128 + pcm.size(), 0xA5);
    std::memcpy(file_bytes.data() + 128, pcm.data(), pcm.size());
    {
        std::ofstream out(tmp_dir / "bank.bin", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(file_bytes.data()), static_cast<std::streamsize>(file_bytes.size()));
        REQUIRE(out.good());
    }

    sl_fs_desc fs_desc{};
    fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
    sl_mount_desc mount{};
    mount.name = "mxtest";
    const std::string host_path = tmp_dir.string();
    mount.host_path = host_path.c_str();
    sl_mount mounted{};
    REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);

    // Run once with flat RAM and once with sl_musyx_bind_samp_file() streaming into callback ARAM.
    auto run_once = [&](bool via_vfs) -> Captured {
        g_captured = Captured{};
        CallbackAram cb{};
        cb.mem.assign(1u << 20, 0);
        std::vector<uint8_t> flat_mem(1u << 20, 0);

        sl_musyx_desc desc{};
        desc.aram_size = 1u << 20;
        if (via_vfs) {
            desc.aram_read = CallbackAram::read;
            desc.aram_write = CallbackAram::write;
            desc.aram_zero = CallbackAram::zero;
            desc.aram_spu_size = 1u << 19;
            desc.aram_user = &cb;
        } else {
            desc.aram = flat_mem.data();
        }
        REQUIRE_EQ(sl_musyx_init(&desc), SL_OK);

        sl_audio_desc audio{};
        audio.sink = SL_AUDIO_SINK_NULL;
        audio.pacing = SL_AUDIO_PACE_MANUAL;
        audio.console_rate = kConsoleRate;
        audio.frame_samples = kFrame;
        audio.frame_fn = [](void*, uint64_t) { sl_musyx_frame(); };
        audio.capture_fn = on_capture;
        REQUIRE_EQ(sl_audio_init(&audio), SL_OK);

        uint32_t frq = 0;
        REQUIRE_EQ(hwInit(&frq, 16, 2, 0), 0);
        hwInitSampleMem(0, 1u << 20);

        sl_musyx_sample_header hdr{};
        hdr.length = (2u << 24) | 400u;
        sl_musyx_sample_header* p_hdr = &hdr;
        uintptr_t addr = 0;
        if (via_vfs) {
            const void* token = sl_musyx_bind_samp_file("mxtest:bank.bin", 128, static_cast<uint32_t>(pcm.size()));
            REQUIRE(token != nullptr);
            addr = reinterpret_cast<uintptr_t>(token);
            hwSaveSample(&p_hdr, &addr);
            CHECK(sl_musyx_bind_samp_file(nullptr, 0, 0) == nullptr);
        } else {
            addr = reinterpret_cast<uintptr_t>(pcm.data());
            hwSaveSample(&p_hdr, &addr);
        }

        sndActive = 1;
        start_pcm16(0, static_cast<uint32_t>(addr), 400, true, 0, 0.8f, 0.0f);
        REQUIRE_EQ(sl_audio_step(6), SL_OK);
        CHECK_EQ(stats().voice_errors, 0u);
        CHECK_EQ(stats().transfer_errors, 0u);

        Captured out = g_captured;
        sl_musyx_shutdown();
        sl_audio_shutdown();
        return out;
    };

    const Captured flat = run_once(false);
    const Captured vfs = run_once(true);
    REQUIRE_EQ(flat.left.size(), 6u * kFrame);
    REQUIRE_EQ(vfs.left.size(), flat.left.size());
    float peak_val = 0.0f;
    for (size_t i = 0; i < flat.left.size(); ++i) {
        peak_val = std::fmax(peak_val, std::fabs(flat.left[i]));
        CHECK_EQ(vfs.left[i], flat.left[i]);
        CHECK_EQ(vfs.right[i], flat.right[i]);
    }
    CHECK(peak_val > 0.05f);

    sl_fs_shutdown();
    fs::remove_all(tmp_dir, ec);
}
