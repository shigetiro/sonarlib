// SPDX-License-Identifier: GPL-3.0-or-later
/* Settings: typed values under dotted keys, kept in a TOML file under user:.

   Namespaces. A key is two or more bare-key segments ([A-Za-z0-9_-]+) joined by '.', at most
   SL_SETTINGS_KEY_SIZE - 1 bytes, in one of four namespaces:
     sonar.*        library settings: video, distance and detail, audio, input, interpolation, enhancements;
     port.*         the game's own settings;
     kit.*          kit options;
     mod.<id>.*     each mod's settings (three segments or more).
   A key is a leaf: once "sonar.video.vsync" exists, neither "sonar.video" nor "sonar.video.vsync.x" may.

   Values. Each setting has a default, an optional stored value (from the file or a change), and an optional
   override from the command line. The target value is the override, else the stored value, else the default.
   Only stored values are written back, so changing a default in a new release reaches every player who never
   changed that setting, and overrides last only for the session.

   When a change takes effect (sl_setting_apply). A change to the target applies at once, at the next tick
   boundary, or at the start of the next presented frame, by the setting's apply mode; until then the getters
   return the value in effect. The runtime applies pending changes at those points.

   Replays. While input replays a recording (input.h), a replay layer sits over the TICK settings: a setting's
   target is its replayed value, else, for one the recording doesn't name, its default. The player's own changes
   are stored and wait, and the overlay shows them pending. A replayed value for a key not registered yet is kept
   and taken at its registration. The replay's end drops the layer, and the player's targets apply at the next
   boundary.

   Settings that the file holds before the code registering them runs, such as a disabled mod's, are kept as
   they are and written back unchanged; registering the key later adopts the value.

   Threads. Getters and setters may be called from any thread. Registration, loading and saving are for the main
   thread. Watch callbacks run on the thread that applied the change, outside the settings lock, so they may call
   the getters and setters. */
#ifndef SONAR_SETTINGS_H
#define SONAR_SETTINGS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/* Longest key, including the terminating NUL. */
#define SL_SETTINGS_KEY_SIZE 128
/* Most choices a SL_SETTING_CHOICE may have. */
#define SL_SETTINGS_MAX_CHOICES 64
/* Most watch callbacks at once. */
#define SL_SETTINGS_MAX_WATCHES 16

typedef struct sl_setting {
    uint32_t id;
} sl_setting;

typedef enum sl_setting_type {
    SL_SETTING_BOOL = 1,
    SL_SETTING_INT = 2,
    SL_SETTING_FLOAT = 3,
    SL_SETTING_STRING = 4,
    SL_SETTING_CHOICE = 5 /* one of a fixed list of names, written to the file by name and read as an index */
} sl_setting_type;

typedef enum sl_setting_apply {
    SL_SETTING_APPLY_NOW = 0,  /* at once */
    SL_SETTING_APPLY_TICK = 1, /* at the next tick boundary: a setting that changes the simulation. Replays
                                  record each change with its tick, and the overlay marks these settings. */
    SL_SETTING_APPLY_FRAME = 2 /* at the start of the next presented frame, together with every other such change,
                                  as one transaction: settings that need resources rebuilt, such as render scale */
} sl_setting_apply;

/* sl_setting_desc.flags */
#define SL_SETTING_HIDDEN 0x1u    /* not shown in the overlay */
#define SL_SETTING_TRANSIENT 0x2u /* never written to the file */

/* What a setting costs the GPU, as the overlay shows it: measured on a scene against the same scene with the
   setting off, as a share of the frame's GPU time. */
typedef enum sl_setting_cost {
    SL_SETTING_COST_UNKNOWN = 0,  /* not given: the overlay shows none */
    SL_SETTING_COST_FREE = 1,     /* under 10% */
    SL_SETTING_COST_LIGHT = 2,    /* 10% to 30% */
    SL_SETTING_COST_MODERATE = 3, /* 30% to 100% */
    SL_SETTING_COST_HEAVY = 4,    /* 100% and over: the frame's GPU time at least doubles */
    SL_SETTING_COST_SAVES = 5     /* lowers the GPU's time */
} sl_setting_cost;

