/*
 * Copyright (c) 2025 Zephyr-in-the-Loop (ZIL)
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef BOARDS_NATIVE_NATIVE_SIM_ZIL_TIMER_MODEL_ZIL_H
#define BOARDS_NATIVE_NATIVE_SIM_ZIL_TIMER_MODEL_ZIL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file timer_model_zil.h
 * @brief ZIL Timer Model API for FMU Co-Simulation
 *
 * This API is called by the ZeroMQ server handlers to synchronize
 * Zephyr's simulation time with an external FMU.
 */

/**
 * @brief Initialize ZIL timer with FMU parameters
 *
 * Called by ZeroMQ Initialize handler when FMU enters initialization mode.
 * Sets up simulation parameters and initial time.
 *
 * @param start_time Simulation start time in seconds
 * @param stop_time Simulation stop time in seconds (if defined)
 * @param stop_time_defined True if stop_time is defined
 * @param tolerance Integration tolerance (if defined)
 * @param tolerance_defined True if tolerance is defined
 */
void zil_timer_initialize(double start_time, double stop_time, bool stop_time_defined,
			   double tolerance, bool tolerance_defined);

/**
 * @brief Execute step in Zephyr from FMU
 *
 * Called by ZeroMQ DoStep handler when FMU initiates a time step.
 * This schedules a timer event at current_time + communication_step_size and 
 * allows the simulated time to advance. The main thread will block at the event
 * callback waiting for the next DoStep call.
 *
 * In FMI co-simulation, the master (Modelica/Simulink) calls fmi3DoStep()
 * which triggers this function via ZeroMQ. Zephyr executes the step until
 * current_time + communication_step_size is reached, then blocks.
 *
 * @param current_time Current communication point in seconds
 * @param communication_step_size Step size in seconds
 * @return True if simulation should continue, false if stop time reached
 */
bool zil_timer_do_step(double current_time, double communication_step_size);

/**
 * @brief Terminate ZIL simulation
 *
 * Called by gRPC Terminate handler when FMU terminates.
 * Signals Zephyr to stop simulation and cleanup.
 *
 * @param final_time Final simulation time in seconds
 */
void zil_timer_terminate(double final_time);

/**
 * @brief Reset ZIL simulation state
 *
 * Called by gRPC Reset handler when FMU is reset.
 * Returns timer to initial state, ready for new Initialize call.
 */
void zil_timer_reset(void);

/**
 * @brief Get current ZIL status
 *
 * Returns current simulation status flags. Used by ZMQ DoStep
 * response to inform FMU of Zephyr's state.
 *
 * @param terminate Output: true if Zephyr requests termination
 * @param event_needed Output: true if event handling needed (zero-crossing, etc.)
 * @param early_ret Output: true if step incomplete (solver issue)
 * @param last_time Output: last successful time reached
 */
void zil_timer_get_status(bool *terminate, bool *event_needed, bool *early_ret,
			   double *last_time);

/**
 * @brief Signal event detection
 *
 * Called by Zephyr code when a zero-crossing or discrete event is detected.
 * The next DoStep response will set event_handling_needed flag,
 * causing FMU to enter event mode.
 */
void zil_timer_set_event_detected(void);

/**
 * @brief Request early return from step
 *
 * Called by Zephyr if internal solver cannot reach target time.
 * The next DoStep response will set early_return flag.
 *
 * @param reached_time Actual time reached before failure (seconds)
 */
void zil_timer_request_early_return(double reached_time);

/**
 * @brief Wait for step execution to complete
 *
 * Blocks the ZMQ handler thread until the main simulation thread
 * reaches the target time and zil_timer_event_callback completes.
 * This ensures DoStepResponse is sent only after the step finishes.
 */
void zil_timer_wait_for_step_completion(void);

/**
 * @brief Wait for FMU step completion
 *
 * Internal function called by timer tick handler when ZIL mode is enabled.
 * Blocks until FMU calls DoStep RPC.
 */
void zil_wait_for_fmu_step(void);

/**
 * @brief Wait for FMU connection and initialization
 *
 * Called during Zephyr boot when ZIL mode is enabled.
 * Blocks until FMU connects and calls Initialize RPC.
 * This ensures Zephyr doesn't start executing until FMU is ready.
 */
void zil_timer_wait_for_connection(void);

/**
 * @brief Request termination from Zephyr side
 *
 * Called when Zephyr application exits or encounters fatal error.
 * Signals FMU that termination is requested by Zephyr.
 * FMU will receive this in next DoStep response.
 */
void zil_timer_request_termination(void);



/**
 * @brief Check if simulation should terminate
 *
 * @return true if termination requested
 */
bool zil_should_terminate(void);

#ifdef __cplusplus
}
#endif

#endif /* BOARDS_NATIVE_NATIVE_SIM_ZIL_TIMER_MODEL_ZIL_H */
