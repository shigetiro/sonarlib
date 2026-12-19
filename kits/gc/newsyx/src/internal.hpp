// SPDX-License-Identifier: GPL-3.0-or-later
// Internal architecture of kits/newsyx: lean, cache-friendly, event-driven MusyX 2.0 engine over sonar::core audio.
#ifndef SONAR_KIT_NEWSYX_INTERNAL_HPP
#define SONAR_KIT_NEWSYX_INTERNAL_HPP

#include "tables.hpp"

#include <sonar/audio.h>
#include <sonar/base/config.h>
#include <sonar/fs.h>
#include <sonar/kit/newsyx/newsyx.h>
#include <sonar/mem.h>

#include <cstddef>
#include <cstdint>

namespace sonar::newsyx {

#if defined(SL_PLATFORM_CONSOLE)
inline constexpr uint32_t kMaxVoices = 32;
inline constexpr uint32_t kMaxStudios = 2;
inline constexpr uint32_t kMaxGroups = 48;
inline constexpr uint32_t kMaxFaders = 32;
inline constexpr uint32_t kMaxMidiSets = 4;
#else
inline constexpr uint32_t kMaxVoices = 64;
inline constexpr uint32_t kMaxStudios = 8;
inline constexpr uint32_t kMaxGroups = 128;
inline constexpr uint32_t kMaxFaders = 32;
inline constexpr uint32_t kMaxMidiSets = 8;
#endif
inline constexpr uint32_t kMaxMidiChannels = 16;
inline constexpr uint32_t kMaxMidiCtrls = 134;
inline constexpr uint32_t kMaxTracks = 64;
inline constexpr uint32_t kConsoleRate = 32029; // GameCube AI rate (exact frame pacing)
inline constexpr uint32_t kMixRate = 32000;     // MusyX nominal mix rate
inline constexpr uint32_t kFrameSamples = 160;  // 5 ms at 32 kHz
inline constexpr uint32_t kFrameMs = 5;
inline constexpr uint32_t kFrameTimeUnits = kFrameMs * 256; // 8.8 ms fixed-point (5 ms = 1280)
inline constexpr uint32_t kInvalidId = 0xFFFFFFFFu;
inline constexpr uintptr_t kSampVfsToken = static_cast<uintptr_t>(0x53585646u); // "SXVF"

// ---- Parsed MusyX Bank Structures (compact host-endian, immutable after push) ------------------------------------

struct FxEntry {
    uint16_t id;
    uint16_t macro;
    uint8_t max_voices;
    uint8_t priority;
    uint8_t volume;
    uint8_t panning;
    uint8_t key;
    uint8_t vgroup;
};

struct MacroStep {
    uint32_t para[2];
};

struct MacroDef {
    uint16_t id;
    uint16_t step_count;
    uint32_t step_offset; // index into group's flat MacroStep array
};

struct LayerEntry {
    uint16_t id;
    uint8_t key_low;
    uint8_t key_high;
    int8_t transpose;
    uint8_t volume;
    int16_t prio_offset;
    uint8_t panning;
};

struct LayerDef {
    uint16_t id;
    uint16_t entry_count;
    uint32_t entry_offset; // index into group's flat LayerEntry array
};

struct KeymapEntry {
    uint16_t id;
    int8_t transpose;
    uint8_t panning;
    int16_t prio_offset;
};

struct KeymapDef {
    uint16_t id;
    uint16_t entry_count;  // up to 256 (0..127 normal, 128..255 FX key bit 7)
    uint32_t entry_offset; // index into group's flat KeymapEntry array
};

struct CurveDef {
    uint16_t id;
    uint16_t byte_len;
    uint32_t byte_offset; // raw big-endian bytes in group's flat curve blob (interpreted on demand by opcode)
};

struct AdpcmBlock {
    int16_t y0;
    int16_t y1;
    uint8_t ps;
};

enum class SampleBacking : uint8_t {
    none = 0,
    ram_slab = 1, // direct host pointer into group's contiguous RAM slab
    aux_ram = 2,  // hardware auxiliary RAM (sl_mem_aux_read)
    vfs_file = 3, // VFS file slice (LRU cached sl_fs_read)
};

struct SampleEntry {
    uint16_t id = 0;
    uint16_t ref_count = 0;
    uint32_t info = 0;        // (base_note << 24) | sample_rate
    uint32_t length = 0;      // sample count (low 24 bits)
    uint32_t loop_offset = 0; // sample units
    uint32_t loop_length = 0; // sample units
    uint8_t comp_type = 0;    // 0=ADPCM, 1=ADPCM+, 2=PCM16, 3=PCM8, 4/5=stream/virtual
    SampleBacking backing = SampleBacking::none;
    uint32_t byte_size = 0;

