// SPDX-License-Identifier: GPL-3.0-or-later
/* The overlay: sonarlib's in-game UI for settings, statistics and saves, a sheet laid out by RmlUi, which no header
   names. A build without it (SONAR_WITH_UI=OFF) has no ui module and no sl_ui_* symbols.

   Frames. The port calls sl_ui_frame once per presented frame on the main thread, after sl_render_present and
   before sl_window_present. It builds the overlay's UI and hands the result to the overlay's renderer, a
   presentation layer of its own beside the render module. With the GPU sink, each window's present then draws
   the overlay over the game's letterboxed frame, at the window's own resolution; a window presenting through its
   software surface shows no overlay. While the overlay is hidden a frame builds nothing and allocates nothing.

   Pages. The overlay shows one page at a time, chosen from the rail at its left. sonarlib adds eight: "Picture",
   "Display", "Audio and input" and "Console" (sonarlib's settings in its own layout of sections and order, each
   page left off the rail while none of its settings is registered), "Other" (every other visible sonar.*
   setting, by its key's second part), "Saves" (the save store the port names), "Statistics" (presented frames,
   renderer counters, snaps, heaps) and "Classes" (the scene's draws by class). Ports add their own: a declarative
   page lists setting keys, with section headers and lines of text, and gets a control per setting by its type.
   Settings marked SL_SETTING_HIDDEN are never shown, and a setting the system cannot carry (settings.h,
   sl_settings_set_available) shows as a locked one does, with its note. Settings that change the simulation
   (SL_SETTING_APPLY_TICK) are marked, and a pending change shows its target value until it applies. Every change
   goes through the settings API, so it applies when the setting's apply mode says, and applies as it is made: Undo
   sets every setting changed since the overlay opened back, and Reset page sets the page's to their defaults.

   Input. While the overlay is shown it takes every keyboard and gamepad event and the mouse events over its
   sheet; hidden, it takes only its toggle key. Keys and the gamepad move between the page's rows and change them
   (arrows or D-pad, Return or South, Q and E or the shoulders for pages, Escape or East back), the mouse clicks
   and drags them, and a field takes text. An event the overlay takes must not reach the game: not sl_input,
   its recording or a replay. Releases are the exception: every release reaches the game too, so a key held when
   the overlay opened is let go; and when the overlay starts taking gamepad input, the game gets centered axes.
   On the window system (window.h) this is done for the port: sl_ui_init installs the overlay in sl_window_pump,
   which hands it keys, text, the pointer, the wheel, mouse buttons, gamepads and focus before input, by these
   rules (window.h, Events), and sl_ui_shutdown takes it out. A port with a platform layer of its own routes its
   events through sl_ui_handle_event before the game sees them, by the same rules.

   Threads. Every function here is for the main thread. */
#ifndef SONAR_UI_H
#define SONAR_UI_H

#include <sonar/save.h>
#include <sonar/input.h>
#include <sonar/sonar.h>
#include <sonar/window.h>

SL_EXTERN_C_BEGIN

/* Most pages at once, sonarlib's eight included. */
#define SL_UI_MAX_PAGES 32
/* Most items a declarative page lists. */
#define SL_UI_MAX_PAGE_ITEMS 256
/* Longest page title, including the terminating NUL. */
#define SL_UI_TITLE_SIZE 64
/* The toggle key unless the port names another: F1 (input.h). */
#define SL_UI_DEFAULT_TOGGLE_KEY ((uint32_t)SL_INPUT_KEY_F1)

typedef struct sl_ui_page {
    uint32_t id;
} sl_ui_page;

/* sl_ui_desc.flags */
#define SL_UI_NO_TOGGLE_KEY 0x1u /* no key toggles the overlay; the port calls sl_ui_toggle */

/* A zeroed field means its documented default. */
typedef struct sl_ui_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_desc); /* in C: SL_SIZE(sl_ui_desc) */
    uint32_t toggle_key; /* USB HID usage; 0 means SL_UI_DEFAULT_TOGGLE_KEY */
    uint32_t flags;      /* SL_UI_* */
} sl_ui_desc;

