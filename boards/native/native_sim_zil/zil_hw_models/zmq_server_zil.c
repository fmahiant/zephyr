/*
 * Copyright (c) 2024 Zephyr Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * ZeroMQ RPC Server for Zephyr-in-the-Loop (ZIL) Co-Simulation
 * 
 * This implements an RPC server using ZeroMQ REQ-REP pattern with
 * handcrafted binary protocol (no Protocol Buffers), supporting both 32-bit and 64-bit.
 */

#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <zmq.h>

/* Save original zmq_socket function */
static void *(*zmq_socket_func)(void *, int) = zmq_socket;

#include "timer_model_zil.h"
#include "nsi_tracing.h"
#include "nsi_main.h"

/* ZeroMQ context and socket */
static void *zmq_context = NULL;
static void *zmq_rep_socket = NULL;
static pthread_t server_thread;
static volatile bool server_running = false;

/* Connection state */
static volatile bool ping_received = false;
static volatile bool initialized = false;

/* ========================================================================
 * Handcrafted Binary Protocol Definition
 * ======================================================================== */

/* Message types */
typedef enum {
    MSG_PING_REQUEST = 0,
    MSG_PING_RESPONSE = 1,
    MSG_INITIALIZE_REQUEST = 2,
    MSG_INITIALIZE_RESPONSE = 3,
    MSG_SET_VARIABLES_REQUEST = 4,
    MSG_SET_VARIABLES_RESPONSE = 5,
    MSG_GET_VARIABLES_REQUEST = 6,
    MSG_GET_VARIABLES_RESPONSE = 7,
    MSG_DO_STEP_REQUEST = 8,
    MSG_DO_STEP_RESPONSE = 9,
    MSG_TERMINATE_REQUEST = 10,
    MSG_TERMINATE_RESPONSE = 11,
    MSG_RESET_REQUEST = 12,
    MSG_RESET_RESPONSE = 13
} MessageType;

/* Variable value types */
typedef enum {
    VAR_TYPE_FLOAT64 = 0,
    VAR_TYPE_INT32 = 1,
    VAR_TYPE_BOOL = 2,
    VAR_TYPE_UINT32 = 3
} VariableType;

/* Message header (fixed 5 bytes) */
typedef struct __attribute__((packed)) {
    uint8_t type;           // MessageType
    uint32_t payload_size;  // Size of payload in bytes (little-endian)
} MessageHeader;

/* PING */
typedef struct __attribute__((packed)) {
    uint8_t alive;  // 0 or 1
} PingResponse;

/* INITIALIZE */
typedef struct __attribute__((packed)) {
    double start_time;
    double stop_time;
    uint8_t stop_time_defined;
    double tolerance;
    uint8_t tolerance_defined;
} InitializeRequest;

typedef struct __attribute__((packed)) {
    uint8_t success;
    uint32_t error_message_length;
    // char error_message[error_message_length]; // if length > 0
} InitializeResponse;

/* SET_VARIABLES / GET_VARIABLES */
typedef struct __attribute__((packed)) {
    uint32_t count;  // Number of variables
} SetVariablesRequest;

typedef struct __attribute__((packed)) {
    uint8_t success;
} SetVariablesResponse;

typedef struct __attribute__((packed)) {
    int32_t variable_id;
    uint8_t type;  // VariableType
    // Followed by value bytes based on type
} VariableDataHeader;

typedef struct __attribute__((packed)) {
    uint32_t count;  // Number of variable IDs requested
    // Followed by: int32_t variable_ids[count];
} GetVariablesRequest;

typedef struct __attribute__((packed)) {
    uint32_t count;  // Number of variables returned
    // Followed by variable data
} GetVariablesResponse;

/* DO_STEP */
typedef struct __attribute__((packed)) {
    double current_time;
    double communication_step_size;
} DoStepRequest;

