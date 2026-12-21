// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The inline helpers of kaos/abi (LLD-02.1 §3.1, §3.2, §4.9): handle fields, the meta word,
// ticks to nanoseconds, and the support page's sequence readers against a writer at full rate.
// Layouts are checked at compile time (check-abi-layout) and numbers by the golden file.
#include <atomic>
#include <cstdint>
#include <kaos/abi/abi.h>
#include <kaos/ktest/ktest.hpp>
#include <memory>
#include <thread>

KTEST_CASE(abi_helpers, handle_fields)
{
	const kaos_handle_t h = kaos_handle_make(0xABCDEF, 0x12345);
	CHECK(kaos_handle_slot(h) == 0xABCDEFu);
	CHECK(kaos_handle_gen(h) == 0x12345u);
	CHECK(kaos_handle_make(0x1000000, 1) == kaos_handle_make(0, 1)); // a slot is 24 bits
	CHECK(kaos_handle_gen(kaos_handle_make(7, KAOS_HANDLE_GEN_MAX)) == KAOS_HANDLE_GEN_MAX);
	CHECK(kaos_handle_slot(KAOS_HANDLE_NULL) == 0u);
}

KTEST_CASE(abi_helpers, meta_word)
{
	const std::uint64_t m = kaos_meta(32, 3);
	CHECK(kaos_meta_words(m) == 32u);
	CHECK(kaos_meta_caps(m) == 3u);
	CHECK((m & KAOS_META_SEND_RESERVED) == 0);
	CHECK(!kaos_meta_from_kernel(m));
	const std::uint64_t k = KAOS_META_KERNEL | (2ull << KAOS_META_RECV_CAPS_SHIFT) | 5;
	CHECK(kaos_meta_from_kernel(k));
	CHECK(kaos_meta_recv_caps(k) == 2u);
	CHECK(kaos_meta_words(k) == 5u);
	CHECK((k & KAOS_META_SEND_RESERVED) != 0); // a sender may not set bit 63
	CHECK(((1ull << 6) & KAOS_META_SEND_RESERVED) != 0);
	CHECK(((1ull << 10) & KAOS_META_SEND_RESERVED) != 0);
}

namespace {

// The kernel's choice (§4.9): shift 32, mult = round(10^9 << 32 / hz).
std::uint64_t mult_for(std::uint64_t hz)
{
	const unsigned __int128 num = static_cast<unsigned __int128>(1'000'000'000) << 32;
	return static_cast<std::uint64_t>((num + hz / 2) / hz);
}

} // namespace

KTEST_CASE(abi_helpers, ticks_to_ns)
{
	auto sp = std::make_unique<kaos_support_page>();
	sp->ticks_to_ns_shift = KAOS_TICKS_TO_NS_SHIFT;
	sp->ticks_to_ns_mult = mult_for(10'000'000); // QEMU virt
	CHECK(kaos_ticks_to_ns(sp.get(), 10'000'000) == 1'000'000'000u);
	CHECK(kaos_ticks_to_ns(sp.get(), 1) == 100u);
	sp->ticks_to_ns_mult = mult_for(24'000'000); // K1
	CHECK(kaos_ticks_to_ns(sp.get(), 24'000'000) == 1'000'000'000u);
	// A day of ticks at 24 MHz does not overflow (the 128-bit product), and is off only by mult's
	// rounding: a relative error of at most 0.5 / mult, about 241 ns in a day.
	const std::uint64_t day = 24'000'000ull * 86'400;
	const std::uint64_t ns = kaos_ticks_to_ns(sp.get(), day);
	const std::uint64_t want = 86'400'000'000'000ull;
	const std::uint64_t bound = want / (2 * sp->ticks_to_ns_mult) + 1;
	CHECK(ns + bound >= want && ns <= want + bound);
}

// The writer's side of the sequence protocol (§4.9), as the kernel does it.
// The three fields a reader must see untorn, each through its own pointer.
static void seq_write(std::uint64_t* seq, std::uint64_t* const (&f)[3], std::uint64_t v)
{
	const std::uint64_t s = __atomic_load_n(seq, __ATOMIC_RELAXED);
	__atomic_store_n(seq, s + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE); // fence w,w (and r)
	for (int i = 0; i < 3; ++i) {
		__atomic_store_n(f[i], v, __ATOMIC_RELAXED);
	}
	__atomic_store_n(seq, s + 2, __ATOMIC_RELEASE);
}

KTEST_CASE(abi_helpers, seq_readers_untorn)
{
	auto sp = std::make_unique<kaos_support_page>();
	std::atomic<bool> stop{false};
	std::thread writer([&] {
		std::uint64_t v = 0;
		while (!stop.load(std::memory_order_relaxed)) {
			++v;
			seq_write(&sp->utc_seq, {&sp->utc_seconds, &sp->utc_nanoseconds, &sp->utc_ticks_at}, v);
			seq_write(&sp->mem_seq, {&sp->frames_total, &sp->frames_free, &sp->frames_counted_ns},
			          v);
			seq_write(&sp->core_load[63].seq,
			          {&sp->core_load[63].busy_ns, &sp->core_load[63].since_ns,
			           &sp->core_load[63].running},
			          v);
		}
	});
	int torn = 0;
	std::uint64_t last = 0;
	bool backwards = false;
	for (int i = 0; i < 1'000'000 / 3; ++i) {
		const kaos_utc u = kaos_support_utc(sp.get());
		torn += !(u.seconds == u.nanoseconds && u.nanoseconds == u.ticks_at);
		const kaos_mem_counts m = kaos_support_mem(sp.get());
		torn += !(m.frames_total == m.frames_free && m.frames_free == m.counted_ns);
		const kaos_load l = kaos_support_load(sp.get(), 63);
		torn += !(l.busy_ns == l.since_ns && l.since_ns == l.running);
		backwards |= u.seconds < last;
		last = u.seconds;
	}
	stop = true;
	writer.join();
	CHECK_MSG(torn == 0, "torn reads");
	CHECK(!backwards);
}
