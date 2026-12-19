// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   Input: devices, bindings, virtual controller profiles, per-tick and per-retrace partitioning, rumble, recording
   and replay.

   Layers, from the device up:

     backend      reports devices and timestamped raw events (gamepad buttons and axes, keys, mouse buttons) on the
                  main thread. SDL3 is one backend; a synthetic backend drives tests. Backends see only this header.
     bindings     map device inputs, or combinations of them, onto the controls of a port's profile. A hold can
                  become a toggle. Deadzones apply here, in device space.
     profile      the virtual controller the game sees; the GameCube's is the only one. A profile is data: its
                  buttons, sticks and triggers, and how each is quantized to the console's values.
     partitions   the game side reads a port's profile state as of a deadline. Each tick has one (its scheduled
                  start, TickClock wall_ns), and so does each retrace (RetraceClock::deadline). An event belongs to
                  the first partition whose deadline is at or after its timestamp: events up to the deadline
                  belong to that tick, later ones wait. The partitions are a function of event timestamps and
                  deadlines only, so the same physical input gives the same ticks at any display rate.

   Lifetime. The library has one input module: sl_input_init starts it after sl_init, and sl_input_shutdown or
   sl_shutdown stops it. While it is stopped, calls fail with SL_ERROR_NOT_INITIALIZED or return zero, and
   beginning a partition does nothing.

   Threads. Two sides meet in this module:
     main side    the main thread: the backend's calls, ports and settings (but a port's rumble strength, set on
                  any thread), sl_input_update.
     game side    begins partitions, reads states, records and replays. Once the runtime runs, it begins the
                  partitions itself, under its lock, before the game's retrace callbacks: at each tick boundary the
                  retraces the previous tick still held, then the tick (its wall_ns), then the new tick's first
                  retrace; every later retrace as it fires, on whichever thread fires it. Otherwise the caller
                  begins them with sl_input_begin_tick and sl_input_begin_retrace.
   Profile events go from the main side to the game side through a lock-free single-producer single-consumer
   queue; rumble commands go back through per-port atomics, and rumble strengths sit in others. Nothing allocates
   per event, tick or retrace.

   Game-side calls may overlap only as follows. Beginning a retrace changes the retrace view and nothing a tick
   view read sees; beginning a tick changes both views.
     tick view     readable on any thread while a retrace begins on another, but never while a tick begins: read it
                   in the game's frame on the thread that drives ticks, on a game thread holding the CPU token
                   (the runtime begins partitions only on threads holding it), or in a retrace callback.
     retrace view  readable only where no partition can begin meanwhile: in a retrace callback (the runtime has
                   begun the retrace by then), or on a game thread holding the CPU token.
     the rest      beginning partitions yourself, recording and replay: one thread at a time, and not while the
                   runtime may begin a partition elsewhere, so in a retrace callback or holding the CPU token.
                   sl_input_rumble may be called from any thread at any time.
   In callback mode the main thread is both sides and every call is safe.

   Delivery. An event reaches its partition only if the main side reported it before the game side began that
   partition. In callback mode the runtime calls the loop's pump (sl_loop_desc) before anything due by then
   begins, so every event the platform delivered by a deadline is in that deadline's partition, at any
   presentation rate. A game-thread main loop reports what its backend has before it waits for the next tick; the
   window's pump drains at the last pump before a deadline (window.h, sl_window_pump), so the same holds for
   events the platform delivered by then. An event that arrives after its partition began joins the next one, as
   one can when a present stalls more than two of the pump's intervals just before a deadline. Recordings capture the
   partitions as they happened, so replays are exact either way.

   Recording. A recording holds the profile events and partitions the game side saw, and a start block: how the run
   started. The block holds the program (sl_init_desc's app name, port version and package version, sl_get_version
   and the build id), the packages fs has mounted, the calendar os started at, every registered TICK setting's value
   in effect (settings.h), the port's own bytes, and, given a save store, every save it holds. At each tick boundary
   the recording also holds the TICK settings whose value in effect that boundary changed, and those registered
   since the boundary before. A replay publishes the same partitions and gives the settings back at the same
   boundaries, whatever the devices and deadlines then. A port seeds a memory store with the recorded saves
   (sl_input_replay_import_saves), so a replay saves where the record run saved without reading or changing the
   player's. The format is SLIR version 2; `sl-replay show` prints a recording.

   A recording cut short. The bytes of each tick and each retrace go to the recording's write as it begins, and a
   boundary's settings at the boundary, so a program that stops without ending its recording (a crash, a kill, a
   hang) has written the recording up to the partition the game was in, when its write keeps nothing back. Such a
   recording is valid without its end: it replays up to its last whole record, which brings a game that reads the
   same input back to where it stopped. sl_input_replay_info.complete tells the two apart. */
#ifndef SONAR_INPUT_H
#define SONAR_INPUT_H

#include <sonar/rate.h>
#include <sonar/save.h>
#include <sonar/os.h>
#include <sonar/sonar.h>

SL_EXTERN_C_BEGIN

#define SL_INPUT_MAX_PORTS 8     /**< most ports: sl_input_desc.port_count's limit */
#define SL_INPUT_MAX_AXES 16     /**< most axes a profile has: sl_input_state.axes's size */
#define SL_INPUT_MAX_STICKS 4    /**< most sticks a profile has */
#define SL_INPUT_MAX_TRIGGERS 4  /**< most analog triggers a profile has */
#define SL_INPUT_MAX_BINDINGS 64 /**< most bindings a port holds */
#define SL_INPUT_MAX_COMBO 4     /**< most sources one binding combines */
#define SL_INPUT_PORT_NONE 0xFFu /**< no port: a device's without one, or sl_input_desc.keyboard_port for none */

/** A device the backend reported: sl_input_device_add makes one, and sl_input_device_remove or the input module's
    stop forgets it. A zero handle is invalid. */
typedef struct sl_input_device {
    uint32_t id; /**< the device's number; 0 for none */
} sl_input_device;

/* ---- Profiles ---------------------------------------------------------------------------------------------- */

/** A virtual controller, the one a port's state follows. SL_INPUT_PROFILE_GAMECUBE is the GameCube pad (The
    GameCube profile, below). SL_INPUT_PROFILE_NONE is no profile: sl_input_default_bindings has no bindings for it,
    and as sl_input_desc.profile it means the GameCube's. */
typedef enum sl_input_profile { SL_INPUT_PROFILE_NONE = 0, SL_INPUT_PROFILE_GAMECUBE = 1 } sl_input_profile;

/** Which partition a read sees. */
typedef enum sl_input_view {
    /** As of the current tick's deadline: for games that read their pads once per frame. */
    SL_INPUT_VIEW_TICK = 0,
    /** As of the latest retrace's deadline: for pad reads in retrace callbacks and retrace loops. */
    SL_INPUT_VIEW_RETRACE = 1
} sl_input_view;

/** A port's state in any profile. buttons and axes are the state as of the partition's deadline: what polling the
    controller at that instant returned. pressed and released hold every transition during the partition, so a tap
    shorter than one partition shows in pressed and released while buttons no longer has it; polled hardware
    missed such taps, and kits that reproduce it compute their own edges from successive states. */
typedef struct sl_input_state {
    uint8_t connected;  /**< nonzero while a device drives the port */
    uint8_t profile;    /**< sl_input_profile */
    uint8_t axis_count; /**< axes in use by the profile */
    uint8_t reserved;   /**< 0 */
    uint64_t buttons;   /**< bit n: the profile's button n, held */
    uint64_t pressed;   /**< went down during the partition */
    uint64_t released;  /**< went up during the partition */
    /** The profile's axes, the first axis_count in use; the GameCube profile's are SL_INPUT_GC_AXIS_*. */
    int32_t axes[SL_INPUT_MAX_AXES];
} sl_input_state;

/* ---- The GameCube profile ---------------------------------------------------------------------------------- */

