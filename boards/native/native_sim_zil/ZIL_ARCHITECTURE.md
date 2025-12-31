# ZIL Variable Registration Architecture

## Overview

The ZIL (Zephyr-in-the-Loop) variable system uses a **self-registration pattern** where drivers automatically register their variable ranges during initialization. This makes the system future-proof and requires no modifications to `zil_variables.c` when adding new drivers.

## Architecture Diagram

```
┌─────────────────────────────────────────────────────────────┐
│                    Device Tree (DTS)                        │
│  ┌───────────────────────────────────────────────────────┐  │
│  │ gpio0: gpio_zil {                                     │  │
│  │   compatible = "zephyr,gpio-zil";                     │  │
│  │   base-variable-id = <1000>;  ← Driver reads this    │  │
│  │   ngpios = <32>;                                      │  │
│  │ };                                                    │  │
│  │                                                       │  │
│  │ adc0: adc_zil {                                       │  │
│  │   compatible = "zephyr,adc-zil";                      │  │
│  │   base-variable-id = <2000>;  ← Driver reads this    │  │
│  │   nchannels = <8>;                                    │  │
│  │ };                                                    │  │
│  └───────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────┘
                           │
                           │ DT macros
                           ▼
┌─────────────────────────────────────────────────────────────┐
│                    Driver Initialization                    │
│  ┌───────────────────────────────────────────────────────┐  │
│  │ gpio_zil_init():                                      │  │
│  │   cfg->base_variable_id = DT_PROP(...);               │  │
│  │   cfg->num_pins = DT_PROP(...);                       │  │
│  └───────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────┘
                           │
                           │ Registers variables
                           ▼
┌─────────────────────────────────────────────────────────────┐
│         zil_variables.c (Generic Storage - No Changes!)     │
│  ┌───────────────────────────────────────────────────────┐  │
│  │ Variable Registry:                                    │  │
│  │   [1000] = {type: BOOL,    value: false}  ← GPIO 0   │  │
│  │   [1001] = {type: BOOL,    value: false}  ← GPIO 1   │  │
│  │   ...                                                 │  │
│  │   [1031] = {type: BOOL,    value: false}  ← GPIO 31  │  │
│  │   [2000] = {type: FLOAT64, value: 0.0}    ← ADC 0    │  │
│  │   [2001] = {type: FLOAT64, value: 0.0}    ← ADC 1    │  │
│  │   ...                                                 │  │
│  │   [2007] = {type: FLOAT64, value: 0.0}    ← ADC 7    │  │
│  └───────────────────────────────────────────────────────┘  │
└─────────────────────────────────────────────────────────────┘
                           │
                           │ Read/Write access
                           ▼
┌─────────────────────────────────────────────────────────────┐
│                  ZMQ Server / FMU Interface                 │
│  Exchanges variables with FMU using variable IDs            │
└─────────────────────────────────────────────────────────────┘
```

## Key Principles

### 1. Device Tree as Single Source of Truth

Each ZIL driver node in DTS defines:
- `base-variable-id`: Starting FMI valueReference
- Number of units: `ngpios`, `nchannels`, etc.
- Other driver-specific properties

```dts
gpio0: gpio_zil {
    compatible = "zephyr,gpio-zil";
    base-variable-id = <1000>;
    ngpios = <32>;
};
```

### 2. Driver Self-Registration

Each driver reads DTS properties and registers its range:

```c
static int my_driver_init(const struct device *dev) {
    const struct my_config *cfg = dev->config;
    
    // Register variable range from DTS
    zil_register_variable_range(
        cfg->base_variable_id,   // From DTS
        cfg->num_units,          // From DTS
        ZIL_VAR_TYPE_XXX,        // Driver chooses type
        dev->name                // For logging
    );
    
    return 0;
}
```

### 3. Generic Variable Storage

`zil_variables.c` provides a generic registry with **no driver-specific code**:

```c
// No knowledge of GPIO, ADC, PWM, etc.
// Just stores variable_id → value mappings
int zil_register_variable_range(uint32_t base_var_id, 
                                uint32_t count,
                                zil_var_type_t type,
                                const char *driver_name);
```

## Variable ID Allocation

Organize variable IDs by driver type to avoid conflicts:

| Range          | Driver Type | Example            |
|----------------|-------------|-------------------|
| 0              | Time        | Independent var   |
| 1000-1999      | GPIO        | gpio0: 1000-1031  |
| 2000-2999      | ADC         | adc0: 2000-2007   |
| 3000-3999      | PWM         | pwm0: 3000-3003   |
| 4000-4999      | I2C         | i2c0: 4000-4063   |
| 5000-5999      | SPI         | spi0: 5000-5015   |
| 6000-6999      | UART        | uart1: 6000-6001  |
| 7000-9999      | Reserved    |                   |

## Adding a New Driver (Example: PWM)

### Step 1: Create Driver File

```c
// drivers/pwm/pwm_zil.c
#define DT_DRV_COMPAT zephyr_pwm_zil

#include <zephyr/drivers/pwm.h>
#include "zil_variables.h"  // Provided by native_sim infrastructure

static int pwm_zil_init(const struct device *dev) {
    const struct pwm_zil_config *cfg = dev->config;
    
    // Self-register! No changes to zil_variables.c needed!
    zil_register_variable_range(
        cfg->base_variable_id,
        cfg->num_channels,
        ZIL_VAR_TYPE_UINT32,  // PWM duty cycle
        dev->name
    );
    
    return 0;
}
```

### Step 2: Add DTS Node

```dts
// boards/native/native_sim_zil/native_sim_zil.dts
pwm0: pwm {
    compatible = "zephyr,pwm-zil";
    status = "okay";
    #pwm-cells = <3>;
    num-channels = <4>;
    base-variable-id = <3000>;  // PWM uses 3000-3003
};
```

### Step 3: Build and Run

```bash
west build -b native_sim_zil samples/basic/blinky
```

**That's it! No modifications to `zil_variables.c` required!**

## Benefits

✅ **Future-proof**: Add new drivers without modifying core code  
✅ **DTS-driven**: Single source of truth for variable mapping  
✅ **Type-safe**: Each driver chooses appropriate variable type  
✅ **Automatic**: Registration happens during driver init  
✅ **Flexible**: Easy to add PWM, I2C, SPI, UART, CAN, etc.  
✅ **Scalable**: Supports up to 1024 variables  

## API Reference

### Registration API

```c
int zil_register_variable_range(
    uint32_t base_var_id,      // Starting variable ID
    uint32_t count,            // Number of variables
    zil_var_type_t type,       // Variable type
    const char *driver_name    // For logging
);
```

### Access APIs

```c
// Getters
int zil_get_variable_bool(uint32_t variable_id, bool *value);
int zil_get_variable_float64(uint32_t variable_id, double *value);
int zil_get_variable_int32(uint32_t variable_id, int32_t *value);

// Setters
int zil_set_variable_bool(uint32_t variable_id, bool value);
int zil_set_variable_float64(uint32_t variable_id, double value);
int zil_set_variable_int32(uint32_t variable_id, int32_t value);
int zil_set_variable_uint32(uint32_t variable_id, uint32_t value);
```

## Thread Safety

All variable operations are protected by a mutex. Safe to call from:
- Multiple drivers
- Multiple threads
- ISR context (for quick reads/writes)

## Debugging

Enable trace logging to see registration:

```
ZIL: Variable storage initialized (1024 max variables)
ZIL: Registered 32 variables [1000-1031] for gpio0 (type=3)
ZIL: Registered 8 variables [2000-2007] for adc0 (type=1)
```