/* The most bytes of a choice's label, a unit or a zero's label, without the NUL. */
#define SL_SETTINGS_LABEL_MAX_LEN 63
/* The most bytes of an unavailable setting's note, without the NUL. */
#define SL_SETTINGS_NOTE_MAX_LEN 255

/* A zeroed field means its documented default. */
typedef struct sl_setting_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_setting_desc); /* in C: SL_SIZE(sl_setting_desc) */
    const char* key;      /* required */
    sl_setting_type type; /* required */
    sl_setting_apply apply;
    uint32_t flags;
    const char* label; /* the overlay's name for it; NULL shows the key */
    const char* help;  /* one line for the overlay; may be NULL */
    /* BOOL: default_int is 0 or 1. CHOICE: default_int is the default's index. INT: the default, and an
       inclusive range that min_int == max_int == 0 leaves unbounded. */
    int64_t default_int;
    int64_t min_int;
    int64_t max_int;
    /* FLOAT: the default, and an inclusive range that min_float == max_float == 0 leaves unbounded. NaN is never
       a valid value. */
    double default_float;
    double min_float;
    double max_float;
    /* STRING: the default; NULL means "". */
    const char* default_string;
    /* CHOICE: the names as the file spells them, bare keys, 1 to SL_SETTINGS_MAX_CHOICES of them. */
    const char* const* choices;
    uint32_t choice_count;
    /* How the overlay presents it. Zeroed, each gives the default its comment states. */
    /* CHOICE: choice_count labels as shown, any text of 1 to SL_SETTINGS_LABEL_MAX_LEN bytes; NULL shows each name
       with its first letter in capitals and '_' as a space. */
    const char* const* choice_labels;
    /* What it costs the GPU: a BOOL's when on, an INT's or FLOAT's at the top of its range, a CHOICE's at its
       heaviest choice. */
    sl_setting_cost gpu_cost;
    /* CHOICE: choice_count costs, each choice's own; NULL gives each choice gpu_cost. */
    const sl_setting_cost* choice_costs;
    /* INT and FLOAT: text after each value as it is, "%" for "50%" and " Hz" for "60 Hz"; NULL for none. */
    const char* unit;
    /* INT and FLOAT whose range holds 0: the text shown for 0 in place of the number, such as "Window". */
    const char* zero_label;
} sl_setting_desc;

/* Registers a setting and adopts any value the file or the command line holds for it, logging a warning and
   keeping the default when that value does not fit. SL_ERROR_INVALID_ARGUMENT for an invalid descriptor or a key
   that is taken or collides with another as a leaf. Main thread. */
SL_API sl_result sl_settings_register(const sl_setting_desc* desc, sl_setting* out);

/* The registered setting with this key, or the zero handle. Any thread. */
SL_API sl_setting sl_settings_find(const char* key);

/* Enumeration, for settings UIs such as the overlay's generated pages. Settings are never unregistered before
   sl_shutdown, so an index stays valid and new settings only add to the end. */
/* How many settings are registered. Any thread. */
SL_API uint32_t sl_settings_count(void);
/* The setting registered index-th, from 0, or the zero handle when index >= sl_settings_count(). Any thread. */
SL_API sl_setting sl_settings_at(uint32_t index);

