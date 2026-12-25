// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The functions that P2.libroot replaces (LLD-10.1 §4.2, "The skeleton"): pipes and
// terminals. Each is `skeleton` in symbols.txt and answers ENOSYS, but that what needs no
// server is done.
#include "thread/thread.hpp"

#include <poll.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/time.h>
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