/** Button bits, in the layout of the console's PADStatus.button, so a kit copies them unchanged. */
enum {
    SL_INPUT_GC_BIT_LEFT = 0,  /**< the control pad's left */
    SL_INPUT_GC_BIT_RIGHT = 1, /**< the control pad's right */
    SL_INPUT_GC_BIT_DOWN = 2,  /**< the control pad's down */
    SL_INPUT_GC_BIT_UP = 3,    /**< the control pad's up */
    SL_INPUT_GC_BIT_Z = 4,     /**< the Z button */
    SL_INPUT_GC_BIT_R = 5,     /**< R's digital click */
    SL_INPUT_GC_BIT_L = 6,     /**< L's digital click */
    SL_INPUT_GC_BIT_A = 8,     /**< the A button */
    SL_INPUT_GC_BIT_B = 9,     /**< the B button */
    SL_INPUT_GC_BIT_X = 10,    /**< the X button */
    SL_INPUT_GC_BIT_Y = 11,    /**< the Y button */
    SL_INPUT_GC_BIT_START = 12 /**< the START/PAUSE button */
};
/** @name GameCube button masks: 1 shifted left by the bit above, for sl_input_gc_pad.buttons */
/** @{ */
#define SL_INPUT_GC_BUTTON_LEFT 0x0001u  /**< SL_INPUT_GC_BIT_LEFT's mask */
#define SL_INPUT_GC_BUTTON_RIGHT 0x0002u /**< SL_INPUT_GC_BIT_RIGHT's mask */
#define SL_INPUT_GC_BUTTON_DOWN 0x0004u  /**< SL_INPUT_GC_BIT_DOWN's mask */
#define SL_INPUT_GC_BUTTON_UP 0x0008u    /**< SL_INPUT_GC_BIT_UP's mask */
#define SL_INPUT_GC_BUTTON_Z 0x0010u     /**< SL_INPUT_GC_BIT_Z's mask */
#define SL_INPUT_GC_BUTTON_R 0x0020u     /**< SL_INPUT_GC_BIT_R's mask */
#define SL_INPUT_GC_BUTTON_L 0x0040u     /**< SL_INPUT_GC_BIT_L's mask */
#define SL_INPUT_GC_BUTTON_A 0x0100u     /**< SL_INPUT_GC_BIT_A's mask */
#define SL_INPUT_GC_BUTTON_B 0x0200u     /**< SL_INPUT_GC_BIT_B's mask */
#define SL_INPUT_GC_BUTTON_X 0x0400u     /**< SL_INPUT_GC_BIT_X's mask */
#define SL_INPUT_GC_BUTTON_Y 0x0800u     /**< SL_INPUT_GC_BIT_Y's mask */
#define SL_INPUT_GC_BUTTON_START 0x1000u /**< SL_INPUT_GC_BIT_START's mask */
/** @} */

/** Axes of sl_input_state in the GameCube profile. Sticks are signed 8-bit, up and right positive; triggers are
    0 to 255. */
enum {
    SL_INPUT_GC_AXIS_STICK_X = 0,    /**< the control stick's x */
    SL_INPUT_GC_AXIS_STICK_Y = 1,    /**< the control stick's y */
    SL_INPUT_GC_AXIS_SUBSTICK_X = 2, /**< the C stick's x */
    SL_INPUT_GC_AXIS_SUBSTICK_Y = 3, /**< the C stick's y */
    SL_INPUT_GC_AXIS_TRIGGER_L = 4,  /**< L's analog travel */
    SL_INPUT_GC_AXIS_TRIGGER_R = 5,  /**< R's analog travel */
    SL_INPUT_GC_AXIS_COUNT = 6       /**< the axes the profile uses */
};
/** The GameCube profile's sticks, for SL_INPUT_CONTROL_STICK, SL_INPUT_CONTROL_STICK_DIR and the stick settings:
    SL_INPUT_GC_STICK_MAIN is the control stick, SL_INPUT_GC_STICK_C the C stick. */
enum { SL_INPUT_GC_STICK_MAIN = 0, SL_INPUT_GC_STICK_C = 1 };
/** The GameCube profile's analog triggers, for SL_INPUT_CONTROL_TRIGGER and the trigger settings:
    SL_INPUT_GC_TRIGGER_L is L, SL_INPUT_GC_TRIGGER_R is R. */
enum { SL_INPUT_GC_TRIGGER_L = 0, SL_INPUT_GC_TRIGGER_R = 1 };

/** One GameCube pad as PADRead reported it. */
typedef struct sl_input_gc_pad {
    uint16_t buttons;  /**< SL_INPUT_GC_BUTTON_* held */
    uint16_t pressed;  /**< went down during the partition */
    uint16_t released; /**< went up during the partition */
    int8_t stick_x;    /**< the control stick's x, right positive */
    int8_t stick_y;    /**< the control stick's y, up positive */
    int8_t substick_x; /**< the C stick's x, right positive */
    int8_t substick_y; /**< the C stick's y, up positive */
    uint8_t trigger_l; /**< L's analog travel, 0 to 255 */
    uint8_t trigger_r; /**< R's analog travel, 0 to 255 */
    uint8_t connected; /**< zero: PAD_ERR_NO_CONTROLLER, every other field zero */
} sl_input_gc_pad;

/* ---- Bindings ---------------------------------------------------------------------------------------------- */

/** @name A profile control: what a binding drives. */
/** @{ */
#define SL_INPUT_CONTROL_BUTTON(bit) ((uint16_t)(bit))                               /**< button `bit`, 0 to 63 */
#define SL_INPUT_CONTROL_STICK(n) ((uint16_t)(0x100u | (n)))                         /**< stick n, from an axis pair */
#define SL_INPUT_CONTROL_STICK_DIR(n, dir) ((uint16_t)(0x200u | ((n) << 2) | (dir))) /**< stick n, fully in dir */
#define SL_INPUT_CONTROL_TRIGGER(n) ((uint16_t)(0x300u | (n)))                       /**< analog trigger n */
/** @} */
/** The directions SL_INPUT_CONTROL_STICK_DIR takes: up, down, left and right. */
enum { SL_INPUT_DIR_UP = 0, SL_INPUT_DIR_DOWN = 1, SL_INPUT_DIR_LEFT = 2, SL_INPUT_DIR_RIGHT = 3 };

/** What kind of device input an sl_input_source is, and what its code numbers. */
typedef enum sl_input_source_kind {
    SL_INPUT_SOURCE_NONE = 0,           /**< none: an unused slot of sl_input_binding.sources */
    SL_INPUT_SOURCE_GAMEPAD_BUTTON = 1, /**< code: sl_input_gamepad_button */
    SL_INPUT_SOURCE_GAMEPAD_AXIS = 2,   /**< code: sl_input_gamepad_axis */
    SL_INPUT_SOURCE_KEY = 3,            /**< code: USB HID usage, as SDL scancodes are, below 512 */
    SL_INPUT_SOURCE_MOUSE_BUTTON = 4    /**< code: 1 left, 2 middle, 3 right, 4 and 5 side, as SDL numbers them */
} sl_input_source_kind;

/** One device input. An axis drives a stick or trigger with its value, or a button when it is pushed at least
    halfway in `direction`; direction -1 also inverts an axis that drives a stick or trigger. */
typedef struct sl_input_source {
    uint8_t kind;     /**< sl_input_source_kind */
    int8_t direction; /**< axes: +1 or -1; 0 means +1 */
    uint16_t code;    /**< the button, axis, key or mouse button, as kind numbers them */
} sl_input_source;

/** The binding turns into a toggle: each press of its sources flips the control. Digital controls only: a whole
    stick refuses it, and a trigger with it reads fully pressed or released. */
#define SL_INPUT_BINDING_TOGGLE 0x1u

/** Drives `control` from device inputs. A button, a stick direction or a trigger is active while every source
    given is held: one source is a plain binding, several are a combination. A stick takes its X axis from
    sources[0] and its Y axis from sources[1]. A trigger takes its analog value from an axis in sources[0], or is
    fully pressed while a digital source is held. Several bindings may drive one control: buttons are ORed, the
    stick or trigger pushed furthest wins. */
typedef struct sl_input_binding {
    uint16_t control; /**< SL_INPUT_CONTROL_* */
    uint16_t flags;   /**< SL_INPUT_BINDING_* */
    /** The device inputs, at least one; a slot whose kind is SL_INPUT_SOURCE_NONE is unused. */
    sl_input_source sources[SL_INPUT_MAX_COMBO];
} sl_input_binding;

/* ---- Devices and the backend ------------------------------------------------------------------------------- */

/** What a device is, which says what events it reports. */
typedef enum sl_input_device_kind {
    SL_INPUT_DEVICE_GAMEPAD = 1,  /**< gamepad buttons and axes */
    SL_INPUT_DEVICE_KEYBOARD = 2, /**< keys */
    SL_INPUT_DEVICE_MOUSE = 3     /**< mouse buttons */
} sl_input_device_kind;

