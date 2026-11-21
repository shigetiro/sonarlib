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
    - **values:** an INT's or FLOAT's value in its slider's text, and in the details' Default fact, as `zero_label` when it is 0 and the descriptor gave one, otherwise the number and its unit. A number field shows the number alone, because a player types into it;
    - **the cost:** a **GPU cost** fact in the details, after Applies, with a dot in the band's color: Free and Saves in `--good`, Light in `--fg-2`, Moderate in `--warn`, Heavy in `--bad`. The band's word follows: "Free", "Light", "Moderate", "Heavy", "Saves GPU time". A CHOICE setting shows its current choice's cost; an INT or FLOAT shows "Up to" before its band; a BOOL shows its cost when on, with "when on" after it. A setting with no cost shows no fact;
    - **a select's list** puts each choice's dot at the list's right edge when the choice has a cost, its own or the setting's.

    The stylesheet's classes are `cost-free`, `cost-light`, `cost-moderate`, `cost-heavy` and `cost-saves`. Hidden, the overlay still does nothing.
  - **sonarlib's settings** give labels, units, zero labels and costs as the table below says. A cost comes from a measure written in a step's As built; a setting nobody has measured gets one short round in this step (Measure, below). The system menu's, audio's and input's settings cost the GPU nothing to speak of and give none.
- **Why:** a player reading "Smaa_ultra" or "2x" in the sheet sees a key, not a choice. The mock the developer chose on 2026-11-20 shows labels and a cost for each setting ([ui-1](ui-1.md), The design), because the cost is what a player trades for a look. sonarlib's switches exist for weaker hosts as much as for the look ([switchable enhancements](../roadmap.md)), and a player on one needs to know which switch matters. A band says more than a number of microseconds, which is the reference host's alone.

## sonarlib's settings

Each figure is as its step's As built wrote it, and its share is against the same scene with the setting off, in that step's build. Town is the town walk played `--live` offscreen at 2560×1369, 1000 fps, effects off unless a row says otherwise; kc/cb is a thousand GPU cycles a command buffer from timestamps.

| Setting | Labels, unit, zero | Measured | Share | Cost |
|---|---|---|---|---|
| `sonar.video.preset` | Original, Performance, Enhanced, Ultra, Custom | enhanced 485.1 and ultra 612.5 kc/cb against original's 149.6 ([17d](m6-17d.md)) | +224%, +309% | original Free, performance Saves (measured here, −33% a frame), enhanced and ultra Heavy, custom none |
| `render_scale` | "×", 0 "Window" | 1× 35.6, 3× 120.6, 5× 294.8 µs a frame ([16c](m6-16c.md)) | 3× +239% | Heavy, up to |
| `dynamic_resolution` | — | it only lowers the render scale, to hold the rate ([15b](m6-15b.md)) | — | Saves |
| `supersampling` | "×" | 2 at 1,228 fps, 4 at 338, against 4,426 ([rendering.md](../rendering.md)) | +260% at 2 | Heavy, up to |
| `antialiasing` | Off, SMAA, SMAA ultra | smaa 2,636 fps against 4,426 (rendering.md); measured here on the town walk, smaa 431.7 and smaa ultra 506.5 kc/cb against 162.9 and 161.5 | +165%, +214% | off Free, smaa and smaa ultra Heavy |
| `msaa` | Off, 2×, 4×, 8× | 4x 2,870 fps against 4,426 (rendering.md); measured here, 2× 328.6, 4× 518.2 and 8× 1,610.4 kc/cb against 162.9, 162.9 and 161.5 | +102%, +218%, +897% | off Free, the others Heavy |
| `upscale` | Bilinear, Point, Sharp bilinear, Area, Bicubic, FSR 1 | measured here at `render_scale` 2: point 140.7, sharp bilinear 141.3, area 239.6, bicubic 213.6, FSR 1 277.6 kc/cb against bilinear's 147.7 | −5%, −4%, +62%, +45%, +88% | bilinear, point and sharp bilinear Free; area, bicubic and FSR 1 Moderate |
| `sharpen` | Off, RCAS | measured here: rcas 269.6 kc/cb against 161.5 | +67% | off Free, RCAS Moderate |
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
| `widescreen` | — | measured here: off 148.8 and 152.6 kc/cb against on's 161.5 and 162.9 | on +8.5%, +6.7% | Free |
| `ui_scale` | "%" | the game's HUD | — | none |
| `pacing` | Vsync, Mailbox, Immediate, Limiter | a frame's time barely moves with the rate (175.6 µs at 60 fps, 166.4 at 1000, 16c); the GPU's time grows with frames a second, not a frame's | — | none |
| `frame_limit` | " Hz", 0 "Display" | as pacing | — | none |
| `interpolation` | — | measured here: off presents 62 frames a second against on's 998 at the limiter's 1000, so what it changes is how many frames the GPU draws, as `pacing` | — | none |
| `sonar.audio.volume`, `sonar.input.rumble` | "%", 0 "Muted" and "Off" | — | — | none |
| `sonar.system.language`, `sound_mode` | their names' labels: English, German, French, Spanish, Italian, Dutch, Japanese; Mono, Stereo, Surround | — | — | none |

