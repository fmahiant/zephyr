/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ZIL Variable Storage
 * 
 * Provides storage and access for FMU variables exchanged via ZeroMQ.
 * This is the bridge between Zephyr drivers (GPIO, ADC, etc.) and the FMU.
 * 
 * ARCHITECTURE:
 * - Generic variable storage with no driver-specific knowledge
 * - Drivers self-register their variable ranges during initialization
 * - Automatic variable pre-allocation based on DTS properties
 * - Thread-safe access via mutex
 */

#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <errno.h>
#include <pthread.h>
#include "nsi_tracing.h"

/* Export symbols with default visibility so they're not localized by NSI */
#define ZIL_API __attribute__((visibility("default")))

#define ZIL_MAX_VARIABLES 1024  /* Increased for future expansion */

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

typedef union {
	double float64_val;
	int32_t int32_val;
	bool bool_val;
	uint32_t uint32_val;
	int16_t int16_val;
	uint16_t uint16_val;
	int8_t int8_val;
	uint8_t uint8_val;
} zil_var_value_t;

struct zil_variable {
	uint32_t variable_id;
	zil_var_type_t type;
	zil_var_value_t value;
	bool is_set;
};

static struct zil_variable variables[ZIL_MAX_VARIABLES];
static pthread_mutex_t variables_mutex = PTHREAD_MUTEX_INITIALIZER;
static bool zil_initialized = false;

/* External function to pre-register variables from DTS (generated code) */
extern void zil_preregister_variables_from_dts(void);

/**
 * @brief Initialize the variable storage
 * 
 * Called once by the native_sim infrastructure before any driver initialization.
 * This pre-registers all variables from DTS so they're available when the FMU
 * makes initial requests (before Zephyr boot).
 */
ZIL_API void zil_variables_init(void)
{
	pthread_mutex_lock(&variables_mutex);
	
	if (zil_initialized) {
		pthread_mutex_unlock(&variables_mutex);
		return;
	}
	
	memset(variables, 0, sizeof(variables));
	zil_initialized = true;
	
	pthread_mutex_unlock(&variables_mutex);
	
	nsi_print_trace("ZIL: Variable storage initialized (%d max variables)\n", 
			ZIL_MAX_VARIABLES);
	
	/* Pre-register all variables from Device Tree */
	zil_preregister_variables_from_dts();
}

/**
 * @brief Register a range of variables with default values
 * 
 * This function is called by ZIL drivers during initialization to pre-allocate
 * and initialize their variable ranges. This makes the system future-proof as
 * new drivers can register themselves without modifying this file.
 * 
 * @param base_var_id Starting variable ID for this range
 * @param count Number of variables to register
 * @param type Type of all variables in this range
 * @param driver_name Name of the registering driver (for logging)
 * @return 0 on success, negative errno on failure
 */
ZIL_API int zil_register_variable_range(uint32_t base_var_id, 
					uint32_t count,
					zil_var_type_t type,
					const char *driver_name)
{
	if (!zil_initialized) {
		nsi_print_error_and_exit("ZIL: Attempted to register variables before init\n");
		return -EINVAL;
	}
	
	pthread_mutex_lock(&variables_mutex);
	
	/* Find free slots and register */
	uint32_t registered = 0;
	for (uint32_t i = 0; i < count; i++) {
		uint32_t var_id = base_var_id + i;
		
		/* Check if already registered */
		bool already_exists = false;
		for (int j = 0; j < ZIL_MAX_VARIABLES; j++) {
			if (variables[j].is_set && variables[j].variable_id == var_id) {
				already_exists = true;
				break;
			}
		}
		
		if (already_exists) {
			nsi_print_warning("ZIL: Variable %u already registered, skipping\n", var_id);
			continue;
		}
		
		/* Find free slot */
		struct zil_variable *var = NULL;
		for (int j = 0; j < ZIL_MAX_VARIABLES; j++) {
			if (!variables[j].is_set) {
				var = &variables[j];
				break;
			}
		}
		
		if (!var) {
			pthread_mutex_unlock(&variables_mutex);
			nsi_print_error_and_exit("ZIL: No free variable slots (registered %u/%u)\n",
						 registered, count);
			return -ENOMEM;
		}
		
		/* Initialize variable with default value */
		var->variable_id = var_id;
		var->type = type;
		var->is_set = true;
		
		/* Set default value based on type */
		switch (type) {
		case ZIL_VAR_TYPE_BOOL:
			var->value.bool_val = false;
			break;
		case ZIL_VAR_TYPE_FLOAT64:
			var->value.float64_val = 0.0;
			break;
		case ZIL_VAR_TYPE_INT32:
			var->value.int32_val = 0;
			break;
		case ZIL_VAR_TYPE_UINT32:
			var->value.uint32_val = 0;
			break;
		case ZIL_VAR_TYPE_INT16:
			var->value.int16_val = 0;
			break;
		case ZIL_VAR_TYPE_UINT16:
			var->value.uint16_val = 0;
			break;
		case ZIL_VAR_TYPE_INT8:
			var->value.int8_val = 0;
			break;
		case ZIL_VAR_TYPE_UINT8:
			var->value.uint8_val = 0;
			break;
		default:
			break;
		}
		
		registered++;
	}
	
	pthread_mutex_unlock(&variables_mutex);
	
	nsi_print_trace("ZIL: Registered %u variables [%u-%u] for %s (type=%d)\n",
			registered, base_var_id, base_var_id + count - 1,
			driver_name, type);
	
	return 0;
}