/* Starts the overlay, hidden, with sonarlib's pages. Needs sl_init. NULL means every default.
   SL_ERROR_ALREADY_INITIALIZED while started. Main thread. */
SL_API sl_result sl_ui_init(const sl_ui_desc* desc);
/* Stops the overlay and forgets its pages. sl_shutdown does this too, before it stops the renderer. Main thread. */
SL_API void sl_ui_shutdown(void);
/* Nonzero between sl_ui_init and sl_ui_shutdown. Main thread. */
SL_API int sl_ui_is_initialized(void);

/* Showing the overlay. SL_ERROR_NOT_INITIALIZED while stopped. Main thread. */
SL_API sl_result sl_ui_show(void);
SL_API sl_result sl_ui_hide(void);
SL_API sl_result sl_ui_toggle(void);
/* Nonzero while shown. Main thread. */
SL_API int sl_ui_is_visible(void);

/* ---- Frames ---- */

/* A zeroed field means its documented default. */
typedef struct sl_ui_frame_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_frame_desc); /* in C: SL_SIZE(sl_ui_frame_desc) */
    float delta_seconds; /* since the last sl_ui_frame; 0 or less means 1/60 */
    /* The viewport, in the units mouse positions use: the window's screen coordinates. 0 means the window's size
       (sl_window_info.width and height), and is an error without a window. */
    uint32_t width;
    uint32_t height;
    /* Pixels per viewport unit; 0 or less means the window's pixel density, or 1 without a window. */
    float framebuffer_scale;
    /* The window the overlay is drawn over, whose presented frames the statistics page shows; the zero handle
       names none. */
    sl_window window;
} sl_ui_frame_desc;

/* Builds this presented frame's overlay from the events handled since the last frame and hands it to the
   overlay's renderer. SL_ERROR_INVALID_ARGUMENT for a NULL desc or a zero size with no window that exists to take
   it from, SL_ERROR_NOT_INITIALIZED while stopped. Allocates nothing while the overlay is hidden; shown, RmlUi
   allocates as the page's elements change. Main thread. */
SL_API sl_result sl_ui_frame(const sl_ui_frame_desc* desc);

/* ---- Input ---- */

typedef enum sl_ui_event_type {
    SL_UI_EVENT_KEY = 1,            /* code: USB HID usage (input.h); down */
    SL_UI_EVENT_TEXT = 2,           /* text: UTF-8 the keyboard typed */
    SL_UI_EVENT_MOUSE_MOVE = 3,     /* x, y: the pointer in viewport units, from the top left */
    SL_UI_EVENT_MOUSE_BUTTON = 4,   /* code: 0 left, 1 right, 2 middle; down */
    SL_UI_EVENT_MOUSE_WHEEL = 5,    /* x, y: steps, positive left and up */
    SL_UI_EVENT_GAMEPAD_BUTTON = 6, /* code: sl_input_gamepad_button (input.h); down */
    SL_UI_EVENT_GAMEPAD_AXIS = 7,   /* code: sl_input_gamepad_axis (input.h); x: -1 to 1, triggers 0 to 1 */
    SL_UI_EVENT_FOCUS = 8           /* down: nonzero when the window gained focus, zero when it lost it */
} sl_ui_event_type;

/* A zeroed field means its documented default. */
typedef struct sl_ui_event {
    sl_ui_event_type type;
    uint32_t code;
    int32_t down;
    float x;
    float y;
    const char* text; /* TEXT: NUL-terminated, read during the call only */
} sl_ui_event;

/* Hands one input event to the overlay. Returns nonzero when the overlay took it: the port must not pass it to
   the game (see Input above). Returns zero while stopped. Main thread. */
SL_API int sl_ui_handle_event(const sl_ui_event* event);

/* sl_ui_wants_input result bits */
#define SL_UI_WANTS_KEYBOARD 0x1u /* keys and text */
#define SL_UI_WANTS_MOUSE 0x2u
#define SL_UI_WANTS_GAMEPAD 0x4u

