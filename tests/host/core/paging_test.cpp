// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Paged memory on Crucible-Host (M6.paged: LLD-02.4 §4.17, §4.18): a hole asked of its pager by
// whoever touches it, the pager's answers and its end, a kernel copy that meets a hole, and SUPPLY.
#include "ipc_rig.hpp"

#include <array>

using core::vm::MemorySlot;
using host::UserAction;
using Vm = HostKernel::Vm;
using Pinned = HostKernel::Ipc::Pinned;

namespace {

constexpr uint64_t kPage = 4096, kVa = crucible::layout::USER_BASE + 0x100000;
constexpr uint32_t kMem = kAll | KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE;

UserStep load(uint64_t va)
{
	return {UserAction::load, {va, 8}};
}
UserStep store(uint64_t va, uint64_t v)
{
	return {UserAction::store, {va, v, 8}};
}
UserStep supply(uint64_t to, uint64_t first, uint64_t from, uint64_t from_first, uint64_t pages)
{
	return user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SUPPLY, to, first, from, from_first, pages);
}
UserStep create(uint64_t pages, uint64_t flags = 0, uint64_t max = 0, uint64_t pager = 0)
{
	return user_call(KAOS_SYS_MEM_CREATE, pages, flags, max, pager);
}

// A pager, with an endpoint, a session of it and a source whose page i has i + 1000 in every
// eighth word; and clients that have its Paged memory at kVa.
struct Pager : Rig {
	Party& s;
	uint64_t e, badge, source, mem = 0;
	std::vector<uint64_t> ended; // the threads a fault has ended, by koid

	explicit Pager(host::HostMachine& machine, uint32_t cores = 1)
	    : Rig(machine, cores), s(party()), e(run(s, user_call(KAOS_SYS_ENDPOINT_CREATE, 0)).r1)
	{
		k.on_fault = [this](uint32_t, ThreadSlot& t, const crucible::Cause&) {
			ended.push_back(t.header.koid);
			Sched::exit_self(t, -1);
		};
		badge = run(s, user_call(KAOS_SYS_BADGE_MINT, e, 55)).r1;
		source = run(s, create(64, KAOS_MEM_EAGER)).r1;
		m.on_core(0, [&] {
			Pinned p;
			(void)k.kernel.lookup(s.d->table, source, 0, 0, p);
			for (uint64_t i = 0; p.obj != nullptr && i < 64; i++) {
				auto* w = static_cast<uint64_t*>(
				    World::table_frame(Vm::page_at(core::vm::memory_of(*p.obj), i)));
				for (uint64_t at = 0; at < 512; at += 8) {
					w[at] = i + 1000;
				}
			}
		});
	}
	uint64_t paged(uint64_t pages, uint64_t max = 0)
	{
		const Answer a =
		    run(s, create(pages, KAOS_MEM_PAGED | (max != 0 ? uint64_t{KAOS_MEM_RESIZABLE} : 0),
			              max, badge));
		return a.status == KAOS_OK ? a.r1 : 0;
	}
	MemorySlot& slot_of(uint64_t h) { return core::vm::memory_of(*named(h, &s.d->table)); }
	void map(DomainSlot& d, uint64_t h, uint64_t pages, uint64_t at = kVa)
	{
		m.on_core(0, [&] {
			Pinned p;
			(void)k.kernel.lookup(s.d->table, h, 0, 0, p);
			uint64_t va = 0;
			bool prefill = false;
			(void)Vm::map(d, p, 0, pages, at, true, KAOS_PROT_READ | KAOS_PROT_WRITE, va, prefill);
		});
	}
	// `a` asks for `page` for `who`; its message is in the pager's page.
	bool asks(const Answer& a, const Party& who, uint64_t page, bool write) const
	{
		return a.status == KAOS_OK && a.r1 == KAOS_KMSG_PAGE &&
		       a.r2 == (KAOS_META_KERNEL | KAOS_KMSG_PAGE_WORDS) && a.r3 == 55 && a.r4 != 0 &&
		       s.page[0] == who.koid && s.page[1] == page && s.page[2] == uint64_t{write};
	}
	bool gone(const Party& p) const
	{
		return Threads::state(*p.t) == State::Exited && std::ranges::count(ended, p.koid) == 1;
	}
};

} // namespace

