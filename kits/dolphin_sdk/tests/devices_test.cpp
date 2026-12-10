// SPDX-License-Identifier: GPL-3.0-or-later
// The device libraries through their SDK names: VI's retraces and callbacks on the video kit, PAD's reads and SI's
// probes on the pad kit's channels, EXI finding no device but the types a port set, GBA finding none, ARAM's allocator
// and ARQ's copies with their callbacks in interrupt context, AI's blocks on audio's frames in deterministic mode, and
// the DSP's task mails with a test microcode and with none.
#include <sonar/audio.h>
#include <sonar/dev/audio.h>
#include <sonar/fs.h>
#include <sonar/kit/dolphin_sdk/layouts.h>
#include <sonar/kit/dolphin_sdk/dolphin_sdk.h>
#include <sonar/input.h>
#include <sonar/os.h>
#include <sonar/kit/pad/pad.h>
#include <sonar/runtime.h>

#include "os/hold.h"
#include <sonar/kit/vi/vi.h>

#include "sl_test.hpp"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <string>
#include <vector>

extern "C" {
typedef void (*VIRetraceCallback)(uint32_t);
void VIInit(void);
void VIConfigure(const sl_dolphin_sdk_gx_render_mode_obj* rm);
void VIFlush(void);
void VIWaitForRetrace(void);
void VISetNextFrameBuffer(void* fb);
void VISetBlack(int black);
uint32_t VIGetRetraceCount(void);
uint32_t VIGetNextField(void);
uint32_t VIGetTvFormat(void);
uint32_t VIGetDTVStatus(void);
VIRetraceCallback VISetPreRetraceCallback(VIRetraceCallback callback);
VIRetraceCallback VISetPostRetraceCallback(VIRetraceCallback callback);

int PADInit(void);
uint32_t PADRead(sl_pad_status* status);
int PADReset(uint32_t mask);
int PADRecalibrate(uint32_t mask);
void PADSetSpec(uint32_t spec);
void PADControlMotor(int32_t chan, uint32_t command);

typedef void (*SITypeCallback)(int32_t, uint32_t);
typedef void (*SITransferCallback)(int32_t, uint32_t, void*);
typedef void (*SIPollingHandler)(int16_t, void*);
uint32_t SIProbe(int32_t chan);
uint32_t SIGetTypeAsync(int32_t chan, SITypeCallback callback);
int SIGetResponse(int32_t chan, void* data);
uint32_t SIGetStatus(int32_t chan);
void SISetCommand(int32_t chan, uint32_t command);
int SITransfer(int32_t chan, void* output, uint32_t output_bytes, void* input, uint32_t input_bytes,
               SITransferCallback callback, int64_t time);
int SIIsChanBusy(int32_t chan);
uint32_t SIEnablePolling(uint32_t poll);
uint32_t SIDisablePolling(uint32_t poll);
void SIRefreshSamplingRate(void);
int SIRegisterPollingHandler(SIPollingHandler handler);
int SIUnregisterPollingHandler(SIPollingHandler handler);

typedef void (*EXICallback)(int32_t, void*);
int EXILock(int32_t chan, uint32_t dev, EXICallback unlocked_callback);
int EXIUnlock(int32_t chan);
int EXISelect(int32_t chan, uint32_t dev, uint32_t freq);
int EXIDeselect(int32_t chan);
int EXIImm(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback);
int EXIImmEx(int32_t chan, void* buf, int32_t len, uint32_t mode);
int EXIDma(int32_t chan, void* buf, int32_t len, uint32_t type, EXICallback callback);
int EXISync(int32_t chan);
EXICallback EXISetExiCallback(int32_t chan, EXICallback exi_callback);
int32_t EXIGetType(int32_t chan, uint32_t dev, uint32_t* type);

typedef void (*GBACallback)(int32_t, int32_t);
void GBAInit(void);
int32_t GBAGetProcessStatus(int32_t chan, uint8_t* percentp);
int32_t GBAJoyBootAsync(int32_t chan, int32_t palette_color, int32_t palette_speed, uint8_t* programp, int32_t length,
                        uint8_t* status, GBACallback callback);

typedef void (*ARQCallback)(uintptr_t);
uint32_t ARInit(uint32_t* stack_index_addr, uint32_t num_entries);
uint32_t ARAlloc(uint32_t length);
uint32_t ARGetBaseAddress(void);
uint32_t ARGetSize(void);
void ARQInit(void);
void ARQPostRequest(sl_dolphin_sdk_arq_request* task, uintptr_t owner, uint32_t type, uint32_t priority,
                    uintptr_t source, uintptr_t dest, uint32_t length, ARQCallback callback);
void ARQRemoveRequest(sl_dolphin_sdk_arq_request* request);

typedef void (*AIDCallback)(void);
void AIInit(uint8_t* stack);
AIDCallback AIRegisterDMACallback(AIDCallback callback);
void AIInitDMA(uintptr_t start_addr, uint32_t length);
void AIStartDMA(void);

void DSPInit(void);
sl_dolphin_sdk_dsp_task_info* DSPAddTask(sl_dolphin_sdk_dsp_task_info* task);
void DSPSendMailToDSP(uint32_t mail);
uint32_t DSPCheckMailToDSP(void);
uint32_t DSPCheckMailFromDSP(void);
uint32_t DSPReadMailFromDSP(void);
}

namespace {

// The library and the kit with its desc, for one case; the kit's shutdown at its end, before what the case started.
struct Library {
    explicit Library(const sl_dolphin_sdk_desc* desc = nullptr) {
        sl_init_desc init{};
        init.log_level = SL_LOG_OFF;
        init.flags = SL_INIT_NO_LOG_FILE;
        started = sl_init(&init) == SL_OK && sl_dolphin_sdk_init(desc) == SL_OK;
    }
    ~Library() {
        sl_dolphin_sdk_shutdown();
        sl_shutdown();
    }
    Library(const Library&) = delete;
    Library& operator=(const Library&) = delete;
    bool started = false;
};

// Core os in deterministic mode on a clock the case moves, from time base 0, and the case's thread a game thread.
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
        sl_dolphin_sdk_shutdown();
        if (attached)
            sl_os_thread_exit(nullptr);
        sl_os_stop();
    }
    Os(const Os&) = delete;
    Os& operator=(const Os&) = delete;

    // Moves time to the start of time base tick `tick` with no game thread running, and delivers what is due.
    void run_to(uint64_t tick) {
        sl_os_hold_begin();
        ns.store(sl_os_ticks_to_ns(tick));
        sl_os_irq_dispatch();
        sl_os_hold_end();
    }

    std::atomic<uint64_t> ns{0};
    sl_os_thread self{};
    bool started = false;
    bool attached = false;
};