    // Backing location:
    const uint8_t* ram_ptr = nullptr; // backing == ram_slab
    uint32_t aux_offset = 0;          // backing == aux_ram
    uint8_t vfs_file_idx = 0;         // backing == vfs_file
    uint64_t vfs_offset = 0;          // backing == vfs_file

    // ADPCM metadata (comp_type 0, 1, 4, 5):
    int16_t coefs[16] = {};
    uint8_t initial_ps = 0;
    uint8_t loop_ps = 0;
    int16_t loop_y0 = 0;
    int16_t loop_y1 = 0;
    AdpcmBlock* plus_blocks = nullptr; // owned by the group that loaded this sample (comp_type == 1)
    uint32_t plus_block_count = 0;
};

struct SeqPageEntry {
    uint16_t macro;
    uint8_t prio;
    uint8_t max_voices;
    uint8_t index;
};

struct MidiChannelSetup {
    uint8_t program;
    uint8_t volume;
    uint8_t panning;
    uint8_t reverb;
    uint8_t chorus;
};

struct MidiSetupEntry {
    uint16_t song_id;
    MidiChannelSetup channel[16];
};

// One pushed MusyX group on the LIFO stack.
struct GroupRecord {
    uint16_t group_id = 0;
    uint16_t group_type = 0;

    // Flat host-endian arrays owned by this group (freed in O(1) on pop):
    FxEntry* fx_entries = nullptr;
    uint32_t fx_count = 0;

    MacroDef* macro_defs = nullptr;
    uint32_t macro_count = 0;
    MacroStep* macro_steps = nullptr;
    uint32_t macro_step_count = 0;

    CurveDef* curve_defs = nullptr;
    uint32_t curve_count = 0;
    uint8_t* curve_bytes = nullptr;
    uint32_t curve_byte_count = 0;

    KeymapDef* keymap_defs = nullptr;
    uint32_t keymap_count = 0;
    KeymapEntry* keymap_entries = nullptr;
    uint32_t keymap_entry_count = 0;

    LayerDef* layer_defs = nullptr;
    uint32_t layer_count = 0;
    LayerEntry* layer_entries = nullptr;
    uint32_t layer_entry_count = 0;

    // Song group tables (type == 0):
    SeqPageEntry* norm_pages = nullptr;
    uint32_t norm_page_count = 0;
    SeqPageEntry* drum_pages = nullptr;
    uint32_t drum_page_count = 0;
    MidiSetupEntry* midi_setups = nullptr;
    uint32_t midi_setup_count = 0;

    // Sample IDs referenced by this group (for ref-count decrement on pop):
    uint16_t* sample_ids = nullptr;
    uint32_t sample_id_count = 0;

    // Single contiguous sample RAM slab for samples newly loaded by this group:
    uint8_t* sample_slab = nullptr;
    uint32_t sample_slab_bytes = 0;

    // Hardware aux RAM bump mark saved before this group pushed (LIFO O(1) reclaim!):
    uint32_t aux_ram_mark = 0;

