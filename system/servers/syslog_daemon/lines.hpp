// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system log's lines (LLD-03.7 §3.5, §4.9): how one is written, the ring that holds the last
// ones, a team's rate, and the kernel's records put together to lines. No libroot, no heap; the
// caller holds a lock.
#pragma once

#include <kaos/abi/ring.h>
#include <kaos/abi/support.h>
#include <kaos/logclient/protocol.h>
#include <kaos/service/time.hpp>

namespace kaos::log {

using service::Text;

inline constexpr uint32_t kMemoryLines = 1000, kMemoryBytes = 256 * 1024;
inline constexpr uint32_t kTextMax = 2048; // of a line, its pieces joined
inline constexpr uint32_t kRate = 200, kRateBurst = 1000;

inline const char* level_name(uint32_t level)
{
	static constexpr const char* kNames[] = {"emergency", "alert",  "critical", "error",
	                                         "warning",   "notice", "info",     "debug"};
	return kNames[level & 7];
}

// `utc` and `utc_at` are the support page's clock and the time since boot when it was right;
// seconds 0: there is none yet, so the line has the time since boot.
struct Clock {
	uint64_t utc_seconds = 0, utc_ns = 0, utc_at = 0;
};
inline void write_line(Text& out, const Clock& clock, uint64_t when, uint32_t level,
                       kstd::StrView sender, uint64_t team, kstd::StrView text)
{
	if (clock.utc_seconds == 0) {
		out << "+";
		out.seconds(when, 6);
	} else {
		const uint64_t base = clock.utc_seconds * 1'000'000'000 + clock.utc_ns;
		const uint64_t ns = base + when - clock.utc_at; // also for one before utc_at
		service::write_utc(out, ns / 1'000'000'000, static_cast<uint32_t>(ns / 1'000'000 % 1000));
	}
	out << " " << level_name(level) << " ";
	for (const char c : sender) { // a name cannot end the field that it is in
		if (c == ':' || c == '[' || c == ']' || c == ' ') {
			out.put('_');
		} else {
			out.escaped({&c, 1});
		}
	}
	if (team != 0) {
		out << "[" << team << "]";
	}
	out << ": ";
	out.escaped(text);
	out << "\n";
}

// The last lines, with a serial number each, from 1.
class Ring
{
  public:
	uint64_t last() const { return next_; }

	void put(uint32_t level, kstd::StrView line)
	{
		const auto size = static_cast<uint32_t>(line.size() < kMemoryBytes ? line.size() : 0);
		if (size == 0) {
			return;
		}
		while (next_ - first_ == kMemoryLines || used_ + size > kMemoryBytes) {
			used_ -= of(first_++).size;
		}
		Line& l = of(next_++);
		l = {.at = end_, .size = size, .level = level};
		for (const char c : line) {
			bytes_[end_] = c;
			end_ = (end_ + 1) % kMemoryBytes;
		}
		used_ += size;
	}
	// Bytes that the lines after `serial` take, of `level` and worse; and those lines.
	uint64_t size_after(uint64_t serial, uint32_t level) const
	{
		uint64_t n = 0;
		for (uint64_t s = begin(serial); s != next_; s++) {
			n += of(s).level <= level ? of(s).size : 0;
		}
		return n;
	}
	void copy_after(uint64_t serial, uint32_t level, char* out) const
	{
		for (uint64_t s = begin(serial); s != next_; s++) {
			const Line& l = of(s);
			for (uint32_t i = 0; l.level <= level && i < l.size; i++) {
				*out++ = bytes_[(l.at + i) % kMemoryBytes];
			}
		}
	}

  private:
	struct Line {
		uint32_t at = 0, size = 0, level = 0;
	};
	Line& of(uint64_t index) { return lines_[index % kMemoryLines]; }
	const Line& of(uint64_t index) const { return lines_[index % kMemoryLines]; }
	uint64_t begin(uint64_t serial) const
	{
		return serial < first_ ? first_ : (serial < next_ ? serial : next_);
	}

	Line lines_[kMemoryLines]{};
	char bytes_[kMemoryBytes]{};
	uint64_t first_ = 0, next_ = 0; // a line's index; its serial number is one more
	uint32_t end_ = 0, used_ = 0;
};

// kRate a second, kRateBurst at once.
class Rate
{
  public:
	bool take(uint64_t now)
	{
		constexpr uint64_t kEach = 1'000'000'000 / kRate, kMost = kEach * kRateBurst;
		const uint64_t t = now + kMost; // so that it has all of it soon after the boot too
		from_ = from_ < now ? now : from_;
		if (from_ + kEach > t) {
			return false;
		}
		from_ += kEach;
		return true;
	}

  private:
	uint64_t from_ = 0; // what was saved up since then is there to use
};

// The kernel's ring (LLD-02.7 §4.10), read while it is written.
class KernelLog
{
  public:
	// `pages` has KAOS_LOG_PAGES of them.
	bool open(const void* pages)
	{
		head_ = static_cast<const kaos_log_header*>(pages);
		slots_ = reinterpret_cast<const kaos_log_slot*>(static_cast<const char*>(pages) + 4096);
		return head_->magic == KAOS_LOG_MAGIC && head_->nslots == KAOS_LOG_SLOTS &&
		       head_->slot_size == KAOS_LOG_SLOT_SIZE;
	}
	// What is new. line(when, text) for each line; lost(n) for records that went before they were
	// read.
	template <class Line, class Lost> void read(Line line, Lost lost)
	{
		const uint64_t next = __atomic_load_n(&head_->next_seq, __ATOMIC_ACQUIRE);
		uint64_t gone = 0;
		if (next - next_ > KAOS_LOG_SLOTS) {
			gone = next - KAOS_LOG_SLOTS - next_;
			next_ = next - KAOS_LOG_SLOTS;
		}
		for (; next_ != next; next_++) {
			kaos_log_slot s{};
			if (!copy(next_, s)) {
				gone++;
				continue;
			}
			if (gone != 0) {
				flush(line);
				lost(gone);
				gone = 0;
			}
			if (s.kind == KAOS_LOG_KIND_TEXT) {
				piece(s, line);
			}
		}
		if (gone != 0) {
			flush(line);
			lost(gone);
		}
	}

  private:
	bool copy(uint64_t seq, kaos_log_slot& out) const
	{
		const kaos_log_slot& s = slots_[seq % KAOS_LOG_SLOTS];
		uint64_t w[KAOS_LOG_SLOT_SIZE / 8];
		const auto* const from = reinterpret_cast<const uint64_t*>(&s);
		if (__atomic_load_n(&from[0], __ATOMIC_ACQUIRE) != seq) {
			return false;
		}
		for (uint32_t i = 1; i < KAOS_LOG_SLOT_SIZE / 8; i++) {
			w[i] = __atomic_load_n(&from[i], __ATOMIC_RELAXED);
		}
		w[0] = seq;
		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (__atomic_load_n(&from[0], __ATOMIC_RELAXED) != seq) {
			return false;
		}
		__builtin_memcpy(&out, w, sizeof out);
		return out.len <= KAOS_LOG_TEXT_MAX;
	}
	// A piece ends its line with '\n'; one from another core in between ends it too.
	template <class Line> void piece(const kaos_log_slot& s, Line& line)
	{
		if (size_ != 0 && s.core != core_) {
			flush(line);
		}
		if (size_ == 0) {
			when_ = s.time_ns;
			core_ = s.core;
		}
		for (uint32_t i = 0; i < s.len; i++) {
			if (s.text[i] == '\n') {
				flush(line);
				when_ = s.time_ns;
				core_ = s.core;
			} else if (size_ < sizeof text_) {
				text_[size_++] = s.text[i];
			}
		}
	}
	template <class Line> void flush(Line& line)
	{
		if (size_ != 0) {
			line(when_, kstd::StrView{text_, size_});
			size_ = 0;
		}
	}

	const kaos_log_header* head_ = nullptr;
	const kaos_log_slot* slots_ = nullptr;
	uint64_t next_ = 1, when_ = 0;
	uint32_t size_ = 0;
	uint16_t core_ = 0;
	char text_[1024]{};
};

} // namespace kaos::log
