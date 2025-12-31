/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ADC Hardware Model for ZIL
 * 
 * This simulates ADC peripheral behavior at the register level.
 * It provides the hardware abstraction that adc_zil.c driver accesses,
 * and handles analog-to-digital conversion with FMU variable synchronization.
 */

#include "adc_zil_model.h"
#include "zil_variables.h"
#include "nsi_tracing.h"

#include <string.h>
#include <errno.h>

/* Array of ADC controllers */
static struct adc_zil_controller controllers[ADC_ZIL_MAX_CONTROLLERS];

int adc_zil_model_register_controller(uint8_t controller_id,
				      uint8_t num_channels,
				      uint32_t base_variable_id,
				      uint16_t ref_vdd_mv,
				      uint16_t ref_internal_mv)
{
	if (controller_id >= ADC_ZIL_MAX_CONTROLLERS) {
		nsi_print_warning("ADC ZIL: Invalid controller_id %u\n", controller_id);
		return -EINVAL;
	}

	if (num_channels > ADC_ZIL_MAX_CHANNELS) {
		nsi_print_warning("ADC ZIL: Too many channels %u (max %u)\n",
				  num_channels, ADC_ZIL_MAX_CHANNELS);
		return -EINVAL;
	}

	struct adc_zil_controller *ctrl = &controllers[controller_id];
	
	if (ctrl->registered) {
		nsi_print_warning("ADC ZIL: Controller %u already registered\n", controller_id);
		return -EALREADY;
	}

	memset(ctrl, 0, sizeof(*ctrl));
	
	ctrl->num_channels = num_channels;
	ctrl->base_var_id = base_variable_id;
	ctrl->ref_vdd_mv = ref_vdd_mv;
	ctrl->ref_internal_mv = ref_internal_mv;
	ctrl->resolution = 12;  /* Default 12-bit */
	ctrl->registered = true;

	nsi_print_trace("ADC ZIL: Registered controller %u with %u channels, base_var_id=%u\n",
			controller_id, num_channels, base_variable_id);

	return 0;
}

int adc_zil_model_configure_channel(uint8_t controller_id,
				    uint8_t channel_id,
				    uint16_t ref_mv,
				    uint8_t gain)
{
	if (controller_id >= ADC_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	struct adc_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	if (channel_id >= ctrl->num_channels) {
		return -EINVAL;
	}

	struct adc_zil_channel *chan = &ctrl->channels[channel_id];
	chan->variable_id = ctrl->base_var_id + channel_id;
	chan->ref_mv = ref_mv;
	chan->gain = gain;
	chan->configured = true;

	return 0;
}

int adc_zil_model_write_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t value)
{
	if (controller_id >= ADC_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	struct adc_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	switch (reg_offset) {
	case ADC_ZIL_REG_CR:
		ctrl->control_reg = value;
		/* In real ADC, START bit would trigger conversion */
		/* For ZIL, conversions happen on-demand in read_channel */
		break;

	case ADC_ZIL_REG_CHSELR:
		ctrl->channel_select = value;
		break;

	case ADC_ZIL_REG_RESOLUTION:
		if (value > 16) {
			return -EINVAL;
		}
		ctrl->resolution = value;
		break;

	case ADC_ZIL_REG_DR:
		/* Data register is read-only */
		return -EPERM;

	default:
		return -EINVAL;
	}

	return 0;
}

int adc_zil_model_read_reg(uint8_t controller_id, uint32_t reg_offset, uint32_t *value)
{
	if (controller_id >= ADC_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	if (!value) {
		return -EINVAL;
	}

	struct adc_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	switch (reg_offset) {
	case ADC_ZIL_REG_CR:
		/* Always ready for conversion in simulation */
		*value = ctrl->control_reg | ADC_ZIL_CR_READY;
		break;

	case ADC_ZIL_REG_CHSELR:
		*value = ctrl->channel_select;
		break;

	case ADC_ZIL_REG_DR:
		*value = ctrl->data_reg;
		break;

	case ADC_ZIL_REG_RESOLUTION:
		*value = ctrl->resolution;
		break;

	default:
		return -EINVAL;
	}

	return 0;
}

int adc_zil_model_read_channel(uint8_t controller_id,
			       uint8_t channel_id,
			       uint8_t resolution,
			       uint16_t *value)
{
	if (controller_id >= ADC_ZIL_MAX_CONTROLLERS) {
		return -EINVAL;
	}

	if (!value) {
		return -EINVAL;
	}

	struct adc_zil_controller *ctrl = &controllers[controller_id];
	
	if (!ctrl->registered) {
		return -ENODEV;
	}

	if (channel_id >= ctrl->num_channels) {
		return -EINVAL;
	}

	struct adc_zil_channel *chan = &ctrl->channels[channel_id];
	
	if (!chan->configured) {
		return -ENOTSUP;
	}

	/* Read voltage from FMU (in millivolts) */
	double voltage_mv = 0.0;
	
	if (zil_get_variable_float64(chan->variable_id, &voltage_mv) != 0) {
		nsi_print_warning("ADC ZIL: Failed to read var_id=%u for channel %u\n",
				  chan->variable_id, channel_id);
		voltage_mv = 0.0;
	}

	/* Apply gain */
	switch (chan->gain) {
	case ADC_ZIL_GAIN_1_6:
		voltage_mv *= 6.0;
		break;
	case ADC_ZIL_GAIN_1_5:
		voltage_mv *= 5.0;
		break;
	case ADC_ZIL_GAIN_1_4:
		voltage_mv *= 4.0;
		break;
	case ADC_ZIL_GAIN_1_3:
		voltage_mv *= 3.0;
		break;
	case ADC_ZIL_GAIN_1_2:
		voltage_mv *= 2.0;
		break;
	case ADC_ZIL_GAIN_2:
		voltage_mv /= 2.0;
		break;
	case ADC_ZIL_GAIN_3:
		voltage_mv /= 3.0;
		break;
	case ADC_ZIL_GAIN_4:
		voltage_mv /= 4.0;
		break;
	case ADC_ZIL_GAIN_8:
		voltage_mv /= 8.0;
		break;
	case ADC_ZIL_GAIN_16:
		voltage_mv /= 16.0;
		break;
	case ADC_ZIL_GAIN_32:
		voltage_mv /= 32.0;
		break;
	case ADC_ZIL_GAIN_64:
		voltage_mv /= 64.0;
		break;
	case ADC_ZIL_GAIN_1:
	default:
		/* No gain adjustment */
		break;
	}

	/* Clamp voltage to reference range */
	if (voltage_mv < 0.0) {
		voltage_mv = 0.0;
	}
	if (voltage_mv > chan->ref_mv) {
		voltage_mv = chan->ref_mv;
	}

	/* Convert to digital value */
	uint16_t max_value = (1U << resolution) - 1;
	uint16_t adc_value = (uint16_t)((voltage_mv / chan->ref_mv) * max_value);

	*value = adc_value;
	ctrl->data_reg = adc_value;  /* Store in data register */

	return 0;
}
