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
#include <kaos/logclient/records.hpp>
#include <kaos/service/time.hpp>
#include <span>

namespace kaos::log {

using service::Text;

inline constexpr uint32_t kMemoryLines = 1000, kMemoryBytes = 256 * 1024;
inline constexpr uint32_t kTextMax = 2048; // of a line, its pieces joined
inline constexpr uint32_t kNoteMax = 256;  // of a line of the daemon's own in the file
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
inline Clock clock_of(const kaos_support_page& support)
{
	const kaos_utc u = kaos_support_utc(&support);
	return {.utc_seconds = u.seconds,
	        .utc_ns = u.nanoseconds,
	        .utc_at = kaos_ticks_to_ns(&support, u.ticks_at)};
}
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

	// `kernel`: the sequence number of the kernel's record that ends the line, or 0.
	void put(uint32_t level, kstd::StrView line, uint64_t kernel = 0)
	{
		const auto size = static_cast<uint32_t>(line.size() < kMemoryBytes ? line.size() : 0);
		if (size == 0) {
			return;
		}
		while (next_ - first_ == kMemoryLines || used_ + size > kMemoryBytes) {
			used_ -= of(first_++).size;
		}
		Line& l = of(next_++);
		l = {.at = end_, .size = size, .level = level, .kernel = kernel};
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

	// Whole lines after `serial`, as many as `to` has room for, but not the kernel's up to
	// `kernel`, which are where they belong. `serial` in the answer is the last one that needs
	// not come again; `lost`, how many had left the ring before this.
	struct Taken {
		uint64_t serial = 0, kernel = 0, lost = 0;
		uint32_t worst = 7;
		size_t size = 0;
	};
	Taken take(uint64_t serial, uint64_t kernel, std::span<char> to) const
	{
		Taken t{.serial = begin(serial), .kernel = kernel};
		t.lost = serial < first_ ? first_ - serial : 0;
		uint64_t before = kernel; // the kernel's last record that is there with all its lines
		for (; t.serial != next_; t.serial++) {
			const Line& l = of(t.serial);
			if (l.kernel != 0 && l.kernel <= kernel) {
				continue;
			}
			if (l.size > to.size() - t.size) {
				t.kernel = l.kernel != 0 && l.kernel == t.kernel ? before : t.kernel;
				break;
			}
			for (uint32_t i = 0; i < l.size; i++) {
				to[t.size++] = bytes_[(l.at + i) % kMemoryBytes];
			}
			t.worst = l.level < t.worst ? l.level : t.worst;
			if (l.kernel > t.kernel) {
				before = t.kernel;
				t.kernel = l.kernel;
			}
		}
		return t;
	}

  private:
	struct Line {
		uint32_t at = 0, size = 0, level = 0;
		uint64_t kernel = 0;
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
	bool open(const void* pages) { return records_.open(pages); }
	// What is new. line(when, text, sequence number) for each line; lost(n) for records that went
	// before they were read.
	template <class Line, class Lost> void read(Line line, Lost lost)
	{
		const uint64_t until = records_.end();
		for (kaos_log_slot s{};;) {
			uint64_t gone = 0;
			switch (records_.next(until, s, gone)) {
			case Records::Got::Nothing:
				return;
			case Records::Got::Lost:
				flush(line);
				lost(gone);
				break;
			case Records::Got::Record:
				if (s.kind == KAOS_LOG_KIND_TEXT) {
					piece(s, line);
				}
			}
		}
	}

  private:
	// A piece ends its line with '\n'; one from another core in between ends it too.
	template <class Line> void piece(const kaos_log_slot& s, Line& line)
	{
		if (size_ != 0 && s.core != core_) {
			flush(line);
		}
		seq_ = s.seq;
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
			line(when_, kstd::StrView{text_, size_}, seq_);
			size_ = 0;
		}
	}

	Records records_;
	uint64_t when_ = 0, seq_ = 0;
	uint32_t size_ = 0;
	uint16_t core_ = 0;
	char text_[1024]{};
};

} // namespace kaos::log
