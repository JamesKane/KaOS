// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// addr_wait and addr_wake on Crucible-Host (LLD-02.9 §4.7), on ipc_test's rig: words in memories
// that one or more domains map.
#include "ipc_rig.hpp"

using host::UserAction;
using AddrWait = HostKernel::AddrWait;
using Vm = HostKernel::Vm;

namespace {

constexpr uint64_t kPage = 4096, kVa = crucible::layout::USER_BASE + 0x100000;
constexpr uint64_t kElsewhere = kVa + 0x40000, kReadOnly = kVa + 0x80000;
constexpr uint64_t kWaiting = 999; // Rig::run's: the call has no answer yet

UserStep wait_on(uint64_t va, uint64_t expected, uint64_t deadline = 0, uint64_t owner = 0)
{
	return user_call(KAOS_SYS_ADDR_WAIT, va, expected, deadline, owner);
}
UserStep wake(uint64_t va, uint64_t count = 0)
{
	return user_call(KAOS_SYS_ADDR_WAKE, va, count);
}
UserStep store(uint64_t va, uint64_t v)
{
	return {UserAction::store, {va, v, 4}};
}

struct AddrRig : Rig {
	using Rig::Rig;
	// `h` of `p`, in domain `d`.
	void map(Party& p, uint64_t h, DomainSlot& d, uint64_t at, uint64_t first, uint64_t pages,
	         uint64_t prot = KAOS_PROT_READ | KAOS_PROT_WRITE)
	{
		m.on_core(0, [&] {
			HostKernel::Ipc::Pinned o;
			(void)k.kernel.lookup(p.d->table, h, 0, 0, o);
			uint64_t va = 0;
			bool prefill = false;
			CHECK_IN(Vm::map(d, o, first, pages, at, true, uint8_t(prot), va, prefill) == KAOS_OK);
		});
	}
	bool mapped = true; // every map worked
	void CHECK_IN(bool ok) { mapped = mapped && ok; }
	uint64_t create(Party& p, uint64_t pages, uint64_t flags = 0)
	{
		return run(p, user_call(KAOS_SYS_MEM_CREATE, pages, flags)).r1;
	}
	uint64_t past(uint64_t ns) { return HostKernel::P::now_ns() + ns; }
	uint32_t waiting() const
	{
		uint32_t n = 0;
		for (const auto& b : k.bucket_memory) {
			n += b.count;
			if ((b.count == 0) != (b.head == 0) || (b.count == 0) != (b.tail == 0)) {
				return ~0u;
			}
		}
		return n;
	}
};

} // namespace

// §6's rows.
KAOS_HOST_TEST(addr, rows, MachineBuilder::qemu_virt().cores(1))
{
	AddrRig r(m);
	Party &p = r.party(), &q = r.party(p.d);
	const uint64_t h = r.create(p, 4);
	r.map(p, h, *p.d, kVa, 0, 4);
	r.map(p, h, *p.d, kReadOnly, 0, 1, KAOS_PROT_READ);
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(p, step);
		CHECK_MSG(a.status == want && (a.r1 | a.r2 | a.r3 | a.r4) == 0, what);
	};
	is(wait_on(kVa + 2, 0), KAOS_INVALID, "a crooked address");
	is(wake(kVa + 1), KAOS_INVALID, "a wake of one");
	is(wait_on(kVa, 0, 0, 1), KAOS_UNSUPPORTED, "an owner");
	for (const uint64_t va : std::initializer_list<uint64_t>{0, kVa + 4 * kPage, ~3ull}) {
		is(wait_on(va, 0), KAOS_BAD_ADDRESS, "an address that is not mapped");
		is(wake(va), KAOS_BAD_ADDRESS, "a wake there");
	}
	is(wait_on(kVa, 1), KAOS_WOULD_BLOCK, "another value"); // of a page not there yet
	is(wait_on(kVa, 0, 1), KAOS_WOULD_BLOCK, "a poll");
	is(wait_on(kVa, 0, 2), KAOS_TIMED_OUT, "a deadline that has passed");
	is(wake(kVa), KAOS_OK, "a wake of nobody");
	is(wake(kVa + 3 * kPage), KAOS_OK, "a wake at a page that is not there");
	CHECK(r.run(q, wait_on(kReadOnly + 8, uint64_t{7} << 32)).status == kWaiting); // the low half
	CHECK(r.waiting() == 1);
	(void)r.run(p, store(kVa + 8, 1));
	CHECK(r.run(p, wake(kVa + 12)).r1 == 0 && r.run(p, wake(kVa + 8 + kPage)).r1 == 0);
	CHECK(r.run(p, wake(kVa + 8, ~0ull)).r1 == 1); // by another mapping of the word
	CHECK(!q.busy && q.last.status == KAOS_OK && q.last.r1 == 0 && r.waiting() == 0);
	// Ended by a deadline and by a kill.
	const uint64_t soon = r.past(5'000'000);
	CHECK(r.run(q, wait_on(kVa + 8, 1, soon)).status == kWaiting);
	(void)m.run_until([&] { return HostKernel::P::now_ns() > soon + 1'000'000; }, 100'000);
	r.settle();
	CHECK(!q.busy && q.last.status == KAOS_TIMED_OUT && r.waiting() == 0);
	CHECK(r.run(q, wait_on(kVa + 8, 1)).status == kWaiting);
	r.kill(q);
	CHECK(r.waiting() == 0 && r.run(p, wake(kVa + 8)).r1 == 0);
	CHECK(r.mapped && r.all_back());
}

