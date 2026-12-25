// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Benaphores, semaphores and sem_t (LLD-04.4 §4.1, §4.3, §4.4).
#include "../signal/interrupt.hpp"
#include "../sync/semaphore.hpp"
#include "kit.hpp"

#include <errno.h>
#include <kaos/abi/rights.h>
#include <semaphore.h>
#include <time.h>

namespace kaos::root {

namespace {

using sync::Sys;
using Count = sync::SharedCount<Sys>;

constexpr uint32_t kSemMagic = 0x4D45'534B; // "KSEM"

struct Sem {
	static constexpr Use kUse = kUsesSem;
	static sync::Table<Sys, Sem> table;
	static void free(Sem* s);

	sync::Semaphore<Sys> local;
	sem_t* shared = nullptr; // or this one, in a page that another team may have
	kaos_handle_t memory = 0;
	int64_t last_acquirer = 0;
	char name[B_OS_NAME_LENGTH] = {};
};
constinit sync::Table<Sys, Sem> Sem::table;

void Sem::free(Sem* s)
{
	if (s == nullptr) {
		return;
	}
	if (s->shared != nullptr) {
		(void)kaos_syscall(KAOS_SYS_VM_UNMAP, uint64_t(own_domain()),
		                   reinterpret_cast<uint64_t>(s->shared), 1, 0, 0, 0);
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, s->memory, 0, 0, 0, 0, 0);
	}
	::free(s);
}

Sem* make(const char* name)
{
	auto* const s = static_cast<Sem*>(calloc(1, sizeof(Sem)));
	if (s != nullptr) {
		copy_name(s->name, name);
	}
	return s;
}

sem_id enlist(Sem* s)
{
	const sem_id id = Sem::table.add(s, [] {
		using Chunk = sync::Table<Sys, Sem>::Chunk;
		auto* const c = static_cast<Chunk*>(calloc(1, sizeof(Chunk)));
		return c;
	});
	if (id == 0) {
		Sem::free(s);
		return B_NO_MORE_SEMS;
	}
	return id;
}

// Maps the page into this team; the handle is the semaphore's then.
sem_id enlist_shared(kaos_handle_t memory, const char* name, const int32* count)
{
	const kaos_sysret at = kaos_syscall(KAOS_SYS_VM_MAP, uint64_t(own_domain()), memory, 0, 1, 0,
	                                    uint32_t{KAOS_PROT_READ} | KAOS_PROT_WRITE);
	Sem* const s = at.status == KAOS_OK ? make(name) : nullptr;
	if (s == nullptr) {
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, memory, 0, 0, 0, 0, 0);
		return at.status == KAOS_OK ? B_NO_MEMORY : from_status(at.status);
	}
	s->shared = reinterpret_cast<sem_t*>(at.r1);
	s->memory = memory;
	if (count != nullptr) {
		(void)sem_init(s->shared, 1, unsigned(*count));
	} else if (s->shared->__magic != kSemMagic) {
		Sem::free(s);
		return B_BAD_VALUE;
	}
	return enlist(s);
}

bool wait_shared(sem_t& s, uint64_t deadline, Interrupt& how)
{
	how.begin_shared(&s.__count);
	const bool got = Count::wait(&s.__count, &s.__waiters, deadline, how);
	how.end();
	return got;
}

status_t acquire(Sem& s, int32 count, uint32 flags, bigtime_t timeout)
{
	const uint64_t deadline = deadline_of(flags, timeout);
	Interrupt how((flags & B_CAN_INTERRUPT) != 0 ? Interrupt::By::Handler : Interrupt::By::Nothing);
	sync::Answer a = sync::Answer::ok;
	if (s.shared != nullptr) {
		if (count != 1) {
			return count < 1 ? B_BAD_VALUE : B_UNSUPPORTED;
		}
		if (!wait_shared(*s.shared, deadline, how)) {
			a = deadline == sync::kPoll ? sync::Answer::would_block
			    : how.over()            ? sync::Answer::interrupted
			                            : sync::Answer::timed_out;
		}
	} else {
		a = s.local.acquire(count, deadline, how);
	}
	if (a == sync::Answer::ok) {
		__atomic_store_n(&s.last_acquirer, this_note().koid, __ATOMIC_RELAXED);
	}
	return to_status(a, B_BAD_SEM_ID);
}

int32 count_of(const Sem& s)
{
	return s.shared != nullptr ? int32(Sys::load32(&s.shared->__count, sync::Order::relaxed))
	                           : s.local.count();
}

