/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef GPIO_ZIL_MODEL_H
#define GPIO_ZIL_MODEL_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief GPIO ZIL Hardware Model
 * 
 * This simulates a GPIO peripheral for the native_sim_zil board.
 * It provides register-level interfaces that drivers can access,
 * and synchronizes pin states with FMU variables.
 */

/* Maximum number of GPIO controllers */
#define GPIO_ZIL_MAX_CONTROLLERS 8

/* Register offsets (similar to real GPIO peripherals) */
#define GPIO_ZIL_REG_DIR    0x00  /* Direction register (0=input, 1=output) */
#define GPIO_ZIL_REG_OUT    0x04  /* Output data register */
#define GPIO_ZIL_REG_IN     0x08  /* Input data register (read-only) */
#define GPIO_ZIL_REG_SET    0x0C  /* Bit set register (write-only) */
#define GPIO_ZIL_REG_CLEAR  0x10  /* Bit clear register (write-only) */
#define GPIO_ZIL_REG_TOGGLE 0x14  /* Bit toggle register (write-only) */

/**
 * @brief GPIO controller state
 */
struct gpio_zil_controller {
	uint32_t dir;           /* Direction register */
	uint32_t out;           /* Output register */
	uint32_t in;            /* Input register (cached from FMU) */
	uint32_t num_pins;      /* Number of pins in this controller */
	uint32_t base_var_id;   /* Base variable ID for FMU mapping */
	bool registered;        /* Whether this controller is active */
};

/**
 * @brief Register a GPIO controller
 * 
 * @param controller_id Controller index (0-7)
 * @param num_pins Number of GPIO pins
 * @param base_variable_id Base variable ID for FMU communication
 * @return 0 on success, negative errno on error
 */
int gpio_zil_model_register_controller(uint8_t controller_id,
					uint32_t num_pins,
					uint32_t base_variable_id);

/**
 * @brief Write to a GPIO register
 * 
 * @param controller_id Controller index
 * @param reg_offset Register offset (GPIO_ZIL_REG_*)
 * @param value Value to write
 * @return 0 on success, negative errno on error
 */
int gpio_zil_model_write_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t value);

/**
 * @brief Read from a GPIO register
 * 
 * @param controller_id Controller index
 * @param reg_offset Register offset (GPIO_ZIL_REG_*)
 * @param value Pointer to store read value
 * @return 0 on success, negative errno on error
 */
int gpio_zil_model_read_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t *value);

/**
 * @brief Synchronize input pins from FMU
 * 
 * Called periodically to update input register values from FMU variables.
 * 
 * @param controller_id Controller index
 */
void gpio_zil_model_sync_inputs(uint8_t controller_id);

/**
 * @brief Get controller ID from device tree instance
 * 
 * Helper to map DT instance numbers to controller IDs.
 * 
 * @param dt_inst Device tree instance number
 * @return Controller ID
 */
static inline uint8_t gpio_zil_dt_inst_to_controller_id(uint8_t dt_inst)
{
	return dt_inst;
}

#endif /* GPIO_ZIL_MODEL_H */