/** Gamepad buttons and axes, numbered as SDL3 numbers them, so the SDL3 backend passes its values through. */
typedef enum sl_input_gamepad_button {
    SL_INPUT_GAMEPAD_SOUTH = 0,           /**< the bottom face button */
    SL_INPUT_GAMEPAD_EAST = 1,            /**< the right face button */
    SL_INPUT_GAMEPAD_WEST = 2,            /**< the left face button */
    SL_INPUT_GAMEPAD_NORTH = 3,           /**< the top face button */
    SL_INPUT_GAMEPAD_BACK = 4,            /**< the left center button: Back, Select or View */
    SL_INPUT_GAMEPAD_GUIDE = 5,           /**< the center button, often the maker's logo */
    SL_INPUT_GAMEPAD_START = 6,           /**< the right center button: Start, Options or Menu */
    SL_INPUT_GAMEPAD_LEFT_STICK = 7,      /**< the left stick, pressed in */
    SL_INPUT_GAMEPAD_RIGHT_STICK = 8,     /**< the right stick, pressed in */
    SL_INPUT_GAMEPAD_LEFT_SHOULDER = 9,   /**< the left shoulder button */
    SL_INPUT_GAMEPAD_RIGHT_SHOULDER = 10, /**< the right shoulder button */
    SL_INPUT_GAMEPAD_DPAD_UP = 11,        /**< the D-pad's up */
    SL_INPUT_GAMEPAD_DPAD_DOWN = 12,      /**< the D-pad's down */
    SL_INPUT_GAMEPAD_DPAD_LEFT = 13,      /**< the D-pad's left */
    SL_INPUT_GAMEPAD_DPAD_RIGHT = 14,     /**< the D-pad's right */
    SL_INPUT_GAMEPAD_BUTTON_COUNT = 32    /**< codes below this are accepted */
} sl_input_gamepad_button;

/** Gamepad axes, numbered as SDL3 numbers them. */
typedef enum sl_input_gamepad_axis {
    SL_INPUT_GAMEPAD_LEFT_X = 0,        /**< the left stick's x: -32768 to 32767, positive right */
    SL_INPUT_GAMEPAD_LEFT_Y = 1,        /**< the left stick's y: positive down */
    SL_INPUT_GAMEPAD_RIGHT_X = 2,       /**< the right stick's x, as LEFT_X */
    SL_INPUT_GAMEPAD_RIGHT_Y = 3,       /**< the right stick's y, as LEFT_Y */
    SL_INPUT_GAMEPAD_LEFT_TRIGGER = 4,  /**< the left trigger: 0 to 32767 */
    SL_INPUT_GAMEPAD_RIGHT_TRIGGER = 5, /**< the right trigger, as LEFT_TRIGGER */
    SL_INPUT_GAMEPAD_AXIS_COUNT = 8     /**< codes below this are accepted */
} sl_input_gamepad_axis;

/** Keys: USB HID usages from the keyboard page, as the platform reports them, named as on a US layout by their
    position. NONUSHASH and NONUSBACKSLASH are the keys some other layouts add beside Return and left Shift;
    APPLICATION is the menu key and GUI the Windows or Command key. A key code is below SL_INPUT_KEY_COUNT. */
typedef enum sl_input_key {
    SL_INPUT_KEY_A = 4,
    SL_INPUT_KEY_B = 5,
    SL_INPUT_KEY_C = 6,
    SL_INPUT_KEY_D = 7,
    SL_INPUT_KEY_E = 8,
    SL_INPUT_KEY_F = 9,
    SL_INPUT_KEY_G = 10,
    SL_INPUT_KEY_H = 11,
    SL_INPUT_KEY_I = 12,
    SL_INPUT_KEY_J = 13,
    SL_INPUT_KEY_K = 14,
    SL_INPUT_KEY_L = 15,
    SL_INPUT_KEY_M = 16,
    SL_INPUT_KEY_N = 17,
    SL_INPUT_KEY_O = 18,
    SL_INPUT_KEY_P = 19,
    SL_INPUT_KEY_Q = 20,
    SL_INPUT_KEY_R = 21,
    SL_INPUT_KEY_S = 22,
    SL_INPUT_KEY_T = 23,
    SL_INPUT_KEY_U = 24,
    SL_INPUT_KEY_V = 25,
    SL_INPUT_KEY_W = 26,
    SL_INPUT_KEY_X = 27,
    SL_INPUT_KEY_Y = 28,
    SL_INPUT_KEY_Z = 29,
    SL_INPUT_KEY_1 = 30,
    SL_INPUT_KEY_2 = 31,
    SL_INPUT_KEY_3 = 32,
    SL_INPUT_KEY_4 = 33,
    SL_INPUT_KEY_5 = 34,
    SL_INPUT_KEY_6 = 35,
    SL_INPUT_KEY_7 = 36,
    SL_INPUT_KEY_8 = 37,
    SL_INPUT_KEY_9 = 38,
    SL_INPUT_KEY_0 = 39,
    SL_INPUT_KEY_RETURN = 40,
    SL_INPUT_KEY_ESCAPE = 41,
    SL_INPUT_KEY_BACKSPACE = 42,
    SL_INPUT_KEY_TAB = 43,
    SL_INPUT_KEY_SPACE = 44,
    SL_INPUT_KEY_MINUS = 45,
    SL_INPUT_KEY_EQUALS = 46,
    SL_INPUT_KEY_LEFTBRACKET = 47,
    SL_INPUT_KEY_RIGHTBRACKET = 48,
    SL_INPUT_KEY_BACKSLASH = 49,
    SL_INPUT_KEY_NONUSHASH = 50,
    SL_INPUT_KEY_SEMICOLON = 51,
    SL_INPUT_KEY_APOSTROPHE = 52,
    SL_INPUT_KEY_GRAVE = 53,
    SL_INPUT_KEY_COMMA = 54,
    SL_INPUT_KEY_PERIOD = 55,
    SL_INPUT_KEY_SLASH = 56,
    SL_INPUT_KEY_CAPSLOCK = 57,
    SL_INPUT_KEY_F1 = 58,
    SL_INPUT_KEY_F2 = 59,
    SL_INPUT_KEY_F3 = 60,
    SL_INPUT_KEY_F4 = 61,
    SL_INPUT_KEY_F5 = 62,
    SL_INPUT_KEY_F6 = 63,
    SL_INPUT_KEY_F7 = 64,
    SL_INPUT_KEY_F8 = 65,
    SL_INPUT_KEY_F9 = 66,
    SL_INPUT_KEY_F10 = 67,
    SL_INPUT_KEY_F11 = 68,
    SL_INPUT_KEY_F12 = 69,
    SL_INPUT_KEY_PRINTSCREEN = 70,
    SL_INPUT_KEY_SCROLLLOCK = 71,
    SL_INPUT_KEY_PAUSE = 72,
    SL_INPUT_KEY_INSERT = 73,
    SL_INPUT_KEY_HOME = 74,
    SL_INPUT_KEY_PAGEUP = 75,
    SL_INPUT_KEY_DELETE = 76,
    SL_INPUT_KEY_END = 77,
    SL_INPUT_KEY_PAGEDOWN = 78,
    SL_INPUT_KEY_RIGHT = 79,
    SL_INPUT_KEY_LEFT = 80,
    SL_INPUT_KEY_DOWN = 81,
    SL_INPUT_KEY_UP = 82,
    SL_INPUT_KEY_NUMLOCK = 83,
    SL_INPUT_KEY_KP_DIVIDE = 84,
    SL_INPUT_KEY_KP_MULTIPLY = 85,
    SL_INPUT_KEY_KP_MINUS = 86,
    SL_INPUT_KEY_KP_PLUS = 87,
    SL_INPUT_KEY_KP_ENTER = 88,
    SL_INPUT_KEY_KP_1 = 89,
    SL_INPUT_KEY_KP_2 = 90,
    SL_INPUT_KEY_KP_3 = 91,
    SL_INPUT_KEY_KP_4 = 92,
    SL_INPUT_KEY_KP_5 = 93,
    SL_INPUT_KEY_KP_6 = 94,
    SL_INPUT_KEY_KP_7 = 95,
    SL_INPUT_KEY_KP_8 = 96,
    SL_INPUT_KEY_KP_9 = 97,
    SL_INPUT_KEY_KP_0 = 98,
    SL_INPUT_KEY_KP_PERIOD = 99,
    SL_INPUT_KEY_NONUSBACKSLASH = 100,
    SL_INPUT_KEY_APPLICATION = 101,
    SL_INPUT_KEY_F13 = 104,
    SL_INPUT_KEY_F14 = 105,
    SL_INPUT_KEY_F15 = 106,
    SL_INPUT_KEY_F16 = 107,
    SL_INPUT_KEY_F17 = 108,
    SL_INPUT_KEY_F18 = 109,
    SL_INPUT_KEY_F19 = 110,
    SL_INPUT_KEY_F20 = 111,
    SL_INPUT_KEY_F21 = 112,
    SL_INPUT_KEY_F22 = 113,
    SL_INPUT_KEY_F23 = 114,
    SL_INPUT_KEY_F24 = 115,
    SL_INPUT_KEY_LCTRL = 224,
    SL_INPUT_KEY_LSHIFT = 225,
    SL_INPUT_KEY_LALT = 226,
    SL_INPUT_KEY_LGUI = 227,
    SL_INPUT_KEY_RCTRL = 228,
    SL_INPUT_KEY_RSHIFT = 229,
    SL_INPUT_KEY_RALT = 230,
    SL_INPUT_KEY_RGUI = 231,
    SL_INPUT_KEY_COUNT = 512
} sl_input_key;

