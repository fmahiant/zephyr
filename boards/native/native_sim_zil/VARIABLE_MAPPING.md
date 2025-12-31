# ZIL Variable Mapping

This document describes how hardware peripherals (GPIO, ADC) are mapped to FMU variables in the Zephyr-in-the-Loop (ZIL) board.

## Overview

The ZIL board provides custom drivers (`gpio-zil` and `adc-zil`) that exchange data with the FMU via ZeroMQ instead of emulating hardware behavior locally. Each pin/channel is mapped to a unique **variable ID** that corresponds to an FMI `valueReference` in the FMU's `modelDescription.xml`.

## Architecture

```
┌─────────────────────┐           ┌─────────────────────┐           ┌─────────────┐
│   Zephyr App        │           │  ZIL Variable       │           │   FMU       │
│                     │           │  Storage            │           │             │
│  gpio_pin_set(0)───→│──────────→│  var[1000] = true   │──────────→│  ZeroMQ     │
│  adc_read(ch2) ◄────│←──────────│  var[2002] = 1.5V   │←──────────│  SetVars    │
│                     │           │                     │           │  GetVars    │
└─────────────────────┘           └─────────────────────┘           └─────────────┘
```

## Variable ID Allocation

### GPIO (gpio0)

- **Base Variable ID**: 1000
- **Number of Pins**: 32
- **Variable ID Range**: 1000-1031
- **Type**: Boolean (true/false)
- **Mapping**: `variable_id = 1000 + pin_number`

| Pin | Variable ID | Description |
|-----|-------------|-------------|
| 0   | 1000        | GPIO pin 0 |
| 1   | 1001        | GPIO pin 1 |
| ... | ...         | ... |
| 31  | 1031        | GPIO pin 31 |

**Example Usage:**
```c
// Zephyr application
const struct device *gpio = DEVICE_DT_GET(DT_NODELABEL(gpio0));
gpio_pin_configure(gpio, 0, GPIO_OUTPUT);
gpio_pin_set(gpio, 0, 1);  // Sets var[1000] = true in FMU

gpio_pin_configure(gpio, 5, GPIO_INPUT);
int val = gpio_pin_get(gpio, 5);  // Reads var[1005] from FMU
```

**FMU modelDescription.xml:**
```xml
<!-- GPIO pin 0 as output (FMU sets, Zephyr reads) -->
<Boolean name="gpio_pin_0" valueReference="1000" causality="input">
    <Boolean start="false"/>
</Boolean>

<!-- GPIO pin 5 as input (Zephyr sets, FMU reads) -->
<Boolean name="gpio_pin_5" valueReference="1005" causality="output">
    <Boolean start="false"/>
</Boolean>
```

### ADC (adc0)

- **Base Variable ID**: 2000
- **Number of Channels**: 8
- **Variable ID Range**: 2000-2007
- **Type**: Float64 (voltage in millivolts)
- **Mapping**: `variable_id = 2000 + channel_number`

| Channel | Variable ID | Description |
|---------|-------------|-------------|
| 0       | 2000        | ADC channel 0 |
| 1       | 2001        | ADC channel 1 |
| ...     | ...         | ... |
| 7       | 2007        | ADC channel 7 |

**Example Usage:**
```c
// Zephyr application
const struct device *adc = DEVICE_DT_GET(DT_NODELABEL(adc0));

struct adc_channel_cfg ch_cfg = {
    .channel_id = 0,
    .gain = ADC_GAIN_1,
    .reference = ADC_REF_VDD_1,  // 3.3V reference
};
adc_channel_setup(adc, &ch_cfg);

uint16_t buf;
struct adc_sequence seq = {
    .channels = BIT(0),
    .buffer = &buf,
    .buffer_size = sizeof(buf),
    .resolution = 12,  // 12-bit ADC
};

adc_read(adc, &seq);  // Reads var[2000] from FMU (in mV), converts to 12-bit value
```

**FMU modelDescription.xml:**
```xml
<!-- ADC channel 0 - temperature sensor (FMU provides voltage) -->
<Float64 name="adc_ch0_voltage_mv" valueReference="2000" causality="input">
    <Float64 start="0.0" unit="mV"/>
</Float64>
```

**Conversion:**
- FMU provides voltage in millivolts (e.g., 1650.0 mV = 1.65V)
- ADC driver converts to digital value based on resolution and reference
- Example: 1650 mV with 3300 mV ref and 12-bit → ADC value = (1650/3300) * 4095 = 2047

## Data Flow

### GPIO Output (Zephyr → FMU)

1. Zephyr app calls `gpio_pin_set(gpio, 3, 1)`
2. `gpio_zil` driver calls `zil_set_variable_bool(1003, true)`
3. Variable stored in `zil_variables.c`
4. FMU calls `fmi3GetFloat64([1003], ...)` via ZeroMQ
5. `zmq_server_zil.c` calls `handle_get_variables()`
6. Variable retrieved from storage and sent to FMU

### GPIO Input (FMU → Zephyr)

