/*
 * Copyright (c) 2025 Zephyr-in-the-Loop (ZIL)
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * ZIL Timer Extension - FMU Co-Simulation Time Synchronization
 *
 * This extension provides synchronization hooks for FMU co-simulation.
 * It works alongside the standard native_sim timer model using weak function hooks.
 * 
 * When ZIL mode is enabled (--zil flag), time stepping is controlled by
 * external FMU via ZeroMQ DoStep messages.
 */

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <pthread.h>
#include <string.h>
#include "nsi_utils.h"
#include "nsi_cmdline.h"
#include "nsi_tracing.h"
#include "nsi_tasks.h"
#include "nsi_hws_models_if.h"
#include "nsi_timer_model.h"

#include "timer_model_zil.h"

/* ===== ZIL State ===== */

/* Synchronization primitives */
static pthread_mutex_t zil_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t zil_step_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t zil_init_ready = PTHREAD_COND_INITIALIZER;
static pthread_cond_t zil_step_completed = PTHREAD_COND_INITIALIZER;

/* Control flags */
static bool zil_fmu_connected = false;
static bool zil_initialized = false;
static bool zil_do_step_received = false;  /* Wait for first step */
static bool zil_step_execution_complete = false;  /* Set when event callback completes */
static bool zil_terminate_requested = false;
static bool zil_terminate_from_zephyr = false;
static bool zil_event_handling_needed = false;
static bool zil_early_return = false;

/* Time values (in seconds for FMU interface) */
static double zil_start_time = 0.0;
static double zil_stop_time = 0.0;
static bool zil_stop_time_defined = false;
static double zil_tolerance = 0.0;
static bool zil_tolerance_defined = false;
static double zil_current_time = 0.0;
static double zil_communication_step_size = 0.0;
static double zil_last_successful_time = 0.0;

/* Timer event for NSI scheduler */
static uint64_t zil_next_event_time = NSI_NEVER;

/* Statistics */
static uint64_t zil_step_count = 0;
static uint64_t zil_wait_count = 0;

/* ===== Public API (called by ZeroMQ handlers) ===== */

/**
 * ZIL timer event callback - called when step completes
 * 
 * This is registered with NSI_HW_EVENT and is called by the native simulator
 * when simulated time reaches zil_next_event_time (current_time + communication_step_size).
 * 
 * The callback blocks the main thread (waiting for the next DoStep from FMU),
 * which effectively synchronizes Zephyr's execution with the FMU master.
 * 
 * Flow:
 * 1. FMU calls DoStep(t, dt) via ZeroMQ -> sets zil_next_event_time = t + dt
 * 2. Main thread unblocks and executes until time t + dt
 * 3. Native simulator calls this callback at t + dt
 * 4. This callback blocks waiting for next DoStep
 * 5. Repeat from step 1
 */
static void zil_timer_event_callback(void)
{
	pthread_mutex_lock(&zil_mutex);
	
	nsi_print_trace("ZIL: Step completed at %.6fs\n", zil_current_time);
	
	/* Mark that we've reached the target time */
	zil_last_successful_time = zil_current_time + zil_communication_step_size;
	
	/* Signal that step execution is complete (ZMQ can send response now) */
	zil_step_execution_complete = true;
	pthread_cond_signal(&zil_step_completed);
	
	/* Schedule far future event (will be updated on next DoStep) */
	zil_next_event_time = NSI_NEVER;
	
	pthread_mutex_unlock(&zil_mutex);
	
	nsi_print_trace("ZIL: Waiting for next DoStep...\n");
	
	/* Wait for next DoStep from FMU - this blocks the main thread */
	zil_wait_for_fmu_step();
}

/* Register ZIL timer event with native simulator */
NSI_HW_EVENT(zil_next_event_time, zil_timer_event_callback, 900);

void zil_timer_initialize(double start_time, double stop_time, bool stop_time_defined,
			   double tolerance, bool tolerance_defined)
{
	pthread_mutex_lock(&zil_mutex);

	zil_start_time = start_time;
	zil_stop_time = stop_time;
	zil_stop_time_defined = stop_time_defined;
	zil_tolerance = tolerance;
	zil_tolerance_defined = tolerance_defined;
	zil_current_time = start_time;
	zil_communication_step_size = 0.0;
	zil_last_successful_time = start_time;

	zil_fmu_connected = true;
	zil_initialized = true;
	zil_terminate_requested = false;
	zil_terminate_from_zephyr = false;
	zil_event_handling_needed = false;
	zil_early_return = false;
	zil_step_count = 0;
	zil_wait_count = 0;
	
	/* Initialize timer event to 0 (will trigger the first event immediately) */
	zil_next_event_time = 0;
	zil_do_step_received = false;

	/* Wake up any threads waiting for initialization */
	pthread_cond_broadcast(&zil_init_ready);

	pthread_mutex_unlock(&zil_mutex);

	if (stop_time_defined) {
		nsi_print_trace("ZIL: Initialized (start=%.6f, stop=%.6f)\n",
				start_time, stop_time);
	} else {
		nsi_print_trace("ZIL: Initialized (start=%.6f)\n",
				start_time);
	}
}