void tell(const Sem& s, sem_id id, sem_info* info)
{
	info->sem = id;
	info->team = team_koid();
	memcpy(info->name, s.name, sizeof info->name);
	info->count = count_of(s);
	info->latest_holder = __atomic_load_n(&s.last_acquirer, __ATOMIC_RELAXED);
}

int posix_wait(sem_t* s, uint64_t deadline)
{
	if (s->__magic != kSemMagic) {
		errno = EINVAL;
		return -1;
	}
	Interrupt how(Interrupt::By::FirmHandler);
	if (!wait_shared(*s, deadline, how)) {
		errno = deadline == sync::kPoll ? EAGAIN : how.over() ? EINTR : ETIMEDOUT;
		return -1;
	}
	return 0;
}

} // namespace

void leave_sem(int32_t id)
{
	Sem::free(Sem::table.leave(id));
}

} // namespace kaos::root

using namespace kaos::root;

extern "C" {

void benaphore_init(benaphore* lock)
{
	__atomic_store_n(lock, 0, __ATOMIC_RELAXED);
}
void benaphore_lock(benaphore* lock)
{
	(void)sync::Benaphore<Sys>::lock(lock);
}
status_t benaphore_lock_etc(benaphore* lock, uint32 flags, bigtime_t timeout)
{
	if (sync::Benaphore<Sys>::try_lock(lock)) {
		return B_OK; // before the clock is read
	}
	const uint64_t deadline = deadline_of(flags, timeout);
	return sync::Benaphore<Sys>::lock(lock, deadline) ? B_OK
	       : deadline == sync::kPoll                  ? B_WOULD_BLOCK
	                                                  : B_TIMED_OUT;
}
void benaphore_unlock(benaphore* lock)
{
	sync::Benaphore<Sys>::unlock(lock);
}

sem_id create_sem(int32 count, const char* name)
{
	if (count < 0) {
		return B_BAD_VALUE;
	}
	Sem* const s = make(name);
	if (s == nullptr) {
		return B_NO_MEMORY;
	}
	s->local.init(count);
	return enlist(s);
}

status_t delete_sem(sem_id id)
{
	const InUse<Sem> s(id);
	if (!s || !Sem::table.remove(id)) {
		return B_BAD_SEM_ID;
	}
	s->local.close();
	return B_OK;
}

status_t acquire_sem(sem_id id)
{
	return acquire_sem_etc(id, 1, 0, 0);
}

status_t acquire_sem_etc(sem_id id, int32 count, uint32 flags, bigtime_t timeout)
{
	const InUse<Sem> s(id);
	return s ? acquire(*s.operator->(), count, flags, timeout) : B_BAD_SEM_ID;
}

status_t release_sem(sem_id id)
{
	return release_sem_etc(id, 1, 0);
}

status_t release_sem_etc(sem_id id, int32 count, uint32 flags)
{
	const InUse<Sem> s(id);
	if (!s) {
		return B_BAD_SEM_ID;
	}
	const bool all = (flags & B_RELEASE_ALL) != 0;
	if (s->shared == nullptr) {
		return to_status(s->local.release(count, all, (flags & B_RELEASE_IF_WAITING_ONLY) != 0),
		                 B_BAD_SEM_ID);
	}
	if (count < 1 || all || (flags & B_RELEASE_IF_WAITING_ONLY) != 0) {
		return count < 1 ? B_BAD_VALUE : B_UNSUPPORTED;
	}
	for (int32 i = 0; i < count; i++) {
		if (!Count::post(&s->shared->__count, &s->shared->__waiters)) {
			return B_BAD_VALUE;
		}
	}
	return B_OK;
}

status_t switch_sem(sem_id released, sem_id id)
{
	return switch_sem_etc(released, id, 1, 0, 0);
}

status_t switch_sem_etc(sem_id released, sem_id id, int32 count, uint32 flags, bigtime_t timeout)
{
	const status_t r = release_sem(released);
	return r == B_OK ? acquire_sem_etc(id, count, flags, timeout) : r;
}

status_t get_sem_count(sem_id id, int32* count)
{
	const InUse<Sem> s(id);
	if (!s || count == nullptr) {
		return !s ? B_BAD_SEM_ID : B_BAD_VALUE;
	}
	*count = count_of(*s.operator->());
	return B_OK;
}

status_t set_sem_owner(sem_id id, team_id team)
{
	const InUse<Sem> s(id);
	return !s ? B_BAD_SEM_ID : team == B_CURRENT_TEAM || team == team_koid() ? B_OK : B_NOT_ALLOWED;
}

status_t _get_sem_info(sem_id id, sem_info* info, size_t size)
{
	const InUse<Sem> s(id);
	if (!s || info == nullptr || size != sizeof *info) {
		return !s ? B_BAD_SEM_ID : B_BAD_VALUE;
	}
	tell(*s.operator->(), id, info);
	return B_OK;
}

status_t _get_next_sem_info(team_id team, int32* cookie, sem_info* info, size_t size)
{
	if (cookie == nullptr || info == nullptr || size != sizeof *info || *cookie < 0) {
		return B_BAD_VALUE;
	}
	if (team != B_CURRENT_TEAM && team != team_koid()) {
		return B_NOT_ALLOWED;
	}
	for (int32_t id = 0; (id = Sem::table.at(uint32_t(*cookie))) >= 0;) {
		++*cookie;
		if (id > 0 && _get_sem_info(id, info, size) == B_OK) {
			return B_OK;
		}
	}
	return B_BAD_VALUE;
}

sem_id create_shared_sem(int32 count, const char* name, uint64* memory)
{
	if (count < 0 || memory == nullptr) {
		return B_BAD_VALUE;
	}
	const kaos_sysret m = kaos_syscall(KAOS_SYS_MEM_CREATE, 1, 0, 0, 0, 0, 0);
	if (m.status != KAOS_OK) {
		return from_status(m.status);
	}
	const kaos_sysret copy = kaos_syscall(KAOS_SYS_CAP_COPY, m.r1,
	                                      KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT |
	                                          KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE,
	                                      0, 0, 0, 0);
	if (copy.status != KAOS_OK) {
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, m.r1, 0, 0, 0, 0, 0);
		return from_status(copy.status);
	}
	const sem_id id = enlist_shared(m.r1, name, &count);
	if (id > 0) {
		*memory = copy.r1;
	} else {
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, copy.r1, 0, 0, 0, 0, 0);
	}
	return id;
}