/* What the overlay takes as of the last frame, for routers that decide by device rather than by event. 0 while
   hidden or stopped. Main thread. */
SL_API uint32_t sl_ui_wants_input(void);

/* ---- Pages ---- */

typedef enum sl_ui_item_type {
    SL_UI_ITEM_SETTING = 0, /* text: a setting's key; a control by its type, or nothing while it is not registered */
    SL_UI_ITEM_SECTION = 1, /* text: a section header */
    SL_UI_ITEM_TEXT = 2     /* text: a line of text */
} sl_ui_item_type;

typedef struct sl_ui_item {
    sl_ui_item_type type;
    const char* text; /* required */
} sl_ui_item;

typedef struct sl_ui_page_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_page_desc); /* in C: SL_SIZE(sl_ui_page_desc) */
    const char* title; /* required: the page's name on the rail, at most SL_UI_TITLE_SIZE - 1 bytes */
    const sl_ui_item* items;
    uint32_t item_count; /* at most SL_UI_MAX_PAGE_ITEMS */
    const char* lede;    /* the line under its title; NULL: none */
} sl_ui_page_desc;

/* Adds a declarative page after the existing ones. The title and items are copied; a setting may be registered
   after its page is added. SL_ERROR_BUSY when SL_UI_MAX_PAGES exist. Main thread. */
SL_API sl_result sl_ui_add_page(const sl_ui_page_desc* desc, sl_ui_page* out);
/* Removes a page the port added. SL_ERROR_INVALID_ARGUMENT for sonarlib's pages and invalid handles. Main
   thread. */
SL_API sl_result sl_ui_remove_page(sl_ui_page page);
/* The first page with this title, or the zero handle. sonarlib's are "Picture", "Display", "Audio and input",
   "Console", "Other", "Saves", "Statistics" and "Classes". Main thread. */
SL_API sl_ui_page sl_ui_find_page(const char* title);
/* Makes the page the one shown, from the next frame. SL_ERROR_INVALID_ARGUMENT for an invalid or hidden page, and
   for a page the compact sheet does not list while it shows. Main thread. */
SL_API sl_result sl_ui_select_page(sl_ui_page page);

/* The store the save manager lists, exports from and imports to; the zero handle clears it. The port keeps the
   store open until it clears it or stops the overlay. Exports and imports go through the file system (fs.h), to a
   virtual path the player types: "user:<save>.slsave" unless changed. Main thread. */
SL_API sl_result sl_ui_set_save_store(sl_save_store store);

/* ---- A port's control of the overlay ----

   Each call below needs sl_ui_init (SL_ERROR_NOT_INITIALIZED otherwise), copies what it is given and is forgotten
   at sl_ui_shutdown. A call allocates when it is made; hidden, the overlay still allocates nothing. Main thread. */

/* Takes any page off the rail, sonarlib's or the port's (nonzero), or puts it back (zero). A hidden page shows
   nowhere; when the page shown is hidden, the next page on the rail shows. SL_ERROR_INVALID_ARGUMENT for an invalid
   handle. */
SL_API sl_result sl_ui_set_page_hidden(sl_ui_page page, int hidden);

/* Longest note of a setting's rule, including the terminating NUL. */
#define SL_UI_NOTE_SIZE 256
/* Most keys with a rule at once. */
#define SL_UI_MAX_SETTING_RULES 256

/* sl_ui_setting_rule.flags */
#define SL_UI_SETTING_HIDDEN 0x1u /* the overlay shows no row for it */
#define SL_UI_SETTING_LOCKED 0x2u /* a row, marked, whose control changes nothing */

typedef struct sl_ui_setting_rule {
    const char* key;  /* required: a setting's key, registered or not yet */
    uint32_t flags;   /* SL_UI_SETTING_*; 0 removes the key's rule */
    const char* note; /* LOCKED: why, shown in its details; NULL: "Set by this port" */
} sl_ui_setting_rule;

