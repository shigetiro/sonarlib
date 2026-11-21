# The overlay's step ui-2: a setting's presentation

A step of the overlay's work. Its row is in the table of steps in [roadmap.md](../roadmap.md#the-overlay-on-rmlui). It builds on [ui-1](ui-1.md)'s sheet.

- **Does:** a setting's descriptor gives the overlay how to show it: its choices' labels, a unit after its value, a label for its 0, and what it costs the GPU. The overlay shows each one, and sonarlib's own settings give all four where they have them. A descriptor that gives none shows as in ui-1.
  - **The descriptor.** Five fields appended to `sl_setting_desc` (`include/sonar/settings.h`). A caller-filled struct grows only at its end (D50), and a zeroed field keeps ui-1's look:
    - `const char* const* choice_labels`: a CHOICE setting's `choice_count` labels as shown, any text of 1 to `SL_SETTINGS_MAX_LABEL` (63) bytes, such as "SMAA" for `smaa` and "4×" for `4x`. NULL shows each name as ui-1 does, with its first letter in capitals and `_` as a space. The names stay the keys of `settings.toml` and of the API, so a label can change without breaking a saved file;
    - `sl_setting_cost gpu_cost`: what the setting costs the GPU: a BOOL's when on, an INT's or FLOAT's at the top of its range, a CHOICE's at its heaviest choice;
    - `const sl_setting_cost* choice_costs`: a CHOICE setting's `choice_count` costs, one for each choice. NULL gives every choice `gpu_cost`;
    - `const char* unit`: an INT's or FLOAT's text after each value, used as given: "%" for "50%", " Hz" for "60 Hz", "×" for "2×";
    - `const char* zero_label`: an INT's or FLOAT's text for 0 in place of the number, such as "Window" for `render_scale` 0, for a range that holds 0.
  - **The cost,** a new enum, `sl_setting_cost`, in bands of the measured share of a frame's GPU time on the scene against the same scene with the setting off:
    - `SL_SETTING_COST_UNKNOWN` (0): not given. The overlay shows no cost;
    - `SL_SETTING_COST_FREE`: under 10%. One build's rounds move by about that much ([17a](m6-17a.md)'s packs off at 155.6 and 168.3 kc/cb, 8% apart), so it is what one round can't tell from nothing;
    - `SL_SETTING_COST_LIGHT`: 10% to 30%;
    - `SL_SETTING_COST_MODERATE`: 30% to 100%;
    - `SL_SETTING_COST_HEAVY`: 100% and over, so the frame's GPU time at least doubles;
    - `SL_SETTING_COST_SAVES`: it lowers the GPU's time.

    The bands are a share, not a time, so they hold on a host slower or faster than the one measured. They aren't a prediction for every GPU: lavapipe, a CPU rasterizer, triples a frame's time for 16× anisotropy, which the NVIDIA host measures as free (17b). sonarlib's costs are the reference host's (an RTX 3090, the town walk at 2560×1369 offscreen, as [17d](m6-17d.md) measures), and a port's are its own.
  - **Registration** refuses a descriptor whose presentation is wrong, with `SL_ERROR_INVALID_ARGUMENT` and the reason in the log, as for its other fields:
    - `gpu_cost` or a choice's cost out of the enum's range;
    - `choice_labels` or `choice_costs` on a setting that isn't a CHOICE;
    - a choice label that is NULL, empty or over 63 bytes;
    - `unit` or `zero_label` on a setting that isn't an INT or FLOAT, either over 63 bytes, and `zero_label` on a range without 0.

    The library copies every text and cost at registration, as it does the label and the help, so the caller's arrays needn't outlive the call.
  - **The getters,** new functions, because `sl_setting_info` is filled by the library and doesn't grow (D50). Any thread, as the others:
    - `const char* sl_settings_choice_label(sl_setting, uint32_t index)`: a CHOICE setting's label, valid until `sl_shutdown`; NULL when its descriptor gave none, for any other setting and an index out of range;
    - `sl_setting_cost sl_settings_get_cost(sl_setting, uint32_t index)`: a CHOICE setting's index-th choice's cost when its descriptor gave `choice_costs` and the index is in range, otherwise `gpu_cost`. `SL_SETTING_COST_UNKNOWN` for an invalid handle;
    - `const char* sl_settings_get_unit(sl_setting)` and `sl_settings_get_zero_label(sl_setting)`: "" when the descriptor gave none, NULL for an invalid handle.
  - **The overlay** shows them:
    - **labels** in a segmented control's buttons, a select's button and its list, and the details' Default fact. Whether a choice's names fit a segmented control is decided by its labels;
    - **values:** an INT's or FLOAT's value in its slider's text, in the details' Default fact and in a number field's text when it hasn't the focus, as `zero_label` when it is 0 and the descriptor gave one, otherwise the number and its unit;
    - **the cost:** a **GPU cost** fact in the details, after Applies, with a dot in the band's color: Free and Saves in `--good`, Light in `--fg-2`, Moderate in `--warn`, Heavy in `--bad`. The band's word follows: "Free", "Light", "Moderate", "Heavy", "Saves GPU time". A CHOICE setting shows its current choice's cost; an INT or FLOAT shows "Up to" before its band; a BOOL shows its cost when on, with "when on" after it. A setting with no cost shows no fact;
    - **a select's list** puts each choice's dot after its label when its descriptor gave `choice_costs`.

    The stylesheet's classes are `cost-free`, `cost-light`, `cost-moderate`, `cost-heavy` and `cost-saves`. Hidden, the overlay still does nothing.
  - **sonarlib's settings** give labels, units, zero labels and costs as the table below says. A cost comes from a measure written in a step's As built; a setting nobody has measured gets one short round in this step (Measure, below). The system menu's, audio's and input's settings cost the GPU nothing to speak of and give none.