`pacing`, `frame_limit`, `interpolation` and `mode` give no cost: what they change is how many frames the GPU draws, which the frame's share can't say. The system menu's other settings, `clock_offset`, `progressive_scan` and `component_cable`, give none either.

- **Files:**
  - **the API:** `include/sonar/settings.h`: `sl_setting_cost`, `SL_SETTINGS_MAX_LABEL`, the five fields and the four getters;
  - **the settings:** `src/core/runtime/settings.hpp` and `settings.cpp`: the slot's copies, the checks and the getters; `settings_api.cpp`: the C functions;
  - **the overlay:** `src/core/ui/settings_page.cpp`: labels, values and the cost fact; `src/core/ui/rml/overlay.rcss`: the cost's dot and its classes;
  - **sonarlib's settings:** `src/core/runtime/window.cpp` (the video and display settings), `src/core/audio/audio_api.cpp` and `src/core/input/input_api.cpp` (volume and rumble);
  - **the docs:** [platform.md](../platform.md)'s Settings, for the presentation, and [roadmap.md](../roadmap.md)'s row.
- **Tests:**
  - `tests/unit/core/settings_test.cpp`: a descriptor with each field registers and the getters give it back; a zeroed one gives NULL labels, "" units and `SL_SETTING_COST_UNKNOWN`; each refusal above, and that a refused descriptor leaves nothing registered; the caller's arrays freed after registration change nothing; the getters before `sl_init` and for an invalid handle;
  - `tests/unit/core/ui_test.cpp`: the overlay shows a choice's label in a segmented control and a select, a value with its unit and a zero's label, the GPU cost fact with its band's class and word for each type, and no fact for a setting without a cost;
  - `tests/unit/core/window_test.cpp`: sonarlib's settings carry the labels, units and costs of the table;
  - the overlay's shot (`tests/gpu/window_test.cpp`'s local case of ui-1) looked at by eye with the cost fact and the labels.
