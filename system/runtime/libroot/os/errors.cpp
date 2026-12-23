// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors

#include "errors.h"

#include <errno.h>
#include <kaos/abi/status.h>
#include <signal.h>

namespace {

struct ErrorText {
	int value;
	const char* name;
	const char* text;
};

// In rising order of value, for the search.
constexpr ErrorText kErrors[] = {
    // clang-format off
	{ENOMEM, "ENOMEM", "Out of memory"},
	{EIO, "EIO", "Input/output error"},
	{EACCES, "EACCES", "Permission denied"},
	{EINVAL, "EINVAL", "Invalid argument"},
	{ETIMEDOUT, "ETIMEDOUT", "Operation timed out"},
	{EINTR, "EINTR", "Interrupted"},
	{EAGAIN, "EAGAIN", "Operation would block"},
	{EBUSY, "EBUSY", "Device or resource busy"},
	{EPERM, "EPERM", "Operation not allowed"},
	{EFAULT, "EFAULT", "Bad address"},
	{ENOEXEC, "ENOEXEC", "Not an executable"},
	{EBADF, "EBADF", "Bad file descriptor"},
	{EEXIST, "EEXIST", "File or directory already exists"},
	{ENOENT, "ENOENT", "No such file or directory"},
	{ENAMETOOLONG, "ENAMETOOLONG", "File name too long"},
	{ENOTDIR, "ENOTDIR", "Not a directory"},
	{ENOTEMPTY, "ENOTEMPTY", "Directory not empty"},
	{ENOSPC, "ENOSPC", "No space left on device"},
	{EROFS, "EROFS", "Read-only file system"},
	{EISDIR, "EISDIR", "Is a directory"},
	{EMFILE, "EMFILE", "Too many open files"},
	{EXDEV, "EXDEV", "Cross-device link"},
	{ELOOP, "ELOOP", "Too many symbolic links"},
	{EPIPE, "EPIPE", "Broken pipe"},
	{E2BIG, "E2BIG", "Argument list too long"},
	{ECHILD, "ECHILD", "No child processes"},
	{EDEADLK, "EDEADLK", "Operation would deadlock"},
	{EFBIG, "EFBIG", "File too large"},
	{EMLINK, "EMLINK", "Too many links"},
	{ENFILE, "ENFILE", "Too many open files in the system"},
	{ENODEV, "ENODEV", "No such device"},
	{ENOLCK, "ENOLCK", "No locks available"},
	{ENOSYS, "ENOSYS", "Function not implemented"},
	{ENOTTY, "ENOTTY", "Not a terminal"},
	{ENXIO, "ENXIO", "No such device or address"},
	{ESPIPE, "ESPIPE", "Illegal seek"},
	{ESRCH, "ESRCH", "No such process"},
	{EDOM, "EDOM", "Argument outside the function's domain"},
	{ERANGE, "ERANGE", "Result not representable"},
	{EPROTOTYPE, "EPROTOTYPE", "Wrong protocol type for socket"},
	{EPROTONOSUPPORT, "EPROTONOSUPPORT", "Protocol not supported"},
	{EPFNOSUPPORT, "EPFNOSUPPORT", "Protocol family not supported"},
	{EAFNOSUPPORT, "EAFNOSUPPORT", "Address family not supported"},
	{EADDRINUSE, "EADDRINUSE", "Address already in use"},
	{EADDRNOTAVAIL, "EADDRNOTAVAIL", "Address not available"},
	{ENETDOWN, "ENETDOWN", "Network is down"},
	{ENETUNREACH, "ENETUNREACH", "Network is unreachable"},
	{ENETRESET, "ENETRESET", "Connection dropped by network reset"},
	{ECONNABORTED, "ECONNABORTED", "Connection aborted"},
	{ECONNRESET, "ECONNRESET", "Connection reset by peer"},
	{EISCONN, "EISCONN", "Socket is already connected"},
	{ENOTCONN, "ENOTCONN", "Socket is not connected"},
	{ESHUTDOWN, "ESHUTDOWN", "Socket was shut down"},
	{ECONNREFUSED, "ECONNREFUSED", "Connection refused"},
	{EHOSTUNREACH, "EHOSTUNREACH", "No route to host"},
	{ENOPROTOOPT, "ENOPROTOOPT", "Protocol option not available"},
	{ENOBUFS, "ENOBUFS", "No buffer space available"},
	{EINPROGRESS, "EINPROGRESS", "Operation in progress"},
	{EALREADY, "EALREADY", "Operation already in progress"},
	{EILSEQ, "EILSEQ", "Illegal byte sequence"},
	{ENOMSG, "ENOMSG", "No message of that type"},
	{ESTALE, "ESTALE", "Stale file handle"},
	{EOVERFLOW, "EOVERFLOW", "Value too large for its type"},
	{EMSGSIZE, "EMSGSIZE", "Message too long"},
	{EOPNOTSUPP, "EOPNOTSUPP", "Operation not supported on socket"},
	{ENOTSOCK, "ENOTSOCK", "Not a socket"},
	{EHOSTDOWN, "EHOSTDOWN", "Host is down"},
	{EBADMSG, "EBADMSG", "Bad message"},
	{ECANCELED, "ECANCELED", "Operation canceled"},
	{EDESTADDRREQ, "EDESTADDRREQ", "Destination address required"},
	{EDQUOT, "EDQUOT", "Disk quota exceeded"},
	{EIDRM, "EIDRM", "Identifier removed"},
	{EMULTIHOP, "EMULTIHOP", "Multihop attempted"},
	{ENODATA, "ENODATA", "No data available"},
	{ENOLINK, "ENOLINK", "Link has been severed"},
	{ENOSR, "ENOSR", "Out of stream resources"},
	{ENOSTR, "ENOSTR", "Not a stream"},
	{ENOTSUP, "ENOTSUP", "Operation not supported"},
	{EPROTO, "EPROTO", "Protocol error"},
	{ETIME, "ETIME", "Timer expired"},
	{ETXTBSY, "ETXTBSY", "Text file busy"},
	{ENOATTR, "ENOATTR", "No such attribute"},
	{ENOTRECOVERABLE, "ENOTRECOVERABLE", "State not recoverable"},
	{EOWNERDEAD, "EOWNERDEAD", "Previous owner died"},
	{0, "0", "No error"},
    // clang-format on
};

constexpr bool is_sorted()
{
	const ErrorText* last = nullptr;
	for (const ErrorText& e : kErrors) {
		if (last != nullptr && last->value >= e.value) {
			return false;
		}
		last = &e;
	}
	return true;
}
static_assert(is_sorted());

const ErrorText* find(int error)
{
	const ErrorText* first = kErrors;
	size_t count = sizeof(kErrors) / sizeof(kErrors[0]);
	while (count > 0) {
		const ErrorText* middle = first + count / 2;
		if (middle->value == error) {
			return middle;
		}
		if (middle->value < error) {
			first = middle + 1;
			count -= count / 2 + 1;
		} else {
			count /= 2;
		}
	}
	return nullptr;
}

} // namespace

