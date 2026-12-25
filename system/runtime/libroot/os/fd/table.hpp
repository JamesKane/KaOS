// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Descriptors by number (LLD-10.1 §3.1): chunks of entries that are made when they are needed and
// never move. An entry holds a reference to its open file; so does every call that uses it, from
// find() on, so a number may be closed while another thread reads. Nothing here knows the kernel,
// so the host tests it. Where a file is given back its reference comes with it: drop() it outside
// the lock, for the last one may have to ask a server.
#pragma once

#include <stdint.h>

namespace kaos::root {

#ifndef KAOS_ROOT_FD_ENTRIES // the model checker's is small
#define KAOS_ROOT_FD_ENTRIES 64
#endif

inline constexpr int kNoSuchFd = -1, kTooManyFds = -2, kNoMemoryForFds = -3;

// `File` has `uint32_t refs`; `Hold` takes the `Lock` for as long as it lives.
template <class File, class Lock, class Hold, uint32_t kMax> class FdTable
{
  public:
	static constexpr uint32_t kEntries = KAOS_ROOT_FD_ENTRIES;
	static_assert(kMax % kEntries == 0);

	struct Entry {
		File* file;
		uint32_t flags; // FD_CLOEXEC
		uint32_t reserved;
	};
	struct Chunk {
		Entry entries[kEntries];
	};
	using More = Chunk* (*)(); // a zeroed chunk, or null; called under the lock

	// The lowest free number that is not below `lowest`. The caller's reference is the entry's now;
	// after an error it is still the caller's.
	int add(File* file, uint32_t flags, uint32_t lowest, More more)
	{
		const Hold hold(lock_);
		for (uint32_t n = lowest > lowest_free_ ? lowest : lowest_free_; n < kMax; n++) {
			Chunk* const c = chunk(n, more);
			if (c == nullptr) {
				return kNoMemoryForFds;
			}
			Entry& e = c->entries[n % kEntries];
			if (e.file == nullptr) {
				e.file = file;
				e.flags = flags;
				if (lowest <= lowest_free_) {
					lowest_free_ = n + 1; // all below it were looked at
				}
				return int(n);
			}
		}
		return kTooManyFds;
	}

	// At this number, whatever it was: dup2(). `was`: the file that had it, or null.
	int put(int fd, File* file, uint32_t flags, File*& was, More more)
	{
		was = nullptr;
		if (fd < 0 || uint32_t(fd) >= kMax) {
			return kNoSuchFd;
		}
		const uint32_t n = uint32_t(fd);
		const Hold hold(lock_);
		Chunk* const c = chunk(n, more);
		if (c == nullptr) {
			return kNoMemoryForFds;
		}
		Entry& e = c->entries[n % kEntries];
		was = e.file;
		e.file = file;
		e.flags = flags;
		if (n == lowest_free_) {
			lowest_free_ = n + 1;
		}
		return fd;
	}

	// With a reference for the caller; null: nothing is open there.
	File* find(int fd, uint32_t* flags = nullptr)
	{
#if defined(KAOS_ROOT_FLAW_LATE_REFERENCE)
		File* file = nullptr;
		{
			const Hold hold(lock_);
			const Entry* const e = entry(fd);
			file = e != nullptr ? e->file : nullptr;
		}
		if (file != nullptr) { // the control: it may be gone by now
			take(*file);
		}
		return file;
#else
		const Hold hold(lock_);
		const Entry* const e = entry(fd);
		if (e == nullptr) {
			return nullptr;
		}
		if (flags != nullptr) {
			*flags = e->flags;
		}
		take(*e->file);
		return e->file;
#endif
	}

	bool set_flags(int fd, uint32_t flags)
	{
		const Hold hold(lock_);
		Entry* const e = entry(fd);
		if (e != nullptr) {
			e->flags = flags;
		}
		return e != nullptr;
	}

	// The number is free. Its file with the entry's reference, or null.
	File* remove(int fd)
	{
		const Hold hold(lock_);
		Entry* const e = entry(fd);
		if (e == nullptr) {
			return nullptr;
		}
		File* const file = e->file;
		*e = {};
#if !defined(KAOS_ROOT_FLAW_LOWEST_STAYS)
		if (uint32_t(fd) < lowest_free_) {
			lowest_free_ = uint32_t(fd);
		}
#endif
		return file;
	}

	// The lowest number from `fd` on that is open, and its file with a reference: what a child
	// gets. -1: no more.
	int next(int fd, File*& file, uint32_t& flags)
	{
		const Hold hold(lock_);
		for (uint32_t n = fd < 0 ? 0 : uint32_t(fd); n < kMax; n++) {
			if (chunks_[n / kEntries] == nullptr) {
				n |= kEntries - 1; // on to the next chunk
				continue;
			}
			const Entry& e = chunks_[n / kEntries]->entries[n % kEntries];
			if (e.file != nullptr) {
				take(*e.file);
				file = e.file;
				flags = e.flags;
				return int(n);
			}
		}
		return kNoSuchFd;
	}

	static void take(File& file) { __atomic_fetch_add(&file.refs, 1, __ATOMIC_RELAXED); }
	// True: that was the last reference, and the caller closes the file.
	static bool drop(File& file)
	{
		if (__atomic_fetch_sub(&file.refs, 1, __ATOMIC_RELEASE) != 1) {
			return false;
		}
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		return true;
	}

  private:
	// Under the lock: the one with this number, made if it is not there.
	Chunk* chunk(uint32_t n, More more)
	{
		Chunk*& c = chunks_[n / kEntries];
		c = c != nullptr ? c : more();
		return c;
	}
	// Under the lock. Null: nothing is open there.
	Entry* entry(int fd)
	{
		if (fd < 0 || uint32_t(fd) >= kMax || chunks_[uint32_t(fd) / kEntries] == nullptr) {
			return nullptr;
		}
		Entry& e = chunks_[uint32_t(fd) / kEntries]->entries[uint32_t(fd) % kEntries];
		return e.file != nullptr ? &e : nullptr;
	}

	Lock lock_{};
	uint32_t lowest_free_ = 0; // nothing below it is free
	Chunk* chunks_[kMax / kEntries] = {};
};

} // namespace kaos::root
