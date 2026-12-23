// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The debug call and the fault endpoint on Crucible-Host (LLD-02.7 §8), on ipc_test's rig: one
// domain stops, reads and writes the threads and the memory of others.
#include "ipc_rig.hpp"

#include <algorithm>
#include <debug/stops.hpp>
#include <random>

using HostDebug = core::debug::Debug<HostKernel::P>;

namespace {

constexpr uint64_t kPage = 4096, kData = 0x80'0000, kVa = 0x100'0000;
constexpr uint64_t kReadWrite = uint64_t{KAOS_PROT_READ} | KAOS_PROT_WRITE;

UserStep debug(uint64_t op, uint64_t h, uint64_t a = 0, uint64_t b = 0, uint64_t c = 0)
{
	return user_call(KAOS_SYS_DEBUG, op, h, a, b, c);
}
UserStep load(uint64_t va)
{
	return {host::UserAction::load, {va, 8}};
}
UserStep store(uint64_t va, uint64_t v)
{
	return {host::UserAction::store, {va, v, 8}};
}
UserStep jump(uint64_t va)
{
	return {host::UserAction::exec_fault, {va}};
}

// `g` debugs. It has a page of its own for what it is told.
struct Bench : Rig {
	Party& g;
	uint64_t* data = nullptr;

	explicit Bench(host::HostMachine& machine, uint32_t slots = 512)
	    : Rig(machine, 1, slots), g(party())
	{
		m.on_core(0, [&] {
			const uint64_t p = k.map_page(*g.d, kData, sv::ProtR | sv::ProtW);
			data = reinterpret_cast<uint64_t*>(m.phys(p << 12, kPage));
		});
	}
	kaos_regs& regs() const { return *reinterpret_cast<kaos_regs*>(data); }
	uint64_t of(const Party& p, uint32_t rights = kAll) { return give(g, p.t->header, rights); }
	uint64_t domain_of(const Party& p, uint32_t rights = kAll)
	{
		return give(g, p.d->header, rights);
	}
	Answer stop(uint64_t t) { return run(g, debug(KAOS_DEBUG_OP_STOP, t)); }
	Answer resume(uint64_t t) { return run(g, debug(KAOS_DEBUG_OP_RESUME, t)); }
	Answer get(uint64_t t) { return run(g, debug(KAOS_DEBUG_OP_REGS_GET, t, kData)); }
	Answer set(uint64_t t) { return run(g, debug(KAOS_DEBUG_OP_REGS_SET, t, kData)); }
	Answer read(uint64_t d, uint64_t va, uint64_t n)
	{
		return run(g, debug(KAOS_DEBUG_OP_MEM_READ, d, va, kData, n));
	}
	Answer write(uint64_t d, uint64_t va, uint64_t n)
	{
		return run(g, debug(KAOS_DEBUG_OP_MEM_WRITE, d, va, kData, n));
	}
	static bool parked(const Party& p) { return Threads::state(*p.t) == State::Parked; }
	static uint64_t pc(const Party& p) { return crucible::frame_pc(Threads::saved(*p.t).frame); }
};

} // namespace

// ---- §3.2 -------------------------------------------------------------------------------------

KTEST_CASE(dbg, regs_rotation)
{
	std::mt19937_64 rng(kt_.seed + 1);
	for (int i = 0; i < 100; i++) {
		kaos_regs in{}, out{};
		in.pc = rng();
		for (uint64_t& x : in.x) {
			x = rng();
		}
		Frame f{};
		HostDebug::from_regs(in, f);
		HostDebug::to_regs(f, out);
		CHECK(std::memcmp(&in, &out, sizeof(in)) == 0);
		uint64_t words[36];
		std::memcpy(words, &f, sizeof(words));
		CHECK(words[31] == in.pc && words[4] == in.x[4]); // x5 is in both the fifth of the x
	}
}
KTEST_CASE(dbg, regs_set_flags)
{
	Frame f{};
	f.flags = ~uint64_t{0};
	f.sstatus = 5;
	f.scause = 6;
	f.stval = 7;
	HostDebug::from_regs({}, f);
	CHECK((f.flags & 7) == 0 && f.sstatus == 5 && f.scause == 6 && f.stval == 7);
}

// ---- §4.2 to §4.5 -----------------------------------------------------------------------------

