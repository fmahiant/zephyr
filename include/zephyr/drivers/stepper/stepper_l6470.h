/*
 * SPDX-FileCopyrightText: Copyright (c) 2026 Frédéric Mahiant
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ST L6470 specific extensions of the stepper API
 */

#ifndef ZEPHYR_INCLUDE_DRIVERS_STEPPER_STEPPER_L6470_H_
#define ZEPHYR_INCLUDE_DRIVERS_STEPPER_STEPPER_L6470_H_

#include <stdbool.h>
#include <stdint.h>

#include <zephyr/device.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Motor motion, MOT_STATUS field of STATUS */
enum l6470_motion {
	L6470_MOTION_STOPPED,
	L6470_MOTION_ACCELERATING,
	L6470_MOTION_DECELERATING,
	L6470_MOTION_CONSTANT_SPEED,
};

/** Decoded STATUS register. Flags are true when the condition is present. */
struct l6470_status {
	/** Register value as read */
	uint16_t raw;
	enum l6470_motion motion;
	bool high_z;
	bool busy;
	bool forward;
	bool switch_closed;
	bool command_error;
	bool undervoltage;
	bool thermal_warning;
	bool thermal_shutdown;
	bool overcurrent;
	bool stall_a;
	bool stall_b;
};

/**
 * @brief Read the STATUS register without clearing its latched flags.
 *
 * The driver's event handling clears the latched flags: use the event callback
 * of the stepper API so that no fault or stall is missed.
 *
 * @param dev "st,l6470-stepper-driver" device.
 * @param status Decoded register.
 *
 * @retval 0 on success.
 * @retval -EIO if no chip answers.
 * @retval <0 other SPI error.
 */
int l6470_stepper_driver_read_status(const struct device *dev, struct l6470_status *status);

/**
 * @brief Stop the motor immediately, without deceleration (HardStop).
 *
 * The holding torque stays applied. stepper_ctrl_stop() is the decelerating
 * stop. As with it, a disabled or stopped motor is left as it is.
 *
 * @param dev "st,l6470-stepper-ctrl" device.
 *
 * @retval 0 on success.
 * @retval <0 SPI error.
 */
int l6470_stepper_ctrl_hard_stop(const struct device *dev);

#ifdef __cplusplus
}
#endif

#endif /* ZEPHYR_INCLUDE_DRIVERS_STEPPER_STEPPER_L6470_H_ */
