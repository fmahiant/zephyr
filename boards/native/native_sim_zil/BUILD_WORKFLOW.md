# ZIL (Zephyr-in-the-Loop) FMU Build Workflow

This document describes the complete build workflow for generating the ZephyrFMU from Zephyr DTS.

## Architecture Overview

```
┌─────────────────────────────────────────────────────────────┐
│  1. ZEPHYR BUILD (native_sim_zil)                           │
│                                                              │
│  Input:  boards/native/native_sim_zil/native_sim_zil.dts    │
│          └─ gpio0: base-variable-id = <1000>, ngpios = 32   │
│          └─ adc0:  base-variable-id = <2000>, nchannels = 8 │
│                                                              │
│  Process:                                                    │
│  ┌────────────────────────────────────────────────┐         │
│  │ 1. DTS Preprocessing                            │         │
│  │    → build/zephyr/zephyr.dts (preprocessed)   │         │
│  │                                                 │         │
│  │ 2. Python Script: gen_model_description.py     │         │
│  │    → Parse zephyr.dts                          │         │
│  │    → Find all ZIL drivers (gpio-zil, adc-zil) │         │
│  │    → Extract base-variable-id & counts         │         │
│  │    → Generate modelDescription.xml (41 vars)   │         │
│  │                                                 │         │
│  │ 3. FMU Packaging                                │         │
│  │    → Copy pre-built ZephyrFMU.so               │         │
│  │    → Zip: modelDescription.xml + .so           │         │
│  │    → Output: build/ZephyrFMU.fmu               │         │
│  └────────────────────────────────────────────────┘         │
│                                                              │
│  Output: build/ZephyrFMU.fmu (ready to use!)               │
│          build/zephyr/zephyr.exe (Zephyr simulator)        │
└─────────────────────────────────────────────────────────────┘

┌─────────────────────────────────────────────────────────────┐
│  2. ZILFMU3 BUILD (separate, runs once)                     │
│                                                              │
│  Input:  src/fmu_cosim.c, src/zmq_client.cpp               │
│                                                              │
│  Process:                                                    │
│  ┌────────────────────────────────────────────────┐         │
│  │ 1. Compile FMI 3.0 wrapper                     │         │
│  │ 2. Link with ZeroMQ                             │         │
│  │ 3. Output: ZephyrFMU.so (architecture-specific)│         │
│  └────────────────────────────────────────────────┘         │
│                                                              │
│  Output: build/ZephyrFMU.so                                 │
│          (Does NOT depend on DTS - build once!)            │
└─────────────────────────────────────────────────────────────┘
```

## Build Steps

### One-Time Setup: Build ZephyrFMU.so

The `.so` file implements the FMI 3.0 interface and ZeroMQ communication. It's **architecture-specific but DTS-agnostic**:

```bash
cd ~/code/ZilFmu3
source .venv/bin/activate
cmake -B build -S .
cmake --build build

# Result: build/ZephyrFMU.so
# This file is used by Zephyr build (configured in CMakeLists.txt)
```

### Regular Workflow: Build Zephyr + Generate FMU

Every time you modify the DTS (add/change drivers), rebuild Zephyr:

```bash
cd ~/zephyrproject/zephyr
source ../.venv/bin/activate

# Build Zephyr for native_sim_zil board
west build -b native_sim_zil samples/basic/blinky \
  -- -DEXTRA_CONF_FILE=boards/native/native_sim_zil/zil_cosim.conf

# This automatically:
# 1. Preprocesses DTS → build/zephyr/zephyr.dts
# 2. Generates modelDescription.xml (41 variables from DTS)
# 3. Packages build/ZephyrFMU.fmu (modelDescription.xml + .so)
# 4. Builds build/zephyr/zephyr.exe (Zephyr simulator)
```

**Output:**
- `build/ZephyrFMU.fmu` - Complete FMU package (ready to use in FMI tools)
- `build/zephyr/zephyr.exe` - Zephyr simulator with ZeroMQ server

## Configuration

### Override ZephyrFMU.so Path

By default, Zephyr looks for `ZephyrFMU.so` at:
```
$HOME/code/ZilFmu3/build/ZephyrFMU.so
```

To override:
```bash
west build -b native_sim_zil samples/basic/blinky \
  -- -DEXTRA_CONF_FILE=... \
     -DFMU_SO_SOURCE=/path/to/ZephyrFMU.so
```

## Generated FMU Structure