// A stop ends a wait whose call can be made again, and the call is made again when it is resumed.
KAOS_HOST_TEST(dbg, stop_restartable, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& s = r.party();
	const uint64_t e = r.endpoint(s), t = r.of(s);
	core::ipc::EndpointSlot& slot = r.slot(s, e);
	CHECK(r.run(s, recv(e)).status == 999);
	const uint64_t at = r.pc(s);
	Answer a = r.get(t);
	CHECK(a.status == KAOS_OK && a.r1 == KAOS_WAIT_RESTARTABLE && a.r3 == 0);
	CHECK_MSG(r.regs().pc == at - 4, "a thread in a wait is not shown at its call");
	CHECK(r.regs().x[16] == KAOS_SYS_IPC_RECV && r.regs().x[9] == e);
	CHECK(r.set(t).status == KAOS_NOT_STOPPED);
	a = r.stop(t);
	CHECK(a.status == KAOS_OK && a.r1 == 1);
	r.settle();
	CHECK_MSG(r.parked(s) && r.pc(s) == at - 4 && slot.recv_count == 0, "a wait that a stop ends");
	a = r.get(t);
	CHECK(a.status == KAOS_OK && a.r1 == KAOS_WAIT_RESTARTABLE && a.r3 == KAOS_DEBUG_FRAME_REWOUND);
	CHECK_MSG(r.regs().pc == at - 4, "rewound twice");
	// Another stop and one resume: it stays.
	CHECK(r.stop(t).r1 == 2);
	CHECK(r.resume(t).r1 == 1);
	CHECK_MSG(r.parked(s), "a thread ran with a stop on it");
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK_MSG(s.busy && !r.parked(s) && slot.recv_count == 1 && r.pc(s) == at,
	          "the call was not made again");
	CHECK(r.resume(t).status == KAOS_INVALID);
	// It is a wait like any other.
	Party& c = r.party();
	CHECK(r.run(c, call(r.give(c, slot.header, KAOS_RIGHT_CALL), 77)).status == 999);
	CHECK(!s.busy && s.last.status == KAOS_OK && s.last.r1 == 77);
	CHECK(r.run(s, reply(s.last.r4, 78)).status == KAOS_OK && c.last.r1 == 78);
	CHECK(r.all_back());
}

// The other three waits; a deadline that passes while it is stopped counts.
KAOS_HOST_TEST(dbg, stop_waits, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& s = r.party();
	const uint64_t t = r.of(s);
	const uint64_t sig = r.run(s, user_call(KAOS_SYS_SIGNAL_CREATE, 0)).r1;
	const uint64_t set = r.run(s, user_call(KAOS_SYS_WAITSET_CREATE)).r1;
	m.on_core(0, [&] { (void)r.k.map_page(*s.d, kData, sv::ProtR | sv::ProtW); });
	CHECK(r.run(s, user_call(KAOS_SYS_WAITSET_WATCH, set, sig, 2, 9)).status == KAOS_OK);
	const uint64_t mine = r.give(r.g, *r.named(sig, &s.d->table), kAll | KAOS_RIGHT_RAISE);
	const auto raise = [&](uint64_t bits) {
		return r.run(r.g, user_call(KAOS_SYS_SIGNAL_RAISE, mine, bits)).status;
	};
	CHECK(r.run(s, user_call(KAOS_SYS_SIGNAL_WAIT, sig, 1, 0)).status == 999);
	CHECK(r.stop(t).status == KAOS_OK && r.parked(s));
	CHECK(raise(1) == KAOS_OK && r.parked(s));
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK(!s.busy && s.last.status == KAOS_OK && s.last.r1 == 1);

	CHECK(r.run(s, user_call(KAOS_SYS_WAITSET_WAIT, set, kData, 4, 0)).status == 999);
	CHECK(r.stop(t).status == KAOS_OK && r.parked(s));
	CHECK(raise(2) == KAOS_OK && r.parked(s));
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK(!s.busy && s.last.status == KAOS_OK && s.last.r1 == 1);

	const uint64_t mem = r.run(s, user_call(KAOS_SYS_MEM_CREATE, 1, 0, 0)).r1;
	const uint64_t self = r.give(s, s.d->header, kAll);
	CHECK(r.run(s, user_call(KAOS_SYS_VM_MAP, self, mem, 0, 1, kVa, KAOS_MAP_FIXED | kReadWrite))
	          .status == KAOS_OK);
	CHECK(r.run(s, user_call(KAOS_SYS_ADDR_WAIT, kVa, 0, 0, 0)).status == 999);
	CHECK(r.stop(t).status == KAOS_OK && r.parked(s));
	r.data[0] = 5;
	CHECK(r.write(r.domain_of(s), kVa, 1).status == KAOS_OK); // it will not sleep again
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK_MSG(!s.busy && s.last.status == KAOS_WOULD_BLOCK, "the word was not looked at again");
	const uint64_t soon = HostKernel::P::now_ns() + 1'000'000;
	CHECK(r.run(s, user_call(KAOS_SYS_ADDR_WAIT, kVa, 5, soon, 0)).status == 999);
	CHECK(r.stop(t).status == KAOS_OK && r.parked(s));
	m.clock().advance(2'000'000);
	r.settle();
	CHECK_MSG(r.parked(s), "a deadline ended a stop");
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK(!s.busy && s.last.status == KAOS_TIMED_OUT);
	CHECK(r.all_back());
}

