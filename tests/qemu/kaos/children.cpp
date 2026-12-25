// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Children (LLD-10.3 §8), on a KFS volume at /work: what a child gets, files and signals among it,
// what its parent learns of its end, groups, scripts, and programs that cannot be started. The
// program is also every child, by its first argument, and as /system/bin/sh a little shell.
#include <OS.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <kaos/abi/calls.h>
#include <kaos/abi/kinds.h>
#include <kaos/abi/rights.h>
#include <kaos/abi/status.h>
#include <kaos/abi/structs.h>
#include <kaos/abi/syscall.h>
#include <kaos/startup.hpp>
#include <sched.h>
#include <spawn.h>
#include <string>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

namespace {

using std::string;
using Words = std::vector<string>;

int g_bad;
constexpr char kSelf[] = "/system/test/children";
const string kTop = "/work/children-test";

void check_at(bool ok, const char* what, int line)
{
	if (!ok) {
		std::printf("children: wrong: %s (line %d, %s)\n", what, line, std::strerror(errno));
		std::fflush(stdout);
		g_bad++;
	}
}
#define CHECK(x) check_at((x), #x, __LINE__)
#define FAILS(call, error) check_at((errno = 0, (call) == -1) && errno == (error), #call, __LINE__)

string get(const string& path)
{
	const int fd = open(path.c_str(), O_RDONLY);
	string text;
	char piece[700];
	for (ssize_t n = 0; fd >= 0 && (n = read(fd, piece, sizeof piece)) > 0;) {
		text.append(piece, size_t(n));
	}
	return fd >= 0 && close(fd) == 0 ? text : "(no file)";
}
void put(const string& path, const string& text, mode_t mode = 0644)
{
	const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, mode);
	CHECK(fd >= 0 && write(fd, text.data(), text.size()) == ssize_t(text.size()) && close(fd) == 0);
}
void add(const string& path, const string& text)
{
	const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_APPEND, 0644);
	(void)write(fd, text.data(), text.size());
	(void)close(fd);
}
uint64_t now_ns()
{
	timespec t{};
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	return uint64_t(t.tv_sec) * 1'000'000'000 + uint64_t(t.tv_nsec);
}
template <class Done> bool soon(Done done, int ms = 20'000)
{
	for (; ms > 0; ms -= 10) {
		if (done()) {
			return true;
		}
		usleep(10'000);
	}
	return false;
}

// ---- Starting -----------------------------------------------------------------------------------

struct Actions {
	posix_spawn_file_actions_t list{};
	Actions() { CHECK(posix_spawn_file_actions_init(&list) == 0); }
	~Actions() { (void)posix_spawn_file_actions_destroy(&list); }
	Actions(const Actions&) = delete;
	Actions& operator=(const Actions&) = delete;
	Actions& open(int fd, const char* path, int flags)
	{
		CHECK(posix_spawn_file_actions_addopen(&list, fd, path, flags, 0644) == 0);
		return *this;
	}
	Actions& dup2(int from, int to)
	{
		CHECK(posix_spawn_file_actions_adddup2(&list, from, to) == 0);
		return *this;
	}
	Actions& close(int fd)
	{
		CHECK(posix_spawn_file_actions_addclose(&list, fd) == 0);
		return *this;
	}
	Actions& chdir(const char* path)
	{
		CHECK(posix_spawn_file_actions_addchdir(&list, path) == 0);
		return *this;
	}
	Actions& fchdir(int fd)
	{
		CHECK(posix_spawn_file_actions_addfchdir(&list, fd) == 0);
		return *this;
	}
};
struct Attributes {
	posix_spawnattr_t a{};
	explicit Attributes(short flags = 0)
	{
		CHECK(posix_spawnattr_init(&a) == 0 && posix_spawnattr_setflags(&a, flags) == 0);
	}
	~Attributes() { (void)posix_spawnattr_destroy(&a); }
	Attributes(const Attributes&) = delete;
	Attributes& operator=(const Attributes&) = delete;
};

int g_error; // of the last spawn

pid_t start(const string& path, const Words& words, const Actions* actions = nullptr,
            const Attributes* attributes = nullptr, const Words& environment = {"PATH=/none"},
            bool search = false)
{
	std::vector<char*> argv, envp;
	for (const string& w : words) {
		argv.push_back(const_cast<char*>(w.c_str()));
	}
	for (const string& w : environment) {
		envp.push_back(const_cast<char*>(w.c_str()));
	}
	argv.push_back(nullptr);
	envp.push_back(nullptr);
	pid_t pid = -1;
	g_error = (search ? posix_spawnp : posix_spawn)(
	    &pid, path.c_str(), actions != nullptr ? &actions->list : nullptr,
	    attributes != nullptr ? &attributes->a : nullptr, argv.data(), envp.data());
	return g_error == 0 ? pid : -1;
}
pid_t child(Words words, const Actions* actions = nullptr, const Attributes* attributes = nullptr)
{
	words.insert(words.begin(), "spawn");
	const pid_t pid = start(kSelf, words, actions, attributes);
	check_at(pid > 0, words[1].c_str(), g_error);
	return pid;
}
int status_of(pid_t pid)
{
	int status = -1;
	pid_t got = 0;
	while ((got = waitpid(pid, &status, 0)) < 0 && errno == EINTR) {
	}
	CHECK(got == pid);
	return status;
}
int code_of(pid_t pid)
{
	const int s = status_of(pid);
	return WIFEXITED(s) ? WEXITSTATUS(s) : -s;
}
bool killed_by(pid_t pid, int n)
{
	const int s = status_of(pid);
	return WIFSIGNALED(s) && WTERMSIG(s) == n;
}

// ---- As a child ---------------------------------------------------------------------------------

volatile sig_atomic_t g_got;
void note(int n)
{
	g_got = n;
}
void sleep_for_long()
{
	for (int i = 0; i < 600; i++) {
		usleep(100'000);
	}
}
// The group test's chain: each notes its number when it gets the signal, and starts the next.
int chain(int depth, const char* log)
{
	struct sigaction act{};
	act.sa_handler = note;
	(void)sigaction(SIGINT, &act, nullptr);
	pid_t next = 0;
	if (depth < 4) {
		next = child({"chain", std::to_string(depth + 1), log});
	} else {
		add(string(log) + ".up", "x");
	}
	(void)soon([] { return g_got == SIGINT; }, 30'000);
	add(log, std::to_string(depth));
	return next == 0 || code_of(next) == 0 ? 0 : 1;
}
kaos::Startup startup()
{
	kaos::Startup s;
	(void)kaos::startup_open(__kaos_startup(), s);
	return s;
}
int slots()
{
	const kaos::Startup s = startup();
	const auto right = [&](const char* name, uint32_t kind, uint32_t rights) {
		const kaos_startup_slot* const at = s.find(name);
		kaos_cap_info i{};
		return at != nullptr &&
		       kaos_syscall(KAOS_SYS_CAP_INFO, at->handle, reinterpret_cast<uint64_t>(&i), 0, 0, 0,
		                    0)
		               .status == 0 &&
		       i.kind == kind && i.rights == rights;
	};
	return (right("signal", KAOS_KIND_SIGNAL,
	              uint32_t{KAOS_RIGHT_RAISE} | KAOS_RIGHT_WAIT | KAOS_RIGHT_INSPECT |
	                  KAOS_RIGHT_MANAGE)
	            ? 0
				: 1) |
	       (right("team-page", KAOS_KIND_MEMORY,
	              uint32_t{KAOS_RIGHT_MAP_READ} | KAOS_RIGHT_MAP_WRITE)
	            ? 0
				: 2) |
	       (right("parent", KAOS_KIND_DOORBELL, KAOS_RIGHT_SIGNAL) ? 0 : 4) |
	       (s.slot(KAOS_SLOT_REGISTRAR) == 0 ? 0 : 8);
}
int as_child(int argc, char** argv)
{
	const string what = argv[1];
	const string one = argc > 2 ? argv[2] : "";
	if (what == "exit") {
		return std::atoi(one.c_str());
	}
	if (what == "priority") {
		thread_info i;
		return get_thread_info(find_thread(nullptr), &i) == B_OK ? i.priority : 200;
	}
	if (what == "raise") {
		(void)raise(std::atoi(one.c_str()));
		return 99;
	}
	if (what == "fault") {
		*reinterpret_cast<volatile int*>(8) = 1; // NOLINT(performance-no-int-to-ptr)
		return 99;
	}
	if (what == "words") {
		for (int i = 0; i < argc; i++) {
			std::printf("[%s]", argv[i]);
		}
		char cwd[PATH_MAX];
		const mode_t mask = umask(0);
		std::printf(" %s %s %o %d\n", getenv("TOLD"), getcwd(cwd, sizeof cwd), mask,
		            getpid() == getpgrp());
		return getppid() > 0 ? 0 : 1;
	}
	if (what == "both") {
		return write(1, "out ", 4) == 4 && write(2, "err ", 4) == 4 && write(1, "out ", 4) == 4 ? 0
		                                                                                        : 1;
	}
	if (what == "copy") { // from 0 to 1
		char text[100];
		const ssize_t n = read(0, text, sizeof text);
		return n > 0 && write(1, text, size_t(n)) == n ? 0 : 1;
	}
	if (what == "open") { // which numbers are open: a bit for each
		int open_ones = 0;
		for (int fd = 0; fd < 7; fd++) {
			open_ones |= fcntl(fd, F_GETFD) >= 0 ? 1 << fd : 0;
		}
		return open_ones;
	}
	if (what == "may") { // what 5 may, which was opened for reading
		char c = 0;
		return read(5, &c, 1) == 1 && c == 'r' && write(5, "x", 1) == -1 && errno == EBADF ? 0 : 1;
	}
	if (what == "sleep") {
		sleep_for_long();
		return 0;
	}
	if (what == "catch" || what == "ignore" || what == "block") {
		struct sigaction act{};
		sigset_t set{};
		(void)sigaddset(&set, SIGTERM);
		act.sa_handler = what == "ignore" ? SIG_IGN : note;
		(void)(what == "block" ? sigprocmask(SIG_BLOCK, &set, nullptr)
		                       : sigaction(SIGTERM, &act, nullptr));
		put(one, "up");
		if (what == "catch") {
			return soon([] { return g_got == SIGTERM; }, 30'000) ? 5 : 6;
		}
		(void)soon([&] { return access((one + ".go").c_str(), F_OK) == 0; }, 30'000);
		if (what == "block") {
			(void)sigprocmask(SIG_UNBLOCK, &set, nullptr); // it ends by it here
		}
		return 7;
	}
	if (what == "chain") {
		return chain(std::atoi(one.c_str()), argv[3]);
	}
	if (what == "slots") {
		return slots();
	}
	if (what == "session") { // its child is to live on
		const Attributes a(POSIX_SPAWN_SETSID);
		const pid_t pid = child({"later", one}, nullptr, &a);
		return pid > 0 && getsid(pid) == pid && getpgid(pid) == pid && getsid(0) != pid ? 0 : 1;
	}
	if (what == "later") {
		usleep(1'500'000);
		put(one, getsid(0) == getpid() && getpgrp() == getpid() ? "alive" : "lost");
		return 0;
	}
	if (what == "spin") {
		const clock_t end = clock() + CLOCKS_PER_SEC / 5;
		while (clock() < end) {
		}
		return 0;
	}
	return 98;
}
// `sh -c -- text` or `sh file words`: exit N, or its words written to a file.
int as_shell(int argc, char** argv)
{
	if (argc > 3 && std::strcmp(argv[1], "-c") == 0) {
		const string text = argv[3];
		if (text.starts_with("exit ")) {
			return std::atoi(text.c_str() + 5);
		}
		if (text == "ignored") {
			struct sigaction act{};
			(void)sigaction(SIGINT, nullptr, &act);
			return act.sa_handler == SIG_IGN ? 1 : 0;
		}
		return 127;
	}
	for (int i = 0; i < argc; i++) {
		std::printf("{%s}", argv[i]);
	}
	return 0;
}

// ---- As the parent ------------------------------------------------------------------------------

void ends()
{
	CHECK(waitpid(-1, nullptr, 0) == -1 && errno == ECHILD);
	for (const int code : {0, 7, 255}) {
		CHECK(code_of(child({"exit", std::to_string(code)})) == code);
	}
	CHECK(killed_by(child({"raise", std::to_string(SIGTERM)}), SIGTERM));
	CHECK(killed_by(child({"raise", std::to_string(SIGABRT)}), SIGABRT));
	CHECK(killed_by(child({"fault"}), SIGSEGV));

	const pid_t slow = child({"sleep"});
	int status = 0;
	CHECK(waitpid(slow, &status, WNOHANG) == 0 && waitpid(0, &status, WNOHANG) == 0);
	CHECK(waitpid(-slow, &status, WNOHANG) == -1 && errno == ECHILD); // it leads no group
	CHECK(getpgid(slow) == getpgrp() && getsid(slow) == getsid(0));
	CHECK(kill(slow, 0) == 0 && kill(slow, SIGKILL) == 0 && killed_by(slow, SIGKILL));
	FAILS(kill(slow, 0), ESRCH);
	FAILS(waitpid(slow, nullptr, 0), ECHILD);
	FAILS(waitpid(-1, nullptr, 0x1000), EINVAL);

	rusage before{}, u{}, after{};
	CHECK(getrusage(RUSAGE_CHILDREN, &before) == 0);
	const pid_t busy = child({"spin"});
	CHECK(wait4(busy, &status, 0, &u) == busy && status == 0);
	CHECK(getrusage(RUSAGE_CHILDREN, &after) == 0);
	const auto us = [](const timeval& t) { return t.tv_sec * 1'000'000 + t.tv_usec; };
	CHECK(us(u.ru_utime) >= 190'000 && u.ru_maxrss > 0);
	CHECK(us(after.ru_utime) - us(before.ru_utime) >= 190'000);
}

void words()
{
	Actions a;
	a.open(1, "words", O_WRONLY | O_CREAT | O_TRUNC).chdir("/work");
	const mode_t mask = umask(027);
	const Attributes own(POSIX_SPAWN_SETPGROUP);
	CHECK(code_of(start(kSelf, {"zero", "words", "", "a b"}, &a, &own, {"TOLD=yes"})) == 0);
	(void)umask(mask);
	CHECK(get("words") == "[zero][words][][a b] yes /work 27 1\n");
	std::vector<string> many(3000, "0123456789");
	many.insert(many.begin(), {"spawn", "exit", "3"});
	CHECK(code_of(start(kSelf, many)) == 3);
	many.assign(150'000, "0123456789");
	CHECK(start(kSelf, many) == -1 && g_error == E2BIG);
}

void files()
{
	put("in", "0123456789");
	const int in = open("in", O_RDONLY);
	CHECK(lseek(in, 4, SEEK_SET) == 4);
	const int secret = open("in", O_RDONLY | O_CLOEXEC);
	{ // an offset is a copy; two numbers of one file have one offset
		Actions a;
		a.dup2(in, 0).open(1, "out", O_WRONLY | O_CREAT | O_TRUNC);
		CHECK(code_of(child({"copy"}, &a)) == 0 && get("out") == "456789");
		CHECK(lseek(in, 0, SEEK_CUR) == 4);
		Actions b;
		b.open(1, "out", O_WRONLY | O_CREAT | O_TRUNC).dup2(1, 2);
		CHECK(code_of(child({"both"}, &b)) == 0 && get("out") == "out err out ");
	}
	{ // what is open there
		CHECK(in == 3 && secret == 4);
		CHECK(code_of(child({"open"})) == 0b1111);
		Actions a;
		a.dup2(secret, secret)
		    .close(in)
		    .open(6, "in", O_RDONLY)
		    .open(5, "in", O_RDONLY | O_CLOEXEC);
		CHECK(code_of(child({"open"}, &a)) == 0b1010111);
		Actions b;
		b.close(77); // no error
		CHECK(code_of(child({"open"}, &b)) == 0b1111);
	}
	{ // where a relative name begins
		CHECK(mkdir("d", 0755) == 0);
		put("d/r", "r");
		Actions a;
		a.chdir("d").open(5, "r", O_RDONLY);
		CHECK(code_of(child({"may"}, &a)) == 0);
		const int d = open("d", O_RDONLY | O_DIRECTORY);
		Actions b;
		b.fchdir(d).close(d).open(5, "r", O_RDONLY);
		CHECK(code_of(child({"may"}, &b)) == 0 && close(d) == 0);
	}
	const auto refused = [](const Actions& a, int error) {
		return start(kSelf, {"spawn", "exit", "0"}, &a) == -1 && g_error == error;
	};
	CHECK(refused(Actions().open(1, "none", O_RDONLY), ENOENT));
	CHECK(refused(Actions().dup2(30, 1), EBADF));
	CHECK(refused(Actions().chdir("none"), ENOENT) && refused(Actions().chdir("in"), ENOTDIR));
	CHECK(refused(Actions().fchdir(in), ENOTDIR));
	CHECK(close(in) == 0 && close(secret) == 0);
}

void refusals()
{
	const auto refused = [](const char* path, int error, bool search = false) {
		return start(path, {"x"}, nullptr, nullptr, {}, search) == -1 && g_error == error;
	};
	put("text", "no program\n", 0755);
	put("plain", "#!/system/test/children\n", 0644);
	put("bad", "\177ELF and no more", 0755);
	CHECK(refused("none", ENOENT) && refused("", ENOENT) && refused("/work", EACCES));
	CHECK(refused("plain", EACCES) && refused("text", ENOEXEC) && refused("bad", ENOEXEC));
	CHECK(refused("/system/lib/libroot.so.1", ENOEXEC) || g_error == EACCES);
	CHECK(refused("/bin/none", ENOENT) && refused("none", ENOENT, true));
	Attributes other(POSIX_SPAWN_SETPGROUP);
	CHECK(posix_spawnattr_setpgroup(&other.a, 999'999) == 0);
	CHECK(start(kSelf, {"x"}, nullptr, &other) == -1 && g_error == EPERM);
	Attributes real_time(POSIX_SPAWN_SETSCHEDULER);
	CHECK(posix_spawnattr_setschedpolicy(&real_time.a, SCHED_FIFO) == 0);
	CHECK(start(kSelf, {"x"}, nullptr, &real_time) == -1 && g_error == EPERM);
	FAILS(setsid(), EPERM);
	FAILS(setpgid(0, 1), EPERM);
	CHECK(setpgid(0, 0) == (getpgrp() == getpid() ? 0 : -1));
}

pid_t g_told_pid;
int g_told_code, g_told_status;
void on_child(int, siginfo_t* info, void*)
{
	g_told_pid = info->si_pid;
	g_told_code = info->si_code;
	g_told_status = info->si_status;
}

void signals()
{
	struct sigaction act{}, old{};
	act.sa_sigaction = on_child;
	act.sa_flags = SA_SIGINFO | SA_RESTART;
	CHECK(sigaction(SIGCHLD, &act, &old) == 0);
	pid_t pid = child({"exit", "9"});
	CHECK(soon([&] { return g_told_pid == pid; }));
	CHECK(g_told_code == CLD_EXITED && g_told_status == 9 && code_of(pid) == 9);
	pid = child({"sleep"});
	CHECK(kill(pid, SIGTERM) == 0 && soon([&] { return g_told_pid == pid; }));
	CHECK(g_told_code == CLD_KILLED && g_told_status == SIGTERM && killed_by(pid, SIGTERM));
	act.sa_flags = 0; // it ends a wait
	act.sa_handler = note;
	CHECK(sigaction(SIGUSR1, &act, nullptr) == 0);
	CHECK(sigaction(SIGCHLD, &old, nullptr) == 0);

	const auto up = [](const char* name) {
		(void)unlink(name);
		(void)unlink((string(name) + ".go").c_str());
	};
	const auto is_up = [](const char* name) { return soon([&] { return get(name) == "up"; }); };
	up("s");
	pid = child({"catch", "s"});
	CHECK(is_up("s") && kill(pid, SIGTERM) == 0 && code_of(pid) == 5);
	for (const char* how : {"ignore", "block"}) {
		up("s");
		pid = child({how, "s"});
		CHECK(is_up("s") && kill(pid, SIGTERM) == 0 && kill(pid, SIGWINCH) == 0);
		usleep(200'000);
		CHECK(waitpid(pid, nullptr, WNOHANG) == 0); // it is still there
		put("s.go", "");
		CHECK(*how == 'i' ? code_of(pid) == 7 : killed_by(pid, SIGTERM));
	}

	// What it begins with: ignored here is ignored there, unless it is listed; and the mask.
	CHECK(signal(SIGTERM, SIG_IGN) != SIG_ERR);
	Attributes defaults(POSIX_SPAWN_SETSIGDEF), mask(POSIX_SPAWN_SETSIGMASK);
	sigset_t set{};
	CHECK(sigaddset(&set, SIGTERM) == 0 && posix_spawnattr_setsigdefault(&defaults.a, &set) == 0);
	CHECK(sigemptyset(&set) == 0 && sigaddset(&set, SIGHUP) == 0);
	CHECK(posix_spawnattr_setsigmask(&mask.a, &set) == 0);
	CHECK(code_of(child({"raise", std::to_string(SIGTERM)})) == 99);
	CHECK(killed_by(child({"raise", std::to_string(SIGTERM)}, nullptr, &defaults), SIGTERM));
	pid = child({"sleep"});
	CHECK(kill(pid, SIGTERM) == 0);
	usleep(200'000);
	CHECK(waitpid(pid, nullptr, WNOHANG) == 0 && kill(pid, SIGHUP) == 0 && killed_by(pid, SIGHUP));
	CHECK(signal(SIGTERM, SIG_DFL) == SIG_IGN);
	CHECK(code_of(child({"raise", std::to_string(SIGHUP)}, nullptr, &mask)) == 99);

	// Ignored, there is nothing to wait for but the end of all.
	CHECK(signal(SIGCHLD, SIG_IGN) != SIG_ERR);
	pid = child({"exit", "1"});
	FAILS(waitpid(pid, nullptr, 0), ECHILD);
	CHECK(signal(SIGCHLD, SIG_DFL) == SIG_IGN);
}

long frames()
{
	rusage u{};
	CHECK(getrusage(RUSAGE_SELF, &u) == 0);
	return u.ru_maxrss / 4;
}

void many()
{
	(void)code_of(child({"exit", "0"}));
	long before = frames();
	// The kernel takes its time to give back what they had (D-190). The first round makes what
	// stays.
	const auto settled = [&](long more) {
		return soon([&] { return frames() - before < more; }, 60'000);
	};
	for (int round = 0; round < 2; round++) {
		CHECK(round == 0 || settled(600));
		before = frames();
		std::vector<pid_t> all;
		for (int i = 0; i < 200; i++) {
			all.push_back(i % 4 == 3 ? child({"exit", std::to_string(i)}) : child({"sleep"}));
		}
		for (size_t i = 0; i < all.size(); i++) {
			CHECK(i % 4 == 3 || kill(all[i], SIGTERM) == 0);
		}
		std::vector<bool> seen(all.size());
		const uint64_t end = now_ns() + 60'000'000'000;
		for (size_t left = all.size(); left != 0 && now_ns() < end;) {
			int status = 0;
			const pid_t pid = waitpid(-1, &status, WNOHANG);
			if (pid == 0) {
				usleep(1000);
				continue;
			}
			const auto at = std::ranges::find(all, pid);
			const size_t i = size_t(at - all.begin());
			if (at == all.end() || seen[i]) {
				CHECK(!"a child of ours, once");
				break;
			}
			seen[i] = true;
			left--;
			CHECK(i % 4 == 3 ? WIFEXITED(status) && WEXITSTATUS(status) == int(i)
			                 : WIFSIGNALED(status) && WTERMSIG(status) == SIGTERM);
		}
		if (std::ranges::count(seen, true) != 200) {
			CHECK(!"all 200 were reported");
			return;
		}
	}
	CHECK(settled(100));
}

// Nothing is left of a program that was not started.
void undo()
{
	Actions none;
	none.open(1, "none", O_RDONLY);
	const auto failing = [&] {
		for (int i = 0; i < 100; i++) {
			CHECK(start(kSelf, {"x"}, &none) == -1 && start("text", {"x"}) == -1);
		}
	};
	failing();
	const long before = frames();
	failing();
	CHECK(frames() - before < 20);

	// The last thing that can fail: there is no domain left. By then all else is there.
	std::vector<uint64_t> domains;
	const auto fill = [&] {
		for (;;) {
			const kaos_sysret d = kaos_syscall(KAOS_SYS_DOMAIN_CREATE, 0, 0, 0, 0, 0, 0);
			if (d.status != KAOS_OK) {
				return;
			}
			domains.push_back(d.r1);
		}
	};
	int failed = 0;
	const auto no_domain = [&] {
		for (int i = 0; i < 50; i++) {
			fill();
			const pid_t pid = start(kSelf, {"spawn", "exit", "0"});
			failed += pid < 0 && g_error == ENOMEM ? 1 : 0;
			CHECK(pid < 0 ? g_error == ENOMEM : code_of(pid) == 0); // one had just ended
		}
	};
	domains.reserve(4096);
	no_domain();
	const long there = frames();
	const size_t held = domains.size();
	failed = 0;
	no_domain();
	CHECK(failed > 40);
	CHECK(frames() - there < 20 + 10 * long(domains.size() - held));
	for (const uint64_t d : domains) {
		(void)kaos_syscall(KAOS_SYS_CAP_CLOSE, d, 1, 0, 0, 0, 0);
	}
	CHECK(soon(
	    [] {
		    const pid_t pid = start(kSelf, {"spawn", "exit", "0"});
		    return pid > 0 && code_of(pid) == 0;
	    },
	    30'000));
	FAILS(waitpid(-1, nullptr, 0), ECHILD);
}

void group()
{
	for (const char* log : {"g1", "g2"}) {
		(void)unlink(log);
		(void)unlink((string(log) + ".up").c_str());
	}
	const Attributes own(POSIX_SPAWN_SETPGROUP);
	const pid_t one = child({"chain", "1", "g1"}, nullptr, &own);
	const pid_t two = child({"chain", "1", "g2"}, nullptr, &own);
	Attributes joins(POSIX_SPAWN_SETPGROUP);
	CHECK(posix_spawnattr_setpgroup(&joins.a, one) == 0);
	const pid_t third = child({"sleep"}, nullptr, &joins);
	CHECK(getpgid(one) == one && getpgid(third) == one && getpgid(two) == two);
	CHECK(setpgid(one, one) == 0);
	FAILS(setpgid(one, two), EACCES);
	for (const char* log : {"g1.up", "g2.up"}) {
		CHECK(soon([&] { return get(log) == "x"; }));
	}
	CHECK(kill(-one, SIGINT) == 0 && killed_by(third, SIGINT));
	const auto all = [](const char* log) {
		string text = get(log);
		std::ranges::sort(text);
		return text;
	};
	CHECK(soon([&] { return all("g1") == "1234"; }));
	CHECK(waitpid(-one, nullptr, 0) == one);
	CHECK(waitpid(two, nullptr, WNOHANG) == 0 && get("g2") == "(no file)");
	CHECK(killpg(two, SIGINT) == 0 && code_of(two) == 0 && all("g2") == "1234");
	FAILS(kill(-one, 0), ESRCH);
}

void rights()
{
	CHECK(code_of(child({"slots"})) == 0);
	// The first thread's priority: the spawner's, 19 at most, or what the attributes say.
	const thread_id me = find_thread(nullptr);
	CHECK(code_of(child({"priority"})) == B_NORMAL_PRIORITY);
	CHECK(set_thread_priority(me, 5) == B_NORMAL_PRIORITY && code_of(child({"priority"})) == 5);
	CHECK(set_thread_priority(me, 40) == 5 && code_of(child({"priority"})) == 19);
	CHECK(set_thread_priority(me, B_NORMAL_PRIORITY) == 40);
	Attributes given(POSIX_SPAWN_SETSCHEDPARAM);
	const sched_param p = {.sched_priority = 33};
	CHECK(posix_spawnattr_setschedparam(&given.a, &p) == 0 &&
	      code_of(child({"priority"}, nullptr, &given)) == 33);
}

void scripts()
{
	const auto says = [](const string& path, const Words& words, bool search = false) {
		Actions a;
		a.open(1, "said", O_WRONLY | O_CREAT | O_TRUNC);
		const pid_t pid = start(path, words, &a, nullptr, {"TOLD=x"}, search);
		return pid > 0 && code_of(pid) == 0 ? get("said") : std::strerror(g_error);
	};
	put("one", "#!/bin/sh\nrest\n", 0755);
	put("two", "#! /usr/bin/sh  -x y \nrest\n", 0755);
	CHECK(says("./one", {"zero", "a", "b"}) == "{/bin/sh}{./one}{a}{b}");
	CHECK(says("two", {"zero", "a"}) == "{/usr/bin/sh}{-x y}{two}{a}");
	CHECK(says("two", {}) == "{/usr/bin/sh}{-x y}{two}");
	string before = "/bin/sh";
	for (int i = 1; i <= 5; i++) { // an interpreter that is a script, and so on
		const string name = kTop + "/level" + std::to_string(i);
		put(name, "#!" + before + "\n", 0755);
		before = name;
	}
	CHECK(says("level2", {"z"}) == "{/bin/sh}{" + kTop + "/level1}{level2}");
	CHECK(says("level4", {"z"}).starts_with("{/bin/sh}"));
	CHECK(start("level5", {"z"}) == -1 && g_error == ELOOP);
	put("long", "#!/bin/sh " + string(250, 'x') + "\n", 0755);
	CHECK(start("long", {"z"}) == -1 && g_error == ENOEXEC);
	// posix_spawnp: by the parent's PATH; a text is the shell's.
	const string path = getenv("PATH") != nullptr ? getenv("PATH") : "";
	CHECK(setenv("PATH", ("/none:" + kTop + ":/system/bin").c_str(), 1) == 0);
	CHECK(says("one", {"z"}, true) == "{/bin/sh}{" + kTop + "/one}");
	CHECK(says("text", {"z", "a"}, true) == "{/system/bin/sh}{" + kTop + "/text}{a}");
	CHECK(says("sh", {"sh", "q"}, true) == "{sh}{q}");
	CHECK(start("plain", {"z"}, nullptr, nullptr, {}, true) == -1 && g_error == EACCES);
	CHECK(setenv("PATH", path.c_str(), 1) == 0);

	CHECK(system(nullptr) == 1);
	const int s = system("exit 12");
	CHECK(WIFEXITED(s) && WEXITSTATUS(s) == 12 && system("ignored") == 0);
}

void session()
{
	(void)unlink("later");
	CHECK(code_of(child({"session", "later"})) == 0); // and with it its children would end
	CHECK(soon([] { return get("later") == "alive"; }));
}

void speed()
{
	uint64_t best = UINT64_MAX, all = 0;
	constexpr int kTimes = 40;
	for (int i = 0; i < kTimes; i++) {
		const uint64_t from = now_ns();
		CHECK(code_of(child({"exit", "0"})) == 0);
		const uint64_t took = now_ns() - from;
		best = std::min(best, took);
		all += took;
	}
	std::printf("children: a program that does nothing: %u us, at best %u us\n",
	            unsigned(all / kTimes / 1000), unsigned(best / 1000));
}

} // namespace

int main(int argc, char** argv)
{
	if (argc > 0 && string(argv[0]).ends_with("sh")) {
		return as_shell(argc, argv);
	}
	if (argc > 1 && string(argv[1]) == "plain") { // a service without `grant domain-factory`
		const Attributes a(POSIX_SPAWN_SETSID);
		const bool ok = start(kSelf, {"spawn", "exit", "0"}, nullptr, &a) == -1 && g_error == EPERM;
		std::printf("children: plain=%s\n", ok ? "ok" : "FAIL");
		return ok ? 0 : 1;
	}
	if (argc > 1 && string(argv[1]) != "only") {
		return as_child(argc, argv);
	}
	struct stat st{};
	CHECK(soon([&] { return stat("/work", &st) == 0; }, 60'000));
	CHECK(mkdir(kTop.c_str(), 0755) == 0 && chdir(kTop.c_str()) == 0);
	string wrong; // the controls ask for all of it
	struct Part {
		const char* name;
		void (*run)();
	};
	for (const Part& part : {Part{"ends", ends},
	                         {"words", words},
	                         {"files", files},
	                         {"refusals", refusals},
	                         {"signals", signals},
	                         {"undo", undo},
	                         {"rights", rights},
	                         {"group", group},
	                         {"scripts", scripts},
	                         {"session", session},
	                         {"many", many},
	                         {"speed", speed}}) {
		if (argc > 2 && string(argv[2]) != part.name) {
			continue;
		}
		const int before = g_bad;
		part.run();
		std::printf("children: %s=%s\n", part.name, g_bad == before ? "ok" : "wrong");
		wrong += g_bad == before ? "" : string(" ") + part.name;
		std::fflush(stdout);
	}
	if (!wrong.empty()) {
		std::printf("children: parts that went wrong:%s\n", wrong.c_str());
	}
	std::printf("children: selftest=%s\n", g_bad == 0 ? "ok" : "FAIL");
	return g_bad == 0 ? 0 : 1;
}
