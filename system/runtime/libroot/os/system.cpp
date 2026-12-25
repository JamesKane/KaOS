// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Users, limits and names (LLD-10.1 §4.9).
#include "root.hpp"

#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr uid_t kUser = 1000;
constexpr char kHome[] = "/home", kShell[] = "/system/bin/sh", kHost[] = "kaos";
constexpr int kOpenMax = 4096;
constexpr long kPosix = 200809;

// The launcher gives the profile's name in USER.
const char* user_name()
{
	const char* const name = g_team.startup.environment("USER");
	return name != nullptr && *name != 0 ? name : "user";
}

// Strings into a caller's buffer.
class Packer
{
  public:
	Packer(char* at, size_t size) : at_(at), left_(size) {}
	char* put(const char* text)
	{
		const size_t n = strlen(text) + 1;
		if (n > left_) {
			full_ = true;
			return nullptr;
		}
		char* const to = at_;
		memcpy(to, text, n);
		at_ += n;
		left_ -= n;
		return to;
	}
	bool full() const { return full_; }
	char* at() const { return at_; }
	size_t left() const { return left_; }

  private:
	char* at_;
	size_t left_;
	bool full_ = false;
};

int pack(bool known, passwd* user, char* buffer, size_t size, passwd** result)
{
	*result = nullptr;
	if (!known) {
		return 0;
	}
	Packer p(buffer, size);
	user->pw_name = p.put(user_name());
	user->pw_passwd = p.put("*");
	user->pw_uid = kUser;
	user->pw_gid = kUser;
	user->pw_gecos = p.put(user_name());
	user->pw_dir = p.put(kHome);
	user->pw_shell = p.put(kShell);
	if (p.full()) {
		return ERANGE;
	}
	*result = user;
	return 0;
}

int pack(bool known, group* g, char* buffer, size_t size, group** result)
{
	*result = nullptr;
	if (!known) {
		return 0;
	}
	Packer p(buffer, size);
	g->gr_name = p.put("users");
	g->gr_passwd = p.put("*");
	g->gr_gid = kUser;
	const uint64_t pad = -to_word(p.at()) % alignof(char*);
	if (p.full() || p.left() < pad + sizeof(char*)) {
		return ERANGE;
	}
	g->gr_mem = reinterpret_cast<char**>(p.at() + pad);
	*g->gr_mem = nullptr; // the user is in it by their own entry
	*result = g;
	return 0;
}

template <class T> struct Static {
	T entry;
	char buffer[1024];
	T* fill(bool known)
	{
		T* result = nullptr;
		const int r = pack(known, &entry, buffer, sizeof buffer, &result);
		if (r != 0) {
			errno = r;
		}
		return result;
	}
};
constinit Static<passwd> g_user{};
constinit Static<group> g_group{};

bool is_user(const char* name)
{
	return strcmp(name, user_name()) == 0;
}
bool is_group(const char* name)
{
	return strcmp(name, "users") == 0;
}

// False: no such resource.
bool limit(int resource, rlim_t& out)
{
	switch (resource) {
	case RLIMIT_NOFILE:
		out = kOpenMax;
		return true;
	case RLIMIT_STACK:
		out = g_team.startup.header().stack_size;
		return true;
	case RLIMIT_CORE:
		out = 0;
		return true;
	default:
		out = RLIM_INFINITY;
		return resource >= 0 && resource < RLIM_NLIMITS;
	}
}

