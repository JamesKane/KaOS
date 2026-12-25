// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// popen and pclose (LLD-10.4 §4.5): a shell, and one end of a pipe to it.
#include "../root.hpp"

#include <fcntl.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace kaos::root;

extern char** environ;

namespace {

struct Opened {
	FILE* stream;
	pid_t pid;
	Opened* next;
};
constinit Lock g_lock;
constinit Opened* g_opened = nullptr;

// `mine` and `theirs` are ends of one pipe; `as`: the child's 0 or 1. The other end closes itself.
int start_shell(const char* command, int theirs, int as, pid_t& pid)
{
	posix_spawn_file_actions_t actions;
	int r = posix_spawn_file_actions_init(&actions);
	if (r != 0) {
		return r;
	}
	r = posix_spawn_file_actions_adddup2(&actions, theirs, as);
	if (r == 0) {
		char name[] = "sh", option[] = "-c", end[] = "--";
		char* const argv[] = {name, option, end, const_cast<char*>(command), nullptr};
		r = posix_spawn(&pid, "/system/bin/sh", &actions, nullptr, argv, environ);
	}
	(void)posix_spawn_file_actions_destroy(&actions);
	return r;
}

} // namespace

extern "C" {

FILE* popen(const char* command, const char* mode) noexcept
{
	const bool read = mode != nullptr && mode[0] == 'r';
	const char* const rest = mode != nullptr && mode[0] != 0 ? mode + 1 : "?";
	if (command == nullptr || (!read && (mode == nullptr || mode[0] != 'w')) ||
	    (*rest != 0 && strcmp(rest, "e") != 0)) {
		errno = EINVAL;
		return nullptr;
	}
	auto* const o = static_cast<Opened*>(malloc(sizeof(Opened)));
	int ends[2];
	if (o == nullptr || pipe2(ends, O_CLOEXEC) != 0) {
		free(o);
		return nullptr;
	}
	const int mine = ends[read ? 0 : 1], theirs = ends[read ? 1 : 0];
	o->stream = fdopen(mine, read ? "r" : "w");
	int r = o->stream != nullptr ? 0 : errno;
	if (r == 0) {
		r = start_shell(command, theirs, read ? STDOUT_FILENO : STDIN_FILENO, o->pid);
	}
	(void)close(theirs);
	if (r != 0) {
		(void)(o->stream != nullptr ? fclose(o->stream) : close(mine));
		free(o);
		errno = r;
		return nullptr;
	}
	if (*rest == 0) {
		(void)fcntl(mine, F_SETFD, 0);
	}
	FILE* const stream = o->stream;
	const Hold l(g_lock);
	o->next = g_opened;
	g_opened = o;
	return stream;
}

int pclose(FILE* stream) noexcept
{
	Opened* o = nullptr;
	{
		const Hold l(g_lock);
		for (Opened** at = &g_opened; *at != nullptr; at = &(*at)->next) {
			if ((*at)->stream == stream) {
				o = *at;
				*at = o->next;
				break;
			}
		}
	}
	if (o == nullptr) {
		return fail(ECHILD);
	}
	(void)fclose(stream);
	int status = 0;
	pid_t r = 0;
	while ((r = waitpid(o->pid, &status, 0)) < 0 && errno == EINTR) {
	}
	free(o);
	return r < 0 ? -1 : status;
}

} // extern "C"