// Input with one gamepad on port 0 holding A, read at a retrace, for the PAD and SI cases.
struct Pads {
    Pads() {
        sl_input_desc desc{};
        started = sl_input_init(&desc) == SL_OK;
        sl_input_device_desc device{};
        device.kind = SL_INPUT_DEVICE_GAMEPAD;
        device.backend_id = 1;
        device.persistent_id = 1;
        pad = sl_input_device_add(&device, 0);
        const sl_input_event event{10, SL_INPUT_EVENT_GAMEPAD_BUTTON, SL_INPUT_GAMEPAD_SOUTH, 1};
        started = started && pad.id != 0 && sl_input_device_event(pad, &event) == SL_OK;
        sl_input_begin_retrace(100);
    }
    ~Pads() {
        sl_dolphin_sdk_shutdown();
        sl_input_shutdown();
    }
    Pads(const Pads&) = delete;
    Pads& operator=(const Pads&) = delete;
    sl_input_device pad{};
    bool started = false;
};

// ---- VI

struct Retraces {
    uint32_t pre[8] = {};
    uint32_t post[8] = {};
    int pres = 0;
    int posts = 0;
};
Retraces g_retraces;

void on_pre(uint32_t count) {
    if (g_retraces.pres < 8)
        g_retraces.pre[g_retraces.pres++] = count;
}
void on_post(uint32_t count) {
    if (g_retraces.posts < 8)
        g_retraces.post[g_retraces.posts++] = count;
}

// The runtime in deterministic mode, without os.
struct Runtime {
    Runtime() {
        sl_runtime_desc desc{};
        desc.deterministic = 1;
        running = sl_runtime_start(&desc) == SL_OK;
    }
    ~Runtime() {
        sl_dolphin_sdk_shutdown();
        sl_runtime_stop();
    }
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;
    bool running = false;
};

sl_dolphin_sdk_gx_render_mode_obj render_mode(uint32_t tv_mode, uint16_t width, uint16_t height) {
    sl_dolphin_sdk_gx_render_mode_obj rm{};
    rm.vi_tv_mode = tv_mode;
    rm.fb_width = width;
    rm.efb_height = height;
    rm.xfb_height = height;
    return rm;
}

// ---- SI, EXI, GBA

struct SiSeen {
    int32_t type_chan = -1;
    uint32_t type = 0;
    int types = 0;
    int32_t transfer_chan = -1;
    uint32_t transfer_status = 0;
    int transfers = 0;
    bool transfer_in_interrupt = false;
};
SiSeen g_si;

void on_type(int32_t chan, uint32_t type) {
    g_si.type_chan = chan;
    g_si.type = type;
    g_si.types++;
}
void on_transfer(int32_t chan, uint32_t status, void*) {
    g_si.transfer_chan = chan;
    g_si.transfer_status = status;
    g_si.transfers++;
    g_si.transfer_in_interrupt = sl_os_is_irq_active() != 0;
}
void handler_a(int16_t, void*) {}
void handler_b(int16_t, void*) {}
void handler_c(int16_t, void*) {}
void handler_d(int16_t, void*) {}
void handler_e(int16_t, void*) {}
void on_exi(int32_t, void*) {}
int g_gba_callbacks = 0;
void on_gba(int32_t, int32_t) { g_gba_callbacks++; }

// ---- ARQ

struct ArqSeen {
    uintptr_t requests[8] = {};
    bool in_interrupt[8] = {};
    int count = 0;
};
ArqSeen g_arq;

void on_arq(uintptr_t request) {
    if (g_arq.count < 8) {
        g_arq.in_interrupt[g_arq.count] = sl_os_is_irq_active() != 0;
        g_arq.requests[g_arq.count++] = request;
    }
}

// ---- AI

constexpr uint32_t kBlockFrames = 160;
int16_t g_blocks[2][kBlockFrames * 2];
struct AiSeen {
    int callbacks = 0;
    int outside_interrupt = 0;
};
AiSeen g_ai;

void on_ai_dma() {
    if (!sl_os_is_irq_active())
        g_ai.outside_interrupt++;
    g_ai.callbacks++;
    AIInitDMA(reinterpret_cast<uintptr_t>(g_blocks[g_ai.callbacks % 2]), sizeof g_blocks[0]);
}

// ---- DSP

// A microcode that answers each task with its init mail and keeps what the CPU sent; the case queues its replies.
struct Microcode {
    uint32_t outbox[16] = {};
    int head = 0;
    int count = 0;
    uint32_t received[16] = {};
    int received_count = 0;
    const void* iram[4] = {};
    uint32_t iram_length[4] = {};
    const void* dram[4] = {};
    uint32_t dram_length[4] = {};
    int tasks = 0;

    void send(uint32_t mail) {
        if (count < 16)
            outbox[(head + count++) % 16] = mail;
    }
    static void add_task(void* user, const void* iram, uint32_t iram_length, const void* dram, uint32_t dram_length) {
        auto* m = static_cast<Microcode*>(user);
        if (m->tasks < 4) {
            m->iram[m->tasks] = iram;
            m->iram_length[m->tasks] = iram_length;
            m->dram[m->tasks] = dram;
            m->dram_length[m->tasks] = dram_length;
        }
        m->tasks++;
        m->send(0xDCD10000u);
    }
    static void mail_to_dsp(void* user, uint32_t mail) {
        auto* m = static_cast<Microcode*>(user);
        if (m->received_count < 16)
            m->received[m->received_count++] = mail;
        if (mail == 0xBABE0001u) // the test's command: yield
            m->send(0xDCD10002u);
        else if (mail == 0xBABE0002u) // the test's command: answer, then finish
            m->send(0x12345678u), m->send(0xDCD10003u);
    }
    static int mail_from_dsp(void* user, uint32_t* mail) {
        auto* m = static_cast<Microcode*>(user);
        if (m->count == 0)
            return 0;
        *mail = m->outbox[m->head];
        m->head = (m->head + 1) % 16;
        m->count--;
        return 1;
    }
    sl_dolphin_sdk_dsp table() {
        sl_dolphin_sdk_dsp t{};
        t.user = this;
        t.add_task = add_task;
        t.mail_to_dsp = mail_to_dsp;
        t.mail_from_dsp = mail_from_dsp;
        return t;
    }
};