sem_id open_shared_sem(uint64 memory)
{
	return enlist_shared(memory, "shared", nullptr);
}

// ---- <semaphore.h> ------------------------------------------------------------------------------

int sem_init(sem_t* s, int, unsigned count) noexcept
{
	if (count > INT32_MAX) {
		errno = EINVAL;
		return -1;
	}
	s->__count = count;
	s->__waiters = 0;
	s->__reserved = 0;
	__atomic_store_n(&s->__magic, kSemMagic, __ATOMIC_RELEASE);
	return 0;
}
int sem_destroy(sem_t* s) noexcept
{
	s->__magic = 0;
	return 0;
}
int sem_wait(sem_t* s) noexcept
{
	return posix_wait(s, sync::kNoLimit);
}
int sem_trywait(sem_t* s) noexcept
{
	return posix_wait(s, sync::kPoll);
}
int sem_clockwait(sem_t* s, clockid_t clock, const struct timespec* until) noexcept
{
	if (posix_wait(s, sync::kPoll) == 0) {
		return 0; // POSIX: then the time is not even looked at
	}
	if (errno != EAGAIN || until->tv_nsec < 0 || until->tv_nsec >= 1'000'000'000 ||
	    (clock != CLOCK_REALTIME && clock != CLOCK_MONOTONIC)) {
		errno = EINVAL;
		return -1;
	}
	int64_t us = 0;
	if (__builtin_mul_overflow(until->tv_sec, int64_t{1'000'000}, &us) ||
	    __builtin_add_overflow(us, (until->tv_nsec + 999) / 1000, &us)) {
		us = until->tv_sec < 0 ? 0 : B_INFINITE_TIMEOUT;
	}
	return posix_wait(
	    s, deadline_of(clock == CLOCK_REALTIME ? B_ABSOLUTE_REAL_TIME_TIMEOUT : B_ABSOLUTE_TIMEOUT,
		               us));
}
int sem_timedwait(sem_t* s, const struct timespec* until) noexcept
{
	return sem_clockwait(s, CLOCK_REALTIME, until);
}
int sem_post(sem_t* s) noexcept
{
	if (s->__magic != kSemMagic || !Count::post(&s->__count, &s->__waiters)) {
		errno = s->__magic != kSemMagic ? EINVAL : EOVERFLOW;
		return -1;
	}
	return 0;
}
int sem_getvalue(sem_t* s, int* value) noexcept
{
	*value = int(Sys::load32(&s->__count, sync::Order::relaxed));
	return 0;
}

} // extern "C"