// `aw.shared`: one word by any mapping of it, also a slice's, in any domain; and never by the
// address alone, nor by a new memory in the old one's place.
KAOS_HOST_TEST(addr, shared, MachineBuilder::qemu_virt().cores(1))
{
	AddrRig r(m);
	Party &p = r.party(), &c = r.party();
	const uint64_t h = r.create(p, 8, KAOS_MEM_EAGER), other = r.create(p, 8);
	const uint64_t part =
	    r.run(p, user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, h, 2, 4, KAOS_RIGHT_MAP_READ)).r1;
	r.map(p, h, *p.d, kVa, 0, 8);
	r.map(p, h, *c.d, kElsewhere, 1, 7);
	r.map(p, other, *c.d, kVa, 0, 8);
	r.map(p, part, *c.d, kReadOnly, 1, 3, KAOS_PROT_READ);
	const uint64_t at = 3 * kPage + 20; // of `h`
	CHECK(r.run(c, wait_on(kElsewhere + at - kPage, 0)).status == kWaiting);
	CHECK(r.run(p, wake(kElsewhere + at - kPage)).status == KAOS_BAD_ADDRESS);
	CHECK_MSG(r.run(p, wake(kVa + at)).r1 == 1 && !c.busy, "a word shared by two domains");
	CHECK(r.run(c, wait_on(kReadOnly + at - 3 * kPage, 0)).status == kWaiting);
	CHECK_MSG(r.run(p, wake(kVa + at)).r1 == 1 && !c.busy, "a word seen through a slice");
	CHECK(r.run(c, wait_on(kVa + at, 0)).status == kWaiting); // the same address, another memory
	CHECK(r.run(p, wake(kVa + at)).r1 == 0 && c.busy);
	// The other memory destroyed, and the next in its slot.
	const uint32_t index = r.k.kernel.index_of(*r.named(other, &p.d->table));
	CHECK(r.run(p, user_call(KAOS_SYS_CAP_CLOSE, other, KAOS_CAP_CLOSE_DESTROY)).status == KAOS_OK);
	m.on_core(0, [&] { r.k.reclaim_all(); });
	uint64_t next = 0;
	for (uint32_t i = 0; i < 512; i++) {
		next = r.create(p, 8);
		if (next == 0 || r.k.kernel.index_of(*r.named(next, &p.d->table)) == index) {
			break;
		}
		CHECK(r.run(p, close(next)).status == KAOS_OK);
	}
	REQUIRE(next != 0 && r.k.kernel.index_of(*r.named(next, &p.d->table)) == index);
	r.map(p, next, *p.d, kElsewhere, 0, 8);
	CHECK_MSG(r.run(p, wake(kElsewhere + at)).r1 == 0 && c.busy, "woken by a new memory's word");
	r.kill(c);
	CHECK(r.waiting() == 0 && r.mapped && r.all_back());
}