    // ADPCM+ block allocations owned by this group:
    AdpcmBlock* plus_block_pool = nullptr;
    uint32_t plus_block_pool_count = 0;
};

// ---- ADSR (Linear & DLS) ----------------------------------------------------------------------------------------

struct AdsrState {
    uint8_t mode = 0;  // 0 = linear, 1 = DLS
    uint8_t state = 0; // 0 = init, 1 = attack, 2 = decay, 3 = sustain, 4 = release, 5 = done
    uint8_t dls_attack_mode = 0;
    uint32_t cnt = 0;
    int32_t current_vol = 0;   // 16.16 (0..0x7FFF0000)
    int32_t current_delta = 0; // per ms
    int32_t current_index = 0; // DLS 16.16 (0..0xC10000)
    uint16_t a_time = 0;
    uint16_t d_time = 0;
    uint16_t s_level = 0x7FFF;
    uint16_t r_time = 0;
};

void adsr_init_default(AdsrState& a);
bool adsr_setup(AdsrState& a, const Tables& tab);
bool adsr_release(AdsrState& a, const Tables& tab);
bool adsr_start_release(AdsrState& a, uint32_t rtime, const Tables& tab);
// Advance by `ms` milliseconds (typically 5 ms = one audio frame). Returns true if envelope finished.
// Outputs start volume [0..1] and end volume [0..1] over the step so core audio gets a smooth 160-sample ramp.
bool adsr_step_ms(AdsrState& a, uint32_t ms, const Tables& tab, float& out_start, float& out_end);
bool adsr_step_low_precision(AdsrState& a, const Tables& tab); // 15 ms step for pitch ADSR

// ---- Controller Routing -----------------------------------------------------------------------------------------

struct CtrlSource {
    uint8_t midi_ctrl = 0;
    uint8_t combine = 0; // bits 0..3: 0=set, 1=add, 2=mul, 3=sub; bit 4: is_var
    int32_t scale = 0x10000;
};

struct CtrlDest {
    CtrlSource source[4];
    uint16_t cached_value = 0;
    uint8_t num_source = 0;
};

// ---- Synthesizer Voice (Unified: no separate DSPvoice / _PB / patchData!) ---------------------------------------

enum VoiceFlags : uint64_t {
    VF_SAMPLE_RUNNING = 1ull << 0,
    VF_PENDING_START = 1ull << 1,
    VF_KEYOFF = 1ull << 2,
    VF_WAIT_KEYOFF = 1ull << 3,
    VF_WAIT_SAMPLE_END = 1ull << 4,
    VF_CUSTOM_ADSR = 1ull << 5,
    VF_CUSTOM_SRC = 1ull << 6,
    VF_ENV_ACTIVE = 1ull << 7,
    VF_VIBRATO_ACTIVE = 1ull << 8,
    VF_VIBRATO_MOD = 1ull << 9,
    VF_PORTAMENTO = 1ull << 10,
    VF_PORTAMENTO_INIT = 1ull << 11,
    VF_PORTAMENTO_LEGATO = 1ull << 12,
    VF_PITCHBEND_AFTER_KEYOFF = 1ull << 13,
    VF_PITCH_ADSR = 1ull << 14,
    VF_PEDAL_HOLD = 1ull << 15,
    VF_PEDAL_DEFERRED_KEYOFF = 1ull << 16,
    VF_MACRO_KEYOFF_PENDING = 1ull << 17,
    VF_VOL_DIRTY = 1ull << 18,
    VF_PITCH_DIRTY = 1ull << 19,
    VF_PAN_DIRTY = 1ull << 20,
    VF_NEEDS_CORE_PUSH = 1ull << 21,
    VF_STOP_SAMPLE_PENDING = 1ull << 22,
};

enum class MacroState : uint8_t {
    stopped = 0,
    runnable = 1,
    yielded = 2,
};

struct LfoState {
    uint32_t time = 0;
    uint32_t period = 0;
    int16_t value = 0;
    int16_t last_value = 0x7FFF;
};

struct CallStackFrame {
    const MacroStep* base = nullptr;
    uint32_t count = 0;
    uint32_t pc = 0;
};

struct Voice {
    // Core audio handle (allocated once per voice slot at sndInit):
    sl_voice core_voice{};
    bool active = false;    // in use by synth (not stream, not free)
    bool is_stream = false; // reserved by an active stream
    bool block = false;     // temporarily protected during multi-voice layer allocation

    // Public ID & parent/child chain (layers / PlayMacro):
    uint32_t public_vid = kInvalidId; // root VID for FX/MIDI lookup
    uint32_t internal_id = kInvalidId;
    int8_t parent = -1;
    int8_t child = -1;
    uint32_t last_child_vid = kInvalidId;

    // Allocation metadata:
    uint16_t alloc_id = 0;
    uint16_t macro_id = 0;
    uint8_t priority = 0;
    uint8_t key_group = 0;
    uint32_t age = 0;
    uint16_t age_speed = 0x400;
    uint8_t fx_flag = 0;
    uint8_t vgroup = 0;
    uint8_t studio = 0;
    uint8_t track = 0xFF;
    uint8_t midi = 0xFF;
    uint8_t midi_set = 0xFF;
    uint8_t section = 0;
    uint8_t itd_mode = 1; // 0 = ITD on, 1 = ITD off
    uint8_t vol_table = 0;

