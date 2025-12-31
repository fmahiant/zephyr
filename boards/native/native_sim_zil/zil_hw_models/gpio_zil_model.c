/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief GPIO Hardware Model for ZIL
 * 
 * This simulates GPIO peripheral behavior at the register level.
 * It provides the hardware abstraction that gpio_zil.c driver accesses,
 * and handles synchronization with FMU variables through zil_variables.c.
 */

#include "gpio_zil_model.h"
#include "zil_variables.h"
#include "nsi_tracing.h"

#include <string.h>
#include <errno.h>

/* Array of GPIO controllers */
static struct gpio_zil_controller controllers[GPIO_ZIL_MAX_CONTROLLERS];

int gpio_zil_model_register_controller(uint8_t controller_id,
					uint32_t num_pins,
					uint32_t base_variable_id)
{
	if (controller_id >= GPIO_ZIL_MAX_CONTROLLERS) {
		nsi_print_warning("GPIO ZIL: Invalid controller_id %u\n", controller_id);
		return -EINVAL;
	}

	if (num_pins > 32) {
		nsi_print_warning("GPIO ZIL: Too many pins %u (max 32)\n", num_pins);
		return -EINVAL;
	}

	struct gpio_zil_controller *ctrl = &controllers[controller_id];
	
	if (ctrl->registered) {
		nsi_print_warning("GPIO ZIL: Controller %u already registered\n", controller_id);
		return -EALREADY;
	}

	ctrl->dir = 0;  /* All inputs by default */
	ctrl->out = 0;
	ctrl->in = 0;
	ctrl->num_pins = num_pins;
	ctrl->base_var_id = base_variable_id;
	ctrl->registered = true;

	nsi_print_trace("GPIO ZIL: Registered controller %u with %u pins, base_var_id=%u\n",
			controller_id, num_pins, base_variable_id);

	return 0;
}

int gpio_zil_model_write_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t value)
{
	if (controller_id >= GPIO_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	struct gpio_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	/* Calculate pin mask - handle 32-bit case to avoid undefined behavior */
	uint32_t pin_mask = (ctrl->num_pins >= 32) ? 0xFFFFFFFF : ((1U << ctrl->num_pins) - 1);

	switch (reg_offset) {
	case GPIO_ZIL_REG_DIR:
		ctrl->dir = value & pin_mask;
		break;

	case GPIO_ZIL_REG_OUT:
		ctrl->out = value & pin_mask;
		
		/* Sync output pins to FMU */
		for (uint32_t pin = 0; pin < ctrl->num_pins; pin++) {
			if (ctrl->dir & (1U << pin)) {  /* Output pin */
				bool pin_value = (ctrl->out & (1U << pin)) != 0;
				uint32_t var_id = ctrl->base_var_id + pin;
				zil_set_variable_bool(var_id, pin_value);
				nsi_print_trace("GPIO ZIL: Controller %u pin %u -> var_id=%u, value=%d\n",
						controller_id, pin, var_id, pin_value);
			}
		}
		break;

	case GPIO_ZIL_REG_SET:
		ctrl->out |= value & pin_mask;
		
		/* Sync modified output pins to FMU */
		for (uint32_t pin = 0; pin < ctrl->num_pins; pin++) {
			if ((value & (1U << pin)) && (ctrl->dir & (1U << pin))) {
				uint32_t var_id = ctrl->base_var_id + pin;
				zil_set_variable_bool(var_id, true);
			}
		}
		break;

	case GPIO_ZIL_REG_CLEAR:
		ctrl->out &= ~(value & pin_mask);
		
		/* Sync modified output pins to FMU */
		for (uint32_t pin = 0; pin < ctrl->num_pins; pin++) {
			if ((value & (1U << pin)) && (ctrl->dir & (1U << pin))) {
				uint32_t var_id = ctrl->base_var_id + pin;
				zil_set_variable_bool(var_id, false);
			}
		}
		break;

	case GPIO_ZIL_REG_TOGGLE:
		ctrl->out ^= value & pin_mask;
		
		/* Sync modified output pins to FMU */
		for (uint32_t pin = 0; pin < ctrl->num_pins; pin++) {
			if ((value & (1U << pin)) && (ctrl->dir & (1U << pin))) {
				bool pin_value = (ctrl->out & (1U << pin)) != 0;
				uint32_t var_id = ctrl->base_var_id + pin;
				zil_set_variable_bool(var_id, pin_value);
			}
		}
		break;

	case GPIO_ZIL_REG_IN:
		/* Read-only register */
		return -EPERM;

	default:
		return -EINVAL;
	}

	return 0;
}

int gpio_zil_model_read_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t *value)
{
	if (controller_id >= GPIO_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	if (!value) {
		return -EINVAL;
	}

	struct gpio_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	switch (reg_offset) {
	case GPIO_ZIL_REG_DIR:
		*value = ctrl->dir;
		break;

	case GPIO_ZIL_REG_OUT:
		*value = ctrl->out;
		break;

	case GPIO_ZIL_REG_IN:
		/* Return cached input values (updated by sync_inputs) */
		*value = ctrl->in;
		break;

	case GPIO_ZIL_REG_SET:
	case GPIO_ZIL_REG_CLEAR:
	case GPIO_ZIL_REG_TOGGLE:
		/* Write-only registers */
		return -EPERM;

	default:
		return -EINVAL;
	}

	return 0;
}

void gpio_zil_model_sync_inputs(uint8_t controller_id)
{
	if (controller_id >= GPIO_ZIL_MAX_CONTROLLERS) {
		return;
	}

	struct gpio_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return;
	}

	/* Read input pins from FMU and update input register */
	uint32_t input_vals = 0;
	
	for (uint32_t pin = 0; pin < ctrl->num_pins; pin++) {
		if (!(ctrl->dir & (1U << pin))) {  /* Input pin */
			uint32_t var_id = ctrl->base_var_id + pin;
			bool pin_value = false;
			
			if (zil_get_variable_bool(var_id, &pin_value) == 0) {
				if (pin_value) {
					input_vals |= (1U << pin);
				}
			}
		}
	}
	
	ctrl->in = input_vals;
}
