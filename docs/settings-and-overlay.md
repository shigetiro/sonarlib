# Settings and the overlay

Settings are typed values under dotted keys, declared in `sonar/settings.h`. The library's modules, the kits and the
port register theirs in one store, which a TOML file keeps between runs. The overlay in `sonar/ui.h` is the in-game
sheet that shows them, with pages for saves and statistics and pages the port adds. This page covers both: how to
register and read a setting, when a change takes effect, the settings file and command-line overrides, and how a
port opens, extends and styles the overlay.

## Keys

A key is two or more segments of ASCII letters, digits, `_` and `-`, joined by dots and shorter than
`SL_SETTINGS_KEY_SIZE` (128) bytes. Its first segment is its namespace:

| Namespace | Holds |
|---|---|
| `sonar.` | the library's settings: video, audio, input, the console's system settings, the overlay |
| `port.` | the game's own settings |
| `kit.` | the kits' options |
| `mod.` | kept for mods, which are not built |

A key is a leaf: once `port.camera.speed` exists, neither `port.camera` nor `port.camera.speed.x` may.

## Registering a setting

```c
static const char* const difficulty_names[] = {"easy", "normal", "hard"};

sl_setting_desc desc = {SL_SIZE(sl_setting_desc)};
desc.key = "port.difficulty";
desc.type = SL_SETTING_CHOICE;
desc.apply = SL_SETTING_APPLY_TICK;
desc.label = "Difficulty";
desc.help = "How hard the enemies hit.";
desc.default_int = 1; /* normal */
desc.choices = difficulty_names;
desc.choice_count = 3;

sl_setting difficulty;
if (sl_settings_register(&desc, &difficulty) != SL_OK)
    return 1;
```

`sl_settings_register` copies the descriptor and returns a handle that stays valid until `sl_shutdown`; settings are
never unregistered. It adopts a value the settings file or a command-line override already holds for the key. A value
that does not fit the setting is logged, and the default stays. `sl_settings_find` gives a registered setting's handle
by its key, and `sl_settings_count` and `sl_settings_at` list them all.

| Type | Value | Default and range |
|---|---|---|
| `SL_SETTING_BOOL` | 0 or 1 | `default_int` |
| `SL_SETTING_INT` | a signed 64-bit integer | `default_int`, `min_int` to `max_int`; 0 and 0 is unbounded |
| `SL_SETTING_FLOAT` | a double, never NaN | `default_float`, `min_float` to `max_float`; 0 and 0 is unbounded |
| `SL_SETTING_STRING` | UTF-8 text | `default_string`, `NULL` for empty |
| `SL_SETTING_CHOICE` | one of up to `SL_SETTINGS_MAX_CHOICES` (64) names, read as its index | `default_int`, the default's index |

The rest of the descriptor is for the overlay: `label` and `help`, `choice_labels` for a choice, `unit` (such as
`%` or ` Hz`) and `zero_label` for a number, and `gpu_cost` and `choice_costs`, the setting's cost to the GPU as a
share of the frame's GPU time. A label, unit or zero label is at most `SL_SETTINGS_LABEL_MAX_LEN` (63) bytes.

### When a change takes effect

Each setting has an apply mode. Until a change applies, the getters return the value in effect.

| Apply mode | A change takes effect | For |
|---|---|---|
| `SL_SETTING_APPLY_NOW` | at once | volume, rumble, anything the game does not simulate |
| `SL_SETTING_APPLY_TICK` | at the next tick boundary; while the runtime is stopped it waits | anything that changes the simulation, so a replay gives the same ticks |
| `SL_SETTING_APPLY_FRAME` | at the next `sl_window_frame_begin`, with every other frame setting in one transaction | changes that rebuild GPU resources, such as the render scale |

Recordings hold each change to a tick setting at the boundary where it took effect. The overlay marks tick settings,
and shows a pending change's target value until it applies.

## Reading and changing values