    // Macro VM state:
    MacroState mac_state = MacroState::stopped;
    const MacroStep* mac_base = nullptr;
    uint32_t mac_count = 0;
    uint32_t mac_pc = 0;
    uint64_t mac_start_time = 0;
    uint64_t wait_until = 0; // 0 = none, UINT64_MAX = infinite (wait for keyoff/sample-end)
    uint64_t wait_time = 0;
    uint16_t loop_count = 0;
    CallStackFrame call_stack[4];
    uint8_t call_depth = 0;
    uint8_t call_index = 0;

    // Traps: 0 = keyoff, 1 = sample end, 2 = message
    const MacroStep* trap_base[3] = {};
    uint32_t trap_count[3] = {};
    uint32_t trap_pc[3] = {};
    bool trap_any = false;

    // Message queue & variables:
    int32_t local_vars[16] = {};
    int32_t mesg_queue[4] = {};
    uint8_t mesg_num = 0;
    uint8_t mesg_read = 0;
    uint8_t mesg_write = 0;

    // Sample & playback state:
    uint16_t smp_id = 0xFFFF;
    uint32_t smp_info = 0xFFFFFFFFu;
    int32_t play_frq = -1;
    uint32_t smp_start_offset = 0;
    uint8_t src_type = 0; // 0=polyphase, 1=linear, 2=none
    uint8_t poly_bank = 1;

    // Pitch / Note / Modulation:
    uint16_t cur_note = 60;
    int8_t cur_detune = 0;
    uint8_t org_note = 60;
    uint8_t last_note = 60;
    uint8_t pb_lower_range = 2;
    uint8_t pb_upper_range = 2;
    uint16_t pb_last = 0x2000;
    uint16_t cur_pitch_raw = 0x1000; // 4.12 fixed point (4096 = 1.0x)

    // Portamento:
    uint8_t port_type = 0;
    uint16_t port_last_ctrl = 0;
    uint32_t port_duration = 25600;
    uint32_t port_cur_pitch = 0;
    uint32_t port_time = 0;

    // Vibrato:
    uint8_t vib_key_range = 0;
    uint8_t vib_cent_range = 0;
    uint32_t vib_period = 0;
    uint32_t vib_cur_time = 0;
    int32_t vib_cur_offset = 0;
    int16_t vib_mod_add_scale = 0;

    // Pitch sweeps (2 channels):
    uint32_t sweep_off[2] = {};
    int32_t sweep_add[2] = {};
    int32_t sweep_cnt[2] = {};
    uint8_t sweep_num[2] = {};

    // LFOs (2 channels):
    LfoState lfo[2];
    uint8_t lfo_used[2] = {};
    uint8_t time_used = 0;

    // Volume / Envelope / Pan / Tremolo / Reverb send:
    uint32_t volume = 0x7F0000;
    uint32_t org_volume = 0x7F0000;
    float last_fader_scale = 1.0f;
    uint32_t env_current = 0;
    uint32_t env_target = 0;
    int32_t env_delta = 0;
    uint32_t panning[2] = {0x400000, 0};
    uint32_t pan_target[2] = {0x400000, 0};
    int32_t pan_delta[2] = {};
    uint32_t pan_time[2] = {};
    uint32_t last_pan = 0x400000;
    uint32_t last_span = 0;
    uint8_t rev_vol_scale = 128;
    uint8_t rev_vol_offset = 0;
    uint16_t tre_scale = 0;
    uint16_t tre_mod_add_scale = 0;
    float tre_cur_scale = 1.0f;

    // ADSR (amplitude + pitch):
    AdsrState adsr;
    AdsrState pitch_adsr;
    int16_t pitch_adsr_range = 0;

    // MIDI controller routing & dirty flags:
    uint32_t midi_dirty_flags = 0x1FFFu;
    CtrlDest inp_volume;
    CtrlDest inp_panning;
    CtrlDest inp_sur_panning;
    CtrlDest inp_pitch_bend;
    CtrlDest inp_doppler;
    CtrlDest inp_modulation;
    CtrlDest inp_pedal;
    CtrlDest inp_portamento;
    CtrlDest inp_pre_aux_a;
    CtrlDest inp_reverb;
    CtrlDest inp_pre_aux_b;
    CtrlDest inp_post_aux_b;
    CtrlDest inp_tremolo;