struct TaskSeen {
    char order[16] = {};
    int count = 0;
    int outside_interrupt = 0;
};
TaskSeen g_tasks;

void task_event(char kind) {
    if (!sl_os_is_irq_active())
        g_tasks.outside_interrupt++;
    if (g_tasks.count < 15)
        g_tasks.order[g_tasks.count++] = kind;
}
void on_init(void*) { task_event('i'); }
void on_resume(void*) { task_event('r'); }
void on_done(void*) { task_event('d'); }
void on_init_b(void*) { task_event('I'); }

uint16_t g_iram[4];
uint16_t g_dram[8];

sl_dolphin_sdk_dsp_task_info make_task(uint32_t priority) {
    sl_dolphin_sdk_dsp_task_info task{};
    task.priority = priority;
    task.iram_mmem_addr = g_iram;
    task.iram_length = sizeof g_iram;
    task.dram_mmem_addr = g_dram;
    task.dram_length = sizeof g_dram;
    task.init_cb = on_init;
    task.res_cb = on_resume;
    task.done_cb = on_done;
    return task;
}

} // namespace

// ---- VI

TEST_CASE("VIInit starts the video kit with the desc's format; the waits count retraces and run the callbacks") {
    sl_dolphin_sdk_desc desc{};
    desc.tv_format = 1; // PAL
    Library library(&desc);
    REQUIRE(library.started);
    Runtime runtime;
    REQUIRE(runtime.running);
    g_retraces = Retraces{};

    VIInit();
    CHECK_EQ(VIGetTvFormat(), 1u);
    CHECK_EQ(VIGetDTVStatus(), sl_vi_dtv_status());
    CHECK(VISetPreRetraceCallback(on_pre) == nullptr);
    CHECK(VISetPostRetraceCallback(on_post) == nullptr);
    const uint32_t before = VIGetRetraceCount();
    for (int i = 0; i < 3; ++i)
        VIWaitForRetrace();
    CHECK_EQ(VIGetRetraceCount(), before + 3);
    REQUIRE_EQ(g_retraces.pres, 3);
    REQUIRE_EQ(g_retraces.posts, 3);
    for (int i = 0; i < 3; ++i) {
        CHECK_EQ(g_retraces.pre[i], before + 1 + static_cast<uint32_t>(i));
        CHECK_EQ(g_retraces.post[i], before + 1 + static_cast<uint32_t>(i));
    }
    CHECK(VISetPreRetraceCallback(nullptr) == on_pre);
    CHECK(VISetPostRetraceCallback(nullptr) == on_post);

    // A frame buffer and black take effect at the retrace after the flush.
    static uint8_t frame_buffer[16];
    VISetNextFrameBuffer(frame_buffer);
    VISetBlack(0);
    VIWaitForRetrace();
    CHECK(sl_vi_current_frame_buffer() == nullptr);
    VIFlush();
    VIWaitForRetrace();
    CHECK(sl_vi_current_frame_buffer() == frame_buffer);
    CHECK_EQ(sl_vi_black(), 0);

    // Shutdown stops the kit VIInit started.
    sl_dolphin_sdk_shutdown();
    sl_vi_desc vi{};
    CHECK_EQ(sl_vi_init(&vi), SL_OK);
    sl_vi_shutdown();
}

TEST_CASE("VIConfigure sets the pan to the frame buffer; the next field alternates only on an interlaced mode") {
    Library library;
    REQUIRE(library.started);
    Runtime runtime;
    REQUIRE(runtime.running);
    // The port started the kit: VIInit finds it running and shutdown leaves it so.
    sl_vi_desc vi{};
    REQUIRE_EQ(sl_vi_init(&vi), SL_OK);
    VIInit();

    const sl_dolphin_sdk_gx_render_mode_obj interlaced = render_mode(0 * 4 + 0, 640, 480);
    VIConfigure(&interlaced);
    sl_vi_pan pan{};
    REQUIRE_EQ(sl_vi_get_pan(&pan), SL_OK);
    CHECK_EQ(pan.x, uint16_t{0});
    CHECK_EQ(pan.y, uint16_t{0});
    CHECK_EQ(pan.width, uint16_t{640});
    CHECK_EQ(pan.height, uint16_t{480});
    uint32_t fields[4];
    for (uint32_t& field : fields) {
        CHECK_EQ(field = VIGetNextField(), (VIGetRetraceCount() & 1u) == 0 ? 1u : 0u);
        VIWaitForRetrace();
    }
    CHECK(fields[0] != fields[1]);
    CHECK_EQ(fields[0], fields[2]);

    const sl_dolphin_sdk_gx_render_mode_obj progressive = render_mode(0 * 4 + 2, 640, 448);
    VIConfigure(&progressive);
    REQUIRE_EQ(sl_vi_get_pan(&pan), SL_OK);
    CHECK_EQ(pan.height, uint16_t{448});
    for (int i = 0; i < 2; ++i) {
        CHECK_EQ(VIGetNextField(), 0u);
        VIWaitForRetrace();
    }
    VIConfigure(nullptr);

    sl_dolphin_sdk_shutdown();
    CHECK_EQ(sl_vi_init(&vi), SL_ERROR_ALREADY_INITIALIZED);
}

// ---- PAD and SI

TEST_CASE("PADRead reads the pad kit's channels once PADInit has run; reset and recalibration succeed") {
    Library library;
    REQUIRE(library.started);
    Pads pads;
    REQUIRE(pads.started);

    sl_pad_status status[4];
    CHECK_EQ(PADRead(status), 0u); // before PADInit, no controller
    CHECK_EQ(status[0].err, int8_t{SL_PAD_ERR_NO_CONTROLLER});
    CHECK_EQ(PADInit(), 1);
    CHECK_EQ(PADInit(), 1);
    PADSetSpec(5);
    CHECK_EQ(PADRead(status), SL_PAD_CHAN0_BIT);
    CHECK_EQ(status[0].err, int8_t{SL_PAD_ERR_NONE});
    CHECK_EQ(status[0].button, static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));
    for (int chan = 1; chan < 4; ++chan)
        CHECK_EQ(status[chan].err, int8_t{SL_PAD_ERR_NO_CONTROLLER});
    CHECK_EQ(PADReset(SL_PAD_CHAN0_BIT), 1);
    CHECK_EQ(PADRecalibrate(0xF0000000u), 1);
    PADControlMotor(0, SL_PAD_MOTOR_STOP);
    PADControlMotor(7, SL_PAD_MOTOR_RUMBLE); // a bad channel does nothing

    // Shutdown stops the channels PADInit started.
    sl_dolphin_sdk_shutdown();
    CHECK_EQ(PADRead(status), 0u);
}