// First come, first woken; as many as asked; and a bucket with more than one step's, of two words.
KAOS_HOST_TEST(addr, order, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint32_t kEach = 70;
	AddrRig r(m);
	r.k.buckets.count = 1; // every word's
	Party& p = r.party();
	const uint64_t h = r.create(p, 1), a = kVa + 64, b = kVa + 128;
	r.map(p, h, *p.d, kVa, 0, 1);
	std::vector<Party*> on_a, on_b;
	for (uint32_t i = 0; i < 2 * kEach; i++) {
		Party& t = r.party(p.d, false);
		(i % 2 != 0 ? on_a : on_b).push_back(&t);
		CHECK(r.run(t, wait_on(i % 2 != 0 ? a : b, 0)).status == kWaiting);
	}
	const auto woken = [](const std::vector<Party*>& of) {
		return uint32_t(std::ranges::count_if(of, [](const Party* t) { return !t->busy; }));
	};
	CHECK(r.run(p, wake(a, 3)).r1 == 3);
	CHECK(!on_a[0]->busy && !on_a[1]->busy && !on_a[2]->busy && woken(on_a) == 3);
	// A step at a time: whoever is next leaves, and one more comes, who is not this wake's.
	uint64_t steps = 0;
	core::wait::Scan at{};
	m.on_core(0, [&] { CHECK(AddrWait::wake(*p.d, a, 0, at) == KAOS_OK); });
	r.settle();
	REQUIRE(at.seq != 0);
	for (Party* t : on_a) {
		if (core::sched::Threads<HostKernel::P>::index_of(t->t->header) == at.thread) {
			r.kill(*t);
		}
	}
	for (Party* t : on_b) {
		if (core::sched::Threads<HostKernel::P>::index_of(t->t->header) == at.thread) {
			r.kill(*t);
		}
	}
	CHECK(r.run(*on_a[0], wait_on(a, 0)).status == kWaiting);
	m.on_core(0, [&] {
		while (at.seq != 0 && steps++ < 10) {
			CHECK(AddrWait::wake(*p.d, a, 0, at) == KAOS_OK);
		}
	});
	r.settle();
	CHECK_MSG(std::ranges::count_if(on_a, [](const Party* t) { return Rig::blocked(*t); }) == 1,
	          "a waiter was left behind");
	CHECK(on_a[0]->busy);
	CHECK(woken(on_b) == 0);
	const uint32_t left = r.waiting() - 1;
	const Answer all = r.run(p, wake(b)); // by the call, over its steps
	CHECK(all.status == KAOS_OK && all.r1 == left && r.waiting() == 1);
	CHECK(r.run(p, wake(a, 0)).r1 == 1);
	CHECK(r.mapped && r.all_back());
}

// A thread's exit word, for one that exits and one that is killed (D-68).
KAOS_HOST_TEST(addr, exit_word, MachineBuilder::qemu_virt().cores(1))
{
	AddrRig r(m);
	Party &p = r.party(), &q = r.party(p.d);
	const uint64_t h = r.create(p, 1);
	r.map(p, h, *p.d, kVa, 0, 1);
	for (uint32_t i = 0; i < 2; i++) {
		Party& t = r.party(p.d, false);
		const uint64_t word = kVa + 4 * uint64_t{i};
		t.t->exit_word = word;
		CHECK(r.run(q, wait_on(word, 0)).status == kWaiting);
		if (i == 0) {
			(void)r.run(t, user_call(KAOS_SYS_THREAD_EXIT, 3));
		} else {
			r.kill(t);
		}
		r.settle();
		CHECK_MSG(!q.busy && q.last.status == KAOS_OK, "nobody told of a thread's end");
		CHECK(r.run(q, wait_on(word, 0)).status == KAOS_WOULD_BLOCK);
	}
	CHECK(r.mapped && r.all_back());
}