    // Low-precision modulation cadence (every 3 frames = 15 ms, matching original MusyX):
    uint8_t low_prec_countdown = 0;
    uint64_t last_low_time = 0;

    // Cached core params to skip redundant sl_voice_set_params calls:
    sl_voice_params core_params{};
    uint64_t flags = 0;
};

// ---- Zero-Copy Audio Stream -------------------------------------------------------------------------------------

struct StreamSlot {
    bool allocated = false;
    uint8_t state = 0; // 0=free, 1=starting, 2=playing, 3=inactive
    uint8_t type = 0;  // 0=PCM16, 1=DSP-ADPCM
    uint32_t stid = kInvalidId;
    uint32_t flags = 0;
    void* buffer = nullptr; // Game's ring buffer — read directly by core voice (ZERO COPY!)
    uint32_t samples = 0;
    uint32_t bytes = 0;
    uint32_t last_pos = 0;
    uint32_t frq = 32000;
    uint32_t user = 0;
    sl_newsyx_stream_update_callback update_fn = nullptr;
    int8_t voice_idx = -1;
    uint8_t prio = 0;
    uint8_t vol = 127;
    uint8_t pan = 64;
    uint8_t span = 0;
    uint8_t auxa = 0;
    uint8_t auxb = 0;
    uint8_t org_pan = 64;
    uint8_t org_span = 0;
    uint8_t studio = 0;
    uint32_t next_stream = kInvalidId;
    int16_t adpcm_coefs[16] = {};
    uint8_t loop_ps = 0;
    bool mix_dirty = false;
};

// ---- Master Volume Fader ----------------------------------------------------------------------------------------

struct MasterFader {
    float volume = 1.0f;
    float target = 1.0f;
    float start = 1.0f;
    float time = 0.0f;
    float delta_time = 0.0f;
    float pause_vol = 1.0f;
    float pause_target = 1.0f;
    float pause_start = 1.0f;
    float pause_time = 0.0f;
    float pause_delta_time = 0.0f;
    uint32_t seq_id = kInvalidId;
    uint8_t seq_mode = 0;
    uint8_t type = 0; // 0=music, 1=sfx, 2=submusic, 3=subsfx, 4=special
};

// ---- Studio & Aux Effects ---------------------------------------------------------------------------------------

enum class AuxKind : uint8_t {
    none = 0,
    native_reverb_hi = 1,
    native_chorus = 2,
    custom_callback = 3,
};

struct AuxBinding {
    AuxKind kind = AuxKind::none;
    sl_newsyx_aux_callback cb = nullptr;
    void* user = nullptr;
    uint8_t midi = 0xFF;
    uint8_t midi_set = 0xFF;
    sl_audio_effect* native_fx = nullptr;
    int32_t silent_frames = 0; // frames since last non-zero input (for tail auto-bypass)
    bool ever_active = false;
    bool tail_active = false;
};

struct StudioState {
    bool active = false;
    bool is_master = false;
    uint8_t type = 0; // 0 = STD, 1 = DPL2
    AuxBinding aux[2];
};

// Prepared native effects associated with game-owned SND_AUX_REVERBHI* / SND_AUX_CHORUS* structs:
#if defined(SL_PLATFORM_CONSOLE)
inline constexpr uint32_t kMaxPreparedFx = 4;
#else
inline constexpr uint32_t kMaxPreparedFx = 16;
#endif
struct PreparedEffect {
    const void* key = nullptr; // SND_AUX_REVERBHI* or SND_AUX_CHORUS*
    AuxKind kind = AuxKind::none;
    sl_audio_effect* effect = nullptr;
};

// ---- VFS + Aux RAM Sample Store ---------------------------------------------------------------------------------

inline constexpr uint32_t kMaxOpenVfsFiles = 8;
inline constexpr uint32_t kVfsCacheBlockSize = 4096;
inline constexpr uint32_t kMaxVfsCacheSlots = 16;

struct OpenVfsFile {
    sl_file file{};
    uint32_t refs = 0;
    char path[128] = {};
};

struct VfsCacheSlot {
    uint8_t file_idx = 0xFF;
    uint64_t block_offset = 0;
    uint32_t valid_len = 0;
    uint32_t stamp = 0;
    uint8_t* data = nullptr;
};

// ---- Sequencer State --------------------------------------------------------------------------------------------

inline constexpr uint32_t kMaxSeqInstances = 8;
struct SeqInstance {
    bool active = false;
    uint32_t public_id = kInvalidId;
    uint16_t group_id = 0;
    uint16_t song_id = 0;
    uint16_t speed = 256;
    uint32_t track_mute[2] = {};
    uint8_t vgroup = 0;
    uint8_t studio = 0;
    uint8_t midi_set = 0;
};

// ---- Global Engine Singleton ------------------------------------------------------------------------------------

struct Engine {
    Tables tables;