typedef struct __attribute__((packed)) {
    uint8_t terminate_simulation;
    uint8_t event_handling_needed;
    uint8_t early_return;
    double last_successful_time;
} DoStepResponse;

/* TERMINATE */
typedef struct __attribute__((packed)) {
    double final_time;
} TerminateRequest;

typedef struct __attribute__((packed)) {
    uint8_t success;
} TerminateResponse;

/* RESET */
typedef struct __attribute__((packed)) {
    uint8_t success;
} ResetResponse;

/* Helper to get variable value size */
static inline size_t get_variable_value_size(VariableType type) {
    switch (type) {
        case VAR_TYPE_FLOAT64: return 8;
        case VAR_TYPE_INT32: return 4;
        case VAR_TYPE_UINT32: return 4;
        case VAR_TYPE_BOOL: return 1;
        default: return 0;
    }
}

/* Variable type enum (must match zil_variables.c) */
typedef enum {
	ZIL_VAR_TYPE_NONE = 0,
	ZIL_VAR_TYPE_FLOAT64,
	ZIL_VAR_TYPE_INT32,
	ZIL_VAR_TYPE_BOOL,
	ZIL_VAR_TYPE_UINT32,
} zil_var_type_enum;

/* Variable storage interface */
extern void zil_variables_init(void);
extern int zil_set_variable_float64(uint32_t variable_id, double value);
extern int zil_set_variable_bool(uint32_t variable_id, bool value);
extern int zil_set_variable_int32(uint32_t variable_id, int32_t value);
extern int zil_set_variable_uint32(uint32_t variable_id, uint32_t value);
extern int zil_get_variable_float64(uint32_t variable_id, double *value);
extern int zil_get_variable_bool(uint32_t variable_id, bool *value);
extern int zil_get_variable_int32(uint32_t variable_id, int32_t *value);
extern int zil_get_variable_type(uint32_t variable_id, zil_var_type_enum *type);

/* Forward declarations */
static void handle_ping(void);
static void handle_initialize(const uint8_t *data, size_t len);
static void handle_set_variables(const uint8_t *data, size_t len);
static void handle_get_variables(const uint8_t *data, size_t len);
static void handle_do_step(const uint8_t *data, size_t len);
static void handle_terminate(const uint8_t *data, size_t len);
static void handle_reset(void);
static void zil_zmq_wait_for_initialization(void);

/* Send response helper */
static void send_response(MessageType type, const void *payload, size_t payload_size)
{
    size_t total_size = sizeof(MessageHeader) + payload_size;
    uint8_t *buffer = (uint8_t *)malloc(total_size);
    if (!buffer) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to allocate response message\n");
        return;
    }

    /* Write header */
    MessageHeader *header = (MessageHeader *)buffer;
    header->type = type;
    header->payload_size = payload_size;

    /* Write payload */
    if (payload_size > 0 && payload) {
        memcpy(buffer + sizeof(MessageHeader), payload, payload_size);
    }

    zmq_send(zmq_rep_socket, buffer, total_size, 0);
    free(buffer);
}

/* RPC Handlers */

static void handle_ping(void)
{
    PingResponse response;
    response.alive = 1;
    
    send_response(MSG_PING_RESPONSE, &response, sizeof(response));
    
    ping_received = true;
    nsi_print_trace("ZIL ZMQ: Ping received\n");
}

static void handle_initialize(const uint8_t *data, size_t len)
{
    if (len < sizeof(InitializeRequest)) {
        nsi_print_warning("ZIL ZMQ: Invalid InitializeRequest size\n");
        return;
    }

    const InitializeRequest *req = (const InitializeRequest *)data;
    
    /* Initialize ZIL timer with parameters */
    bool has_stop = (req->stop_time_defined != 0);
    bool has_tolerance = (req->tolerance_defined != 0);
    zil_timer_initialize(req->start_time, req->stop_time, has_stop, 
                        req->tolerance, has_tolerance);

    InitializeResponse response;
    response.success = 1;
    response.error_message_length = 0;
    
    send_response(MSG_INITIALIZE_RESPONSE, &response, sizeof(response));
    
    initialized = true;
    nsi_print_trace("ZIL ZMQ: Initialized (start=%.6f, stop=%.6f, stop_defined=%d)\n", 
                    req->start_time, req->stop_time, has_stop);
}

