// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// LLD-02.3 §8.2's models of a domain's end, on the kernel's own domains, reap and object kernel. A
// model thread is a core, which does its own reclaim thread's work when it has done its part.
//
// obj.o11: a domain is killed as one of its threads makes a child of it: the child is refused, or
// it is reaped with its parent.
// obj.o12: a domain's last object goes as its reap ends: the record is freed once, after both.
// obj.o13: the last thread of a dying domain exits as the reap finds it there and is about to wait.
//
// Domain 1 is the one that dies; its handles are in a table of nobody's.
#include "sched/reap.hpp"

#include "../wait/kit.hpp"

namespace {

using namespace kaos::model::kit;
using kaos::core::object::Life;
using kaos::model::Case;
using kaos::object::Status;
using K = obj::Kind;

constexpr uint32_t kAll = ~uint32_t{0} & 0xFFFF;
obj::CapTable g_root;

template <class W> struct Bench : Kit<W> {
	using T = Kit<W>;
	using P = typename T::P;
	using Threads = sched::Threads<P>;
	using Reap = sched::Reap<P>;

	static void begin()
	{
		T::reset();
		Threads::init();
		g_reaps = true;
		g_root = {};
		(void)obj::table_init<W>(g_root);
		for (uint32_t i = 1; i < 3; i++) {
			g_locks.add(&domain(i).header.lock);
			g_locks.add(&domain(i).space_lock);
		}
		for (sched::SchedCore& c : g_machine.cores) {
			c.reap_head = c.reap_tail = sched::kNull;
		}
	}
	static Status domain_create(uint32_t owner, uint64_t& h)
	{
		return Threads::domain_create(owner, 0, kAll, g_root, g_koids[self()], h);
	}
	static void close(uint64_t h) { (void)T::k().cap_close(g_root, h, false); }
	// What this core's reclaim thread does.
	static void drain()
	{
		while (Reap::pending(self()) || T::k().reclaim_pending(self())) {
			(void)T::k().reclaim_run_one(self());
			(void)Reap::run_one(self(), [](ThreadSlot&, std::int64_t) {});
		}
	}
	static void kill()
	{
		ck::expect(Reap::kill(domain(1), 5) == Status::ok, "domain_kill");
		drain();
	}
};

Model reaping(const char* name)
{
	Model m = model(name, {{K::domain, 2}});
	for (uint32_t c = 0; c < kCores; c++) {
		m.regions.push_back(words(g_reclaim[c].lock, 8, "reclaim"));
	}
	return m;
}

template <class W> Result create()
{
	using T = Bench<W>;
	static uint64_t parent, child;
	static Status made;
	Model m = reaping("obj.o11");
	m.reset = [] {
		T::begin();
		made = T::domain_create(0, parent);
		child = 0;
	};
	m.threads = {[] {
		             made = T::domain_create(1, child);
		             T::drain();
	             },
	             T::kill};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		if (made != Status::ok && made != Status::revoked) {
			return "a child that was neither made nor refused";
		}
		if (domain(1).life != Life::reaped || domain(1).first_child != 0) {
			return "a child is orphaned, and its parent waits for it";
		}
		return made == Status::revoked || domain(2).life == Life::reaped
		           ? Why{}
				   : Why{"a child outlived its parent"};
	};
	return ck::check(m);
}

template <class W> Result owner()
{
	using T = Bench<W>;
	static uint64_t root, mine;
	static typename T::Name thing;
	Model m = reaping("obj.o12");
	m.reset = [] {
		T::begin();
		ck::expect(T::domain_create(0, root) == Status::ok &&
		               T::domain_create(1, mine) == Status::ok,
		           "no domains");
		thing = T::make(K::signal, 0, 2);
		g_setup_core = 1; // were this its end, core 1 would do it
		T::close(mine);   // what holds it now: the object, and its reap once that begins
		g_setup_core = 0;
	};
	m.threads = {[] {
		             T::k().release_ref(T::at(thing), thing.gen);
		             T::drain();
	             },
	             [] {
		             (void)T::Reap::kill(domain(2), 5);
		             T::drain();
	             }};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		const obj::ArenaDesc& a = *T::k().arenas[uint8_t(K::domain)];
		if (a.hwm - 1 - a.free_count != 1) {
			return "the record was not freed once";
		}
		return domain(1).first_child == 0 && domain(1).charged == 0
		           ? Why{}
				   : Why{"its parent still has it"};
	};
	return ck::check(m);
}

template <class W> Result kick()
{
	using T = Bench<W>;
	static uint64_t h;
	Model m = reaping("obj.o13");
	m.reset = [] {
		T::begin();
		ck::expect(T::domain_create(0, h) == Status::ok, "no domain");
		(void)T::make(K::sched_context);
		obj::ObjectHeader* o = nullptr;
		uint64_t gen = 0;
		(void)T::k().make(
		    uint8_t(K::thread), 1,
		    [](obj::ObjectHeader& x) {
			    ThreadSlot& t = sched::thread_of(x);
			    t.domain = 1;
			    t.sched = 1;
			    t.state = sched::State::Running;
		    },
		    0, g_koids[0], 1, o, gen);
		domain(1).threads = domain(1).threads_tail = domain(1).live_threads = 1;
	};
	m.threads = {[] {
		             T::Threads::thread_exited(thread(1));
		             T::drain();
	             },
	             T::kill};
	m.final = [](std::span<const bool> done, std::span<const std::int64_t>) -> Why {
		if (Why y = unfinished(done)) {
			return y;
		}
		return domain(1).life == Life::reaped ? Why{} : Why{"nobody goes on with the reap"};
	};
	return ck::check(m);
}

using Sound = World<Flaws{}>;
using E = Case::Expect;

// The case table: if it cannot be built, the run cannot start either.
// NOLINTNEXTLINE(bugprone-throwing-static-initialization)
const Case kCases[] = {
    {"obj.o11", E::pass, create<Sound>, nullptr, true},
    {"obj.o11.flaw.life-unlocked", E::flaw,
	 create<World<Flaws{.threads = {.life_unlocked = true}}>>, "orphaned"},
    {"obj.o11.flaw.linked-unborn", E::flaw,
	 create<World<Flaws{.threads = {.linked_unborn = true}}>>, "orphaned"},
    {"obj.o12", E::pass, owner<Sound>, nullptr, true},
    {"obj.o12.flaw.owner-unheld", E::flaw, owner<World<Flaws{.life = {.owner_unheld = true}}>>,
	 "charged"},
    {"obj.o13", E::pass, kick<Sound>, nullptr, true},
    {"obj.o13.flaw.kick-lost", E::flaw, kick<World<Flaws{.reap = {.kick_lost = true}}>>,
	 "nobody goes on"},
};

} // namespace

int main(int argc, char** argv)
{
	try {
		return kaos::model::run_cases(argc, argv, kCases);
	} catch (...) {
		std::fputs("reap: an exception ended the run\n", stderr);
		return 2;
	}
}
