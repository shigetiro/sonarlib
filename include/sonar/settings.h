// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Settings: typed values under dotted keys, which the port loads from a TOML file and saves to it
   (sl_settings_load_file, sl_settings_save_file; SL_SETTINGS_DEFAULT_PATH unless it names another). The library
   never loads or saves the file itself, unless the port asks it to save on a thread of its own as the values
   change (sl_settings_autosave).

   Namespaces. A key is two or more bare-key segments ([A-Za-z0-9_-]+) joined by '.', at most
   SL_SETTINGS_KEY_SIZE - 1 bytes, in one of four namespaces:
     `sonar.*`      library settings: video, distance and detail, audio, input, interpolation, enhancements;
     `port.*`       the game's own settings;
     `kit.*`        kit options;
     `mod.<id>.*`   reserved for mods, which are not built (three segments or more).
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

   Settings that the file holds before the code registering them runs are kept as they are and written back
   unchanged; registering the key later adopts the value.

   Errors. Before sl_init and after sl_shutdown, the calls that return sl_result fail with SL_ERROR_NOT_INITIALIZED,
   or SL_ERROR_INVALID_ARGUMENT for some invalid arguments, and the others return 0, NULL, the zero handle or
   SL_SETTING_COST_UNKNOWN.

   Threads. Getters and setters may be called from any thread. Registration, loading and saving are for the main
   thread. Watch callbacks run on the thread that applied the change, outside the settings lock, so they may call
   the getters and setters. */
#ifndef SONAR_SETTINGS_H
#define SONAR_SETTINGS_H

#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

/** Longest key, including the terminating NUL. */
#define SL_SETTINGS_KEY_SIZE 128
/** Most choices a SL_SETTING_CHOICE may have. */
#define SL_SETTINGS_MAX_CHOICES 64
/** Most watch callbacks at once. */
#define SL_SETTINGS_MAX_WATCHES 16

/** A registered setting: sl_settings_register makes one, and settings are never unregistered, so it stays valid
    until sl_shutdown. A zero id names none. */
typedef struct sl_setting {
    uint32_t id; /**< the setting's number; 0 for none */
} sl_setting;

/** A setting's value type. */
typedef enum sl_setting_type {
    SL_SETTING_BOOL = 1,   /**< off or on: 0 or 1 */
    SL_SETTING_INT = 2,    /**< a signed 64-bit integer */
    SL_SETTING_FLOAT = 3,  /**< a double, never NaN */
    SL_SETTING_STRING = 4, /**< text */
    SL_SETTING_CHOICE = 5  /**< one of a fixed list of names, written to the file by name and read as an index */
} sl_setting_type;

/** When a change to a setting's target takes effect. */
typedef enum sl_setting_apply {
    SL_SETTING_APPLY_NOW = 0,  /**< at once */
    SL_SETTING_APPLY_TICK = 1, /**< at the next tick boundary: a setting that changes the simulation. Replays
                                    record each change with its tick, and the overlay marks these settings. */
    SL_SETTING_APPLY_FRAME = 2 /**< at the start of the next presented frame, together with every other such change,
                                    as one transaction: settings that need resources rebuilt, such as render scale */
} sl_setting_apply;

/** @name sl_setting_desc.flags */
/** @{ */
#define SL_SETTING_HIDDEN 0x1u    /**< not shown in the overlay */
#define SL_SETTING_TRANSIENT 0x2u /**< never written to the file */
/** @} */

/** What a setting costs the GPU, as the overlay shows it: measured on a scene against the same scene with the
    setting off, as a share of the frame's GPU time. */
typedef enum sl_setting_cost {
    SL_SETTING_COST_UNKNOWN = 0,  /**< not given: the overlay shows none */
    SL_SETTING_COST_FREE = 1,     /**< under 10% */
    SL_SETTING_COST_LIGHT = 2,    /**< 10% to 30% */
    SL_SETTING_COST_MODERATE = 3, /**< 30% to 100% */
    SL_SETTING_COST_HEAVY = 4,    /**< 100% and over: the frame's GPU time at least doubles */
    SL_SETTING_COST_SAVES = 5     /**< lowers the GPU's time */
} sl_setting_cost;

/** The most bytes of a choice's label, a unit or a zero's label, without the NUL. */
#define SL_SETTINGS_LABEL_MAX_LEN 63
/** The most bytes of an unavailable setting's note, without the NUL. */
#define SL_SETTINGS_NOTE_MAX_LEN 255