/** The device can rumble. */
#define SL_INPUT_DEVICE_CAN_RUMBLE 0x1u

/** The physical controller family detected for a gamepad, used for button labels and default layouts. */
typedef enum sl_input_controller_type {
    SL_INPUT_CONTROLLER_UNKNOWN = 0,         /**< not detected or not a gamepad */
    SL_INPUT_CONTROLLER_GENERIC = 1,         /**< generic or unbranded gamepad */
    SL_INPUT_CONTROLLER_XBOX = 2,            /**< Xbox 360, Xbox One, Series X|S or XInput layout */
    SL_INPUT_CONTROLLER_PLAYSTATION = 3,     /**< DualShock / DualSense (Cross, Circle, Square, Triangle) */
    SL_INPUT_CONTROLLER_NINTENDO_SWITCH = 4, /**< Nintendo Switch Pro or Joy-Con (East=A, South=B) */
    SL_INPUT_CONTROLLER_GAMECUBE = 5         /**< GameCube controller or adapter */
} sl_input_controller_type;

/** A device for sl_input_device_add. */
typedef struct sl_input_device_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_input_device_desc); /**< in C: SL_SIZE(sl_input_device_desc) */
    sl_input_device_kind kind;                               /**< required */
    uint32_t caps;                                           /**< SL_INPUT_DEVICE_* */
    uint64_t backend_id;    /**< the backend's own id for the device, handed back to it in callbacks */
    uint64_t persistent_id; /**< the same for one physical device across reconnects, such as a hash of its GUID
                                 and serial; 0: none, so a reconnect is a new device */
    const char* name;       /**< UTF-8, for the player to know it by, such as "DualSense Wireless Controller";
                                 copied, cut to SL_INPUT_DEVICE_NAME_SIZE - 1 bytes; NULL: none */
    const char* product;    /**< UTF-8, the same for every device of its model and different between models, such
                                 as SDL's GUID in hex, for settings kept by model; copied and cut as name; NULL: none */
    sl_input_controller_type controller_type; /**< detected controller family; 0: auto-detect from name/kind */
} sl_input_device_desc;

/** sl_input_device_info's name and product: their size with the terminator. */
#define SL_INPUT_DEVICE_NAME_SIZE 64

/** A device as sl_input_device_get_info gives it. */
typedef struct sl_input_device_info {
    uint32_t struct_size SL_SIZE_INIT(sl_input_device_info); /**< in C: SL_SIZE(sl_input_device_info) */
    sl_input_device_kind kind;                               /**< as added */
    uint32_t caps;                                           /**< SL_INPUT_DEVICE_* */
    uint32_t port;                                           /**< SL_INPUT_PORT_NONE: none */
    uint64_t backend_id;                                     /**< as added */
    uint64_t persistent_id;                                  /**< as added */
    char name[SL_INPUT_DEVICE_NAME_SIZE];                    /**< as added, terminated; empty for none */
    char product[SL_INPUT_DEVICE_NAME_SIZE];                 /**< as added, terminated; empty for none */
    sl_input_controller_type controller_type; /**< active controller family (override if set, else detected) */
    sl_input_controller_type detected_type;   /**< auto-detected controller family */
} sl_input_device_info;

/** What an sl_input_event reports; each kind of device reports its own. */
typedef enum sl_input_event_type {
    SL_INPUT_EVENT_GAMEPAD_BUTTON = 1, /**< code: sl_input_gamepad_button; value: nonzero while held */
    SL_INPUT_EVENT_GAMEPAD_AXIS = 2,   /**< code: sl_input_gamepad_axis; value: as that enum describes */
    SL_INPUT_EVENT_KEY = 3,            /**< code: USB HID usage; value: nonzero while held */
    SL_INPUT_EVENT_MOUSE_BUTTON = 4    /**< code: SDL's button number; value: nonzero while held */
} sl_input_event_type;

/** One raw device event. time_ns is on the runtime's time source, the clock tick deadlines use. A backend
    reports events in time order; one stamped earlier than an event already reported counts as simultaneous with
    it. */
typedef struct sl_input_event {
    uint64_t time_ns; /**< when it happened, in nanoseconds */
    uint16_t type;    /**< sl_input_event_type */
    uint16_t code;    /**< the button, axis or key, as type numbers them */
    int32_t value;    /**< as type says: nonzero while held, or the axis's value */
} sl_input_event;

/** What the module asks of the backend. Called on the main thread, from sl_input_update and sl_input_shutdown. */
typedef struct sl_input_backend {
    uint32_t struct_size SL_SIZE_INIT(sl_input_backend); /**< in C: SL_SIZE(sl_input_backend) */
    /** Sets a rumbling device's motor: intensity 0 stops it, 1 is full strength. hard_stop is nonzero when the
        game asked for a hard stop (the motor brakes) rather than a stop (it coasts). NULL: the window system's
        gamepads (window.h), and nowhere while it is stopped. */
    void (*rumble)(void* user, sl_input_device device, uint64_t backend_id, float intensity, int hard_stop);
    void* user; /**< passed to rumble as its first argument */
} sl_input_backend;

/** How sl_input_init starts the input module. A zeroed field means its documented default. */
typedef struct sl_input_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_input_desc); /**< in C: SL_SIZE(sl_input_desc) */
    uint32_t port_count;                              /**< 1 to SL_INPUT_MAX_PORTS; 0: 4 */
    sl_input_profile profile;                         /**< every port's profile; 0: GameCube */
    uint32_t event_capacity;         /**< profile events in flight from the main side to the game side; 0: 4096 */
    uint32_t keyboard_port;          /**< the port keyboards and mice join; 0: port 0; SL_INPUT_PORT_NONE: none */
    const sl_input_backend* backend; /**< copied by sl_input_init; NULL: the window system's gamepads */
} sl_input_desc;

/* ---- Lifetime ---------------------------------------------------------------------------------------------- */

/** Starts the library's input module; NULL desc means every default. Every port starts disconnected, with the
    default bindings of its profile, and devices take ports by plug (sl_input_set_seating). SL_ERROR_NOT_INITIALIZED
    before sl_init, SL_ERROR_ALREADY_INITIALIZED while started, SL_ERROR_INVALID_ARGUMENT for a port_count above
    SL_INPUT_MAX_PORTS, an event_capacity above 1048576, an unknown profile or a keyboard_port at or above the port
    count other than SL_INPUT_PORT_NONE, SL_ERROR_OUT_OF_MEMORY when memory runs out. Main thread. */
SL_API sl_result sl_input_init(const sl_input_desc* desc);
/** Stops it: rumbling devices get a stop through the backend, devices are forgotten, a replay ends and a recording in
    progress is dropped without its end (stop it first to keep it). Calls running on other threads finish first; later
    ones fail as before sl_input_init. sl_shutdown does this too. Main thread, not from the backend's or a recording's
    callbacks. */
SL_API void sl_input_shutdown(void);
/** Nonzero while started. Any thread. */
SL_API int sl_input_is_initialized(void);
/** Ports, from desc.port_count; 0 while stopped. Any thread. */
SL_API uint32_t sl_input_port_count(void);

/* ---- Main side: the backend -------------------------------------------------------------------------------- */

/** Adds a device at time_ns and assigns it a port by the seating (sl_input_set_seating). By plug, keyboards and
    mice join desc.keyboard_port; a gamepad returns to the port it was removed from when its persistent_id matches,
    or else takes the lowest port with no gamepad, preferring ports no removed gamepad is waiting for; with every
    port's gamepad taken, a gamepad gets no port. By press, a gamepad returns to its port as by plug but otherwise
    gets none until it claims one, and keyboards and mice join the port a keyboard claimed, or none. A port with a
    device reads as connected. Returns the zero handle while input is stopped, when the device table (64 devices) is
    full, and for a NULL desc or one of an unknown kind. Main thread. */
