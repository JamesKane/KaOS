// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// <spawn.h>'s objects, and the functions of POSIX that start a program.
#include "../thread/thread.hpp"
#include "spawn.hpp"

#include <sched.h>
#include <signal.h>
#include <spawn.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr int kKnown = POSIX_SPAWN_RESETIDS | POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSCHEDPARAM |
                       POSIX_SPAWN_SETSCHEDULER | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK |
                       POSIX_SPAWN_SETSID | POSIX_SPAWN_CONTROLLER_NP;
constexpr int kOpenMax = 4096;

using What = FileAction::What;

int add(posix_spawn_file_actions_t* list, const FileAction& like, const char* path = "")
{
	const bool one = like.what != What::ChangeDirectory;
	if (one && (like.fd < 0 || like.fd >= kOpenMax || like.to < 0 || like.to >= kOpenMax)) {
		return EBADF;
	}
	const size_t size = strlen(path) + 1;
	auto* const a = static_cast<FileAction*>(malloc(sizeof(FileAction) + size));
	if (a == nullptr) {
		return ENOMEM;
	}
	memcpy(a, &like, sizeof(FileAction));
	memcpy(a->path, path, size);
	auto* const last = static_cast<FileAction*>(list->__back);
	(last != nullptr ? last->next : reinterpret_cast<FileAction*&>(list->__front)) = a;
	list->__back = a;
	return 0;
}

FileAction action(What what, int fd = 0, int to = 0, int flags = 0, unsigned mode = 0)
{
	return {.next = nullptr, .what = what, .fd = fd, .to = to, .flags = flags, .mode = mode};
}

int check_schedule(const posix_spawnattr_t& a)
{
	const int policy = (a.__flags & POSIX_SPAWN_SETSCHEDULER) != 0
	                       ? static_cast<int>(a.__reserved[0])
	                       : SCHED_OTHER;
	if (policy == SCHED_FIFO || policy == SCHED_RR) {
		return EPERM; // only what the registrar starts can be real-time (§4.1)
	}
	const bool given = (a.__flags & (POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER)) != 0;
	return policy != SCHED_OTHER || (given && a.__priority != 0 &&
	                                 (a.__priority < sched_get_priority_min(policy) ||
	                                  a.__priority > sched_get_priority_max(policy)))
	           ? EINVAL
			   : 0;
}

int start(pid_t* pid, const char* path, const posix_spawn_file_actions_t* actions,
          const posix_spawnattr_t* attr, char* const argv[], char* const envp[], bool search)
{
	SpawnOptions o;
	o.search = search;
	o.mask = self()->signal_mask;
	if (path == nullptr || argv == nullptr) {
		return EFAULT;
	}
	if (actions != nullptr) {
		o.actions = static_cast<const FileAction*>(actions->__front);
	}
	if (attr != nullptr) {
		const int f = attr->__flags;
		if (const int r = check_schedule(*attr); r != 0) {
			return r;
		}
		o.own_group = (f & POSIX_SPAWN_SETPGROUP) != 0;
		o.own_session = (f & POSIX_SPAWN_SETSID) != 0;
		if ((f & (POSIX_SPAWN_SETSCHEDPARAM | POSIX_SPAWN_SETSCHEDULER)) != 0 &&
		    attr->__priority != 0) {
			o.priority = attr->__priority;
		}
		o.controller = (f & POSIX_SPAWN_CONTROLLER_NP) != 0;
		o.group = attr->__group;
		o.mask = (f & POSIX_SPAWN_SETSIGMASK) != 0 ? attr->__mask.__signals[0] : o.mask;
		o.defaults = (f & POSIX_SPAWN_SETSIGDEF) != 0 ? attr->__defaults.__signals[0] : 0;
	}
	return spawn(o, path, argv, envp, pid);
}

} // namespace

extern "C" {

int posix_spawn(pid_t* __restrict pid, const char* __restrict path,
                const posix_spawn_file_actions_t* actions, const posix_spawnattr_t* __restrict attr,
                char* const* __restrict argv, char* const* __restrict envp) noexcept
{
	return start(pid, path, actions, attr, argv, envp, false);
}
int posix_spawnp(pid_t* __restrict pid, const char* __restrict file,
                 const posix_spawn_file_actions_t* actions,
                 const posix_spawnattr_t* __restrict attr, char* const* __restrict argv,
                 char* const* __restrict envp) noexcept
{
	return start(pid, file, actions, attr, argv, envp, true);
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t* list) noexcept
{
	*list = {};
	return 0;
}
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t* list) noexcept
{
	for (auto* a = static_cast<FileAction*>(list->__front); a != nullptr;) {
		FileAction* const next = a->next;
		free(a);
		a = next;
	}
	*list = {};
	return 0;
}
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t* __restrict list, int fd,
                                     const char* __restrict path, int flags, mode_t mode) noexcept
{
	return add(list, action(What::Open, fd, 0, flags, mode), path);
}
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t* list, int from, int to) noexcept
{
	return add(list, action(What::Duplicate, from, to));
}
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t* list, int fd) noexcept
{
	return add(list, action(What::Close, fd));
}
int posix_spawn_file_actions_addchdir(posix_spawn_file_actions_t* __restrict list,
                                      const char* __restrict path) noexcept
{
	return add(list, action(What::ChangeDirectory), path);
}
int posix_spawn_file_actions_addfchdir(posix_spawn_file_actions_t* list, int fd) noexcept
{
	return add(list, action(What::ToDirectoryOf, fd));
}
int posix_spawn_file_actions_addchdir_np(posix_spawn_file_actions_t* __restrict list,
                                         const char* __restrict path) noexcept
{
	return posix_spawn_file_actions_addchdir(list, path);
}
int posix_spawn_file_actions_addfchdir_np(posix_spawn_file_actions_t* list, int fd) noexcept
{
	return posix_spawn_file_actions_addfchdir(list, fd);
}