KAOS_HOST_TEST(paging, ask, MachineBuilder::qemu_virt().cores(1))
{
	Pager r(m);
	Party &s = r.s, &c = r.party(), &c2 = r.party(c.d);
	const uint64_t mem = r.paged(8);
	r.map(*c.d, mem, 8);
	CHECK(r.run(c, load(kVa + 3 * kPage + 64)).status == 999);
	Answer a = r.run(s, recv(r.e));
	CHECK(r.asks(a, c, 3, false));
	// Another thread at the same page asks for itself.
	CHECK(r.run(c2, store(kVa + 3 * kPage + 8, 5)).status == 999);
	CHECK(r.run(s, supply(mem, 3, r.source, 7, 1)).r1 == 1);
	CHECK(c.busy); // it is there, but the thread waits for its answer
	CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == 1007);
	a = r.run(s, recv(r.e));
	CHECK(r.asks(a, c2, 3, true));
	CHECK(r.run(s, supply(mem, 3, r.source, 9, 1)).r1 == 0); // there already
	CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	CHECK(!c2.busy);
	CHECK(r.run(c, load(kVa + 3 * kPage + 8)).status == 5);
	// Resumed without the page: asked again.
	CHECK(r.run(c, load(kVa)).status == 999);
	a = r.run(s, recv(r.e));
	CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	CHECK(c.busy);
	a = r.run(s, recv(r.e));
	CHECK(r.asks(a, c, 0, false));
	CHECK(r.run(s, supply(mem, 0, r.source, 0, 1)).r1 == 1);
	CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == 1000 && r.ended.empty());
	CHECK(r.slot_of(mem).resident == 2);
	CHECK(r.all_back());
}

// Every way not to get a page is a bus fault: which ends the thread, until there are fault
// messages.
KAOS_HOST_TEST(paging, refused, MachineBuilder::qemu_virt().cores(1))
{
	Pager r(m);
	Party &s = r.s, &c = r.party();
	const uint64_t mem = r.paged(8);
	r.map(*c.d, mem, 8);
	r.map(*s.d, mem, 8);
	(void)r.party(c.d); // keeps the domain when the others have ended
	// Another tag, and the token closed.
	CHECK(r.run(c, load(kVa)).status == 999);
	Answer a = r.run(s, recv(r.e));
	CHECK(r.run(s, reply(a.r4, 1)).status == KAOS_OK);
	CHECK(r.gone(c));
	Party& c2 = r.party(c.d);
	CHECK(r.run(c2, load(kVa)).status == 999);
	a = r.run(s, recv(r.e));
	CHECK(r.run(s, close(a.r4)).status == KAOS_OK);
	CHECK(r.gone(c2));
	// Refused, but the page came by another way: the thread goes on, and its next hole is asked
	// for.
	Party& c3 = r.party(c.d);
	CHECK(r.run(c3, load(kVa)).status == 999);
	a = r.run(s, recv(r.e));
	CHECK(r.run(s, supply(mem, 0, r.source, 0, 1)).r1 == 1);
	CHECK(r.run(s, reply(a.r4, 1)).status == KAOS_OK);
	CHECK(!c3.busy && c3.last.status == 1000);
	CHECK(r.run(c3, load(kVa + kPage)).status == 999);
	a = r.run(s, recv(r.e));
	CHECK(r.asks(a, c3, 1, false));
	CHECK(r.run(s, supply(mem, 1, r.source, 1, 1)).r1 == 1);
	CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	CHECK(!c3.busy && c3.last.status == 1001);
	// The pager itself, on its own memory.
	Party& own = r.party(s.d);
	(void)r.run(own, load(kVa + 2 * kPage));
	CHECK(r.gone(own));

	// Its endpoint gone: with the question on the queue, and before it.
	Party& c4 = r.party(c.d);
	CHECK(r.run(c3, load(kVa + 5 * kPage)).status == 999);
	CHECK(r.run(s, close(r.e)).status == KAOS_OK);
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	r.settle();
	CHECK(r.gone(c3));
	(void)r.run(c4, load(kVa + 5 * kPage));
	CHECK(r.gone(c4));
	Party& c5 = r.party(c.d);
	CHECK(r.run(c5, load(kVa)).status == 1000); // what is there stays
	CHECK(r.all_back());
}