- **Why:** a player reading "Smaa_ultra" or "2x" in the sheet sees a key, not a choice. The mock the developer chose on 2026-11-20 shows labels and a cost for each setting ([ui-1](ui-1.md), The design), because the cost is what a player trades for a look. sonarlib's switches exist for weaker hosts as much as for the look ([switchable enhancements](../roadmap.md)), and a player on one needs to know which switch matters. A band says more than a number of microseconds, which is the reference host's alone.

## sonarlib's settings

Each figure is as its step's As built wrote it, and its share is against the same scene with the setting off, in that step's build. Town is the town walk played `--live` offscreen at 2560×1369, 1000 fps, effects off unless a row says otherwise; kc/cb is a thousand GPU cycles a command buffer from timestamps.

| Setting | Labels, unit, zero | Measured | Share | Cost |
|---|---|---|---|---|
| `sonar.video.preset` | Original, Performance, Enhanced, Ultra, Custom | enhanced 485.1 and ultra 612.5 kc/cb against original's 149.6 ([17d](m6-17d.md)) | +224%, +309% | original Free, performance measured here, enhanced and ultra Heavy, custom none |
| `render_scale` | "×", 0 "Window" | 1× 35.6, 3× 120.6, 5× 294.8 µs a frame ([16c](m6-16c.md)) | 3× +239% | Heavy, up to |
| `dynamic_resolution` | — | it only lowers the render scale, to hold the rate ([15b](m6-15b.md)) | — | Saves |
| `supersampling` | "×" | 2 at 1,228 fps, 4 at 338, against 4,426 ([rendering.md](../rendering.md)) | +260% at 2 | Heavy, up to |
| `antialiasing` | Off, SMAA, SMAA ultra | smaa 2,636 fps against 4,426 (rendering.md) | +68% | off Free, smaa Moderate, smaa ultra measured here |
| `msaa` | Off, 2×, 4×, 8× | 4x 2,870 fps against 4,426 (rendering.md) | +54% | off Free, 4× Moderate, 2× and 8× measured here |
| `upscale` | Bilinear, Point, Sharp bilinear, Area, Bicubic, FSR 1 | not measured: one pass over the window (rendering.md) | — | each measured here |
| `sharpen` | Off, RCAS | not measured alone ([16j](m6-16j.md)'s strong end only) | — | off Free, RCAS measured here |
| `sharpness` | "%" | none of its own: a constant in RCAS's pass (rendering.md) | — | Free |
| `texture_packs` | — | 160.8 kc/cb against 159.9–164.6 ([17b](m6-17b.md)) | about −1% | Free |
| `mipmaps` | — | 160.9 against 159.9–164.6 (17b); with a pack's levels 161.6 against 159.7 ([17c](m6-17c.md)) | +1.4% | Free |
| `anisotropy` | Off, 2×, 4×, 8×, 16× | 16x 159.9 kc/cb against 159.9–164.6; Nsight's engine-active 46.4% against 43.0% (17b) | +8% | every choice Free, the lower ones bounded by 16×'s |
| `lod_bias` | — (hundredths of a level) | −50 at 158.2 against 159.9–164.6 (17b) | about −2% | Free, up to |
| `bloom` | Off, Faint, Subtle, Strong | faint 365.8 kc/cb against 155.3 ([17e](m6-17e.md)); subtle 362.6, strong 363.9 against 149.6 (17d) | +136% to +143% | off Free, the others Heavy |
| `ambient_occlusion` | — | 468.1 kc/cb against 155.3 (17e) | +201% | Heavy |
| `pixel_lighting` | — | 289.3 kc/cb against 192.4 ([17i](m6-17i.md)) | +50% | Moderate |
| `made_normals` | — | 197.3 against 192.4 (17i) | +2.5% | Free |
| `added_lights` | — | 382.1 against 192.4 (17i), its receivers lit per pixel too | +99% | Moderate |
| `specialized_shaders` | — | off 923 fps against on's 4,426 (rendering.md) | on saves 79% | Saves |
| `exact_materials` | — | 184.4 kc/cb against 152.9 ([16p](m6-16p.md)) | +21% | Light |
| `mode` | Windowed, Borderless, Exclusive | — | — | none |
| `widescreen` | — | not measured on the GPU ([12c](m6-12c.md)) | — | measured here |
| `ui_scale` | "%" | the game's HUD | — | none |
| `pacing` | Vsync, Mailbox, Immediate, Limiter | a frame's time barely moves with the rate (175.6 µs at 60 fps, 166.4 at 1000, 16c); the GPU's time grows with frames a second, not a frame's | — | none |
| `frame_limit` | " Hz", 0 "Display" | as pacing | — | none |
| `interpolation` | — | off only, no on to pair it with (16j) | — | measured here |
| `sonar.audio.volume`, `sonar.input.rumble` | "%" | — | — | none |
| `sonar.system.language`, `sound_mode` | their names' labels: English, German, French, Spanish, Italian, Dutch, Japanese; Mono, Stereo, Surround | — | — | none |

`pacing`, `frame_limit` and `mode` give no cost: what they change is how many frames the GPU draws, which the frame's share can't say. The system menu's other settings, `clock_offset`, `progressive_scan` and `component_cable`, give none either.

- **Files:**
  - **the API:** `include/sonar/settings.h`: `sl_setting_cost`, `SL_SETTINGS_MAX_LABEL`, the five fields and the four getters;
  - **the settings:** `src/core/runtime/settings.hpp` and `settings.cpp`: the slot's copies, the checks and the getters; `settings_api.cpp`: the C functions;
  - **the overlay:** `src/core/ui/settings_page.cpp`: labels, values and the cost fact; `src/core/ui/rml/overlay.rcss`: the cost's dot and its classes;
  - **sonarlib's settings:** `src/core/platform/window.cpp` (the video and display settings), `src/core/os/time.cpp` (the system menu's), and `src/core/audio/audio_api.cpp` and `src/core/input/input_api.cpp` (volume and rumble);
  - **the docs:** [platform.md](../platform.md)'s Settings, for the presentation, and [roadmap.md](../roadmap.md)'s row.
