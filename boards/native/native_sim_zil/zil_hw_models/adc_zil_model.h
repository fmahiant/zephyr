/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef ADC_ZIL_MODEL_H
#define ADC_ZIL_MODEL_H

#include <stdint.h>
#include <stdbool.h>

/**
 * @brief ADC ZIL Hardware Model
 * 
 * This simulates an ADC peripheral for the native_sim_zil board.
 * It provides register-level interfaces that drivers can access,
 * and synchronizes analog values with FMU variables.
 */

/* Maximum number of ADC controllers */
#define ADC_ZIL_MAX_CONTROLLERS 4

/* Maximum channels per controller */
#define ADC_ZIL_MAX_CHANNELS 32

/* Register offsets (similar to real ADC peripherals) */
#define ADC_ZIL_REG_CR          0x00  /* Control register */
#define ADC_ZIL_REG_CHSELR      0x04  /* Channel selection register */
#define ADC_ZIL_REG_DR          0x08  /* Data register */
#define ADC_ZIL_REG_RESOLUTION  0x0C  /* Resolution configuration */
#define ADC_ZIL_REG_REFSEL      0x10  /* Reference selection */

/* Control register bits */
#define ADC_ZIL_CR_START  (1U << 0)  /* Start conversion */
#define ADC_ZIL_CR_READY  (1U << 1)  /* Conversion ready (read-only) */

/* Gain settings (matching Zephyr ADC API) */
enum adc_zil_gain {
	ADC_ZIL_GAIN_1_6 = 0,
	ADC_ZIL_GAIN_1_5,
	ADC_ZIL_GAIN_1_4,
	ADC_ZIL_GAIN_1_3,
	ADC_ZIL_GAIN_1_2,
	ADC_ZIL_GAIN_1,
	ADC_ZIL_GAIN_2,
	ADC_ZIL_GAIN_3,
	ADC_ZIL_GAIN_4,
	ADC_ZIL_GAIN_8,
	ADC_ZIL_GAIN_16,
	ADC_ZIL_GAIN_32,
	ADC_ZIL_GAIN_64,
};

/**
 * @brief ADC channel configuration
 */
struct adc_zil_channel {
	uint32_t variable_id;   /* FMU variable ID */
	uint16_t ref_mv;        /* Reference voltage in millivolts */
	uint8_t gain;           /* Gain setting (adc_zil_gain) */
	bool configured;        /* Whether channel is configured */
};

/**
 * @brief ADC controller state
 */
struct adc_zil_controller {
	struct adc_zil_channel channels[ADC_ZIL_MAX_CHANNELS];
	uint32_t control_reg;        /* Control register value */
	uint32_t channel_select;     /* Selected channels bitmask */
	uint16_t data_reg;           /* Last conversion result */
	uint8_t resolution;          /* ADC resolution in bits */
	uint8_t num_channels;        /* Number of channels */
	uint32_t base_var_id;        /* Base variable ID */
	uint16_t ref_vdd_mv;         /* VDD reference voltage */
	uint16_t ref_internal_mv;    /* Internal reference voltage */
	bool registered;             /* Whether controller is active */
};

/**
 * @brief Register an ADC controller
 * 
 * @param controller_id Controller index (0-3)
 * @param num_channels Number of ADC channels
 * @param base_variable_id Base variable ID for FMU communication
 * @param ref_vdd_mv VDD reference voltage in millivolts
 * @param ref_internal_mv Internal reference voltage in millivolts
 * @return 0 on success, negative errno on error
 */
int adc_zil_model_register_controller(uint8_t controller_id,
				      uint8_t num_channels,
				      uint32_t base_variable_id,
				      uint16_t ref_vdd_mv,
				      uint16_t ref_internal_mv);

/**
 * @brief Configure an ADC channel
 * 
 * @param controller_id Controller index
 * @param channel_id Channel number
 * @param ref_mv Reference voltage in millivolts
 * @param gain Gain setting
 * @return 0 on success, negative errno on error
 */
int adc_zil_model_configure_channel(uint8_t controller_id,
				    uint8_t channel_id,
				    uint16_t ref_mv,
				    uint8_t gain);

/**
 * @brief Write to an ADC register
 * 
 * @param controller_id Controller index
 * @param reg_offset Register offset (ADC_ZIL_REG_*)
 * @param value Value to write
 * @return 0 on success, negative errno on error
 */
int adc_zil_model_write_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t value);

/**
 * @brief Read from an ADC register
 * 
 * @param controller_id Controller index
 * @param reg_offset Register offset (ADC_ZIL_REG_*)
 * @param value Pointer to store read value
 * @return 0 on success, negative errno on error
 */
int adc_zil_model_read_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t *value);

/**
 * @brief Read ADC channel value
 * 
 * Performs conversion by reading from FMU, applying gain, and converting to digital value.
 * 
 * @param controller_id Controller index
 * @param channel_id Channel number
 * @param resolution Resolution in bits
 * @param value Pointer to store converted value
 * @return 0 on success, negative errno on error
 */
int adc_zil_model_read_channel(uint8_t controller_id,
			       uint8_t channel_id,
			       uint8_t resolution,
			       uint16_t *value);

/**
 * @brief Get controller ID from device tree instance
 * 
 * @param dt_inst Device tree instance number
 * @return Controller ID
 */
static inline uint8_t adc_zil_dt_inst_to_controller_id(uint8_t dt_inst)
{
	return dt_inst;
}

#endif /* ADC_ZIL_MODEL_H */
