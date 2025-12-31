/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief GPIO driver for Zephyr-in-the-Loop (ZIL)
 * 
 * This GPIO driver accesses the GPIO hardware model which simulates
 * a GPIO peripheral and synchronizes with FMU variables.
 */

#define DT_DRV_COMPAT zephyr_gpio_zil

#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <errno.h>
#include <zephyr/kernel.h>

#include <zephyr/drivers/gpio/gpio_utils.h>

#define LOG_LEVEL CONFIG_GPIO_LOG_LEVEL
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(gpio_zil);

/* GPIO hardware model interface */
#include "gpio_zil_model.h"

/**
 * @brief GPIO ZIL controller configuration data
 */
struct gpio_zil_config {
	/** Common @ref gpio_driver_config */
	struct gpio_driver_config common;
	/** Number of pins available */
	gpio_pin_t num_pins;
	/** Base variable ID - each pin uses base_variable_id + pin_number */
	uint32_t base_variable_id;
	/** Controller ID for HW model */
	uint8_t controller_id;
};

/**
 * @brief GPIO ZIL controller runtime data
 */
struct gpio_zil_data {
	/** Common @ref gpio_driver_data */
	struct gpio_driver_data common;
	/** Pin configuration flags */
	gpio_flags_t *flags;
	/** Spinlock for synchronization */
	struct k_spinlock lock;
};

static int gpio_zil_pin_configure(const struct device *dev,
				  gpio_pin_t pin,
				  gpio_flags_t flags)
{
	const struct gpio_zil_config *cfg = dev->config;
	struct gpio_zil_data *data = dev->data;

	if (pin >= cfg->num_pins) {
		return -EINVAL;
	}

	/* Validate flags */
	if ((flags & GPIO_OUTPUT) && (flags & GPIO_INPUT)) {
		return -ENOTSUP;
	}

	if ((flags & (GPIO_PULL_UP | GPIO_PULL_DOWN)) != 0) {
		return -ENOTSUP;
	}

	k_spinlock_key_t key = k_spin_lock(&data->lock);
	data->flags[pin] = flags;

	/* Update direction register in HW model */
	uint32_t dir_reg = 0;
	int ret = gpio_zil_model_read_reg(cfg->controller_id, GPIO_ZIL_REG_DIR, &dir_reg);
	if (ret == 0) {
		if (flags & GPIO_OUTPUT) {
			dir_reg |= (1U << pin);
		} else {
			dir_reg &= ~(1U << pin);
		}
		ret = gpio_zil_model_write_reg(cfg->controller_id, GPIO_ZIL_REG_DIR, dir_reg);
	}

	/* If output pin with initial value, write to output register */
	if ((ret == 0) && (flags & GPIO_OUTPUT)) {
		bool value = (flags & GPIO_OUTPUT_INIT_HIGH) ? true : false;
		uint32_t out_reg = 0;
		
		ret = gpio_zil_model_read_reg(cfg->controller_id, GPIO_ZIL_REG_OUT, &out_reg);
		if (ret == 0) {
			if (value) {
				out_reg |= (1U << pin);
			} else {
				out_reg &= ~(1U << pin);
			}
			ret = gpio_zil_model_write_reg(cfg->controller_id, GPIO_ZIL_REG_OUT, out_reg);
		}
		
		LOG_DBG("Pin %d configured as output, value=%d", pin, value);
	} else if (flags & GPIO_INPUT) {
		LOG_DBG("Pin %d configured as input", pin);
	}

	k_spin_unlock(&data->lock, key);

	return ret;
}

static int gpio_zil_port_get_raw(const struct device *dev,
				 gpio_port_value_t *value)
{
	const struct gpio_zil_config *cfg = dev->config;

	/* Sync inputs from FMU before reading */
	gpio_zil_model_sync_inputs(cfg->controller_id);

	/* Read input register from HW model */
	uint32_t in_reg = 0;
	int ret = gpio_zil_model_read_reg(cfg->controller_id, GPIO_ZIL_REG_IN, &in_reg);
	if (ret == 0) {
		*value = in_reg;
	}

	return ret;
}

