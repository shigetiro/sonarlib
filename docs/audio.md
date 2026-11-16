# Audio

## Model

Console audio middleware keeps its sequencers, sound tables and game-facing logic. What it loses is the hardware underneath:

- the DSP and its microcode;
- the audio interface's DMA;
- auxiliary audio RAM (ARAM).

sonarlib replaces that hardware layer with a voice engine whose parameters mean what the console's voice parameters meant.

```
game ──▶ middleware sequencer (JAudio, MusyX, HSD sound, AX users)   unchanged decompiled code
              │ voice parameters, once per audio frame
              ▼
         kit (jaudio, musyx, ax-style voice mapping)
              │ sl_voice_*
              ▼
         voice engine ──▶ buses ──▶ effects ──▶ mixer ──▶ SDL3 audio stream
```

## Device and threads

- **Device.** SDL3 audio stream, float32, at the device rate (normally 48 kHz). Stereo first; 5.1 output later.
- **Output gain.** The player's volume (`sl_audio_set_output_gain`, or the `sonar.audio.volume` setting through `sl_audio_settings_bind`, whose gain is the volume's square) is the stream's gain, applied after the mix. The mix statistics, their hash and the capture callback are the game's at any volume, so a volume change never changes a run's proof. The gain is kept across restarts and set on each device as it opens; the null sink ignores it.
- **Device thread.** Pulls mixed audio. It never waits on game threads.
- **Audio frame thread.** Calls the middleware's frame callback at the console's audio frame cadence. On the GameCube that was the audio DMA interrupt: 5 ms, or 160 samples at 32 kHz, for most games. The callback runs in interrupt context under the console CPU model ([platform.md](platform.md)), so the middleware keeps the atomicity its code assumes. It runs a few frames ahead of the device, within a latency target of 10 to 20 ms.
- **The mix is time-based, not tick-based.** Display rate and interpolation never change it.

## Voice engine

A voice reads a source, resamples it, applies volume and filters, and sends to buses.

| Property | Values |
|---|---|
| Source format | PCM8, PCM16 (either endianness), DSP-ADPCM with predictor and scale context and loop context, or a streamed source filled by callback |
| Loops | Start and end points, with ADPCM loop context restored at the loop start |
| Pitch | A ratio, updated per audio frame |
| Resampling | Exact: the console's interpolation, matched to the DSP's taps. Liberty: high-quality windowed sinc. |
| Volume | Per-frame ramps (start and delta), as the hardware did |
| Mix | Main left, right and surround, plus aux A and aux B sends with their own volumes |
| Filters | One-pole low-pass and biquad, and the IIR, 8-tap FIR and distortion stages of JAudio's DSP channels, for middleware that used them |
| Priority | Voice pools with priority and stealing, sized per kit to match the middleware's own pool (MusyX in PSO uses 48 voices) |

**Mixing domain.** In the Exact tier, voices mix at 32 kHz like the DSP, and the result is resampled once to the device rate. Otherwise they mix at the device rate directly.

**Surround.** Voices arrive with their surround levels before any matrix encoding. Middleware that encoded Dolby Pro Logic II downmixes to stereo by default. Discrete 4.0 or 5.1 output from the per-voice levels is a Liberty-tier option, and needs no decoding of a matrixed signal.

### The voice API

`sonar/audio.h` holds the engine as far as it goes today: the Exact tier mixed at the console rate, the Liberty tier mixed at the output rate, the null sink, and the device sink, which plays on the platform's default device through an SDL3 audio stream at the device's own rate.