bool zil_timer_do_step(double current_time, double communication_step_size)
{
	pthread_mutex_lock(&zil_mutex);

	zil_current_time = current_time;
	zil_communication_step_size = communication_step_size;
	zil_last_successful_time = current_time;
	zil_do_step_received = true;
	zil_step_execution_complete = false;  /* Reset completion flag */
	
	/* Calculate next event time (current_time + step_size) in microseconds */
	double next_time_sec = current_time + communication_step_size;
	zil_next_event_time = (uint64_t)(next_time_sec * 1e6);
	
	nsi_print_trace("ZIL: DoStep @%.6fs -> %.6fs (step #%llu, next_event=%llu us)\n",
			current_time, next_time_sec,
			(unsigned long long)zil_step_count,
			(unsigned long long)zil_next_event_time);
	zil_step_count++;

	/* Check stop condition */
	if (zil_stop_time_defined && next_time_sec >= zil_stop_time) {
		zil_terminate_requested = true;
		nsi_print_trace("ZIL: Stop time will be reached (%.6f >= %.6f)\n",
				next_time_sec, zil_stop_time);
	}
	
	/* Wake up the main thread waiting for DoStep */
	pthread_cond_broadcast(&zil_step_ready);

	pthread_mutex_unlock(&zil_mutex);

	/* Return whether simulation should continue */
	pthread_mutex_lock(&zil_mutex);
	bool result = !zil_terminate_requested;
	pthread_mutex_unlock(&zil_mutex);

	return result;
}

void zil_timer_terminate(double final_time)
{
	pthread_mutex_lock(&zil_mutex);

	zil_terminate_requested = true;
	zil_last_successful_time = final_time;
	zil_next_event_time = NSI_NEVER;

	/* Wake waiting threads */
	pthread_cond_broadcast(&zil_step_ready);
	pthread_cond_broadcast(&zil_init_ready);
	pthread_cond_broadcast(&zil_step_completed);

	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("ZIL: Terminated by FMU at %.6fs (%llu steps, %llu waits)\n",
			final_time,
			(unsigned long long)zil_step_count,
			(unsigned long long)zil_wait_count);		
}

void zil_timer_reset(void)
{
	pthread_mutex_lock(&zil_mutex);

	zil_current_time = 0;
	zil_communication_step_size = 0;
	zil_last_successful_time = 0;
	zil_fmu_connected = false;
	zil_initialized = false;
	zil_terminate_requested = false;
	zil_terminate_from_zephyr = false;
	zil_event_handling_needed = false;
	zil_early_return = false;
	zil_do_step_received = false;
	zil_step_execution_complete = false;
	zil_step_count = 0;
	zil_wait_count = 0;
	zil_next_event_time = NSI_NEVER;

	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("Reset complete\n");
}

void zil_timer_get_status(bool *terminate, bool *event_needed, bool *early_ret,
			   double *last_time)
{
	pthread_mutex_lock(&zil_mutex);

	if (terminate)
		*terminate = zil_terminate_from_zephyr;
	if (event_needed)
		*event_needed = zil_event_handling_needed;
	if (early_ret)
		*early_ret = zil_early_return;
	if (last_time)
		*last_time = zil_last_successful_time;

	pthread_mutex_unlock(&zil_mutex);
}

void zil_timer_set_event_detected(void)
{
	pthread_mutex_lock(&zil_mutex);
	zil_event_handling_needed = true;
	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("Event detected\n");
}

void zil_timer_request_early_return(double reached_time)
{
	pthread_mutex_lock(&zil_mutex);
	zil_early_return = true;
	zil_last_successful_time = reached_time;
	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("Early return at %.6fs\n", reached_time);
}

void zil_timer_wait_for_connection(void)
{
	pthread_mutex_lock(&zil_mutex);

	nsi_print_trace("ZIL: Waiting for FMU connection and initialization...\n");

	while (!zil_initialized && !zil_terminate_requested) {
		pthread_cond_wait(&zil_init_ready, &zil_mutex);
	}

	if (zil_terminate_requested) {
		pthread_mutex_unlock(&zil_mutex);
		nsi_print_trace("ZIL: Termination requested before initialization\n");
		return;
	}

	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("ZIL: FMU initialized, starting simulation\n");
}

void zil_timer_request_termination(void)
{
	pthread_mutex_lock(&zil_mutex);
	zil_terminate_from_zephyr = true;
	zil_terminate_requested = true;
	pthread_mutex_unlock(&zil_mutex);

	nsi_print_trace("ZIL: Zephyr application requested termination\n");
}

void zil_timer_wait_for_step_completion(void)
{
	pthread_mutex_lock(&zil_mutex);
	
	/* Wait until the event callback signals completion */
	while (!zil_step_execution_complete && !zil_terminate_requested) {
		pthread_cond_wait(&zil_step_completed, &zil_mutex);
	}
	
	pthread_mutex_unlock(&zil_mutex);
}

/* ===== Internal API (called by timer tick) ===== */

/**
 * Wait for FMU to initiate next step
 * This blocks Zephyr until the FMU calls DoStep RPC, then Zephyr executes
 */
void zil_wait_for_fmu_step(void)
{
	pthread_mutex_lock(&zil_mutex);

	/* Check if already terminated */
	if (zil_terminate_requested) {
		pthread_mutex_unlock(&zil_mutex);
		return;
	}

	/* Wait for DoStep call from FMU */
	while (!zil_do_step_received && !zil_terminate_requested) {
		zil_wait_count++;
		nsi_print_trace("Waiting for DoStep (wait #%llu)...\n",
			(unsigned long long)zil_wait_count);
		pthread_cond_wait(&zil_step_ready, &zil_mutex);
	}

	/* Reset flag for next step */
	zil_do_step_received = false;

	pthread_mutex_unlock(&zil_mutex);
}


bool zil_should_terminate(void)
{
	pthread_mutex_lock(&zil_mutex);
	bool terminate = zil_terminate_requested;
	pthread_mutex_unlock(&zil_mutex);
	return terminate;
}


static void zil_exit_handler(void)
{
	if (zil_initialized && !zil_terminate_requested) {
		nsi_print_trace("ZIL: Zephyr exiting, signaling FMU...\n");
		zil_timer_request_termination();
	}
}


NSI_TASK(zil_exit_handler, ON_EXIT_PRE, 50);

