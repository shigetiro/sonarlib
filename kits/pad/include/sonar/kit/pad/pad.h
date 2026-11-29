// SPDX-License-Identifier: GPL-3.0-or-later
/** @file
   The Dolphin SDK's pad library on input: the reads and the motor of the GameCube SDK's PAD library, on which the
   Dolphin SDK kit (sonar/kit/dolphin_sdk) defines PADInit, PADRead, PADControlMotor and the rest.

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

SL_EXTERN_C_BEGIN

#define SL_PAD_MAX_CHANNELS 4        /**< PAD_MAX_CONTROLLERS: the console's four controller ports */
#define SL_PAD_CHAN0_BIT 0x80000000u /**< channel n: SL_PAD_CHAN0_BIT >> n */
/** @name sl_pad_status.err: the SDK's PAD_ERR_* */
/** @{ */
#define SL_PAD_ERR_NONE 0             /**< read without error */
#define SL_PAD_ERR_NO_CONTROLLER (-1) /**< no pad on the channel */
#define SL_PAD_ERR_NOT_READY (-2)     /**< the SDK's: the pad is not ready; the kit never reports it */
#define SL_PAD_ERR_TRANSFER (-3)      /**< the SDK's: the transfer failed; the kit never reports it */
/** @} */
/** @name sl_pad_control_motor commands: the SDK's PAD_MOTOR_* */
/** @{ */
#define SL_PAD_MOTOR_STOP 0      /**< stops the motor: SL_INPUT_RUMBLE_STOP */
#define SL_PAD_MOTOR_RUMBLE 1    /**< starts the motor: SL_INPUT_RUMBLE_START */
#define SL_PAD_MOTOR_STOP_HARD 2 /**< the SDK's hard stop: SL_INPUT_RUMBLE_HARD_STOP */
/** @} */

/** PADStatus, field for field: 12 bytes, err at 0x0A. */
typedef struct sl_pad_status {
    uint16_t button;   /**< PAD_BUTTON_* (sonar/input.h's SL_INPUT_GC_BUTTON_*) */
    int8_t stick_x;    /**< main stick, right positive */
    int8_t stick_y;    /**< main stick, up positive */
    int8_t substick_x; /**< C stick, right positive */
    int8_t substick_y; /**< C stick, up positive */
    uint8_t trigger_l; /**< left analog trigger, 0 to 255 */
    uint8_t trigger_r; /**< right analog trigger, 0 to 255 */
    uint8_t analog_a;  /**< analog A: always 0, as the GameCube profile has none */
    uint8_t analog_b;  /**< analog B: always 0, as the GameCube profile has none */
    int8_t err;        /**< SL_PAD_ERR_* */
} sl_pad_status;

/** The pad kit's set-up for sl_pad_init: which of input's views a read samples. */
typedef struct sl_pad_desc {
    uint32_t struct_size SL_SIZE_INIT(sl_pad_desc); /**< in C: SL_SIZE(sl_pad_desc) */
    int32_t tick_view;                              /**< nonzero: SL_INPUT_VIEW_TICK; 0: SL_INPUT_VIEW_RETRACE */
} sl_pad_desc;

/** PADInit: enables the four channels. NULL desc means every default; a second call replaces the desc. SL_OK, or
    SL_ERROR_INVALID_ARGUMENT for a desc of a size the kit does not know. Any thread. */
SL_API sl_result sl_pad_init(const sl_pad_desc* desc);
/** Disables the channels: reads then report no controller and the motor calls SL_ERROR_NOT_INITIALIZED, until
    sl_pad_init enables them again. Any thread. */
SL_API void sl_pad_shutdown(void);
/** PADRead: fills status[0..3] and returns the channels read without error, each SL_PAD_CHAN0_BIT >> n. A channel
    reads every field 0 and err SL_PAD_ERR_NO_CONTROLLER before sl_pad_init, after sl_pad_shutdown, and while its
    port is not a connected GameCube pad. NULL status reads nothing and returns 0. Where input.h's views may be
    read. */
SL_API uint32_t sl_pad_read(sl_pad_status status[SL_PAD_MAX_CHANNELS]);
/** PADControlMotor: sl_input_rumble on the channel's port, STOP_HARD becoming STOP while the spec is below 2.
    SL_ERROR_INVALID_ARGUMENT for a channel below 0 or past 3 or a command past 2, then SL_ERROR_NOT_INITIALIZED
    before sl_pad_init or after sl_pad_shutdown; otherwise sl_input_rumble's result. Any thread. */
SL_API sl_result sl_pad_control_motor(int32_t channel, uint32_t command);
/** PADControlAllMotors: commands[0..3], each as above. SL_ERROR_INVALID_ARGUMENT for NULL commands or any bad
    command, before any is sent; then sends all four and returns the first error, or SL_OK. Any thread. */
SL_API sl_result sl_pad_control_all_motors(const uint32_t commands[SL_PAD_MAX_CHANNELS]);
/** PADSetSpec: the pad spec, which decides whether SL_PAD_MOTOR_STOP_HARD is a hard stop (2 and up) or a plain
    stop; 5, the SDK's, until set. Init and shutdown keep it. Any thread. */
SL_API void sl_pad_set_spec(uint32_t spec);

SL_EXTERN_C_END

#endif