- **Measure:** hidden, the overlay costs what it did, by the headless replay's instructions a tick (`perf/d16t/headless.sh`) against ui-1's, within its spread. The settings' new rounds, one each, the town walk against the same build with the setting at off or its default, by GPU timestamps (`perf/gputs`): `smaa_ultra`, `msaa` 2x and 8x, each `upscale` filter at `render_scale` 2 against bilinear, `sharpen` rcas, `interpolation`, `widescreen`, and the preset `performance`. Each goes into this step's As built with its band.
- **Done when:** the tests and the gate pass, sonarlib's settings show their labels and costs in the shot, the hidden measure is in its spread, and every cost the table says is measured here has its figure in As built.
- **As built** (2026-11-21, the reference host, on its balanced profile, loads of 5 to 13 from other sessions' work):
  - **The costs,** measured as Measure says, ui-1's `ac_port` (ui-2 changes no drawing), the town walk played `--live` offscreen at 2560×1369 with the limiter at 1000, 15 s of GPU timestamps a round. The table above carries each figure and band. Two rounds of the defaults, 161.5 and 162.9 kc/cb, each case against its own round's:
    - **round one:** smaa ultra 506.5 (+214%), msaa 2× 324.5 (+101%), msaa 8× 1,610.4 (+897%, 931 fps), rcas 269.6 (+67%), widescreen off 148.8 (on +8.5%); at `render_scale` 2, bilinear 147.7 and point 140.7, sharp bilinear 141.3, area 239.6, bicubic 213.6, FSR 1 277.6;
    - **round two,** for the cases near a band's edge and the two the spec took from rendering.md: smaa 431.7 (+165%), msaa 2× 328.6 (+102%), msaa 4× 518.2 (+218%), widescreen off 152.6 (on +6.7%);
    - **the preset performance:** 40.4 kc/cb but 2,783 command buffers a second against 1,061, so a frame's: 115.6 kc against the defaults' 171.7, −33%, Saves;
    - **interpolation off:** 62 frames a second against 998, each presented once. What it changes is how many frames the GPU draws, which a frame's share can't say, so it gives no cost, as `pacing`.
  - **Departures from the table as specified:** `src/core/os/time.cpp` is unchanged, the system menu's labels coming from their names. smaa and msaa 4× are Heavy, not Moderate. The spec took them from rendering.md's frames a second on an older scene, where a share of the frame's time counts the CPU's too; the town walk's GPU timestamps, in the same build as their off, put both over the frame's time again. The preset performance's cost was measured, not assumed. Volume's zero shows "Muted" and rumble's "Off". The system menu's, `mode`'s and `pacing`'s choices give no labels: their names capitalized are the table's labels.
  - **Departures from the overlay as specified:** a number field shows its number alone, without the unit or the zero's label, because a player types into it. A select's list shows a dot for every choice with a cost, its own or the setting's, floated to the list's right edge so the dots line up; first built after the label, they were ragged in the shot.
  - **Hidden.** The walk replayed without a window to tick 3700, three rounds interleaved: ui-1's 9,201.9, 9,203.2 and 9,205.2 million instructions, this one's 9,202.1, 9,201.7 and 9,201.5, within the spread, the frame's hash 9033dfd5c21cd4b1 and the sound's b8e66e8b6c94a340 the same.
  - **By eye.** Pictures of Picture at 2560×1369 from `gpu_window`'s virtual window, by a case kept out of the tree: each choice's label in its segmented control and select ("SMAA ultra", "4×", "Sharp bilinear", "FSR 1"), "Window" for `render_scale` 0, "87%" and "1×", the GPU cost fact ("Free" for the preset original, "Up to heavy" for the render scale), and the scaling filter's open list with green dots on bilinear, point and sharp bilinear and amber on area, bicubic and FSR 1.
  - **The tests.** `core_settings`: "a setting's presentation registers and comes back" and "registration refuses a presentation that does not fit"; `core_ui`: "a setting's labels, unit, zero's label and GPU cost show in its row and its details"; `core_window`: "sonarlib's settings carry the table's labels, units and costs"; `c_headers.c` compiles the fields and getters as C.
  - **The gates.** dev 105 of 105, ci-clang 105 of 105, gpu 120 of 120 and asan-gpu 120 of 120, lavapipe's cases left out on this host. dev again after the list's dots moved, 105 of 105. Animal Crossing's port, unchanged, builds against this sonarlib and its 32 tests pass, the seam audit's skipped count still 475. `ac_port_texture_pack` first ran beside the others at two at a time and its lavapipe window run crashed after 454 s, in code with no symbol (lavapipe's compiled shaders); alone, as lavapipe's runs are meant to be, it passed in 808 s.