SL_API sl_input_device sl_input_device_add(const sl_input_device_desc* desc, uint64_t time_ns);
/** Removes a device at time_ns. A port left without devices reads as disconnected, and keeps its place for the
    device: reconnecting it restores the port. SL_ERROR_INVALID_ARGUMENT for a stale device. Main thread. */
SL_API sl_result sl_input_device_remove(sl_input_device device, uint64_t time_ns);
/** Reports one raw event. SL_ERROR_INVALID_ARGUMENT for a stale device, a NULL event, an unknown type, an event
    the device's kind cannot produce, or a code at or above its type's limit: SL_INPUT_GAMEPAD_BUTTON_COUNT,
    SL_INPUT_GAMEPAD_AXIS_COUNT, SL_INPUT_KEY_COUNT, or 32 for mouse buttons. Main thread. */
SL_API sl_result sl_input_device_event(sl_input_device device, const sl_input_event* event);
/** Delivers rumble to the backend and anything the event queue could not take earlier. Once per main loop
    iteration. Main thread. */
SL_API void sl_input_update(void);

/* ---- Main side: ports and settings ------------------------------------------------------------------------- */

/** The device's port, or SL_INPUT_PORT_NONE for a device without one, a stale device, and while input is stopped.
    Main thread. */
SL_API uint32_t sl_input_device_get_port(sl_input_device device);
/** Devices assigned to `port`; 0 for a port out of range. Main thread. */
SL_API uint32_t sl_input_port_device_count(uint32_t port);
/** How devices take ports. */
typedef enum sl_input_seating {
    /** As they are added: keyboards and mice the keyboard port, each gamepad the lowest free one. The default. */
    SL_INPUT_SEATING_PLUG = 0,
    /** As they first press: a device without a port takes the lowest port with no device when it presses Start on a
        gamepad, or Return, the keypad's Enter or Escape on a keyboard, and the press reaches the game. While no port
        has a device or waits for one, any button or key the device's bindings on port 0 read takes port 0 too, so one
        player needs no join; sticks, triggers and mice never take a port. Ports no removed gamepad is waiting for go
        first; with none left, a waiting port is given away. Every keyboard and mouse without a port joins the one a
        keyboard claims, and a gamepad that comes back returns to its port while it waits. With desc.keyboard_port
        SL_INPUT_PORT_NONE, keyboards claim none. */
    SL_INPUT_SEATING_PRESS = 1,
    /** Single-player friendly with automatic local co-op: keyboards and mice always drive desc.keyboard_port (player
        1 by default), and the first gamepad shares that port so the player can switch seamlessly between controller
        and keyboard at any time; each additional gamepad automatically takes the lowest port with no gamepad (player
        2, 3, 4), and removed gamepads reclaim their port on reconnect. */
    SL_INPUT_SEATING_SHARED = 2
} sl_input_seating;

/** Sets how devices take ports from now on. Devices with ports keep them; going to plug, each device without one
    takes a port as plug adds it, in the order they were added. SL_ERROR_INVALID_ARGUMENT for an unknown seating,
    SL_ERROR_NOT_INITIALIZED while input is stopped. sonar.input.seats sets it (sl_input_settings_bind), and a device
    script sets its own (input_script.h). Main thread. */
SL_API sl_result sl_input_set_seating(sl_input_seating seating, uint64_t time_ns);
/** The seating; SL_INPUT_SEATING_PLUG while input is stopped. Main thread. */
SL_API sl_input_seating sl_input_get_seating(void);
/** Moves a device to `port`, or out of every port with SL_INPUT_PORT_NONE, at time_ns, as the player asked: what it
    holds leaves its old port and reaches the new one. A gamepad moved in ends the waiting of a removed one for that
    port. SL_ERROR_INVALID_ARGUMENT for a stale device or a port out of range, SL_ERROR_NOT_INITIALIZED while input
    is stopped. Main thread. */
SL_API sl_result sl_input_device_set_port(sl_input_device device, uint32_t port, uint64_t time_ns);
/** Swaps two ports' devices at time_ns, and which removed gamepads wait for each: the players change places. Each
    port keeps its own bindings and stick and trigger settings. SL_ERROR_INVALID_ARGUMENT for a port out of range,
    SL_ERROR_NOT_INITIALIZED while input is stopped; the same port twice does nothing. Main thread. */
SL_API sl_result sl_input_port_swap(uint32_t a, uint32_t b, uint64_t time_ns);
/** Splits a port shared by multiple independent device groups (such as a keyboard/mouse pair and a gamepad, or two
    gamepads) by keeping the most recently active group on `port` and moving another group to the lowest free port at
    `time_ns`. Keyboards and mice on `port` count as one group and move together; a mouse without a keyboard on `port`
    is not split out on its own. When activity is tied (or no press has occurred yet), the keyboard/mouse group stays
    on `port` and otherwise the earliest-added gamepad stays. When `moved_device` or `target_port` is non-NULL, writes
    the primary moved device (preferring a keyboard over a mouse if the keyboard/mouse group moved) and its new port.
    Returns SL_OK when a group was moved, SL_ERROR_NOT_FOUND when `port` has fewer than two splittable groups or no
    free port exists, SL_ERROR_INVALID_ARGUMENT for a port out of range, or SL_ERROR_NOT_INITIALIZED while input is
    stopped. Main thread. */
SL_API sl_result sl_input_split_shared_port(uint32_t port, uint64_t time_ns, sl_input_device* moved_device,
                                            uint32_t* target_port);

/** Writes up to `capacity` of the devices added and not removed, in the order they were added, and returns how many
    there are; `out` may be NULL to count them. 0 while input is stopped. Main thread. */
SL_API uint32_t sl_input_device_list(sl_input_device* out, uint32_t capacity);
/** Fills `out` with what the device was added with and its port. SL_ERROR_INVALID_ARGUMENT for a stale device, a NULL
    `out` or one whose struct_size this library cannot fill; SL_ERROR_NOT_INITIALIZED while input is stopped. Main
    thread. */
SL_API sl_result sl_input_device_get_info(sl_input_device device, sl_input_device_info* out);

/** Writes up to `capacity` of a profile's default bindings and returns how many it has; `out` may be NULL to
    count them. 0 for SL_INPUT_PROFILE_NONE and unknown profiles. Any thread, started or not. */
SL_API uint32_t sl_input_default_bindings(sl_input_profile profile, sl_input_binding* out, uint32_t capacity);
/** Writes up to `capacity` of the recommended default bindings for a specific controller family and device kind
    (for example, Xbox/PlayStation modern layout, Nintendo Switch layout, GameCube layout, or ergonomic keyboard)
    and returns how many it has; `out` may be NULL to count them. Any thread, started or not. */
SL_API uint32_t sl_input_default_bindings_for_type(sl_input_profile profile, sl_input_controller_type type,
                                                   sl_input_device_kind kind, sl_input_binding* out, uint32_t capacity);
/** Human-readable name for a controller family ("Xbox", "PlayStation", "Nintendo Switch", "GameCube", "Generic",
    or "Unknown"). Any thread. */
SL_API const char* sl_input_controller_type_name(sl_input_controller_type type);
/** Human-readable label for a gamepad button in the given controller family's notation (such as "Cross" on
    PlayStation or "A" on Xbox). Any thread. */
SL_API const char* sl_input_button_label(sl_input_controller_type type, sl_input_gamepad_button button);
/** Human-readable label for a gamepad axis in the given controller family's notation (such as "L2" on PlayStation
    or "LT" on Xbox). Any thread. */
SL_API const char* sl_input_axis_label(sl_input_controller_type type, sl_input_gamepad_axis axis);
/** Formats a binding source as a human-readable label for display in the UI (using the controller family's button
    and axis names for gamepad sources, and key/mouse names for keyboard and mouse sources). Writes NUL-terminated
    text into `buffer` and returns `buffer` (or "" when buffer is NULL or capacity is 0). Any thread. */
SL_API const char* sl_input_source_label(sl_input_controller_type type, sl_input_source source, char* buffer,
                                         size_t capacity);
/** Human-readable display label for a profile control (`SL_INPUT_CONTROL_*`), returning any port-configured label
    set by `sl_input_set_control_label` or the profile's built-in label (never NULL). Any thread. */
SL_API const char* sl_input_control_label(sl_input_profile profile, uint16_t control);
/** Sets or clears (`label` NULL or empty) a custom human-readable display label for `control` in `profile`, shown in
    the overlay's controller and keyboard remapping table (copied, truncated to 63 bytes). SL_ERROR_INVALID_ARGUMENT
    for an unknown profile. Main thread. */