/* A registered setting's descriptor as registered, and the state of its value. */
typedef struct sl_setting_info {
    uint32_t struct_size SL_SIZE_INIT(sl_setting_info); /* in C: SL_SIZE(sl_setting_info) */
    /* Valid until sl_shutdown. label and help are "" when the descriptor gave none. */
    const char* key;
    const char* label;
    const char* help;
    sl_setting_type type;
    sl_setting_apply apply;
    uint32_t flags;
    uint32_t choice_count; /* CHOICE: the number of names; see sl_settings_get_choice_name */
    /* INT and FLOAT: the inclusive range; an unbounded one is INT64_MIN to INT64_MAX, or -HUGE_VAL to HUGE_VAL. */
    int64_t min_int;
    int64_t max_int;
    double min_float;
    double max_float;
    /* The target value (BOOL, INT, CHOICE: target_int; FLOAT: target_float), which the value in effect becomes
       when a pending change applies. */
    int64_t target_int;
    double target_float;
    int32_t pending;    /* nonzero while a change waits for its tick boundary or presented frame */
    int32_t overridden; /* nonzero while a command-line override is in effect */
    /* Nonzero while this system cannot honor it (sl_settings_set_available), with the reason, valid until
       sl_shutdown; "" while it is available. */
    int32_t unavailable;
    const char* unavailable_note;
} sl_setting_info;

/* SL_ERROR_INVALID_ARGUMENT for an invalid handle or a NULL info. Any thread. */
SL_API sl_result sl_settings_get_info(sl_setting setting, sl_setting_info* info);
/* A CHOICE setting's index-th name as the file spells it, valid until sl_shutdown; NULL for any other setting or
   an index out of range. Any thread. */
SL_API const char* sl_settings_get_choice_name(sl_setting setting, uint32_t index);

/* How the overlay presents a setting, as its descriptor gave it. Any thread. */
/* A CHOICE setting's index-th label, valid until sl_shutdown; NULL when its descriptor gave none, for any other
   setting or an index out of range. */
SL_API const char* sl_settings_get_choice_label(sl_setting setting, uint32_t index);
/* What it costs the GPU: a CHOICE setting's index-th choice's when its descriptor gave choice_costs and index is
   in range, otherwise its gpu_cost. SL_SETTING_COST_UNKNOWN for an invalid handle. */
SL_API sl_setting_cost sl_settings_get_cost(sl_setting setting, uint32_t index);
/* Its unit and its zero's label, valid until sl_shutdown; "" when the descriptor gave none, NULL for an invalid
   handle. */
SL_API const char* sl_settings_get_unit(sl_setting setting);
SL_API const char* sl_settings_get_zero_label(sl_setting setting);

/* The value in effect. A wrong type or an invalid handle asserts in debug builds and returns zero. Any thread. */
SL_API int sl_settings_get_bool(sl_setting setting);
SL_API int64_t sl_settings_get_int(sl_setting setting);
SL_API double sl_settings_get_float(sl_setting setting);
SL_API uint32_t sl_settings_get_choice(sl_setting setting);
/* Writes the string, NUL-terminated, into `buffer`. Its length without the NUL goes to *length when length is
   not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT). Any thread. */
SL_API sl_result sl_settings_get_string(sl_setting setting, char* buffer, size_t capacity, size_t* length);

/* Stores a new value, which replaces any command-line override and is written by the next save.
   SL_ERROR_INVALID_ARGUMENT for a wrong type or a value outside the setting's range. Any thread. */
SL_API sl_result sl_settings_set_bool(sl_setting setting, int value);
SL_API sl_result sl_settings_set_int(sl_setting setting, int64_t value);
SL_API sl_result sl_settings_set_float(sl_setting setting, double value);
SL_API sl_result sl_settings_set_choice(sl_setting setting, uint32_t index);
SL_API sl_result sl_settings_set_string(sl_setting setting, const char* value);
/* Parses `value` as the setting's type, as a TOML value ("true", "60", "1.5", "\"text\"") or, for strings and
   choices, as bare text, then stores it like the setters. Any thread. */
SL_API sl_result sl_settings_set_text(sl_setting setting, const char* value);
/* Forgets the stored value and any override, so the default applies. Any thread. */
SL_API sl_result sl_settings_reset(sl_setting setting);