/** How sl_settings_register declares a setting. A zeroed field means its documented default. */
typedef struct sl_setting_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_setting_desc); /**< in C: SL_SIZE(sl_setting_desc) */
    const char* key;                                    /**< required */
    sl_setting_type type;                               /**< required */
    sl_setting_apply apply; /**< when a change takes effect; SL_SETTING_APPLY_NOW by default */
    uint32_t flags;         /**< SL_SETTING_HIDDEN and SL_SETTING_TRANSIENT, or 0 */
    const char* label;      /**< the overlay's name for it; NULL shows the key */
    const char* help;       /**< one line for the overlay; may be NULL */
    /** BOOL: default_int is 0 or 1. CHOICE: default_int is the default's index. INT: the default, and an
        inclusive range that min_int == max_int == 0 leaves unbounded. */
    int64_t default_int;
    int64_t min_int; /**< INT: the range's least value */
    int64_t max_int; /**< INT: the range's greatest value */
    /** FLOAT: the default, and an inclusive range that min_float == max_float == 0 leaves unbounded. NaN is never
        a valid value. */
    double default_float;
    double min_float; /**< FLOAT: the range's least value */
    double max_float; /**< FLOAT: the range's greatest value */
    /** STRING: the default; NULL means "". */
    const char* default_string;
    /** CHOICE: the names as the file spells them, bare keys, 1 to SL_SETTINGS_MAX_CHOICES of them. */
    const char* const* choices;
    uint32_t choice_count; /**< CHOICE: how many names choices holds */
    /* How the overlay presents it. Zeroed, each gives the default its comment states. */
    /** CHOICE: choice_count labels as shown, any text of 1 to SL_SETTINGS_LABEL_MAX_LEN bytes; NULL shows each name
        with its first letter in capitals and '_' as a space. */
    const char* const* choice_labels;
    /** What it costs the GPU: a BOOL's when on, an INT's or FLOAT's at the top of its range, a CHOICE's at its
        heaviest choice. */
    sl_setting_cost gpu_cost;
    /** CHOICE: choice_count costs, each choice's own; NULL gives each choice gpu_cost. */
    const sl_setting_cost* choice_costs;
    /** INT and FLOAT: text after each value as it is, "%" for "50%" and " Hz" for "60 Hz"; NULL for none. */
    const char* unit;
    /** INT and FLOAT whose range holds 0: the text shown for 0 in place of the number, such as "Window". */
    const char* zero_label;
} sl_setting_desc;

/** Registers a setting and adopts any value the file or the command line holds for it, logging a warning and
    keeping the default when that value does not fit. The descriptor's strings and lists are copied. *out gets the
    handle, or the zero handle on failure. SL_ERROR_INVALID_ARGUMENT, with the reason logged, for a NULL desc or out,
    an invalid descriptor or a key that is taken or collides with another as a leaf; SL_ERROR_OUT_OF_MEMORY when
    memory runs out. Main thread. */
SL_API sl_result sl_settings_register(const sl_setting_desc* desc, sl_setting* out);

/** The registered setting with this key, or the zero handle, also for a NULL key. Any thread. */
SL_API sl_setting sl_settings_find(const char* key);

/** How many settings are registered, for settings UIs such as the overlay's generated pages to enumerate them.
    Settings are never unregistered before sl_shutdown, so the count only grows. Any thread. */
SL_API uint32_t sl_settings_count(void);
/** The setting registered index-th, from 0, or the zero handle when index >= sl_settings_count(). An index stays
    valid until sl_shutdown, and new settings only add to the end. Any thread. */
SL_API sl_setting sl_settings_at(uint32_t index);

/** A registered setting's descriptor as registered, and the state of its value, as sl_settings_get_info gives
    them. Its strings are valid until sl_shutdown. */
typedef struct sl_setting_info {
    uint32_t struct_size SL_SIZE_INIT(sl_setting_info); /**< in C: SL_SIZE(sl_setting_info) */
    const char* key;                                    /**< the setting's key */
    const char* label;                                  /**< the descriptor's label; "" when it gave none */
    const char* help;                                   /**< the descriptor's help; "" when it gave none */
    sl_setting_type type;                               /**< the value's type */
    sl_setting_apply apply;                             /**< when a change takes effect */
    uint32_t flags;        /**< the SL_SETTING_HIDDEN and SL_SETTING_TRANSIENT it was registered with */
    uint32_t choice_count; /**< CHOICE: the number of names; see sl_settings_get_choice_name */
    int64_t min_int;       /**< INT: the inclusive range's least value; INT64_MIN when unbounded */
    int64_t max_int;       /**< INT: the inclusive range's greatest value; INT64_MAX when unbounded */
    double min_float;      /**< FLOAT: the inclusive range's least value; -HUGE_VAL when unbounded */
    double max_float;      /**< FLOAT: the inclusive range's greatest value; HUGE_VAL when unbounded */
    /** BOOL, INT and CHOICE: the target value, which the value in effect becomes when a pending change applies. It
        is the player's own: the override, else the stored value, else the default, also while a replay holds it
        back. */
    int64_t target_int;
    double target_float; /**< FLOAT: the target value, as target_int is for the other types */
    int32_t pending;     /**< nonzero while a change waits for its tick boundary or presented frame */
    int32_t overridden;  /**< nonzero while a command-line override is in effect */
    /** Nonzero while this system cannot honor it (sl_settings_set_available). */
    int32_t unavailable;
    /** The reason while it is unavailable, valid until sl_shutdown; "" while it is available. */
    const char* unavailable_note;
} sl_setting_info;