SL_API sl_result sl_input_set_control_label(sl_input_profile profile, uint16_t control, const char* label);
/** Writes up to `capacity` of the effective bindings currently driving `device` (its own per-device bindings if set,
    otherwise its active controller-type or registered device-kind defaults on a bound desktop window, otherwise its
    port's bindings) and returns how many there are; `out` may be NULL to count them. 0 for a stale device or while
    input is stopped. Main thread. */
SL_API uint32_t sl_input_device_get_effective_bindings(sl_input_device device, sl_input_binding* out,
                                                       uint32_t capacity);
/** Overrides a gamepad's detected controller family (`SL_INPUT_CONTROLLER_UNKNOWN` restores auto-detection).
    SL_ERROR_INVALID_ARGUMENT for a stale device or unknown controller type; SL_ERROR_NOT_INITIALIZED while input is
    stopped. Main thread. */
SL_API sl_result sl_input_device_set_controller_type(sl_input_device device, sl_input_controller_type type);
/** Resets a device's bindings to the recommended defaults for its controller type and device kind, effective at
    `time_ns`, and updates its persisted layout when settings are bound. SL_ERROR_INVALID_ARGUMENT for a stale
    device; SL_ERROR_NOT_INITIALIZED while input is stopped. Main thread. */
SL_API sl_result sl_input_device_reset_bindings(sl_input_device device, uint64_t time_ns);

/** Longest preset name, including the terminating NUL. */
#define SL_INPUT_PRESET_NAME_SIZE 64

/** Describes a built-in or user-saved input binding preset (sl_input_preset_list). */
typedef struct sl_input_preset_info {
    uint32_t struct_size SL_SIZE_INIT(sl_input_preset_info); /**< in C: SL_SIZE(sl_input_preset_info) */
    char name[SL_INPUT_PRESET_NAME_SIZE];                    /**< preset name, NUL-terminated */
    sl_input_profile profile;                                /**< profile the preset targets */
    sl_input_device_kind device_kind;                        /**< gamepad, keyboard, or 0 for any */
    sl_input_controller_type controller_type;                /**< preferred controller family, or 0 for any */
    int32_t builtin;                                         /**< nonzero for a read-only built-in preset */
} sl_input_preset_info;

/** Registers a read-only built-in preset named `name` for `profile` and `device_kind` (copied, up to
    `SL_INPUT_MAX_BINDINGS` bindings), appearing alongside the library's built-in presets in `sl_input_preset_list`.
    When `make_default` is nonzero, it becomes the recommended default layout for `device_kind` in `profile`
    (`sl_input_default_bindings_for_type` and `sl_input_device_reset_bindings`). Cannot overwrite one of the
    library's fixed built-in preset names (`SL_ERROR_INVALID_ARGUMENT`). Cleared by `sl_shutdown`. Main thread. */
SL_API sl_result sl_input_register_preset(const char* name, sl_input_profile profile, sl_input_device_kind device_kind,
                                          const sl_input_binding* bindings, uint32_t count, int make_default);
/** Lists built-in and user-saved presets for `profile` into `out` (up to `capacity`) and returns the total count;
    `out` may be NULL to count them. User presets are read from `config:input_presets`. Main thread. */
SL_API uint32_t sl_input_preset_list(sl_input_profile profile, sl_input_preset_info* out, uint32_t capacity);
/** Saves `count` bindings under a user preset named `name` (letters, digits, spaces, '-', '_') to
    `config:input_presets`. Built-in preset names cannot be overwritten (SL_ERROR_INVALID_ARGUMENT).
    SL_ERROR_INVALID_ARGUMENT for an invalid name, profile, or bindings; SL_ERROR_IO on write failure. Main thread. */
SL_API sl_result sl_input_preset_save(const char* name, sl_input_profile profile, const sl_input_binding* bindings,
                                      uint32_t count);
/** Loads the built-in or user-saved preset `name` for `profile` into `out` (up to `capacity`), writing the loaded
    count to `*count`. SL_ERROR_NOT_FOUND if no such preset exists; SL_ERROR_INVALID_ARGUMENT for bad arguments.
    Main thread. */
SL_API sl_result sl_input_preset_load(const char* name, sl_input_profile profile, sl_input_binding* out,
                                      uint32_t capacity, uint32_t* count);
/** Deletes a user-saved preset named `name` from `config:input_presets`. Built-in presets cannot be deleted
    (SL_ERROR_INVALID_ARGUMENT). SL_ERROR_NOT_FOUND if no such user preset exists. Main thread. */
SL_API sl_result sl_input_preset_delete(const char* name);
/** Loads preset `name` for the device's active port profile (or GameCube when unseated) and applies it to `device`
    at `time_ns`, persisting the layout when settings are bound. SL_ERROR_NOT_INITIALIZED while input is stopped;
    SL_ERROR_INVALID_ARGUMENT for a stale device or invalid name; SL_ERROR_NOT_FOUND when the preset does not exist.
    Main thread. */
SL_API sl_result sl_input_device_apply_preset(sl_input_device device, const char* name, uint64_t time_ns);
/** Replaces the port's bindings with a copy of `count` (at most SL_INPUT_MAX_BINDINGS), effective at time_ns;
    toggles start released. SL_ERROR_INVALID_ARGUMENT, the bindings before kept, for a port out of range, too many
    bindings, NULL bindings with a nonzero count, or a binding with no source, a source of an unknown kind or a code
    past its kind's limit, an unknown flag, a control the profile lacks, or a whole stick not driven by two gamepad
    axes or with SL_INPUT_BINDING_TOGGLE. Main thread. */
SL_API sl_result sl_input_port_set_bindings(uint32_t port, const sl_input_binding* bindings, uint32_t count,
                                            uint64_t time_ns);
/** Writes up to `capacity` of the port's bindings and returns how many it has; `out` may be NULL to count them. 0
    for a port out of range. Main thread. */
SL_API uint32_t sl_input_port_get_bindings(uint32_t port, sl_input_binding* out, uint32_t capacity);

/** Gives a device bindings of its own for a profile, as a controller or a keyboard laid out its own way: on a port of
    that profile it uses them in place of the port's, with the port's stick and trigger settings. Profile
    SL_INPUT_PROFILE_NONE returns it to its port's bindings, and `bindings` and `count` are then not read. Effective at
    time_ns; its toggles start released. Once sl_input_settings_bind ran, the settings file keeps them for each model
    of device and gives them back as one is added (sl_input_settings_bind). SL_ERROR_INVALID_ARGUMENT, the bindings
    before kept, for a stale device, an unknown profile, or bindings sl_input_port_set_bindings refuses for that
    profile; SL_ERROR_NOT_INITIALIZED while input is stopped. Main thread. */
SL_API sl_result sl_input_device_set_bindings(sl_input_device device, sl_input_profile profile,
                                              const sl_input_binding* bindings, uint32_t count, uint64_t time_ns);
/** Writes up to `capacity` of the device's own bindings and returns how many it has, and their profile to *profile
    when profile is not NULL: SL_INPUT_PROFILE_NONE and 0 while it uses its port's, for a stale device and while input
    is stopped. `out` may be NULL to count them. Main thread. */
SL_API uint32_t sl_input_device_get_bindings(sl_input_device device, sl_input_profile* profile, sl_input_binding* out,
                                             uint32_t capacity);

/** Bindings as text, which a player can read, copy out and paste back, and which the settings file keeps: one binding
    a word, words apart by spaces, `<control>=<source>[+<source>...][,toggle]`. A control is the profile's button name
    (the GameCube's: a b x y z l r start up down left right), a stick's (stick, substick), a stick direction's
    (stick-up, substick-left) or a trigger's (trigger-l, trigger-r). A source is `pad:<button>`, `axis:<axis>` or
    `axis:-<axis>` for an axis turned the other way, `key:<key>` or `mouse:<n>`, the button, axis and key by the names
    device scripts use (south, left-x, space; docs/file-formats.md) or by number. A stick takes its X from the first
    source and its Y from the second. The GameCube's defaults begin "a=pad:south b=pad:west x=pad:east". */
#define SL_INPUT_BINDINGS_TEXT_SIZE 8192 /**< room for the text of SL_INPUT_MAX_BINDINGS bindings, with the NUL */
/** Writes `count` bindings of a profile as text, NUL-terminated, into `buffer`, which may be NULL when capacity is 0;
    the text's length without the NUL goes to *length when length is not NULL, also when the buffer is too small. A
    binding the profile cannot use is left out. SL_ERROR_INVALID_ARGUMENT for an unknown profile, NULL bindings with a
    nonzero count, a NULL buffer with a nonzero capacity or a buffer too small. Any thread, started or not. */