/**
 * @brief Find or allocate a variable slot
 */
static struct zil_variable *zil_find_or_create_variable(uint32_t variable_id)
{
	struct zil_variable *free_slot = NULL;

	/* Search for existing variable or free slot */
	for (int i = 0; i < ZIL_MAX_VARIABLES; i++) {
		if (variables[i].is_set && variables[i].variable_id == variable_id) {
			return &variables[i];
		}
		if (!variables[i].is_set && free_slot == NULL) {
			free_slot = &variables[i];
		}
	}

	/* Use free slot if available */
	if (free_slot) {
		free_slot->variable_id = variable_id;
		free_slot->is_set = true;
		return free_slot;
	}

	nsi_print_error_and_exit("ZIL: No free variable slots available\n");
	return NULL;
}

/* === GET Functions === */

ZIL_API int zil_get_variable_float64(uint32_t variable_id, double *value)
{
	if (!value) {
		return -EINVAL;
	}

	pthread_mutex_lock(&variables_mutex);

	for (int i = 0; i < ZIL_MAX_VARIABLES; i++) {
		if (variables[i].is_set && 
		    variables[i].variable_id == variable_id) {
			if (variables[i].type == ZIL_VAR_TYPE_FLOAT64) {
				*value = variables[i].value.float64_val;
				pthread_mutex_unlock(&variables_mutex);
				return 0;
			}
			/* Type conversion */
			switch (variables[i].type) {
			case ZIL_VAR_TYPE_INT32:
				*value = (double)variables[i].value.int32_val;
				break;
			case ZIL_VAR_TYPE_UINT32:
				*value = (double)variables[i].value.uint32_val;
				break;
			case ZIL_VAR_TYPE_BOOL:
				*value = variables[i].value.bool_val ? 1.0 : 0.0;
				break;
			default:
				pthread_mutex_unlock(&variables_mutex);
				return -EINVAL;
			}
			pthread_mutex_unlock(&variables_mutex);
			return 0;
		}
	}

	pthread_mutex_unlock(&variables_mutex);
	
	/* Variable not found - return default */
	*value = 0.0;
	return 0;
}

ZIL_API int zil_get_variable_bool(uint32_t variable_id, bool *value)
{
	if (!value) {
		return -EINVAL;
	}

	pthread_mutex_lock(&variables_mutex);

	for (int i = 0; i < ZIL_MAX_VARIABLES; i++) {
		if (variables[i].is_set && 
		    variables[i].variable_id == variable_id) {
			if (variables[i].type == ZIL_VAR_TYPE_BOOL) {
				*value = variables[i].value.bool_val;
				pthread_mutex_unlock(&variables_mutex);
				return 0;
			}
			/* Type conversion */
			switch (variables[i].type) {
			case ZIL_VAR_TYPE_FLOAT64:
				*value = (variables[i].value.float64_val != 0.0);
				break;
			case ZIL_VAR_TYPE_INT32:
				*value = (variables[i].value.int32_val != 0);
				break;
			case ZIL_VAR_TYPE_UINT32:
				*value = (variables[i].value.uint32_val != 0);
				break;
			default:
				pthread_mutex_unlock(&variables_mutex);
				return -EINVAL;
			}
			pthread_mutex_unlock(&variables_mutex);
			return 0;
		}
	}

	pthread_mutex_unlock(&variables_mutex);
	
	/* Variable not found - return default */
	*value = false;
	return 0;
}