static void handle_set_variables(const uint8_t *data, size_t len)
{
    if (len < sizeof(SetVariablesRequest)) {
        nsi_print_warning("ZIL ZMQ: Invalid SetVariablesRequest size\n");
        return;
    }

    const SetVariablesRequest *req = (const SetVariablesRequest *)data;
    uint32_t count = req->count;    

    /* Parse variable data */
    const uint8_t *ptr = data + sizeof(SetVariablesRequest);
    const uint8_t *end = data + len;
    
    for (uint32_t i = 0; i < count; i++) {
        if (ptr + sizeof(VariableDataHeader) > end) {
            nsi_print_warning("ZIL ZMQ: SetVariables data truncated\n");
            break;
        }
        
        const VariableDataHeader *var_header = (const VariableDataHeader *)ptr;
        ptr += sizeof(VariableDataHeader);
        
        int32_t var_id = var_header->variable_id;
        VariableType type = var_header->type;
        size_t value_size = get_variable_value_size(type);
        
        if (ptr + value_size > end) {
            nsi_print_warning("ZIL ZMQ: SetVariables value truncated\n");
            break;
        }
        
        switch (type) {
        case VAR_TYPE_FLOAT64: {
            double value;
            memcpy(&value, ptr, sizeof(double));
            zil_set_variable_float64(var_id, value);
            //nsi_print_trace("  var[%d] = %.6f (float64)\n", var_id, value);
            break;
        }
        case VAR_TYPE_INT32: {
            int32_t value;
            memcpy(&value, ptr, sizeof(int32_t));
            zil_set_variable_int32(var_id, value);
            //nsi_print_trace("  var[%d] = %d (int32)\n", var_id, value);
            break;
        }
        case VAR_TYPE_UINT32: {
            uint32_t value;
            memcpy(&value, ptr, sizeof(uint32_t));
            zil_set_variable_uint32(var_id, value);
            //nsi_print_trace("  var[%d] = %u (uint32)\n", var_id, value);
            break;
        }
        case VAR_TYPE_BOOL: {
            uint8_t value = *ptr;
            zil_set_variable_bool(var_id, value != 0);
            //nsi_print_trace("  var[%d] = %s (bool)\n", var_id, value ? "true" : "false");
            break;
        }
        default:
            nsi_print_warning("ZIL ZMQ: Unknown variable type %d for var[%d]\n", type, var_id);
            break;
        }
        
        ptr += value_size;
    }

    SetVariablesResponse response;
    response.success = 1;
    
    send_response(MSG_SET_VARIABLES_RESPONSE, &response, sizeof(response));
}

