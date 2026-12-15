// SPDX-License-Identifier: GPL-3.0-or-later
/* Device scripts: a test's devices and their steps, played through input at given retraces of a deterministic
   run, outside the stable API. Not installed. */
#ifndef SONAR_DEV_INPUT_SCRIPT_H
#define SONAR_DEV_INPUT_SCRIPT_H

#include <sonar/input.h>

SL_EXTERN_C_BEGIN

/* A device script: the devices a test plugs in and works, and the settings it changes, at given retraces of a
   deterministic run, as a player's would. A step a line:

     <retrace> <device> add gamepad        <retrace> <device> add keyboard        <retrace> <device> remove
     <retrace> <device> press <control>    <retrace> <device> release <control>
     <retrace> <device> axis <axis> <value>
     <retrace> set <key>=<value>
     <retrace> size <width> <height>
     <retrace> close

   and, once before every step, `seats shared`, `seats press` or `seats plug`: how its devices take ports
   (sl_input_set_seating), plug without one. A device is 0 to 15, the script's own number. A control is a gamepad
   button's or key's name in input.h after its prefix, lowercase with hyphens: south, start, dpad-up for a gamepad, a,
   return, space for a keyboard. An axis is left-x, left-y, right-x or right-y, from -32768 to 32767, or left-trigger or
   right-trigger, from 0 to 32767. A set step's value is read as by sl_settings_set_text. `#` starts a comment, CR LF
   ends a line as LF does, and a blank line is skipped. Retraces never decrease from one line to the next.

   Each device step goes through the bindings, profiles and ports as a backend's event does, stamped at its
   retrace's virtual time (sl_rate_time_ns of the video rate and the retrace), so it lands in its retrace's
   partition and its tick's, paced or not; retrace 0 too. A set step is made on the game side at the boundary of
   the first tick whose partition takes its retrace, before settings_apply: tick r, at a retrace a tick. A close
   step is made there too and closes the window as a player's close does: the window's next pump takes it as the
   platform's quit (sl_window_quit_requested); without a window it does nothing. A size step, of 1 to 16384 on each
   side, is made there too and resizes the window bound to the video settings (sl_window_settings_bind) as a player's
   drag does: the window's next pump asks the platform for it, as sl_window_set_size does; without a bound window it
   does nothing. While a script is loaded, a window adds no host device to input, sonar.input.seats leaves the
   seating alone, and sl_runtime_start runs only
   deterministic at the script's video rate. A script stays loaded until input stops. */
typedef struct sl_input_script_desc {
    const char* text; /* need not be NUL-terminated; copied */
    size_t size;
    sl_rate video_rate; /* the run's (sl_runtime_desc); zero: 60000/1001 */
} sl_input_script_desc;

typedef struct sl_input_script_error {
    uint32_t line;       /* from 1 */
    const char* message; /* static text */
} sl_input_script_error;

/* Checks a whole script, then delivers every device step at once and keeps the set steps. SL_ERROR_INVALID_ARGUMENT
   with *error set (when not NULL) for a malformed line, an unknown control, axis or setting, a value out of range,
   a step on a device not added or an add of one already there, a retrace before the line before's or past what
   the clock reaches, or an invalid rate; SL_ERROR_BUSY while the runtime runs, a script is loaded, a device is
   added or a replay is active; SL_ERROR_OUT_OF_MEMORY, with nothing delivered, when the script could send more
   events than input's queue has free: its device steps times one more than the largest profile's buttons and
   axes. SL_ERROR_NOT_INITIALIZED before sl_input_init. Main thread, before the runtime starts. */
SL_DEV_API sl_result sl_input_script_load(const sl_input_script_desc* desc, sl_input_script_error* error);
/* Nonzero while a script is loaded. Any thread. */
SL_DEV_API int sl_input_script_is_loaded(void);

SL_EXTERN_C_END

#endif