    // Lifecycle & configuration:
    bool configured = false;
    bool initialized = false; // sndInit succeeded
    bool started_core_audio = false;
    uint32_t flags = 0;
    uint32_t max_voices_cap = 0;
    uint32_t max_studios_cap = 0;
    uint32_t aux_ram_max_bytes = 0;
    uint32_t aux_ram_reserve_bytes = 0;
    uint32_t vfs_cache_bytes = 0;

    uint8_t num_voices = 0;
    uint8_t num_studios = 0;
    uint8_t max_music = 0;
    uint8_t max_sfx = 0;
    uint32_t output_flags = 0; // bit 0 = mono, bit 1 = surround

    sl_newsyx_hooks hooks{};
    sl_newsyx_stats stats{};

    // Monotonic audio clock in 8.8 ms units (1 ms = 256, 1 frame = 1280):
    uint64_t clock_time = 0;
    uint32_t rng_state = 1;
    uint32_t next_vid = 1;
    uint32_t next_stream_id = 0;
    uint32_t next_seq_id = 1;
    uint8_t stream_poll_countdown = 0;

    // Bitmasks for O(1) idle skipping & tight iteration:
    uint64_t active_voice_mask = 0; // bits for active synth voices
    uint64_t stream_slot_mask = 0;  // bits for allocated stream slots
    uint32_t active_fader_mask = 0;
    uint32_t pause_fader_mask = 0;

    // Voice & stream & studio & fader tables:
    Voice voices[kMaxVoices];
    StreamSlot streams[kMaxVoices];
    StudioState studios[kMaxStudios];
    MasterFader faders[kMaxFaders];
    uint8_t track_volume[kMaxTracks];
    int32_t global_vars[16];
    uint32_t ticks_per_second[9][16];

    // Compact MIDI controller state:
    uint8_t fx_ctrl[kMaxVoices][kMaxMidiCtrls];
    uint8_t fx_last_note[kMaxVoices];
    uint8_t fx_pb_range[kMaxVoices];
    uint8_t midi_ctrl[kMaxMidiSets][kMaxMidiChannels][kMaxMidiCtrls];
    uint8_t midi_last_note[kMaxMidiSets][kMaxMidiChannels];
    uint8_t midi_pb_range[kMaxMidiSets][kMaxMidiChannels];
    uint8_t seq_midi_prio[kMaxMidiSets][kMaxMidiChannels];
    uint32_t global_midi_dirty[kMaxMidiSets][kMaxMidiChannels];
    CtrlDest inp_aux_a[kMaxStudios][4];
    CtrlDest inp_aux_b[kMaxStudios][4];

    // Group stack & sample registry:
    GroupRecord groups[kMaxGroups];
    uint32_t group_depth = 0;

    // Sample lookup table (flat open-addressed / dynamic array sorted by id for fast lookup):
    SampleEntry* samples = nullptr;
    uint32_t sample_count = 0;
    uint32_t sample_cap = 0;

    // VFS sample binding for sndPushGroup:
    char bound_vfs_path[128] = {};
    uint64_t bound_vfs_offset = 0;
    uint32_t bound_vfs_size = 0;
    bool bound_vfs_active = false;

    // Hardware aux RAM + VFS LRU cache:
    sl_mem_aux aux_ram{};
    uint32_t aux_ram_size = 0;
    uint32_t aux_ram_used = 0;
    OpenVfsFile vfs_files[kMaxOpenVfsFiles];
    VfsCacheSlot vfs_cache[kMaxVfsCacheSlots];
    uint32_t vfs_cache_slot_count = 0;
    uint32_t vfs_cache_clock = 0;

    // Studio core audio sync state:
    bool studio_synced = false;
    sl_audio_mode synced_mode = SL_AUDIO_MODE_STEREO;
    bool synced_aux[2] = {};
    int32_t aux_scratch_s32[3 * kFrameSamples];
    PreparedEffect prepared_fx[kMaxPreparedFx];