TEST_CASE("PADInit reads the view the sdk desc names") {
    sl_dolphin_sdk_desc desc{};
    desc.pad_tick_view = 1;
    Library library(&desc);
    REQUIRE(library.started);
    Pads pads; // the south button down at 10, read at the retrace at 100
    REQUIRE(pads.started);
    REQUIRE_EQ(PADInit(), 1);
    sl_pad_status status[4];
    PADRead(status);
    CHECK_EQ(status[0].button, uint16_t{0}); // no tick has begun
    sl_input_begin_tick(200);
    PADRead(status);
    CHECK_EQ(status[0].button, static_cast<uint16_t>(SL_INPUT_GC_BUTTON_A));
}

TEST_CASE("SI probes a connected pad's channel as a standard controller and every other channel as none") {
    Library library;
    REQUIRE(library.started);
    Pads pads;
    REQUIRE(pads.started);
    REQUIRE_EQ(PADInit(), 1);
    g_si = SiSeen{};

    CHECK_EQ(SIProbe(0), 0x09000000u);
    CHECK_EQ(SIGetStatus(0), 0u);
    for (int32_t chan : {1, 2, 3, -1, 4}) {
        CHECK_EQ(SIProbe(chan), 0x08u);
        CHECK_EQ(SIGetStatus(chan), 0x08u);
    }
    CHECK_EQ(SIGetTypeAsync(0, on_type), 0x09000000u);
    CHECK_EQ(g_si.types, 1);
    CHECK_EQ(g_si.type_chan, 0);
    CHECK_EQ(g_si.type, 0x09000000u);
    CHECK_EQ(SIGetTypeAsync(2, on_type), 0x08u);
    CHECK_EQ(g_si.type, 0x08u);
    CHECK_EQ(SIGetTypeAsync(3, nullptr), 0x08u);

    uint8_t response[8] = {};
    CHECK_EQ(SIGetResponse(0, response), 0);
    SISetCommand(0, 0x00400300u);
    SISetCommand(9, 0); // a bad channel does nothing
    SIRefreshSamplingRate();
    CHECK_EQ(SIIsChanBusy(0), 0);
}

TEST_CASE("SI's transfers complete at once with no response; the polling mask and handlers are kept") {
    Library library;
    REQUIRE(library.started);
    g_si = SiSeen{};

    // Without os the callback runs inside SITransfer.
    uint8_t out[4] = {1, 2, 3, 4};
    uint8_t in[4] = {};
    CHECK_EQ(SITransfer(1, out, 4, in, 4, on_transfer, 0), 1);
    CHECK_EQ(g_si.transfers, 1);
    CHECK_EQ(g_si.transfer_chan, 1);
    CHECK_EQ(g_si.transfer_status, 0x08u);
    CHECK_EQ(SIIsChanBusy(1), 0);
    CHECK_EQ(SITransfer(4, out, 4, in, 4, on_transfer, 0), 0);

    // The SDK's arithmetic: channel 0's enable bit with its poll bits, then channel 1's, then channel 0 off.
    CHECK_EQ(SIEnablePolling(0), 0u);
    CHECK_EQ(SIEnablePolling(0x80000000u), 0x80u);
    CHECK_EQ(SIEnablePolling(0x40000000u), 0xC0u);
    CHECK_EQ(SIDisablePolling(0x80000000u), 0x40u);
    CHECK_EQ(SIDisablePolling(0), 0x40u);

    CHECK_EQ(SIRegisterPollingHandler(handler_a), 1);
    CHECK_EQ(SIRegisterPollingHandler(handler_a), 1); // already there
    CHECK_EQ(SIRegisterPollingHandler(handler_b), 1);
    CHECK_EQ(SIRegisterPollingHandler(handler_c), 1);
    CHECK_EQ(SIRegisterPollingHandler(handler_d), 1);
    CHECK_EQ(SIRegisterPollingHandler(handler_e), 0); // four is all there is room for
    CHECK_EQ(SIUnregisterPollingHandler(handler_b), 1);
    CHECK_EQ(SIUnregisterPollingHandler(handler_b), 0);
    CHECK_EQ(SIRegisterPollingHandler(handler_e), 1);

    sl_dolphin_sdk_shutdown();
    CHECK_EQ(SIEnablePolling(0), 0u);
}

TEST_CASE("with os, a transfer's callback runs in interrupt context, the channel busy until it has") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_si = SiSeen{};

    uint8_t out[1] = {0};
    // With interrupts disabled the callback waits for a fixed point.
    const int disabled = sl_os_irq_disable();
    CHECK_EQ(SITransfer(2, out, 1, nullptr, 0, on_transfer, 0), 1);
    CHECK_EQ(g_si.transfers, 0);
    CHECK_EQ(SIIsChanBusy(2), 1);
    CHECK_EQ(SITransfer(2, out, 1, nullptr, 0, on_transfer, 0), 0); // one at a time
    sl_os_irq_restore(disabled);
    REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
    CHECK_EQ(g_si.transfers, 1);
    CHECK(g_si.transfer_in_interrupt);
    CHECK_EQ(g_si.transfer_chan, 2);
    CHECK_EQ(SIIsChanBusy(2), 0);

    // Interrupts enabled: deterministic mode delivers it where it was asked for.
    CHECK_EQ(SITransfer(3, out, 1, nullptr, 0, on_transfer, 0), 1);
    CHECK_EQ(g_si.transfers, 2);
    CHECK(g_si.transfer_in_interrupt);
}

