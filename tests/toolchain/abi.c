/* SPDX-License-Identifier: BSD-2-Clause */
/* Copyright (c) 2026, The KaOS Authors */
/* What a program has compiled in of libroot: errno's values, no two alike (LLD-10.1 §8), and the
 * sizes of what it passes. A changed size breaks every program there is. */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <fenv.h>
#include <glob.h>
#include <locale.h>
#include <poll.h>
#include <pthread.h>
#include <regex.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stddef.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/resource.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/uio.h>
#include <sys/utsname.h>
#include <termios.h>
#include <threads.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>

#ifdef KAOS_CONTROL
#undef EIO
#define EIO EINVAL
#endif

int each_once(int e);
int each_once(int e)
{
	switch (e) { /* two equal cases do not compile */
	case ENOMEM:
	case EIO:
	case EACCES:
	case EINVAL:
	case ETIMEDOUT:
	case EINTR:
	case EAGAIN:
	case EBUSY:
	case EPERM:
	case EFAULT:
	case ENOEXEC:
	case EBADF:
	case EEXIST:
	case ENOENT:
	case ENAMETOOLONG:
	case ENOTDIR:
	case ENOTEMPTY:
	case ENOSPC:
	case EROFS:
	case EISDIR:
	case EMFILE:
	case EXDEV:
	case ELOOP:
	case EPIPE:
	case E2BIG:
	case ECHILD:
	case EDEADLK:
	case EFBIG:
	case EMLINK:
	case ENFILE:
	case ENODEV:
	case ENOLCK:
	case ENOSYS:
	case ENOTTY:
	case ENXIO:
	case ESPIPE:
	case ESRCH:
	case EDOM:
	case ERANGE:
	case EPROTOTYPE:
	case EPROTONOSUPPORT:
	case EPFNOSUPPORT:
	case EAFNOSUPPORT:
	case EADDRINUSE:
	case EADDRNOTAVAIL:
	case ENETDOWN:
	case ENETUNREACH:
	case ENETRESET:
	case ECONNABORTED:
	case ECONNRESET:
	case EISCONN:
	case ENOTCONN:
	case ESHUTDOWN:
	case ECONNREFUSED:
	case EHOSTUNREACH:
	case ENOPROTOOPT:
	case ENOBUFS:
	case EINPROGRESS:
	case EALREADY:
	case EILSEQ:
	case ENOMSG:
	case ESTALE:
	case EOVERFLOW:
	case EMSGSIZE:
	case EOPNOTSUPP:
	case ENOTSOCK:
	case EHOSTDOWN:
	case EBADMSG:
	case ECANCELED:
	case EDESTADDRREQ:
	case EDQUOT:
	case EIDRM:
	case EMULTIHOP:
	case ENODATA:
	case ENOLINK:
	case ENOSR:
	case ENOSTR:
	case ENOTSUP:
	case EPROTO:
	case ETIME:
	case ETXTBSY:
	case ENOATTR:
	case ENOTRECOVERABLE:
	case EOWNERDEAD:
		return e < 0;
	default:
		return 0;
	}
}
_Static_assert(EWOULDBLOCK == EAGAIN && EDEADLOCK == EDEADLK, "the two that are the same");

#define SIZE(type, bytes) _Static_assert(sizeof(type) == (bytes), #type)
SIZE(struct stat, 120);
SIZE(struct timespec, 16);
SIZE(struct timeval, 16);
SIZE(struct tm, 56);
SIZE(struct dirent, 24);
SIZE(struct sigaction, 24);
SIZE(struct rusage, 144);
SIZE(struct pollfd, 8);
SIZE(struct iovec, 16);
SIZE(struct termios, 44);
SIZE(struct winsize, 8);
SIZE(struct utsname, 1280);
SIZE(struct statvfs, 88);
SIZE(struct flock, 32);
SIZE(struct rlimit, 16);
SIZE(struct lconv, 96);
SIZE(siginfo_t, 64);
SIZE(sigset_t, 8);
SIZE(stack_t, 24);
SIZE(jmp_buf, 232);
SIZE(sigjmp_buf, 232);
SIZE(pthread_t, 8);
SIZE(pthread_attr_t, 32);
SIZE(pthread_mutex_t, 24);
SIZE(pthread_mutexattr_t, 4);
SIZE(pthread_cond_t, 24);
SIZE(pthread_condattr_t, 8);
SIZE(pthread_rwlock_t, 40);
SIZE(pthread_barrier_t, 88);
SIZE(pthread_once_t, 4);
SIZE(pthread_key_t, 4);
SIZE(mtx_t, 24);
SIZE(cnd_t, 24);
SIZE(once_flag, 4);
SIZE(posix_spawnattr_t, 64);
SIZE(posix_spawn_file_actions_t, 16);
SIZE(fd_set, 128);
SIZE(mbstate_t, 8);
SIZE(fpos_t, 16);
SIZE(fenv_t, 4);
SIZE(regex_t, 32);
SIZE(regmatch_t, 16);
SIZE(glob_t, 88);
SIZE(dev_t, 4);
SIZE(ino_t, 8);
SIZE(mode_t, 4);
SIZE(nlink_t, 8);
SIZE(uid_t, 4);
SIZE(gid_t, 4);
SIZE(off_t, 8);
SIZE(blksize_t, 8);
SIZE(blkcnt_t, 8);
SIZE(time_t, 8);
SIZE(clock_t, 8);
SIZE(clockid_t, 4);
SIZE(pid_t, 8);
SIZE(ssize_t, 8);
SIZE(wchar_t, 4);
SIZE(wint_t, 4);
SIZE(long double, 16);
