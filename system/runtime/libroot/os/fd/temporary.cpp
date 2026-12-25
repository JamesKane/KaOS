// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Files and directories with a name that nobody else has (LLD-10.1 §4.1).
#include "open_file.hpp"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace kaos::root;

namespace {

constexpr uint32_t kTries = 100;

// Replaces the X at the end, six at least, by letters, until `make` takes the name. What it
// answered, or EEXIST after too many tries.
template <class Make> int with_name(char* pattern, Make make)
{
	static constexpr char kLetters[] =
	    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
	char* const end = pattern + strlen(pattern);
	char* begin = end;
	while (begin != pattern && begin[-1] == 'X') {
		begin--;
	}
	if (end - begin < 6) {
		return EINVAL;
	}
	int r = EEXIST;
	for (uint32_t i = 0; i < kTries && r == EEXIST; i++) {
		for (char* c = begin; c != end; c++) {
			*c = kLetters[arc4random_uniform(sizeof kLetters - 1)];
		}
		r = make(pattern);
	}
	return r;
}

int make_file(char* pattern, int flags)
{
	constexpr int kKept = O_APPEND | O_CLOEXEC | O_SYNC | O_DSYNC;
	if ((flags & ~(kKept | O_ACCMODE)) != 0) {
		return EINVAL;
	}
	return with_name(pattern, [&](const char* path) {
		return kaos_root_open(path, O_RDWR | O_CREAT | O_EXCL | (flags & kKept), 0600);
	});
}

} // namespace

extern "C" {

int mkstemp(char* pattern) noexcept
{
	return mkostemp(pattern, 0);
}
int mkostemp(char* pattern, int flags) noexcept
{
	const int fd = make_file(pattern, flags);
	return fd >= 0 ? fd : fail(fd);
}
char* mkdtemp(char* pattern) noexcept
{
	const int r = with_name(pattern, [](const char* path) {
		const int was = errno;
		const int made = mkdir(path, 0700) == 0 ? 0 : errno;
		errno = was;
		return made;
	});
	if (r != 0) {
		errno = r;
		return nullptr;
	}
	return pattern;
}

FILE* tmpfile(void) noexcept
{
	const char* const wanted = getenv("TMPDIR");
	int fd = ENOENT;
	for (const char* const where : {wanted, "/tmp", "/var/tmp"}) {
		char path[PATH_MAX];
		if (where == nullptr || snprintf(path, sizeof path, "%s/tmp.XXXXXXXXXX", where) >=
		                            static_cast<int>(sizeof path)) {
			continue;
		}
		fd = make_file(path, 0);
		if (fd >= 0) {
			(void)unlink(path); // it lives until it is closed
			break;
		}
	}
	if (fd < 0) {
		errno = fd;
		return nullptr;
	}
	FILE* const file = fdopen(fd, "w+");
	if (file == nullptr) {
		(void)kaos_root_close(fd);
	}
	return file;
}

char* tmpnam(char* out) noexcept
{
	static char own[L_tmpnam];
	char* const name = out != nullptr ? out : own;
	(void)strlcpy(name, "/tmp/tmp.XXXXXXXXXX", L_tmpnam);
	const int r = with_name(name, [](const char* path) {
		struct stat st{};
		return lstat(path, &st) == 0 ? EEXIST : 0;
	});
	return r == 0 ? name : nullptr;
}

} // extern "C"
