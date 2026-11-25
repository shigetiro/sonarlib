// SPDX-License-Identifier: GPL-3.0-or-later
/* The Dolphin SDK's pad library on input: the reads and the motor of the GameCube SDK's PAD library, which a port's
   glue defines PADInit, PADRead, PADControlMotor and the rest on.

   Channel n is input's port n in the GameCube profile. A read gives what the SDK's analog mode 3 gives: 8-bit
   sticks and triggers, with analog A and B 0, since the profile has no analog A or B. It samples one of input's
   views at its partition's deadline: the retrace view by default, for games that read from a retrace callback or a
   retrace loop, or the tick view, for games that read once per frame. A button pressed and released within the
   partition reads as held, so a tap shorter than a retrace is never lost. The motor reaches the pad's devices
   through input's rumble.

   PADReset and PADRecalibrate have nothing to do here: a virtual controller needs no probe, and input's bindings
   own its calibration. The SDK's Padclamp.c stays as the decompilation has it.

   The kit keeps its state in atomics. sl_pad_read is a game-side call of input's; the rest are safe on any thread. */
#ifndef SONAR_KIT_PAD_PAD_H
#define SONAR_KIT_PAD_PAD_H

#include <sonar/input.h>

#include <assert.h>
#include <stddef.h>

SL_EXTERN_C_BEGIN

#define SL_PAD_MAX_CHANNELS 4
#define SL_PAD_CHAN0_BIT 0x80000000u /* channel n: SL_PAD_CHAN0_BIT >> n */
#define SL_PAD_ERR_NONE 0
#define SL_PAD_ERR_NO_CONTROLLER (-1)
#define SL_PAD_ERR_NOT_READY (-2)
#define SL_PAD_ERR_TRANSFER (-3)
#define SL_PAD_MOTOR_STOP 0
#define SL_PAD_MOTOR_RUMBLE 1
#define SL_PAD_MOTOR_STOP_HARD 2

/* PADStatus, field for field: 12 bytes, err at 0x0A. */
typedef struct sl_pad_status {
    uint16_t button; /* PAD_BUTTON_* (sonar/input.h's SL_INPUT_GC_BUTTON_*) */
    int8_t stick_x;
    int8_t stick_y;
    int8_t substick_x;
    int8_t substick_y;
    uint8_t trigger_l;
    uint8_t trigger_r;
    uint8_t analog_a;
    uint8_t analog_b;
    int8_t err; /* SL_PAD_ERR_* */
} sl_pad_status;

static_assert(sizeof(sl_pad_status) == 12, "sl_pad_status is PADStatus");
static_assert(offsetof(sl_pad_status, button) == 0x00, "PADStatus.button");
static_assert(offsetof(sl_pad_status, stick_x) == 0x02, "PADStatus.stickX");
static_assert(offsetof(sl_pad_status, stick_y) == 0x03, "PADStatus.stickY");
static_assert(offsetof(sl_pad_status, substick_x) == 0x04, "PADStatus.substickX");
static_assert(offsetof(sl_pad_status, substick_y) == 0x05, "PADStatus.substickY");
static_assert(offsetof(sl_pad_status, trigger_l) == 0x06, "PADStatus.triggerLeft");
static_assert(offsetof(sl_pad_status, trigger_r) == 0x07, "PADStatus.triggerRight");
static_assert(offsetof(sl_pad_status, analog_a) == 0x08, "PADStatus.analogA");
static_assert(offsetof(sl_pad_status, analog_b) == 0x09, "PADStatus.analogB");
static_assert(offsetof(sl_pad_status, err) == 0x0A, "PADStatus.err");

typedef struct sl_pad_desc {
    int32_t tick_view; /* nonzero: SL_INPUT_VIEW_TICK; 0: SL_INPUT_VIEW_RETRACE */
} sl_pad_desc;

/* PADInit: enables the four channels. NULL desc means every default; a second call replaces the desc. Always
   SL_OK. Any thread. */
SL_API sl_result sl_pad_init(const sl_pad_desc* desc);
/* Disables the channels. Any thread. */
SL_API void sl_pad_shutdown(void);
/* PADRead: fills status[0..3] and returns the channels read without error, each SL_PAD_CHAN0_BIT >> n. A channel
   reads every field 0 and err SL_PAD_ERR_NO_CONTROLLER before sl_pad_init, after sl_pad_shutdown, and while its
   port is not a connected GameCube pad. NULL status reads nothing and returns 0. Where input.h's views may be
   read. */
SL_API uint32_t sl_pad_read(sl_pad_status status[SL_PAD_MAX_CHANNELS]);
/* PADControlMotor: sl_input_rumble on the channel's port, STOP_HARD becoming STOP while the spec is below 2.
   SL_ERROR_INVALID_ARGUMENT for a channel below 0 or past 3 or a command past 2, then SL_ERROR_NOT_INITIALIZED
   before sl_pad_init; otherwise sl_input_rumble's result. Any thread. */
SL_API sl_result sl_pad_control_motor(int32_t channel, uint32_t command);
/* PADControlAllMotors: commands[0..3], each as above. SL_ERROR_INVALID_ARGUMENT for NULL commands or any bad
   command, before any is sent; then sends all four and returns the first error, or SL_OK. Any thread. */
SL_API sl_result sl_pad_control_all_motors(const uint32_t commands[SL_PAD_MAX_CHANNELS]);
/* PADSetSpec; 5, the SDK's, until set. Any thread. */
SL_API void sl_pad_set_spec(uint32_t spec);

SL_EXTERN_C_END

#endif
