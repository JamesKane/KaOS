/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/*
 * The Kernel Kit (HLD-11 §4.1), in libroot. BeOS's calls, with the names and constants of Haiku's
 * OS.h; team_id and thread_id are koids, of 64 bits. Areas, images and what is known of other teams
 * are not here yet (build-order P2.libroot).
 */
#ifndef _OS_H
#define _OS_H

#include <SupportDefs.h>
#include <pthread.h>
#include <sys/uio.h>

#ifdef __cplusplus
extern "C" {
#endif

#define B_OS_NAME_LENGTH 32
#define B_PAGE_SIZE 4096
#define B_INFINITE_TIMEOUT INT64_MAX

/* Without one of the first three a timeout is ignored. */
enum {
	B_TIMEOUT = 0x8,
	B_RELATIVE_TIMEOUT = 0x8,
	B_ABSOLUTE_TIMEOUT = 0x10,
	B_TIMEOUT_REAL_TIME_BASE = 0x40, /* with B_ABSOLUTE_TIMEOUT */
	B_ABSOLUTE_REAL_TIME_TIMEOUT = 0x50
};

typedef int32 port_id;
typedef int32 sem_id;
typedef int64 team_id;
typedef int64 thread_id;

/* ---- Benaphores (LLD-04.4 §4.1): one atomic instruction each while nobody waits ---- */

typedef uint32 benaphore; /* all zero is free */
#define BENAPHORE_INITIALIZER 0

void benaphore_init(benaphore* lock);
void benaphore_lock(benaphore* lock);
status_t benaphore_lock_etc(benaphore* lock, uint32 flags, bigtime_t timeout);
void benaphore_unlock(benaphore* lock);

/* ---- Semaphores ---- */

enum {
	B_CAN_INTERRUPT = 0x01,
	B_DO_NOT_RESCHEDULE = 0x02,
	/* release_sem_etc() only */
	B_RELEASE_ALL = 0x08,
	B_RELEASE_IF_WAITING_ONLY = 0x10
};

typedef struct sem_info {
	sem_id sem;
	team_id team;
	char name[B_OS_NAME_LENGTH];
	int32 count;
	thread_id latest_holder;
} sem_info;

sem_id create_sem(int32 count, const char* name);
status_t delete_sem(sem_id id);
status_t acquire_sem(sem_id id);
status_t acquire_sem_etc(sem_id id, int32 count, uint32 flags, bigtime_t timeout);
status_t release_sem(sem_id id);
status_t release_sem_etc(sem_id id, int32 count, uint32 flags);
status_t switch_sem(sem_id released, sem_id id);
status_t switch_sem_etc(sem_id released, sem_id id, int32 count, uint32 flags, bigtime_t timeout);
status_t get_sem_count(sem_id id, int32* count);
status_t set_sem_owner(sem_id id, team_id team);
status_t _get_sem_info(sem_id id, sem_info* info, size_t size);
status_t _get_next_sem_info(team_id team, int32* cookie, sem_info* info, size_t size);
#define get_sem_info(sem, info) _get_sem_info((sem), (info), sizeof(*(info)))
#define get_next_sem_info(team, cookie, info)                                                      \
	_get_next_sem_info((team), (cookie), (info), sizeof(*(info)))

/* One page, whose handle another team can be given (LLD-04.4 §4.4). It keeps no order. */
sem_id create_shared_sem(int32 count, const char* name, uint64* memory);
sem_id open_shared_sem(uint64 memory);

/* ---- Ports ---- */

typedef struct port_info {
	port_id port;
	team_id team;
	char name[B_OS_NAME_LENGTH];
	int32 capacity;
	int32 queue_count;
	int32 total_count; /* read so far */
} port_info;

port_id create_port(int32 capacity, const char* name);
port_id find_port(const char* name);
ssize_t read_port(port_id id, int32* code, void* buffer, size_t size);
ssize_t read_port_etc(port_id id, int32* code, void* buffer, size_t size, uint32 flags,
                      bigtime_t timeout);
status_t write_port(port_id id, int32 code, const void* buffer, size_t size);
status_t write_port_etc(port_id id, int32 code, const void* buffer, size_t size, uint32 flags,
                        bigtime_t timeout);
status_t writev_port_etc(port_id id, int32 code, const struct iovec* parts, size_t count,
                         uint32 flags, bigtime_t timeout);
ssize_t port_buffer_size(port_id id);
ssize_t port_buffer_size_etc(port_id id, uint32 flags, bigtime_t timeout);
ssize_t port_count(port_id id);
status_t close_port(port_id id);
status_t delete_port(port_id id);
status_t set_port_owner(port_id id, team_id team);
status_t _get_port_info(port_id id, port_info* info, size_t size);
status_t _get_next_port_info(team_id team, int32* cookie, port_info* info, size_t size);
#define get_port_info(port, info) _get_port_info((port), (info), sizeof(*(info)))
#define get_next_port_info(team, cookie, info)                                                     \
	_get_next_port_info((team), (cookie), (info), sizeof(*(info)))

/* A port of another team, and this team's for others; both with libbe (LLD-04.4 §4.6). */
port_id port_for_handle(uint64 badge);
status_t get_port_handle(port_id id, uint64* badge);

/* ---- Threads ---- */

typedef enum {
	B_THREAD_RUNNING = 1,
	B_THREAD_READY,
	B_THREAD_RECEIVING,
	B_THREAD_ASLEEP,
	B_THREAD_SUSPENDED,
	B_THREAD_WAITING
} thread_state;

typedef struct {
	thread_id thread;
	team_id team;
	char name[B_OS_NAME_LENGTH];
	thread_state state;
	int32 priority;
	sem_id sem;
	bigtime_t user_time; /* all of its time */
	bigtime_t kernel_time;
	void* stack_base;
	void* stack_end;
} thread_info;

#define B_CURRENT_TEAM 0

#define B_LOWEST_ACTIVE_PRIORITY 1
#define B_LOW_PRIORITY 5
#define B_NORMAL_PRIORITY 10
#define B_DISPLAY_PRIORITY 15
#define B_URGENT_DISPLAY_PRIORITY 20
#define B_REAL_TIME_DISPLAY_PRIORITY 100
#define B_URGENT_PRIORITY 110
#define B_REAL_TIME_PRIORITY 120
#define B_FIRST_REAL_TIME_PRIORITY B_REAL_TIME_DISPLAY_PRIORITY

typedef status_t (*thread_func)(void*);

thread_id spawn_thread(thread_func function, const char* name, int32 priority, void* data);
status_t resume_thread(thread_id id);
/* It stops wherever it is, but never in a lock of the system library. A lock of the program's own
   stays taken; and two threads that suspend each other both stay so. */
status_t suspend_thread(thread_id id);
status_t kill_thread(thread_id id);
status_t rename_thread(thread_id id, const char* name);
status_t set_thread_priority(thread_id id, int32 priority); /* the old one, or an error */
void exit_thread(status_t status) __attribute__((noreturn));
status_t wait_for_thread(thread_id id, status_t* status);
status_t wait_for_thread_etc(thread_id id, uint32 flags, bigtime_t timeout, status_t* status);
status_t on_exit_thread(void (*callback)(void*), void* data);
thread_id find_thread(const char* name); /* null: the caller */
status_t _get_thread_info(thread_id id, thread_info* info, size_t size);
#define get_thread_info(id, info) _get_thread_info((id), (info), sizeof(*(info)))
thread_id get_pthread_thread_id(pthread_t thread);

status_t send_data(thread_id id, int32 code, const void* buffer, size_t size);
int32 receive_data(thread_id* sender, void* buffer, size_t size);
bool has_data(thread_id id);

/* ---- Time ---- */

#define B_SYSTEM_TIMEBASE 0

bigtime_t system_time(void); /* since the start of the machine */
nanotime_t system_time_nsecs(void);
unsigned long real_time_clock(void); /* since 1970 */
bigtime_t real_time_clock_usecs(void);
status_t snooze(bigtime_t amount);
status_t snooze_etc(bigtime_t amount, int time_base, uint32 flags);
status_t snooze_until(bigtime_t time, int time_base);

#ifdef __cplusplus
}
#endif

#endif /* _OS_H */
