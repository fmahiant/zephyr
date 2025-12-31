# Zephyr ZeroMQ RPC Server Implementation Guide

This document provides guidance for the ZeroMQ RPC server implementation in Zephyr native_sim_zil board for FMU co-simulation.

## Architecture

The ZIL board uses **ZeroMQ REQ-REP pattern** with **Protocol Buffers C** for serialization:

- **Transport**: ZeroMQ (supports both 32-bit and 64-bit)
- **Serialization**: Protocol Buffers C (protobuf-c)
- **Port**: tcp://*:50051
- **Pattern**: REQ-REP (synchronous request-response)

## Quick Start

### 1. Proto Definition
The proto file is located at:
```bash
boards/native/native_sim_zil/zephyr_interface.proto
```

Generated C files (do not edit manually):
- `zephyr_interface.pb-c.c`
- `zephyr_interface.pb-c.h`

### 2. Server Requirements

The ZeroMQ server implements all 7 RPC methods:

| RPC | Called When | Purpose | Must Return |
|-----|-------------|---------|-------------|
| `Ping` | FMU initialization | Connection test | Empty response |
| `Initialize` | `fmi3EnterInitializationMode` | Receive simulation parameters | Success flag |
| `SetVariables` | `fmi3SetXXX` (any type) | Update variable values | Success flag |
| `GetVariables` | `fmi3GetXXX` (any type) | Retrieve current values | Variables array |
| `StepComplete` | `fmi3DoStep` | Notification of step completion | **Control flags** (see below) |
| `Terminate` | `fmi3Terminate` | Simulation ended | Success flag |
| `Reset` | `fmi3Reset` | Reset to initial state | Success flag |

### StepComplete Response Flags

The `StepCompleteResponse` allows Zephyr to control simulation flow:

| Flag | Effect | Use Case |
|------|--------|----------|
| `terminate_simulation` | FMU tells master to stop | Error detected, stop condition met |
| `event_handling_needed` | FMU enters event mode | Zero-crossing, discrete state change |
| `early_return` | Step incomplete, time < target | Solver convergence issue, adaptive stepping |
| `last_successful_time` | Actual time reached | Used with `early_return` |

## Implementation Details

### Lifecycle Management

**Initialize Handler:**
```c
// Store simulation parameters for time-aware execution
void handle_initialize(const uint8_t *data, size_t len) {
    Zephyr__Iface__InitializeRequest *req = 
        zephyr__iface__initialize_request__unpack(NULL, len, data);
    
    // Initialize ZIL timer with parameters
    double start = req->start_time;
    double stop = req->stop_time;
    bool has_stop = (stop > 0.0);
    
    zil_timer_initialize(start, stop, has_stop, 0.0, false);
    
    // Prepare response
    Zephyr__Iface__InitializeResponse response = 
        ZEPHYR__IFACE__INITIALIZE_RESPONSE__INIT;
    response.success = true;
    
    // Pack and send response
    size_t resp_len = zephyr__iface__initialize_response__get_packed_size(&response);
    uint8_t *buffer = malloc(resp_len);
    zephyr__iface__initialize_response__pack(&response, buffer);
    send_response(REQ_INITIALIZE, buffer, resp_len);
    
    free(buffer);
    zephyr__iface__initialize_request__free_unpacked(req, NULL);
}
```

**StepComplete Handler:**
```c
// Use current_time for synchronization
// Return flags to control FMU behavior
static void handle_step_complete(const uint8_t *data, size_t len) {
    Zephyr__Iface__StepCompleteRequest *req = 
        zephyr__iface__step_complete_request__unpack(NULL, len, data);
    
    double current_time = req->current_time;
    
    // Signal timer that FMU step is complete
    // This releases the Zephyr simulation to advance
    bool continue_sim = zil_timer_step_complete(current_time);
    
    // Prepare response
    Zephyr__Iface__StepCompleteResponse response = 
        ZEPHYR__IFACE__STEP_COMPLETE_RESPONSE__INIT;
    
    // Check for termination conditions
    response.terminate_simulation = !continue_sim;
    response.event_handling_needed = false;
    response.early_return = false;
    
    // Pack and send response
    size_t resp_len = zephyr__iface__step_complete_response__get_packed_size(&response);
    uint8_t *buffer = malloc(resp_len);
    zephyr__iface__step_complete_response__pack(&response, buffer);
    send_response(REQ_STEP_COMPLETE, buffer, resp_len);
    
    free(buffer);
    zephyr__iface__step_complete_request__free_unpacked(req, NULL);
}
```

**Terminate Handler:**
```c
// Cleanup and save final state
void handle_terminate(TerminateRequest* req) {
    double final_time = req->final_time;
    
    // Log final simulation time
    // Save results/statistics
    // Free simulation resources (keep connection alive)
}
```