1. FMU calls `fmi3SetFloat64([1005], [true])` via ZeroMQ
2. `zmq_server_zil.c` calls `handle_set_variables()`
3. Calls `zil_set_variable_bool(1005, true)`
4. Variable stored in `zil_variables.c`
5. Zephyr app calls `gpio_pin_get(gpio, 5)`
6. `gpio_zil` driver calls `zil_get_variable_bool(1005, &val)`
7. Returns stored value

### ADC Read (FMU → Zephyr)

1. FMU updates sensor value: `fmi3SetFloat64([2000], [1650.0])` (1.65V)
2. `zmq_server_zil.c` stores `var[2000] = 1650.0` (mV)
3. Zephyr app calls `adc_read(adc, &seq)` for channel 0
4. `adc_zil` driver calls `zil_get_variable_float64(2000, &voltage_mv)`
5. Retrieves `1650.0` mV
6. Converts to ADC value: `(1650/3300) * 4095 = 2047`
7. Returns 2047 to application

## Adding New Peripherals

To add a new peripheral (e.g., PWM, SPI):

1. **Allocate Variable ID Range:**
   - Choose non-overlapping range (e.g., PWM: 3000-3007)

2. **Create Driver:**
   ```c
   // pwm_zil.c
   extern int zil_get_variable_float64(uint32_t variable_id, double *value);
   extern int zil_set_variable_float64(uint32_t variable_id, double value);
   
   // Use base_variable_id + channel for PWM duty cycle
   ```

3. **Update DTS:**
   ```dts
   pwm0: pwm_zil {
       compatible = "zephyr,pwm-zil";
       #pwm-cells = <3>;
       base-variable-id = <3000>;
   };
   ```

4. **Update CMakeLists.txt:**
   ```cmake
   zephyr_library_sources(
       pwm_zil.c
   )
   ```

5. **Document Mapping:**
   Add to this file and update FMU `modelDescription.xml`

## Configuration

Edit `native_sim_zil.dts` to change:

- Number of GPIO pins: `ngpios = <32>;`
- GPIO base variable ID: `base-variable-id = <1000>;`
- Number of ADC channels: `nchannels = <8>;`
- ADC base variable ID: `base-variable-id = <2000>;`
- ADC reference voltages: `ref-vdd-mv = <3300>;`

## Debugging

### Check Variable Storage

Variables are stored in `zil_variables.c` with a mutex-protected array (max 256 variables).

To debug variable exchange:
1. Enable tracing: Set `CONFIG_LOG_DEFAULT_LEVEL=4` (debug)
2. Watch ZeroMQ messages: Check `zmq_server_zil.c` trace output
3. Verify variable IDs match between Zephyr DTS and FMU XML

### Common Issues

**"Variable not found" warnings:**
- FMU requesting variable ID that doesn't exist
- Check FMU `modelDescription.xml` valueReference matches DTS base-variable-id + offset

**ADC returns zero:**
- FMU hasn't set variable yet (default is 0.0)
- Check FMU calls `fmi3SetFloat64()` before Zephyr reads

**GPIO doesn't update:**
- Check pin configured as correct direction (input vs output)
- Verify FMU causality matches (input→output, output→input)
- Variable ID mismatch

## Performance

- Variable storage uses O(n) linear search (acceptable for ~100s of variables)
- Mutex-protected for thread safety
- Each GPIO/ADC operation = 1 variable get/set (no batching within drivers)
- ZeroMQ batches multiple variables per RPC call

## Example FMU Configuration

Complete example for 4 GPIOs + 2 ADC channels:

```xml
<ModelVariables>
  <!-- GPIO outputs from Zephyr perspective (inputs to FMU) -->
  <Boolean name="led_red" valueReference="1000" causality="output">
    <Boolean start="false"/>
  </Boolean>
  <Boolean name="led_green" valueReference="1001" causality="output">
    <Boolean start="false"/>
  </Boolean>
  
  <!-- GPIO inputs to Zephyr (outputs from FMU) -->
  <Boolean name="button_0" valueReference="1002" causality="input">
    <Boolean start="false"/>
  </Boolean>
  <Boolean name="button_1" valueReference="1003" causality="input">
    <Boolean start="false"/>
  </Boolean>
  
  <!-- ADC inputs to Zephyr (outputs from FMU - sensor voltages) -->
  <Float64 name="temp_sensor_mv" valueReference="2000" causality="input">
    <Float64 start="1650.0" unit="mV"/>  <!-- 1.65V = 25°C -->
  </Float64>
  <Float64 name="light_sensor_mv" valueReference="2001" causality="input">
    <Float64 start="0.0" unit="mV"/>
  </Float64>
</ModelVariables>
```

## References

- Device Tree source: `native_sim_zil.dts`
- GPIO driver: `gpio_zil.c`
- ADC driver: `adc_zil.c`
- Variable storage: `zil_variables.c`
- ZeroMQ server: `zmq_server_zil.c`
- Protocol definition: `zephyr_interface.proto`
