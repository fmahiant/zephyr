# ZIL GPIO configuration options

# Copyright (c) 2025 ZIL Project
# SPDX-License-Identifier: Apache-2.0

config GPIO_ZIL
	bool "ZIL GPIO driver for FMU co-simulation"
	default y
	depends on DT_HAS_ZEPHYR_GPIO_ZIL_ENABLED
	help
	  Enable the ZIL GPIO driver for Zephyr-in-the-Loop co-simulation.
	  This driver exchanges GPIO pin states with an FMU via ZeroMQ.
	  Each GPIO pin is mapped to a variable ID that corresponds to an
	  FMI valueReference in the FMU's modelDescription.xml.
	  
	  This driver is designed for use with the native_sim_zil board.
	  
	  If unsure, say N.