**Reset Handler:**
```c
// Return to initial state without disconnecting
void handle_reset(ResetRequest* req) {
    // Clear all variable values to defaults
    // Reset simulation time to 0
    // Clear event queues
    // Keep ZeroMQ RPC server running
    // Ready for new Initialize call
}
```

### Variable Storage

**CRITICAL:** Zephyr must maintain the authoritative state for all variables.

```c
// Example variable storage structure
typedef struct {
    int32_t variable_id;
    enum { TYPE_REAL, TYPE_INT, TYPE_BOOL } type;
    union {
        double real_value;
        int32_t int_value;
        bool bool_value;
    } value;
} Variable;

// Hash map or array indexed by variable_id (= FMI valueReference)
Variable variables[MAX_VARIABLES];
```

**SetVariables Handler:**
```c
void handle_set_variables(SetVariablesRequest* req) {
    for (int i = 0; i < req->variables_count; i++) {
        VariableData* var = &req->variables[i];
        int32_t id = var->variable_id;
        
        // Store value based on oneof type
        switch (var->value_case) {
            case REAL_VALUE:
                variables[id].type = TYPE_REAL;
                variables[id].value.real_value = var->real_value;
                break;
            case INT_VALUE:
                variables[id].type = TYPE_INT;
                variables[id].value.int_value = var->int_value;
                break;
            case BOOL_VALUE:
                variables[id].type = TYPE_BOOL;
                variables[id].value.bool_value = var->bool_value;
                break;
        }
        
        // Trigger hardware updates if needed
        update_hardware(id, &variables[id]);
    }
}
```

**GetVariables Handler:**
```c
void handle_get_variables(GetVariablesRequest* req, GetVariablesResponse* resp) {
    resp->variables_count = req->variable_ids_count;
    
    for (int i = 0; i < req->variable_ids_count; i++) {
        int32_t id = req->variable_ids[i];
        VariableData* var = &resp->variables[i];
        
        var->variable_id = id;
        
        // Return current value from Zephyr state
        switch (variables[id].type) {
            case TYPE_REAL:
                var->value_case = REAL_VALUE;
                var->real_value = variables[id].value.real_value;
                break;
            case TYPE_INT:
                var->value_case = INT_VALUE;
                var->int_value = variables[id].value.int_value;
                break;
            case TYPE_BOOL:
                var->value_case = BOOL_VALUE;
                var->bool_value = variables[id].value.bool_value;
                break;
        }
    }
}
```

## Type Mapping

| FMI Type | Proto Field | C Type | Notes |
|----------|-------------|--------|-------|
| Float64 | real_value | double | IEEE 754 double precision |
| Int32 | int_value | int32_t | Signed 32-bit |
| UInt32 | int_value | uint32_t | Cast to int32_t in proto |
| Int16 | int_value | int16_t | Cast to int32_t in proto |
| UInt16 | int_value | uint16_t | Cast to int32_t in proto |
| Int8 | int_value | int8_t | Cast to int32_t in proto |
| UInt8 | int_value | uint8_t | Cast to int32_t in proto |
| Boolean | bool_value | bool | true/false |

**Important:** All integer types use `int_value` field in proto. Zephyr must cast appropriately.

## Server Configuration

### Default Settings
```c
#define GRPC_SERVER_PORT 50051
#define GRPC_SERVER_HOST "0.0.0.0"  // Listen on all interfaces
```

### Command Line Override (Recommended)
```bash
./zephyr.exe --zmq-port 50051
```

## Testing Connection

### Start Zephyr ZIL Server
```bash
# Build for 32-bit (default)
west build -b native_sim_zil samples/hello_world

# Or 64-bit
west build -b native_sim_zil/native/64 samples/hello_world

# Run the executable
./build/zephyr/zephyr.exe
```

Server will listen on `tcp://*:50051`

### Test with Python ZeroMQ Client
```python
import zmq
import zephyr_interface_pb2 as pb

context = zmq.Context()
socket = context.socket(zmq.REQ)
socket.connect("tcp://localhost:50051")

# Create Ping request
msg = bytes([0, 0, 0, 0, 0])  # type=0, payload_size=0
socket.send(msg)

response = socket.recv()
print(f"Ping successful: {len(response)} bytes")
```

## Common Implementation Patterns

### Pattern 1: Hardware-in-the-Loop
```c
void handle_set_variables(SetVariablesRequest* req) {
    // Update Zephyr state
    store_variables(req);
    
    // Immediately write to hardware
    update_gpio_pins(req);
    update_pwm_outputs(req);
}

void handle_get_variables(GetVariablesRequest* req, GetVariablesResponse* resp) {
    // Read from hardware sensors
    read_adc_inputs();
    read_gpio_inputs();
    
    // Return fresh hardware values
    return_variables(req, resp);
}
```

### Pattern 2: Pure Software Simulation
```c
void handle_step_complete(StepCompleteRequest* req) {
    double dt = req->current_time - last_time;
    last_time = req->current_time;
    
    // Run Zephyr simulation for one step
    simulate_model(dt);
    
    // Variables updated by simulation
    // Ready for next GetVariables call
}
```