TEST_CASE("SI answers keyboard probes, 0xFF resets, checksummed responses and retrace polling") {
    Library library;
    REQUIRE(library.started);
    Runtime runtime;
    REQUIRE(runtime.running);
    g_si = SiSeen{};

    struct FakeKeys {
        uint8_t held[3] = {0x10, 0x20, 0x00};
        int polls = 0;
    };
    static FakeKeys fake;
    fake = FakeKeys{};
    sl_dolphin_sdk_keyboard kb{};
    kb.layout = 1;
    kb.user = &fake;
    kb.read_keys = [](void* user, uint8_t out[3]) -> int {
        const auto* f = static_cast<const FakeKeys*>(user);
        std::memcpy(out, f->held, 3);
        return 1;
    };
    CHECK_EQ(sl_dolphin_sdk_set_keyboard(4, &kb), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_dolphin_sdk_set_keyboard(3, &kb), SL_OK);
    CHECK_EQ(SIProbe(3), 0x08210000u);
    CHECK_EQ(SIGetStatus(3), 0u);

    uint8_t out[1] = {0xFF};
    uint8_t in[3] = {};
    CHECK_EQ(SITransfer(3, out, 1, in, 3, on_transfer, 0), 1);
    CHECK_EQ(g_si.transfer_status, 0u);
    CHECK_EQ(in[0], uint8_t{0x08});
    CHECK_EQ(in[1], uint8_t{0x21});
    CHECK_EQ(in[2], uint8_t{0x00});

    uint32_t resp[2] = {};
    REQUIRE_EQ(SIGetResponse(3, resp), 1);
    CHECK_EQ((resp[1] >> 24) & 0xFFu, 0x10u);
    CHECK_EQ((resp[1] >> 16) & 0xFFu, 0x20u);
    CHECK_EQ((resp[1] >> 8) & 0xFFu, 0x00u);
    const uint8_t expected_csum = static_cast<uint8_t>((resp[0] >> 24) ^ (resp[0] >> 16) ^ (resp[0] >> 8) ^ resp[0] ^
                                                       (resp[1] >> 24) ^ (resp[1] >> 16) ^ (resp[1] >> 8));
    CHECK_EQ(resp[1] & 0xFFu, static_cast<uint32_t>(expected_csum));

    static int poll_hits = 0;
    poll_hits = 0;
    const auto poll_cb = [](int16_t, void*) { ++poll_hits; };
    CHECK_EQ(SIRegisterPollingHandler(poll_cb), 1);
    CHECK_EQ(SIEnablePolling(0x80000000u >> 3), 0x10u);
    VIInit();
    VIWaitForRetrace();
    CHECK(poll_hits >= 1);

    CHECK_EQ(sl_dolphin_sdk_set_keyboard(3, nullptr), SL_OK);
    CHECK_EQ(SIProbe(3), 0x08u);
}

// ---- EXI and GBA

TEST_CASE("EXI finds no device on any channel and never begins a transfer") {
    Library library;
    REQUIRE(library.started);
    uint8_t buffer[4] = {};
    for (int32_t chan = 0; chan < 3; ++chan) {
        CHECK_EQ(EXILock(chan, 0, nullptr), 0);
        CHECK_EQ(EXISelect(chan, 0, 3), 0);
        CHECK_EQ(EXIImm(chan, buffer, 4, 1, nullptr), 0);
        CHECK_EQ(EXIImmEx(chan, buffer, 4, 1), 0);
        CHECK_EQ(EXIDma(chan, buffer, 4, 0, nullptr), 0);
        CHECK_EQ(EXISync(chan), 0);
        CHECK_EQ(EXIDeselect(chan), 0);
        CHECK_EQ(EXIUnlock(chan), 0);
        uint32_t type = 0xAAAAAAAAu;
        CHECK_EQ(EXIGetType(chan, 0, &type), 0);
        CHECK_EQ(type, 0xAAAAAAAAu);
    }
    CHECK(EXISetExiCallback(2, on_exi) == nullptr);
    CHECK(EXISetExiCallback(2, nullptr) == on_exi);
    CHECK(EXISetExiCallback(3, on_exi) == nullptr);
    CHECK(EXISetExiCallback(-1, on_exi) == nullptr);
}

TEST_CASE("EXI gives the type a port set for a device, until it is cleared or the kit shuts down") {
    const uint32_t adapter = 0x04020200u;
    const uint32_t none = 0xFFFFFFFFu;
    {
        Library library;
        REQUIRE(library.started);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(3, 2, &adapter), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(-1, 2, &adapter), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(0, 3, &adapter), SL_ERROR_INVALID_ARGUMENT);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(0, 2, &adapter), SL_OK);
        uint32_t type = 0;
        CHECK_EQ(EXIGetType(0, 2, &type), 1);
        CHECK_EQ(type, adapter);
        CHECK_EQ(EXIGetType(0, 2, nullptr), 1);
        type = 0xAAAAAAAAu; // the other devices and channels still have none
        CHECK_EQ(EXIGetType(0, 1, &type), 0);
        CHECK_EQ(EXIGetType(1, 2, &type), 0);
        CHECK_EQ(EXIGetType(3, 2, &type), 0);
        CHECK_EQ(type, 0xAAAAAAAAu);
        uint8_t buffer[4] = {}; // no device answers a transfer
        CHECK_EQ(EXILock(0, 2, nullptr), 0);
        CHECK_EQ(EXISelect(0, 2, 5), 0);
        CHECK_EQ(EXIImm(0, buffer, 2, 1, nullptr), 0);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(0, 2, &none), SL_OK);
        CHECK_EQ(EXIGetType(0, 2, &type), 1);
        CHECK_EQ(type, none);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(0, 2, nullptr), SL_OK);
        type = 0xAAAAAAAAu;
        CHECK_EQ(EXIGetType(0, 2, &type), 0);
        CHECK_EQ(type, 0xAAAAAAAAu);
        CHECK_EQ(sl_dolphin_sdk_set_exi_type(1, 0, &adapter), SL_OK);
    }
    Library library;
    REQUIRE(library.started);
    uint32_t type = 0xAAAAAAAAu;
    CHECK_EQ(EXIGetType(1, 0, &type), 0);
    CHECK_EQ(type, 0xAAAAAAAAu);
}

TEST_CASE("GBA: nothing in progress, and a joy boot finds no GBA after the SDK's checks of its arguments") {
    Library library;
    REQUIRE(library.started);
    g_gba_callbacks = 0;
    GBAInit();
    uint8_t percent = 77;
    CHECK_EQ(GBAGetProcessStatus(3, &percent), 0); // GBA_READY
    CHECK_EQ(percent, uint8_t{77});

    static uint8_t program[0x200];
    program[0xAC] = program[0xAD] = program[0xAE] = program[0xAF] = 1;
    uint8_t status = 0;
    CHECK_EQ(GBAJoyBootAsync(3, 0, 0, program, sizeof program, &status, on_gba), 1); // GBA_NOT_READY
    CHECK_EQ(GBAJoyBootAsync(4, 0, 0, program, sizeof program, &status, on_gba), 4);
    CHECK_EQ(GBAJoyBootAsync(3, 7, 0, program, sizeof program, &status, on_gba), 4);
    CHECK_EQ(GBAJoyBootAsync(3, 0, 5, program, sizeof program, &status, on_gba), 4);
    CHECK_EQ(GBAJoyBootAsync(3, 0, 0, program, 0, &status, on_gba), 4);
    CHECK_EQ(GBAJoyBootAsync(3, 0, 0, program, 0x40001, &status, on_gba), 4);
    CHECK_EQ(GBAJoyBootAsync(3, 0, 0, nullptr, sizeof program, &status, on_gba), 4);
    program[0xAE] = 0;
    CHECK_EQ(GBAJoyBootAsync(3, 0, 0, program, sizeof program, &status, on_gba), 4);
    CHECK_EQ(g_gba_callbacks, 0);
}