/* Sets the overlay's rule for one setting's key. A rule is the overlay's alone: the settings API, settings.toml, the
   command line and replays still change the setting, and a setting another one changes (a preset's) still changes.
   SL_ERROR_INVALID_ARGUMENT for a NULL rule, an empty or long key or note, an unknown flag, and HIDDEN with LOCKED;
   SL_ERROR_BUSY past SL_UI_MAX_SETTING_RULES keys. */
SL_API sl_result sl_ui_set_setting_rule(const sl_ui_setting_rule* rule);

/* Sets one of the theme's tokens, by its name without the dashes; a NULL value gives sonarlib's back. Colors, as
   #rgb, #rrggbb or #rrggbbaa: accent, accent-ink, accent-soft, sheet, raise, raise-2, line, fg, fg-2, fg-3, warn,
   warn-soft, good, bad, well. Lengths, a number and "dp": radius, radius-box, radius-nav, radius-mark. accent-soft
   and warn-soft follow accent and warn, and the smaller radii follow radius, until set themselves.
   SL_ERROR_INVALID_ARGUMENT for an unknown name or a value not of its kind. */
SL_API sl_result sl_ui_set_theme_token(const char* name, const char* value);

/* Longest port stylesheet, in bytes. */
#define SL_UI_STYLESHEET_MAX_LEN 65536

/* The port's RCSS, after sonarlib's stylesheet and the tokens, so a rule of the port's wins a tie; NULL or "" clears
   it. Parsed in the call: SL_ERROR_INVALID_ARGUMENT for one RmlUi reports a fault in, the sheet before kept. A port's
   sheet may name the ids sheet, rail, brand, brand-mark, brand-name, page, page-title, page-lede, page-body, details
   and foot; the classes compact (on #sheet), plain (on body, with the effects off), nav, current, navlabel, section,
   rows, row, focus, locked, tag, btn, toggle, seg, sel, slider, field and cost-*; and what its markup pages write.
   Anything else is sonarlib's to change. */
SL_API sl_result sl_ui_set_stylesheet(const char* rcss);

/* sl_ui_font_desc.flags */
#define SL_UI_FONT_FALLBACK 0x1u /* drawn for the characters the overlay's other fonts lack */

/* A zeroed field means its documented default. */
typedef struct sl_ui_font_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_font_desc); /* in C: SL_SIZE(sl_ui_font_desc) */
    const void* data;                                   /* required: a TrueType or OpenType file's bytes, copied */
    size_t size;                                        /* their count, nonzero */
    const char* family;                                 /* the name a stylesheet gives it; NULL or "": the file's own */
    uint32_t weight;                                    /* 1 to 1000; 0: the file's own (a variable font's: each) */
    uint32_t flags;                                     /* SL_UI_FONT_* */
} sl_ui_font_desc;

/* Adds a font face, for the port's stylesheet and markup pages to name by its family, or with SL_UI_FONT_FALLBACK
   for every character the overlay's own fonts lack. Its text font has Latin script alone, so a game whose text is
   in another (its save names, a port's pages) adds a fallback font that has it. A face stays until sl_ui_shutdown.
   SL_ERROR_INVALID_ARGUMENT for a NULL desc or data, a zero size, a weight above 1000, an unknown flag and bytes
   RmlUi does not read as a font; SL_ERROR_BUSY inside a markup page's callbacks. */
SL_API sl_result sl_ui_add_font(const sl_ui_font_desc* desc);

/* sl_ui_open_desc.flags */
#define SL_UI_OPEN_COMPACT 0x1u /* the compact sheet: the pages listed, without the rail */

/* A zeroed field means its documented default. */
typedef struct sl_ui_open_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_open_desc); /* in C: SL_SIZE(sl_ui_open_desc) */
    sl_ui_page page;         /* the page shown first; zero: the first listed, or the page shown last */
    uint32_t flags;          /* SL_UI_OPEN_* */
    const sl_ui_page* pages; /* COMPACT: the pages, in this order; NULL: the port's own, in the rail's order */
    uint32_t page_count;     /* at most SL_UI_MAX_PAGES */
} sl_ui_open_desc;

