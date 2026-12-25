// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The driver of FreeBSD's own tests of libc, libm and the threads (LLD-10.1 §8). Without arguments
// it starts itself for each case, in a new directory of the KFS volume, and holds the outcome
// against known.txt: a case that is named there must fail, so that the list never grows old.
#include <atf-c.h>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <ftw.h>
#include <signal.h>
#include <spawn.h>
#include <string>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace {

constexpr int kFailed = 1, kSkipped = 77; // a case's exit codes
constexpr int kSeconds = 60;
constexpr const char* kSaid =
    "/work/suite/said"; // what a case says, for the console if it is wrong

suite_file* g_files;

// ---- In a case's process ------------------------------------------------------------------------

bool g_bad; // something failed

void say(const char* what, const char* format, va_list args)
{
	char text[600];
	(void)std::vsnprintf(text, sizeof text, format, args);
	std::printf("%s: %s\n", what, text);
	std::fflush(stdout);
}
#define SAY(what, format)                                                                          \
	do {                                                                                           \
		va_list args_;                                                                             \
		va_start(args_, format);                                                                   \
		say(what, format, args_);                                                                  \
		va_end(args_);                                                                             \
	} while (false)

[[noreturn]] void over()
{
	std::fflush(stdout);
	_exit(g_bad ? kFailed : 0);
}
void failed(bool fatal)
{
	g_bad = true;
	if (fatal) {
		over();
	}
}
// How it is going to end: the parent reads it.
void expect_end(int code)
{
	const int fd = open("/work/suite/expected", O_WRONLY | O_CREAT | O_TRUNC, 0644);
	const std::string text = std::to_string(code);
	(void)!write(fd, text.data(), text.size());
	(void)close(fd);
}

int run_case(const char* file, const char* name)
{
	std::vector<atf_tc_t*> cases;
	atf_tp_t tp{&cases};
	for (const suite_file* f = g_files; f != nullptr; f = f->next) {
		if (std::strcmp(f->name, file) == 0) {
			f->add(&tp);
		}
	}
	for (atf_tc_t* const c : cases) {
		if (std::strcmp(c->name, name) == 0) {
			if (c->head != nullptr) {
				c->head(c);
			}
			c->body(c);
			over();
		}
	}
	std::printf("there is no such case\n");
	return kFailed;
}

// ---- In the first process -----------------------------------------------------------------------

struct Known {
	std::string name{};
	bool either = false; // `?name`: it depends on who runs first
	bool seen = false;
};

std::vector<Known> read_known(const char* path)
{
	std::vector<Known> known;
	std::FILE* const f = std::fopen(path, "r");
	char line[400];
	while (f != nullptr && std::fgets(line, sizeof line, f) != nullptr) {
		if (line[0] != '#' && line[0] != '\n') {
			const bool either = line[0] == '?';
			known.push_back(
			    {std::string(line + either, std::strcspn(line + either, " \n")), either});
		}
	}
	if (f != nullptr) {
		std::fclose(f);
	}
	return known;
}

int remove_one(const char* path, const struct stat*, int, struct FTW*)
{
	(void)chmod(path, 0700);
	return remove(path);
}

double now()
{
	timespec t{};
	(void)clock_gettime(CLOCK_MONOTONIC, &t);
	return double(t.tv_sec) + double(t.tv_nsec) / 1e9;
}

void show_said()
{
	std::FILE* const f = std::fopen(kSaid, "r");
	char line[400];
	for (int i = 0; f != nullptr && i < 8 && std::fgets(line, sizeof line, f) != nullptr; i++) {
		line[std::strcspn(line, "\n")] = 0;
		std::printf("suite:   %s\n", line);
	}
	if (f != nullptr) {
		std::fclose(f);
	}
}

// The end of a case: what wait() says, or -1 for one that took too long.
int run_child(const char* self, const char* file, const char* name)
{
	const char* const argv[] = {self, file, name, nullptr};
	pid_t pid = 0;
	posix_spawnattr_t attr;
	sigset_t all;
	(void)sigfillset(&all);
	(void)posix_spawnattr_init(&attr);
	(void)posix_spawnattr_setsigdefault(&attr, &all);
	(void)posix_spawnattr_setpgroup(&attr, 0);
	(void)posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETPGROUP);
	posix_spawn_file_actions_t files;
	(void)posix_spawn_file_actions_init(&files);
	(void)posix_spawn_file_actions_addopen(&files, 1, kSaid,
	                                       O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
	(void)posix_spawn_file_actions_adddup2(&files, 1, 2);
	const int e = posix_spawn(&pid, self, &files, &attr, const_cast<char* const*>(argv), environ);
	(void)posix_spawnattr_destroy(&attr);
	(void)posix_spawn_file_actions_destroy(&files);
	if (e != 0) {
		std::printf("suite:   cannot start: %s\n", std::strerror(e));
		return kFailed * 256; // as an exit status
	}
	int status = 0;
	const double until = now() + kSeconds;
	useconds_t pause = 500;
	while (waitpid(pid, &status, WNOHANG) == 0) {
		if (now() > until) {
			(void)kill(-pid, SIGKILL);
			(void)waitpid(pid, &status, 0);
			return -1;
		}
		(void)usleep(pause);
		pause = pause < 20'000 ? pause * 2 : pause;
	}
	return status;
}