static void handle_get_variables(const uint8_t *data, size_t len)
{
    if (len < sizeof(GetVariablesRequest)) {
        nsi_print_warning("ZIL ZMQ: Invalid GetVariablesRequest size\n");
        return;
    }

    const GetVariablesRequest *req = (const GetVariablesRequest *)data;
    uint32_t count = req->count;
    
    /* Check if we have all the variable IDs */
    if (len < sizeof(GetVariablesRequest) + count * sizeof(int32_t)) {
        nsi_print_warning("ZIL ZMQ: GetVariablesRequest data truncated\n");
        return;
    }
    
    const int32_t *variable_ids = (const int32_t *)(data + sizeof(GetVariablesRequest));

    /* Calculate response buffer size (worst case: all float64) */
    size_t max_response_size = sizeof(GetVariablesResponse) + 
                               count * (sizeof(VariableDataHeader) + sizeof(double));
    uint8_t *response_buffer = malloc(max_response_size);
    if (!response_buffer) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to allocate response buffer\n");
        return;
    }
    
    /* Build response */
    GetVariablesResponse *response = (GetVariablesResponse *)response_buffer;
    response->count = count;
    
    uint8_t *ptr = response_buffer + sizeof(GetVariablesResponse);
    
    for (uint32_t i = 0; i < count; i++) {
        int32_t var_id = variable_ids[i];
        
        VariableDataHeader *var_header = (VariableDataHeader *)ptr;
        var_header->variable_id = var_id;
        ptr += sizeof(VariableDataHeader);        
        /* Get the variable type directly */
        zil_var_type_enum var_type = ZIL_VAR_TYPE_NONE;
        if (zil_get_variable_type(var_id, &var_type) != 0) {
            /* Variable not found, default to 0.0 float64 */
            var_header->type = VAR_TYPE_FLOAT64;
            double default_val = 0.0;
            memcpy(ptr, &default_val, sizeof(double));
            ptr += sizeof(double);
            //nsi_print_trace("  var[%d] = 0.0 (not found, default)\n", var_id);
            continue;
        }
        
        /* Read value using correct type */
        switch (var_type) {
        case ZIL_VAR_TYPE_FLOAT64: {
            double float_val = 0.0;
            zil_get_variable_float64(var_id, &float_val);
            var_header->type = VAR_TYPE_FLOAT64;
            memcpy(ptr, &float_val, sizeof(double));
            ptr += sizeof(double);
            //nsi_print_trace("  var[%d] = %.6f (float64)\n", var_id, float_val);
            break;
        }
        case ZIL_VAR_TYPE_BOOL: {
            bool bool_val = false;
            zil_get_variable_bool(var_id, &bool_val);
            var_header->type = VAR_TYPE_BOOL;
            *ptr = bool_val ? 1 : 0;
            ptr += 1;
            //nsi_print_trace("  var[%d] = %s (bool)\n", var_id, bool_val ? "true" : "false");
            break;
        }
        case ZIL_VAR_TYPE_INT32: {
            int32_t int_val = 0;
            zil_get_variable_int32(var_id, &int_val);
            var_header->type = VAR_TYPE_INT32;
            memcpy(ptr, &int_val, sizeof(int32_t));
            ptr += sizeof(int32_t);
            //nsi_print_trace("  var[%d] = %d (int32)\n", var_id, int_val);
            break;
        }
        case ZIL_VAR_TYPE_UINT32: {
            uint32_t uint_val = 0;
            /* Note: we don't have zil_get_variable_uint32 yet, so treat as int32 */
            int32_t int_val = 0;
            zil_get_variable_int32(var_id, &int_val);
            uint_val = (uint32_t)int_val;
            var_header->type = VAR_TYPE_UINT32;
            memcpy(ptr, &uint_val, sizeof(uint32_t));
            ptr += sizeof(uint32_t);
            //nsi_print_trace("  var[%d] = %u (uint32)\n", var_id, uint_val);
            break;
        }
        default:
            /* Unknown type, default to 0.0 float64 */
            var_header->type = VAR_TYPE_FLOAT64;
            double default_val = 0.0;
            memcpy(ptr, &default_val, sizeof(double));
            ptr += sizeof(double);
            //nsi_print_trace("  var[%d] = 0.0 (unknown type %d, default)\n", var_id, var_type);
            break;
        }
    }
    
    size_t actual_response_size = ptr - response_buffer;
    send_response(MSG_GET_VARIABLES_RESPONSE, response_buffer, actual_response_size);
    
    free(response_buffer);
}

