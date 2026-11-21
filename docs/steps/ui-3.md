# The overlay's step ui-3: a port's control of the overlay

A step of the overlay's work. Its row is in the table of steps in [roadmap.md](../roadmap.md#the-overlay-on-rmlui). It builds on [ui-1](ui-1.md)'s sheet and [ui-2](ui-2.md)'s presentation, and is the last of the overlay's steps that adds API before 1.0's review.

- **Does:** a port decides what its overlay shows and how it looks, through C alone. No RmlUi type crosses the API (D52), every struct a port fills grows only at its end and the library adds getters rather than growing a struct it fills (D50). Each call below is for the main thread, needs `sl_ui_init` (`SL_ERROR_NOT_INITIALIZED` otherwise), copies what it is given and is forgotten at `sl_ui_shutdown`, as pages are. Hidden, the overlay still does nothing and allocates nothing: a call allocates when it is made, and a change to the look is taken at the next frame shown.
  - **Pages shown.** `sl_result sl_ui_set_page_hidden(sl_ui_page page, int hidden)` takes any page off the rail, sonarlib's or the port's, and puts it back. A hidden page shows nowhere: `sl_ui_select_page` and `sl_ui_open` refuse it with `SL_ERROR_INVALID_ARGUMENT`. When the page shown is hidden, the next page on the rail shows. `SL_ERROR_INVALID_ARGUMENT` for an invalid handle.
  - **Settings shown and locked,** a rule a key at a time, because sonarlib registers its own settings and the port can't mark them hidden in a descriptor:
    ```c
    #define SL_UI_SETTING_HIDDEN 0x1u /* the overlay shows no row for it */
    #define SL_UI_SETTING_LOCKED 0x2u /* a row, marked, whose control changes nothing */
    typedef struct sl_ui_setting_rule {
        const char* key;   /* required: a setting's key, registered or not yet */
        uint32_t flags;    /* SL_UI_SETTING_*; 0 removes the key's rule */
        const char* note;  /* LOCKED: why, shown in its details; NULL: "Set by this port" */
    } sl_ui_setting_rule;
    SL_API sl_result sl_ui_set_setting_rule(const sl_ui_setting_rule* rule);
    ```
    - **A rule is the overlay's alone.** The settings API, `settings.toml`, the command line and replays change the setting as before. A port that locks a setting sets the value it keeps itself, with `sl_settings_set_*`. A setting another one changes, as `sonar.video.preset` changes its eleven, still changes: a port that locks one of the preset's settings hides or locks the preset too.
    - **Hidden** is the overlay's `SL_SETTING_HIDDEN`: no row on any page, sonarlib's layout, Other or the port's, and a layout page whose settings are all hidden leaves the rail, as one with none registered does.
    - **Locked** shows the row with the class `locked` and a tag "SET BY PORT", as the mock shows it. Its control changes nothing by the mouse, keys or the gamepad, its select's list doesn't open and its field takes no text, but it takes the focus, so its details show, with a **Port** fact after the others: the rule's note. Undo and Reset page leave it as it is.
    - The key is at most `SL_SETTINGS_MAX_KEY` − 1 bytes and the note `SL_UI_MAX_NOTE` − 1 (255). `SL_ERROR_INVALID_ARGUMENT` for a NULL rule, an empty or long key or note, an unknown flag, and HIDDEN with LOCKED; `SL_ERROR_BUSY` past `SL_UI_MAX_SETTING_RULES` (256) keys.
  - **The theme's tokens.** `sl_result sl_ui_set_theme_token(const char* name, const char* value)` sets one of the stylesheet's variables on `body`, by its name without the dashes; a NULL value gives back sonarlib's. The tokens, each a color (`#rgb`, `#rrggbb` or `#rrggbbaa`) or a length (a number and `dp`):
    - colors: `accent`, `accent-ink` (text on the accent), `accent-soft`, `sheet`, `raise`, `raise-2`, `line`, `fg`, `fg-2`, `fg-3`, `warn`, `warn-soft`, `good`, `bad`, `well`;
    - lengths: `radius`, `radius-box`, `radius-nav`, `radius-mark`.

    `accent-soft` and `warn-soft` follow `accent` and `warn` at sonarlib's alpha (16% and 14%) until the port sets them itself, and the three smaller radii follow `radius` in sonarlib's proportions (0.7, 0.55 and 0.45) likewise. `SL_ERROR_INVALID_ARGUMENT` for an unknown name or a value not of its kind. Only these characters reach the stylesheet, so a value can't change anything but its token.
  - **The port's stylesheet.** `sl_result sl_ui_set_stylesheet(const char* rcss)`: RCSS that follows sonarlib's stylesheet and the tokens, so a rule of the port's wins a tie; NULL or "" clears it. At most `SL_UI_MAX_STYLESHEET` (65,536) bytes. The overlay parses it in the call: a sheet RmlUi reports an error in is refused with `SL_ERROR_INVALID_ARGUMENT`, RmlUi's message in the log, and the port's sheet before it kept. RCSS can't reach outside the overlay's document: RmlUi reads no file for it (`@import` and images by path are refused as ui-1's files are), and the overlay has no scripts.
    - **What a port's sheet may name** is kept from release to release once 1.0 holds the API (D50), and listed in platform.md: the ids `sheet`, `rail`, `brand`, `brand-mark`, `brand-name`, `page`, `page-title`, `page-lede`, `page-body`, `details`, `foot`; the classes `compact` (on `#sheet`), `nav`, `current`, `navlabel`, `section`, `rows`, `row`, `focus`, `locked`, `tag`, `btn`, `toggle`, `seg`, `sel`, `slider`, `field`, `cost-*`; and the ids and classes a markup page writes. Anything else is sonarlib's to change.
  - **Opening the sheet.** `sl_ui_show` opens the sheet as ui-1 does. A game's own menu opens it with
    ```c
    #define SL_UI_OPEN_COMPACT 0x1u /* the compact sheet: the pages listed, without the rail */
    typedef struct sl_ui_open_desc {
        sl_ui_page page;          /* the page shown first; zero: the first listed, or the page shown last */
        uint32_t flags;           /* SL_UI_OPEN_* */
        const sl_ui_page* pages;  /* COMPACT: the pages, in this order; NULL: the port's own, in the rail's order */
        uint32_t page_count;      /* at most SL_UI_MAX_PAGES */
    } sl_ui_open_desc;
    SL_API sl_result sl_ui_open(const sl_ui_open_desc* desc);
    ```
    NULL opens it as `sl_ui_show` does. The compact sheet is the mock's: narrower and shorter, with the page and its details and no rail, `#sheet` carrying the class `compact`. Q and E and the shoulders move between its pages alone, and the hints show them only when it has more than one. It lasts until the overlay is hidden, so F1 next opens the whole sheet. The port's own pages are those it added (declarative or markup); Saves is sonarlib's, and a port lists it by `sl_ui_find_page("Saves")`. Open while shown, it changes what shows and keeps what Undo sets back. `SL_ERROR_INVALID_ARGUMENT` for an unknown flag, a list with an invalid or hidden page, pages without COMPACT, a first page not in the list, and a compact sheet with no page; `sl_ui_select_page` refuses a page the compact sheet doesn't list. The port reads `sl_ui_is_visible` to know when the player closed it, to give its menu back the input.
  - **Markup pages.** A page the port writes itself each frame it shows, with C callbacks for what its controls do:
    ```c
    typedef struct sl_ui_writer sl_ui_writer; /* the frame's page; valid during write alone */
    typedef struct sl_ui_markup_page_desc {
        const char* title; /* required, at most SL_UI_MAX_TITLE - 1 bytes */
        const char* lede;  /* the line under the title; NULL: none */
        void (*write)(void* user, sl_ui_writer* writer);                /* required */
        void (*act)(void* user, const char* id, const char* value);    /* a button or toggle the page wrote */
        void (*field)(void* user, const char* id, const char* text);   /* a field's text, given */
        void* user;
    } sl_ui_markup_page_desc;
    SL_API sl_result sl_ui_add_markup_page(const sl_ui_markup_page_desc* desc, sl_ui_page* out);
    ```
    - **The writer** builds the page's body in ui-1's markup (`src/core/ui/pages.hpp`), so a page the port writes keeps its elements from frame to frame as sonarlib's do and RmlUi parses only what changed:
      - `sl_ui_write_open(w, tag, id, cls)`, `sl_ui_write_close(w)`: a container; `sl_ui_write_leaf(w, tag, id, cls)`: an element whose content is what is written up to the next element. The tags are those the stylesheet displays: `div`, `p`, `h1` to `h3`, `span`, `em`, `b`, `table`, `tr`, `td`, `th`, `thead`, `tbody`;
      - `sl_ui_write_text(w, text)`, escaped, and `sl_ui_write_markup(w, rml)`, as it is, into the current leaf;
      - `sl_ui_write_section(w, title)` and `sl_ui_write_section_end(w)`: a section in the sheet's look, its header and box of rows;
      - `sl_ui_write_setting(w, key)`: the setting's row, as on a declarative page, with its rules and presentation; nothing while it isn't registered;
      - `sl_ui_write_button(w, id, label, value)`, `sl_ui_write_toggle(w, id, label, on)`, `sl_ui_write_field(w, id, label, text)`: a row of the page's own, a stop the keys and gamepad move to as to a setting's.
    - **Ids** are the port's, letters, digits, `-` and `_`, at most 40 bytes, unique in the page; the overlay writes each as `port-<id>`, so a port's sheet names `#port-<id>`, and gives the callbacks the port's. A value is at most 63 bytes, and a field's text 255.
    - **The callbacks:** `act` gets a button's id and value when it is clicked, or Return or South is pressed on it, and a toggle's id with "1" or "0", the value asked for, the toggle showing what the next write says. `field` gets a field's id and text when it loses the focus or Return is pressed. They are called from `sl_ui_frame` and `sl_ui_handle_event`, on the main thread; inside them, and inside `write`, the calls that add or remove pages return `SL_ERROR_BUSY`, and the rest apply from the next frame.
    - **A page written wrong** (a tag not listed, a bad or repeated id, a close with nothing open, too deep, more than ui-1's buffers hold) shows one line, "This page could not be drawn", and the first fault goes to the log once, until the page writes without one. Markup given with `sl_ui_write_markup` is the port's, as it is: `data-act` and `data-field` are the overlay's, and markup carrying them does nothing a port can rely on.
    - `write` is called only while the overlay shows and the page is the one shown, once a frame. A markup page sits in the rail's port group, after the declarative pages added before it; Reset page resets its settings' rows and nothing of the port's own. `sl_ui_remove_page` removes it. `SL_ERROR_INVALID_ARGUMENT` for a NULL desc or `write` and a bad title; `SL_ERROR_BUSY` when `SL_UI_MAX_PAGES` exist.
  - **A declarative page's lede.** `sl_ui_page_desc` gains `const char* lede` at its end, the line under its title; zeroed, none, as now.
- **Why:** the developer asked on 2026-11-20 for each port to make the overlay its own: which pages and settings show, which a player may change, its theme, and opening it from the game's own menus, F1 staying the default on a PC ([roadmap.md](../roadmap.md#the-overlay-on-rmlui)). The mock they chose shows each: three ports' themes from the same tokens, a lock "SET BY PORT", and the sheet opened from a game's pause menu with the port's pages alone. Tokens are the theme a port gives in a few lines and sonarlib can keep across releases; the stylesheet is for the rest, at the cost of naming the sheet's ids. Rules by key, not flags in a descriptor, because the settings a port most wants to lock or hide are sonarlib's own (`exact_materials` kept off, the Console page's system menu on a port that sets it). A markup page is the custom page ui-1 removed with ImGui, in the sheet's own look, writing through the same markup sonarlib's pages do, so it costs a frame what one of them does.
- **Not in this step:** a port's fonts and icons (the rail shows a port page's icon as now), effects in a port's sheet (ui-4, as for sonarlib's), the HUD and toasts (ui-5), and any change to a port: Animal Crossing's adds its page as now, and Project OSP's, Twilight Princess's and Animal Crossing's own use of these comes with their ports' work.
- **Files:**
  - **the API:** `include/sonar/ui.h`: the functions, structs, flags and limits above, appended;
  - **the overlay:** `src/core/ui/overlay.hpp` and `overlay.cpp`: hidden pages, the compact sheet, the rules, the theme's sheet, markup pages and their callbacks; `src/core/ui/settings_page.cpp`: a locked row, its tag and its Port fact; `src/core/ui/markup_page.cpp`, new: the writer; `src/core/ui/ui_api.cpp`: the C functions; `src/core/ui/rml/overlay.rcss`: `compact`, `locked` and `tag.locked`;
  - **the docs:** [platform.md](../platform.md)'s Settings, for a port's control and the names a port's sheet may use, and [roadmap.md](../roadmap.md)'s row.