/* Shows the overlay from a game's own menu; NULL does what sl_ui_show does. The compact sheet lasts until the
   overlay is hidden. Open while shown, it changes what shows and keeps what Undo sets back.
   SL_ERROR_INVALID_ARGUMENT for an unknown flag, a list with an invalid, hidden or repeated page, pages without
   COMPACT, a first page not in the list, and a compact sheet with no page to show. */
SL_API sl_result sl_ui_open(const sl_ui_open_desc* desc);

/* ---- Markup pages ---- */

/* The frame's page being written; valid during its write callback alone. */
typedef struct sl_ui_writer sl_ui_writer;

typedef struct sl_ui_markup_page_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_ui_markup_page_desc);   /* in C: SL_SIZE(sl_ui_markup_page_desc) */
    const char* title;                                           /* required, at most SL_UI_TITLE_SIZE - 1 bytes */
    const char* lede;                                            /* the line under the title; NULL: none */
    void (*write)(void* user, sl_ui_writer* writer);             /* required */
    void (*act)(void* user, const char* id, const char* value);  /* a button or toggle the page wrote */
    void (*field)(void* user, const char* id, const char* text); /* a field's text, given */
    void* user;
} sl_ui_markup_page_desc;

/* Adds a page the port writes itself each frame it shows, in the rail's port group after the pages added before
   it. write is called only while the overlay shows and the page is the one shown, once a frame. The callbacks are
   called from sl_ui_frame and sl_ui_handle_event; inside them the calls that add or remove pages return
   SL_ERROR_BUSY. SL_ERROR_INVALID_ARGUMENT for a NULL desc or write and a bad title; SL_ERROR_BUSY when
   SL_UI_MAX_PAGES exist. sl_ui_remove_page removes it. */
SL_API sl_result sl_ui_add_markup_page(const sl_ui_markup_page_desc* desc, sl_ui_page* out);

/* Longest id a markup page gives an element or control, in bytes, and a control's value and a field's text. */
#define SL_UI_WRITER_ID_MAX_LEN 40
#define SL_UI_WRITER_VALUE_MAX_LEN 63
#define SL_UI_WRITER_TEXT_MAX_LEN 255

/* The writer. Ids are the port's, letters, digits, '-' and '_', unique in the page, or NULL for none; each is
   written as "port-<id>". The tags are div, p, h1, h2, h3, span, em, b, table, tr, td, th, thead and tbody. A page
   written wrong shows "This page could not be drawn" and its first fault goes to the log once. */
/* A container, until its close; a leaf, whose content is what is written up to the next element. */
SL_API void sl_ui_write_open(sl_ui_writer* writer, const char* tag, const char* id, const char* cls);
SL_API void sl_ui_write_close(sl_ui_writer* writer);
SL_API void sl_ui_write_leaf(sl_ui_writer* writer, const char* tag, const char* id, const char* cls);
/* Into the current leaf: text, escaped, and RML as it is. */
SL_API void sl_ui_write_text(sl_ui_writer* writer, const char* text);
SL_API void sl_ui_write_markup(sl_ui_writer* writer, const char* rml);
/* A section in the sheet's look, its header (NULL: none) and its box of rows, until its end. */
SL_API void sl_ui_write_section(sl_ui_writer* writer, const char* title);
SL_API void sl_ui_write_section_close(sl_ui_writer* writer);
/* The setting's row, as on a declarative page, with its rules; nothing while it is not registered. */
SL_API void sl_ui_write_setting(sl_ui_writer* writer, const char* key);
/* Rows of the page's own, stops the keys and gamepad move to. act gets a button's id and value; a toggle's id and
   "1" or "0", the value asked for; field gets a field's id and text when it loses the focus or Return is
   pressed. */
SL_API void sl_ui_write_button(sl_ui_writer* writer, const char* id, const char* label, const char* value);
SL_API void sl_ui_write_toggle(sl_ui_writer* writer, const char* id, const char* label, int on);
SL_API void sl_ui_write_field(sl_ui_writer* writer, const char* id, const char* label, const char* text);

SL_EXTERN_C_END

#endif