static void handle_do_step(const uint8_t *data, size_t len)
{
    if (len < sizeof(DoStepRequest)) {
        nsi_print_warning("ZIL ZMQ: Invalid DoStepRequest size\n");
        return;
    }

    const DoStepRequest *req = (const DoStepRequest *)data;
    double current_time = req->current_time;
    double communication_step_size = req->communication_step_size;
    
    /* Initiate step in Zephyr (non-blocking) */
    bool continue_sim = zil_timer_do_step(current_time, communication_step_size);

    /* Wait for step execution to complete (blocks until event callback finishes) */
    zil_timer_wait_for_step_completion();

    /* Get status from Zephyr (including Zephyr-initiated termination) */
    bool terminate_from_zephyr = false;
    bool event_needed = false;
    bool early_ret = false;
    double last_time = 0.0;
    
    zil_timer_get_status(&terminate_from_zephyr, &event_needed, &early_ret, &last_time);

    DoStepResponse response;
    response.terminate_simulation = (!continue_sim || terminate_from_zephyr) ? 1 : 0;
    response.event_handling_needed = event_needed ? 1 : 0;
    response.early_return = early_ret ? 1 : 0;
    response.last_successful_time = last_time;
    
    send_response(MSG_DO_STEP_RESPONSE, &response, sizeof(response));
    
    if (terminate_from_zephyr) {
        nsi_print_trace("ZIL ZMQ: Zephyr requested termination at %.6fs\n", last_time);
    }
}

static void handle_terminate(const uint8_t *data, size_t len)
{
    double final_time = 0.0;
    
    if (len >= sizeof(TerminateRequest)) {
        const TerminateRequest *req = (const TerminateRequest *)data;
        final_time = req->final_time;
    }

    /* Signal ZIL timer to terminate */
    zil_timer_terminate(final_time);

    TerminateResponse response;
    response.success = 1;
    
    send_response(MSG_TERMINATE_RESPONSE, &response, sizeof(response));
    
    nsi_print_trace("ZIL ZMQ: Terminate received at %.6fs\n", final_time);

    /* Stop the server thread gracefully before calling nsi_exit */
    server_running = false;
    
    /* Small delay to allow thread to exit gracefully */
    struct timespec ts = {.tv_sec = 0, .tv_nsec = 10000000}; /* 10ms */
    nanosleep(&ts, NULL);
    
    /* Cleanly exit the native simulator */
    nsi_exit(0);
}

static void handle_reset(void)
{
    /* Reset ZIL state */
    zil_timer_reset();

    ResetResponse response;
    response.success = 1;
    
    send_response(MSG_RESET_RESPONSE, &response, sizeof(response));
    
    nsi_print_trace("ZIL ZMQ: Reset received\n");
}