// ---- AR and ARQ

TEST_CASE("ARAM is the desc's size, handed out from the user base up with each block's length kept") {
    sl_dolphin_sdk_desc desc{};
    desc.aram_size = 1u << 20;
    Library library(&desc);
    REQUIRE(library.started);

    uint32_t blocks[3] = {};
    CHECK_EQ(ARInit(blocks, 3), 0x4000u);
    CHECK_EQ(ARGetBaseAddress(), 0x4000u);
    CHECK_EQ(ARGetSize(), 1u << 20);
    CHECK_EQ(ARAlloc(0x100), 0x4000u);
    CHECK_EQ(ARAlloc(0x200), 0x4100u);
    CHECK_EQ(ARInit(blocks, 3), 0x4000u); // a second init changes nothing
    CHECK_EQ(ARAlloc(0x20), 0x4300u);
    CHECK_EQ(blocks[0], 0x100u);
    CHECK_EQ(blocks[1], 0x200u);
    CHECK_EQ(blocks[2], 0x20u);
    sl_dolphin_sdk_shutdown();
    CHECK_EQ(ARGetSize(), 16u << 20); // the default desc's once shut down
}

TEST_CASE("sl_dolphin_sdk_get_aram hands out the memory AR and ARQ address, before ARInit or after it") {
    sl_dolphin_sdk_desc desc{};
    desc.aram_size = 1u << 20;
    Library library(&desc);
    REQUIRE(library.started);

    void* data = nullptr;
    uint32_t size = 0;
    CHECK_EQ(sl_dolphin_sdk_get_aram(nullptr, &size), SL_ERROR_INVALID_ARGUMENT);
    CHECK_EQ(sl_dolphin_sdk_get_aram(&data, nullptr), SL_ERROR_INVALID_ARGUMENT);
    REQUIRE_EQ(sl_dolphin_sdk_get_aram(&data, &size), SL_OK);
    REQUIRE(data != nullptr);
    CHECK_EQ(size, 1u << 20);

    // ARInit keeps the memory already made; a request writes into it at the console's address.
    uint32_t blocks[1];
    REQUIRE_EQ(ARInit(blocks, 1), 0x4000u);
    const uint32_t at = ARAlloc(0x20);
    uint8_t source[0x20];
    for (int i = 0; i < 0x20; ++i)
        source[i] = static_cast<uint8_t>(0xA0 + i);
    sl_dolphin_sdk_arq_request up{};
    ARQPostRequest(&up, 0x2A, 0, 0, reinterpret_cast<uintptr_t>(source), at, sizeof source, nullptr);
    CHECK_EQ(std::memcmp(static_cast<const uint8_t*>(data) + at, source, sizeof source), 0);

    void* again = nullptr;
    REQUIRE_EQ(sl_dolphin_sdk_get_aram(&again, &size), SL_OK);
    CHECK_EQ(again, data);
}

TEST_CASE("an ARQ request copies at once both ways; its callback runs in interrupt context, high before low") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_arq = ArqSeen{};
    uint32_t blocks[2];
    REQUIRE_EQ(ARInit(blocks, 2), 0x4000u);
    ARQInit();
    const uint32_t at = ARAlloc(0x40);

    uint8_t source[0x40];
    uint8_t back[0x40] = {};
    for (int i = 0; i < 0x40; ++i)
        source[i] = static_cast<uint8_t>(i * 7 + 1);
    sl_dolphin_sdk_arq_request up{};
    sl_dolphin_sdk_arq_request down{};
    sl_dolphin_sdk_arq_request removed{};

    // Interrupts disabled: the copies are done, the callbacks wait, the high one goes first.
    int disabled = sl_os_irq_disable();
    ARQPostRequest(&up, 0x2A, 0, 0, reinterpret_cast<uintptr_t>(source), at, sizeof source, on_arq);
    ARQPostRequest(&down, 0x2A, 1, 1, at, reinterpret_cast<uintptr_t>(back), sizeof back, on_arq);
    ARQPostRequest(&removed, 0x2A, 1, 0, at, reinterpret_cast<uintptr_t>(back), 4, on_arq);
    ARQRemoveRequest(&removed);
    CHECK_EQ(std::memcmp(source, back, sizeof back), 0);
    CHECK_EQ(g_arq.count, 0);
    CHECK_EQ(up.owner, uintptr_t{0x2A});
    CHECK_EQ(up.source, reinterpret_cast<uintptr_t>(source));
    CHECK_EQ(up.dest, uintptr_t{at});
    CHECK_EQ(up.length, uint32_t{sizeof source});
    CHECK(up.callback == on_arq);
    sl_os_irq_restore(disabled);
    REQUIRE_EQ(sl_os_irq_dispatch(), SL_OK);
    REQUIRE_EQ(g_arq.count, 2);
    CHECK_EQ(g_arq.requests[0], reinterpret_cast<uintptr_t>(&down));
    CHECK_EQ(g_arq.requests[1], reinterpret_cast<uintptr_t>(&up));
    CHECK(g_arq.in_interrupt[0]);
    CHECK(g_arq.in_interrupt[1]);

    // Interrupts enabled: deterministic mode delivers it where it was posted.
    std::memset(back, 0, sizeof back);
    ARQPostRequest(&down, 0x2A, 1, 0, at + 0x10, reinterpret_cast<uintptr_t>(back), 0x10, on_arq);
    CHECK_EQ(g_arq.count, 3);
    CHECK(g_arq.in_interrupt[2]);
    CHECK_EQ(std::memcmp(source + 0x10, back, 0x10), 0);

    // A request outside ARAM copies nothing; its callback still runs.
    std::memset(back, 0, sizeof back);
    ARQPostRequest(&down, 0x2A, 1, 0, (16u << 20) - 4, reinterpret_cast<uintptr_t>(back), 0x10, on_arq);
    CHECK_EQ(g_arq.count, 4);
    CHECK_EQ(back[0], uint8_t{0});
}

