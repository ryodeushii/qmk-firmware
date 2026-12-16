// Copyright 2026 NuPhy contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ch.h"

#include <errno.h>
#include <stdlib.h>
#include <time.h>

static pthread_mutex_t sys_lock = PTHREAD_MUTEX_INITIALIZER;

void chSysLock(void) {
    pthread_mutex_lock(&sys_lock);
}

void chSysUnlock(void) {
    pthread_mutex_unlock(&sys_lock);
}

void chBSemObjectInit(binary_semaphore_t *bsp, bool taken) {
    pthread_mutex_init(&bsp->mutex, NULL);
    pthread_cond_init(&bsp->cond, NULL);
    bsp->taken = taken;
}

msg_t chBSemWait(binary_semaphore_t *bsp) {
    return chBSemWaitTimeout(bsp, TIME_INFINITE);
}

msg_t chBSemWaitTimeout(binary_semaphore_t *bsp, sysinterval_t timeout) {
    struct timespec deadline;
    if (timeout != TIME_INFINITE) {
        clock_gettime(CLOCK_REALTIME, &deadline);
        deadline.tv_sec += timeout / 1000;
        deadline.tv_nsec += (long)(timeout % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }
    }

    msg_t msg = MSG_OK;
    pthread_mutex_lock(&bsp->mutex);
    while (bsp->taken && msg == MSG_OK) {
        if (timeout == TIME_INFINITE) {
            pthread_cond_wait(&bsp->cond, &bsp->mutex);
        } else if (timeout == TIME_IMMEDIATE || pthread_cond_timedwait(&bsp->cond, &bsp->mutex, &deadline) == ETIMEDOUT) {
            msg = bsp->taken ? MSG_TIMEOUT : MSG_OK;
            break;
        }
    }
    if (msg == MSG_OK) {
        bsp->taken = true;
    }
    pthread_mutex_unlock(&bsp->mutex);
    return msg;
}

void chBSemSignal(binary_semaphore_t *bsp) {
    pthread_mutex_lock(&bsp->mutex);
    bsp->taken = false;
    pthread_cond_signal(&bsp->cond);
    pthread_mutex_unlock(&bsp->mutex);
}

void chBSemSignalI(binary_semaphore_t *bsp) {
    chBSemSignal(bsp);
}

bool chBSemGetStateI(binary_semaphore_t *bsp) {
    pthread_mutex_lock(&bsp->mutex);
    const bool taken = bsp->taken;
    pthread_mutex_unlock(&bsp->mutex);
    return taken;
}

struct ch_thread {
    pthread_t handle;
    tfunc_t   pf;
    void     *arg;
};

static void *thread_start(void *thread) {
    struct ch_thread *tp = thread;
    tp->pf(tp->arg);
    return NULL;
}

thread_t *chThdCreateStatic(void *wsp, size_t size, tprio_t prio, tfunc_t pf, void *arg) {
    (void)wsp;
    (void)size;
    (void)prio;

    // Drivers create their threads once and never stop them.
    static struct ch_thread threads[4];
    static size_t           thread_count;
    if (thread_count == sizeof(threads) / sizeof(threads[0])) {
        abort();
    }

    struct ch_thread *tp = &threads[thread_count++];
    tp->pf               = pf;
    tp->arg              = arg;
    if (pthread_create(&tp->handle, NULL, thread_start, tp) != 0 || pthread_detach(tp->handle) != 0) {
        abort();
    }
    return tp;
}
