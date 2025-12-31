/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief Template for creating new ZIL drivers
 * 
 * This template demonstrates the pattern for creating future ZIL drivers
 * (PWM, I2C, SPI, UART, etc.) that automatically register their variables.
 * 
 * STEPS TO CREATE A NEW ZIL DRIVER:
 * 
 * 1. Copy this template to drivers/<subsystem>/<subsystem>_zil.c
 * 2. Replace EXAMPLE with your subsystem (PWM, I2C, etc.)
 * 3. Define DTS compatible string in DT_DRV_COMPAT
 * 4. Add DTS properties in board DTS file with base-variable-id
 * 5. Implement driver API functions
 * 
 * NO MODIFICATIONS NEEDED TO zil_variables.c!
 */

#define DT_DRV_COMPAT zephyr_example_zil  /* Change this! */

#include <zephyr/device.h>
#include <zephyr/drivers/example.h>  /* Change to your subsystem header */
#include <errno.h>
#include <zephyr/kernel.h>

#define LOG_LEVEL CONFIG_EXAMPLE_LOG_LEVEL  /* Change this! */
#include <zephyr/logging/log.h>
LOG_MODULE_REGISTER(example_zil);  /* Change this! */

/* ZIL variable storage interface */
#include "zil_variables.h"

/**
 * @brief Controller configuration (from DTS)
 */
struct example_zil_config {
	/** Number of channels/pins/units */
	uint32_t num_units;
	/** Base variable ID from DTS */
	uint32_t base_variable_id;
	/* Add other DTS properties here */
};

/**
 * @brief Controller runtime data
 */
struct example_zil_data {
	/** Add driver-specific runtime data here */
	struct k_spinlock lock;
};

/**
 * @brief Driver API function example
 */
static int example_zil_set_value(const struct device *dev, uint32_t unit, int32_t value)
{
	const struct example_zil_config *cfg = dev->config;
	struct example_zil_data *data = dev->data;
	
	if (unit >= cfg->num_units) {
		return -EINVAL;
	}
	
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	
	/* Write to FMU via ZIL variable storage */
	uint32_t var_id = cfg->base_variable_id + unit;
	zil_set_variable_int32(var_id, value);
	
	k_spin_unlock(&data->lock, key);
	
	LOG_DBG("Unit %d set to %d, var_id=%u", unit, value, var_id);
	
	return 0;
}

static int example_zil_get_value(const struct device *dev, uint32_t unit, int32_t *value)
{
	const struct example_zil_config *cfg = dev->config;
	struct example_zil_data *data = dev->data;
	
	if (unit >= cfg->num_units) {
		return -EINVAL;
	}
	
	k_spinlock_key_t key = k_spin_lock(&data->lock);
	
	/* Read from FMU via ZIL variable storage */
	uint32_t var_id = cfg->base_variable_id + unit;
	int ret = zil_get_variable_int32(var_id, value);
	
	k_spin_unlock(&data->lock, key);
	
	return ret;
}

/**
 * @brief Initialize driver and register variables
 * 
 * THIS IS THE KEY FUNCTION - it reads DTS properties and registers
 * the variable range. No changes needed to zil_variables.c!
 */
static int example_zil_init(const struct device *dev)
{
	const struct example_zil_config *cfg = dev->config;
	struct example_zil_data *data = dev->data;
	int ret;
	
	/* Perform any driver-specific initialization */
	
	LOG_INF("EXAMPLE ZIL initialized: %d units, base_var_id=%u",
		cfg->num_units, cfg->base_variable_id);
	
	return 0;
}

/* Driver API structure */
static const struct example_driver_api example_zil_api = {
	.set_value = example_zil_set_value,
	.get_value = example_zil_get_value,
};

/* Instance macro - reads properties from DTS */
#define EXAMPLE_ZIL_INIT(inst)							\
	static struct example_zil_data example_zil_data_##inst;			\
										\
	static const struct example_zil_config example_zil_config_##inst = {	\
		.num_units = DT_INST_PROP(inst, num_units),			\
		.base_variable_id = DT_INST_PROP(inst, base_variable_id),	\
	};									\
										\
	DEVICE_DT_INST_DEFINE(inst,						\
			      example_zil_init,					\
			      NULL,						\
			      &example_zil_data_##inst,				\
			      &example_zil_config_##inst,			\
			      POST_KERNEL,					\
			      CONFIG_EXAMPLE_INIT_PRIORITY,			\
			      &example_zil_api);

DT_INST_FOREACH_STATUS_OKAY(EXAMPLE_ZIL_INIT)

/*
 * CORRESPONDING DTS ENTRY EXAMPLE:
 * 
 * pwm_zil: pwm {
 *     compatible = "zephyr,pwm-zil";
 *     status = "okay";
 *     num-channels = <4>;
 *     base-variable-id = <3000>;  // PWM uses 3000-3003
 * };
 * 
 * i2c_zil: i2c {
 *     compatible = "zephyr,i2c-zil";
 *     status = "okay";
 *     num-devices = <8>;
 *     base-variable-id = <4000>;  // I2C uses 4000-4007
 * };
 */
