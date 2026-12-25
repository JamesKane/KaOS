// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The descriptors that a child will have (LLD-10.3 §4.1, steps 3 and 4): a copy of the parent's
// table, on which the file actions work. Nothing here knows libroot, so the host tests it
// (`spawn.actions`).
#pragma once

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

namespace kaos::root {

// `Drop` gives a file's reference back; `Take` makes one more.
template <class File, void (*Take)(File&), void (*Drop)(File*)> class FdPlan
{
  public:
	struct Entry {
		int fd;
		bool closes; // FD_CLOEXEC
		File* file;
	};

	FdPlan() = default;
	~FdPlan()
	{
		for (uint32_t i = 0; i < count_; i++) {
			Drop(entries_[i].file);
		}
		free(entries_);
	}
	FdPlan(const FdPlan&) = delete;
	FdPlan& operator=(const FdPlan&) = delete;

	uint32_t count() const { return count_; }
	const Entry& operator[](uint32_t i) const { return entries_[i]; } // ascending
	File* find(int fd) const
	{
		const uint32_t i = place(fd);
		return i < count_ && entries_[i].fd == fd ? entries_[i].file : nullptr;
	}

	// The reference is the plan's now, also after an error. False: no memory.
	bool put(int fd, File* file, bool closes)
	{
		const uint32_t i = place(fd);
		if (i < count_ && entries_[i].fd == fd) {
			File* const was = entries_[i].file;
			entries_[i] = {.fd = fd, .closes = closes, .file = file};
			Drop(was);
			return true;
		}
		if (count_ == room_) {
			const uint32_t more = room_ == 0 ? 16 : room_ * 2;
			auto* const e = static_cast<Entry*>(realloc(entries_, more * sizeof(Entry)));
			if (e == nullptr) {
				Drop(file);
				return false;
			}
			entries_ = e;
			room_ = more;
		}
		memmove(&entries_[i + 1], &entries_[i], (count_ - i) * sizeof(Entry));
		entries_[i] = {.fd = fd, .closes = closes, .file = file};
		count_++;
		return true;
	}
	// False: `from` is not open, or there is no memory (`memory` says).
	bool dup(int from, int to, bool& memory)
	{
		memory = true;
		File* const f = find(from);
		if (f == nullptr) {
			return false;
		}
		if (from == to) { // that it stays open in the child is what this is for
#ifndef KAOS_ROOT_FLAW_DUP_SAME
			entries_[place(from)].closes = false;
#endif
			return true;
		}
		Take(*f);
		memory = put(to, f, false);
		return memory;
	}
	bool remove(int fd)
	{
		const uint32_t i = place(fd);
		if (i == count_ || entries_[i].fd != fd) {
			return false;
		}
		remove_at(i);
		return true;
	}
	// What the child does not get.
	void drop_closing()
	{
		for (uint32_t i = count_; i-- != 0;) {
			if (entries_[i].closes) {
				remove_at(i);
			}
		}
	}

  private:
	uint32_t place(int fd) const // of `fd`, or where it would be
	{
		uint32_t low = 0, high = count_;
		while (low < high) {
			const uint32_t middle = (low + high) / 2;
			if (entries_[middle].fd < fd) {
				low = middle + 1;
			} else {
				high = middle;
			}
		}
		return low;
	}
	void remove_at(uint32_t i)
	{
		File* const was = entries_[i].file;
		count_--;
		memmove(&entries_[i], &entries_[i + 1], (count_ - i) * sizeof(Entry));
		Drop(was);
	}

	Entry* entries_ = nullptr;
	uint32_t count_ = 0, room_ = 0;
};

// A script's first line: `#!interpreter [argument]`. The two are ended with a NUL in `line`.
struct ScriptLine {
	char* interpreter = nullptr;
	char* argument = nullptr; // null: none
};
// `line` holds `size` bytes of the file's beginning and has room for one more. False: it is no
// such line, or longer than that.
inline bool read_script_line(char* line, size_t size, ScriptLine& out)
{
	if (size < 3 || line[0] != '#' || line[1] != '!') {
		return false;
	}
	char* const end = static_cast<char*>(memchr(line, '\n', size));
	if (end == nullptr) {
		return false;
	}
	const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r'; };
	char* last = end;
	char* at = line + 2;
	while (last > at && blank(last[-1])) {
		last--;
	}
	*last = 0;
	while (blank(*at)) {
		at++;
	}
	out.interpreter = at;
	while (*at != 0 && !blank(*at)) {
		at++;
	}
	out.argument = nullptr;
	if (*at != 0) {
		*at++ = 0;
		while (blank(*at)) {
			at++;
		}
		out.argument = at;
	}
	return *out.interpreter != 0;
}

} // namespace kaos::root