// A call that will be answered is not touched: the thread parks when it is.
KAOS_HOST_TEST(dbg, stop_committed, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party &s = r.party(), &c = r.party();
	const uint64_t e = r.endpoint(s), t = r.of(c);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, call(to, 5)).status == 999);
	Answer a = r.get(t);
	CHECK(a.status == KAOS_OK && a.r1 == KAOS_WAIT_COMMITTED && r.regs().pc == r.pc(c));
	CHECK(r.set(t).status == KAOS_NOT_STOPPED);
	CHECK(r.stop(t).r1 == 1);
	r.settle();
	CHECK_MSG(!r.parked(c) && r.slot(s, e).queued == 1, "a stop ended a call");
	a = r.run(s, recv(e));
	CHECK(a.r1 == 5);
	CHECK(!r.parked(c) && r.get(t).r1 == KAOS_WAIT_COMMITTED); // taken now
	CHECK(r.run(s, reply(a.r4, 6)).status == KAOS_OK);
	r.settle();
	CHECK_MSG(r.parked(c) && c.busy, "a stopped thread had its answer and ran");
	a = r.get(t);
	CHECK(a.status == KAOS_OK && a.r1 == KAOS_WAIT_NONE);
	CHECK(r.regs().x[9] == KAOS_OK && r.regs().x[10] == 6);
	// Its registers are the debugger's now: another answer.
	r.regs().x[10] = 1234;
	CHECK(r.set(t).status == KAOS_OK);
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == 1234);
	CHECK(r.slot(s, e).queued == 0);
	CHECK(r.all_back());
}

// §4.4's table, §6's, and what a kill does to a stopped thread.
KAOS_HOST_TEST(dbg, status_table, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	const auto is = [&](Answer got, uint64_t want, const char* what) {
		CHECK_MSG(got.status == want, what);
	};
	Party& p = r.party();
	const uint64_t t = r.of(p), d = r.domain_of(p);
	// Running or about to.
	is(r.get(t), KAOS_BUSY, "a ready thread's registers");
	is(r.set(t), KAOS_NOT_STOPPED, "a ready thread's registers written");
	CHECK(r.stop(t).r1 == 1);
	r.settle();
	CHECK(r.parked(p)); // from its way out, without a call
	CHECK(r.get(t).r1 == KAOS_WAIT_NONE);
	kaos_thread_info i{};
	is(r.run(r.g, user_call(KAOS_SYS_THREAD_INFO, t, kData)), KAOS_OK, "thread_info");
	std::memcpy(&i, r.data, sizeof(i));
	CHECK(i.state == KAOS_THREAD_PARKED && i.stop_count == 1 && i.wait_serial != 0);
	p.t->stop_count = core::sched::kStopMax;
	is(r.stop(t), KAOS_LIMIT, "one stop too many");
	p.t->stop_count = 1;
	is(r.run(r.g, debug(KAOS_DEBUG_OP_REGS_GET, t, kData + 4)), KAOS_BAD_ADDRESS, "unaligned");
	is(r.run(r.g, debug(KAOS_DEBUG_OP_REGS_GET, t, kVa)), KAOS_BAD_ADDRESS, "unmapped");
	is(r.run(r.g, debug(KAOS_DEBUG_OP_REGS_SET, t, kVa)), KAOS_BAD_ADDRESS, "unmapped, a set");
	// The caller itself, and what is no thread.
	const uint64_t me = r.of(r.g);
	is(r.stop(me), KAOS_INVALID, "the caller's own stop");
	is(r.get(me), KAOS_INVALID, "the caller's own registers");
	is(r.stop(d), KAOS_BAD_HANDLE, "a domain's stop");
	is(r.read(t, kVa, 1), KAOS_BAD_HANDLE, "a thread's memory");
	is(r.run(r.g, debug(KAOS_DEBUG_OP_INTERPOSE, d)), KAOS_UNSUPPORTED, "op 8");
	is(r.run(r.g, debug(99, d)), KAOS_UNSUPPORTED, "op 99");
	// Rights.
	const uint64_t look = r.of(p, KAOS_RIGHT_INSPECT), poke = r.of(p, KAOS_RIGHT_DEBUG);
	is(r.stop(look), KAOS_NO_RIGHTS, "STOP");
	is(r.resume(look), KAOS_NO_RIGHTS, "RESUME");
	is(r.set(look), KAOS_NO_RIGHTS, "REGS_SET");
	is(r.get(look), KAOS_OK, "REGS_GET");
	is(r.get(poke), KAOS_NO_RIGHTS, "REGS_GET without INSPECT");
	const uint64_t dlook = r.domain_of(p, KAOS_RIGHT_INSPECT);
	is(r.write(dlook, kVa, 1), KAOS_NO_RIGHTS, "MEM_WRITE");
	is(r.read(r.domain_of(p, KAOS_RIGHT_DEBUG), kVa, 1), KAOS_NO_RIGHTS, "MEM_READ");
	// Not started: its entry's registers, to read and to write.
	uint64_t h = 0;
	m.on_core(0, [&] {
		(void)Threads::thread_create(*r.g.d, *r.x, {.pc = 0x9000, .sp = 0x7000}, kAll, r.g.d->table,
		                             h);
	});
	is(r.get(h), KAOS_OK, "a thread that has not started");
	CHECK(r.regs().pc == 0x9000 && r.regs().x[1] == 0x7000);
	r.regs().x[1] = 0x6000;
	is(r.set(h), KAOS_OK, "the same, written");
	is(r.get(h), KAOS_OK, "and read");
	CHECK(r.regs().x[1] == 0x6000);
	CHECK(r.stop(h).r1 == 1);
	// Stopped, then killed.
	r.kill(p);
	CHECK_MSG(Threads::state(*p.t) == State::Exited, "a kill did not end a stopped thread");
	const Answer a = r.stop(t);
	CHECK(a.status == KAOS_OK && a.r1 == 0);
	is(r.get(t), KAOS_NOT_STOPPED, "an exited thread's registers");
	is(r.set(t), KAOS_NOT_STOPPED, "an exited thread's registers written");
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	is(r.read(d, kVa, 1), KAOS_REVOKED, "a dead domain's memory");
	CHECK(r.run(r.g, user_call(KAOS_SYS_THREAD_CTL, KAOS_THREAD_OP_KILL, h, 0)).status == KAOS_OK);
	CHECK(r.all_back());
}

