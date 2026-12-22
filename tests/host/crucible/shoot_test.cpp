// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// shoot_no_deadlock (LLD-01.5 §7, §8): three cores as threads. A holds a domain's lock and shoots
// B and C; B spins for that lock; C shoots A and B at the same time. All finish, because a spin
// answers. Each reads the page A keeps moving, and A writes the page's old frame with a plain
// store once its flush returns, so ThreadSanitizer checks the protocol's ordering too.
// The control: a spin that does not answer, which A's watchdog finds.
#include "../support/host_test.hpp"

#include <chrono>
#include <kaos/sync/native_world.hpp>
#include <mm/tlb.hpp>
#include <stdexcept>
#include <string>
#include <thread>

namespace mm = kaos::core::mm;
namespace sv = kaos::crucible::sv;
using kaos::sync::NativeWorld;
using kaos::sync::Order;
using mm::u16;
using mm::u32;
using mm::u64;
using Clock = std::chrono::steady_clock;

namespace {

constexpr u32 kCores = 3;
thread_local u32 t_core = 0;

struct ThreadPlatform {
	using W = NativeWorld;
	static constexpr u32 ASID_BITS_MAX = 16;
	mm::CoreTlb tlbs[kCores] = {};
	mm::ShootReq reqs[kCores] = {};
	u64 asid_lock = 0;
	u64 abort = 0;
	std::chrono::milliseconds watchdog{20'000};
	mm::Tlb<ThreadPlatform>* tlb = nullptr;

	u32 self() { return t_core; }
	mm::CoreTlb& core_tlb(u32 i) { return tlbs[i]; }
	mm::ShootReq& req(u32 i) { return reqs[i]; }
	u64 started() { return (u64{1} << kCores) - 1; }
	void switch_space(u64, u16, bool) {}
	u64 leave_root() { return 0; }
	void tlb_flush(u16, const u64*, u32, bool) {}
	void tlb_flush_global(const u64*, u32, bool) {}
	void tlb_flush_all() {}
	void icache_sync_local() {}
	void spin(u64* l, bool answers)
	{
		while (W::exchange(l, 1, Order::acquire) != 0) {
			if (W::load(&abort, Order::relaxed) != 0) {
				throw std::runtime_error("aborted");
			}
			if (answers) {
				tlb->answer_remote();
			}
			std::this_thread::yield();
		}
	}
	void lock() { spin(&asid_lock, true); }
	void unlock() { W::store(&asid_lock, 0, Order::release); }
	void send_ipi(u64, bool) {} // every thread polls
	u64 wait_begin() { return u64(Clock::now().time_since_epoch().count()); }
	void wait_step(u64 began, u64)
	{
		if (Clock::now() - Clock::time_point(Clock::duration(began)) > watchdog) {
			W::store(&abort, 1, Order::relaxed);
			throw std::runtime_error("a shootdown was not answered");
		}
		std::this_thread::yield();
	}
	void answered(u32) {}
};

struct Run {
	ThreadPlatform p;
	mm::Tlb<ThreadPlatform> tlb{p};
	sv::Space space{};
	u64 domain_lock = 0;
	u64 pte = 1;  // 1: `page` may be read; 0: unmapped
	u64 page = 0; // plain
	u64 sum[kCores] = {};
	u64 joined = 0, finished = 0;
	u64 held = 0, silent = 0; // the control: A has the lock; B is about to spin and answers no more
	std::string why[kCores];

	// Waits, answering, until every core has come here.
	void meet(u64& count)
	{
		(void)NativeWorld::fetch_add(&count, 1, Order::acq_rel);
		while (NativeWorld::load(&count, Order::acquire) != kCores &&
		       NativeWorld::load(&p.abort, Order::relaxed) == 0) {
			tlb.answer_remote();
			std::this_thread::yield();
		}
	}
	// Waits, answering, until `flag` is set.
	void await(u64& flag)
	{
		while (NativeWorld::load(&flag, Order::acquire) == 0 &&
		       NativeWorld::load(&p.abort, Order::relaxed) == 0) {
			tlb.answer_remote();
			std::this_thread::yield();
		}
	}
	void read_page()
	{
		if (NativeWorld::load(&pte, Order::acquire) != 0) {
			sum[t_core] += page;
		}
	}
	void flush_one()
	{
		sv::Gather g;
		g.space = &space;
		g.record(0x1'0000);
		tlb.flush(g);
	}
	void core(u32 me, u32 rounds, bool answers)
	{
		t_core = me;
		try {
			tlb.switch_to(space);
			meet(joined);
			for (u32 n = 0; n < rounds; n++) {
				read_page();
				if (me == 0) {
					p.spin(&domain_lock, true);
					if (!answers) { // the collision is certain, whatever the load
						NativeWorld::store(&held, 1, Order::release);
						await(silent);
					}
					NativeWorld::store(&pte, 0, Order::relaxed);
					flush_one();
					page = n; // the old frame's next user
					NativeWorld::store(&pte, 1, Order::release);
					NativeWorld::store(&domain_lock, 0, Order::release);
				} else if (me == 1) {
					if (!answers) {
						await(held);
						NativeWorld::store(&silent, 1, Order::release);
					}
					p.spin(&domain_lock, answers);
					NativeWorld::store(&domain_lock, 0, Order::release);
				} else {
					flush_one();
				}
			}
			meet(finished);
		} catch (const std::exception& e) {
			why[me] = e.what();
		}
	}
	std::string go(u32 rounds, bool answers)
	{
		p.tlb = &tlb;
		tlb.init(16, kCores);
		space.root_pa = 0x1000;
		std::thread t[kCores];
		for (u32 i = 0; i < kCores; i++) {
			t[i] = std::thread([this, i, rounds, answers] { core(i, rounds, answers); });
		}
		for (auto& x : t) {
			x.join();
		}
		return why[0] + why[1] + why[2];
	}
};

} // namespace

KTEST_CASE(shoot, no_deadlock)
{
	auto r = std::make_unique<Run>();
	const std::string why = r->go(3000, true);
	CHECK(why.empty());
	u32 sent = 0, answered = 0;
	for (const mm::CoreTlb& c : r->p.tlbs) {
		sent += c.sent;
		answered += c.answered;
	}
	CHECK(sent == 6000 && answered == 12'000);
}

KTEST_CASE(shoot, silent_spin_is_found)
{
	auto r = std::make_unique<Run>();
	r->p.watchdog = std::chrono::milliseconds(300);
	CHECK(r->go(1, false).find("not answered") != std::string::npos);
}