SL_API sl_result sl_input_bindings_to_text(sl_input_profile profile, const sl_input_binding* bindings, uint32_t count,
                                           char* buffer, size_t capacity, size_t* length);
/** Reads bindings of a profile from `size` bytes of text, which need not end in a NUL, into `out`, at most `capacity`
    of them, and their number to *count. SL_ERROR_INVALID_ARGUMENT, with the byte offset of the word refused in
    *error_at when error_at is not NULL, for an unknown profile, a NULL count, NULL text with a nonzero size, a NULL
    out with a nonzero capacity, more bindings than capacity, or a word that is not a binding the profile can use.
    Any thread, started or not. */
SL_API sl_result sl_input_bindings_from_text(sl_input_profile profile, const char* text, size_t size,
                                             sl_input_binding* out, uint32_t capacity, uint32_t* count,
                                             size_t* error_at);

/** A stick's settings, in device space: deflections from 0 at rest to 1 at full. A port starts with its profile's;
    the GameCube's are a deadzone of 0.08, a saturation of 0.95, a round gate and a centered origin. */
typedef struct sl_input_stick_settings {
    uint32_t struct_size SL_SIZE_INIT(sl_input_stick_settings); /**< in C: SL_SIZE(sl_input_stick_settings) */
    float deadzone;   /**< radial, 0 to 1: deflections at or below it read as rest, and those above rescale from 0 */
    float saturation; /**< above deadzone, to 1: deflections at or past it read as full */
    uint8_t octagonal_gate; /**< nonzero: the stick is held to the GameCube's octagonal gate */
    int8_t origin_x;        /**< the calibrated origin's offset from the 8-bit center: shifts the values the stick
                                 reaches, as a controller whose stick rested off-center did */
    int8_t origin_y;        /**< as origin_x, for y */
} sl_input_stick_settings;

/** A trigger's settings, in device space: travel from 0 released to 1 fully pressed. A port starts with its
    profile's; the GameCube's are a deadzone of 0.03, a saturation of 0.95 and the click at full travel. */
typedef struct sl_input_trigger_settings {
    uint32_t struct_size SL_SIZE_INIT(sl_input_trigger_settings); /**< in C: SL_SIZE(sl_input_trigger_settings) */
    float deadzone;   /**< 0 to 1: travel at or below it reads as released, and travel above it rescales from 0 */
    float saturation; /**< above deadzone, to 1: travel at or past it reads as full */
    float click;      /**< 0 to 1: the trigger's digital click is down while its rescaled travel is at or past this */
} sl_input_trigger_settings;

/** Sets the port's stick `stick` (SL_INPUT_GC_STICK_* in the GameCube profile), effective at time_ns. The port keeps
    it, whatever devices join or leave, until input stops. SL_ERROR_NOT_INITIALIZED while input is stopped;
    SL_ERROR_INVALID_ARGUMENT for a port out of range, a stick its profile lacks, a NULL settings or one of an unknown
    struct_size, a deadzone or saturation outside 0 to 1, or a saturation not above the deadzone. Main thread. */
SL_API sl_result sl_input_port_set_stick(uint32_t port, uint32_t stick, const sl_input_stick_settings* settings,
                                         uint64_t time_ns);
/** Writes the port's stick `stick` settings to *out, whose struct_size the caller sets. SL_ERROR_NOT_INITIALIZED
    while input is stopped; SL_ERROR_INVALID_ARGUMENT for a port out of range, a stick its profile lacks, or a NULL
    out or one of an unknown struct_size. Main thread. */
SL_API sl_result sl_input_port_get_stick(uint32_t port, uint32_t stick, sl_input_stick_settings* out);
/** Sets the port's trigger `trigger` (SL_INPUT_GC_TRIGGER_* in the GameCube profile), effective at time_ns, as
    sl_input_port_set_stick does a stick; SL_ERROR_INVALID_ARGUMENT also for a click outside 0 to 1. Main thread. */
SL_API sl_result sl_input_port_set_trigger(uint32_t port, uint32_t trigger, const sl_input_trigger_settings* settings,
                                           uint64_t time_ns);
/** Writes the port's trigger `trigger` settings to *out, as sl_input_port_get_stick does a stick's. Main thread. */
SL_API sl_result sl_input_port_get_trigger(uint32_t port, uint32_t trigger, sl_input_trigger_settings* out);

/** The port's rumble strength, from 0 (off) to 1 (full, the default), which sl_input_settings_bind sets; 0 for a
    port out of range. Any thread. */
SL_API float sl_input_port_get_rumble_strength(uint32_t port);

/** Registers the rumble strength, the seating and the devices' layouts as library settings (settings.h), so the
    settings file keeps them and the overlay shows the first two, on the first call; sets every port's strength to the
    first over 100 now and at each change, and the seating to the second now and at the next sl_input_update after
    each change:
      sonar.input.rumble  int 0 to 100, default 100, applied at once
      sonar.input.seats   press (default) or plug, the seating (sl_input_seating); left alone while a device
                          script is loaded, as the script has its own
      sonar.input.layout.*  hidden strings, `sonar.input.layout.<profile>.<device>` a device's own bindings as
                          text (sl_input_device_set_bindings), registered as a device is added and read again at
                          the next sl_input_update after a change; none while a device script is loaded
    A value the settings file or the command line holds is adopted at registration. A restarted input starts every
    port at full strength and seats by plug, so bind again after each sl_input_init; the settings stay registered
    until sl_shutdown. A call after one that failed finishes what it left, and the watch is never installed twice.
    SL_ERROR_NOT_INITIALIZED before sl_init or while input is stopped, or the registration's or the watch's error
    (sl_settings_add_watch). Main thread. A change to a setting may come from any thread. */
SL_API sl_result sl_input_settings_bind(void);

/* ---- Game side: partitions and reads ----------------------------------------------------------------------- */

/** Begins a tick whose deadline is deadline_ns (TickClock's wall_ns): every event at or before it now belongs to
    the tick view. The retrace view never falls behind it. A deadline earlier than the previous tick's counts as
    equal to it. Does nothing while input is stopped.

    The runtime begins every tick and retrace itself (Threads, above). This call and sl_input_begin_retrace are for
    loops it does not drive and for tests; with the runtime running, calling them begins extra partitions. Game
    side. */
SL_API void sl_input_begin_tick(uint64_t deadline_ns);
/** Begins a retrace whose deadline is deadline_ns (RetraceClock::deadline): every event at or before it now
    belongs to the retrace view. Once per retrace, before the game's retrace callbacks. Does nothing while input is
    stopped. The runtime begins retraces itself; this is for loops it does not drive and for tests. Game side. */
SL_API void sl_input_begin_retrace(uint64_t deadline_ns);

/** Writes the port's state in a view to *out. SL_ERROR_INVALID_ARGUMENT for a NULL out, a port out of range or an
    unknown view; SL_ERROR_NOT_INITIALIZED, with *out zeroed, while input is stopped. Game side. */
SL_API sl_result sl_input_read(uint32_t port, sl_input_view view, sl_input_state* out);
/** Writes the port as a GameCube pad to *out; while no device drives the port, every field, connected too, is zero.
    SL_ERROR_UNSUPPORTED when the port has another profile; SL_ERROR_INVALID_ARGUMENT for a NULL out, a port out of
    range or an unknown view; SL_ERROR_NOT_INITIALIZED while input is stopped. *out is zeroed on each failure but a
    NULL out. Game side. */
SL_API sl_result sl_input_gc_read(uint32_t port, sl_input_view view, sl_input_gc_pad* out);
/** Nonzero while the port is connected in the view; 0 for a port out of range or an unknown view. Game side. */
SL_API int sl_input_port_is_connected(uint32_t port, sl_input_view view);

/* ---- Game side: rumble ------------------------------------------------------------------------------------- */

/** A command for a port's motor, as the SDK's PADControlMotor takes it. */
typedef enum sl_input_rumble_command {
    SL_INPUT_RUMBLE_STOP = 0,     /**< PAD_MOTOR_STOP */
    SL_INPUT_RUMBLE_START = 1,    /**< PAD_MOTOR_RUMBLE */
    SL_INPUT_RUMBLE_HARD_STOP = 2 /**< PAD_MOTOR_STOP_HARD */
} sl_input_rumble_command;

/** Sets the port's motor. The latest command per port reaches the port's rumbling devices at the next
    sl_input_update, scaled by the port's rumble strength. SL_ERROR_INVALID_ARGUMENT for a port out of range or an
    unknown command. Any thread. */
