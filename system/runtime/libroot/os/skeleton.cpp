// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The functions that P2.libroot replaces (LLD-10.1 §4.2, "The skeleton"): children, pipes
// and terminals. Each is `skeleton` in symbols.txt and answers ENOSYS, but that what needs no
// server is done.
#include "thread/thread.hpp"

#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

template <class T> T not_yet()
{
	errno = ENOSYS;
	if constexpr (__is_pointer(T)) {
		return nullptr;
	} else {
		return static_cast<T>(-1);
	}
}

} // namespace

#define NOT_YET(type, name, ...)                                                                   \
	type name(__VA_ARGS__) noexcept                                                                \
	{                                                                                              \
		return not_yet<type>();                                                                    \
	}
// Those that answer their error themselves.
#define NOT_YET_ERROR(name, ...)                                                                   \
	int name(__VA_ARGS__) noexcept                                                                 \
	{                                                                                              \
		return ENOSYS;                                                                             \
	}

extern "C" {

NOT_YET(int, pipe, int*)
NOT_YET(int, pipe2, int*, int)
NOT_YET(FILE*, popen, const char*, const char*)
NOT_YET(int, pclose, FILE*)

int system(const char* command) noexcept
{
	return command == nullptr ? 0 : not_yet<int>(); // null asks whether there is a shell
}

// ---- Children -----------------------------------------------------------------------------------

NOT_YET_ERROR(posix_spawn, pid_t* __restrict, const char* __restrict,
              const posix_spawn_file_actions_t*, const posix_spawnattr_t* __restrict,
              char* const* __restrict, char* const* __restrict)
NOT_YET_ERROR(posix_spawnp, pid_t* __restrict, const char* __restrict,
              const posix_spawn_file_actions_t*, const posix_spawnattr_t* __restrict,
              char* const* __restrict, char* const* __restrict)
NOT_YET_ERROR(posix_spawn_file_actions_addchdir, posix_spawn_file_actions_t* __restrict,
              const char* __restrict)
NOT_YET_ERROR(posix_spawn_file_actions_addclose, posix_spawn_file_actions_t*, int)
NOT_YET_ERROR(posix_spawn_file_actions_adddup2, posix_spawn_file_actions_t*, int, int)
NOT_YET_ERROR(posix_spawn_file_actions_addfchdir, posix_spawn_file_actions_t*, int)
NOT_YET_ERROR(posix_spawn_file_actions_addopen, posix_spawn_file_actions_t* __restrict, int,
              const char* __restrict, int, mode_t)
NOT_YET_ERROR(posix_spawn_file_actions_destroy, posix_spawn_file_actions_t*)
NOT_YET_ERROR(posix_spawn_file_actions_init, posix_spawn_file_actions_t*)
NOT_YET_ERROR(posix_spawnattr_destroy, posix_spawnattr_t*)
NOT_YET_ERROR(posix_spawnattr_getflags, const posix_spawnattr_t* __restrict, short* __restrict)
NOT_YET_ERROR(posix_spawnattr_getpgroup, const posix_spawnattr_t* __restrict, pid_t* __restrict)
NOT_YET_ERROR(posix_spawnattr_getsigdefault, const posix_spawnattr_t* __restrict,
              sigset_t* __restrict)
NOT_YET_ERROR(posix_spawnattr_getsigmask, const posix_spawnattr_t* __restrict, sigset_t* __restrict)
NOT_YET_ERROR(posix_spawnattr_init, posix_spawnattr_t*)
NOT_YET_ERROR(posix_spawnattr_setflags, posix_spawnattr_t*, short)
NOT_YET_ERROR(posix_spawnattr_setpgroup, posix_spawnattr_t*, pid_t)
NOT_YET_ERROR(posix_spawnattr_setsigdefault, posix_spawnattr_t* __restrict,
              const sigset_t* __restrict)
NOT_YET_ERROR(posix_spawnattr_setsigmask, posix_spawnattr_t* __restrict, const sigset_t* __restrict)

NOT_YET(pid_t, getpgid, pid_t)
NOT_YET(pid_t, getsid, pid_t)
NOT_YET(int, setpgid, pid_t, pid_t)
NOT_YET(pid_t, setsid, void)
NOT_YET(pid_t, wait, int*)
NOT_YET(pid_t, wait3, int*, int, struct rusage*)
NOT_YET(pid_t, wait4, pid_t, int*, int, struct rusage*)
NOT_YET(pid_t, waitpid, pid_t, int*, int)
pid_t getpgrp(void) noexcept
{
	return static_cast<pid_t>(g_team.startup.header().process_group);
}

// ---- Waiting for descriptors, and terminals -----------------------------------------------------

NOT_YET(int, poll, struct pollfd*, nfds_t, int)
NOT_YET(int, ppoll, struct pollfd*, nfds_t, const struct timespec* __restrict,
        const sigset_t* __restrict)
NOT_YET(int, pselect, int, fd_set* __restrict, fd_set* __restrict, fd_set* __restrict,
        const struct timespec* __restrict, const sigset_t* __restrict)
NOT_YET(int, select, int, fd_set* __restrict, fd_set* __restrict, fd_set* __restrict,
        struct timeval* __restrict)

speed_t cfgetispeed(const struct termios* t) noexcept
{
	return t->c_ispeed;
}
speed_t cfgetospeed(const struct termios* t) noexcept
{
	return t->c_ospeed;
}
int cfsetispeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ispeed = speed;
	return 0;
}
int cfsetospeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ospeed = speed;
	return 0;
}
int cfsetspeed(struct termios* t, speed_t speed) noexcept
{
	t->c_ispeed = t->c_ospeed = speed;
	return 0;
}
void cfmakeraw(struct termios* t) noexcept
{
	t->c_iflag &= ~tcflag_t{IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON};
	t->c_oflag &= ~tcflag_t{OPOST};
	t->c_lflag &= ~tcflag_t{ECHO | ECHONL | ICANON | ISIG | IEXTEN};
	t->c_cflag = (t->c_cflag & ~tcflag_t{CSIZE | PARENB}) | CS8;
	t->c_cc[VMIN] = 1;
	t->c_cc[VTIME] = 0;
}

NOT_YET(int, ioctl, int, unsigned long, ...)
NOT_YET(int, tcdrain, int)
NOT_YET(int, tcflow, int, int)
NOT_YET(int, tcflush, int, int)
NOT_YET(int, tcgetattr, int, struct termios*)
NOT_YET(pid_t, tcgetpgrp, int)
NOT_YET(pid_t, tcgetsid, int)
NOT_YET(int, tcsendbreak, int, int)
NOT_YET(int, tcsetattr, int, int, const struct termios*)
NOT_YET(int, tcsetpgrp, int, pid_t)
NOT_YET(char*, ttyname, int)
NOT_YET_ERROR(ttyname_r, int, char*, size_t)

} // extern "C"