- **Tests:**
  - `tests/unit/core/settings_test.cpp`: a descriptor with each field registers and the getters give it back; a zeroed one gives NULL labels, "" units and `SL_SETTING_COST_UNKNOWN`; each refusal above, and that a refused descriptor leaves nothing registered; the caller's arrays freed after registration change nothing; the getters before `sl_init` and for an invalid handle;
  - `tests/unit/core/ui_test.cpp`: the overlay shows a choice's label in a segmented control and a select, a value with its unit and a zero's label, the GPU cost fact with its band's class and word for each type, and no fact for a setting without a cost;
  - `tests/unit/core/window_test.cpp`: sonarlib's settings carry the labels, units and costs of the table;
  - the overlay's shot (`tests/gpu/window_test.cpp`'s local case of ui-1) looked at by eye with the cost fact and the labels.
- **Measure:** hidden, the overlay costs what it did, by the headless replay's instructions a tick (`perf/d16t/headless.sh`) against ui-1's, within its spread. The settings' new rounds, one each, the town walk against the same build with the setting at off or its default, by GPU timestamps (`perf/gputs`): `smaa_ultra`, `msaa` 2x and 8x, each `upscale` filter at `render_scale` 2 against bilinear, `sharpen` rcas, `interpolation`, `widescreen`, and the preset `performance`. Each goes into this step's As built with its band.
- **Done when:** the tests and the gate pass, sonarlib's settings show their labels and costs in the shot, the hidden measure is in its spread, and every cost the table says is measured here has its figure in As built.