```c
const uint32_t level = sl_settings_get_choice(difficulty);
sl_settings_set_choice(difficulty, 2); /* hard, from the next tick */
```

| Call | Does |
|---|---|
| `sl_settings_get_bool`, `_int`, `_float`, `_choice` | the value in effect, for a setting of that type |
| `sl_settings_get_string` | copies a string's value in effect into a buffer |
| `sl_settings_set_bool`, `_int`, `_float`, `_choice`, `_string` | stores a new value, which replaces an override and is saved |
| `sl_settings_set_text` | parses text as the setting's type, as a TOML value or bare text, and stores it |
| `sl_settings_reset` | forgets the stored value and any override, so the default applies |
| `sl_settings_get_info` | the descriptor, the target value, and whether a change is pending, overridden or unavailable |

A setting's target is its override if it has one, else its stored value, else its default. Getters and setters may
be called from any thread. Registering, loading and saving are for the main thread.

### Watches

`sl_settings_add_watch` adds a function that runs after each change to any setting's value in effect, with the
setting's handle. It runs on the thread that applied the change, outside the settings lock, so it may call the
getters and setters. Up to `SL_SETTINGS_MAX_WATCHES` (16) watches run at once, and `sl_settings_remove_watch` removes
one.

```c
static void on_setting(void* user, sl_setting setting) {
    (void)user;
    if (setting.id == difficulty.id)
        port_apply_difficulty(sl_settings_get_choice(setting));
}

sl_settings_add_watch(on_setting, NULL);
```

### Hidden, transient and unavailable settings

`SL_SETTING_HIDDEN` keeps a setting out of the overlay. `SL_SETTING_TRANSIENT` keeps it out of the settings file, for
a value that should last only a session.

A module that cannot honor a setting on this system, such as the renderer on a GPU without a feature an effect needs,
calls `sl_settings_set_available` with 0 and a one-line note of at most `SL_SETTINGS_NOTE_MAX_LEN` (255) bytes. The
value stays stored and saved, so a settings file shared with another computer loses nothing. The overlay shows the
row disabled, with the note, or "Not available on this system" without one. Marking runs no watches.