extern "C" const char* kaos_root_error_text(int error)
{
	const ErrorText* e = find(error);
	return e == nullptr ? nullptr : e->text;
}

extern "C" const char* kaos_root_error_name(int error)
{
	const ErrorText* e = find(error);
	return e == nullptr ? nullptr : e->name;
}

extern "C" const char* kaos_root_signal_text(int signal)
{
	switch (signal) {
	case SIGHUP:
		return "Hangup";
	case SIGINT:
		return "Interrupt";
	case SIGQUIT:
		return "Quit";
	case SIGILL:
		return "Illegal instruction";
	case SIGTRAP:
		return "Trace trap";
	case SIGABRT:
		return "Aborted";
	case SIGEMT:
		return "Emulator trap";
	case SIGFPE:
		return "Arithmetic exception";
	case SIGKILL:
		return "Killed";
	case SIGBUS:
		return "Bus error";
	case SIGSEGV:
		return "Segmentation fault";
	case SIGSYS:
		return "Bad system call";
	case SIGPIPE:
		return "Broken pipe";
	case SIGALRM:
		return "Alarm clock";
	case SIGTERM:
		return "Terminated";
	case SIGURG:
		return "Urgent input or output";
	case SIGSTOP:
		return "Stopped (signal)";
	case SIGTSTP:
		return "Stopped";
	case SIGCONT:
		return "Continued";
	case SIGCHLD:
		return "Child exited";
	case SIGTTIN:
		return "Stopped (terminal input)";
	case SIGTTOU:
		return "Stopped (terminal output)";
	case SIGIO:
		return "Input or output possible";
	case SIGXCPU:
		return "CPU time limit exceeded";
	case SIGXFSZ:
		return "File size limit exceeded";
	case SIGVTALRM:
		return "Virtual timer expired";
	case SIGPROF:
		return "Profiling timer expired";
	case SIGWINCH:
		return "Window size changed";
	case SIGINFO:
		return "Information request";
	case SIGUSR1:
		return "User signal 1";
	case SIGUSR2:
		return "User signal 2";
	default:
		return nullptr;
	}
}

extern "C" int kaos_root_status_to_errno(uint64_t status)
{
	switch (status) {
	case KAOS_OK:
		return 0;
	case KAOS_NO_RIGHTS:
		return EACCES;
	case KAOS_INVALID:
	case KAOS_OUT_OF_RANGE:
	case KAOS_BAD_HANDLE:
		return EINVAL;
	case KAOS_NO_MEMORY:
	case KAOS_LIMIT:
		return ENOMEM;
	case KAOS_BUSY:
	case KAOS_NOT_STOPPED:
		return EBUSY;
	case KAOS_WOULD_BLOCK:
		return EAGAIN;
	case KAOS_TIMED_OUT:
		return ETIMEDOUT;
	case KAOS_CANCELED:
		return ECANCELED;
	case KAOS_REVOKED:
	case KAOS_DEAD:
	case KAOS_POISONED:
		return EIO;
	case KAOS_STALE:
		return ESTALE;
	case KAOS_CONFLICT:
		return EEXIST;
#ifndef KAOS_ROOT_FLAW_STATUS
	case KAOS_UNSUPPORTED:
		return ENOSYS;
#endif
	case KAOS_BAD_ADDRESS:
		return EFAULT;
	default:
		return EIO;
	}
}
