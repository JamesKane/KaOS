// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The environment: a copy of the startup block's, which programs may change, also through
// `environ`.
#include "root.hpp"

#include <stdlib.h>
#include <string.h>
#include <unistd.h>

using namespace kaos::root;

extern "C" char** environ;
constinit char** environ = nullptr;

namespace {

constinit Lock g_lock;
constinit char** g_table = nullptr; // `environ` when it is ours, and its room
constinit size_t g_room = 0;
constinit char** g_owned = nullptr; // strings that setenv made: freed when they are replaced
constinit size_t g_owned_count = 0;

size_t count()
{
	size_t n = 0;
	while (environ != nullptr && environ[n] != nullptr) {
		n++;
	}
	return n;
}

char** find(const char* name, size_t length)
{
	for (char** e = environ; e != nullptr && *e != nullptr; e++) {
		if (strncmp(*e, name, length) == 0 && (*e)[length] == '=') {
			return e;
		}
	}
	return nullptr;
}

bool valid(const char* name)
{
	return name != nullptr && *name != 0 && strchr(name, '=') == nullptr;
}

void let_go(char* text)
{
	for (size_t i = 0; i < g_owned_count; i++) {
		if (g_owned[i] == text) {
			g_owned[i] = g_owned[--g_owned_count];
			free(text);
			return;
		}
	}
}

bool own(char* text)
{
	auto** const more = static_cast<char**>(realloc(g_owned, (g_owned_count + 1) * sizeof(char*)));
	if (more == nullptr) {
		return false;
	}
	g_owned = more;
	g_owned[g_owned_count++] = text;
	return true;
}

// `text` is NAME=value, for a name of `length`.
bool put(char* text, size_t length)
{
	if (char** const e = find(text, length); e != nullptr) {
		char* const old = *e;
		*e = text;
		let_go(old);
		return true;
	}
	const size_t n = count();
	if (environ != g_table || n + 2 > g_room) {
		const size_t room = 2 * n + 16;
		auto** const table = static_cast<char**>(calloc(room, sizeof(char*)));
		if (table == nullptr) {
			return false;
		}
		for (size_t i = 0; i < n; i++) {
			table[i] = environ[i];
		}
		free(g_table);
		g_table = environ = table;
		g_room = room;
	}
	environ[n] = text;
	environ[n + 1] = nullptr;
	return true;
}

} // namespace

bool kaos::root::environ_start()
{
	const uint32_t n = g_team.startup.header().envc;
	for (uint32_t i = 0; i < n; i++) {
		const char* const from = g_team.startup.variable(i);
		const char* const equals = strchr(from, '=');
		if (equals == nullptr) {
			continue;
		}
		char* const text = strdup(from);
		if (text == nullptr) {
			return false;
		}
		if (!own(text)) {
			free(text);
			return false;
		}
		if (!put(text, static_cast<size_t>(equals - from))) {
			return false;
		}
	}
	return true;
}

extern "C" {

char* getenv(const char* name) noexcept
{
	if (!valid(name)) {
		return nullptr;
	}
	const Hold l(g_lock);
	const size_t length = strlen(name);
	char** const e = find(name, length);
	return e != nullptr ? *e + length + 1 : nullptr;
}

int setenv(const char* name, const char* value, int overwrite) noexcept
{
	if (!valid(name)) {
		return fail(EINVAL);
	}
	const Hold l(g_lock);
	const size_t length = strlen(name), size = strlen(value) + 1;
	if (overwrite == 0 && find(name, length) != nullptr) {
		return 0;
	}
	auto* const text = static_cast<char*>(malloc(length + 1 + size));
	if (text == nullptr) {
		return fail(ENOMEM);
	}
	memcpy(text, name, length);
	text[length] = '=';
	memcpy(text + length + 1, value, size);
	if (!own(text)) {
		free(text);
		return fail(ENOMEM);
	}
	if (!put(text, length)) {
		let_go(text);
		return fail(ENOMEM);
	}
	return 0;
}

// The caller's own string becomes part of the environment.
int putenv(char* text) noexcept
{
	const char* const equals = strchr(text, '=');
	if (equals == nullptr) {
		return unsetenv(text);
	}
	const Hold l(g_lock);
	return put(text, static_cast<size_t>(equals - text)) ? 0 : fail(ENOMEM);
}

int unsetenv(const char* name) noexcept
{
	if (!valid(name)) {
		return fail(EINVAL);
	}
	const Hold l(g_lock);
	const size_t length = strlen(name);
	while (char** e = find(name, length)) {
		char* const old = *e;
		for (; *e != nullptr; e++) {
			e[0] = e[1];
		}
		let_go(old);
	}
	return 0;
}

int clearenv(void) noexcept
{
	const Hold l(g_lock);
	if (environ != nullptr) {
		*environ = nullptr;
	}
	while (g_owned_count != 0) {
		free(g_owned[--g_owned_count]);
	}
	return 0;
}

} // extern "C"