One choice of a `CHOICE` setting can be marked so while the setting is not: `sl_settings_set_choice_available` with 0
and a note of what is done instead, read back by `sl_settings_get_choice_note`. The choice stays selectable, and
chosen it is stored, saved and returned like any other; the overlay dims it in its list, tags its row "not
available" while it is the one chosen, and shows the note. The renderer marks `sonar.video.shadows`'s `rays` so
while there is no scene of rays ([Settings the GPU cannot honor](video-settings.md#settings-the-gpu-cannot-honor)).

### Replays

While input replays a recording, a replay layer sits over the tick settings. A tick setting's value is the one the
recording gives, or its default where the recording names none. The player's own changes are stored and wait, and the
overlay shows them pending. When the replay ends, the layer goes, and the player's values apply at the next boundary.
[Windows and input](windows-and-input.md#recording-and-replay) covers recordings.

## The settings file

The settings file is TOML. The library never reads or writes it on its own, and the overlay does not save it: the
port loads it at startup and saves it when it chooses to, such as when the overlay closes or the program ends.

```c
sl_settings_error error;
const sl_result loaded = sl_settings_load_file(NULL, &error);
if (loaded == SL_ERROR_INVALID_ARGUMENT && error.line)
    SL_WARN("port", "settings.toml:%u:%u: %s", error.line, error.column, error.message);
/* SL_ERROR_NOT_FOUND is a first run: every setting keeps its default. */

/* ... register settings, bind the library's, run the game ... */

sl_settings_save_file(NULL);
```

`NULL` is `SL_SETTINGS_DEFAULT_PATH`, `config:settings.toml`, a path in the library's file system. The file system
must be running (`sl_fs_init`), and its `config:` mount is the config directory:

| Host | `config:` |
|---|---|
| Linux | `$XDG_CONFIG_HOME`, then the organization's and the app's directory names from `sl_fs_desc` |
| Windows, macOS | the same directory as `user:`, the data directory |

[Files and saves](files-and-saves.md) covers the file system and the user directories. A port may pass any other
path, and `sl_settings_load_text` and `sl_settings_save_text` work on a document in memory.

Loading replaces every stored value with the file's, and the values take effect at once whatever their apply modes,
since loading is for startup. A file that is not valid TOML, or that uses a TOML feature the subset lacks, changes
nothing; `sl_settings_error` gives the line, the column and the reason. A value that does not fit its setting, and a
key that is not a valid key, is logged and skipped. A file over `SL_SETTINGS_MAX_FILE_SIZE` (4 MiB) is refused.
Saving replaces the file atomically.

A saved file looks like this:

```ini
# sonarlib settings. Removing a line restores that setting's default.

[port]
difficulty = "hard"

[sonar.audio]
volume = 80

[sonar.system]
language = "german"

[sonar.video]
frame_limit = 144
mode = "borderless"
pacing = "limiter"
widescreen = true
```

Each table is written once, its keys in order by name, and a choice is written by its name. Only stored values are
written, so a new default in a later release reaches every player who never changed that
setting. A value the player set is kept even when it equals the default. Transient settings are never written. Keys
the file holds that no code has registered, such as one a later version reads, are kept and written back as they
were; registering such a key later adopts its value.

The subset reads comments, `[table]` headers and `key = value` lines whose values are booleans, integers (decimal,
`0x`, `0o` and `0b`), floats and single-line strings, basic or literal. Arrays, inline tables, multi-line strings and
dates are reported as unsupported with their line. A quoted key segment is read when its contents are a bare key.

## Command-line overrides

An override sets a setting for this session only: it is never saved, and a player's change replaces it. The library
does not read the command line; the port passes each assignment it finds:

```c
for (int i = 1; i + 1 < argc; ++i)
    if (strcmp(argv[i], "--set") == 0)
        sl_settings_override(argv[++i]); /* "sonar.video.vsync=false" */
```

`sl_settings_override` takes `key=value`, the value read as `sl_settings_set_text` reads it. An override for a key
no code has registered yet is kept and checked when the key is registered, so a port may pass overrides before it
registers its settings. `sl_settings_is_overridden` says whether one is in effect.

## The library's settings

The library's modules register their settings when the port binds them. Each bind function is for the main thread,
after `sl_init`, and best called after the settings file is loaded.

| Function | Registers |
|---|---|
| `sl_window_settings_bind` | `sonar.video.*`, the window, the picture and the enhancements; see [Video settings](video-settings.md) |
| `sl_audio_settings_bind` | `sonar.audio.volume`, 0 to 100, default 100, applied at once |
| `sl_input_settings_bind` | `sonar.input.rumble`, 0 to 100, default 100, applied at once |
| `sl_os_settings_bind` | `sonar.system.*`, the console's own settings as the game reads them |
| `sl_net_settings_bind` | `sonar.net.hosts`, the addresses a game's server names go to, applied at once; see [Networking](networking.md#sending-a-games-names-elsewhere) |
| `sl_ui_init` | `sonar.ui.effects`, `sonar.ui.hud` and `sonar.ui.toasts`; see [The overlay's own settings](#the-overlays-own-settings) |

The console's system settings take effect at the next tick boundary, since games read them as part of the
simulation. Call `sl_os_settings_bind` after loading the file and before the game boots.

| Key | Type |
|---|---|
| `sonar.system.language` | choice: `english`, `german`, `french`, `spanish`, `italian`, `dutch`, `japanese` |
| `sonar.system.sound_mode` | choice: `mono`, `stereo`, `surround` |
| `sonar.system.progressive_scan` | bool |
| `sonar.system.component_cable` | bool, default on |
| `sonar.system.pal60` | bool |
| `sonar.system.clock_offset` | int, hidden: the clock offset the game set |

## The overlay

The overlay is a sheet over the game for settings, saves and statistics, laid out by RmlUi. A build with
`SONAR_WITH_UI=OFF` has no overlay and no `sl_ui_*` functions. Every overlay function is for the main thread.

```c
sl_ui_desc ui_desc = {SL_SIZE(sl_ui_desc)};
if (sl_ui_init(&ui_desc) != SL_OK)
    return 1;
```

The overlay starts hidden. F1 toggles it, or the key `toggle_key` names (a USB HID usage, `SL_INPUT_KEY_*`).
With `SL_UI_NO_TOGGLE_KEY`, no key toggles it, and the port calls `sl_ui_show`, `sl_ui_hide` or `sl_ui_toggle`
itself, from its own menu or input hook. The overlay does not pause the game: a port that wants a pause calls
`sl_clock_pause` and `sl_clock_resume`. `sl_ui_shutdown` stops it, and so does `sl_shutdown`.

### Drawing it each frame

The port calls `sl_ui_frame` once per presented frame, after `sl_render_present` and before `sl_window_present`;
[the main loop](windows-and-input.md#the-main-loop) shows where. The GPU sink draws the overlay over the game's frame
at the window's own resolution. A window that presents through its software surface shows no overlay. While the
overlay is hidden, a frame builds nothing and allocates nothing.

| `sl_ui_frame_desc` field | Default | Meaning |
|---|---|---|
| `delta_seconds` | 1/60 | the time since the last frame, for the overlay's motion |
| `width`, `height` | the window's size | the viewport, in the screen coordinates mouse positions use |
| `framebuffer_scale` | the window's pixel density | pixels per viewport unit |
| `window` | none | the window the overlay is drawn over, whose frames the statistics page shows |

### Input

On the window system the overlay gets its input from `sl_window_pump` with no work by the port; [How events are
routed](windows-and-input.md#how-events-are-routed) gives the rules. While the overlay is shown it takes every
keyboard and gamepad event and the mouse over its sheet, and the game sees none of them, nor do recordings. Hidden, it
takes only its toggle key.

| Action | Keyboard | Gamepad |
|---|---|---|
| move between rows | arrow keys | D-pad |
| change or press a row | Return | South |
| previous or next page | Q, E | shoulders |
| back | Escape | East |

A port with a platform layer of its own passes each event to `sl_ui_handle_event` before the game, and gives the game
only those it returns zero for, except releases, which always reach the game. `sl_ui_wants_input` says which devices
the overlay takes as of the last frame: `SL_UI_WANTS_KEYBOARD`, `SL_UI_WANTS_MOUSE` and `SL_UI_WANTS_GAMEPAD`.

### sonarlib's pages

The overlay shows one page at a time, chosen from the rail at its left. sonarlib adds eight:

| Page | Shows |
|---|---|
| Picture | quality, edges and scaling, textures, light, distance, materials |
| Display | the window, timing, the overlay's own settings |
| Audio and input | sound, controllers |
| Console | the console's system menu settings |
| Other | every other visible `sonar.` setting, grouped by its key's second part |
| Saves | the save store the port names: export, import and remove |
| Statistics | presented frames with the present rate and the game's own, renderer counters, snaps and heaps |
| Classes | the frame's draws by the class each was given |

The first four are left off the rail while none of their settings is registered. A setting marked
`SL_SETTING_HIDDEN` is never shown. Every change goes through the settings API, so it takes effect by the setting's
apply mode. Undo sets back every setting changed since the overlay opened, and Reset page sets the page's settings to
their defaults.

### Port pages

A declarative page lists setting keys, section headers and lines of text, and gets a control for each setting by its
type:

```c
static const sl_ui_item game_items[] = {
    {SL_UI_ITEM_SECTION, "Play"},
    {SL_UI_ITEM_SETTING, "port.difficulty"},
    {SL_UI_ITEM_TEXT, "A new difficulty applies from the next frame of the game."},
};

sl_ui_page_desc page = {SL_SIZE(sl_ui_page_desc)};
page.title = "Game";
page.lede = "The game's own settings.";
page.items = game_items;
page.item_count = 3;
sl_ui_page game_page;
sl_ui_add_page(&page, &game_page);
```

The page is added after the existing ones, and everything it is given is copied. A setting may be registered after its
page is added; until then its row shows nothing. A title is at most 63 bytes, a page lists at most
`SL_UI_MAX_PAGE_ITEMS` (256) items, and at most `SL_UI_MAX_PAGES` (32) pages exist, sonarlib's eight included.

| Call | Does |
|---|---|
| `sl_ui_find_page` | finds a page by its title, sonarlib's among them |
| `sl_ui_select_page` | shows a page from the next frame |
| `sl_ui_set_page_hidden` | takes any page off the rail, sonarlib's too, or puts it back |
| `sl_ui_remove_page` | removes a page the port added |

### Setting rules

A rule changes how the overlay shows one setting. `SL_UI_SETTING_HIDDEN` shows no row for it, and
`SL_UI_SETTING_LOCKED` shows a marked row whose control changes nothing, with a note:

```c
const sl_ui_setting_rule rule = {"sonar.video.widescreen", SL_UI_SETTING_LOCKED, "This game draws 4:3 only."};
sl_ui_set_setting_rule(&rule);
```

A rule is the overlay's alone: the settings API, the settings file, overrides and replays still change the setting.
A rule may name a key not registered yet, flags of 0 remove it, and at most `SL_UI_MAX_SETTING_RULES` (256) keys
have one. A locked rule without a note shows "Set by this port".

### Opening it from a game menu

`sl_ui_open` shows the overlay on a chosen page, for a game menu's "Options" entry. With `SL_UI_OPEN_COMPACT` it shows
the compact sheet: only the pages listed, in that order, without the rail, until the overlay is hidden.

```c
const sl_ui_page pages[] = {sl_ui_find_page("Picture"), sl_ui_find_page("Audio and input"), game_page};
sl_ui_open_desc open = {SL_SIZE(sl_ui_open_desc)};
open.flags = SL_UI_OPEN_COMPACT;
open.pages = pages;
open.page_count = 3;
sl_ui_open(&open);
```

With no list, the compact sheet lists the port's own pages. Without the flag, `sl_ui_open` shows the full sheet on
`page`.

### Markup pages

A markup page is written by the port each frame it shows, for content a list of settings cannot hold: tables, its own
buttons, toggles and text fields.

```c
static void write_tools(void* user, sl_ui_writer* w) {
    const port_state* state = user;
    sl_ui_write_section(w, "Tools");
    sl_ui_write_toggle(w, "free-camera", "Free camera", state->free_camera);
    sl_ui_write_button(w, "reload", "Reload textures", NULL);
    sl_ui_write_section_close(w);
}

static void act_tools(void* user, const char* id, const char* value) {
    port_state* state = user;
    if (strcmp(id, "free-camera") == 0)
        state->free_camera = value[0] == '1';
    else if (strcmp(id, "reload") == 0)
        state->reload_requested = 1;
}

sl_ui_markup_page_desc tools = {SL_SIZE(sl_ui_markup_page_desc)};
tools.title = "Tools";
tools.write = write_tools;
tools.act = act_tools;
tools.user = &port_state_instance;
sl_ui_add_markup_page(&tools, NULL);
```

`write` runs only while the page is the one shown, once a frame. `act` runs when a button is pressed or a toggle
changed, with the toggle's new value as `"1"` or `"0"`, and `field` when a text field loses the focus or the player
presses Return. All three run on the main thread, inside `sl_ui_frame` or `sl_ui_handle_event`, so a port hands what
they change to game code as it hands over any main-thread input.

| Writer call | Writes |
|---|---|
| `sl_ui_write_open`, `sl_ui_write_close` | a container element: `div`, `p`, `h1` to `h3`, `span`, `em`, `b`, or a table's `table`, `thead`, `tbody`, `tr`, `th` and `td` |
| `sl_ui_write_leaf` | an element whose content is the text written after it |
| `sl_ui_write_text`, `sl_ui_write_markup` | escaped text, or RML as it is, into the current leaf |
| `sl_ui_write_section`, `sl_ui_write_section_close` | a section in the sheet's look, with a header |
| `sl_ui_write_setting` | a setting's row, as on a declarative page |
| `sl_ui_write_button`, `sl_ui_write_toggle`, `sl_ui_write_field` | the page's own controls, each with an id |

Ids are letters, digits, `-` and `_`, at most 40 bytes and unique in the page; each element's id is written with a
`port-` prefix, for the port's stylesheet. A button's value is at most 63 bytes and a field's text at most 255. A page
written wrong, such as one with an unknown tag or a control without an id, shows "This page could not be drawn", and its
first fault is logged once.

### Theme and stylesheet

The overlay's look comes from theme tokens and stylesheets. `sl_ui_set_theme_token` sets one token by name; `NULL`
gives sonarlib's value back.

```c
sl_ui_set_theme_token("accent", "#3fa34d");
sl_ui_set_theme_token("radius", "6dp");
```

| Tokens | Value |
|---|---|
| `accent`, `accent-ink`, `accent-soft`, `sheet`, `raise`, `raise-2`, `line`, `fg`, `fg-2`, `fg-3`, `warn`, `warn-soft`, `good`, `bad`, `well` | colors, as `#rgb`, `#rrggbb` or `#rrggbbaa` |
| `radius`, `radius-box`, `radius-nav`, `radius-mark` | lengths, as a number and `dp` |

`accent-soft` and `warn-soft` follow `accent` and `warn`, and the smaller radii follow `radius`, until they are set
themselves.

`sl_ui_set_stylesheet` adds the port's RCSS, at most `SL_UI_STYLESHEET_MAX_LEN` (65536) bytes, after sonarlib's
stylesheet and the tokens, so the port's rule wins a tie. It is parsed in the call, and a sheet with a fault is
refused. The ids and classes a port's sheet may name are listed in `sonar/ui.h`, besides what its markup pages write.
Anything else may change between versions.

### Fonts

The overlay's built-in text font has Latin script only. A game whose save names or port pages use another script adds
a font that has it, as a fallback:

```c
sl_ui_font_desc font = {SL_SIZE(sl_ui_font_desc)};
font.data = cjk_font_bytes;
font.size = cjk_font_size;
font.flags = SL_UI_FONT_FALLBACK;
sl_ui_add_font(&font);
```

The bytes are a TrueType or OpenType file, copied. Without `SL_UI_FONT_FALLBACK`, a face is for the port's stylesheet
and markup pages to name by its `family`.

### The saves page

`sl_ui_set_save_store` names the save store the Saves page lists. The player exports and imports saves through the
file system, to a path the player types: `user:` followed by the save's name and `.slsave`, unless changed. The port
keeps the store open until it clears it with the zero handle or stops the overlay. [Files and
saves](files-and-saves.md) covers save stores.

### The overlay's own settings

`sl_ui_init` registers three settings, which the Display page shows. Each takes effect at the next frame.

| Key | Label | Default | Effect |
|---|---|---|---|
| `sonar.ui.effects` | Overlay effects | on | blur behind the sheet, shadows, gradients and motion; off draws it flat, which costs the GPU less |
| `sonar.ui.hud` | Performance HUD | off | the presented and the game's own frame rates, the frame's and the GPU's time and the picture's size in a corner while the overlay is closed |
| `sonar.ui.toasts` | Notices | on | a brief note at the bottom of the screen saying what a change did |