long path_limit(int name)
{
	switch (name) {
	case _PC_LINK_MAX:
		return INT_MAX;
	case _PC_MAX_CANON:
	case _PC_MAX_INPUT:
		return 1024;
	case _PC_NAME_MAX:
		return NAME_MAX;
	case _PC_PATH_MAX:
	case _PC_SYMLINK_MAX:
		return PATH_MAX;
	case _PC_PIPE_BUF:
		return kPage;
	case _PC_CHOWN_RESTRICTED:
	case _PC_NO_TRUNC:
		return 1;
	case _PC_VDISABLE:
		return 0;
	case _PC_FILESIZEBITS:
		return 64;
	case _PC_ALLOC_SIZE_MIN:
	case _PC_REC_MIN_XFER_SIZE:
	case _PC_REC_XFER_ALIGN:
		return kPage;
	case _PC_ASYNC_IO:
	case _PC_PRIO_IO:
	case _PC_SYNC_IO:
	case _PC_REC_INCR_XFER_SIZE:
	case _PC_REC_MAX_XFER_SIZE:
		return -1; // no such thing, or no limit: errno stays
	default:
		return fail(EINVAL);
	}
}

template <size_t N> void copy(char (&to)[N], const char* from)
{
	(void)strlcpy(to, from, N);
}

} // namespace

