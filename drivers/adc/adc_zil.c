/*
 * Copyright (c) 2025 ZIL Project
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * @file
 * @brief ADC driver for Zephyr-in-the-Loop (ZIL)
 * 
 * This ADC driver accesses the ADC hardware model which simulates
 * an ADC peripheral and synchronizes with FMU variables.
 */

#define DT_DRV_COMPAT zephyr_adc_zil

#include <stdlib.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(adc_zil, CONFIG_ADC_LOG_LEVEL);

#define ADC_CONTEXT_USES_KERNEL_TIMER
#include "adc_context.h"

/* ADC hardware model interface */
#include "adc_zil_model.h"

/**
 * @brief ADC ZIL controller configuration
 */
struct adc_zil_config {
	/** Number of supported channels */
	uint8_t num_channels;
	/** Base variable ID - each channel uses base_variable_id + channel_number */
	uint32_t base_variable_id;
	/** Reference voltage for VDD in millivolts */
	uint16_t ref_vdd_mv;
	/** Reference voltage for internal reference in millivolts */
	uint16_t ref_internal_mv;
	/** Controller ID for HW model */
	uint8_t controller_id;
};

/**
 * @brief ADC ZIL controller runtime data
 */
struct adc_zil_data {
	/** ADC context for sequence handling */
	struct adc_context ctx;
	/** Buffer for current sample */
	uint16_t *buffer;
	/** Buffer pointer for repeated sampling */
	uint16_t *repeat_buffer;
	/** Active channel mask */
	uint32_t channels;
};

static void adc_context_start_sampling(struct adc_context *ctx)
{
	/* Sampling starts immediately - data is already available from FMU */
}

static void adc_context_update_buffer_pointer(struct adc_context *ctx,
					      bool repeat_sampling)
{
	struct adc_zil_data *data = CONTAINER_OF(ctx, struct adc_zil_data, ctx);

	if (repeat_sampling) {
		data->buffer = data->repeat_buffer;
	}
}

static int adc_zil_channel_setup(const struct device *dev,
				 const struct adc_channel_cfg *channel_cfg)
{
	const struct adc_zil_config *cfg = dev->config;

	if (channel_cfg->channel_id >= cfg->num_channels) {
		LOG_ERR("Invalid channel %d", channel_cfg->channel_id);
		return -EINVAL;
	}

	/* Determine reference voltage based on reference type */
	uint16_t ref_mv;
	switch (channel_cfg->reference) {
	case ADC_REF_VDD_1:
	case ADC_REF_VDD_1_2:
	case ADC_REF_VDD_1_3:
	case ADC_REF_VDD_1_4:
		ref_mv = cfg->ref_vdd_mv;
		break;
	case ADC_REF_INTERNAL:
		ref_mv = cfg->ref_internal_mv;
		break;
	case ADC_REF_EXTERNAL0:
	case ADC_REF_EXTERNAL1:
		/* Could be extended to support external references */
		ref_mv = 3300; /* Default to 3.3V */
		break;
	default:
		LOG_ERR("Unsupported reference type");
		return -EINVAL;
	}

	/* Map Zephyr gain enum to HW model gain enum */
	uint8_t hw_gain;
	switch (channel_cfg->gain) {
	case ADC_GAIN_1_6:
		hw_gain = ADC_ZIL_GAIN_1_6;
		break;
	case ADC_GAIN_1_5:
		hw_gain = ADC_ZIL_GAIN_1_5;
		break;
	case ADC_GAIN_1_4:
		hw_gain = ADC_ZIL_GAIN_1_4;
		break;
	case ADC_GAIN_1_3:
		hw_gain = ADC_ZIL_GAIN_1_3;
		break;
	case ADC_GAIN_1_2:
		hw_gain = ADC_ZIL_GAIN_1_2;
		break;
	case ADC_GAIN_2:
		hw_gain = ADC_ZIL_GAIN_2;
		break;
	case ADC_GAIN_3:
		hw_gain = ADC_ZIL_GAIN_3;
		break;
	case ADC_GAIN_4:
		hw_gain = ADC_ZIL_GAIN_4;
		break;
	case ADC_GAIN_8:
		hw_gain = ADC_ZIL_GAIN_8;
		break;
	case ADC_GAIN_16:
		hw_gain = ADC_ZIL_GAIN_16;
		break;
	case ADC_GAIN_32:
		hw_gain = ADC_ZIL_GAIN_32;
		break;
	case ADC_GAIN_64:
		hw_gain = ADC_ZIL_GAIN_64;
		break;
	case ADC_GAIN_1:
	default:
		hw_gain = ADC_ZIL_GAIN_1;
		break;
	}

	/* Configure channel in HW model */
	int ret = adc_zil_model_configure_channel(cfg->controller_id,
						  channel_cfg->channel_id,
						  ref_mv,
						  hw_gain);
	if (ret != 0) {
		LOG_ERR("Failed to configure channel %d", channel_cfg->channel_id);
		return ret;
	}

	LOG_DBG("Channel %d configured: ref_mv=%u, gain=%u",
		channel_cfg->channel_id, ref_mv, hw_gain);

	return 0;
}