/** Fills `info` with a registered setting's descriptor and the state of its value. SL_ERROR_INVALID_ARGUMENT for an
    invalid handle or a NULL info; on any failure *info is zeroed. Any thread. */
SL_API sl_result sl_settings_get_info(sl_setting setting, sl_setting_info* info);
/** A CHOICE setting's index-th name as the file spells it, valid until sl_shutdown; NULL for any other setting or
    an index out of range. Any thread. */
SL_API const char* sl_settings_get_choice_name(sl_setting setting, uint32_t index);

/** A CHOICE setting's index-th label for the overlay, as its descriptor gave it, valid until sl_shutdown; NULL when
    its descriptor gave none, for any other setting or an index out of range. Any thread. */
SL_API const char* sl_settings_get_choice_label(sl_setting setting, uint32_t index);
/** What a setting costs the GPU, as its descriptor gave it: a CHOICE setting's index-th choice's when its
    descriptor gave choice_costs and index is in range, otherwise its gpu_cost. SL_SETTING_COST_UNKNOWN for an
    invalid handle. Any thread. */
SL_API sl_setting_cost sl_settings_get_cost(sl_setting setting, uint32_t index);
/** A setting's unit as its descriptor gave it, valid until sl_shutdown; "" when the descriptor gave none, NULL for
    an invalid handle. Any thread. */
SL_API const char* sl_settings_get_unit(sl_setting setting);
/** A setting's label for 0 as its descriptor gave it, valid until sl_shutdown; "" when the descriptor gave none,
    NULL for an invalid handle. Any thread. */
SL_API const char* sl_settings_get_zero_label(sl_setting setting);

/** @name Reading a value */
/** @{ */
/** The value in effect of a BOOL (0 or 1), INT, FLOAT or CHOICE (the choice's index) setting, each read by the
    getter for its type. A wrong type or an invalid handle asserts in debug builds and returns zero. Any thread. */
SL_API int sl_settings_get_bool(sl_setting setting);
SL_API int64_t sl_settings_get_int(sl_setting setting);
SL_API double sl_settings_get_float(sl_setting setting);
SL_API uint32_t sl_settings_get_choice(sl_setting setting);
/** @} */
/** Writes a STRING setting's value in effect, NUL-terminated, into `buffer`, which may be NULL when `capacity` is
    0. Its length without the NUL goes to *length when length is not NULL, also when the buffer is too small.
    SL_ERROR_INVALID_ARGUMENT for a NULL buffer with a nonzero capacity, an invalid handle, a setting of another
    type or a buffer too small. Any thread. */
SL_API sl_result sl_settings_get_string(sl_setting setting, char* buffer, size_t capacity, size_t* length);

/** @name Changing a value */
/** @{ */
/** Stores a new value, which replaces any command-line override, takes effect by the setting's apply mode and is
    written by the next save. Each setter is for one type: a BOOL stores any nonzero value as 1, a CHOICE takes the
    choice's index, and a STRING copies `value`. SL_ERROR_INVALID_ARGUMENT for an invalid handle, a wrong type, a
    value outside the setting's range, NaN, a choice index out of range or a NULL string; SL_ERROR_OUT_OF_MEMORY
    when the value cannot be stored. Any thread. */
SL_API sl_result sl_settings_set_bool(sl_setting setting, int value);
SL_API sl_result sl_settings_set_int(sl_setting setting, int64_t value);
SL_API sl_result sl_settings_set_float(sl_setting setting, double value);
SL_API sl_result sl_settings_set_choice(sl_setting setting, uint32_t index);
SL_API sl_result sl_settings_set_string(sl_setting setting, const char* value);
/** @} */
/** Parses `value` as the setting's type, as a TOML value ("true", "60", "1.5", "\"text\"") or, for strings and
    choices, as bare text, then stores it like the setters. SL_ERROR_INVALID_ARGUMENT for a NULL value, an invalid
    handle, or text that does not parse as the setting's type or fit its range; SL_ERROR_OUT_OF_MEMORY when the
    value cannot be stored. Any thread. */