- **Tests:**
  - `tests/unit/core/ui_test.cpp`:
    - a hidden page leaves the rail and is refused by select and open, and the page shown moves on; shown again, it comes back in its place;
    - a hidden rule removes a setting's row from Picture, Other and a port's page, registered before the rule or after, and a layout page whose settings are all hidden leaves the rail; removing the rule brings them back;
    - a locked rule's row has `locked`, its tag and the note in its details; a click, ←, →, Return, a drag, a select's list and a field change nothing; Undo and Reset page leave it; the settings API still changes it;
    - each refusal of a rule, a token, a stylesheet, an open and a markup page, and the calls before `sl_ui_init` and after `sl_ui_shutdown`;
    - a token changes the element it colors, by the element's computed property; `accent-soft` and the smaller radii follow theirs until set; NULL gives sonarlib's back;
    - a port's stylesheet changes an element's property and wins over sonarlib's; one RmlUi can't parse is refused and the one before kept; `@import` reads no file;
    - the compact sheet: `compact` on `#sheet`, no rail, Q and E through its pages alone and the hints' Pages only with two, the first page by `page`, the port's own by NULL, select refusing a page not listed, and the whole sheet after hide and show;
    - a markup page: sections, text, a setting's row, a button, a toggle and a field; ids as `port-<id>`; `act` and `field` called by the mouse, keys and the gamepad with the port's ids and values; the elements kept from frame to frame while the page writes the same; each fault's line and its log once; `write` not called while hidden or on another page; adding and removing pages refused inside the callbacks;
    - a hidden frame allocates nothing with every rule, token, sheet and a markup page set, as ui-1's case does;
  - `tests/unit/core/c_headers.c`: the new API compiles as C;
  - the overlay's shot (`tests/gpu/window_test.cpp`'s local case of ui-1) looked at by eye: the compact sheet with a markup page and a locked row, in a port's tokens beside sonarlib's.