// A call whose buffer has a hole waits for it and is made again; refused, it fails.
KAOS_HOST_TEST(paging, copies, MachineBuilder::qemu_virt().cores(1))
{
	Pager r(m);
	Party &s = r.s, &c = r.party();
	const uint64_t mem = r.paged(8);
	r.map(*c.d, mem, 8);
	r.map(*s.d, mem, 8);
	const auto bring = [&](uint64_t page, bool write) {
		const Answer a = r.run(s, recv(r.e));
		CHECK(r.asks(a, c, page, write));
		CHECK(r.run(s, supply(mem, page, r.source, page, 1)).r1 == 1);
		CHECK(r.run(s, reply(a.r4, KAOS_PAGE_RESUME)).status == KAOS_OK);
	};
	// Across two pages: one after the other.
	const std::string before = r.k.log;
	CHECK(r.run(c, user_call(KAOS_SYS_LOG_WRITE, kVa + kPage - 8, 16)).status == 999);
	bring(0, false);
	CHECK(c.busy);
	bring(1, false);
	CHECK(!c.busy && c.last.status == KAOS_OK);
	CHECK(r.k.log.size() == before.size() + 16);
	uint64_t second = 0;
	std::memcpy(&second, r.k.log.data() + before.size() + 8, 8);
	CHECK(second == 1001);
	// An answer into a hole.
	CHECK(r.run(c, user_call(KAOS_SYS_THREAD_INFO, 0, kVa + 2 * kPage)).status == KAOS_BAD_HANDLE);
	const uint64_t mine = r.give(c, r.slot_of(r.source).header, kMem);
	CHECK(r.run(c, user_call(KAOS_SYS_CAP_INFO, mine, kVa + 2 * kPage)).status == 999);
	bring(2, true);
	CHECK(!c.busy && c.last.status == KAOS_OK && c.last.r1 == KAOS_KIND_MEMORY);
	CHECK(r.run(c, load(kVa + 2 * kPage)).status == r.slot_of(r.source).header.koid);
	// Refused: the call's own failure, and the thread goes on.
	CHECK(r.run(c, user_call(KAOS_SYS_LOG_WRITE, kVa + 3 * kPage, 8)).status == 999);
	Answer a = r.run(s, recv(r.e));
	CHECK(r.run(s, reply(a.r4, 1)).status == KAOS_OK);
	CHECK(!c.busy && c.last.status == KAOS_BAD_ADDRESS);
	CHECK(r.run(s, user_call(KAOS_SYS_LOG_WRITE, kVa + 3 * kPage, 8)).status == KAOS_BAD_ADDRESS);
	CHECK(r.ended.empty());
	CHECK(r.all_back());
}

KAOS_HOST_TEST(paging, supply, MachineBuilder::qemu_virt().cores(1))
{
	Pager r(m);
	Party &s = r.s, &c = r.party();
	const auto is = [&](UserStep step, uint64_t want, const char* what) {
		const Answer a = r.run(s, step);
		CHECK_MSG(a.status == want && a.r1 == 0, what);
	};
	is(create(8, KAOS_MEM_PAGED), KAOS_BAD_HANDLE, "no pager");
	is(create(8, KAOS_MEM_PAGED, 0, r.source), KAOS_BAD_HANDLE, "a pager that is none");
	is(create(8, KAOS_MEM_PAGED, 0, r.give(s, *r.named(r.e, &s.d->table), KAOS_RIGHT_REPLY)),
	   KAOS_NO_RIGHTS, "a pager without CALL");
	is(create(8, KAOS_MEM_PAGED | KAOS_MEM_EAGER, 0, r.badge), KAOS_INVALID, "paged and eager");
	const uint64_t mem = r.paged(60);
	is(supply(r.source, 0, r.source, 0, 1), KAOS_INVALID, "not Paged");
	is(supply(mem, 0, r.source, 0, 0), KAOS_INVALID, "no pages");
	is(supply(mem, 0, r.source, 0, 513), KAOS_INVALID, "too many");
	is(supply(mem, 0, r.source, 5, 60), KAOS_OUT_OF_RANGE, "past the source");
	is(supply(mem, 1, r.source, 0, 60), KAOS_OUT_OF_RANGE, "past the end");
	is(supply(mem, ~0ull, r.source, 0, 1), KAOS_OUT_OF_RANGE, "far past the end");
	is(supply(r.give(s, r.slot_of(mem).header, KAOS_RIGHT_MAP_READ), 0, r.source, 0, 1),
	   KAOS_NO_RIGHTS, "no MANAGE");
	is(supply(mem, 0, r.give(s, r.slot_of(r.source).header, KAOS_RIGHT_MANAGE), 0, 1),
	   KAOS_NO_RIGHTS, "no MAP_READ");
	is(user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SEAL, mem), KAOS_INVALID, "a seal of Paged memory");
	// By steps, around what is there; a source's hole gives zeroes; a slice is a source too.
	CHECK(r.run(s, supply(mem, 20, r.source, 0, 1)).r1 == 1);
	const Answer all = r.run(s, supply(mem, 2, r.source, 4, 50));
	CHECK(all.status == KAOS_OK && all.r1 == 49 && r.slot_of(mem).resident == 50);
	const uint64_t bare = r.run(s, create(4)).r1;
	CHECK(r.run(s, supply(mem, 0, bare, 1, 1)).r1 == 1);
	const uint64_t part =
	    r.run(s, user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SLICE, r.source, 30, 4, KAOS_RIGHT_MAP_READ))
	        .r1;
	CHECK(r.run(s, supply(mem, 1, part, 3, 1)).r1 == 1);
	r.map(*c.d, mem, 60);
	for (const auto& [page, want] :
	     {std::pair{0, 0}, {1, 1033}, {2, 1004}, {19, 1021}, {20, 1000}, {51, 1053}}) {
		CHECK(r.run(c, load(kVa + uint64_t(page) * kPage)).status == uint64_t(want));
	}
	// No memory part way: what was filled stays.
	r.k.refuse_after = 3;
	is(supply(mem, 52, r.source, 0, 8), KAOS_NO_MEMORY, "no memory");
	r.k.refuse_after = -1;
	CHECK(r.slot_of(mem).resident == 55);
	CHECK(r.run(s, supply(mem, 52, r.source, 0, 8)).r1 == 5);
	// The session is the memory's as well: its end is told when the last of them goes.
	CHECK(r.run(s, close(r.badge)).status == KAOS_OK);
	CHECK(r.run(s, recv(r.e, 1)).status == KAOS_WOULD_BLOCK);
	r.m.on_core(0, [&] { r.close_all(*c.d); });
	const uint64_t endpoint = r.e;
	r.kill(c);
	r.m.on_core(0, [&] {
		while (!Vm::teardown_step(*c.d)) {
		}
		(void)r.k.kernel.cap_close(s.d->table, mem, true);
		r.k.reclaim_all();
	});
	const Answer told = r.run(s, recv(endpoint, 1));
	CHECK(told.status == KAOS_OK && told.r1 == KAOS_KMSG_BADGE_GONE && told.r3 == 55);
	CHECK(r.all_back());
}