int run_all(const char* self, const char* known_path, const char* only)
{
	std::vector<Known> known = read_known(known_path);
	const std::string top = "/work/suite";
	struct stat st{};
	for (int i = 0; i < 600 && stat("/work", &st) != 0; i++) {
		usleep(100'000);
	}
	if (mkdir(top.c_str(), 0755) != 0) {
		std::printf("suite: no directory: %s\n", std::strerror(errno));
		return 1;
	}
	int counts[4]{}; // passed, skipped, known, wrong
	for (const suite_file* f = g_files; f != nullptr; f = f->next) {
		std::vector<atf_tc_t*> cases;
		atf_tp_t tp{&cases};
		f->add(&tp);
		for (const atf_tc_t* const c : cases) {
			const std::string name = std::string(f->name) + ":" + c->name;
			if (only != nullptr && name.find(only) == std::string::npos) {
				continue;
			}
			const std::string outer = top + "/case", dir = outer + "/in";
			(void)unlink((top + "/expected").c_str());
			if (mkdir(outer.c_str(), 0755) != 0 || mkdir(dir.c_str(), 0755) != 0 ||
			    chdir(dir.c_str()) != 0) {
				std::printf("suite: no directory for %s: %s\n", name.c_str(), std::strerror(errno));
				return 1;
			}
			(void)setenv("PWD", dir.c_str(), 1);
			const int status = run_child(self, f->name, c->name);
			(void)chdir(top.c_str());
			(void)nftw(outer.c_str(), remove_one, 10, FTW_DEPTH | FTW_PHYS);
			char expected[16]{};
			if (const int fd = open("expected", O_RDONLY); fd >= 0) {
				(void)!read(fd, expected, sizeof expected - 1);
				(void)close(fd);
			}
			// An expected end: a signal, or any end that is not a success.
			const int end = expected[0] != 0 ? std::atoi(expected) : 0;
			const bool skipped = WIFEXITED(status) && WEXITSTATUS(status) == kSkipped;
			const bool passed =
			    status != -1 && (expected[0] == 0 ? status == 0
				                 : end > 0        ? WIFSIGNALED(status) && WTERMSIG(status) == end
				                                  : status != 0);
			Known* k = nullptr;
			for (Known& each : known) {
				k = each.name == name ? &each : k;
			}
			if (k != nullptr) {
				k->seen = true;
			}
			const int kind = skipped                     ? 1
			                 : k != nullptr && k->either ? 2
			                 : passed != (k != nullptr)  ? (passed ? 0 : 2)
			                                             : 3;
			counts[kind]++;
			if (kind == 3) {
				char how[40];
				(void)std::snprintf(how, sizeof how,
				                    passed                ? "it passes, and is in the list"
				                    : status == -1        ? "it takes too long"
				                    : WIFSIGNALED(status) ? "signal %d"
				                                          : "code %d",
				                    WIFSIGNALED(status) ? WTERMSIG(status) : WEXITSTATUS(status));
				std::printf("suite: wrong: %s: %s\n", name.c_str(), how);
				show_said();
			}
			std::fflush(stdout);
		}
	}
	for (const Known& each : known) {
		if (!each.seen && only == nullptr) {
			std::printf("suite: wrong: %s is in the list, and there is no such case\n",
			            each.name.c_str());
			counts[3]++;
		}
	}
	std::printf("suite: %d passed, %d skipped, %d known, %d wrong\n", counts[0], counts[1],
	            counts[2], counts[3]);
	std::printf("suite: selftest=%s\n", counts[3] == 0 && counts[0] > 0 ? "ok" : "FAIL");
	return counts[3] == 0 ? 0 : 1;
}

} // namespace

extern "C" {

void suite_register(suite_file* file)
{
	suite_file** at = &g_files;
	while (*at != nullptr && std::strcmp((*at)->name, file->name) < 0) {
		at = &(*at)->next;
	}
	file->next = *at;
	*at = file;
}
void suite_add(atf_tp_t* tp, atf_tc_t* tc)
{
	static_cast<std::vector<atf_tc_t*>*>(tp->files)->push_back(tc);
}

void suite_failed(const char* file, int line, bool fatal, const char* format, ...)
{
	const std::string where = std::string(file) + ".c:" + std::to_string(line);
	SAY(where.c_str(), format);
	failed(fatal);
}
void atf_tc_fail(const char* format, ...)
{
	SAY("failed", format);
	failed(true);
	over();
}
void atf_tc_fail_nonfatal(const char* format, ...)
{
	SAY("failed", format);
	failed(false);
}
void atf_tc_fail_check(const char*, size_t, const char* format, ...)
{
	SAY("failed", format);
	failed(false);
}
void atf_tc_skip(const char* format, ...)
{
	SAY("skipped", format);
	std::fflush(stdout);
	_exit(kSkipped);
}
void atf_tc_pass(void)
{
	over();
}
// What fails on FreeBSD need not fail here: known.txt alone says what does.
void atf_tc_expect_pass(void)
{
}
void atf_tc_expect_fail(const char*, ...)
{
}
void atf_tc_expect_death(const char* why, ...)
{
	if (std::strstr(why, "bugs.freebsd.org") == nullptr) {
		expect_end(-1);
	}
}
void atf_tc_expect_signal(int signal, const char*, ...)
{
	expect_end(signal);
}
void atf_tc_set_md_var(atf_tc_t*, const char*, const char*, ...)
{
}
const char* atf_tc_get_config_var(const atf_tc_t*, const char*)
{
	return "";
}
bool atf_utils_create_file(const char* path, const char* format, ...)
{
	std::FILE* const f = std::fopen(path, "w");
	if (f == nullptr) {
		atf_tc_fail("cannot make %s", path);
	}
	va_list args;
	va_start(args, format);
	(void)std::vfprintf(f, format, args);
	va_end(args);
	return std::fclose(f) == 0;
}

} // extern "C"

int main(int argc, char** argv)
{
	if (argc == 3) {
		return run_case(argv[1], argv[2]);
	}
	return run_all(argv[0], "/system/test/suite.known", std::getenv("SUITE_ONLY"));
}
