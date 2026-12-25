// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// What a descriptor stands for (LLD-10.1 §3.2), and what the functions on descriptors and paths
// share. An `int` or `int64_t` answer below zero is an errno value; nothing here sets errno.
#pragma once

#include "../root.hpp"
#include "paths.hpp"

#include <fcntl.h>

namespace kaos::root {

enum class Kind : uint8_t { // LLD-03.1 §3.5's numbers, and some that no block has
	File = KAOS_FD_FILE,
	Directory = KAOS_FD_DIRECTORY,
	PipeRead = KAOS_FD_PIPE_READ,
	PipeWrite = KAOS_FD_PIPE_WRITE,
	Terminal = KAOS_FD_TERMINAL,
	Null = KAOS_FD_NULL,
	Log = KAOS_FD_LOG, // the system's log: 1 and 2 of a program that was given no descriptors
	Names = 16,        // a directory that is only above mounts
	Device = 17,
};

class PipeEnd;  // pipe.hpp
class Terminal; // terminal.hpp

struct OpenFile {
	uint32_t refs = 1; // table entries, and calls in progress
	Kind kind = Kind::Null;
	bool readable = false, writable = false;
	uint32_t status_flags = 0; // O_APPEND, O_NONBLOCK, O_SYNC, O_DSYNC
	Lock offset_lock;
	uint64_t offset = 0;
	fs::Fid fid;
	char* path = nullptr; // of Names
	PipeEnd* pipe = nullptr;
	Terminal* terminal = nullptr;

	Base base() const { return {.fid = fid, .path = path}; }
	bool has_node() const { return fid.volume != 0; }
	bool no_wait() const
	{
		return (__atomic_load_n(&status_flags, __ATOMIC_RELAXED) & O_NONBLOCK) != 0;
	}
};

// Gives a reference back. With the last one the file is closed: EIO if what was written through it
// is lost (LLD-06.2 §4.12), else 0.
int release(OpenFile* file);
int close_fid(fs::Fid fid); // an errno value; it is closed all the same

class Ref // a reference that is given back
{
  public:
	explicit Ref(OpenFile* file = nullptr) : file_(file) {}
	~Ref() { reset(); }
	Ref(Ref&& other) noexcept : file_(other.take()) {}
	Ref& operator=(Ref&& other) noexcept
	{
		if (this != &other) {
			reset();
			file_ = other.take();
		}
		return *this;
	}
	explicit operator bool() const { return file_ != nullptr; }
	OpenFile* operator->() const { return file_; }
	OpenFile& operator*() const { return *file_; }
	OpenFile* take()
	{
		OpenFile* const f = file_;
		file_ = nullptr;
		return f;
	}
	void reset()
	{
		if (OpenFile* const f = take(); f != nullptr) {
			(void)release(f);
		}
	}

  private:
	OpenFile* file_;
};

// No kill between its two ends: a thread that is ended inside a call would leave the session's
// lock taken, or a fid that nobody closes.
class Critical
{
  public:
	Critical() { enter_critical(); }
	~Critical() { leave_critical(); }
	Critical(const Critical&) = delete;
	Critical& operator=(const Critical&) = delete;
};

// A node that a walk found, closed if nobody keeps it.
class Found
{
  public:
	Found() = default;
	~Found();
	Found(const Found&) = delete;
	Found& operator=(const Found&) = delete;
	Node* operator->() { return &node; }
	Base base() const { return {.fid = node.fid, .path = node.is_names() ? node.path : nullptr}; }

	Node node;
	bool null = false; // it is /dev/null
};

// The same file once more, for one who keeps it.
Ref another(OpenFile& file);
// Bytes that were read, fewer only at the end; or an errno value, below zero.
int64_t read_at(const OpenFile& file, void* data, size_t size, uint64_t offset);

kaos::Caller me();
// Null: the program has no file system.
fs::Namespace* names();
fs::Session* session_of(fs::Fid fid);
// A file server's answer as an errno value. A right that is missing is EACCES here.
int to_errno(fs::status_t s);
// Sleeps before the next try; false: a server has been away for too long.
bool wait_for_server(uint32_t tries);

// Asks again while the server ends under the question and is started anew (§4.4).
template <class Ask> fs::status_t asked(Ask ask)
{
	for (uint32_t tries = 0;; tries++) {
		const uint32_t before = fs::server_ends();
		const fs::status_t s = ask();
		if (s != fs::status_t{EBUSY} || fs::server_ends() == before || !wait_for_server(tries)) {
			return s;
		}
	}
}
// What changes something is not repeated: whether it was done is not known.
template <class Do> fs::status_t done_once(Do act)
{
	const uint32_t before = fs::server_ends();
	const fs::status_t s = act();
	return s == fs::status_t{EBUSY} && fs::server_ends() != before ? fs::status_t{EIO} : s;
}

// ---- Descriptors ----

Ref fd_get(int fd);                                    // none: EBADF
int fd_install(Ref& file, uint32_t flags, int lowest); // takes it if there is a number for it
int fd_put(int fd, Ref& file, uint32_t flags);         // dup2()
OpenFile* new_file(Kind kind);                         // null: no memory
int next_fd(int from, Ref& file, uint32_t& flags);     // for a child; -1: no more

// ---- Paths ----

// Where a relative path begins: at a descriptor's directory, or the working directory; or at one
// that has no descriptor, which is a child's working directory while it is being made.
struct Place {
	Place(int fd) : at(fd) {} // NOLINT(google-explicit-constructor): the functions of POSIX
	explicit Place(OpenFile& of) : directory(&of) {}
	int at = AT_FDCWD;
	OpenFile* directory = nullptr;
};

int base_of(const Place& at, const char* path, Ref& out);
int find(const Place& at, const char* path, uint32_t flags, unsigned mode, Found& out);
int find_parent(const Place& at, const char* path, Found& out, char (&name)[KAOS_FS_NAME_MAX + 1],
                bool& slash);
int open_file(const Place& at, const char* path, int flags, unsigned mode, Ref& out);
int set_working_directory(Ref directory);
unsigned umask_now();
unsigned set_umask(unsigned mask);

} // namespace kaos::root
