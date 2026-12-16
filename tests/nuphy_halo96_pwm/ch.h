// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

// Host stand-in for the ChibiOS calls the NuPhy LED drivers make. Binary
// semaphores and threads are real (POSIX), so a driver's handoff between the
// main loop and its flush thread runs as on the target.
#pragma once

#include <pthread.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef int32_t  msg_t;
typedef uint32_t sysinterval_t;
typedef uint32_t tprio_t;
typedef void (*tfunc_t)(void *arg);
typedef struct ch_thread thread_t;

#define MSG_OK 0
#define MSG_TIMEOUT -1
#define MSG_RESET -2

// One tick per millisecond.
#define TIME_IMMEDIATE ((sysinterval_t)0)
#define TIME_INFINITE ((sysinterval_t)-1)
#define TIME_MS2I(ms) ((sysinterval_t)(ms))
#define TIME_US2I(us) ((sysinterval_t)(((us) + 999) / 1000))

#define NORMALPRIO 128

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t  cond;
    bool            taken;
} binary_semaphore_t;

#define _BSEMAPHORE_DATA(name, taken) {PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, (taken)}
#define BSEMAPHORE_DECL(name, taken) binary_semaphore_t name = _BSEMAPHORE_DATA(name, taken)

#define THD_WORKING_AREA(name, size) uint8_t name[(size)]
#define THD_FUNCTION(name, arg) void name(void *arg)

void chSysLock(void);
void chSysUnlock(void);

void  chBSemObjectInit(binary_semaphore_t *bsp, bool taken);
msg_t chBSemWait(binary_semaphore_t *bsp);
msg_t chBSemWaitTimeout(binary_semaphore_t *bsp, sysinterval_t timeout);
void  chBSemSignal(binary_semaphore_t *bsp);
// The I-class calls lock the semaphore themselves, so they work inside and
// outside chSysLock().
void chBSemSignalI(binary_semaphore_t *bsp);
bool chBSemGetStateI(binary_semaphore_t *bsp);

// Starts a detached thread running pf(arg). The working area, its size and the
// priority are ignored.
thread_t *chThdCreateStatic(void *wsp, size_t size, tprio_t prio, tfunc_t pf, void *arg);
