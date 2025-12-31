/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ZIL_VARIABLES_H
#define ZIL_VARIABLES_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief ZIL variable types
 */
typedef enum {
	ZIL_VAR_TYPE_NONE = 0,
	ZIL_VAR_TYPE_FLOAT64,
	ZIL_VAR_TYPE_INT32,
	ZIL_VAR_TYPE_BOOL,
	ZIL_VAR_TYPE_UINT32,
	ZIL_VAR_TYPE_INT16,
	ZIL_VAR_TYPE_UINT16,
	ZIL_VAR_TYPE_INT8,
	ZIL_VAR_TYPE_UINT8,
} zil_var_type_t;

/**
 * @brief Initialize ZIL variable storage
 * 
 * Called once by native_sim infrastructure before driver initialization.
 */
void zil_variables_init(void);

/**
 * @brief Register a range of variables for a driver
 * 
 * This function should be called by each ZIL driver during initialization
 * to register its variable range based on DTS properties.
 * 
 * Example usage in driver:
 * @code
 * static int my_driver_init(const struct device *dev) {
 *     const struct my_config *cfg = dev->config;
 *     zil_register_variable_range(cfg->base_variable_id, 
 *                                  cfg->num_channels,
 *                                  ZIL_VAR_TYPE_FLOAT64,
 *                                  dev->name);
 *     return 0;
 * }
 * @endcode
 * 
 * @param base_var_id Starting variable ID (from DTS base-variable-id property)
 * @param count Number of consecutive variables to register
 * @param type Type of all variables in this range
 * @param driver_name Name of the driver (for logging/debugging)
 * @return 0 on success, negative errno on failure
 */
int zil_register_variable_range(uint32_t base_var_id,
				 uint32_t count,
				 zil_var_type_t type,
				 const char *driver_name);

/**
 * @brief Get a boolean variable value
 * 
 * @param variable_id FMI value reference
 * @param value Pointer to store the value
 * @return 0 on success, negative errno on failure
 */
int zil_get_variable_bool(uint32_t variable_id, bool *value);

/**
 * @brief Get a float64 variable value
 * 
 * @param variable_id FMI value reference
 * @param value Pointer to store the value
 * @return 0 on success, negative errno on failure
 */
int zil_get_variable_float64(uint32_t variable_id, double *value);

/**
 * @brief Get an int32 variable value
 * 
 * @param variable_id FMI value reference
 * @param value Pointer to store the value
 * @return 0 on success, negative errno on failure
 */
int zil_get_variable_int32(uint32_t variable_id, int32_t *value);

/**
 * @brief Set a boolean variable value
 * 
 * @param variable_id FMI value reference
 * @param value Value to set
 * @return 0 on success, negative errno on failure
 */
int zil_set_variable_bool(uint32_t variable_id, bool value);

/**
 * @brief Set a float64 variable value
 * 
 * @param variable_id FMI value reference
 * @param value Value to set
 * @return 0 on success, negative errno on failure
 */
int zil_set_variable_float64(uint32_t variable_id, double value);

/**
 * @brief Set an int32 variable value
 * 
 * @param variable_id FMI value reference
 * @param value Value to set
 * @return 0 on success, negative errno on failure
 */
int zil_set_variable_int32(uint32_t variable_id, int32_t value);

/**
 * @brief Set a uint32 variable value
 * 
 * @param variable_id FMI value reference
 * @param value Value to set
 * @return 0 on success, negative errno on failure
 */
int zil_set_variable_uint32(uint32_t variable_id, uint32_t value);

#ifdef __cplusplus
}
#endif

#endif /* ZIL_VARIABLES_H */