extern "C" {

uid_t getuid(void) noexcept
{
	return kUser;
}
uid_t geteuid(void) noexcept
{
	return kUser;
}
gid_t getgid(void) noexcept
{
	return kUser;
}
gid_t getegid(void) noexcept
{
	return kUser;
}

pid_t getpid(void) noexcept
{
	return static_cast<pid_t>(g_team.koid);
}
pid_t getppid(void) noexcept
{
	return static_cast<pid_t>(g_team.startup.header().parent_team);
}

int getpwnam_r(const char* name, passwd* user, char* buffer, size_t size, passwd** result)
{
	return pack(is_user(name), user, buffer, size, result);
}
int getpwuid_r(uid_t uid, passwd* user, char* buffer, size_t size, passwd** result)
{
	return pack(uid == kUser, user, buffer, size, result);
}
passwd* getpwnam(const char* name)
{
	return g_user.fill(is_user(name));
}
passwd* getpwuid(uid_t uid)
{
	return g_user.fill(uid == kUser);
}
int getgrnam_r(const char* name, group* g, char* buffer, size_t size, group** result)
{
	return pack(is_group(name), g, buffer, size, result);
}
int getgrgid_r(gid_t gid, group* g, char* buffer, size_t size, group** result)
{
	return pack(gid == kUser, g, buffer, size, result);
}
group* getgrnam(const char* name)
{
	return g_group.fill(is_group(name));
}
group* getgrgid(gid_t gid)
{
	return g_group.fill(gid == kUser);
}

int getlogin_r(char* out, size_t size) noexcept
{
	return strlcpy(out, user_name(), size) < size ? 0 : ERANGE;
}
char* getlogin(void) noexcept
{
	static char name[LOGIN_NAME_MAX];
	const int r = getlogin_r(name, sizeof name);
	if (r != 0) {
		errno = r;
		return nullptr;
	}
	return name;
}

int gethostname(char* out, size_t size) noexcept
{
	return strlcpy(out, kHost, size) < size ? 0 : fail(ENAMETOOLONG);
}

int uname(struct utsname* out) noexcept
{
	*out = {};
	copy(out->sysname, "KaOS");
	copy(out->nodename, kHost);
	// The kernel's ABI, as major.minor: it has no other number yet.
	char release[24] = {};
	char* at = release;
	const auto number = [&](uint32_t v) {
		char digits[12];
		uint32_t n = 0;
		do {
			digits[n++] = static_cast<char>('0' + v % 10);
			v /= 10;
		} while (v != 0);
		while (n != 0) {
			*at++ = digits[--n];
		}
	};
	number(g_team.support->abi_version >> 16);
	*at++ = '.';
	number(g_team.support->abi_version & 0xffff);
	copy(out->release, release);
	copy(out->version, "KaOS");
	copy(out->machine, "riscv64");
	return 0;
}

int getpagesize(void) noexcept
{
	return kPage;
}

long sysconf(int name) noexcept
{
	switch (name) {
	case _SC_ARG_MAX:
		return KAOS_STARTUP_SIZE_MAX / 2;
	case _SC_CHILD_MAX:
	case _SC_STREAM_MAX:
	case _SC_OPEN_MAX:
		return kOpenMax;
	case _SC_CLK_TCK:
		return 100;
	case _SC_NGROUPS_MAX:
		return 0;
	case _SC_JOB_CONTROL:
		return 1;
	case _SC_VERSION:
	case _SC_MONOTONIC_CLOCK:
	case _SC_THREADS:
		return kPosix;
	case _SC_LINE_MAX:
		return 2048;
	case _SC_RE_DUP_MAX:
		return RE_DUP_MAX;
	case _SC_TZNAME_MAX:
		return 255;
	case _SC_PAGESIZE:
		return kPage;
	case _SC_IOV_MAX:
		return IOV_MAX;
	case _SC_NPROCESSORS_CONF:
	case _SC_NPROCESSORS_ONLN:
		return g_team.support->cores_online;
	case _SC_PHYS_PAGES:
		return static_cast<long>(__atomic_load_n(&g_team.support->frames_total, __ATOMIC_RELAXED));
	case _SC_GETGR_R_SIZE_MAX:
	case _SC_GETPW_R_SIZE_MAX:
		return sizeof g_user.buffer;
	case _SC_HOST_NAME_MAX:
		return HOST_NAME_MAX;
	case _SC_LOGIN_NAME_MAX:
		return LOGIN_NAME_MAX;
	case _SC_TTY_NAME_MAX:
		return TTY_NAME_MAX;
	case _SC_SYMLOOP_MAX:
		return 32;
	case _SC_THREAD_DESTRUCTOR_ITERATIONS:
		return PTHREAD_DESTRUCTOR_ITERATIONS;
	case _SC_THREAD_KEYS_MAX:
		return PTHREAD_KEYS_MAX;
	case _SC_THREAD_STACK_MIN:
		return PTHREAD_STACK_MIN;
	default:
		return fail(EINVAL);
	}
}

// The same for every volume, until a volume says otherwise.
long pathconf(const char*, int name) noexcept
{
	return path_limit(name);
}
long fpathconf(int, int name) noexcept
{
	return path_limit(name);
}

int getrlimit(int resource, struct rlimit* out) noexcept
{
	rlim_t v = 0;
	if (!limit(resource, v)) {
		return fail(EINVAL);
	}
	*out = {.rlim_cur = v, .rlim_max = v};
	return 0;
}

// What is asked for is what there is, or less: nothing to change.
int setrlimit(int resource, const struct rlimit* wanted) noexcept
{
	rlim_t v = 0;
	if (!limit(resource, v) || wanted->rlim_cur > wanted->rlim_max) {
		return fail(EINVAL);
	}
	return wanted->rlim_max <= v ? 0 : fail(EPERM);
}

int getrusage(int who, struct rusage* out) noexcept
{
	uint64_t ns = 0;
	if (who == RUSAGE_SELF) {
		ns = team_cpu_ns();
	} else if (who == RUSAGE_THREAD) {
		kaos_thread_info info{};
		(void)call(KAOS_SYS_THREAD_INFO, kaos_this_tcb()->thread, to_word(&info));
		ns = info.cpu_time_ns;
	} else if (who == RUSAGE_CHILDREN) {
		ns = children_cpu_ns();
	} else {
		return fail(EINVAL);
	}
	*out = {};
	out->ru_utime.tv_sec = static_cast<time_t>(ns / 1'000'000'000);
	out->ru_utime.tv_usec = static_cast<suseconds_t>(ns % 1'000'000'000 / 1000);
	kaos_domain_info info{};
	(void)call(KAOS_SYS_DOMAIN_INFO, g_team.domain, to_word(&info));
	out->ru_maxrss = static_cast<long>(info.frames_used * (kPage / 1024));
	return 0;
}

} // extern "C"