SL_API sl_result sl_settings_set_text(sl_setting setting, const char* value);
/** Forgets the stored value and any override, so the default applies by the setting's apply mode.
    SL_ERROR_INVALID_ARGUMENT for an invalid handle. Any thread. */
SL_API sl_result sl_settings_reset(sl_setting setting);

/** Marks a setting available (`available` nonzero) or unavailable on this system. A setting is available from its
    registration. The module that applies a setting marks it unavailable while this system cannot honor it, such as
    the renderer for a GPU without the feature an effect needs, and available again when it can. Its value is
    untouched: still stored, saved and returned by the getters, so a settings file shared with another system loses
    nothing; the module ignores it while it cannot apply it. The overlay shows the row with its control disabled
    and `note`, read only when `available` is 0: one line of at most SL_SETTINGS_NOTE_MAX_LEN bytes, copied; NULL
    shows "Not available on this system". Runs no watches. SL_ERROR_INVALID_ARGUMENT for an invalid handle or a
    note that is empty or too long; SL_ERROR_OUT_OF_MEMORY when the note cannot be copied. Any thread. */
SL_API sl_result sl_settings_set_available(sl_setting setting, int32_t available, const char* note);

/** Sets a command-line override, "key=value", with spaces and tabs around the key and the value ignored and the
    value read as by sl_settings_set_text. It lasts for the session and is never saved. A key no code has
    registered yet is kept and checked when it is registered. SL_ERROR_INVALID_ARGUMENT, with the reason logged,
    for a NULL or malformed assignment, an invalid key, a key that collides with a registered one as a leaf, or a
    value that does not fit; SL_ERROR_OUT_OF_MEMORY when the override cannot be kept. Main thread. */
SL_API sl_result sl_settings_override(const char* assignment);
/** Nonzero while a command-line override is in effect for the setting. Any thread. */
SL_API int sl_settings_is_overridden(sl_setting setting);

/** Why a settings document failed to load: sl_settings_load_text and sl_settings_load_file zero it, then fill it
    when they reject the document. */
typedef struct sl_settings_error {
    uint32_t line;       /**< 1-based; 0 when the error has no place */
    uint32_t column;     /**< 1-based byte column; 0 when the error has no place */
    const char* message; /**< static English text; "" or NULL when there is none */
} sl_settings_error;

/** Replaces every stored value with the document's, which take effect at once whatever the settings' apply
    modes: loading is for startup. A document that is not valid TOML, or that the subset rejects, changes nothing
    and returns SL_ERROR_INVALID_ARGUMENT with the place in *error when error is not NULL. Values that do not fit
    their setting, and keys that are not valid setting keys, are logged and skipped. `text` holds `size` bytes, need
    not end in a NUL, and may be NULL when size is 0. SL_ERROR_INVALID_ARGUMENT also for a NULL text with a nonzero
    size; SL_ERROR_OUT_OF_MEMORY when memory runs out. Main thread. */
SL_API sl_result sl_settings_load_text(const char* text, size_t size, sl_settings_error* error);
/** Writes the stored values as a TOML document, NUL-terminated, into `buffer`, which may be NULL when `capacity` is
    0; the document's length without the NUL goes to *length when length is not NULL, also when the buffer is too
    small. SL_ERROR_INVALID_ARGUMENT for a NULL buffer with a nonzero capacity or a buffer too small;
    SL_ERROR_OUT_OF_MEMORY when memory runs out. Main thread. */
SL_API sl_result sl_settings_save_text(char* buffer, size_t capacity, size_t* length);

/** Where the settings file lives unless the port names another path: the config directory (fs.h). */
#define SL_SETTINGS_DEFAULT_PATH "config:settings.toml"
/** Longest settings file sl_settings_load_file reads, in bytes. */
#define SL_SETTINGS_MAX_FILE_SIZE (4u << 20)

/** Reads the file at a virtual path, NULL meaning SL_SETTINGS_DEFAULT_PATH, and loads it as sl_settings_load_text
    does. SL_ERROR_NOT_FOUND when there is no file, as on a first run, which changes nothing. A file larger than
    SL_SETTINGS_MAX_FILE_SIZE is SL_ERROR_INVALID_ARGUMENT. Other failures to open or read the file return what
    sl_fs_open, sl_fs_size or sl_fs_read returned, and SL_ERROR_OUT_OF_MEMORY when it cannot be held in memory;
    those leave *error zeroed. Needs sl_fs_init. Main thread. */
