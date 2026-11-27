# Audio

The audio module, `sonar/audio.h`, stands in for the GameCube's DSP, its audio interface and its audio RAM: a voice
engine that plays the console's sample formats with the console's parameters, a mixer with the console's buses and
effects, and a sink that plays the mix or hands it to a test. This page explains how a port starts audio, how audio
frames run and on which thread, how a sound library drives voices, and how the kits use the module. It is for anyone
who writes a port's audio seam or a kit.

## The model

The game's sound library keeps its own logic: its sequencers, its banks and its voice allocation run as the
decompilation has them. What it did through the hardware, it does through this module, in one of three ways:

| The library on the console | On sonarlib |
|---|---|
| Drives the DSP's voices through per-voice parameter blocks | Its seam files drive `sl_voice` objects, whose parameters mean what the console's did |
| Mixes on the CPU and plays the result through the audio interface | Its stream plays through a fill voice (`SL_VOICE_FORMAT_FILL`); the Dolphin SDK kit's AI library does this |
| Runs a DSP microcode of its own | A kit renders the microcode on the host, and its output plays through the audio interface as above |

The MusyX kit drives voices in the first way for a game that links MusyX ([The MusyX kit](#the-musyx-kit)). There is
no kit for the SDK's AX library: a port whose game uses it maps its voices onto `sl_voice` in its own seam files.

The mix is time-based. It runs in audio frames of its own, 160 samples at 32 kHz (5 ms) by default, and the display
rate, the game's tick rate and interpolation never change it
([Ticks, frames and interpolation](time-and-frames.md#what-stays-at-tick-rate)).

## Starting audio

Start the library with `sl_init`, then core os with `sl_os_start` when the port uses it, then audio with
`sl_audio_init`. Stop in the reverse order: `sl_audio_shutdown` before `sl_os_stop`. `sl_shutdown` also stops audio.
Both calls are for the main thread.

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

A zeroed field takes its default:

| Field | Meaning | Zero means |
|---|---|---|
| `sink` | Where the mix goes ([Sinks and devices](#sinks-and-devices)) | The null sink |
| `tier` | Exact or Liberty ([Exact and Liberty](#exact-and-liberty)) | Exact |
| `pacing` | What runs the frames ([Frames, pacing and threads](#frames-pacing-and-threads)) | Required: no default |
| `console_rate`, `frame_samples` | The console's mix rate and the samples in one audio frame | 32000 Hz and 160 |
| `output_rate` | The rate the sink plays at; the mix is resampled to it once, after mixing | The device's own with the device sink, else the console rate |
| `max_voices` | Voices that may exist at once, up to 1024 | 64 |
| `latency_frames` | Frames kept queued ahead of the device, up to 64 | 3, 15 ms at the defaults |
| `audio_driver`, `audio_device` | The platform's audio driver and the playback device, by name | The environment's driver and the default device |
| `polyphase_coefs` | The DSP coefficient ROM's 2048 polyphase weights, for a player who dumped their console's ROM | Weights computed as Dolphin's free replacement ROM computes them |
| `frame_fn`, `frame_user` | The sound library's frame callback | None |
| `capture_fn`, `capture_user` | A callback that gets each frame of the final mix | None |

Rates run from 8000 to 384000 Hz and a frame holds at most 4096 samples. `sl_audio_init` fails with
`SL_ERROR_UNSUPPORTED` when what the desc asks for cannot run, such as alarm pacing without os, or the device sink in
a build without SDL3 or on a host where no driver starts.

## Frames, pacing and threads

Each audio frame runs four steps, in order:

1. the aux buses' effects, on what the voices sent each bus two frames before ([Buses and effects](#buses-and-effects));
2. the frame callback, `sl_audio_frame_fn(user, frame)`, which sets the voices for this frame;
3. the mix of every running voice;
4. the capture callback, `sl_audio_capture_fn(user, samples, frames, channels, rate)`, with the frame's output:
   interleaved floats, left first.

Frame n + 1's callback starts only after frame n is mixed, so what a callback reads with `sl_voice_get_state` is what
the previous frame left, as on the console. `sl_audio_frame_count` gives the frames mixed since init.

The pacing decides what runs the frames:

| Pacing | What runs the frames | Notes |
|---|---|---|
| `SL_AUDIO_PACE_MANUAL` | `sl_audio_step(frames)`, on the caller | Nothing runs on its own. For tests and tools. |
| `SL_AUDIO_PACE_DEVICE` | The library's audio thread, as the sink plays, keeping `latency_frames` frames queued | Refused while os runs in deterministic mode |
| `SL_AUDIO_PACE_ALARM` | A core os alarm, one frame's worth of time base ticks apart | Needs os. Runs in deterministic mode too. |

With os started, the frame callback runs in interrupt context, as the console's audio DMA interrupt ran it, so it may
call only what core os allows there ([Threads, time and memory](threads-and-memory.md)):

- With device pacing, the audio thread raises an interrupt for the callback and mixes once it has run. A game that
  holds interrupts off delays its sound changes, not the output already queued.
- With alarm pacing, the whole frame, capture included, runs in the alarm's interrupt context. Alarms are exactly
  `frame_samples` times the time base rate over `console_rate` apart, however the game sets its clock. In
  deterministic mode they fire at the runtime's fixed points, so each tick runs a fixed number of frames and the game
  never sees the device's timing. The device sink then drops a frame while more than twice `latency_frames` frames
  are queued, and plays silence when it runs dry.

Without os, the callbacks run on the audio thread (device pacing) or on the caller of `sl_audio_step`.

## Sinks and devices

### The null sink

`SL_AUDIO_SINK_NULL` has no device. The mix goes to the capture callback alone, so a test can keep it in memory,
hash it or write it out itself. With manual pacing, or alarm pacing in deterministic mode, frames run as fast as the
test drives them; with device pacing the null sink takes frames in real time at the output rate, as a device would.
The mix's statistics, for proving a run, are in the development API ([Testing a port](testing.md)).

### The device sink

`SL_AUDIO_SINK_DEVICE` plays the mix on a platform audio device through SDL3, in stereo floats, and hands it to the
capture callback too.

- `audio_driver` picks the driver by name, such as `"pipewire"`, `"pulseaudio"`, `"alsa"`, `"wasapi"` or
  `"coreaudio"`, or `"dummy"` for no output in real time. It overrides the `SDL_AUDIO_DRIVER` environment variable.
- `audio_device` picks the playback device by name, the first of that name. With none, the default device plays, and
  playback moves when the system's default changes; a named device does not move. A name no device has is logged,
  and the default plays.
- `sl_audio_get_device_name(index, buffer, capacity, length)` lists the driver's playback devices by index from 0,
  for a menu that sets `audio_device`. The list changes as devices come and go.

The device sink is tested only on SDL's dummy driver. Playback on real devices, and the choice of a real device, are
not tested.

### Volume

`sl_audio_set_output_gain` sets the player's volume, from 0 (silent) to 1 (the default), and
`sl_audio_get_output_gain` reads it back. The device applies it as it plays, after the capture callback, so a capture
or a test sees the game's mix at any volume. The null sink ignores it. The gain is kept across `sl_audio_init` and
`sl_audio_shutdown`.

`sl_audio_settings_bind` registers the volume as the setting `sonar.audio.volume`, an integer from 0 to 100, default
100, which the settings file keeps and the overlay shows. The gain is the setting over 100, squared, so half the
slider sounds about half as loud. It needs `sl_init`, not audio ([Settings and the overlay](settings-and-overlay.md)).

## Voices

A voice reads a sample, steps through it at its pitch, applies its volume envelope and filters, and sends the result
to the main bus and the two aux buses. Its parameters mean what the console's meant: positions are the accelerator's
addresses, volumes ramp per console sample, and a loop restores the ADPCM loop context. Every voice function may be
called from any thread, and a change takes effect when the next frame is mixed.

### Making voices

`sl_voice_create` makes a voice with no priority, which is never taken from its owner. `sl_voice_acquire(priority,
stolen, user)` makes one with a priority from 1 up, as the AX library's `AXAcquireVoice` did. When every voice is
taken, it takes the voice of the lowest priority below its own, the one that got that priority first, and calls that
voice's `stolen` callback before it returns; with none below, it returns the zero handle. `sl_voice_set_priority`
changes a priority. `sl_voice_destroy` stops and frees a voice.

### Sources

`sl_voice_set_source` gives a voice what it plays, an `sl_voice_source`. Addresses count from `data` in the format's
units, as the accelerator's did:

| Format | Data | Address unit |
|---|---|---|
| `SL_VOICE_FORMAT_DSP_ADPCM` | DSP-ADPCM, with the coefficient table and the contexts at the start and the loop | Nibbles ([ADPCM decoders](#adpcm-decoders)) |
| `SL_VOICE_FORMAT_PCM16_BE` | 16-bit samples in the console's byte order | Samples |
| `SL_VOICE_FORMAT_PCM16_LE` | 16-bit samples in the host's byte order | Samples |
| `SL_VOICE_FORMAT_PCM8` | Signed 8-bit samples | Bytes |
| `SL_VOICE_FORMAT_FILL` | Samples from the source's `fill` callback; no data and no addresses | None |

`current` is where the voice starts, `loop` where a loop goes back to, and `end` the last sample, inclusive. The loop
may lie after the end, as a console sample's may when it loops into a buffer of its own placed after it: the voice
reads on from the loop until `sl_voice_set_loop` moves the end there, or stops at the data's end. A kit can
pass the console's own ARAM addresses with `data` at the start of the ARAM arena, `SL_MEM_ARENA_ARAM` in
`sonar/mem.h`. `stream` marks a looping stream that the caller refills as it plays.

A fill callback, `sl_voice_fill_fn(user, samples, count)`, returns how many samples it wrote; 0 ends the stream. It
runs during the mix, on the thread mixing the frame, where the voice functions return `SL_ERROR_BUSY`.

`sl_voice_set_loop` changes where a playing voice loops and ends, and its loop's DSP-ADPCM context, from the next frame,
as a console voice's loop and end addresses changed under it: the voice keeps its place, its interpolation and filter
history, its decoder's context and its loop count, where `sl_voice_set_source` starts it over. A middleware's stream
takes its loop's context anew each frame this way, and a sample that has looped moves its end into its loop buffer. An
end or a loop past the data, a DSP-ADPCM end on a frame header, an end before the voice's next read, or a fill source is
`SL_ERROR_INVALID_ARGUMENT`.

### Parameters

`sl_voice_set_params` replaces a voice's whole `sl_voice_params` block. A zeroed block is silent. A voice applies, in
order:

1. `pitch`, the source samples per console sample, up to 64, read by `interpolation`: linear, none (one sample per
   output sample), or the DSP ROM's four-tap polyphase filter from `polyphase_bank` 0 to 3;
2. the `volume` envelope;
3. the AX library's one-pole low-pass, when `lowpass` is set;
4. JAudio's `distortion`;
5. JAudio's FIR of up to `SL_VOICE_FIR_TAPS` (24) taps;
6. the `biquad`;
7. the nine `sends`: main left, right and surround, and the same for aux A and aux B (`SL_VOICE_SEND_*`).

Each filter stage is clamped to 16 bits, as the console's were. Volumes and sends are `sl_voice_ramp` values: `delta`
is added after each console sample until the next change. Samples are floats where 1.0 is 16-bit full scale (32768),
and a gain of 1.0 is the console's 0x8000. The mix is in floats with the console's clamps, so it matches the console
within rounding, not bit for bit.

### Playing a voice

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

`sl_voice_stop` stops it at the next frame. `sl_voice_get_state` fills an `sl_voice_state` with what the last mixed
frame left: whether it is running, its address, its loop count, its ADPCM context, its ramps as they stand, and `last`,
each send's last sample added to its bus, after the volume and the send, in the last frame that mixed the voice.

### Changes within a frame

The console's DSP took a voice's updates at a millisecond of its frame, not only at its start: a sound that starts
partway into the frame, an envelope that moves each millisecond, a voice stopped where its envelope ends. Calls with a
console sample, from 0, of the next frame mixed do the same:

| Call | What it does at `sample` |
|---|---|
| `sl_voice_set_params_at(voice, sample, params, keep)` | As `sl_voice_set_params`. `SL_VOICE_KEEP_VOLUME` and `SL_VOICE_KEEP_SENDS` in `keep` keep the envelope's value, or each send's, as the frame's ramps have brought it, with the new block's deltas |
| `sl_voice_start_at(voice, sample)` | As `sl_voice_start`; nothing for a voice running then |
| `sl_voice_stop_at(voice, sample)` | As `sl_voice_stop` |

The changes apply in order of their sample, and at one sample in the order of the calls, after the calls without a
sample, which apply at sample 0. In Exact the frame mixes in parts split at the changes, each ramp, filter and read
carried across them, so a split with nothing changed renders byte for byte as the frame unsplit. In Liberty a change
lands on the output sample its console sample maps to: console sample 80 of 160 is output sample 110 of 220. The
queue holds eight changes per voice, engine-wide, and a full queue is `SL_ERROR_OUT_OF_MEMORY`; a voice's changes not
yet mixed are dropped when it is destroyed or taken.

### Exact and Liberty

The tier sets how faithfully voices are read:

| Tier | How it mixes | Output |
|---|---|---|
| `SL_AUDIO_TIER_EXACT` | At the console rate, with the console's interpolation | Resampled once to `output_rate` by a windowed sinc when the rates differ, which holds back its first 32 console samples' worth |
| `SL_AUDIO_TIER_LIBERTY` | At the output rate, each voice resampled from its source by a windowed sinc, its ramps and low-pass scaled to keep their timing | At the output rate as mixed; at 44.1 kHz a frame is 220 or 221 samples |

In Liberty, linear and polyphase interpolation are both the sinc, and `SL_VOICE_INTERPOLATION_NONE` still reads one
sample per console sample.

## Buses and effects

Voices send to the main bus and to aux buses A and B. An aux bus's sends go to the effect the port gives it, and the
effect's output joins the main bus two frames after the voices sent it, as the console's aux callbacks' did.

### Output modes

`sl_audio_set_mode` sets what the output stage does with the surround and rear channels, as the console's AX modes
did. The output is stereo in every mode.

| Mode | What happens |
|---|---|
| `SL_AUDIO_MODE_STEREO` | The surround channel joins left and right one frame late. The default. |
| `SL_AUDIO_MODE_SURROUND` | The surround channel joins right as it is and left inverted, one frame late, for a matrix decoder |
| `SL_AUDIO_MODE_DPL2` | Dolby Pro Logic II: aux B's left and right sends are the rear channels, which join left and right one frame late. Aux A's effect takes four channels and aux B has no effect. |
| `SL_AUDIO_MODE_SURROUND_REARS` | MusyX's Pro Logic II studio: the surround channel folds as in `SL_AUDIO_MODE_SURROUND`, and aux B's left and right sends are the rear channels, which join left and right one frame late. Aux A's effect takes its three channels and aux B has no effect. |

### Bus starts

`sl_audio_set_bus_start(send, ramp)` starts one of the nine buses in the next frame mixed at `ramp.value + i *
ramp.delta` for its console sample `i`, before any voice adds to it, for that frame only, as the AX microcode's set-up
command did; in Liberty the ramp covers the frame's output samples. With `sl_voice_state.last`, it is the two halves of
a middleware's depop fade: a voice stopped while it sounds leaves its last sample on each bus, and the middleware
starts each bus at their sum, falling to nothing over a few frames, by its own rule.

### Aux effects

`sl_audio_set_aux(bus, fn, user)` gives a bus an effect, an `sl_audio_aux_fn(user, channels, channel_count, frames,
rate)` that changes one frame of the bus in place; NULL takes it away, and a bus without an effect drops its sends.
The effect runs just before the frame callback, in the same context.

The SDK's own aux effects, the AXFX library's, are built in. `sl_audio_effect_create` makes one from an
`sl_audio_effect_desc` in the SDK's units and ranges, and `sl_audio_effect_process` runs it as an aux function:

```c
sl_audio_effect_desc fx = {SL_SIZE(sl_audio_effect_desc)};
fx.type = SL_AUDIO_EFFECT_REVERB_HI;
fx.time = 3.0f;
fx.mix = 0.5f;
sl_audio_effect* reverb = NULL;
if (sl_audio_effect_create(&fx, &reverb) == SL_OK)
    sl_audio_set_aux(SL_AUDIO_AUX_A, sl_audio_effect_process, reverb);
```

| Type | The SDK's effect |
|---|---|
| `SL_AUDIO_EFFECT_REVERB_STD` | `AXFXReverbStd` |
| `SL_AUDIO_EFFECT_REVERB_HI` | `AXFXReverbHi`, and `AXFXReverbHiDpl2` with four channels |
| `SL_AUDIO_EFFECT_CHORUS` | `AXFXChorus` |
| `SL_AUDIO_EFFECT_DELAY` | `AXFXDelay` |

An effect's settings are fixed when it is made. To change them, make another, give it to the bus, and destroy the old
one once `sl_audio_set_aux` returns. Effects need no running audio, so a tool can run one on its own. An effect runs at
the rate it was made for: the console rate, or the output rate in Liberty.

## ADPCM decoders

`sonar/adpcm.h` holds the console's two ADPCM decoders, which voices, the asset importer and a port's tools share.

- **DSP-ADPCM** is the format the DSP plays: 8-byte frames of a header byte and 14 four-bit samples.
  `sl_adpcm_dsp_decode` decodes from a nibble address with a coefficient table and an `sl_adpcm_dsp_context`, as the
  accelerator does. Nibble addresses count as the accelerator counts them, two header nibbles and then 14 samples per
  frame; `sl_adpcm_dsp_nibble` and `sl_adpcm_dsp_index` convert between sample indices and nibble addresses.
- **Disc-stream ADPCM** is the format of music streamed from the disc: 32-byte blocks of 28 stereo frames.
  `sl_adpcm_stream_decode_block` decodes one block with an `sl_adpcm_stream_context` that carries the history from one
  block to the next. The Dolphin SDK kit's DVD library does not stream audio, so a port that plays such music decodes
  it with this and plays it through a fill voice.

```c
sl_adpcm_dsp_context context = {0};
uint32_t nibble = 0; /* the first frame's header, which the decoder loads */
uint32_t decoded = sl_adpcm_dsp_decode(data, size, coefs, &context, &nibble, out, sample_count);
```

## How the kits use audio

### The Dolphin SDK kit

The Dolphin SDK kit ([Kits and formats](kits-and-formats.md#the-dolphin-sdk-kit)) defines the SDK's AI, AR, ARQ and
DSP functions on this module:

- **AI.** Each block the game hands `AIInitDMA` plays as one audio frame: at each frame, in interrupt context, the kit
  takes the last block given and runs the game's DMA callback, and two fill voices play the block's right and left
  samples to the main bus at the interface's 32029 Hz. If the port has not started audio, `AIStartDMA` starts it:
  frames the size of the first block, the Exact tier, the device sink, and alarm pacing with os or manual pacing
  without it. In deterministic mode, or when no device opens, it uses the null sink. If the port started audio itself,
  with its own frame callback, the blocks never advance, and the kit logs that once.
- **AR and ARQ.** ARAM is host memory of the size `sl_dolphin_sdk_desc.aram_size` gives, up to the console's 16 MB.
  `ARAlloc` hands it out from the bottom up, and addresses in it stay the console's offsets. An ARQ request copies at
  once, and with core os its callback runs in interrupt context after `ARQPostRequest` returns.
- **DSP.** The mailboxes and the task list go to the microcode a kit or the port registers with
  `sl_dolphin_sdk_set_dsp`, an `sl_dolphin_sdk_dsp` of `add_task`, `mail_to_dsp` and `mail_from_dsp` callbacks. With
  none registered, the DSP takes no task and sends no mail.

### The JAudio kit

The JAudio kit, `sonar::kit_jaudio`, serves JAudio's engines:

- `sonar/kit/jaudio/dsp.h` renders the DSP microcode of JAudio's jaudio_NES on the host, the light version Dolphin
  identifies by its CRC 0x4BE6A5CB. The game keeps its channel interface: it writes a parameter block per channel,
  and the port's DSP glue calls `sl_jaudio_dsp_init`, `sl_jaudio_dsp_set_up` and `sl_jaudio_dsp_render`, which
  renders one 80-sample frame into a left and a right buffer. The game mixes that as it did and plays it through the
  audio interface. The kit renders what Dolphin renders for this microcode: AFC, PCM8 and PCM16 samples from ARAM, the
  oscillators, the low-pass and biquad filters and the volume ramps. It does not render the effect blocks, the
  variable FIR filter or samples from main memory. One thread calls it at a time: the one that sends the DSP its mail.
- `sonar/kit/jaudio/jaudio1.h` lays JAudio1's banks (`sl_jaudio_ibnk_layout`) and wave sets
  (`sl_jaudio_wsys_layout`) out again as the host's structures, for a port to put where the console's file was.
- `sonar/kit/jaudio/nas_rom.h` lays the audio ROM of jaudio_NES's sequenced engine out again for the host
  (`sl_jaudio_nas_rom_layout`), at import, with each table entry's new address and size.

The kit does not register itself with the Dolphin SDK kit; a port's seam that wraps the renderer in an
`sl_dolphin_sdk_dsp` does. sonarlib's tests run the renderer and the SDK kit's DSP library each on its own, not
together.

### The MusyX kit

The MusyX kit, `sonar::kit_musyx` ([Kits and formats](kits-and-formats.md#musyx)), is MusyX's hardware layer on this
module. The game's MusyX keeps its synthesizer and its voice allocation and calls the layer by its own names; the kit
gives what the layer gave the DSP to core voices and buses:

- **The frame.** The game's `hwInit` starts audio when the port has not: 160-sample frames, the Exact tier, the device
  sink, or the null sink in deterministic mode, and alarm pacing with os or manual pacing without it. Each frame, in
  the frame callback's context, the kit runs MusyX's passes as the layer's interrupt did and gives core the changes
  they made. A port that starts audio itself starts it with 160-sample frames and calls `sl_musyx_frame` from its own
  frame callback. With smaller frames the changes MusyX makes past a frame's end are refused, and with larger ones its
  passes run less often than its timing expects.
- **Voices.** One core voice for each of the layer's. A change MusyX makes at one of the frame's five milliseconds goes
  to core at that millisecond's first sample, with `sl_voice_set_params_at`, `sl_voice_start_at` and
  `sl_voice_stop_at`. The envelope's and the sends' ramps run in the kit, in the DSP's integer steps, and each change
  gives core the values they have reached. At each frame's start the kit reads back each voice's state, the place, the
  loop count, the decoder's context and each bus's last sample, where MusyX read the DSP's.
- **Studios and modes.** The first active master studio is heard. A standard studio plays in
  `SL_AUDIO_MODE_SURROUND`, and a Pro Logic II studio in `SL_AUDIO_MODE_SURROUND_REARS`; the kit sets the mode as the
  heard studio changes, so the port leaves it to the kit. MusyX's depop fades start the heard studio's buses with
  `sl_audio_set_bus_start`.
- **Aux.** The heard studio's aux callbacks are the buses' effects. The kit converts each frame of the bus to the
  DSP's 32-bit units, runs the callback on the left, right and surround lines, and converts the result back. A
  callback runs only on 160-sample frames: under the Liberty tier, or with frames of another size, it does not run,
  its bus returns nothing, and `sl_musyx_stats.aux_skipped` counts the frame.
- **ARAM.** Samples, stream buffers and the layer's zero buffer are in the ARAM the kit is given, which the Dolphin SDK
  kit's can be, so that one memory holds MusyX's and the game's. A 16-bit PCM stream plays in the host's byte order,
  as the game's code wrote it, unless the port sets `SL_MUSYX_STREAMS_CONSOLE_ORDER`.

The kit does not play the interaural delay, MusyX's HRTF path, a studio other than the heard one, or a studio's
inputs. `sl_musyx_get_stats` counts the voices that asked for the delay, the voices of unheard studios and the inputs
added.
