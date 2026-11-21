# The overlay's step ui-1: RmlUi in place of Dear ImGui

A step of the overlay's work. Its row is in the table of steps in [roadmap.md](../roadmap.md#the-overlay-on-rmlui), and why it comes first is in that section.

- **Does:** the overlay (`sonar/ui.h`, [platform.md](../platform.md), Settings) is drawn by RmlUi instead of Dear ImGui, in the look the developer chose on 2026-11-20 (The design, below), and Dear ImGui leaves the build. Every page the overlay has keeps what it does; the C API keeps every declaration but `sl_ui_add_custom_page`, which goes with ImGui. Settings still apply as they change, and the overlay adds Undo. Hidden, the overlay does nothing and costs nothing, as now.
  - **The document.** One RmlUi context, made at `sl_ui_init` and destroyed at `sl_ui_shutdown`, holds one document, the overlay's sheet, loaded from markup and a stylesheet built into the library (`src/core/ui/rml/overlay.rml` and `overlay.rcss`). Nothing is read from files: RmlUi's file interface fails every open, and fonts are loaded from memory.
  - **The sheet.** A panel centered in the window, 1180 dp wide at most and 92% of the window's width at least as narrow as that, 86% of the window's height, in three columns and a footer:
    - **the rail,** 220 dp: the pages, each an icon and a title, in three groups: **Game** (sonarlib's settings pages), the port's (headed by `sl_init_desc.app_name`, its declarative pages and Saves), and **Developer** (Statistics and Classes). A page with settings changed since the overlay opened shows their count beside its title;
    - **the page,** its title and one line of what it holds, then its sections, each a heading and its rows;
    - **the details,** 280 dp: the focused setting's label, its key in the mono face, its help, when a change applies ("Now", "At the next frame" or "At the next tick, recorded in replays"), and its default;
    - **the footer:** **Undo changes**, **Reset page**, the status ("No changes" or "*n* settings changed since the overlay opened") and the keys' hints for the focused device: "↑↓ Move · ←→ Change · Q E Pages · F1 Close" for keyboard and mouse, and the gamepad's buttons by their positions for a gamepad, as the last event's device decides.
  - **A setting's row:** its label; a dot in the accent color while its value differs from its value when the overlay opened; **SIM** after the label for `SL_SETTING_APPLY_TICK`, and its target with "pending" while a change waits for its tick; and its control at the right, by its type:
    - **bool:** a switch, 44 × 26 dp;
    - **choice:** a segmented control when it has at most 4 choices and their names fit the row, otherwise a select whose list opens over the page; each choice shown by its name with its first letter in capitals and `_` as a space;
    - **int and float with a range:** a slider and its value in the mono face; without a range, a number field;
    - **string:** a text field. A change is set when the field loses focus or Return is pressed; Escape in the field restores it.

    `SL_SETTING_HIDDEN` settings never show. A key a page names and nothing has registered shows nothing until it is registered, as now.
  - **sonarlib's settings pages,** in the Game group, by a layout in core (`src/core/ui/layout.cpp`) that names the keys and their sections; their order is the layout's, not registration's:
    - **Picture:** Quality (`sonar.video.preset`, `render_scale`, `dynamic_resolution`, `supersampling`), Edges and scaling (`antialiasing`, `msaa`, `upscale`, `sharpen`, `sharpness`), Textures (`texture_packs`, `mipmaps`, `anisotropy`, `lod_bias`), Light (`bloom`, `ambient_occlusion`, `pixel_lighting`, `made_normals`, `added_lights`), Materials (`specialized_shaders`, `exact_materials`);
    - **Display:** Window (`mode`, `widescreen`, `ui_scale`), Timing (`pacing`, `frame_limit`, `interpolation`);
    - **Audio and input:** Sound (`sonar.audio.volume`), Controllers (`sonar.input.rumble`);
    - **Console:** System menu (`sonar.system.language`, `sound_mode`, `progressive_scan`, `component_cable`, `clock_offset`);
    - **Other:** every other visible `sonar.*` setting, in a section per the key's second part in order of registration. The page shows only while it has one.

    A page of the layout whose settings are all unregistered or hidden does not show; nor does a section.
  - **The port's pages:** each declarative page as now: its sections, its lines of text and its settings, `sonar.*`, `port.*`, `kit.*` or any other, each a row as above.
  - **Saves,** the save manager, as now: the store's saves in a list, each its name, the port and build that wrote it, its play time, when it was saved, its mods and its picture's size, and a save that did not load with why; export to a path, import from a path as a name, and remove, each after a confirmation in the page; the list refreshed each time the page opens. The paths and the name are text fields.
  - **Statistics,** as now: tiles for the presented frames' rate and time and the renderer's counters, the frame records' times as a line graph drawn by an element of the overlay's own (`<sl-graph>`, its points in core's geometry), the snaps by cause, and the heaps.
  - **Classes,** as now: each class's count of draws with a switch that hides it, the counts of draws without a shape and of textures without a name, the rules loaded with their bad lines and **Reload**, and the frame's draws in a table of 64 rows at a time, with **Previous** and **Next** and "rows *a*–*b* of *n*": the source is asked for those 64 rows alone. Each row's first texture's name has **Copy**. The overlay wants the scene's classes only while the page shows, as now.
  - **Undo and Reset.** When the overlay opens it keeps each visible setting's value. **Undo changes** sets every setting whose value differs from it back to it, through the settings API, so each applies when its mode says; **Reset page** sets each setting of the page shown to its default by `sl_settings_reset`. Neither saves anything: saving `settings.toml` stays the port's, as now.
  - **Input,** by the rules of `sl_ui_handle_event` as now: shown, the overlay takes every keyboard and gamepad event and the mouse's over the sheet; hidden, its toggle key alone; every release passes; the game gets centered axes when the overlay starts taking the gamepad.
    - **Keyboard:** ↑ and ↓ or Tab and Shift+Tab move the focus between the rows and the footer's buttons, in the page's order; ← and → change the focused control by one step (a choice, a slider's step of a hundredth of its range or 1 for an int, a switch); Return and Space switch a switch and open a select; Q and E show the page above and below in the rail; Escape closes an open select or confirmation, else hides the overlay. A text field with the focus takes every key but Escape, Tab and the toggle key.
    - **Mouse:** click, drag on a slider, the wheel scrolls the page or the list under the pointer.
    - **Gamepad:** the D-pad and the left stick move and change as the arrows do, South as Return, East as Escape, the shoulders as Q and E, and North as **Undo changes**.
    - **Text:** text events go to the focused text field; the clipboard is the system's where there is one, else the overlay's own, as now.
  - **Scale.** The sheet is laid out in dp, and a dp is `framebuffer_scale` pixels times the window's height over 1080, rounded to a quarter and at least 0.75: 1.25 in a 1369-pixel-high window. `sonar.video.ui_scale` is the game's HUD's, not the overlay's.
  - **Fonts,** built into the library: Figtree's Regular, Medium, SemiBold and Bold for the text, JetBrains Mono's Regular for keys and values, and an icon face of the Lucide icons the sheet draws (Files, below). RmlUi renders them by FreeType, its glyphs in textures that grow as new ones are needed.
  - **The output.** The render interface (`src/core/ui/rml_render.cpp`) flattens what RmlUi draws into the overlay's draw data (`ui/draw.hpp`), which the GPU renderer draws as now:
    - **geometry:** RmlUi compiles a mesh once; each frame a mesh is drawn, its vertices are copied with the draw's translation added, and each draw is a command with its indices, the 16-bit index of a mesh of at most 65,536 vertices. A mesh with more is not drawn, and the overlay logs it once;
    - **the scissor** becomes each command's clip, the whole viewport when it is off;
    - **textures:** RmlUi's generated textures (its glyphs) and none from files, each a `UiTexture`, with its generation on each change; a texture RmlUi releases is destroyed in the renderer;
    - **colors:** RmlUi's, premultiplied by alpha, and textures premultiplied as RmlUi makes them. `UiDrawData`'s colors become premultiplied, and the GPU renderer blends with `ONE` and `ONE_MINUS_SRC_ALPHA`;
    - **what is left for ui-4:** RmlUi's clip masks, transforms, layers, filters and shaders. The render interface answers that it has none of them, so RmlUi draws a box's background and borders but not a `box-shadow`, a `filter`, `backdrop-filter`, a gradient or `transform`, and clips to rectangles only; the stylesheet uses none of them. The theme's translucent sheet is a flat color with its alpha.
  - **Memory.** Hidden, a frame calls nothing in RmlUi and allocates nothing, by `sl_mem` or the C++ runtime, as now. Shown, RmlUi allocates through the C++ runtime's `operator new` as it lays out and as text changes, which `sl_mem` does not see; the overlay's own buffers grow through `sl_mem` and keep their size. The rule that the library allocates nothing per presented frame ([architecture.md](../architecture.md), Memory) holds while the overlay is hidden, and the overlay shown is its one exception (D52).
- **Why:** ImGui is a tool for a developer's windows. Its widgets, fonts and spacing look it, and the developer asked for an overlay much cleaner, modern and prettier, not only for settings, that ports can make their own (2026-11-20). RmlUi lays out HTML and CSS of its own (RML and RCSS), so the look lives in a stylesheet a port can change later (ui-3) and the pages in markup, not in code that draws each widget each frame. Its render interface is a few calls that fit the overlay's draw data, so the GPU renderer and the window's present stay as they are. It is under MIT, and builds with FreeType alone.
- **The design.** The developer chose it from a mock of the sheet on 2026-11-20 (<https://claude.ai/artifact/9AxTjxCWidd6Rf29y3ZTWL>): its tokens are the stylesheet's, as variables on `overlay.rcss`'s `body`, RCSS's root:
  - `--accent` #9d8cff, `--accent-ink` #120f24, `--sheet` rgba(17, 16, 28, 0.86) (0.72 in the mock, over its blur, which ui-4 adds), `--raise` rgba(255, 255, 255, 0.045), `--raise-2` 0.08, `--line` 0.08, `--fg` #ecebf5, `--fg-2` #a9a7bd, `--fg-3` #6f6d85, `--warn` #f2b860, `--good` #6fd49a, `--bad` #f2707a, `--radius` 18 dp;
  - from the mock, not in this step: a setting's GPU cost and its choices' labels (ui-2), a port's locks, theme and the compact sheet (ui-3), the blur behind the sheet and its shadows (ui-4), and the HUD, toasts and saves' pictures (ui-5).
- **Files:**
  - **third_party:**
    - `third_party/fonts/figtree`: Figtree's `fonts/ttf/Figtree-Regular.ttf`, `-Medium`, `-SemiBold` and `-Bold`, and `OFL.txt`, unmodified from its official repository's tag v2.0.3;
    - `third_party/fonts/jetbrains-mono`: `JetBrainsMono-Regular.ttf` and `OFL.txt`, unmodified from its official release v2.304;
    - `third_party/fonts/lucide`: `lucide-sonar.ttf`, the glyphs of the icons `layout.cpp` and the markup name from the official release 1.70.0's `lucide-font/lucide.ttf`, kept at their code points, and `LICENSE`; `tools/fonts/lucide_subset.py` makes it from the release's zip, checked by its SHA-256 (456d114d4cf5702349ae4471818e5b2705eeb304ef67591c93076328c48c123c), with fontTools' subsetter, and checks it is the file kept. The full face is 986 KB, the icons' a few;
  - **cmake:**
    - `cmake/SonarRmlUi.cmake` in place of `SonarImgui.cmake`: RmlUi 6.3, fetched by its tag's archive, pinned by SHA-256 (d977298bb6147610e5984d5db85ddf284020d655a8713913f6982074f1dbdede), `FETCHCONTENT_SOURCE_DIR_RMLUI` naming a local copy, `SONAR_FETCH_RMLUI` on by default. It builds the private static target `sonar_rmlui` from RmlUi's `Source/Core` and its FreeType font engine, without its CMake project, its samples, backends, plugins or Lua, without sonarlib's warning flags, with `-ffp-contract=off`, as ImGui was;
    - FreeType, the system's when CMake finds it, else fetched at 2.15.0 from its official site, pinned by SHA-256 (`SONAR_FETCH_FREETYPE`, on by default), built with its optional zlib, PNG, HarfBuzz, Brotli and bzip2 off and linked statically, and the package finding it as this build did, as SDL3 is;
    - `cmake/scripts/embed.cmake`: each font and the markup and stylesheet into a generated source of byte arrays;
    - `CMakeLists.txt`: `SONAR_WITH_UI` on RmlUi, `SONAR_FETCH_RMLUI` and `SONAR_FETCH_FREETYPE` in place of `SONAR_FETCH_IMGUI`; `cmake/SonarInstall.cmake`: `sonar_rmlui` exported without headers, ImGui's headers no longer installed, and the fonts' licenses installed in `share/doc/sonarlib/fonts`;
  - **the API:** `include/sonar/ui.h`'s comments, for the pages, the design and the memory; `include/sonar/ui_imgui.hpp` removed;
  - **core:**
    - `src/core/ui/overlay.cpp` and `.hpp`: the context, its document, the pages, input, Undo and the frame, ImGui's state gone;
    - `src/core/ui/rml_system.cpp` and `rml_render.cpp`, `.hpp`: RmlUi's system interface (time, log, clipboard, the file interface that opens nothing) and render interface;
    - `src/core/ui/layout.cpp` and `.hpp`: sonarlib's settings pages, their sections and keys, and the pages' icons;
    - `src/core/ui/settings_page.cpp`, `stats_page.cpp`, `classes_page.cpp`, `saves_page.cpp` and `pages.hpp`: each page as markup and the code that fills and reads it;
    - `src/core/ui/graph.cpp`: `<sl-graph>`;
    - `src/core/ui/rml/overlay.rml` and `overlay.rcss`;
    - `src/core/ui/draw.hpp`: premultiplied colors;
    - `src/core/render/ui_renderer.cpp`: the blend;
    - `src/imgui/` removed;
    - `src/core/CMakeLists.txt`: the module's sources and `sonar_rmlui`;
  - **tests:** below; `tests/package/ui_page.cpp` and its lines in `tests/package/CMakeLists.txt` removed.
- **Leaves out:**
  - **Custom pages.** A port draws no page itself until ui-3's pages of markup and C callbacks. No port has one: Animal Crossing's, Twilight Princess's and Project OSP's ports have only declarative pages, or none.
  - **What the mock shows beyond the pages here** (above, the design): ui-2 to ui-5.
  - **Text other than Latin.** The built-in faces cover Latin scripts, and none covers CJK; a glyph a face lacks is drawn as nothing. A save's or port's name in another script waits for a face that has it.
  - **Animations and transitions.** RmlUi's transitions need no render feature, but the stylesheet has none until ui-4 sets the sheet's motion together.
  - **The mouse's cursor shape.** The system's arrow, as now.
- **Proof:**
  - **Unit tests,** in `tests/unit/core/ui_test.cpp`, headless: RmlUi with no GPU, the draw data taken by a recording renderer, the elements found by their ids through `ui/ui.hpp`'s test hook `ui_find_element` (its box in viewport units, its text), and clicked, typed and keyed by synthetic events. Kept, with their cases rewritten from ImGui's items to the elements:
    - "the overlay reports its lifecycle errors";
    - "the toggle key shows and hides the overlay, which then takes input";
    - "the toggle key can be another key or none";
    - "a declarative page changes settings by clicks and keys": a switch, a segmented choice, a select, a slider dragged and stepped, a number field and a text field, each by mouse and by keys, and a key registered after its page;
    - "settings that change the simulation are marked, and their changes wait for a tick": SIM and pending;
    - "the statistics page reads its source";
    - "the Classes page lists a frame's draws and counts, its Hide switch sets the mask, and Reload loads the rules";
    - "the Classes page wants classes only while it shows";
    - "the Classes page's table asks its source only for the 64 rows shown": rows 1–64, then Next 65–128, of 5000;
    - "the Classes page's Copy button puts a draw's texture name on the overlay's clipboard";
    - "the save manager lists and removes saves in a memory store", with export and import through a writable host mount of a temporary folder;
    - "the overlay hands its renderer draw data while shown and nothing while hidden";
    - "the default renderer attaches to each overlay that starts, unless the port attached its own";
    - "ui.h is valid C".

    New:
    - "sonarlib's settings pages follow the layout": the Picture page's sections and rows in the layout's order whatever the order of registration; a layout page with no registered key absent; an unknown `sonar.foo.bar` on Other under "Foo"; a hidden setting absent;
    - "Undo sets every changed setting back, and Reset page sets the page's to their defaults": three settings changed on two pages, the rail's counts and the status line; Undo, then each value as when the overlay opened and a tick setting pending back; Reset page on one page leaves the other's;
    - "the overlay is driven by keyboard and gamepad": ↑↓ and Tab move in the page's order, ←→ change, Q and E change pages, Escape closes a select then the overlay; the D-pad, South, East, the shoulders and North likewise; the hints follow the last device, and stay its own when the overlay shows again;
    - "the render interface flattens RmlUi's draws": a mesh drawn twice with two translations is two commands over one copy each of its vertices moved; the scissor on and off as the clip; a texture generated, changed and released as an update with generation 1, then 2, then a destroy; the colors premultiplied; a mesh of 65,537 vertices not drawn and logged once;
    - "the overlay reads no files": the file system's open count unchanged across `sl_ui_init`, every page shown and `sl_ui_shutdown`; the fonts loaded;
    - "the layout's scale follows the window's height": 720 → 0.75, 1080 → 1, 1369 → 1.25, 2160 → 2, times a `framebuffer_scale` of 2;
    - "a hidden frame does nothing": a thousand hidden frames allocate nothing through `sl_mem` or `operator new` (the test executable replaces the global `operator new` to count), and RmlUi's context is neither updated nor rendered (its update count by a test hook).

    Removed: "a custom page draws with ImGui" and "a frame allocates nothing once each page has shown", whose shown half is no longer the rule.
  - **GPU tests,** in `tests/gpu/ui_renderer_test.cpp`: "the overlay's renderer draws its geometry over a target", its colors premultiplied, with a half-alpha quad over a known color read back as the blend gives; "the overlay's renderer grows its buffers for larger frames", as now. In `tests/gpu/window_test.cpp`, "gpu window: the overlay draws over a virtual window" as now, through RmlUi.
  - **The package test:** builds and links against the installed package without ImGui, and `find_package(sonarlib)` finds FreeType as the build did.
  - **Unchanged:** every other unit, GPU and scene test, every golden and port golden byte for byte, and every frame, state and sound hash and replay line. Animal Crossing's port builds and passes its tests with its page as it is.
  - **By eye:** a picture of each page of the sheet at 2560 × 1369 over the title's demo, from `ac_port` through SDL's offscreen driver, beside the mock's, for the developer.
  - **The measure,** leading the done mark, this step's build against the one before it, each its own binary, one round unless within the spread:
    - **hidden:** the town walk replayed without a window to tick 3700, its instructions within 0.1% and its hashes the same; the walk played `--live` offscreen at 2560 × 1369 at 120 fps, every thread's share of a core not higher;
    - **shown, reported:** the same walk at 120 fps with the overlay shown on the Picture page and on Statistics: the main thread's time and instructions for `sl_ui_frame` a frame, by perf, the GPU's time for the overlay's draw by timestamps, and RmlUi's allocations a frame;
    - **the size, reported:** `libsonar_core.a` and `ac_port`'s binary, against the build before.
- **Docs that change, in the step's commit:** [architecture.md](../architecture.md): the source tree (`src/imgui/` gone), the `ui` module, the dependencies (RmlUi, FreeType and the fonts, in place of ImGui), the licenses (RmlUi MIT, FreeType's FTL, the fonts' OFL 1.1 and Lucide's ISC) and the package; [platform.md](../platform.md), Settings: the pages, the custom page gone, Undo and the input; `include/sonar/ui.h`'s comments; [validation.md](../validation.md), the allocation budget's exception.