- **Frame pacing.** Frames run by `sl_audio_step` on the caller, with device pacing on the library's audio thread, or with alarm pacing on an `os` alarm. The audio thread keeps a few frames queued ahead of the sink as it plays, or as much as the device takes at a time when that is more; the null sink then plays in real time.
- **Interrupt context.** With `os` started, the frame callback runs in interrupt context. Under device pacing the audio thread raises an interrupt for it and mixes the frame once it has run. Under alarm pacing the whole frame runs in the alarm's interrupt context, on the console's time base, at an exact fraction of a tick per frame that the game's clock changes never move.
- **Determinism and the device sink.** In deterministic mode the alarm fires at the runtime's fixed points, so each tick runs a fixed number of frames; device pacing is refused there, since it would let the device's timing reach the game. On the device sink, alarm pacing drops a frame's output while more than twice the latency target is queued, and the device plays silence when its queue runs dry.
- **The mix and its hash.** Each frame runs the aux effects, then the middleware's frame callback, then the mix, then hands the mix to a capture callback. `sl_audio_get_mix_stats` gives what was mixed since `sl_audio_init`, on either sink and without a capture callback: the output frames, those with any sample at or above 1/256 of full scale (loud), and the `sl_hash` (XXH3, seed 0) of every output sample's float bits in order. It is a port's proof that its sound ran, as `sl_render_frame_hash` is for its frames.
- **Callbacks and changes.** Callback n + 1 starts only once frame n is mixed, so `sl_voice_get_state` in a callback reads what the previous frame left, as a console game read its voices' parameter blocks back. A change made through `sl_voice_*` is in place for the next mix, and a voice never reads the data it was given once its source is replaced or it is destroyed.

A voice does what the AX microcode did with a parameter block, as Dolphin models it:

- **Reads.** Addresses are the accelerator's: nibbles for DSP-ADPCM, samples for PCM16, bytes for PCM8. Finishing a frame's last nibble loads the next frame's header. The end address is inclusive. After reading it, a looping voice goes to the loop address. It restores the whole ADPCM loop context, or for a stream only the header, keeping its history and counting the loop. A voice without a loop stops, its address back at the loop address, and reads silence for the rest of the frame.
- **Resampling.** The position is 16.16, as the console's ratio was. Each output sample moves it by the pitch and pushes each whole sample it passes into a four-sample history. Linear interpolation reads between the history's oldest two samples, so output lags the source by three samples. Polyphase interpolation weighs all four by one of 128 phases of the position's fraction, from one of four banks of the DSP's coefficient ROM, and clamps to 16 bits; at a fraction of 0 it is centered on the second-oldest sample, so it lags by two. Without interpolation, a voice reads one sample per output sample whatever its pitch.
- **Fill sources.** A voice with an `SL_SAMPLE_FILL` source reads its samples from a callback instead of data, for a CPU mixer or a decoder of the port's own. The callback is asked once a frame for exactly the samples that frame reads at the voice's pitch, the Liberty sinc's lookahead included, and again for the rest when it gives fewer. A fill voice plays exactly what a PCM voice over the same samples plays. Giving none ends the stream, as the end of a voice without a loop does. The callback runs inside the mix, so calls back into the voices return `SL_ERROR_BUSY` there.
- **Priority.** A voice from `sl_voice_acquire` has a priority, as one from AXAcquireVoice did; one from `sl_voice_create` has none and is never taken. `max_voices` sizes the pool to the middleware's own. With every voice taken, a voice acquired at priority p takes the voice of the lowest priority below p, of those the one that got its priority first, as the AX library's priority stacks did. The taken voice's callback runs before the call returns, its handle already stale, and the voice stops sounding at once. The AX microcode's depop of a voice taken while playing is not modeled, as Dolphin's high-level model does not model it.
- **Filters.** After the envelope come the optional filters, in this order: the AX library's one-pole low-pass, then JAudio's distortion, its FIR of up to 24 taps, and last the biquad. Each output is clamped to 16 bits. The biquad is the Wii AX library's, `y = b0·x + b1·x′ + b2·x″ + a1·y′ + a2·y″`, with the Wii's coefficients over 16384. JAudio's IIR is the same form with `b0` zero and its four coefficients over 32768. JAudio's distortion is `y = y′ + d·(x − x′)` with its parameter over 128: a gain that clips once it runs past 16 bits. In a JAudio channel's block, Dolphin calls this parameter a low-pass coefficient. The FIR is the plain sum, `fir[0]` on the newest sample, with JAudio's coefficients over 32768. Dolphin does not model JAudio's FIR, so this form is inferred from JAudio's identity filter, whose only nonzero tap is the first at 0x7fff. A JAudio kit sets the envelope to 1 and its channel volumes as sends, because the ucode filtered before the volumes. A new source clears every filter's history.
- **Gain.** The envelope multiplies and is clamped to 16 bits, before the filters. Each send multiplies by its own ramp and is clamped before it is added to its bus. Ramps step after every console sample and carry on from frame to frame. The output is the main bus's left and right, clamped.