// Pairs that hand a word back and forth, in two domains with the memory at two addresses, while
// others wait on it with short deadlines and wake what is not there.
KAOS_HOST_TEST(threaded, hand_over, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	constexpr uint32_t kPairs = 4, kRounds = 1500;
	AddrRig r(m, 4);
	r.k.slow_save = true;
	r.k.buckets.count = 2;
	DomainSlot* d[2] = {};
	const uint64_t at[2] = {kVa, kElsewhere};
	m.on_core(0, [&] {
		core::vm::ObjRef ref{};
		(void)Vm::create(0, 1, KAOS_MEM_EAGER, 1, r.k.koids[0], ref);
		for (int i = 0; i < 2; i++) {
			d[i] = &r.domain();
			HostKernel::Ipc::Pinned o;
			obj::Resolved n{};
			n.kind = ref.kind;
			n.index = ref.index;
			n.gen = ref.gen;
			(void)r.k.kernel.pin_named(n, o);
			uint64_t va = 0;
			bool prefill = false;
			(void)Vm::map(*d[i], o, 0, 1, at[i], true, KAOS_PROT_READ | KAOS_PROT_WRITE, va,
			              prefill);
		}
		Vm::abandon(ref); // the mappings hold it
	});
	std::atomic<uint32_t> left = 2 * kPairs, wrong = 0;
	const auto add = [&](DomainSlot& in, std::function<UserStep(const uint64_t*)> script) {
		const uint64_t pc = r.next_pc += 0x1000;
		m.script_for_entry(
		    pc, std::make_unique<LambdaThread>([script = std::move(script)](const Frame& f) {
			    return script(&f.x[crucible::rv64::reg(10)]);
		    }));
		Party& p = r.parties.emplace_back();
		m.on_core(0, [&] {
			p.d = &in;
			(void)Threads::thread_create(in, *r.x, {.pc = pc}, kAll, r.root, r.k.koids[0],
			                             r.keep());
			p.t = &core::sched::thread_of(*r.named(r.handles.back()));
		});
	};
	for (uint32_t i = 0; i < kPairs; i++) {
		for (uint32_t side = 0; side < 2; side++) {
			// The word counts: this side moves it on from `turn`, then waits until it is its again.
			add(*d[side],
			    [&, va = at[side] + 4 * uint64_t{i}, turn = side,
			     step = side == 0 ? 0 : 2](const uint64_t* a) mutable -> UserStep {
				    switch (step) {
				    case 0:
					    step = 1;
					    return store(va, turn + 1);
				    case 1:
					    step = 2;
					    turn += 2;
					    return wake(va, 1);
				    default:
					    if (turn >= 2 * kRounds) {
						    left--;
						    return user_call(KAOS_SYS_THREAD_EXIT, 0);
					    }
					    if (step == 3 && a[0] == KAOS_WOULD_BLOCK) { // it is no longer turn - 1
						    step = 1;
						    return store(va, turn + 1);
					    }
					    wrong += step == 3 && a[0] != KAOS_OK;
					    step = 3;
					    return wait_on(va, turn - 1);
				    }
			    });
		}
	}
	for (uint32_t i = 0; i < 2; i++) { // on a word nobody stores
		add(*d[i], [&, va = at[i] + 512, n = 0u](const uint64_t*) mutable {
			switch (n++ % 3) {
			case 0:
				return wait_on(va, 0, HostKernel::P::now_ns() + 100'000);
			case 1:
				return wake(va, n % 2);
			default:
				return user_call(KAOS_SYS_SCHED, KAOS_SCHED_OP_YIELD);
			}
		});
	}
	m.on_core(0, [&] {
		for (const Party& p : r.parties) {
			(void)Sched::start(*p.t);
		}
		Sched::schedule(0);
	});
	CHECK_MSG(r.k.run_threaded([&] { return left == 0; }, 20'000'000), "a wake was lost");
	CHECK(wrong == 0);
	CHECK(r.k.resumed_unsaved == 0u);
	CHECK(r.all_back());
	CHECK(r.waiting() == 0);
}