- **Measure:** hidden, the overlay costs what it did, by the headless replay's instructions a tick (`perf/d16t/headless.sh`) against ui-2's, within its spread. Nothing in this step draws more.
- **Done when:** the tests and the gate pass, the shots show the compact sheet, the lock and a port's theme, and the hidden measure is in its spread.
- **As built** (2026-11-21, the reference host, on its balanced profile, loads of 11 to 21 from other sessions' work):
  - **The gates.** dev 105 of 105, ci-clang 105 of 105, gpu 120 of 120 and asan-gpu 120 of 120, lavapipe's cases left out on this host. Animal Crossing's port, unchanged but for the audit's count, builds against this sonarlib and its 32 tests pass. The seam audit's skipped count rises from 475 to 476 for `src/core/ui/markup_page.cpp`, a unit of sonarlib's outside the port's root, which the port's notes and test follow as for each step before. `ac_port_texture_pack` crashed alone once after 310 s, in lavapipe's compiled shaders on its own thread with no frame of sonarlib's, as ui-2 saw beside the others; run alone again, it passed in 790 s.
  - **Hidden.** The walk replayed without a window to tick 3700, three rounds interleaved: ui-2's 9,201.4, 9,203.2 and 9,202.0 million instructions, this one's 9,203.8, 9,201.4 and 9,201.5, within the spread, the frame's hash 9033dfd5c21cd4b1 and the sound's b8e66e8b6c94a340 the same.
  - **By eye.** Pictures at 2560×1369 from `gpu_window`'s virtual window, by a case kept out of the tree, with a markup page "Tools" (a section of two buttons, a toggle and a field, a section of two settings' rows, and a note with markup), `widescreen` locked with a note, `exact_materials` hidden and Classes hidden: in sonarlib's look, the whole sheet on Tools and on Picture; in a port's (accent `#ff8800`, sheet `#1e1a24`, radius 6dp and a sheet of its own), the compact sheet of Tools, Picture and Audio and input, opened from a game's menu, on Tools and on Picture, and the whole sheet on Tools. The compact sheet shows no rail; the accent colors the rail's current page, the brand mark, the toggles and the segmented control; the locked row is dimmed with its tag "SET BY PORT"; the Developer group lists Statistics alone.
  - **The tests.** `core_ui`, 11 new cases, 33 in all: the calls before `sl_ui_init` and after `sl_ui_shutdown`; hidden pages; hidden rules; locked rules; the rules' refusals; the tokens; the stylesheet; the compact sheet; a markup page; its refusals; and a hidden frame with all of them set allocating nothing. The new API compiles as C in `tests/unit/core/ui_c.c`, where `ui.h`'s C test is, not `c_headers.c`.
  - **Departures from the step as specified:** `sl_ui_open` also refuses a list naming a page twice. A port field's row, once given to `field`, shows the text the page last wrote until its next write, so a text the port refuses shows what the port keeps. The compact sheet's tests read the rail's computed `display`, as RmlUi keeps an element's last box while it is not displayed. `sl_ui_open(NULL)` while the compact sheet shows keeps it, as `sl_ui_show` does; a port that wants the whole sheet back while shown opens with a zeroed desc.