SL_API sl_result sl_input_rumble(uint32_t port, sl_input_rumble_command command);
/** Triggers a brief non-blocking rumble pulse on one device (for example, to identify which physical controller
    belongs to a player), overriding game rumble on that device for `duration_ms` milliseconds (clamped to 1..2000)
    and scaled by its port's rumble strength (or port 0's when unseated). Does nothing while a device script is loaded
    or when the device lacks SL_INPUT_DEVICE_CAN_RUMBLE. SL_ERROR_NOT_INITIALIZED while input is stopped;
    SL_ERROR_INVALID_ARGUMENT for a stale device, NaN intensity, or 0 duration. Main thread. */
SL_API sl_result sl_input_device_pulse_rumble(sl_input_device device, float intensity, uint32_t duration_ms);

/* ---- Game side: recording and replay ----------------------------------------------------------------------- */

/** How sl_input_record_start records: where the bytes go, and what the start block holds beyond what the library
    knows (Recording, above). */
typedef struct sl_input_record_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_input_record_desc); /**< in C: SL_SIZE(sl_input_record_desc) */
    /** Receives the recording's bytes in order; returns nonzero on success. Called on the game side, and from the
        runtime's tick boundary, which holds input's lock: it must not call input. Called at the start, and once or
        more for each tick and each retrace as it begins. Required. */
    int (*write)(void* user, const void* data, size_t size);
    void* user; /**< passed to write as its first argument */
    /** The port's own bytes for the start block, copied at the start: what the port needs to start a replay as
        the record run started, such as a random seed (sl_input_replay_info). Optional. */
    const void* port_data;
    size_t port_data_size; /**< port_data's size in bytes; 0: none */
    /** The store the game saves to: every save it holds at the start, as sl_save_export gives it, goes into the
        start block. Id 0: none, and the recording carries no saves. Optional. */
    sl_save_store saves;
} sl_input_record_desc;

/** Starts recording the partitions begun from now on, after the start block. SL_ERROR_INVALID_ARGUMENT for a NULL
    desc or write, or a NULL port_data with a nonzero port_data_size; SL_ERROR_BUSY while recording or replaying,
    SL_ERROR_OUT_OF_MEMORY, or the save store's error when listing or exporting its saves failed; nothing is written
    then. Game side. */
SL_API sl_result sl_input_record_start(const sl_input_record_desc* desc);
/** Ends the recording. While the runtime runs, returns SL_OK and ends it at the next tick boundary, after that
    boundary's settings, as a stop in a retrace callback needs (sl_input_record_get_state says when it has ended);
    when the runtime stops first, it ends there, with no boundary's settings after the last. Otherwise ends it at
    once and flushes it: SL_ERROR_IO when a write failed. SL_ERROR_NOT_FOUND when not recording. Game side. */
SL_API sl_result sl_input_record_stop(void);
/** Where the latest recording is, for sl_input_record_get_state. */
typedef enum sl_input_record_state {
    SL_INPUT_RECORD_NONE = 0,      /**< nothing recorded since sl_input_init, or input is stopped */
    SL_INPUT_RECORD_RECORDING = 1, /**< started and not stopped */
    SL_INPUT_RECORD_ENDING = 2,    /**< stopped, and ending at the next tick boundary */
    SL_INPUT_RECORD_DONE = 3,      /**< the last recording ended with every write done */
    SL_INPUT_RECORD_FAILED = 4     /**< the last recording ended and a write failed */
} sl_input_record_state;

/** Where the latest recording is. Any thread. */
SL_API sl_input_record_state sl_input_record_get_state(void);

/** Size of sl_input_replay_info's names, in bytes, including the terminating NUL. */
#define SL_INPUT_REPLAY_NAME_SIZE 64
/** Most bytes of a build id, the size of sl_input_replay_info.build_id. */
#define SL_INPUT_REPLAY_BUILD_ID_SIZE 32

/** What a recording says about its start and its length, from its bytes alone. */
typedef struct sl_input_replay_info {
    uint32_t struct_size SL_SIZE_INIT(sl_input_replay_info); /**< in C: SL_SIZE(sl_input_replay_info) */
    uint32_t version;                                        /**< the recording format's version */
    uint32_t port_count;                                     /**< the ports recorded */
    int32_t has_program;                                     /**< the fields to build_id_size are zero without */
    uint32_t library_version;                                /**< sl_get_version of the library that recorded it */
    char app[SL_INPUT_REPLAY_NAME_SIZE];                     /**< NUL-terminated */
    /** The port's version, from sl_init_desc; NUL-terminated. */
    char port_version[SL_INPUT_REPLAY_NAME_SIZE];
    /** The package version, from sl_init_desc; NUL-terminated. */
    char package_version[SL_INPUT_REPLAY_NAME_SIZE];
    /** The build id of the program that recorded it, build_id_size bytes. */
    uint8_t build_id[SL_INPUT_REPLAY_BUILD_ID_SIZE];
    uint32_t build_id_size;  /**< 0 when the build had none */
    int32_t has_calendar;    /**< nonzero when the recording holds the calendar; calendar is zero without */
    sl_os_calendar calendar; /**< the calendar os started at */
    const void* port_data;   /**< into the recording's bytes, NULL without */
    size_t port_data_size;   /**< port_data's size in bytes; 0 without */
    int32_t has_saves;       /**< the recording carries a save store's saves, perhaps none */
    uint32_t save_count;     /**< 0 without */
    /** Nonzero when its run ended it (sl_input_record_stop); 0 for a recording cut short, which holds what was
        written before its program stopped (A recording cut short, above). */
    int32_t complete;
    uint64_t tick_count; /**< the ticks it holds: a replay ends at the tick begun after that many */
} sl_input_replay_info;

/** Reads a recording's header and start block into *out, for a port to start a replay as the record run started:
    os at the recorded calendar, and the port's own data; and checks and counts its records. SL_ERROR_INVALID_ARGUMENT
    for a NULL out or bytes that are not a valid recording's, SL_ERROR_UNSUPPORTED for a version this library doesn't
    read; *out is zeroed on either. Any thread, with or without sl_input_init. */
SL_API sl_result sl_input_replay_read_info(const void* data, size_t size, sl_input_replay_info* out);

/** Writes each save a recording carries into `store` with sl_save_import, in the recorded order, so a replay's
    store starts as the record run's did. Meant for an empty memory store (SL_SAVE_STORE_MEMORY), never the
    player's. SL_ERROR_NOT_FOUND when the recording carries no saves, SL_ERROR_INVALID_ARGUMENT for bytes that are
    not a recording's, SL_ERROR_UNSUPPORTED for a version this library doesn't read, SL_ERROR_OUT_OF_MEMORY when
    memory runs out, or the store's error for a save it refuses, after the saves before it. Any thread, with or
    without sl_input_init. */
SL_API sl_result sl_input_replay_import_saves(const void* data, size_t size, sl_save_store store);

/** Replays a recording: from now on, each tick and each retrace begun publishes the next recorded partition of
    its kind, whatever the deadline, and live input waits behind it. The data must stay valid until the replay
    ends. Ends by itself at the first tick begun after the last recorded tick, which reads live input again. A
    recording cut short replays to its last whole record, and the start logs a warning that says so.

    Settings. The recorded settings go to the settings store's replay layer (settings.h): those of the start at
    once before the runtime starts, else at the next tick boundary, and each tick's at its boundary, before
    settings_apply. While the replay runs, a TICK setting the recording doesn't name holds its default, and the
    player's own changes to TICK settings are stored but wait. The layer ends at the first boundary after the
    replay's end, or at once when the replay is stopped with the runtime stopped.

    SL_ERROR_INVALID_ARGUMENT for data that is not a recording, SL_ERROR_UNSUPPORTED for another version or port
    count, SL_ERROR_VERSION_MISMATCH when a recorded package is not mounted under its name with the same importer,
    version and tables hash, SL_ERROR_BUSY while recording or replaying or with a device script loaded
    (sonar/dev/input_script.h), SL_ERROR_OUT_OF_MEMORY when memory runs out. Logs a warning when the recording names
    another program. Game side, or the main thread before the runtime starts. */
SL_API sl_result sl_input_replay_start(const void* data, size_t size);
/** Ends a replay early; does nothing while not replaying. Game side, or the main thread while the runtime is
    stopped. */
SL_API void sl_input_replay_stop(void);
/** Nonzero while replaying. Game side. */
SL_API int sl_input_replay_is_active(void);

SL_EXTERN_C_END

#endif