SL_API sl_result sl_settings_load_file(const char* path, sl_settings_error* error);
/** Writes the stored values to the file at a virtual path, NULL meaning SL_SETTINGS_DEFAULT_PATH, replacing it
    atomically. SL_ERROR_OUT_OF_MEMORY when the document cannot be built in memory; otherwise what
    sl_fs_write_atomic returns. Needs sl_fs_init. Main thread. */
SL_API sl_result sl_settings_save_file(const char* path);
/** Saves the stored values to the file at a virtual path, NULL meaning SL_SETTINGS_DEFAULT_PATH, on a thread of the
    library's own, so that no frame waits for the disk: once a change has held `settle_ns` nanoseconds of the host's
    clock with no other, the document is built under the settings lock, as sl_settings_save_file builds it, and
    written as sl_settings_save_file writes it, atomically. It is written only when it differs from the file's: from
    the document this call found, then from the last one written. So a slider's drag or a window's resize is one write
    when it stops, a change undone before it settles is none, and a change that has settled survives a crash or a
    kill. A write that fails is logged and made again at the next change. SL_ERROR_ALREADY_INITIALIZED while one
    runs; SL_ERROR_UNSUPPORTED when the host starts no thread; SL_ERROR_OUT_OF_MEMORY. Needs sl_fs_init until it
    stops. Main thread. */
SL_API sl_result sl_settings_autosave(const char* path, uint64_t settle_ns);
/** Stops sl_settings_autosave after writing at once a document that differs from the file's, a change still settling
    or one whose write failed, and returns that write's outcome; SL_OK when there was nothing to write or none runs.
    sl_shutdown stops it so, before the file system stops. Main thread. */
SL_API sl_result sl_settings_autosave_stop(void);
/** Has sl_settings_autosave write at once a change it still lets settle, and waits for that write, for a program that
    ends without sl_shutdown: sl_os_reset flushes so before it launches the program again or ends it, and a port
    flushes so before its own exit. Returns the write's outcome; SL_OK when nothing waits to be written or none runs.
    The autosave goes on. Any thread. */
SL_API sl_result sl_settings_autosave_flush(void);

/** Runs after a setting's value in effect changes, with the `user` given to sl_settings_add_watch and the setting.
    It runs on the thread that applied the change, outside the settings lock. */
typedef void (*sl_settings_watch_fn)(void* user, sl_setting setting);
/** Adds a watch: `fn` runs with `user` after each change to a setting's value in effect, until
    sl_settings_remove_watch or sl_shutdown. SL_ERROR_INVALID_ARGUMENT for a NULL fn; SL_ERROR_BUSY when
    SL_SETTINGS_MAX_WATCHES are registered. Any thread. */
SL_API sl_result sl_settings_add_watch(sl_settings_watch_fn fn, void* user);
/** Removes the watch registered with exactly this fn and user. SL_ERROR_NOT_FOUND when there is none. Any
    thread. */
SL_API sl_result sl_settings_remove_watch(sl_settings_watch_fn fn, void* user);

/** Marks a CHOICE setting's index-th choice available (`available` nonzero) or unavailable on this system, as
    sl_settings_set_available marks a whole setting. Each choice is available from registration. The module that
    applies the setting marks a choice unavailable while this system cannot honor it, with what it does instead in
    `note`, such as the renderer for a shadows choice a GPU cannot draw. The setting stays available and the
    choice stays selectable: chosen, it is stored, saved and returned by the getters like any other, so a settings
    file shared with another system loses nothing, and the module applies the note's stand-in. The overlay marks
    the choice and shows the note. `note`, read only when `available` is 0, is one line of at most
    SL_SETTINGS_NOTE_MAX_LEN bytes, copied; NULL shows "Not available on this system". Runs no watches.
    SL_ERROR_INVALID_ARGUMENT for an invalid handle, a setting that is not a CHOICE, an index out of range, or a
    note that is empty or too long; SL_ERROR_OUT_OF_MEMORY when the note cannot be copied. Any thread. */
SL_API sl_result sl_settings_set_choice_available(sl_setting setting, uint32_t index, int32_t available,
                                                  const char* note);
/** Why a CHOICE setting's index-th choice is unavailable (sl_settings_set_choice_available), valid until
    sl_shutdown; NULL while that choice is available, for any other setting or an index out of range. Any
    thread. */
SL_API const char* sl_settings_get_choice_note(sl_setting setting, uint32_t index);

SL_EXTERN_C_END

#endif
