// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The system log and the panic record (LLD-02.7 §4.8, §4.10) on the host. The log's world calls a
// reader after every store the writer makes, so each state another core could see is seen.
#include <cstring>
#include <debug/log_ring.hpp>
#include <debug/panic_record.hpp>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <kaos/sync/native_world.hpp>
#include <memory>
#include <string>

using namespace kaos::core::debug;

namespace {

struct WatchedWorld : kaos::sync::NativeWorld {
	static inline std::function<void()> after_store;
	static void store(void* p, std::uint64_t v, kaos::sync::Order o)
	{
		NativeWorld::store(p, v, o);
		if (after_store) {
			after_store();
		}
	}
};
using Log = LogRing<WatchedWorld>;

struct Pages {
	alignas(4096) unsigned char bytes[KAOS_LOG_PAGES * std::size_t{4096}]{};
	const kaos_log_header& header() const
	{
		return *reinterpret_cast<const kaos_log_header*>(bytes);
	}
	const kaos_log_slot& slot(std::uint64_t seq) const
	{
		return reinterpret_cast<const kaos_log_slot*>(bytes + 4096)[seq % KAOS_LOG_SLOTS];
	}
	// §4.10's reader: the record, or false.
	bool read(std::uint64_t seq, kaos_log_slot& out) const
	{
		const kaos_log_slot& s = slot(seq);
		const std::uint64_t before = WatchedWorld::load(&s.seq, kaos::sync::Order::acquire);
		std::memcpy(&out, &s, sizeof(out));
		const std::uint64_t after = WatchedWorld::load(&s.seq, kaos::sync::Order::acquire);
		return before == seq && after == seq;
	}
};

void put(Log& log, const std::string& s, std::uint32_t core = 0, std::uint64_t now = 1)
{
	log.append(core, now, s.data(), std::uint32_t(s.size()));
}
std::string end_of(const Log& log, std::uint32_t cap)
{
	std::string out(cap, '#');
	out.resize(log.tail(out.data(), cap));
	return out;
}

} // namespace

KTEST_CASE(log, records)
{
	const auto p = std::make_unique<Pages>();
	Log log(p->bytes);
	const std::string x41(41, 'x');
	put(log, "one\ntwo", 3, 77);
	put(log, x41 + "\n\n");
	const kaos_log_header& h = p->header();
	REQUIRE(h.magic == KAOS_LOG_MAGIC && h.nslots == 512 && h.slot_size == 64);
	REQUIRE(h.next_seq == 6 && h.boot_ns == 77);
	const std::string want[] = {"one\n", "two", std::string(40, 'x'), "x\n", "\n"};
	for (std::uint64_t s = 1; s <= 5; s++) {
		kaos_log_slot r{};
		REQUIRE(p->read(s, r) && std::string(r.text, r.len) == want[s - 1]);
		REQUIRE(r.core == (s <= 2 ? 3 : 0) && r.time_ns == (s <= 2 ? 77U : 1U));
		REQUIRE(r.kind == KAOS_LOG_KIND_TEXT && r.reserved == 0);
	}
	REQUIRE(end_of(log, 4032) == "one\ntwo" + x41 + "\n\n");
}

KTEST_CASE(log, tail_after_wrap)
{
	const auto p = std::make_unique<Pages>();
	Log log(p->bytes);
	REQUIRE(end_of(log, 100).empty());
	std::string all;
	for (int i = 0; i < 2000; i++) {
		const std::string line = "line " + std::to_string(i) + "\n";
		put(log, line);
		all += line;
	}
	// Whole records only, up to what fits; all 512 when there is room.
	REQUIRE(end_of(log, 25) == "line 1998\nline 1999\n");
	const std::string most = end_of(log, 100'000);
	REQUIRE(most == all.substr(all.size() - 512 * std::strlen("line 1999\n")));
}

KTEST_CASE(log, a_reader_at_every_store)
{
	const auto p = std::make_unique<Pages>();
	Log log(p->bytes);
	int torn = 0, read = 0;
	// Record s is ten copies of one letter that s chooses.
	WatchedWorld::after_store = [&] {
		const std::uint64_t next = p->header().next_seq;
		for (std::uint64_t s = next > 512 ? next - 512 : 1; s <= next; s++) {
			kaos_log_slot r{};
			if (p->read(s, r)) {
				const std::string want(10, char('a' + s % 26));
				torn += std::string(r.text, r.len) == want && r.time_ns == s ? 0 : 1;
				read++;
			}
		}
	};
	for (std::uint64_t s = 1; s <= 600; s++) {
		put(log, std::string(10, char('a' + s % 26)), 0, s);
	}
	WatchedWorld::after_store = nullptr;
	CHECK_MSG(torn == 0, "a reader kept a record that was being written");
	REQUIRE(read > 600);
}

KTEST_CASE(panic, record)
{
	const auto r = std::make_unique<PanicRecord>();
	REQUIRE(panic_check(*r) == Found::None);
	std::memset(r.get(), 0xA5, sizeof(*r)); // power-up noise
	REQUIRE(panic_check(*r) == Found::None);
	const char text[] = "PANIC BOOT core 1: a test 0x2a\n";
	std::memcpy(r->text, text, sizeof(text) - 1);
	panic_seal(*r, PanicReason::Boot, 1, 99, {.pc = 4, .scause = 5, .stval = 6}, sizeof(text) - 1);
	REQUIRE(panic_check(*r) == Found::Good);
	REQUIRE(std::memcmp(&r->magic, "KAOSPANC", 8) == 0);
	// Any byte it covers, and a length that would run off the page.
	auto* b = reinterpret_cast<unsigned char*>(r.get());
	for (std::size_t i = 8; i < 64 + sizeof(text) - 1; i++) {
		b[i] ^= 1;
		CHECK_MSG(panic_check(*r) == Found::Corrupt, "a spoilt byte was believed");
		b[i] ^= 1;
	}
	r->length = 0xFFFF'FFFF;
	REQUIRE(panic_check(*r) == Found::Corrupt);
	panic_seal(*r, PanicReason::Assert, 0, 0, {}, kPanicText); // full
	REQUIRE(panic_check(*r) == Found::Good);
}