TEST_CASE("tiered ARAM backs ranges with VFS windows, LRU reads, write-over-map, and lazy demand pages") {
    namespace fs = std::filesystem;
    const fs::path tmp_dir = fs::current_path() / "tmp" / "kit_dsdk_tiered_aram";
    std::error_code ec;
    fs::remove_all(tmp_dir, ec);
    fs::create_directories(tmp_dir, ec);

    // 128 KiB fixture file (> 64 KiB 8x8 KiB LRU cache so sequential + random reads force cache evictions).
    std::vector<uint8_t> fixture(128u << 10);
    for (size_t i = 0; i < fixture.size(); ++i)
        fixture[i] = static_cast<uint8_t>((i * 37u + (i >> 8) * 19u + 5u) & 0xFFu);
    {
        std::ofstream out(tmp_dir / "samples.bin", std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(fixture.data()), static_cast<std::streamsize>(fixture.size()));
        REQUIRE(out.good());
    }

    sl_dolphin_sdk_desc desc{};
    desc.aram_size = 4u << 20;
    desc.aram_tiered = 1;
    Library library(&desc);
    REQUIRE(library.started);

    sl_fs_desc fs_desc{};
    fs_desc.flags = SL_FS_INIT_NO_USER_MOUNT;
    REQUIRE_EQ(sl_fs_init(&fs_desc), SL_OK);
    sl_mount_desc mount{};
    mount.name = "artest";
    const std::string host_path = tmp_dir.string();
    mount.host_path = host_path.c_str();
    sl_mount mounted{};
    REQUIRE_EQ(sl_fs_mount(&mount, &mounted), SL_OK);

    // Tiered mode exposes no flat host pointer; callers use the tiered read/write/map API.
    void* flat = reinterpret_cast<void*>(0x1);
    uint32_t aram_bytes = 0;
    REQUIRE_EQ(sl_dolphin_sdk_get_aram(&flat, &aram_bytes), SL_OK);
    CHECK(flat == nullptr);
    CHECK_EQ(aram_bytes, 4u << 20);

    // Unwritten ARAM reads back as zero.
    uint8_t buf[512];
    std::memset(buf, 0xCC, sizeof buf);
    sl_dolphin_sdk_aram_read(0x4000, buf, sizeof buf);
    for (uint8_t b : buf)
        CHECK_EQ(b, 0u);

    // Contiguous VFS mappings merge into a single window and survive LRU cache eviction across all 128 KiB.
    REQUIRE_EQ(sl_dolphin_sdk_aram_map_file(0x10000, 64u << 10, "artest:samples.bin", 0), SL_OK);
    REQUIRE_EQ(sl_dolphin_sdk_aram_map_file(0x20000, 64u << 10, "artest:samples.bin", 64u << 10), SL_OK);
    std::vector<uint8_t> readback(128u << 10, 0);
    sl_dolphin_sdk_aram_read(0x10000, readback.data(), static_cast<uint32_t>(readback.size()));
    CHECK_EQ(std::memcmp(readback.data(), fixture.data(), fixture.size()), 0);
    // Straddling non-aligned reads after LRU eviction match the fixture byte-for-byte.
    std::vector<uint8_t> slice(4096, 0);
    sl_dolphin_sdk_aram_read(0x10000 + 7900, slice.data(), static_cast<uint32_t>(slice.size()));
    CHECK_EQ(std::memcmp(slice.data(), fixture.data() + 7900, slice.size()), 0);

    // Punching a hole out of the middle splits the window cleanly: middle becomes zero, left & right stay mapped.
    sl_dolphin_sdk_aram_unmap_range(0x18000, 0x4000);
    std::vector<uint8_t> mid(0x4000, 0xEE);
    sl_dolphin_sdk_aram_read(0x18000, mid.data(), static_cast<uint32_t>(mid.size()));
    for (uint8_t b : mid)
        CHECK_EQ(b, 0u);
    sl_dolphin_sdk_aram_read(0x17F00, buf, 256);
    CHECK_EQ(std::memcmp(buf, fixture.data() + 0x7F00, 256), 0);
    sl_dolphin_sdk_aram_read(0x1C000, buf, 256);
    CHECK_EQ(std::memcmp(buf, fixture.data() + 0xC000, 256), 0);

    // Writing over a mapped VFS window unmaps that slice and stores the new bytes in lazy pages.
    uint8_t patch[128];
    for (uint32_t i = 0; i < sizeof patch; ++i)
        patch[i] = static_cast<uint8_t>(0xA0u + (i & 0x3Fu));
    sl_dolphin_sdk_aram_write(0x1C040, patch, sizeof patch);
    sl_dolphin_sdk_aram_read(0x1C000, buf, 256);
    CHECK_EQ(std::memcmp(buf, fixture.data() + 0xC000, 0x40), 0);
    CHECK_EQ(std::memcmp(buf + 0x40, patch, sizeof patch), 0);
    CHECK_EQ(std::memcmp(buf + 0xC0, fixture.data() + 0xC0C0, 0x40), 0);

    // ARQPostRequest copies both directions through tiered lazy pages; unmap releases them back to zero.
    uint32_t blocks[2];
    REQUIRE_EQ(ARInit(blocks, 2), 0x4000u);
    ARQInit();
    const uint32_t at = ARAlloc(0x200);
    std::vector<uint8_t> up_data(0x200);
    for (size_t i = 0; i < up_data.size(); ++i)
        up_data[i] = static_cast<uint8_t>(i * 11u + 3u);
    std::vector<uint8_t> down_data(0x200, 0);
    sl_dolphin_sdk_arq_request req{};
    ARQPostRequest(&req, 1, 0, 0, reinterpret_cast<uintptr_t>(up_data.data()), at, 0x200, nullptr);
    ARQPostRequest(&req, 1, 1, 0, at, reinterpret_cast<uintptr_t>(down_data.data()), 0x200, nullptr);
    CHECK_EQ(std::memcmp(up_data.data(), down_data.data(), 0x200), 0);

    // Full-page unmap drops the lazy page back to zero.
    sl_dolphin_sdk_aram_write(0x100000, up_data.data(), 0x200);
    sl_dolphin_sdk_aram_unmap_range(0x100000, 0x4000);
    sl_dolphin_sdk_aram_read(0x100000, buf, 0x200);
    for (uint8_t b : buf)
        CHECK_EQ(b, 0u);

    sl_dolphin_sdk_shutdown();
    sl_fs_shutdown();
    fs::remove_all(tmp_dir, ec);
}