// Between a shrink's steps nothing is supplied above the new end.
KAOS_HOST_TEST(paging, supply_shrink, MachineBuilder::qemu_virt().cores(1))
{
	Pager r(m);
	Party& s = r.s;
	const uint64_t mem = r.paged(40, 64);
	CHECK(r.run(s, supply(mem, 0, r.source, 0, 40)).r1 == 40);
	bool ok = false;
	r.m.on_core(0, [&] {
		Pinned to, from;
		(void)r.k.kernel.lookup(s.d->table, mem, 0, 0, to);
		(void)r.k.kernel.lookup(s.d->table, r.source, 0, 0, from);
		if (to.obj == nullptr || from.obj == nullptr) {
			return;
		}
		MemorySlot& slot = core::vm::memory_of(*to.obj);
		uint64_t old = 0, filled = 0;
		uint32_t steps = 0;
		for (bool mine = false; Vm::resize(slot, 10, mine, old) == core::vm::kAgain; mine = true) {
			uint64_t at = 0;
			while (Vm::supply(slot, 0, core::vm::memory_of(*from.obj), 0, 40, at, filled) ==
			       core::vm::kAgain) {
			}
			steps++;
		}
		ok = filled == 0 && slot.resident == 10 && slot.size == 10 && steps != 0;
	});
	CHECK_MSG(ok, "a page supplied above the new end");
	CHECK(r.run(s, supply(mem, 0, r.source, 0, 11)).status == KAOS_OUT_OF_RANGE);
	CHECK(r.run(s, user_call(KAOS_SYS_MEM, KAOS_MEM_OP_RESIZE, mem, 20)).r1 == 10);
	CHECK(r.run(s, supply(mem, 0, r.source, 30, 20)).r1 == 10);
	if (ok) {
		CHECK(r.all_back());
	}
}