**Polyphase weights.** sonarlib carries no ROM. By default it computes the weights as Dolphin's free replacement ROM does: windowed sincs cut off at a half, three quarters and all of the console rate's Nyquist frequency in banks 0 to 2, the SDK's 8, 12 and 16 kHz four-tap source types, and silence in bank 3. They match that ROM's table at every value but the 23 it copies from the real ROM for the GBA link microcode, which the AX microcode never reads. Dolphin calls the formula roughly equivalent to the real ROM. A player who dumped their own console's ROM passes its table to `sl_audio_init` instead.

The mix is floats where the console used 16-bit integers, with the same clamps, so it matches the console within rounding rather than bit for bit.

**Liberty.** Voices mix at the output rate, and the output resampler is not used. Each voice is resampled from its source by a Kaiser-windowed sinc, eight zero crossings a side, in place of the console's interpolation, with no lag: output n lies at n × pitch × console rate / output rate source samples, and the reads run ahead of it. Above one source sample per output sample, the sinc's cutoff falls with the step, up to a step of 8, so a voice pitched up past the output's Nyquist frequency does not alias. A voice without interpolation still reads one sample per console sample. Frames keep the console's cadence: a frame mixes the output samples its console samples end, so at 44.1 kHz a 160-sample frame is 220 and 221 samples by turns. A ramp covers the frame's console samples in those output samples and ends the frame where the console's would, and the low-pass's coefficients are converted to the output rate so its time constant holds. The distortion, FIR and biquad keep their coefficients as given, so at a higher output rate their response moves up in frequency by the ratio of the rates. Clamps are as in Exact.

**Output rate.** In the Exact tier the mix is resampled once, from the console rate to `output_rate`, by a windowed sinc: a Kaiser window over 32 taps a side, cut off just below the lower rate's Nyquist frequency. It holds images and aliases 60 dB down and keeps tones in the band to within 1e-4 of their level and timing. The position is an exact fraction, so the rate never drifts and the output is the same however many frames a step runs. Output trails the mix by 32 console samples, 1 ms at 32 kHz. The position steps in integers, by whole rows of the kernel's table and a remainder, and each output's weights are its row plus the row's differences to the next times the remainder's share, made once for every channel. Each channel is summed in tap order, from a history kept a channel apart. On x86-64 one or two channels are summed in blocks of outputs side by side in vector lanes, AVX's eight where the host runs it and SSE2's four elsewhere, each lane with the same single-precision products and sums in the same order as the plain loop, so every host makes the same output bit for bit. At equal rates the mix passes through untouched.

### Buses

Each voice sends to the main bus's left, right and surround, and to the same three channels of aux A and aux B.

- **Aux effects.** An aux bus with an effect (`sl_audio_set_aux`) hands it the bus's channels, and what the effect leaves in them joins the main bus. A bus without one drops its sends. As the AX library's triple-buffered aux callbacks did, the effects for frame k run just before frame k's callback, in the same context, with frame k − 2's sends, and their output joins frame k's mix: two frames, 10 ms at 160 samples, after the voices sent it. An effect given mid-run has its first block two frames later. One removed is not called again, and its output stops with the next mix, as does a bus's when the mode changes. In Liberty the effects run at the output rate, with each frame's 220 or 221 samples at 44.1 kHz, and their output joins the main bus a fixed 441 samples later, the most two frames hold, so it never runs short.
- **Stereo and surround.** The output stage folds each frame's main surround into the next frame's left and right, as the AX library did with the surround the microcode wrote back. Stereo adds it to both. Surround subtracts it from left and adds it to right, the matrix a Pro Logic decoder steers to the rear.
- **Dolby Pro Logic II.** The main surround is not used. Aux B's left and right are the rear channels, and join left and right a frame late, as Dolphin's model of the microcode adds them. Aux B has no effect of its own: aux A's effect takes four channels, aux A's left, right and surround and aux B's surround, and returns its first two to left and right and its last two to the rears. The encoding of the rears into left and right is Dolphin's high-level model's plain sum. Whether the real microcode encodes them with a phase shift is still to be checked against its low-level emulation.

## Effects

Aux buses feed effects that match the standard console effects, those of the SDK's AXFX library:

- reverb, high-quality and standard;
- chorus;
- delay.

