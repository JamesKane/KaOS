// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system log's lines (LLD-03.7 §3.5, §4.9, §8): nothing that a program sends looks like a line
// of another's, the ring, the rate, and the kernel's records put together.
#include "syslog_daemon/lines.hpp"

#include <cstring>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using namespace kaos::log;

namespace {

std::string line(const Clock& c, std::uint64_t when, std::uint32_t level, std::string_view sender,
                 std::uint64_t team, std::string_view text)
{
	static char memory[16384];
	Text t(memory, sizeof memory);
	write_line(t, c, when, level, {sender.data(), sender.size()}, team, {text.data(), text.size()});
	return {t.data(), t.size()};
}

} // namespace

KTEST_CASE(log_lines, form)
{
	CHECK(line({}, 1'234'567'890, 6, "app", 42, "hello") == "+1.234567 info app[42]: hello\n");
	CHECK(line({}, 5'000, 0, "init", 0, "x") == "+0.000005 emergency init: x\n");
	const Clock utc{.utc_seconds = 1'798'034'531, .utc_ns = 500'000'000, .utc_at = 10'000'000'000};
	CHECK(line(utc, 10'250'000'000, 3, "a", 1, "b") == "2026-12-23T14:02:11.750Z error a[1]: b\n");
	// A line from before the clock was right.
	CHECK(line(utc, 9'000'000'000, 3, "a", 1, "b") == "2026-12-23T14:02:10.500Z error a[1]: b\n");
}
KTEST_CASE(log_lines, forge)
{
	// Every byte in the name and in the text: one line break, at the end, and the first `: ` after
	// the sender's field ends it.
	for (int c = 0; c < 256; c++) {
		const std::string evil = std::string("a") + char(c) + "b: +1.0 error kernel: x";
		const std::string l = line({}, 0, 3, evil, 7, evil);
		CHECK(l.find('\n') == l.size() - 1);
		CHECK(l.starts_with("+0.000000 error a"));
		const std::size_t end = l.find(": ");
		CHECK(end != std::string::npos && l.substr(end - 3, 3) == "[7]");
		CHECK(l.substr(0, end).find(' ', 16) == std::string::npos);
		for (const char b : l) {
			CHECK(b == '\n' || static_cast<unsigned char>(b) >= 0x20);
		}
	}
}
KTEST_CASE(log_lines, ring)
{
	const auto ring = std::make_unique<Ring>();
	const auto after = [&](std::uint64_t serial, std::uint32_t level) {
		std::string s(ring->size_after(serial, level), '\0');
		ring->copy_after(serial, level, s.data());
		return s;
	};
	CHECK(after(0, 7).empty() && ring->last() == 0);
	ring->put(3, "one\n");
	ring->put(6, "two\n");
	ring->put(3, "three\n");
	CHECK(ring->last() == 3 && after(0, 7) == "one\ntwo\nthree\n");
	CHECK(after(0, 3) == "one\nthree\n");
	CHECK(after(1, 7) == "two\nthree\n" && after(3, 7).empty() && after(99, 7).empty());
	// More lines than it holds, and then more bytes, against a list that knows.
	std::vector<std::string> all;
	for (std::uint32_t i = 0; i < 5000; i++) {
		all.push_back(std::to_string(i) + std::string(i % 7 == 0 ? 3000 : i % 90, 'x') + "\n");
		ring->put(7, {all.back().data(), all.back().size()});
		std::size_t bytes = 0, lines = 0, at = all.size();
		while (at != 0 && lines < kMemoryLines && bytes + all[at - 1].size() <= kMemoryBytes) {
			bytes += all[--at].size();
			lines++;
		}
		if (i % 97 == 0 || i + 1 == 5000) {
			std::string want;
			for (; at < all.size(); at++) {
				want += all[at];
			}
			const std::string got = after(0, 7);
			CHECK(got.ends_with(want) && got.size() <= want.size() + 14);
		}
	}
}
// What the file's writer takes: whole lines, and none of the kernel's that the file has.
KTEST_CASE(log_lines, take)
{
	auto ring = std::make_unique<Ring>();
	char room[16];
	const auto text = [&](const Ring::Taken& t) { return std::string(room, t.size); };
	ring->put(6, "a\n");
	ring->put(6, "k1\n", 1);
	ring->put(6, "k2\n", 2);
	ring->put(3, "b\n");
	Ring::Taken t = ring->take(0, 1, room);
	CHECK(text(t) == "a\nk2\nb\n" && t.serial == 4 && t.kernel == 2 && t.worst == 3 && t.lost == 0);
	t = ring->take(4, 2, room);
	CHECK(t.size == 0 && t.serial == 4 && t.kernel == 2 && t.worst == 7);
	// No room for the second line of record 3: that one counts as not there.
	ring->put(6, "0123456789\n", 3);
	ring->put(6, "0123456789\n", 3);
	t = ring->take(4, 2, room);
	CHECK(text(t) == "0123456789\n" && t.serial == 5 && t.kernel == 2);
	// More than the ring holds.
	for (std::uint32_t i = 0; i < kMemoryLines + 5; i++) {
		ring->put(6, "x\n");
	}
	t = ring->take(5, 3, room);
	CHECK(t.lost == 6 && t.serial == 6 + 5 + 8 && t.size == 16);
}
KTEST_CASE(log_lines, rate)
{
	Rate r;
	const auto many = [&](std::uint64_t now) {
		std::uint32_t n = 0;
		while (n < 5000 && r.take(now)) {
			n++;
		}
		return n;
	};
	CHECK(many(1'000'000) == kRateBurst); // a program that starts right after the boot too
	CHECK(many(1'000'000) == 0);
	CHECK(many(1'001'000'000) == kRate);
	CHECK(many(100'000'000'000) == kRateBurst); // it does not save up more
}
KTEST_CASE(log_lines, kernel)
{
	struct alignas(4096) Pages {
		char bytes[4096 + sizeof(kaos_log_slot) * KAOS_LOG_SLOTS];
	};
	const auto pages = std::make_unique<Pages>();
	std::memset(pages.get(), 0, sizeof(Pages));
	auto& head = *reinterpret_cast<kaos_log_header*>(pages->bytes);
	auto* const slots = reinterpret_cast<kaos_log_slot*>(pages->bytes + 4096);
	KernelLog log;
	CHECK(!log.open(pages.get()));
	head = {.magic = KAOS_LOG_MAGIC,
	        .nslots = KAOS_LOG_SLOTS,
	        .slot_size = KAOS_LOG_SLOT_SIZE,
	        .next_seq = 1,
	        .boot_ns = 0};
	CHECK(log.open(pages.get()));
	const auto put = [&](std::uint16_t core, std::string_view text) {
		const std::uint64_t seq = head.next_seq;
		kaos_log_slot& s = slots[seq % KAOS_LOG_SLOTS];
		s = {};
		s.seq = seq;
		s.time_ns = seq * 100;
		s.core = core;
		s.len = std::uint8_t(text.size());
		std::memcpy(s.text, text.data(), text.size());
		head.next_seq = seq + 1;
	};
	std::vector<std::pair<std::uint64_t, std::string>> got;
	std::uint64_t lost = 0;
	const auto read = [&] {
		got.clear();
		log.read(
		    [&](std::uint64_t when, kstd::StrView t, std::uint64_t seq) {
			    got.emplace_back(when, std::string(t.data(), t.size()));
			    CHECK(seq >= when / 100 && seq < head.next_seq);
		    },
		    [&](std::uint64_t n) { lost += n; });
	};
	using Lines = std::vector<std::pair<std::uint64_t, std::string>>;
	put(0, "first\n");
	put(0, "a long ");
	put(0, "line");
	read();
	CHECK((got == Lines{{100, "first"}})); // the rest is not at its end
	put(0, " of three\n");
	put(1, "cut");
	put(0, "two\nin one\n");
	read();
	CHECK(
	    (got == Lines{{200, "a long line of three"}, {500, "cut"}, {600, "two"}, {600, "in one"}}));
	CHECK(lost == 0);
	for (std::uint32_t i = 0; i < KAOS_LOG_SLOTS + 10; i++) {
		put(0, "x\n");
	}
	read();
	CHECK(got.size() == KAOS_LOG_SLOTS && lost == 10);
	put(0, "y\n");
	slots[(head.next_seq - 1) % KAOS_LOG_SLOTS].seq = KAOS_LOG_SEQ_WRITING;
	put(0, "z\n");
	read();
	CHECK(lost == 11 && got.size() == 1 && got[0].second == "z");
}