static int adc_zil_read(const struct device *dev,
			const struct adc_sequence *sequence)
{
	const struct adc_zil_config *cfg = dev->config;
	struct adc_zil_data *data = dev->data;
	int error = 0;

	if (sequence->resolution > 16) {
		LOG_ERR("Resolution %d not supported", sequence->resolution);
		return -EINVAL;
	}

	if (!sequence->channels) {
		LOG_ERR("No channels selected");
		return -EINVAL;
	}

	/* Check all requested channels are valid */
	for (uint8_t i = 0; i < cfg->num_channels; i++) {
		if (sequence->channels & BIT(i)) {
			if (i >= cfg->num_channels) {
				LOG_ERR("Invalid channel %d", i);
				return -EINVAL;
			}
		}
	}

	adc_context_lock(&data->ctx, false, NULL);
	
	data->buffer = sequence->buffer;
	data->channels = sequence->channels;
	
	adc_context_start_read(&data->ctx, sequence);

	/* Read all requested channels from HW model */
	uint16_t *buf = data->buffer;

	for (uint8_t chan_id = 0; chan_id < cfg->num_channels; chan_id++) {
		if (!(sequence->channels & BIT(chan_id))) {
			continue;
		}

		uint16_t adc_value = 0;
		
		/* Read from HW model (which reads from FMU and performs conversion) */
		int ret = adc_zil_model_read_channel(cfg->controller_id,
						     chan_id,
						     sequence->resolution,
						     &adc_value);
		if (ret != 0) {
			LOG_WRN("Failed to read channel %d", chan_id);
			adc_value = 0;
		}

		*buf++ = adc_value;
	}

	adc_context_on_sampling_done(&data->ctx, dev);

	error = adc_context_wait_for_completion(&data->ctx);
	adc_context_release(&data->ctx, error);

	return error;
}

#ifdef CONFIG_ADC_ASYNC
static int adc_zil_read_async(const struct device *dev,
			      const struct adc_sequence *sequence,
			      struct k_poll_signal *async)
{
	struct adc_zil_data *data = dev->data;
	int error;

	adc_context_lock(&data->ctx, true, async);
	error = adc_zil_read(dev, sequence);
	adc_context_release(&data->ctx, error);

	return error;
}
#endif

static int adc_zil_init(const struct device *dev)
{
	const struct adc_zil_config *cfg = dev->config;
	struct adc_zil_data *data = dev->data;
	int ret;

	/* Initialize ADC context */
	adc_context_init(&data->ctx);

	/* Register controller with HW model */
	ret = adc_zil_model_register_controller(cfg->controller_id,
						cfg->num_channels,
						cfg->base_variable_id,
						cfg->ref_vdd_mv,
						cfg->ref_internal_mv);
	if (ret != 0) {
		LOG_ERR("Failed to register controller %u", cfg->controller_id);
		return ret;
	}

	/* Unlock the context to make it available for the first read operation */
	adc_context_unlock_unconditionally(&data->ctx);

	LOG_INF("ADC ZIL initialized: controller=%u, channels=%u, base_var_id=%u",
		cfg->controller_id, cfg->num_channels, cfg->base_variable_id);

	return 0;
}

static const struct adc_driver_api adc_zil_api = {
	.channel_setup = adc_zil_channel_setup,
	.read = adc_zil_read,
#ifdef CONFIG_ADC_ASYNC
	.read_async = adc_zil_read_async,
#endif
	.ref_internal = 1200, /* 1.2V internal reference */
};

#define ADC_ZIL_INIT(inst)							\
	static struct adc_zil_data adc_zil_data_##inst;				\
										\
	static const struct adc_zil_config adc_zil_config_##inst = {		\
		.num_channels = DT_INST_PROP(inst, nchannels),			\
		.base_variable_id = DT_INST_PROP(inst, base_variable_id),	\
		.ref_vdd_mv = DT_INST_PROP_OR(inst, ref_vdd_mv, 3300),		\
		.ref_internal_mv = DT_INST_PROP_OR(inst, ref_internal_mv, 1200),\
		.controller_id = inst,						\
	};									\
										\
	DEVICE_DT_INST_DEFINE(inst,						\
			      adc_zil_init,					\
			      NULL,						\
			      &adc_zil_data_##inst,				\
			      &adc_zil_config_##inst,				\
			      POST_KERNEL,					\
			      CONFIG_ADC_INIT_PRIORITY,				\
			      &adc_zil_api);

DT_INST_FOREACH_STATUS_OKAY(ADC_ZIL_INIT)