/* Server thread function */
static void *zmq_server_thread(void *arg)
{
    (void)arg;

    nsi_print_trace("ZIL ZMQ: Server thread started\n");

    while (server_running) {
        /* Receive message (ZMQ will allocate buffer) */
        zmq_msg_t zmq_msg;
        zmq_msg_init(&zmq_msg);
        
        int size = zmq_msg_recv(&zmq_msg, zmq_rep_socket, ZMQ_DONTWAIT);
        
        if (size < 0) {
            zmq_msg_close(&zmq_msg);
            if (zmq_errno() == EAGAIN) {
                struct timespec ts = {.tv_sec = 0, .tv_nsec = 1000000}; /* 1ms */
                nanosleep(&ts, NULL);
                continue;
            }
            nsi_print_warning("ZIL ZMQ: Receive error: %s\n", zmq_strerror(zmq_errno()));
            continue;
        }

        if (size < (int)sizeof(MessageHeader)) {
            zmq_msg_close(&zmq_msg);
            nsi_print_warning("ZIL ZMQ: Message too small (%d bytes)\n", size);
            continue;
        }

        /* Parse message header */
        const MessageHeader *header = (const MessageHeader *)zmq_msg_data(&zmq_msg);
        MessageType msg_type = header->type;
        uint32_t payload_size = header->payload_size;
        
        /* Validate message size */
        if (size < (int)(sizeof(MessageHeader) + payload_size)) {
            zmq_msg_close(&zmq_msg);
            nsi_print_warning("ZIL ZMQ: Message size mismatch (expected %u, got %d)\n",
                            (unsigned)(sizeof(MessageHeader) + payload_size), size);
            continue;
        }
        
        /* Get payload pointer */
        const uint8_t *payload = (const uint8_t *)zmq_msg_data(&zmq_msg) + sizeof(MessageHeader);

        /* Start timing and log message arrival */
        struct timespec start_time, end_time;
        clock_gettime(CLOCK_MONOTONIC, &start_time);
        
        static struct timespec last_msg_time = {0, 0};
        if (last_msg_time.tv_sec != 0) {
            double gap_ms = (start_time.tv_sec - last_msg_time.tv_sec) * 1000.0 +
                           (start_time.tv_nsec - last_msg_time.tv_nsec) / 1000000.0;
            if (gap_ms > 100.0) {  // Only log gaps > 100ms
                nsi_print_trace("ZIL ZMQ: Gap since last message: %.1f ms\n", gap_ms);
            }
        }
        last_msg_time = start_time;

        /* Dispatch based on type */
        switch (msg_type) {
            case MSG_PING_REQUEST:
                handle_ping();
                break;
            case MSG_INITIALIZE_REQUEST:
                handle_initialize(payload, payload_size);
                break;
            case MSG_SET_VARIABLES_REQUEST:
                handle_set_variables(payload, payload_size);
                break;
            case MSG_GET_VARIABLES_REQUEST:
                handle_get_variables(payload, payload_size);
                break;
            case MSG_DO_STEP_REQUEST:
                handle_do_step(payload, payload_size);
                break;
            case MSG_TERMINATE_REQUEST:
                handle_terminate(payload, payload_size);
                break;
            case MSG_RESET_REQUEST:
                handle_reset();
                break;
            default:
                nsi_print_warning("ZIL ZMQ: Unknown request type: %d\n", msg_type);
                break;
        }

        /* End timing and print */
        clock_gettime(CLOCK_MONOTONIC, &end_time);
        double elapsed_ms = (end_time.tv_sec - start_time.tv_sec) * 1000.0 +
                           (end_time.tv_nsec - start_time.tv_nsec) / 1000000.0;
        
        const char *msg_name = "UNKNOWN";
        switch (msg_type) {
            case MSG_PING_REQUEST: msg_name = "PING"; break;
            case MSG_INITIALIZE_REQUEST: msg_name = "INITIALIZE"; break;
            case MSG_SET_VARIABLES_REQUEST: msg_name = "SET_VARIABLES"; break;
            case MSG_GET_VARIABLES_REQUEST: msg_name = "GET_VARIABLES"; break;
            case MSG_DO_STEP_REQUEST: msg_name = "DO_STEP"; break;
            case MSG_TERMINATE_REQUEST: msg_name = "TERMINATE"; break;
            case MSG_RESET_REQUEST: msg_name = "RESET"; break;
        }
        if (elapsed_ms > 10.0) {
            nsi_print_warning("ZIL ZMQ: %s handled in %.3f ms (slow)\n", msg_name, elapsed_ms);
        }

        zmq_msg_close(&zmq_msg);
    }

    nsi_print_trace("ZIL ZMQ: Server thread exiting\n");
    return NULL;
}

