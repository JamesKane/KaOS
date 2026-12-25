// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What <stdio.h> has beyond LLVM libc's functions, made of them.
#include "root.hpp"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

using namespace kaos::root;

namespace {

// A FILE over memory that is the caller's (fmemopen), or that grows (open_memstream).
struct Memory {
	char* data = nullptr;
	size_t room = 0;
	size_t size = 0; // what has been written, or what there was
	size_t at = 0;
	bool append = false;
	bool binary = false;       // no NUL after what is written
	bool own = false;          // `data` goes at close
	char** data_out = nullptr; // open_memstream's
	size_t* size_out = nullptr;

	void tell() const
	{
		if (data_out != nullptr) {
			*data_out = data;
			*size_out = at < size ? at : size;
		}
	}
	// Room for `wanted` bytes and a NUL.
	bool grow(size_t wanted)
	{
		if (wanted < room) {
			return true;
		}
		size_t next = room * 2;
		next = next > wanted ? next : wanted + 1;
		auto* const more = static_cast<char*>(realloc(data, next));
		if (more == nullptr) {
			return false;
		}
		memset(more + room, 0, next - room);
		data = more;
		room = next;
		return true;
	}
};

ssize_t memory_read(void* cookie, char* out, size_t size)
{
	auto* const m = static_cast<Memory*>(cookie);
	const size_t left = m->at < m->size ? m->size - m->at : 0;
	const size_t n = size < left ? size : left;
	memcpy(out, m->data + m->at, n);
	m->at += n;
	return static_cast<ssize_t>(n);
}

ssize_t memory_write(void* cookie, const char* data, size_t size)
{
	auto* const m = static_cast<Memory*>(cookie);
	m->at = m->append ? m->size : m->at;
	if (m->data_out != nullptr) {
		if (size > SSIZE_MAX - m->at || !m->grow(m->at + size)) {
			return fail(ENOMEM);
		}
	} else if (m->at >= m->room) {
		return size == 0 ? 0 : fail(ENOSPC);
	}
	const size_t left = m->room - m->at;
	const size_t n = size < left ? size : left;
	memcpy(m->data + m->at, data, n);
	m->at += n;
	if (m->at > m->size) {
		m->size = m->at;
		if (m->size < m->room && !m->binary) {
			m->data[m->size] = 0;
		}
	}
	m->tell();
	return static_cast<ssize_t>(n);
}

int memory_seek(void* cookie, off64_t* offset, int whence)
{
	auto* const m = static_cast<Memory*>(cookie);
	const size_t from = whence == SEEK_SET ? 0 : whence == SEEK_CUR ? m->at : m->size;
	off64_t to = 0;
	if (__builtin_add_overflow(static_cast<off64_t>(from), *offset, &to)) {
		return fail(EOVERFLOW);
	}
	if (to < 0 || (m->data_out == nullptr && static_cast<size_t>(to) > m->room)) {
		return fail(EINVAL);
	}
	m->at = static_cast<size_t>(to);
	*offset = to;
	m->tell();
	return 0;
}

int memory_close(void* cookie)
{
	auto* const m = static_cast<Memory*>(cookie);
	m->tell();
	if (m->own) {
		free(m->data);
	}
	free(m);
	return 0;
}

FILE* open_memory(const Memory& with, const char* mode)
{
	auto* const m = static_cast<Memory*>(malloc(sizeof(Memory)));
	if (m == nullptr) {
		return nullptr;
	}
	*m = with;
	FILE* const f = fopencookie(
	    m, mode,
	    {.read = memory_read, .write = memory_write, .seek = memory_seek, .close = memory_close});
	if (f == nullptr) {
		free(m);
	}
	return f;
}

ssize_t read_to(char** line, size_t* room, int end, FILE* f)
{
	if (line == nullptr || room == nullptr) {
		return fail(EINVAL);
	}
	flockfile(f);
	char* text = *line;
	size_t n = 0;
	bool ok = true;
	for (;;) {
		const int c = getc_unlocked(f);
		if (c == EOF) {
			ok = n != 0 && ferror_unlocked(f) == 0;
			break;
		}
		if (text == nullptr || n + 2 > *room) {
			if (text != nullptr && *room > SIZE_MAX / 2) {
				errno = EOVERFLOW;
				ok = false;
				break;
			}
			const size_t next = text == nullptr || *room < 64 ? 128 : *room * 2;
			auto* const more = static_cast<char*>(realloc(text, next));
			if (more == nullptr) {
				ok = false;
				break;
			}
			*line = text = more;
			*room = next;
		}
		text[n++] = static_cast<char>(c);
		if (c == end) {
			break;
		}
	}
	funlockfile(f);
	if (!ok) {
		return -1;
	}
	text[n] = 0;
	return static_cast<ssize_t>(n);
}

} // namespace