```
ZephyrFMU.fmu (ZIP file)
├── modelDescription.xml          (Generated from DTS)
│   ├── Time: valueReference=0
│   ├── GPIO: 32 pins (valueRef 1000-1031)
│   └── ADC:  8 channels (valueRef 2000-2007)
│
└── binaries/
    └── x86_64-linux/
        └── ZephyrFMU.so          (Pre-built FMI 3.0 wrapper)
```

## Adding New Drivers

### Example: Adding PWM Driver

**1. Create Driver** (copy from template):
```bash
cp drivers/zil_driver_template.c drivers/pwm/pwm_zil.c
# Edit: Set DT_DRV_COMPAT = zephyr_pwm_zil
# Implement PWM-specific functions
```

**2. Update DTS**:
```dts
pwm0: pwm {
    compatible = "zephyr,pwm-zil";
    status = "okay";
    num-channels = <4>;
    base-variable-id = <3000>;  // PWM uses 3000-3003
};
```

**3. Update gen_model_description.py**:
```python
ZIL_DRIVERS = {
    # ... existing gpio, adc ...
    'zephyr,pwm-zil': {
        'type': 'UInt32',
        'causality': 'output',
        'variability': 'discrete',
        'unit': None,
        'count_property': 'num-channels',
        'name_format': '{node}_ch{idx}_duty',
        'description': 'PWM channel {idx} duty cycle'
    },
}
```

**4. Rebuild Zephyr**:
```bash
west build -b native_sim_zil samples/basic/blinky ...
```

**Result:**
- modelDescription.xml now has 45 variables (time + 32 GPIO + 8 ADC + 4 PWM)
- ZephyrFMU.fmu automatically updated
- **No changes to ZephyrFMU.so needed!**

## Variable ID Allocation

Organize by driver type to avoid conflicts:

| Range      | Driver Type | Current Usage          |
|------------|-------------|------------------------|
| 0          | Time        | Independent variable   |
| 1000-1999  | GPIO        | gpio0: 1000-1031 (32)  |
| 2000-2999  | ADC         | adc0: 2000-2007 (8)    |
| 3000-3999  | PWM         | Reserved               |
| 4000-4999  | I2C         | Reserved               |
| 5000-5999  | SPI         | Reserved               |
| 6000-6999  | UART        | Reserved               |

## Files

### Zephyr
- `boards/native/native_sim_zil/CMakeLists.txt` - Build integration
- `boards/native/native_sim_zil/gen_model_description.py` - DTS parser & XML generator
- `scripts/native_simulator/native/src/zil_variables.c` - Generic variable storage
- `scripts/native_simulator/native/src/include/zil_variables.h` - Public API
- `drivers/gpio/gpio_zil.c` - GPIO driver (self-registers variables)
- `drivers/adc/adc_zil.c` - ADC driver (self-registers variables)
- `drivers/zil_driver_template.c` - Template for new drivers

### ZilFmu3
- `src/fmu_cosim.c` - FMI 3.0 interface implementation
- `src/zmq_client.cpp` - ZeroMQ communication with Zephyr
- `CMakeLists.txt` - Builds ZephyrFMU.so

## Workflow Summary

```bash
# Once: Build FMI wrapper
cd ~/code/ZilFmu3 && cmake -B build && make

# Regular: Build Zephyr + Auto-generate FMU
cd ~/zephyrproject/zephyr
west build -b native_sim_zil samples/basic/blinky \
  -- -DEXTRA_CONF_FILE=boards/native/native_sim_zil/zil_cosim.conf

# Result: Complete FMU ready to use!
ls -lh build/ZephyrFMU.fmu
```

## Benefits

✅ **DTS-Driven**: modelDescription.xml auto-generated from hardware description  
✅ **Future-Proof**: Add new drivers without modifying FMU wrapper  
✅ **Single Build**: One command generates complete FMU  
✅ **Architecture-Agnostic**: .so built once, works with any DTS  
✅ **Type-Safe**: Variables mapped from DTS properties  
✅ **Scalable**: Supports up to 1024 variables  

## Troubleshooting

**Problem:** `ZephyrFMU.so not found`
```bash
# Check path
echo $HOME/code/ZilFmu3/build/ZephyrFMU.so

# Or override:
west build ... -- -DFMU_SO_SOURCE=/full/path/to/ZephyrFMU.so
```

**Problem:** `No ZIL drivers found in DTS`
- Check DTS has `compatible = "zephyr,gpio-zil"` or `"zephyr,adc-zil"`
- Check `base-variable-id` and count properties are present
- Verify DTS syntax with `west build --cmake-only`

**Problem:** Wrong variable count in FMU
- Rebuild Zephyr (DTS → modelDescription.xml)
- Check `build/modelDescription.xml` has correct variables
- Verify `build/ZephyrFMU.fmu` contains updated XML