// ---- AI

TEST_CASE("in deterministic mode AIStartDMA starts audio; each frame takes a block and runs the DMA callback") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_ai = AiSeen{};
    for (uint32_t i = 0; i < kBlockFrames * 2; ++i) {
        g_blocks[0][i] = 8000;
        g_blocks[1][i] = -8000;
    }

    AIInit(nullptr);
    CHECK(AIRegisterDMACallback(on_ai_dma) == nullptr);
    AIInitDMA(reinterpret_cast<uintptr_t>(g_blocks[0]), sizeof g_blocks[0]);
    CHECK_EQ(sl_audio_is_initialized(), 0);
    AIStartDMA();
    REQUIRE_EQ(sl_audio_is_initialized(), 1);

    // A frame of 160 samples at 32029 Hz; frame k ends at floor(k * 160 * hz / 32029) ticks.
    const uint64_t hz = sl_os_time_base_hz();
    const auto frame_end = [&](uint64_t k) { return k * kBlockFrames * hz / 32029; };
    CHECK_EQ(g_ai.callbacks, 0);
    os.run_to(frame_end(1) - 1);
    CHECK_EQ(g_ai.callbacks, 0);
    os.run_to(frame_end(1));
    CHECK_EQ(g_ai.callbacks, 1);
    os.run_to(frame_end(4) + 10);
    CHECK_EQ(g_ai.callbacks, 4);
    CHECK_EQ(g_ai.outside_interrupt, 0);
    CHECK_EQ(sl_audio_frame_count(), uint64_t{4});
    sl_audio_mix_stats stats{};
    sl_audio_get_mix_stats(&stats);
    CHECK(stats.loud_frames > 0);

    CHECK(AIRegisterDMACallback(nullptr) == on_ai_dma);
    os.run_to(frame_end(6));
    CHECK_EQ(g_ai.callbacks, 4);

    // Shutdown stops the audio AIStartDMA started.
    sl_dolphin_sdk_shutdown();
    CHECK_EQ(sl_audio_is_initialized(), 0);
}

// ---- DSP

TEST_CASE("the first task goes to the microcode; its task mails run the callbacks in interrupt context") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    Microcode microcode;
    const sl_dolphin_sdk_dsp table = microcode.table();
    REQUIRE_EQ(sl_dolphin_sdk_set_dsp(&table), SL_OK);
    g_tasks = TaskSeen{};

    DSPInit();
    sl_dolphin_sdk_dsp_task_info task = make_task(0);
    CHECK(DSPAddTask(&task) == &task);
    REQUIRE_EQ(microcode.tasks, 1);
    CHECK(microcode.iram[0] == g_iram);
    CHECK_EQ(microcode.iram_length[0], uint32_t{sizeof g_iram});
    CHECK(microcode.dram[0] == g_dram);
    CHECK_EQ(microcode.dram_length[0], uint32_t{sizeof g_dram});
    CHECK_EQ(std::string(g_tasks.order), std::string("i"));
    CHECK_EQ(task.state, 1u);
    CHECK_EQ(task.flags, 1u);
    CHECK_EQ(DSPCheckMailToDSP(), 0u);
    CHECK_EQ(DSPCheckMailFromDSP(), 0u);

    // A yield with no other task: the handler tells the DSP to go on and resumes the task.
    DSPSendMailToDSP(0xBABE0001u);
    CHECK_EQ(std::string(g_tasks.order), std::string("ir"));
    REQUIRE_EQ(microcode.received_count, 2);
    CHECK_EQ(microcode.received[0], 0xBABE0001u);
    CHECK_EQ(microcode.received[1], 0xCDD10003u);

    // A mail for the CPU waits in the mailbox; the task's end is the handler's.
    DSPSendMailToDSP(0xBABE0002u);
    CHECK_EQ(DSPCheckMailFromDSP(), 1u);
    CHECK_EQ(DSPReadMailFromDSP(), 0x12345678u);
    CHECK_EQ(DSPCheckMailFromDSP(), 0u);
    CHECK_EQ(std::string(g_tasks.order), std::string("ird"));
    REQUIRE_EQ(microcode.received_count, 4);
    CHECK_EQ(microcode.received[3], 0xCDD10002u);
    CHECK_EQ(task.state, 3u);
    CHECK_EQ(task.flags, 0u);
    CHECK_EQ(g_tasks.outside_interrupt, 0);
}

TEST_CASE("a second task waits behind the first, and a yield switches the DSP to it") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    Microcode microcode;
    const sl_dolphin_sdk_dsp table = microcode.table();
    REQUIRE_EQ(sl_dolphin_sdk_set_dsp(&table), SL_OK);
    g_tasks = TaskSeen{};

    DSPInit();
    sl_dolphin_sdk_dsp_task_info a = make_task(0);
    sl_dolphin_sdk_dsp_task_info b = make_task(1);
    b.init_cb = on_init_b;
    DSPAddTask(&a);
    DSPAddTask(&b);
    CHECK_EQ(microcode.tasks, 1);
    CHECK_EQ(b.state, 0u);
    CHECK_EQ(b.flags, 1u);
    CHECK(a.next == &b);
    CHECK(b.prev == &a);

    DSPSendMailToDSP(0xBABE0001u);
    CHECK_EQ(microcode.tasks, 2);
    CHECK(microcode.iram[1] == g_iram);
    CHECK_EQ(a.state, 2u);
    CHECK_EQ(b.state, 1u);
    CHECK_EQ(std::string(g_tasks.order), std::string("iI"));
    REQUIRE_EQ(microcode.received_count, 2);
    CHECK_EQ(microcode.received[1], 0xCDD10001u);
}

TEST_CASE("with no microcode the DSP takes no task and sends no mail") {
    Library library;
    REQUIRE(library.started);
    Os os;
    REQUIRE(os.attached);
    g_tasks = TaskSeen{};

    DSPInit();
    DSPInit();
    sl_dolphin_sdk_dsp_task_info task = make_task(0);
    CHECK(DSPAddTask(&task) == &task);
    CHECK_EQ(task.state, 0u);
    CHECK_EQ(task.flags, 1u);
    DSPSendMailToDSP(0xBABE0001u);
    CHECK_EQ(DSPCheckMailToDSP(), 0u);
    CHECK_EQ(DSPCheckMailFromDSP(), 0u);
    CHECK_EQ(g_tasks.count, 0);
    CHECK(DSPAddTask(nullptr) == nullptr);
}