// ---- §4.11 ------------------------------------------------------------------------------------

// More threads than a step looks at, some of them stopped by themselves too, and one that is made
// while the domain is held.
KAOS_HOST_TEST(dbg, domain_stop, MachineBuilder::qemu_virt().cores(1))
{
	using Stops = core::debug::DomainStops<HostKernel::P>;
	constexpr uint32_t kMany = obj::kStepUnits + 6;
	Bench r(m, 1024);
	std::vector<Party*> all{&r.party()};
	DomainSlot& d = *all[0]->d;
	while (all.size() < kMany) {
		all.push_back(&r.party(&d, false));
	}
	const auto stopped = [&] {
		return std::ranges::count_if(all, [](const Party* p) {
			return (__atomic_load_n(&p->t->orders, __ATOMIC_ACQUIRE) & core::sched::kStopPending) !=
			       0;
		});
	};
	uint32_t steps = 0, notes = 0;
	const auto stop = [&] {
		obj::Status st = obj::Status::ok;
		r.m.on_core(0, [&] {
			typename Stops::Job j{};
			for (bool over = false; !over && st == obj::Status::ok; steps++) {
				st = Stops::stop_step(d, j, over, [&] { notes++; });
			}
		});
		return st;
	};
	const auto resume = [&] {
		r.m.on_core(0, [&] {
			typename Stops::Job j{};
			while (!Stops::resume_step(d, j)) {
			}
		});
	};
	const uint64_t t = r.of(*all[3]);
	CHECK(r.stop(t).r1 == 1);
	CHECK(stop() == obj::Status::ok && notes == 1 && d.stop_count == 1);
	CHECK_MSG(steps == 3, "a walk in steps of the wrong size");
	CHECK_MSG(stopped() == kMany, "a thread of a stopped domain is not");
	all.push_back(&r.party(&d, false));
	CHECK_MSG(stopped() == kMany + 1, "a thread was not born stopped");
	(void)r.m.run_until(
	    [&] { return std::ranges::all_of(all, [](Party* p) { return Bench::parked(*p); }); },
	    100'000);
	CHECK(std::ranges::all_of(all, [](Party* p) { return Bench::parked(*p); }));
	CHECK(r.resume(t).status == KAOS_OK);
	CHECK_MSG(r.parked(*all[3]), "a thread ran with a stop on its domain");
	// Another holder, and its end.
	CHECK(stop() == obj::Status::ok && d.stop_count == 2);
	resume();
	CHECK(stopped() == kMany + 1);
	CHECK(r.stop(t).r1 == 1);
	resume();
	CHECK_MSG(stopped() == 1 && r.parked(*all[3]) && !r.parked(*all[4]) && d.stop_count == 0,
	          "the end of a domain's stop is not the end of its threads' own");
	CHECK(r.resume(t).status == KAOS_OK && stopped() == 0);
	d.stop_count = core::sched::kStopMax;
	CHECK(stop() == obj::Status::limit && notes == 2);
	d.stop_count = 0;
	r.m.on_core(0, [&] { (void)Sched::Reap::kill(d, 0); });
	CHECK(stop() == obj::Status::revoked && notes == 2 && d.stop_count == 0);
	CHECK(r.all_back());
}

// ---- §4.6 -------------------------------------------------------------------------------------

KAOS_HOST_TEST(dbg, memory, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& p = r.party();
	const uint64_t d = r.domain_of(p), self = r.give(p, p.d->header, kAll);
	const auto is = [&](Answer got, uint64_t want, const char* what) {
		CHECK_MSG(got.status == want, what);
	};
	const auto map = [&](uint64_t mem, uint64_t pages, uint64_t va, uint64_t prot) {
		return r.run(p, user_call(KAOS_SYS_VM_MAP, self, mem, 0, pages, va, KAOS_MAP_FIXED | prot))
		    .status;
	};
	const uint64_t zero = r.run(p, user_call(KAOS_SYS_MEM_CREATE, 2, 0, 0)).r1;
	CHECK(map(zero, 2, kVa, kReadWrite) == KAOS_OK);
	const auto& slot = core::vm::memory_of(*r.named(zero, &p.d->table));
	std::fill_n(r.data, 32, 1);
	const uint64_t frames = r.k.frames_out;
	is(r.read(d, kVa + kPage - 128, 32), KAOS_OK, "a read of holes");
	CHECK_MSG(std::all_of(r.data, r.data + 32, [](uint64_t w) { return w == 0; }), "not zeroes");
	CHECK_MSG(slot.resident == 0 && r.k.frames_out == frames, "a read made a page");
	// Over both pages.
	for (uint64_t i = 0; i < 32; i++) {
		r.data[i] = 100 + i;
	}
	is(r.write(d, kVa + kPage - 128, 32), KAOS_OK, "a write");
	CHECK(slot.resident == 2);
	CHECK(r.run(p, load(kVa + kPage - 8)).status == 115 &&
	      r.run(p, load(kVa + kPage)).status == 116);
	CHECK(r.run(p, store(kVa + kPage, 7)).status != 999);
	is(r.read(d, kVa + kPage - 8, 2), KAOS_OK, "a read");
	CHECK(r.data[0] == 115 && r.data[1] == 7);
	// The arguments.
	is(r.read(d, kVa + 4, 1), KAOS_INVALID, "an unaligned address");
	is(r.read(d, kVa, 0), KAOS_INVALID, "no words");
	is(r.read(d, kVa, 33), KAOS_INVALID, "33 words");
	is(r.read(d, kVa - 8, 2), KAOS_INVALID, "below the mapping");
	is(r.read(d, kVa + 2 * kPage - 8, 2), KAOS_INVALID, "beyond it");
	is(r.read(d, ~uint64_t{7}, 2), KAOS_INVALID, "the last address");
	is(r.run(r.g, debug(KAOS_DEBUG_OP_MEM_READ, d, kVa, kVa, 1)), KAOS_BAD_ADDRESS, "no buffer");
	is(r.run(r.g, debug(KAOS_DEBUG_OP_MEM_WRITE, d, kVa, kVa, 1)), KAOS_BAD_ADDRESS, "nor here");
	// Read-only.
	CHECK(map(zero, 1, kVa + 0x10000, KAOS_PROT_READ) == KAOS_OK);
	is(r.read(d, kVa + 0x10000, 1), KAOS_OK, "a read-only page");
	is(r.write(d, kVa + 0x10000, 1), KAOS_NO_RIGHTS, "a read-only page written");
	// A pager's.
	const uint64_t e = r.endpoint(p);
	const uint64_t paged = r.run(p, user_call(KAOS_SYS_MEM_CREATE, 1, KAOS_MEM_PAGED, 0, e)).r1;
	CHECK(map(paged, 1, kVa + 0x20000, kReadWrite) == KAOS_OK);
	is(r.read(d, kVa + 0x20000, 1), KAOS_WOULD_BLOCK, "a page to be brought");
	is(r.write(d, kVa + 0x20000, 1), KAOS_WOULD_BLOCK, "the same, written");
	// A device's.
	p.d->authorities |= KAOS_AUTH_HARDWARE;
	const uint64_t lease = r.run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_ROOT)).r1;
	const uint64_t w =
	    r.run(p, user_call(KAOS_SYS_LEASE, KAOS_LEASE_OP_WINDOW, lease, 0x1010'0000, 1, 0)).r1;
	CHECK(map(w, 1, kVa + 0x30000, kReadWrite) == KAOS_OK);
	is(r.read(d, kVa + 0x30000, 1), KAOS_NO_RIGHTS, "a device's registers");
	is(r.write(d, kVa + 0x30000, 1), KAOS_NO_RIGHTS, "the same, written");
	// No frame for it.
	const uint64_t more = r.run(p, user_call(KAOS_SYS_MEM_CREATE, 1, 0, 0)).r1;
	CHECK(map(more, 1, kVa + 0x40000, kReadWrite) == KAOS_OK);
	r.k.refuse_after = 0;
	is(r.write(d, kVa + 0x40000, 1), KAOS_NO_MEMORY, "no frame");
	is(r.read(d, kVa + 0x40000, 1), KAOS_OK, "a read needs none");
	r.k.refuse_after = -1;
	is(r.write(d, kVa + 0x40000, 1), KAOS_OK, "a frame");
	CHECK(r.all_back());
}

// ---- §4.1 -------------------------------------------------------------------------------------

// More threads than a step looks at; others come and go between the calls.
KAOS_HOST_TEST(dbg, threads_cursor, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint32_t kThreads = 900;
	Bench r(m, 2048);
	DomainSlot& d = r.domain();
	const uint64_t h = r.give(r.g, d.header, kAll);
	std::vector<uint64_t> handle(kThreads), koid(kThreads);
	const auto make = [&](uint32_t i) {
		// From blocks of every core: their order is not the threads'.
		(void)Threads::thread_create(d, *r.x, {.pc = 0x1000}, kAll, r.root, handle[i], &koid[i]);
	};
	m.on_core(0, [&] {
		for (uint32_t i = 0; i < kThreads; i++) {
			make(i);
		}
	});
	CHECK(std::ranges::is_sorted(koid));
	std::vector<uint64_t> seen;
	std::vector<bool> stays(kThreads, true);
	const std::vector<uint64_t> first = koid;
	uint64_t cursor = 0;
	uint32_t calls = 0;
	do {
		const Answer a = r.run(r.g, debug(KAOS_DEBUG_OP_THREADS, h, cursor, kData, 32));
		CHECK(a.status == KAOS_OK && a.r1 != 0 && a.r1 <= 32);
		seen.insert(seen.end(), r.data, r.data + a.r1);
		cursor = a.r2;
		m.on_core(0, [&] { // one far behind, one at the cursor, one ahead; and a new one each
			for (const uint32_t i : {calls, calls * 32 + 31, kThreads - 1 - calls}) {
				if (i < kThreads && stays[i]) {
					stays[i] = false;
					Sched::kill(core::sched::thread_of(*r.named(handle[i])), 0);
					Sched::schedule(0);
					(void)r.k.kernel.cap_close(r.root, handle[i], false);
					make(i);
				}
			}
		});
		calls++;
	} while (cursor != 0 && calls < 1000);
	CHECK_MSG(calls < 40, "calls that had hardly a thread");
	CHECK(std::ranges::is_sorted(seen));
	CHECK_MSG(std::ranges::adjacent_find(seen) == seen.end(), "a thread twice");
	uint32_t missed = 0;
	for (uint32_t i = 0; i < kThreads; i++) {
		missed += stays[i] && !std::ranges::binary_search(seen, first[i]) ? 1 : 0;
	}
	CHECK_MSG(missed == 0, "a thread that was there throughout is missing");
	// By koid, near the end of the list.
	uint32_t last = kThreads - 1;
	while (!stays[last]) {
		last--;
	}
	Answer a = r.run(r.g, debug(KAOS_DEBUG_OP_OPEN, h, koid[last]));
	CHECK(a.status == KAOS_OK);
	CHECK(r.named(a.r1, &r.g.d->table) == r.named(handle[last]));
	CHECK(r.run(r.g, close(a.r1)).status == KAOS_OK);
	const uint64_t look = r.give(r.g, d.header, KAOS_RIGHT_INSPECT);
	a = r.run(r.g, debug(KAOS_DEBUG_OP_OPEN, look, koid[last]));
	CHECK(a.status == KAOS_OK && r.get(a.r1).status == KAOS_OK);
	CHECK(r.stop(a.r1).status == KAOS_NO_RIGHTS);
	CHECK(r.run(r.g, debug(KAOS_DEBUG_OP_OPEN, h, 1)).status == KAOS_INVALID);
	CHECK(r.run(r.g, debug(KAOS_DEBUG_OP_OPEN, h, r.g.koid)).status == KAOS_INVALID);
	CHECK(r.run(r.g, debug(KAOS_DEBUG_OP_THREADS, h, 0, kData, 33)).status == KAOS_INVALID);
	CHECK(r.run(r.g, debug(KAOS_DEBUG_OP_THREADS, h, 0, kData, 0)).status == KAOS_INVALID);
	CHECK(r.run(r.g, debug(KAOS_DEBUG_OP_THREADS, h, 0, kVa, 1)).status == KAOS_BAD_ADDRESS);
	m.on_core(0, [&] {
		(void)Sched::Reap::kill(d, 0);
		r.k.reclaim_all();
		Sched::schedule(0);
		for (const uint64_t t : handle) {
			(void)r.k.kernel.cap_close(r.root, t, false);
		}
		r.k.reclaim_all();
	});
	CHECK(r.all_back());
}

// ---- The fault endpoint (LLD-02.1 §3.5) -------------------------------------------------------

namespace {
UserStep bind(uint64_t d, uint64_t e)
{
	return user_call(KAOS_SYS_FAULT_BIND, d, e);
}
} // namespace

KAOS_HOST_TEST(fault, verdicts, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& g = r.g;
	Party& p = r.party();
	const uint64_t e = r.endpoint(g), d = r.domain_of(p);
	const uint64_t badge = r.run(g, user_call(KAOS_SYS_BADGE_MINT, e, 42)).r1;
	CHECK(r.run(g, bind(d, badge)).status == KAOS_OK);
	CHECK(r.run(g, close(badge)).status == KAOS_OK); // the domain keeps it
	Threads::saved(*p.t).frame.x[1] = 0x5550;
	const auto taken = [&](uint64_t kind, uint64_t address, uint64_t flags) {
		const Answer a = r.run(g, recv(e));
		CHECK(a.status == KAOS_OK && a.r1 == KAOS_KMSG_FAULT && a.r3 == 42);
		CHECK(a.r2 == (KAOS_META_KERNEL | KAOS_KMSG_FAULT_WORDS));
		CHECK(g.page[KAOS_FAULT_W_KOID] == p.koid && g.page[KAOS_FAULT_W_KIND] == kind);
		CHECK(g.page[KAOS_FAULT_W_ADDRESS] == address && g.page[KAOS_FAULT_W_FLAGS] == flags);
		CHECK(g.page[KAOS_FAULT_W_PC] == r.pc(p) && g.page[KAOS_FAULT_W_SP] == 0x5550);
		return a.r4;
	};
	// RESUME: with the page there now, the store is made; without it, the fault is another.
	const uint64_t mem = r.run(g, user_call(KAOS_SYS_MEM_CREATE, 1, 0, 0)).r1;
	CHECK(r.run(p, store(kVa, 9)).status == 999);
	uint64_t token =
	    taken(KAOS_FAULT_UNMAPPED, kVa, KAOS_FAULT_F_WRITE | uint64_t{KAOS_FAULT_F_USER_WINDOW});
	CHECK(r.run(g, reply(token, KAOS_VERDICT_RESUME)).status == KAOS_OK);
	r.settle();
	CHECK(p.busy);
	token =
	    taken(KAOS_FAULT_UNMAPPED, kVa, KAOS_FAULT_F_WRITE | uint64_t{KAOS_FAULT_F_USER_WINDOW});
	CHECK(r.run(g, user_call(KAOS_SYS_VM_MAP, d, mem, 0, 1, kVa, KAOS_MAP_FIXED | kReadWrite))
	          .status == KAOS_OK);
	CHECK(r.run(g, reply(token, KAOS_VERDICT_RESUME)).status == KAOS_OK);
	r.settle();
	CHECK(!p.busy && r.read(d, kVa, 1).status == KAOS_OK && r.data[0] == 9);
	// In the wait its registers can be read and written.
	CHECK(r.run(p, jump(kVa)).status == 999);
	const uint64_t t = r.of(p);
	token =
	    taken(KAOS_FAULT_PERMISSION, kVa, KAOS_FAULT_F_FETCH | uint64_t{KAOS_FAULT_F_USER_WINDOW});
	Answer a = r.get(t);
	CHECK(a.status == KAOS_OK && a.r1 == KAOS_WAIT_COMMITTED);
	r.regs().x[9] = 4321;
	CHECK(r.set(t).status == KAOS_OK);
	CHECK(r.stop(t).r1 == 1 && !r.parked(p)); // it parks after the verdict
	CHECK(r.run(g, reply(token, KAOS_VERDICT_RESUME)).status == KAOS_OK);
	r.settle();
	CHECK(r.parked(p) && r.get(t).status == KAOS_OK && r.regs().x[9] == 4321);
	CHECK(r.resume(t).status == KAOS_OK);
	r.settle();
	// The host's threads do not go by their pc: the step is over. Another one, stopped as it waits.
	CHECK(!p.busy && r.run(p, jump(kVa)).status == 999);
	token =
	    taken(KAOS_FAULT_PERMISSION, kVa, KAOS_FAULT_F_FETCH | uint64_t{KAOS_FAULT_F_USER_WINDOW});
	g.page[0] = 0x1111;
	g.page[1] = 0x2222;
	g.page[2] = 0x3333;
	CHECK(r.stop(t).r1 == 1);
	CHECK(r.run(g, reply(token, KAOS_VERDICT_RESUME_AT, 3)).status == KAOS_OK);
	r.settle();
	const Frame& f = Threads::saved(*p.t).frame;
	CHECK(f.pc == 0x1111 && f.x[1] == 0x2222 && f.x[9] == 0x3333);
	CHECK(r.all_back());
}

// What ends the thread, and what its domain.
KAOS_HOST_TEST(fault, ends, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& g = r.g;
	const uint64_t e = r.endpoint(g);
	enum class By : uint8_t { Nothing, Thread, Domain, Unknown, Short, Closed, Dead };
	for (const By by :
	     {By::Nothing, By::Thread, By::Domain, By::Unknown, By::Short, By::Closed, By::Dead}) {
		Party &p = r.party(), &other = r.party(p.d);
		const uint64_t d = r.domain_of(p);
		if (by != By::Nothing) {
			CHECK(r.run(g, bind(d, e)).status == KAOS_OK);
		}
		if (by == By::Dead) { // with the thread on its queue
			CHECK(r.run(p, load(kVa)).status == 999);
			CHECK(r.run(g, user_call(KAOS_SYS_CAP_CLOSE, e, KAOS_CAP_CLOSE_DESTROY)).status ==
			      KAOS_OK);
			m.on_core(0, [&] { r.k.reclaim_all(); });
			r.settle();
		} else {
			(void)r.run(p, load(kVa));
		}
		uint64_t code = KAOS_EXIT_FAULT;
		if (by != By::Nothing && by != By::Dead) {
			const Answer a = r.run(g, recv(e));
			CHECK(a.r1 == KAOS_KMSG_FAULT && a.r3 == 0);
			g.page[0] = code = 77;
			UserStep s = close(a.r4);
			switch (by) {
			case By::Thread:
				s = reply(a.r4, KAOS_VERDICT_KILL_THREAD, 1);
				break;
			case By::Domain:
				s = reply(a.r4, KAOS_VERDICT_KILL_DOMAIN, 1);
				break;
			case By::Unknown:
				s = reply(a.r4, 99, 1);
				code = KAOS_EXIT_BAD_VERDICT;
				break;
			case By::Short:
				s = reply(a.r4, KAOS_VERDICT_RESUME_AT, 2);
				code = KAOS_EXIT_BAD_VERDICT;
				break;
			default:
				code = KAOS_EXIT_FAULT;
				break;
			}
			CHECK(r.run(g, s).status == KAOS_OK);
		}
		m.on_core(0, [&] {
			r.k.reclaim_all();
			if (r.k.current[0] == nullptr) {
				Sched::schedule(0);
			}
		});
		const bool lives = by == By::Thread;
		(void)m.run_until(
		    [&] {
			    return Threads::state(*p.t) == State::Exited &&
				       (lives || Threads::state(*other.t) == State::Exited);
		    },
		    10'000);
		CHECK_MSG(Threads::state(*p.t) == State::Exited, "a fault that did not end its thread");
		CHECK(uint64_t(p.t->exit_code) == code);
		CHECK_MSG((Threads::state(*other.t) != State::Exited) == lives,
		          "the domain's other thread");
		CHECK((p.d->life == core::object::Life::live) == lives);
		if (!lives) {
			CHECK(uint64_t(p.d->exit_code) == code);
		}
	}
	CHECK(r.k.faults_ended == 1);
	CHECK(r.all_back());
}

KAOS_HOST_TEST(fault, bind, MachineBuilder::qemu_virt().cores(1))
{
	Bench r(m);
	Party& g = r.g;
	Party& p = r.party();
	const uint64_t e = r.endpoint(g), d = r.domain_of(p);
	const auto refs = [&] { return core::ipc::endpoint_of(*r.named(e, &g.d->table)).header.refs; };
	const uint32_t before = refs();
	CHECK(r.run(g, bind(d, e)).status == KAOS_OK && refs() == before + 1);
	CHECK(r.run(g, bind(d, e)).status == KAOS_OK && refs() == before + 1);
	CHECK(r.run(g, bind(d, 0)).status == KAOS_OK && refs() == before);
	CHECK(r.run(g, bind(d, 0)).status == KAOS_OK);
	CHECK(r.run(g, bind(r.domain_of(p, KAOS_RIGHT_INSPECT), e)).status == KAOS_NO_RIGHTS);
	const obj::ObjectHeader& o = *r.named(e, &g.d->table);
	CHECK(
	    r.run(g, bind(d, r.give(g, const_cast<obj::ObjectHeader&>(o), KAOS_RIGHT_REPLY))).status ==
	    KAOS_NO_RIGHTS);
	CHECK(r.run(g, bind(d, d)).status == KAOS_BAD_HANDLE);
	CHECK(r.run(g, bind(e, e)).status == KAOS_BAD_HANDLE);
	const uint64_t badge = r.run(g, user_call(KAOS_SYS_BADGE_MINT, e, 7)).r1;
	CHECK(r.run(g, bind(d, badge)).status == KAOS_OK);
	CHECK(r.run(g, close(badge)).status == KAOS_OK);
	CHECK(r.run(g, recv(e, 1)).status == KAOS_WOULD_BLOCK); // the session lives on
	r.kill(p);                                              // and the domain with it
	m.on_core(0, [&] {
		r.k.reclaim_all();
		if (r.k.current[0] == nullptr) {
			Sched::schedule(0);
		}
	});
	const Answer a = r.run(g, recv(e, 1));
	CHECK_MSG(a.status == KAOS_OK && a.r1 == KAOS_KMSG_BADGE_GONE,
	          "a dead domain kept its session");
	CHECK(r.all_back());
}
