/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * POSIX's semaphores (LLD-04.4 §4.4), for the threads of a team and in memory that teams share.
 * There are no named ones.
 */
#ifndef _SEMAPHORE_H
#define _SEMAPHORE_H

#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
#define __KAOS_NOEXCEPT noexcept
extern "C" {
#else
#define __KAOS_NOEXCEPT
#endif

typedef struct {
	uint32_t __count, __waiters, __magic, __reserved;
} sem_t;

#define SEM_VALUE_MAX 0x7fffffff

int sem_init(sem_t* sem, int shared, unsigned value) __KAOS_NOEXCEPT;
int sem_destroy(sem_t* sem) __KAOS_NOEXCEPT;
int sem_wait(sem_t* sem) __KAOS_NOEXCEPT;
int sem_trywait(sem_t* sem) __KAOS_NOEXCEPT;
int sem_timedwait(sem_t* sem, const struct timespec* until) __KAOS_NOEXCEPT;
int sem_clockwait(sem_t* sem, clockid_t clock, const struct timespec* until) __KAOS_NOEXCEPT;
int sem_post(sem_t* sem) __KAOS_NOEXCEPT;
int sem_getvalue(sem_t* sem, int* value) __KAOS_NOEXCEPT;

#ifdef __cplusplus
}
#endif
#undef __KAOS_NOEXCEPT

#endif /* _SEMAPHORE_H */