static int gpio_zil_port_set_masked_raw(const struct device *dev,
					gpio_port_pins_t mask,
					gpio_port_value_t value)
{
	const struct gpio_zil_config *cfg = dev->config;

	/* Read current output register */
	uint32_t out_reg = 0;
	int ret = gpio_zil_model_read_reg(cfg->controller_id, GPIO_ZIL_REG_OUT, &out_reg);
	if (ret != 0) {
		return ret;
	}

	/* Apply masked changes */
	out_reg = (out_reg & ~mask) | (value & mask);

	/* Write back to HW model (this syncs to FMU) */
	return gpio_zil_model_write_reg(cfg->controller_id, GPIO_ZIL_REG_OUT, out_reg);
}

static int gpio_zil_port_set_bits_raw(const struct device *dev,
				      gpio_port_pins_t pins)
{
	return gpio_zil_port_set_masked_raw(dev, pins, pins);
}

static int gpio_zil_port_clear_bits_raw(const struct device *dev,
					gpio_port_pins_t pins)
{
	return gpio_zil_port_set_masked_raw(dev, pins, 0);
}

static int gpio_zil_port_toggle_bits(const struct device *dev,
				     gpio_port_pins_t pins)
{
	const struct gpio_zil_config *cfg = dev->config;

	/* Use HW model's toggle register */
	return gpio_zil_model_write_reg(cfg->controller_id, GPIO_ZIL_REG_TOGGLE, pins);
}

static int gpio_zil_pin_interrupt_configure(const struct device *dev,
					    gpio_pin_t pin,
					    enum gpio_int_mode mode,
					    enum gpio_int_trig trig)
{
	/* Interrupts not supported in ZIL mode - would need FMU event mechanism */
	return -ENOTSUP;
}

static int gpio_zil_init(const struct device *dev)
{
	const struct gpio_zil_config *cfg = dev->config;
	struct gpio_zil_data *data = dev->data;
	int ret;

	/* Allocate flags array */
	data->flags = calloc(cfg->num_pins, sizeof(gpio_flags_t));
	if (!data->flags) {
		LOG_ERR("Failed to allocate pin flags");
		return -ENOMEM;
	}

	/* Register controller with HW model */
	ret = gpio_zil_model_register_controller(cfg->controller_id,
						 cfg->num_pins,
						 cfg->base_variable_id);
	if (ret != 0) {
		LOG_ERR("Failed to register controller %u", cfg->controller_id);
		free(data->flags);
		return ret;
	}

	LOG_INF("GPIO ZIL initialized: controller=%u, pins=%u, base_var_id=%u",
		cfg->controller_id, cfg->num_pins, cfg->base_variable_id);

	return 0;
}

static const struct gpio_driver_api gpio_zil_api = {
	.pin_configure = gpio_zil_pin_configure,
	.port_get_raw = gpio_zil_port_get_raw,
	.port_set_masked_raw = gpio_zil_port_set_masked_raw,
	.port_set_bits_raw = gpio_zil_port_set_bits_raw,
	.port_clear_bits_raw = gpio_zil_port_clear_bits_raw,
	.port_toggle_bits = gpio_zil_port_toggle_bits,
	.pin_interrupt_configure = gpio_zil_pin_interrupt_configure,
};

#define GPIO_ZIL_INIT(inst)							\
	static struct gpio_zil_data gpio_zil_data_##inst;			\
										\
	static const struct gpio_zil_config gpio_zil_config_##inst = {		\
		.common = {							\
			.port_pin_mask = GPIO_PORT_PIN_MASK_FROM_DT_INST(inst),\
		},								\
		.num_pins = DT_INST_PROP(inst, ngpios),				\
		.base_variable_id = DT_INST_PROP(inst, base_variable_id),	\
		.controller_id = inst,						\
	};									\
										\
	DEVICE_DT_INST_DEFINE(inst,						\
			      gpio_zil_init,					\
			      NULL,						\
			      &gpio_zil_data_##inst,				\
			      &gpio_zil_config_##inst,				\
			      POST_KERNEL,					\
			      CONFIG_GPIO_INIT_PRIORITY,			\
			      &gpio_zil_api);

DT_INST_FOREACH_STATUS_OKAY(GPIO_ZIL_INIT)
