# Audio

The audio module, `sonar/audio.h`, stands in for the GameCube's DSP, audio interface and audio RAM: a voice engine
that plays the console's sample formats with the console's parameters, a mixer with the console's buses and effects,
and a sink that plays the mix or hands it to a test. This page is for whoever writes a port's audio seam or a kit.

## The model

The game's sound library keeps its own logic: its sequencers, banks and voice allocation run as decompiled. What it did
through the hardware, it does through this module in one of three ways:

| On the console, the library | On sonarlib |
|---|---|
| Drives the DSP's voices through per-voice parameter blocks | Its seam files drive `sl_voice` objects whose parameters mean what the console's did |
| Mixes on the CPU and plays through the audio interface | Its stream plays through a fill voice (`SL_VOICE_FORMAT_FILL`), as the Dolphin SDK kit's AI library does |
| Runs a DSP microcode of its own | A kit renders the microcode on the host and plays the result through the audio interface |

The MusyX kit drives voices the first way. There is no kit for the SDK's AX library; a game that uses it maps its
voices onto `sl_voice` in its own seam files.

The mix runs in audio frames of its own, 160 samples at 32 kHz (5 ms) by default. The display rate, the tick rate and
interpolation never change it ([What stays at tick rate](time-and-frames.md#what-stays-at-tick-rate)).

## Starting audio

Start the library with `sl_init`, core os with `sl_os_start` if the port uses it, then audio with `sl_audio_init`. Stop
in reverse: `sl_audio_shutdown` before `sl_os_stop`. Both calls are main-thread only.

```c
static void sound_frame(void* user, uint64_t frame) {
    (void)user;
    (void)frame;
    /* run the sound library's frame: start, stop and change voices */
}

sl_audio_desc desc = {SL_SIZE(sl_audio_desc)};
desc.sink = SL_AUDIO_SINK_DEVICE;
desc.tier = SL_AUDIO_TIER_EXACT;
desc.pacing = SL_AUDIO_PACE_ALARM;
desc.frame_fn = sound_frame;
sl_result result = sl_audio_init(&desc);
```

`pacing` has no default and must be set. Every other zeroed field of `sl_audio_desc` takes the default its header
gives: the null sink, the Exact tier, 32000 Hz and 160-sample frames, 64 voices, 3 frames of device latency, and the
default driver and device. `polyphase_coefs` takes the DSP ROM's polyphase weights for a player who dumped their own
ROM; without it, the weights are computed as Dolphin's free replacement ROM computes them. `sl_audio_init` returns
`SL_ERROR_UNSUPPORTED` when the desc can't run, such as alarm pacing without os, or the device sink with no SDL3 or no
working driver.

## Frames, pacing and threads

Each audio frame runs four steps in order:

1. The aux buses' effects, on what the voices sent each bus two frames earlier.
2. The frame callback, `sl_audio_frame_fn`, which sets the voices for this frame.
3. The mix of every running voice.
4. The capture callback, `sl_audio_capture_fn`, with the frame's output as interleaved floats, left first.

Frame n + 1's callback starts only after frame n is mixed, so what `sl_voice_get_state` reads in a callback is what the
previous frame left, as on the console.

| Pacing | What runs the frames |
|---|---|
| `SL_AUDIO_PACE_MANUAL` | `sl_audio_step(frames)` on the caller. For tests and tools. |
| `SL_AUDIO_PACE_DEVICE` | The library's audio thread, as the sink plays. Refused while os runs deterministically. |
| `SL_AUDIO_PACE_ALARM` | A core os alarm, one frame's worth of time base apart. Needs os; works in deterministic mode. |

With os started, the frame callback runs in interrupt context, as the console's audio DMA interrupt ran it, so it may
call only what core os allows there ([Threads, time and memory](threads-and-memory.md)). With device pacing the audio
thread raises an interrupt for the callback, so a game that holds interrupts off delays its sound changes but not the
queued output. With alarm pacing the whole frame runs in the alarm's interrupt context. In deterministic mode the
alarms fire at the runtime's fixed points, so each tick runs a fixed number of frames whatever the device does; the
device sink then drops frames when too many are queued and plays silence when it runs dry. Without os, the callbacks
run on the audio thread or on the caller of `sl_audio_step`.

## Sinks and devices

The null sink, `SL_AUDIO_SINK_NULL`, sends the mix only to the capture callback, for a test to keep, hash or write.
With manual pacing, or alarm pacing in deterministic mode, frames run as fast as the test drives them.

The device sink, `SL_AUDIO_SINK_DEVICE`, plays the mix through SDL3 and also hands it to the capture callback.
`audio_driver` picks the driver by name (`"pipewire"`, `"wasapi"`, `"dummy"` and so on) over the `SDL_AUDIO_DRIVER`
environment variable. `audio_device` picks a playback device by name; without one, the default device plays and
playback follows the system's default. `sl_audio_get_device_name` lists the devices for a menu. The device sink is
tested only on SDL's dummy driver; real devices are not tested.

`sl_audio_set_output_gain` sets the player's volume from 0 to 1. The device applies it after the capture callback, so
a test always sees the game's mix. `sl_audio_settings_bind` registers it as the setting `sonar.audio.volume`, 0 to 100;
the gain is the setting over 100, squared, so half the slider sounds about half as loud.

## Voices

A voice reads a sample, steps through it at its pitch, applies its volume envelope and filters, and sends the result
to the main bus and the two aux buses. Its parameters mean what the console's did: positions are the accelerator's
addresses, volumes ramp per console sample, and a loop restores the ADPCM loop context. Voice functions may be called
from any thread, and a change takes effect when the next frame is mixed.

`sl_voice_create` makes a voice with no priority, which is never taken from its owner. `sl_voice_acquire` makes one
with a priority, as AX's `AXAcquireVoice` did: when every voice is taken, it steals the lowest-priority voice below its
own and calls that voice's `stolen` callback before it returns.

```c
sl_voice voice = sl_voice_acquire(16, on_stolen, NULL);

sl_voice_source source = {SL_SIZE(sl_voice_source)};
source.format = SL_VOICE_FORMAT_PCM16_BE;
source.data = samples;
source.size = sample_count * 2;
source.end = sample_count - 1;
sl_voice_set_source(voice, &source);

sl_voice_params params = {SL_SIZE(sl_voice_params)};
params.pitch = 1.0f;
params.volume.value = 1.0f;
params.sends[SL_VOICE_SEND_MAIN_L].value = 1.0f;
params.sends[SL_VOICE_SEND_MAIN_R].value = 1.0f;
sl_voice_set_params(voice, &params);

sl_voice_start(voice);
```

Sources are DSP-ADPCM, 16-bit PCM in either byte order, 8-bit PCM, or a fill callback. Addresses count from `data` in
the format's units (nibbles for ADPCM, as the accelerator counted them), and `end` is inclusive. A kit can pass the
console's own ARAM addresses by pointing `data` at the start of the ARAM arena (`SL_MEM_ARENA_ARAM` in `sonar/mem.h`).
A fill callback runs during the mix, where voice functions return `SL_ERROR_BUSY`.

`sl_voice_set_source` starts a voice over. `sl_voice_set_loop` moves a playing voice's loop and end and its loop's
ADPCM context, keeping its place, filter history and loop count, as the console's loop and end addresses changed under
a running voice; a middleware's stream uses it each frame.

A zeroed `sl_voice_params` is silent. Its stages are pitch with linear, none or the DSP ROM's polyphase interpolation;
the volume envelope; AX's low-pass; JAudio's distortion and FIR; a biquad; and nine sends to the buses. Each filter
stage clamps to 16 bits, as the console did. The mix is in floats, so it matches the console within rounding, not bit
for bit. `sl_voice_get_state` gives what the last mixed frame left, including `last`, each send's last sample on its
bus.

### Changes within a frame

The console's DSP took a voice's updates at each millisecond of its frame: a sound could start partway in, or an
envelope move each millisecond. `sl_voice_set_params_at`, `sl_voice_start_at` and `sl_voice_stop_at` take a console
sample of the next frame and do the same. Calls without a sample apply at sample 0. The queue holds eight changes per
voice; a full queue returns `SL_ERROR_OUT_OF_MEMORY`.

### Exact and Liberty

`SL_AUDIO_TIER_EXACT` mixes at the console rate with the console's interpolation, then resamples once to
`output_rate` with a windowed sinc. `SL_AUDIO_TIER_LIBERTY` mixes at the output rate, resampling each voice from its
source with the sinc and scaling its ramps to keep their timing; at 44.1 kHz a frame is 220 or 221 samples.

## Buses and effects

Voices send to the main bus and aux buses A and B. An aux bus feeds the effect the port gives it, and the effect's
output joins the main bus two frames later, as the console's aux callbacks' did.

`sl_audio_set_mode` sets the output stage as AX's modes did: `SL_AUDIO_MODE_STEREO` (the default),
`SL_AUDIO_MODE_SURROUND`, `SL_AUDIO_MODE_DPL2` and MusyX's `SL_AUDIO_MODE_SURROUND_REARS`. The output is stereo in
every mode, with the surround and rear channels folded in one frame late.

`sl_audio_set_bus_start` starts a bus at a ramp for one frame, as the AX microcode's set-up command did. Together with
`sl_voice_state.last` it gives a middleware's depop fade: a stopped voice leaves its last sample on each bus, and the
middleware starts each bus at their sum and fades it out.

`sl_audio_set_aux` gives a bus an effect, an `sl_audio_aux_fn` that changes one frame in place; a bus without one
drops its sends. The SDK's AXFX effects are built in:

```c
sl_audio_effect_desc fx = {SL_SIZE(sl_audio_effect_desc)};
fx.type = SL_AUDIO_EFFECT_REVERB_HI;
fx.time = 3.0f;
fx.mix = 0.5f;
sl_audio_effect* reverb = NULL;
if (sl_audio_effect_create(&fx, &reverb) == SL_OK)
    sl_audio_set_aux(SL_AUDIO_AUX_A, sl_audio_effect_process, reverb);
```

An effect's settings are fixed when it is made. To change them, make another, give it to the bus, and destroy the old
one after `sl_audio_set_aux` returns.

## ADPCM decoders

`sonar/adpcm.h` holds the console's two ADPCM decoders, shared by voices, the asset importer and a port's tools.
`sl_adpcm_dsp_decode` decodes DSP-ADPCM from a nibble address, as the accelerator does. `sl_adpcm_stream_decode_block`
decodes the disc's streamed-music ADPCM one 32-byte block at a time. The Dolphin SDK kit's DVD library doesn't stream
audio, so a port that plays such music decodes it with this and plays it through a fill voice.

## How the kits use audio

### The Dolphin SDK kit

The Dolphin SDK kit ([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)) defines the SDK's AI, AR, ARQ and
DSP functions on this module.

Each block the game hands `AIInitDMA` plays as one audio frame: the kit runs the game's DMA callback in interrupt
context and plays the block through two fill voices at the interface's 32029 Hz. If the port hasn't started audio,
`AIStartDMA` starts it with frames the size of the first block. If the port started audio itself with its own frame
callback, the blocks never advance; the kit logs this once.

ARAM is host memory of `sl_dolphin_sdk_desc.aram_size`, up to the console's 16 MB, addressed by the console's offsets.
An ARQ request copies at once; with core os its callback runs in interrupt context after `ARQPostRequest` returns. The
DSP's mailboxes and tasks go to the microcode a kit or port registers with `sl_dolphin_sdk_set_dsp`; with none, the DSP
takes no task and sends no mail.

### The JAudio kit

`sonar::kit_jaudio` serves JAudio's engines. `sonar/kit/jaudio/dsp.h` renders the DSP microcode of jaudio_NES on the
host (the light version Dolphin identifies by CRC 0x4BE6A5CB). The game keeps its channel interface, and the port's DSP
glue calls `sl_jaudio_dsp_init`, `sl_jaudio_dsp_set_up` and `sl_jaudio_dsp_render`, which renders one 80-sample stereo
frame. It renders what Dolphin renders for this microcode except the effect blocks, the variable FIR and samples from
main memory. One thread calls it at a time. The kit doesn't register itself with the Dolphin SDK kit; the port's seam
wraps it in an `sl_dolphin_sdk_dsp`.

`sonar/kit/jaudio/jaudio1.h` and `sonar/kit/jaudio/nas_rom.h` lay JAudio1's banks and wave sets, and jaudio_NES's
audio ROM, out again as host structures.

### The MusyX kit

`sonar::kit_musyx` ([Kits and formats](kits-and-formats.md#musyx)) is MusyX's hardware layer on this module. MusyX keeps
its synthesizer and voice allocation and calls the layer by its own names; the kit maps each of its voices to a core
voice, and its changes at each of the frame's five milliseconds to `sl_voice_set_params_at` and its kin.

MusyX expects 160-sample frames. If the port hasn't started audio, the game's `hwInit` starts it that way. A port that
starts audio itself must use 160-sample frames and call `sl_musyx_frame` from its frame callback; other sizes refuse
changes past a frame's end or run MusyX's passes too seldom. Aux callbacks run only on 160-sample frames in the Exact
tier; otherwise the bus returns nothing and `sl_musyx_stats.aux_skipped` counts it.

The first active master studio is heard, and the kit sets the output mode for it, so the port leaves the mode alone.
The kit's ARAM can be the Dolphin SDK kit's, so MusyX's and the game's ARAM are one memory. A 16-bit PCM stream plays
in the host's byte order unless the port sets `SL_MUSYX_STREAMS_CONSOLE_ORDER`. The kit doesn't play the interaural
delay, the HRTF path, unheard studios or studio inputs; `sl_musyx_get_stats` counts what was skipped.