`sl_audio_effect_create` makes one from its settings, which stay fixed for its life, and needs no audio running. `sl_audio_effect_process` is an aux callback: given to `sl_audio_set_aux` with the effect as its user pointer, it runs on the bus's channels in place. It takes up to four channels at the rate the effect was made for, 32 kHz unless the settings say otherwise, and silences a call at any other rate and any channel past the fourth. Games that ran their own effect code on the CPU keep it: their output feeds back into a bus.

The effects ran on the CPU, in the SDK's library, not on the DSP. sonarlib's are written from what the decompiled library does (D7), keeping its rounding: each effect works in 16-bit units, and where the library truncated or floored, so does sonarlib. The library's multiply-adds were fused, so sonarlib fuses the same ones.

- **Reverb.** Each channel runs comb filters in parallel into allpass filters, with a one-pole low-pass in the chain, and mixes the result with the dry signal. The standard reverb has two combs, of 1789 and 1999 samples, then an allpass of 433, the low-pass and an allpass of 149. The high-quality one has a third comb of 2333 and runs both allpasses before the low-pass, then a third allpass of 47, 73, 67 or 71 samples by channel. Each comb's feedback gives a decay of 60 dB over `time` seconds, `damping` sets the low-pass, and `mix` splits 0.6 between wet and dry. `predelay` delays the standard reverb's input by one sample less than it asks. The high-quality reverb, as the library stored its pre-delay pointer into the line itself, delays by one sample whatever it asks, or none at 0. `crosstalk` mixes left and right into each other before the high-quality reverb runs, with up to three channels; the standard reverb ignores it.
- **Chorus.** Each channel reads a ring of 15 ms back behind where it writes, interpolated by the polyphase weights. The table is bank 1 of the default weights of [the voice engine](#the-voice-api), or of the ROM table the caller passes. The delay starts at `base_delay` less 5 ms, plus the two samples the interpolation lags, and sweeps `variation` milliseconds wide, half to either side of where it starts, in a triangle over `period` milliseconds rounded to an even count of 5 ms frames. It shortens first.
- **Delay.** Left, right and surround each echo their input `delay` milliseconds later, with `feedback` and `output` in percent. The library kept its ring in whole frames and read the echo back 5 ms early, so the echo comes `delay` less 5 ms later, rounded up to a frame.

**Other rates.** In Liberty, an effect made for the output rate scales its line lengths by that rate over 32 kHz. The reverb's comb feedback keeps its decay time, and its low-pass keeps its pole's time constant and its gain at low frequencies. The chorus counts its period in calls, so it assumes a call every 5 ms, as frames are in both tiers.

**Dolby Pro Logic II.** With four channels, the high-quality reverb is the library's Pro Logic II version: the same chain, its third allpass at 71 samples for the fourth channel, and no crosstalk. The chorus treats the fourth channel as the others, and the delay gives it the surround's settings.

## Codecs

The ADPCM decoders live in `base`, so voices, the importer and format modules share one copy:

- the DSP-ADPCM decoder, bit-exact;
- the disc-streaming ADPCM decoder used for CD-quality music tracks.

Both are in `sonar/base/adpcm.h`, adapted from Dolphin's DSP accelerator and stream decoder. The DSP-ADPCM decoder addresses samples in nibbles, as the accelerator does, and loads each frame's header as it reaches it. Its context, the current header and the last two samples, is what a voice saves as its loop context and restores at the loop start. It leaves loop points and the accelerator's end-address cases to the voice engine.

Kits read ADPCM coefficient tables from their middleware's sound banks.

`formats/thp` decodes the console's THP video format: motion JPEG with ADPCM audio.

## Kits

| Kit | Games | Seam |
|---|---|---|
| `musyx` | PSO, plus many third-party GameCube games | MusyX's hardware layer: about 40 functions (voice start and stop, pitch, volume, ADSR, sample-rate conversion type, studio and aux routing, streams) mapped to voices and buses |
| `jaudio` | Twilight Princess and other JAudio2 games; Animal Crossing's earlier JAudio (`jaudio_NES`) | The DSP channel interface. In JAudio2: `JASDsp::TChannel` parameter blocks and about 34 functions. In Animal Crossing: the parameter blocks `dspinterface.c` writes and the microcode's frame commands; the kit renders the microcode itself (`sonar/jaudio/dsp.h`, [decisions.md](decisions.md) D42) and its frames feed a stream voice. For jaudio_NES's sequenced `Nas_*` engine, the kit lays its audio ROM out for the host at import (`sonar/jaudio/nas_rom.h`), and for JAudio1 its banks and wave sets (`sonar/jaudio/jaudio1.h`). |
| `ax` | Melee (`synth.c` and `axdriver.c`) | AX voice parameter blocks mapped to voices. A port replaces the two files that call AX. |
| Stream voice (no kit) | Middleware that mixes in software | The middleware's own software synthesis runs as decompiled, and its output feeds a streamed voice. |

Animal Crossing uses both of the last two paths. Its boot jingle is JAudio1's and plays on DSP channels, which `jaudio` renders as the light version of the microcode Dolphin calls Zelda's: AFC, PCM8 and PCM16 samples from ARAM and the oscillators, resampled, filtered by the low-pass and biquad filters, and ramped to the two buffers the frame's output is. That renderer is adapted from Dolphin's. The game takes each 80-sample frame into the block its audio interface plays, so the DSP's output reaches the mix through the interface's stream voices, unchanged by the voice engine. Its music and sounds mix on the CPU, in jaudio_NES's sequenced engine, the N64-style `Nas_*` engine, through its synthesizer (`rspsim.c`); the NES emulator's sound (`emusound.c`) does too. Those mixes run as decompiled and feed stream voices.

The `Nas_*` engine reads one audio ROM (Animal Crossing's `audiorom.img`) through tables compiled into the game: a data table of its regions (sequences, banks, waves) and a table of the entries in each. It reads sequences and sample data as the console's bytes, but copies each bank into its cache and turns the bank's offsets into pointers in place, so a host build needs the banks as host structures. `sl_jaudio_nas_rom_layout` lays the ROM out again at import, from its bytes, the engine's tables as plain entries and the limits of the caller's build (the engine's `NA_RELOCATED_BASE`, each bank cache's room, the most the banks may grow). Each bank's structures are found by the engine's own conditions, laid out once each at a multiple of 16, with every pointer an offset in the bank, and integers, tunings, loops and books converted; envelopes stay the console's bytes, since sequences hold envelopes too. It returns the host image and each table entry's new address and size, for the port to put in the game's tables at run time, and fails, naming the bank, the offset and what it found, on a ROM the engine could not read. The kit declares the host structures as the engine does (`sl_jaudio_nas_wavetable` and the rest), so a port checks them against the game's own. What the engine reads in the console's byte order (a sequence's values, envelopes) stays the port's edits ([porting-model.md](porting-model.md), Data).

JAudio1, the DSP-channel engine Animal Crossing's jingle plays on and other GameCube games share, reads its banks (IBNK) and wave sets (WSYS) in place: structures of 32-bit offsets it turns into pointers (`Bank_Test`, `Wave_Test`), and integers and floats in the console's order. `sl_jaudio_ibnk_layout` and `sl_jaudio_wsys_layout` lay one file out again for the host, from its bytes, walking it as the engine does: each structure the engine reaches, laid out once at a multiple of 16 in the console's order, every pointer the engine relocates an offset in the image for the engine's own relocation to turn into a pointer, every other pointer the console's value, and integers, floats and an oscillator's vectors converted; bytes, file names and fields nothing reads stay the console's. A caller that passes no image gets the image's size. It fails, naming the structure, its console offset and what it found, on a file the engine could not read, and on a voice (`Voice_`), whose contents are unknown. The kit declares the host structures as the engine does (`sl_jaudio_ibnk_bank` and the rest), so a port checks them against the game's own. Animal Crossing's executable holds its jingle's bank and wave set: the port's build extracts them and lays them out with the kit, and the jingle plays at boot (`port/NOTES.md`, Boot sound, in ac-decomp-sonar).

ARAM transfers become copies into host memory. Kits keep the middleware's ARAM addresses as offsets into a host buffer.

Switch games use the system audio renderer, directly or through third-party middleware. That seam is designed once a Switch target's audio code is decompiled far enough to measure it.

## Null sink

Tests and headless runs use a null sink. Audio is rendered as fast as the test drives it, with no device, and written to memory or a file. The output is deterministic for a given input sequence.