/* Availability. A setting is available from its registration. The module that applies a setting marks it
   unavailable while this system cannot honor it, such as the renderer for a GPU without the feature an effect
   needs, and available again when it can. Its value is untouched: still stored, saved and returned by the
   getters, so a settings file shared with another system loses nothing; the module ignores it while it cannot
   apply it. The overlay shows the row with its control disabled and `note`, read only when `available` is 0: one
   line of at most SL_SETTINGS_NOTE_MAX_LEN bytes, copied; NULL shows "Not available on this system". Runs no
   watches. SL_ERROR_INVALID_ARGUMENT for an invalid handle or a note that is empty or too long. Any thread. */
SL_API sl_result sl_settings_set_available(sl_setting setting, int32_t available, const char* note);

/* A command-line override, "key=value", with the value read as by sl_settings_set_text. It lasts for the session
   and is never saved. A key no code has registered yet is kept and checked when it is registered.
   SL_ERROR_INVALID_ARGUMENT for a malformed assignment or a value that does not fit. Main thread. */
SL_API sl_result sl_settings_override(const char* assignment);
/* Nonzero while a command-line override is in effect for the setting. Any thread. */
SL_API int sl_settings_is_overridden(sl_setting setting);

typedef struct sl_settings_error {
    uint32_t line;       /* 1-based; 0 when the error has no place */
    uint32_t column;     /* 1-based byte column */
    const char* message; /* static English text, never NULL after a failure */
} sl_settings_error;

/* Replaces every stored value with the document's, which take effect at once whatever the settings' apply
   modes: loading is for startup. A document that is not valid TOML, or that the subset rejects, changes nothing
   and returns SL_ERROR_INVALID_ARGUMENT with the place in *error when error is not NULL. Values that do not fit
   their setting are logged and skipped. Main thread. */
SL_API sl_result sl_settings_load_text(const char* text, size_t size, sl_settings_error* error);
/* Writes the stored values as a TOML document, NUL-terminated, into `buffer`; the document's length without the
   NUL goes to *length when length is not NULL, also when the buffer is too small (SL_ERROR_INVALID_ARGUMENT).
   Main thread. */
SL_API sl_result sl_settings_save_text(char* buffer, size_t capacity, size_t* length);

/* Where the settings file lives unless the port names another path: the config directory (fs.h). */
#define SL_SETTINGS_DEFAULT_PATH "config:settings.toml"
/* Longest settings file sl_settings_load_file reads. */
#define SL_SETTINGS_MAX_FILE_SIZE (4u << 20)

/* Reads the file at a virtual path, NULL meaning SL_SETTINGS_DEFAULT_PATH, and loads it as sl_settings_load_text
   does. SL_ERROR_NOT_FOUND when there is no file, as on a first run, which changes nothing. A file larger than
   SL_SETTINGS_MAX_FILE_SIZE is SL_ERROR_INVALID_ARGUMENT. Needs sl_fs_init. Main thread. */
SL_API sl_result sl_settings_load_file(const char* path, sl_settings_error* error);
/* Writes the stored values to the file at a virtual path, NULL meaning SL_SETTINGS_DEFAULT_PATH, replacing it
   atomically (sl_fs_write_atomic). Needs sl_fs_init. Main thread. */
SL_API sl_result sl_settings_save_file(const char* path);

/* Runs after a setting's value in effect changes. */
typedef void (*sl_settings_watch_fn)(void* user, sl_setting setting);
/* SL_ERROR_BUSY when SL_SETTINGS_MAX_WATCHES are registered. Any thread. */
SL_API sl_result sl_settings_add_watch(sl_settings_watch_fn fn, void* user);
/* Removes the watch registered with exactly this fn and user. SL_ERROR_NOT_FOUND when there is none. Any
   thread. */
SL_API sl_result sl_settings_remove_watch(sl_settings_watch_fn fn, void* user);

SL_EXTERN_C_END

#endif