/* Wait for FMU connection - blocks until ping and initialize received */
static void zil_zmq_wait_for_initialization(void)
{
    nsi_print_trace("ZIL ZMQ: Waiting for FMU connection...\n");
    
    /* Process messages synchronously until initialized */
    while (!initialized) {
        /* Receive message (blocking) */
        zmq_msg_t zmq_msg;
        zmq_msg_init(&zmq_msg);
        
        int size = zmq_msg_recv(&zmq_msg, zmq_rep_socket, 0); /* Blocking */
        
        if (size < 0) {
            zmq_msg_close(&zmq_msg);
            nsi_print_error_and_exit("ZIL ZMQ: Failed to receive initial message: %s\n",
                                     zmq_strerror(zmq_errno()));
            return;
        }

        if (size < (int)sizeof(MessageHeader)) {
            zmq_msg_close(&zmq_msg);
            nsi_print_warning("ZIL ZMQ: Message too small (%d bytes), ignoring\n", size);
            continue;
        }

        /* Parse message header */
        const MessageHeader *header = (const MessageHeader *)zmq_msg_data(&zmq_msg);
        MessageType msg_type = header->type;
        uint32_t payload_size = header->payload_size;
        
        /* Validate message size */
        if (size < (int)(sizeof(MessageHeader) + payload_size)) {
            zmq_msg_close(&zmq_msg);
            nsi_print_warning("ZIL ZMQ: Message size mismatch, ignoring\n");
            continue;
        }
        const uint8_t *payload = (const uint8_t *)zmq_msg_data(&zmq_msg) + sizeof(MessageHeader);
        /* Only handle ping during connection phase */
        switch (msg_type) {
            case MSG_PING_REQUEST:
                handle_ping();
                break;
            case MSG_INITIALIZE_REQUEST:
                handle_initialize(payload, payload_size);
                break;
            case MSG_SET_VARIABLES_REQUEST:
                handle_set_variables(payload, payload_size);
                break;
            case MSG_GET_VARIABLES_REQUEST:
                handle_get_variables(payload, payload_size);
                break;            
            default:
                nsi_print_warning("ZIL ZMQ: Unexpected message type %d during connection, ignoring\n",
                                msg_type);
                /* Send generic error response */
                uint8_t error_response = 0;
                send_response(msg_type + 1, &error_response, sizeof(error_response));
                break;
        }
        zmq_msg_close(&zmq_msg);
    }
    
    nsi_print_trace("ZIL ZMQ: FMU connected\n");
}

/* Public API */

void zil_zmq_server_start(void)
{
    if (server_running) {
        nsi_print_warning("ZIL ZMQ: Server already running\n");
        return;
    }

    // Initialize variable storage
    zil_variables_init();

    // Create ZeroMQ context
    zmq_context = zmq_ctx_new();
    if (!zmq_context) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to create context\n");
        return;
    }

    // Create REP socket
    zmq_rep_socket = zmq_socket_func(zmq_context, ZMQ_REP);
    if (!zmq_rep_socket) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to create socket\n");
        zmq_ctx_destroy(zmq_context);
        return;
    }

    // Bind to port
    const char *endpoint = "tcp://*:50051";
    if (zmq_bind(zmq_rep_socket, endpoint) != 0) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to bind to %s: %s\n", 
                                 endpoint, zmq_strerror(zmq_errno()));
        zmq_close(zmq_rep_socket);
        zmq_ctx_destroy(zmq_context);
        return;
    }

    nsi_print_trace("ZIL ZMQ: Server listening on %s\n", endpoint);

    // Wait for FMU to connect and initialize
    zil_zmq_wait_for_initialization();

    // Start server thread for ongoing communication
    server_running = true;
    if (pthread_create(&server_thread, NULL, zmq_server_thread, NULL) != 0) {
        nsi_print_error_and_exit("ZIL ZMQ: Failed to create server thread\n");
        server_running = false;
        zmq_close(zmq_rep_socket);
        zmq_ctx_destroy(zmq_context);
        return;
    }
}

void zil_zmq_server_stop(void)
{
    if (!server_running) {
        return;
    }

    nsi_print_trace("ZIL ZMQ: Stopping server...\n");

    server_running = false;
    pthread_join(server_thread, NULL);
    
    // Reset connection state
    ping_received = false;
    initialized = false;

    if (zmq_rep_socket) {
        zmq_close(zmq_rep_socket);
        zmq_rep_socket = NULL;
    }

    if (zmq_context) {
        zmq_ctx_destroy(zmq_context);
        zmq_context = NULL;
    }

    nsi_print_trace("ZIL ZMQ: Server stopped\n");
}
