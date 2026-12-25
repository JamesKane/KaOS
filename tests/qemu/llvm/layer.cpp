// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What libc.a wants of libroot's layer (LLD-10.1 §4.1), when LLVM's tests are linked with it: the
// same calls, made of libroot's public ones. main() shows what fails, and holds it against
// known.txt: a test that is named there must fail.
#include <errno.h>
#include <fcntl.h>
#include <kaos/abi/calls.h>
#include <kaos/abi/status.h>
#include <kaos/abi/syscall.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <sys/random.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>

void run_tests(int argc, char** argv, char** envp); // death.cpp, which sees LLVM's headers

namespace {

int64_t answer(int64_t n)
{
	return n < 0 ? errno : n; // errors are negative
}

kaos_sysret call(uint64_t number, const uint32_t* word, uint64_t a, uint64_t b = 0)
{
	return kaos_syscall(number, reinterpret_cast<uintptr_t>(word), a, b, 0, 0, 0);
}

struct Known {
	std::string name{};
	bool failed = false;
};
std::vector<Known> g_known;
std::string g_line, g_said; // what a test says is shown when it fails
int g_failed, g_wrong, g_passed;

void end_of_line()
{
	const size_t at = g_line.find("] ");
	const std::string name = at == std::string::npos ? "" : g_line.substr(at + 2);
	if (g_line.compare(0, 6, "[ RUN ") == 0) {
		g_said.clear();
	} else if (g_line.compare(0, 9, "[       O") == 0) {
		g_passed++;
	} else if (g_line.compare(0, 9, "[  FAILED") == 0) {
		g_failed++;
		bool known = false;
		for (Known& k : g_known) {
			if (k.name == name) {
				k.failed = known = true;
			}
		}
		if (!known) {
			g_wrong++;
			printf("llvm-libc: wrong: %s\n%.1500s", name.c_str(), g_said.c_str());
			fflush(stdout);
		}
	} else {
		g_said += "llvm-libc:   " + g_line + "\n";
	}
	g_line.clear();
}

} // namespace

extern "C" {

int64_t kaos_root_read(int fd, void* data, size_t size)
{
	return answer(read(fd, data, size));
}

int64_t kaos_root_write(int fd, const void* data, size_t size)
{
	if (fd != STDERR_FILENO) {
		return answer(write(fd, data, size));
	}
	for (size_t i = 0; i < size; i++) {
		if (const char c = static_cast<const char*>(data)[i]; c != '\n') {
			g_line += c;
		} else {
			end_of_line();
		}
	}
	return static_cast<int64_t>(size);
}

int64_t kaos_root_seek(int fd, int64_t offset, int whence)
{
	return answer(lseek(fd, offset, whence));
}

int kaos_root_open(const char* path, int flags, unsigned mode)
{
	return static_cast<int>(answer(open(path, flags, mode)));
}

int kaos_root_close(int fd)
{
	return static_cast<int>(answer(close(fd)));
}

int kaos_root_clock_gettime(int clock, struct timespec* out)
{
	return static_cast<int>(answer(clock_gettime(clock, out)));
}

void kaos_root_random(void* out, size_t size)
{
	if (getrandom(out, size, 0) != static_cast<ssize_t>(size)) {
		abort();
	}
}

int kaos_root_futex_wait(const uint32_t* word, uint32_t expected, const struct timespec* limit,
                         bool realtime)
{
	uint64_t until = UINT64_MAX;
	if (limit != nullptr) {
		struct timespec now{}, on{};
		(void)clock_gettime(CLOCK_MONOTONIC, &now);
		(void)clock_gettime(realtime ? CLOCK_REALTIME : CLOCK_MONOTONIC, &on);
		const int64_t left = (limit->tv_sec - on.tv_sec) * 1000000000 + limit->tv_nsec - on.tv_nsec;
		until =
		    static_cast<uint64_t>(now.tv_sec * 1000000000 + now.tv_nsec + (left > 0 ? left : 0));
	}
	const uint64_t s = call(KAOS_SYS_ADDR_WAIT, word, expected, until).status;
	return s == KAOS_OK || s == KAOS_WOULD_BLOCK ? 0 : s == KAOS_TIMED_OUT ? ETIMEDOUT : EINTR;
}

int kaos_root_futex_wake(const uint32_t* word, uint32_t count)
{
	return static_cast<int>(call(KAOS_SYS_ADDR_WAKE, word, count == UINT32_MAX ? 0 : count).r1);
}

} // extern "C"

int main(int argc, char** argv)
{
	FILE* const f = fopen("/system/test/llvm-libc.known", "r");
	if (f == nullptr) {
		printf("llvm-libc: no list of what is known\n");
		return 1;
	}
	char line[300];
	while (fgets(line, sizeof line, f) != nullptr) {
		if (line[0] != '#' && line[0] != '\n') {
			g_known.push_back({std::string(line, strcspn(line, " \n"))});
		}
	}
	(void)fclose(f);
	struct stat st{};
	for (int i = 0; i < 600 && stat("/work", &st) != 0; i++) {
		usleep(100'000);
	}
	if (mkdir("/work/llvm", 0755) != 0 || chdir("/work/llvm") != 0 ||
	    mkdir("testdata", 0755) != 0) {
		printf("llvm-libc: no directory: %s\n", strerror(errno));
		return 1;
	}
	run_tests(argc, argv, environ);
	for (const Known& k : g_known) {
		if (!k.failed) {
			printf("llvm-libc: wrong: %s is in the list, and does not fail\n", k.name.c_str());
			g_wrong++;
		}
	}
	printf("llvm-libc: %d passed, %d failed, %d wrong\n", g_passed, g_failed, g_wrong);
	printf("llvm-libc: selftest=%s\n", g_wrong == 0 && g_passed > 1000 ? "ok" : "FAIL");
	return g_wrong == 0 ? 0 : 1;
}