int posix_spawnattr_init(posix_spawnattr_t* a) noexcept
{
	*a = {};
	a->__reserved[0] = SCHED_OTHER;
	return 0;
}
int posix_spawnattr_destroy(posix_spawnattr_t*) noexcept
{
	return 0;
}
int posix_spawnattr_getflags(const posix_spawnattr_t* __restrict a, short* __restrict out) noexcept
{
	*out = static_cast<short>(a->__flags);
	return 0;
}
int posix_spawnattr_setflags(posix_spawnattr_t* a, short flags) noexcept
{
	if ((flags & ~kKnown) != 0) {
		return EINVAL;
	}
	a->__flags = flags;
	return 0;
}
int posix_spawnattr_getpgroup(const posix_spawnattr_t* __restrict a, pid_t* __restrict out) noexcept
{
	*out = a->__group;
	return 0;
}
int posix_spawnattr_setpgroup(posix_spawnattr_t* a, pid_t group) noexcept
{
	a->__group = group;
	return 0;
}
int posix_spawnattr_getsigdefault(const posix_spawnattr_t* __restrict a,
                                  sigset_t* __restrict out) noexcept
{
	*out = a->__defaults;
	return 0;
}
int posix_spawnattr_setsigdefault(posix_spawnattr_t* __restrict a,
                                  const sigset_t* __restrict set) noexcept
{
	a->__defaults = *set;
	return 0;
}
int posix_spawnattr_getsigmask(const posix_spawnattr_t* __restrict a,
                               sigset_t* __restrict out) noexcept
{
	*out = a->__mask;
	return 0;
}
int posix_spawnattr_setsigmask(posix_spawnattr_t* __restrict a,
                               const sigset_t* __restrict set) noexcept
{
	a->__mask = *set;
	return 0;
}
int posix_spawnattr_getschedparam(const posix_spawnattr_t* __restrict a,
                                  struct sched_param* __restrict out) noexcept
{
	out->sched_priority = a->__priority;
	return 0;
}
int posix_spawnattr_setschedparam(posix_spawnattr_t* __restrict a,
                                  const struct sched_param* __restrict param) noexcept
{
	a->__priority = param->sched_priority;
	return 0;
}
int posix_spawnattr_getschedpolicy(const posix_spawnattr_t* __restrict a,
                                   int* __restrict out) noexcept
{
	*out = static_cast<int>(a->__reserved[0]);
	return 0;
}
int posix_spawnattr_setschedpolicy(posix_spawnattr_t* a, int policy) noexcept
{
	if (policy != SCHED_OTHER && policy != SCHED_FIFO && policy != SCHED_RR) {
		return EINVAL;
	}
	a->__reserved[0] = static_cast<unsigned long>(policy);
	return 0;
}

// ---- system() (§4.6) ----------------------------------------------------------------------------

int system(const char* command) noexcept
{
	static constexpr char kShell[] = "/system/bin/sh";
	if (command == nullptr) { // is there a shell?
		const int before = errno;
		const bool there = access(kShell, X_OK) == 0;
		errno = before;
		return there ? 1 : 0;
	}
	struct sigaction ignore{}, interrupt{}, quit{};
	ignore.sa_handler = SIG_IGN;
	(void)sigaction(SIGINT, &ignore, &interrupt);
	(void)sigaction(SIGQUIT, &ignore, &quit);
	sigset_t child{}, before{};
	(void)sigaddset(&child, SIGCHLD);
	(void)pthread_sigmask(SIG_BLOCK, &child, &before);

	posix_spawnattr_t a{};
	(void)posix_spawnattr_init(&a);
	a.__flags = POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK;
	a.__mask = before;
	if (interrupt.sa_handler != SIG_IGN) {
		(void)sigaddset(&a.__defaults, SIGINT);
	}
	if (quit.sa_handler != SIG_IGN) {
		(void)sigaddset(&a.__defaults, SIGQUIT);
	}
	char name[] = "sh", option[] = "-c", end[] = "--";
	char* const argv[] = {name, option, end, const_cast<char*>(command), nullptr};
	pid_t pid = 0;
	int status = 127 << 8; // as if the shell had said so
	int error = 0;
	if (const int r = posix_spawn(&pid, kShell, nullptr, &a, argv, environ); r != 0) {
		status = r == EAGAIN || r == ENOMEM ? -1 : status;
		error = r;
	} else {
		pid_t got = 0;
		while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
		}
		if (got < 0) {
			status = -1;
			error = errno;
		}
	}
	(void)sigaction(SIGINT, &interrupt, nullptr);
	(void)sigaction(SIGQUIT, &quit, nullptr);
	(void)pthread_sigmask(SIG_SETMASK, &before, nullptr);
	if (status == -1) {
		errno = error;
	}
	return status;
}

} // extern "C"