// Four cores: clients that touch the pages in orders of their own, two pagers, and one page in
// eight refused at first by a RESUME without it.
KAOS_HOST_TEST(threaded, paging, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	constexpr uint32_t kClients = 5, kPages = 64, kPagers = 2;
	Rig r(m, 4);
	r.k.slow_save = true;
	DomainSlot *sd = nullptr, *cd = nullptr;
	uint64_t e = 0, mem = 0, source = 0;
	std::atomic<uint32_t> left = kClients, wrong = 0, asked = 0, ended = 0;
	r.k.on_fault = [&](uint32_t, ThreadSlot& t, const crucible::Cause&) {
		ended++;
		Sched::exit_self(t, -1);
	};
	m.on_core(0, [&] {
		sd = &r.domain();
		cd = &r.domain();
		(void)HostKernel::Ipc::endpoint_create(0, Threads::index_of(sd->header), 0, kBoth,
		                                       sd->table, e);
		const obj::ObjectHeader& o = *r.named(e, &sd->table);
		core::vm::ObjRef eager{}, paged{};
		(void)Vm::create(0, kPages, KAOS_MEM_EAGER, kPages, r.k.koids[0], eager);
		while (!Vm::filled(Vm::at(eager))) {
			(void)Vm::fill_step(Vm::at(eager));
		}
		for (uint64_t i = 0; i < kPages; i++) {
			*static_cast<uint64_t*>(World::table_frame(Vm::page_at(Vm::at(eager), i))) = i + 1;
		}
		(void)r.k.kernel.install(sd->table, Vm::at(eager).header, eager.gen, kMem, false, source);
		(void)Vm::create(
		    0, kPages, KAOS_MEM_PAGED, kPages, r.k.koids[0], paged,
		    {r.k.kernel.index_of(o), uint8_t(obj::Kind::endpoint), {}, obj::generation(o.state)});
		(void)r.k.kernel.install(sd->table, Vm::at(paged).header, paged.gen, kMem, false, mem);
		Pinned p;
		(void)r.k.kernel.lookup(sd->table, mem, 0, 0, p);
		uint64_t va = 0;
		bool prefill = false;
		(void)Vm::map(*cd, p, 0, kPages, kVa, true, KAOS_PROT_READ | KAOS_PROT_WRITE, va, prefill);
	});
	const auto regs = [](const Frame& f) { return &f.x[crucible::rv64::reg(10)]; };
	const auto pager = [&](uint64_t* const* page) {
		return [&, page, step = 0, token = uint64_t{0}](const Frame& f) mutable {
			const uint64_t* a = regs(f);
			if (step == 1) {
				step = 2;
				token = a[4];
				const uint64_t n = asked++;
				wrong += a[0] != KAOS_OK || a[1] != KAOS_KMSG_PAGE;
				if (n % 8 != 0) {
					return supply(mem, (*page)[1], source, (*page)[1], 1);
				}
			}
			if (step == 2) {
				step = 1;
				return reply_recv(token, KAOS_PAGE_RESUME, 0, e);
			}
			step = 1;
			return recv(e);
		};
	};
	const auto client = [&](uint32_t me) {
		return [&, me, n = 0u](const Frame& f) mutable {
			const auto page = [&](uint32_t i) { return (i * (2 * me + 3) + me * 7) % kPages; };
			if (n != 0) {
				wrong += regs(f)[0] != page(n - 1) + 1;
			}
			if (n == kPages) {
				left--;
				return user_call(KAOS_SYS_THREAD_EXIT, 0);
			}
			return load(kVa + page(n++) * kPage);
		};
	};
	std::array<uint64_t*, kPagers + kClients> pages{};
	for (uint32_t i = 0; i < kPagers + kClients; i++) {
		const bool serves = i < kPagers;
		const uint64_t pc = r.next_pc += 0x1000;
		m.script_for_entry(pc, serves ? std::make_unique<LambdaThread>(pager(&pages[i]))
		                              : std::make_unique<LambdaThread>(client(i)));
		Party& p = r.parties.emplace_back();
		m.on_core(0, [&] {
			p.d = serves ? sd : cd;
			const uint32_t pfn = serves ? HostKernel::FrameWorld::alloc(true) : 0;
			pages[i] = serves ? HostKernel::P::message_words(pfn) : nullptr;
			(void)Threads::thread_create(*p.d, *r.x, {.pc = pc, .msg_pfn = pfn}, kAll, r.root,
			                             r.k.koids[0], r.keep());
			p.t = &core::sched::thread_of(*r.named(r.handles.back()));
		});
	}
	m.on_core(0, [&] {
		for (const Party& p : r.parties) {
			(void)Sched::start(*p.t);
		}
		Sched::schedule(0);
	});
	CHECK_MSG(r.k.run_threaded([&] { return left == 0; }, 20'000'000), "a page never came");
	CHECK(wrong == 0 && ended == 0 && asked >= kPages);
	CHECK(core::vm::memory_of(*r.named(mem, &sd->table)).resident == kPages);
	CHECK(r.all_back());
}