    // Sequencer instances:
    SeqInstance seqs[kMaxSeqInstances];

    // Once-only error logging guards:
    bool voice_err_logged = false;
    bool aux_err_logged = false;
};

Engine& engine();

// ---- Submodule Functions ----------------------------------------------------------------------------------------

// Utility:
uint16_t next_rand(Engine& e);
uint32_t sample_byte_length(uint32_t length_word);
uint32_t frq_to_pitch(uint32_t frq);
uint32_t get_note_pitch(const Engine& e, uint8_t note, uint32_t smp_info);
int32_t pitch_up_one(int32_t current);
void note_voice_error(Engine& e, sl_result r, const char* what);

// Bank & Sample Store (bank.cpp):
void bank_acquire_aux_ram(Engine& e);
void bank_init(Engine& e);
void bank_shutdown(Engine& e);
uint32_t bank_push_group(Engine& e, const void* project, size_t project_size, uint16_t group_id, const void* samples,
                         size_t samples_size, const char* vfs_path, uint64_t vfs_offset, uint32_t vfs_size,
                         const void* sdir, size_t sdir_size, const void* pool, size_t pool_size);
uint32_t bank_pop_group(Engine& e);
const FxEntry* bank_find_fx(const Engine& e, uint16_t fx_id);
const MacroStep* bank_find_macro(const Engine& e, uint16_t macro_id, uint32_t* out_count);
const uint8_t* bank_find_curve(const Engine& e, uint16_t curve_id, uint32_t* out_len);
const KeymapEntry* bank_find_keymap(const Engine& e, uint16_t keymap_id, uint32_t* out_count);
const LayerEntry* bank_find_layer(const Engine& e, uint16_t layer_id, uint32_t* out_count);
const SampleEntry* bank_find_sample(const Engine& e, uint16_t sample_id);
void bank_read_sample_bytes(void* user, uint32_t offset, void* dst, uint32_t size);

// Synth & Controllers (synth.cpp):
void synth_init(Engine& e);
void synth_shutdown(Engine& e);
void synth_step_frame(Engine& e);
uint32_t synth_fx_start(Engine& e, uint16_t fx_id, uint8_t vol, uint8_t pan, uint8_t studio,
                        const sl_newsyx_parameter_info* para);
uint32_t synth_fx_check(const Engine& e, uint32_t vid);
int32_t synth_fx_ctrl(Engine& e, uint32_t vid, uint8_t ctrl, uint8_t value);
int32_t synth_fx_ctrl14(Engine& e, uint32_t vid, uint8_t ctrl, uint16_t value);
int32_t synth_fx_key_off(Engine& e, uint32_t vid);
void synth_set_volume(Engine& e, uint8_t volume, uint16_t time_ms, uint8_t vgroup, uint8_t seq_mode, uint32_t seq_id);
void synth_set_output_mode(Engine& e, int32_t mode);
void synth_kill_voices_for_group(Engine& e, const GroupRecord& g);
int32_t synth_allocate_voice(Engine& e, uint8_t prio, uint8_t max_voices, uint16_t alloc_id, bool is_fx);
int32_t synth_reserve_stream_voice(Engine& e, uint8_t prio);
void synth_release_stream_voice(Engine& e, int32_t voice_idx);
void synth_free_voice(Engine& e, int32_t voice_idx);
void synth_kill_voice(Engine& e, int32_t voice_idx);
void synth_calc_sends(const Engine& e, uint8_t vol_table, float vol, uint32_t pan, uint32_t span, float auxa,
                      float auxb, bool itd, bool dpl2, sl_voice_ramp out_sends[SL_VOICE_SEND_COUNT]);
void synth_reset_midi_ctrl(Engine& e, uint8_t midi, uint8_t midi_set, bool cold);
void synth_set_midi_ctrl(Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set, uint8_t value);
void synth_set_midi_ctrl14(Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set, uint16_t value);
uint16_t synth_get_midi_ctrl(const Engine& e, uint8_t ctrl, uint8_t channel, uint8_t set);
void synth_init_voice_ctrls(Voice& v);
void synth_add_ctrl_source(CtrlDest& dest, uint8_t ctrl, int32_t scale, uint8_t comb, bool is_var);
uint16_t synth_eval_ctrl(const Engine& e, Voice* v, CtrlDest& dest, uint8_t midi, uint8_t midi_set);
uint8_t synth_translate_ex_ctrl(uint8_t ctrl);
uint16_t synth_get_ex_ctrl(const Engine& e, const Voice& v, uint8_t ctrl);
void synth_set_ex_ctrl(Engine& e, Voice& v, uint8_t ctrl, int16_t val);

// Macro VM (macro.cpp):
int32_t macro_start(Engine& e, uint16_t macro_id, uint8_t prio, uint8_t max_voices, uint16_t alloc_id, uint8_t key,
                    uint8_t vol, uint8_t pan, uint8_t midi, uint8_t midi_set, uint8_t section, uint16_t step,
                    uint16_t track_id, bool new_vid, uint8_t vgroup, uint8_t studio, bool itd);
void macro_step_voice(Engine& e, int32_t voice_idx, uint64_t frame_end_time);
void macro_notify_sample_end(Engine& e, int32_t voice_idx);
void macro_notify_keyoff(Engine& e, int32_t voice_idx);
void macro_set_pedal(Engine& e, int32_t voice_idx, bool hold);
void macro_post_message(Engine& e, uint32_t vid, int32_t mesg);

// Zero-Copy Streams (stream.cpp):
void stream_init(Engine& e);
void stream_shutdown(Engine& e);
void stream_step_frame(Engine& e);
void stream_output_mode_changed(Engine& e);
uint32_t stream_alloc_length(uint32_t samples, uint32_t flags);
uint32_t stream_alloc_ex(Engine& e, uint8_t prio, void* buffer, uint32_t samples, uint32_t frq, uint8_t vol,
                         uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb, uint8_t studio, uint32_t flags,
                         sl_newsyx_stream_update_callback update_fn, uint32_t user,
                         const sl_newsyx_adpcm_stream_info* adpcm_info);
void stream_aram_update(Engine& e, uint32_t stid, uint32_t off1, uint32_t len1, uint32_t off2, uint32_t len2);
void stream_mix_param(Engine& e, uint32_t stid, uint8_t vol, uint8_t pan, uint8_t span, uint8_t auxa, uint8_t auxb);
void stream_set_frq(Engine& e, uint32_t stid, uint32_t frq);
void stream_free(Engine& e, uint32_t stid);
uint32_t stream_activate(Engine& e, uint32_t stid);
void stream_deactivate(Engine& e, uint32_t stid);

// Studios & Aux Effects (aux_bus.cpp):
void aux_init(Engine& e);
void aux_shutdown(Engine& e);
void aux_activate_studio(Engine& e, uint8_t studio, bool is_master, uint8_t type);
void aux_deactivate_studio(Engine& e, uint8_t studio);
void aux_set_callbacks(Engine& e, uint8_t studio, sl_newsyx_aux_callback aux_a, void* user_a, uint8_t midi_a,
                       uint32_t seq_id_a, sl_newsyx_aux_callback aux_b, void* user_b, uint8_t midi_b,
                       uint32_t seq_id_b);
void aux_sync_studio(Engine& e);
void aux_prepare_reverb_hi(Engine& e, sl_newsyx_reverb_hi* rev);
uint32_t aux_prepare_chorus(Engine& e, sl_newsyx_aux_chorus* chorus);
void aux_callback_reverb_hi(Engine& e, uint8_t reason, sl_newsyx_aux_info* info, void* user);
void aux_callback_chorus(Engine& e, uint8_t reason, sl_newsyx_aux_info* info, void* user);

// Sequencer (seq.cpp):
void seq_init(Engine& e);
void seq_shutdown(Engine& e);
uint32_t seq_play_ex(Engine& e, uint16_t group_id, uint16_t song_id, const void* arrfile, const void* play_para,
                     uint8_t studio);
void seq_speed(Engine& e, uint32_t seq_id, uint16_t speed);
void seq_continue(Engine& e, uint32_t seq_id);
void seq_mute(Engine& e, uint32_t seq_id, uint32_t mask1, uint32_t mask2);
void seq_volume(Engine& e, uint8_t volume, uint16_t time_ms, uint32_t seq_id, uint8_t mode);
void seq_stop(Engine& e, uint32_t seq_id);
void seq_pause(Engine& e, uint32_t seq_id);
uint8_t seq_get_private_id(const Engine& e, uint32_t seq_id);

} // namespace sonar::newsyx

#endif