### Pattern 3: Event-Driven
```c
void handle_set_variables(SetVariablesRequest* req) {
    store_variables(req);
    
    // Queue events for Zephyr event loop
    for (each variable) {
        if (value_changed(var)) {
            post_event(VAR_CHANGE_EVENT, var->variable_id);
        }
    }
}
```

### Pattern 4: Safety Monitoring with Termination
```c
// Global safety limits
#define MAX_TEMPERATURE 125.0   // °C
#define MAX_CURRENT 10.0        // A
#define MAX_VOLTAGE 50.0        // V

void handle_step_complete(StepCompleteRequest* req, StepCompleteResponse* resp) {
    double current_time = req->current_time;
    
    // Advance simulation
    simulate_step(current_time);
    
    // Check safety conditions
    if (variables[TEMP_ID].value.real_value > MAX_TEMPERATURE) {
        resp->terminate_simulation = true;
        resp->last_successful_time = current_time;
        log_error("Temperature exceeded limit: %.1f°C", 
                  variables[TEMP_ID].value.real_value);
        trigger_emergency_shutdown();
        return;
    }
    
    if (variables[CURRENT_ID].value.real_value > MAX_CURRENT) {
        resp->terminate_simulation = true;
        resp->last_successful_time = current_time;
        log_error("Current exceeded limit: %.1fA", 
                  variables[CURRENT_ID].value.real_value);
        trigger_emergency_shutdown();
        return;
    }
    
    // Check for events (zero-crossings, discrete changes)
    if (detect_zero_crossing() || discrete_state_changed()) {
        resp->event_handling_needed = true;
        log_info("Event detected at t=%.4f", current_time);
    }
    
    // Normal completion
    resp->terminate_simulation = false;
    resp->early_return = false;
    resp->last_successful_time = current_time;
}
```

### Pattern 5: Adaptive Time Stepping
```c
void handle_step_complete(StepCompleteRequest* req, StepCompleteResponse* resp) {
    double target_time = req->current_time + expected_step_size;
    double actual_time = req->current_time;
    
    // Try to advance with internal solver
    bool success = advance_solver(&actual_time, target_time, tolerance);
    
    if (!success || actual_time < target_time) {
        // Solver couldn't reach target time (stiff problem, discontinuity)
        resp->early_return = true;
        resp->last_successful_time = actual_time;
        log_warning("Early return: reached t=%.6f, target was %.6f", 
                    actual_time, target_time);
        return;
    }
    
    // Success - reached target time
    resp->early_return = false;
    resp->terminate_simulation = false;
    resp->last_successful_time = target_time;
}
```

## Error Handling

```c
// Return ZeroMQ RPC error status for critical failures
if (!variable_exists(id)) {
    return zmq_status_not_found("Variable not found");
}

if (type_mismatch(id, type)) {
    return zmq_status_invalid_argument("Type mismatch");
}

// Connection errors handled by ZeroMQ RPC framework
// FMU will detect failed calls and log errors
```

## Performance Considerations

- **Batch Operations**: FMU batches multiple variables in single RPC
- **Network Overhead**: Each fmi3Get/Set is a network roundtrip
- **Caching**: Not done by FMU, Zephyr can cache hardware reads
- **Concurrency**: One FMU instance = one ZeroMQ RPC connection

## Debugging

### Enable ZeroMQ Tracing
The server uses NSI tracing - output visible when running:
```bash
./build/zephyr/zephyr.exe -zil
# Output:
# ZIL ZMQ: Server listening on tcp://*:50051
# ZIL ZMQ: Ping received
# ZIL ZMQ: Initialize received
```

### Monitor RPC Calls
```bash
# Server logs each RPC automatically via nsi_print_trace
# Example output:
# ZIL ZMQ: SetVariables received (5 variables)
# ZIL ZMQ: StepComplete at t=0.001000
```

### Test Individual RPCs
Use Python with ZeroMQ and protobuf:
```python
import zmq
import struct
from zephyr_interface_pb2 import *

socket.send(struct.pack('BI', 0, 0))  # Ping
response = socket.recv()
zmqurl -plaintext -d '{"message": "test"}' \
    localhost:50051 zephyr.iface.ZephyrService/Ping
```

## Example Minimal Server

See `examples/zephyr_server_minimal.c` (to be provided) for a complete working example.

## Next Steps

1. Generate ZeroMQ RPC server code from `zephyr_interface.proto`
2. Implement 7 RPC handlers
3. Integrate with Zephyr native_sim build
4. Test with FMU using FMPy or similar tool
5. Add hardware-specific variable mappings

## Support

- Proto definition: `proto/zephyr_interface.proto`
- FMU source: `src/fmu_cosim.c`, `src/zmq_client.cpp`
- ZeroMQ RPC documentation: https://zmq.io/docs/languages/cpp/