extern "C" {

int vdprintf(int fd, const char* __restrict format, va_list arguments) noexcept
{
	char* text = nullptr;
	const int n = vasprintf(&text, format, arguments);
	if (n < 0) {
		return -1;
	}
	int64_t r = 0;
	for (int done = 0; done < n; done += static_cast<int>(r)) {
		r = kaos_root_write(fd, text + done, static_cast<size_t>(n - done));
		if (r <= 0) {
			break;
		}
	}
	free(text);
	return r < 0 ? fail(static_cast<int>(r)) : n;
}

int dprintf(int fd, const char* __restrict format, ...) noexcept
{
	va_list arguments;
	va_start(arguments, format);
	const int n = vdprintf(fd, format, arguments);
	va_end(arguments);
	return n;
}

int fgetpos(FILE* __restrict f, fpos_t* __restrict out) noexcept
{
	const off_t at = ftello(f);
	if (at < 0) {
		return -1;
	}
	*out = {};
	out->__offset = at;
	return 0;
}

int fsetpos(FILE* f, const fpos_t* at) noexcept
{
	return fseeko(f, at->__offset, SEEK_SET);
}

ssize_t getdelim(char** __restrict line, size_t* __restrict room, int end,
                 FILE* __restrict f) noexcept
{
	return read_to(line, room, end, f);
}

ssize_t getline(char** __restrict line, size_t* __restrict room, FILE* __restrict f) noexcept
{
	return read_to(line, room, '\n', f);
}

FILE* fmemopen(void* __restrict data, size_t size, const char* __restrict mode) noexcept
{
	// Without a buffer nobody but the stream could read what is written, or write what is read.
	if (size == 0 || (data == nullptr && strchr(mode, '+') == nullptr)) {
		errno = EINVAL;
		return nullptr;
	}
	Memory m;
	m.data = static_cast<char*>(data);
	m.room = size;
	m.append = *mode == 'a';
	m.binary = strchr(mode, 'b') != nullptr;
	if (data == nullptr) {
		m.own = true;
		m.data = static_cast<char*>(calloc(size, 1));
		if (m.data == nullptr) {
			return nullptr;
		}
	}
	// What is there already: up to the first NUL for "a", all of it for "r", nothing for "w".
	if (*mode == 'r') {
		m.size = size;
	} else if (*mode == 'a') {
		m.size = m.at = strnlen(m.data, size);
	} else {
		*m.data = 0;
	}
	FILE* const f = open_memory(m, mode);
	if (f != nullptr) {
		(void)setvbuf(f, nullptr, _IONBF, 0); // so that a write past the end says so
	} else if (m.own) {
		free(m.data);
	}
	return f;
}

FILE* open_memstream(char** data, size_t* size) noexcept
{
	if (data == nullptr || size == nullptr) {
		errno = EINVAL;
		return nullptr;
	}
	Memory m;
	m.data_out = data;
	m.size_out = size;
	if (!m.grow(0)) {
		return nullptr;
	}
	FILE* const f = open_memory(m, "w");
	if (f == nullptr) {
		free(m.data);
		return nullptr;
	}
	(void)fwide(f, -1);
	m.tell();
	return f;
}

FILE* freopen(const char* __restrict path, const char* __restrict mode,
              FILE* __restrict file) noexcept
{
	const int r = kaos_root_reopen(file, path, mode);
	if (r != 0) {
		(void)fclose(file);
		errno = r;
		return nullptr;
	}
	return file;
}

} // extern "C"
