// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The functions that P2.libroot replaces (LLD-10.1 §4.2, "The skeleton"): files, signals, children
// and terminals. Each is `skeleton` in symbols.txt and answers ENOSYS, but that descriptors 1 and 2
// go to the kernel's log, 0 is at its end, and what needs no server is done.
#include "thread/thread.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/wait.h>
#include <termios.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr size_t kLogMax = 4096; // KAOS_LOG_WRITE_MAX

bool standard(int fd)
{
	return fd >= 0 && fd <= 2;
}

template <class T> T not_yet()
{
	errno = ENOSYS;
	if constexpr (__is_pointer(T)) {
		return nullptr;
	} else {
		return static_cast<T>(-1);
	}
}

int64_t answer(int64_t r)
{
	return r >= 0 ? r : fail(static_cast<int>(r));
}

bool valid_signal(int n)
{
	return n > 0 && n <= 64;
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

// ---- Descriptors --------------------------------------------------------------------------------

void kaos_root_log(const char* text, size_t size)
{
	while (size != 0) {
		const size_t n = size < kLogMax ? size : kLogMax;
		(void)call(KAOS_SYS_LOG_WRITE, to_word(text), n);
		text += n;
		size -= n;
	}
}

int64_t kaos_root_read(int fd, void*, size_t)
{
	return fd == 0 ? 0 : EBADF;
}

int64_t kaos_root_write(int fd, const void* data, size_t size)
{
	if (fd != 1 && fd != 2) {
		return EBADF;
	}
	kaos_root_log(static_cast<const char*>(data), size);
	return static_cast<int64_t>(size);
}

int64_t kaos_root_seek(int fd, int64_t, int)
{
	return standard(fd) ? ESPIPE : EBADF;
}

int kaos_root_open(const char*, int, unsigned)
{
	return ENOSYS;
}

int kaos_root_close(int fd)
{
	return standard(fd) ? 0 : EBADF;
}

int kaos_root_get_flags(int fd)
{
	return !standard(fd) ? EBADF : fd == 0 ? O_RDONLY : O_WRONLY;
}

int kaos_root_set_flags(int fd, int)
{
	return standard(fd) ? 0 : EBADF;
}

ssize_t read(int fd, void* data, size_t size) noexcept
{
	return answer(kaos_root_read(fd, data, size));
}

ssize_t write(int fd, const void* data, size_t size) noexcept
{
	return answer(kaos_root_write(fd, data, size));
}

ssize_t readv(int fd, const struct iovec* parts, int count) noexcept
{
	return count > 0 ? read(fd, parts->iov_base, parts->iov_len) : fail(EINVAL);
}

ssize_t writev(int fd, const struct iovec* parts, int count) noexcept
{
	ssize_t total = 0;
	for (int i = 0; i < count; i++) {
		const ssize_t n = write(fd, parts[i].iov_base, parts[i].iov_len);
		if (n < 0) {
			return total != 0 ? total : n;
		}
		total += n;
	}
	return total;
}

off_t lseek(int fd, off_t offset, int whence) noexcept
{
	return answer(kaos_root_seek(fd, offset, whence));
}

int close(int fd) noexcept
{
	return static_cast<int>(answer(kaos_root_close(fd)));
}

int fcntl(int fd, int command, ...) noexcept
{
	return command == F_GETFL ? static_cast<int>(answer(kaos_root_get_flags(fd))) : not_yet<int>();
}

int isatty(int fd) noexcept
{
	errno = standard(fd) ? ENOTTY : EBADF;
	return 0;
}

// ---- Files --------------------------------------------------------------------------------------

NOT_YET(int, creat, const char*, mode_t)
NOT_YET(int, open, const char*, int, ...)
NOT_YET(int, openat, int, const char*, int, ...)
NOT_YET(int, access, const char*, int)
NOT_YET(int, chdir, const char*)
NOT_YET(int, chown, const char*, uid_t, gid_t)
NOT_YET(int, dup, int)
NOT_YET(int, dup2, int, int)
NOT_YET(int, faccessat, int, const char*, int, int)
NOT_YET(int, fchdir, int)
NOT_YET(int, fchown, int, uid_t, gid_t)
NOT_YET(int, fdatasync, int)
NOT_YET(int, fsync, int)
NOT_YET(int, ftruncate, int, off_t)
NOT_YET(char*, getcwd, char*, size_t)
NOT_YET(int, link, const char*, const char*)
NOT_YET(int, linkat, int, const char*, int, const char*, int)
NOT_YET(int, pipe, int*)
NOT_YET(int, pipe2, int*, int)
NOT_YET(ssize_t, pread, int, void*, size_t, off_t)
NOT_YET(ssize_t, pwrite, int, const void*, size_t, off_t)
NOT_YET(ssize_t, readlink, const char* __restrict, char* __restrict, size_t)
NOT_YET(ssize_t, readlinkat, int, const char* __restrict, char* __restrict, size_t)
NOT_YET(int, rmdir, const char*)
NOT_YET(int, symlink, const char*, const char*)
NOT_YET(int, symlinkat, const char*, int, const char*)
NOT_YET(int, truncate, const char*, off_t)
NOT_YET(int, unlink, const char*)
NOT_YET(int, unlinkat, int, const char*, int)

mode_t umask(mode_t mask) noexcept
{
	static mode_t now = 022;
	return __atomic_exchange_n(&now, mask & 0777, __ATOMIC_RELAXED);
}

NOT_YET(int, chmod, const char*, mode_t)
NOT_YET(int, fchmod, int, mode_t)
NOT_YET(int, fchmodat, int, const char*, mode_t, int)
NOT_YET(int, fstat, int, struct stat*)
NOT_YET(int, fstatat, int, const char* __restrict, struct stat* __restrict, int)
NOT_YET(int, futimens, int, const struct timespec*)
NOT_YET(int, lstat, const char* __restrict, struct stat* __restrict)
NOT_YET(int, mkdir, const char*, mode_t)
NOT_YET(int, mkdirat, int, const char*, mode_t)
NOT_YET(int, stat, const char* __restrict, struct stat* __restrict)
NOT_YET(int, utimensat, int, const char*, const struct timespec*, int)
NOT_YET(int, utimes, const char*, const struct timeval*)
NOT_YET(int, fstatvfs, int, struct statvfs*)
NOT_YET(int, statvfs, const char* __restrict, struct statvfs* __restrict)

NOT_YET(FILE*, freopen, const char* __restrict, const char* __restrict, FILE* __restrict)
NOT_YET(int, remove, const char*)
NOT_YET(int, rename, const char*, const char*)
NOT_YET(int, renameat, int, const char*, int, const char*)
NOT_YET(FILE*, tmpfile, void)
NOT_YET(char*, tmpnam, char*)
NOT_YET(FILE*, popen, const char*, const char*)
NOT_YET(int, pclose, FILE*)
NOT_YET(char*, mkdtemp, char*)
NOT_YET(int, mkostemp, char*, int)
NOT_YET(int, mkstemp, char*)
NOT_YET(char*, realpath, const char* __restrict, char* __restrict)

int system(const char* command) noexcept
{
	return command == nullptr ? 0 : not_yet<int>(); // null asks whether there is a shell
}

NOT_YET(int, closedir, DIR*)
NOT_YET(int, dirfd, DIR*)
NOT_YET(DIR*, fdopendir, int)
NOT_YET(DIR*, opendir, const char*)
NOT_YET(struct dirent*, readdir, DIR*)
NOT_YET(int, scandir, const char*, struct dirent***, int (*)(const struct dirent*),
        int (*)(const struct dirent**, const struct dirent**))
NOT_YET(long, telldir, DIR*)
void rewinddir(DIR*) noexcept
{
}
void seekdir(DIR*, long) noexcept
{
}
int alphasort(const struct dirent** a, const struct dirent** b) noexcept
{
	return strcoll((*a)->d_name, (*b)->d_name);
}

// ---- Signals ------------------------------------------------------------------------------------

int sigemptyset(sigset_t* set) noexcept
{
	*set = {};
	return 0;
}

int sigfillset(sigset_t* set) noexcept
{
	set->__signals[0] = ~0ul;
	return 0;
}

int sigaddset(sigset_t* set, int n) noexcept
{
	if (!valid_signal(n)) {
		return fail(EINVAL);
	}
	set->__signals[0] |= 1ul << (n - 1);
	return 0;
}

int sigdelset(sigset_t* set, int n) noexcept
{
	if (!valid_signal(n)) {
		return fail(EINVAL);
	}
	set->__signals[0] &= ~(1ul << (n - 1));
	return 0;
}

int sigismember(const sigset_t* set, int n) noexcept
{
	return valid_signal(n) ? static_cast<int>(set->__signals[0] >> (n - 1) & 1) : fail(EINVAL);
}

// The mask is kept and passed on to new threads; nothing is delivered yet that it could stop.
int pthread_sigmask(int how, const sigset_t* __restrict set, sigset_t* __restrict old) noexcept
{
	uint64_t& mask = self()->signal_mask;
	if (old != nullptr) {
		old->__signals[0] = mask;
	}
	if (set == nullptr) {
		return 0;
	}
	const uint64_t with = set->__signals[0];
	switch (how) {
	case SIG_BLOCK:
		mask |= with;
		return 0;
	case SIG_UNBLOCK:
		mask &= ~with;
		return 0;
	case SIG_SETMASK:
		mask = with;
		return 0;
	default:
		return EINVAL;
	}
}

int sigprocmask(int how, const sigset_t* __restrict set, sigset_t* __restrict old) noexcept
{
	const int r = pthread_sigmask(how, set, old);
	return r == 0 ? 0 : fail(r);
}

int raise(int n) noexcept
{
	if (n == SIGABRT) {
		kaos_root_abort();
	}
	return not_yet<int>();
}

void (*signal(int, void (*)(int)))(int) noexcept
{
	errno = ENOSYS;
	return reinterpret_cast<void (*)(int) noexcept>(SIG_ERR);
}

unsigned int alarm(unsigned int) noexcept
{
	return 0; // it has no way to fail
}

NOT_YET(int, kill, pid_t, int)
NOT_YET(int, killpg, pid_t, int)
NOT_YET(int, pause, void)
NOT_YET_ERROR(pthread_kill, pthread_t, int)
NOT_YET(int, setitimer, int, const struct itimerval* __restrict, struct itimerval* __restrict)
NOT_YET(int, getitimer, int, struct itimerval*)
NOT_YET(int, sigaction, int, const struct sigaction* __restrict, struct sigaction* __restrict)
NOT_YET(int, sigaltstack, const stack_t* __restrict, stack_t* __restrict)
NOT_YET(int, sigpending, sigset_t*)
NOT_YET(int, sigsuspend, const sigset_t*)
NOT_YET(int, sigtimedwait, const sigset_t* __restrict, siginfo_t* __restrict,
        const struct timespec* __restrict)
NOT_YET_ERROR(sigwait, const sigset_t* __restrict, int* __restrict)
NOT_YET(int, sigwaitinfo, const sigset_t* __restrict, siginfo_t* __restrict)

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