ZIL_API int zil_get_variable_int32(uint32_t variable_id, int32_t *value)
{
	if (!value) {
		return -EINVAL;
	}

	pthread_mutex_lock(&variables_mutex);

	for (int i = 0; i < ZIL_MAX_VARIABLES; i++) {
		if (variables[i].is_set && 
		    variables[i].variable_id == variable_id) {
			if (variables[i].type == ZIL_VAR_TYPE_INT32) {
				*value = variables[i].value.int32_val;
			} else {
				*value = (int32_t)variables[i].value.float64_val;
			}
			pthread_mutex_unlock(&variables_mutex);
			return 0;
		}
	}

	pthread_mutex_unlock(&variables_mutex);
	*value = 0;
	return 0;
}

/* === SET Functions === */

ZIL_API int zil_set_variable_float64(uint32_t variable_id, double value)
{
	pthread_mutex_lock(&variables_mutex);

	struct zil_variable *var = zil_find_or_create_variable(variable_id);
	if (!var) {
		pthread_mutex_unlock(&variables_mutex);
		return -ENOMEM;
	}

	var->type = ZIL_VAR_TYPE_FLOAT64;
	var->value.float64_val = value;

	pthread_mutex_unlock(&variables_mutex);
	return 0;
}

ZIL_API int zil_set_variable_bool(uint32_t variable_id, bool value)
{
	pthread_mutex_lock(&variables_mutex);

	struct zil_variable *var = zil_find_or_create_variable(variable_id);
	if (!var) {
		pthread_mutex_unlock(&variables_mutex);
		return -ENOMEM;
	}

	var->type = ZIL_VAR_TYPE_BOOL;
	var->value.bool_val = value;

	pthread_mutex_unlock(&variables_mutex);
	return 0;
}

ZIL_API int zil_set_variable_int32(uint32_t variable_id, int32_t value)
{
	pthread_mutex_lock(&variables_mutex);

	struct zil_variable *var = zil_find_or_create_variable(variable_id);
	if (!var) {
		pthread_mutex_unlock(&variables_mutex);
		return -ENOMEM;
	}

	var->type = ZIL_VAR_TYPE_INT32;
	var->value.int32_val = value;

	pthread_mutex_unlock(&variables_mutex);
	return 0;
}

ZIL_API int zil_set_variable_uint32(uint32_t variable_id, uint32_t value)
{
	pthread_mutex_lock(&variables_mutex);

	struct zil_variable *var = zil_find_or_create_variable(variable_id);
	if (!var) {
		pthread_mutex_unlock(&variables_mutex);
		return -ENOMEM;
	}

	var->type = ZIL_VAR_TYPE_UINT32;
	var->value.uint32_val = value;

	pthread_mutex_unlock(&variables_mutex);
	return 0;
}

/**
 * @brief Get the type of a variable
 * 
 * @param variable_id Variable ID to query
 * @param type Pointer to store the variable type
 * @return 0 on success, -EINVAL if variable not found
 */
ZIL_API int zil_get_variable_type(uint32_t variable_id, zil_var_type_t *type)
{
	if (!type) {
		return -EINVAL;
	}

	pthread_mutex_lock(&variables_mutex);

	for (int i = 0; i < ZIL_MAX_VARIABLES; i++) {
		if (variables[i].is_set && 
		    variables[i].variable_id == variable_id) {
			*type = variables[i].type;
			pthread_mutex_unlock(&variables_mutex);
			return 0;
		}
	}

	pthread_mutex_unlock(&variables_mutex);
	return -EINVAL;
}

/**
 * @brief Get all variables for FMU GetVariables request
 * 
 * This function is called by zmq_server_zil.c to retrieve values
 * that should be sent to the FMU.
 */
int zil_get_variables_batch(uint32_t *variable_ids, size_t count,
			    zil_var_type_t *types, void *values)
{
	/* This would be implemented to support batch reads from FMU */
	return -ENOTSUP;
}

/**
 * @brief Set all variables from FMU SetVariables request
 * 
 * This function is called by zmq_server_zil.c when the FMU sends
 * new variable values.
 */
int zil_set_variables_batch(uint32_t *variable_ids, size_t count,
			    zil_var_type_t *types, void *values)
{
	/* This would be implemented to support batch writes from FMU */
	return -ENOTSUP;
}
