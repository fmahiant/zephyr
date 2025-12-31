/*
 * Copyright (c) 2025 Zephyr-in-the-Loop (ZIL)
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/**
 * NSI Task Registration for ZeroMQ Server
 *
 * This C file registers the ZeroMQ server start/stop functions as NSI tasks.
 */

#include "nsi_tasks.h"

// Functions defined in zmq_server_zil.c
extern void zil_zmq_server_start(void);
extern void zil_zmq_server_stop(void);

// Register NSI tasks
// Start server after command line parsing, before Zephyr boot
NSI_TASK(zil_zmq_server_start, PRE_BOOT_2, 100);

// Stop server on exit
NSI_TASK(zil_zmq_server_stop, ON_EXIT_PRE, 100);
