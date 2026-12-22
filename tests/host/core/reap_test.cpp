// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The end of a domain (LLD-02.3 §4.12, §8.1): trees of them killed on a 16 KiB stack, from the root
// and from the middle; what a dying domain refuses; what outlives it and what it leaves to others.
// Every case ends with every slot and frame back.
#include "ipc_rig.hpp"

#include <sys/mman.h>
#include <ucontext.h>

#if defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define KAOS_SANITIZED 1
#endif
#endif

namespace {

constexpr uint64_t kWaiting = 999; // Rig::run's: the call has no answer yet
constexpr uint64_t kEvents = 0x40000;
using core::object::Life;
using Reap = Sched::Reap;

UserStep kill_domain(uint64_t h, uint64_t code)
{
	return user_call(KAOS_SYS_DOMAIN_KILL, h, code);
}
UserStep info(uint64_t h)
{
	return user_call(KAOS_SYS_DOMAIN_INFO, h, kEvents);
}

// `f` on a stack of 16 KiB, the kernel's, with nothing mapped below it. The sanitizers want more
// than that for their own, and get the test's.
#ifndef KAOS_SANITIZED
ucontext_t g_back, g_small;
const std::function<void()>* g_body;
#endif
void on_kernel_stack(const std::function<void()>& f)
{
#ifdef KAOS_SANITIZED
	f();
#else
	constexpr size_t kStack = 16384, kGuard = 4096;
	void* const at =
	    mmap(nullptr, kGuard + kStack, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	(void)mprotect(at, kGuard, PROT_NONE);
	g_body = &f;
	(void)getcontext(&g_small);
	g_small.uc_stack.ss_sp = static_cast<std::byte*>(at) + kGuard;
	g_small.uc_stack.ss_size = kStack;
	g_small.uc_link = &g_back;
	makecontext(&g_small, [] { (*g_body)(); }, 0);
	(void)swapcontext(&g_back, &g_small);
	(void)munmap(at, kGuard + kStack);
#endif
}

// Domains without threads, by the kernel's own functions.
struct Forest {
	HostKernel k;
	obj::CapTable root{};
	std::vector<uint64_t> handles; // in `root`
	std::vector<DomainSlot*> d;
	std::vector<uint32_t> parent;

	Forest(host::HostMachine& m, uint32_t slots) : k(m, 1, slots)
	{
		(void)obj::table_init<World>(root);
	}
	// A child of number `of` (or of none, for the first), with a handle in its parent's table too.
	uint32_t grow(uint32_t of)
	{
		uint64_t h = 0, mine = 0;
		const uint32_t owner = d.empty() ? 0 : Threads::index_of(d[of]->header);
		if (Threads::domain_create(owner, 0, kAll, root, k.koids[0], h) != Status::ok) {
			return ~0u;
		}
		obj::Kernel<World, core::object::Kinds<World>>::Pinned p;
		if (k.kernel.lookup(root, h, 0, 0, p) != Status::ok || p.obj == nullptr) {
			return ~0u;
		}
		DomainSlot& made = core::object::domain_of(*p.obj);
		if (!d.empty()) {
			(void)k.kernel.install(d[of]->table, made.header, p.gen, kAll, true, mine);
		}
		handles.push_back(h);
		d.push_back(&made);
		parent.push_back(of);
		return uint32_t(d.size() - 1);
	}
	// Steps until nothing is left to do; false if a domain ended before one of its children, which
	// is looked for in the parents of what ended.
	bool run_down()
	{
		std::vector<bool> ended(d.size());
		for (uint32_t i = 0; i < d.size(); i++) {
			ended[i] = d[i]->life == Life::reaped;
		}
		bool ok = true;
		while (Reap::run_one(0, Sched::kill) || k.kernel.reclaim_run_one(0)) {
			for (uint32_t i = 0; i < d.size(); i++) {
				if (!ended[i] && d[i]->life == Life::reaped) {
					ended[i] = true;
					ok = ok && (i == 0 || !ended[parent[i]]);
				}
			}
		}
		return ok;
	}
	void let_go()
	{
		for (const uint64_t h : handles) {
			(void)k.kernel.cap_close(root, h, false);
		}
		handles.clear();
		k.reclaim_all();
	}
	bool all_back()
	{
		obj::table_release<World>(root);
		return k.slots_out(obj::Kind::domain) == 0 && k.frames_out == k.frames_at_start;
	}
};

struct ReapRig : Rig {
	using Rig::Rig;

	// A page of `p`'s at kEvents.
	const void* buffer(Party& p)
	{
		const void* at = nullptr;
		m.on_core(
		    0, [&] { at = m.phys(k.map_page(*p.d, kEvents, sv::ProtR | sv::ProtW) << 12, 4096); });
		return at;
	}
	// `p`'s domain is killed by nobody's call, and reaped.
	void end(Party& p, int64_t code)
	{
		m.on_core(0, [&] {
			(void)Reap::kill(*p.d, code);
			if (k.current[0] == nullptr) {
				Sched::schedule(0);
			}
		});
		reaped(p);
	}
	void reaped(Party& p)
	{
		(void)m.run_until(
		    [&] {
			    m.on_core(0, [&] {
				    k.reclaim_all();
				    if (k.current[0] == nullptr) { // what it woke
					    Sched::schedule(0);
				    }
			    });
			    return p.d->life == Life::reaped;
		    },
		    100'000);
		settle();
	}
};

} // namespace

// A thousand domains, each the child of the one before.
KAOS_HOST_TEST(reap, chain, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint32_t kDeep = 1000, kMiddle = 500;
	Forest f(m, 2048);
	m.on_core(0, [&] {
		for (uint32_t i = 0; i < kDeep; i++) {
			REQUIRE(f.grow(i == 0 ? 0 : i - 1) == i);
		}
		for (const uint32_t top : {kMiddle, 0u}) {
			bool ordered = false;
			on_kernel_stack([&] {
				CHECK(Reap::kill(*f.d[top], 7 + top) == Status::ok);
				ordered = f.run_down();
			});
			CHECK_MSG(ordered, "a domain ended before its child");
			uint32_t wrong = 0;
			for (uint32_t i = 0; i < kDeep; i++) {
				wrong += f.d[i]->life != (i >= top ? Life::reaped : Life::live);
				wrong += i >= top && f.d[i]->exit_code != 7 + (i >= kMiddle ? kMiddle : 0);
				wrong += i >= top && f.d[i]->frames_used != 0;
			}
			CHECK_MSG(wrong == 0, "a domain is not as its end leaves it");
		}
		on_kernel_stack([&] { f.let_go(); });
		CHECK(f.all_back());
	});
}

// Fifty children of fifty each; their parents have their handles, and only two are the test's.
KAOS_HOST_TEST(reap, fan_out, MachineBuilder::qemu_virt().cores(1))
{
	constexpr uint32_t kFan = 50, kAllOfThem = 1 + kFan + kFan * kFan, kOne = 20;
	Forest f(m, 4096);
	m.on_core(0, [&] {
		REQUIRE(f.grow(0) == 0);
		for (uint32_t i = 0; i < kFan * (kFan + 1); i++) {
			REQUIRE(f.grow(i / kFan) == i + 1);
		}
		std::vector<uint64_t> mine = {f.handles[0], f.handles[kOne]};
		f.handles[0] = f.handles[kOne] = 0;
		f.let_go();
		const auto domains = [&] { return f.k.slots_out(obj::Kind::domain); };
		CHECK(domains() == kAllOfThem);
		CHECK(Reap::kill(*f.d[kOne], 1) == Status::ok);
		on_kernel_stack([&] { f.k.reclaim_all(); });
		CHECK(f.d[kOne]->life == Life::reaped && f.d[0]->life == Life::live);
		CHECK(domains() == kAllOfThem - kFan);
		CHECK(Reap::kill(*f.d[0], 1) == Status::ok);
		on_kernel_stack([&] { f.k.reclaim_all(); });
		CHECK(f.d[0]->life == Life::reaped);
		CHECK(domains() == 2); // the two the test holds
		f.handles = mine;
		f.let_go();
		CHECK(f.all_back());
	});
}

// domain_kill's own answers, and what is refused to a domain between its kill and its reap, and
// after that. Killed again, it keeps its first code.
KAOS_HOST_TEST(reap, refusals, MachineBuilder::qemu_virt().cores(1))
{
	ReapRig r(m);
	Party& p = r.party();
	const auto* const buffer = r.buffer(p);
	const auto& i = *reinterpret_cast<const kaos_domain_info*>(buffer);
	const auto status = [&](UserStep s) { return r.run(p, s).status; };
	const uint64_t c = r.run(p, user_call(KAOS_SYS_DOMAIN_CREATE, KAOS_AUTH_LOG)).r1;
	const uint64_t mem = r.memory(p);
	DomainSlot& child = core::object::domain_of(*r.named(c, &p.d->table));
	const uint64_t weak = r.give(p, child.header, KAOS_RIGHT_INSPECT);
	CHECK(status(kill_domain(0, 1)) == KAOS_BAD_HANDLE);
	CHECK(status(kill_domain(mem, 1)) == KAOS_BAD_HANDLE);
	CHECK(status(kill_domain(weak, 1)) == KAOS_NO_RIGHTS);
	CHECK(status(info(c)) == KAOS_OK && i.state == KAOS_DOMAIN_LIVE && i.frames_used != 0);
	// Everything there is to refuse, once it is dying.
	const uint64_t theirs = r.run(p, user_call(KAOS_SYS_CAP_COPY, mem, KAOS_RIGHT_GRANT, c)).r1;
	CHECK(theirs != 0);
	const auto refused = [&](const char* what) {
		CHECK_MSG(status(user_call(KAOS_SYS_CAP_COPY, mem, KAOS_RIGHT_GRANT, c)) == KAOS_REVOKED,
		          what);
		CHECK_MSG(status(user_call(KAOS_SYS_VM_MAP, c, mem, 0, 1, 0, KAOS_PROT_READ)) ==
		              KAOS_REVOKED,
		          what);
		uint64_t h = 0;
		Status made = Status::ok, thread = Status::ok;
		r.m.on_core(0, [&] {
			made = Threads::domain_create(Threads::index_of(child.header), 0, kAll, r.root,
			                              r.k.koids[0], h);
			thread =
			    Threads::thread_create(child, *r.x, {.pc = 0x1000}, kAll, r.root, r.k.koids[0], h);
			r.k.reclaim_all();
		});
		CHECK_MSG(made == Status::revoked && thread == Status::revoked, what);
	};
	CHECK(status(kill_domain(c, uint64_t(-5))) == KAOS_OK);
	CHECK(status(info(c)) == KAOS_OK && i.state == KAOS_DOMAIN_DYING && i.exit_code == 0);
	CHECK(status(kill_domain(c, 6)) == KAOS_OK);
	refused("while it is dying"); // whose own reclaim ends it
	CHECK(status(info(c)) == KAOS_OK && i.state == KAOS_DOMAIN_DEAD && i.exit_code == -5);
	CHECK(i.frames_used == 0 && i.live_threads == 0);
	refused("once it is dead");
	CHECK(status(user_call(KAOS_SYS_MEM, KAOS_MEM_OP_SYNC_ICACHE, c, 0x10000, 1)) == KAOS_REVOKED);
	CHECK(status(kill_domain(c, 7)) == KAOS_OK);
	CHECK(status(info(c)) == KAOS_OK && i.exit_code == -5);
	CHECK(r.all_back());
}

// A domain that kills itself does not come back from the call, nor do its other threads from
// theirs; its children go with it. One whose last thread exits ends the same way, with its code.
KAOS_HOST_TEST(reap, itself, MachineBuilder::qemu_virt().cores(1))
{
	ReapRig r(m);
	Party &w = r.party(), &p = r.party(), &p2 = r.party(p.d), &q = r.party();
	const auto* const buffer = r.buffer(w);
	const auto& e = *reinterpret_cast<const kaos_wait_event*>(buffer);
	const uint64_t set = r.run(w, user_call(KAOS_SYS_WAITSET_CREATE)).r1;
	const auto watched = [&](Party& of, uint64_t cookie) {
		const uint64_t h = r.give(w, of.d->header, KAOS_RIGHT_INSPECT);
		CHECK(r.run(w, user_call(KAOS_SYS_WAITSET_WATCH, set, h, KAOS_WS_ENDED, cookie)).status ==
		      KAOS_OK);
	};
	watched(p, 1);
	watched(q, 2);
	Party& child = r.party(&core::object::domain_of(
	    *r.named(r.run(p, user_call(KAOS_SYS_DOMAIN_CREATE, 0)).r1, &p.d->table)));
	const uint64_t bell = r.run(p2, user_call(KAOS_SYS_SIGNAL_CREATE)).r1;
	CHECK(r.run(p2, user_call(KAOS_SYS_SIGNAL_WAIT, bell, 1)).status == kWaiting);
	const auto told = [&](uint64_t cookie) {
		const Answer a = r.run(w, user_call(KAOS_SYS_WAITSET_WAIT, set, kEvents, 1));
		CHECK_MSG(a.status == KAOS_OK && a.r1 == 1 && e.cookie == cookie && e.bits == KAOS_WS_ENDED,
		          "a domain's end was not told");
	};
	const uint64_t self = r.give(p, p.d->header, kAll | KAOS_RIGHT_KILL);
	CHECK(r.run(p, kill_domain(self, 3)).status == kWaiting);
	r.reaped(p);
	for (const Party* t : {&p, &p2, &child}) {
		CHECK(t->d->life == Life::reaped && t->d->exit_code == 3);
		CHECK(Threads::state(*t->t) == State::Exited);
	}
	told(1);
	CHECK(r.run(q, user_call(KAOS_SYS_THREAD_EXIT, uint64_t(-9))).status == kWaiting);
	r.reaped(q);
	CHECK(q.d->exit_code == -9);
	told(2);
	CHECK(r.all_back());
}

// What a dead domain made lives on with whoever has it, and keeps its maker's record.
KAOS_HOST_TEST(reap, outlived, MachineBuilder::qemu_virt().cores(1))
{
	ReapRig r(m);
	Party &a = r.party(), &b = r.party();
	const uint64_t h = r.run(a, user_call(KAOS_SYS_MEM_CREATE, 1)).r1;
	obj::ObjectHeader& mem = *r.named(h, &a.d->table);
	const uint64_t theirs = r.give(b, mem, kAll | KAOS_RIGHT_MAP_READ | KAOS_RIGHT_MAP_WRITE);
	const uint64_t koid = mem.koid;
	DomainSlot& maker = *a.d;
	r.end(a, 0);
	CHECK(maker.life == Life::reaped && mem.koid == koid);
	const uint64_t self = r.give(b, b.d->header, kAll | KAOS_RIGHT_MANAGE);
	const Answer at = r.run(
	    b, user_call(KAOS_SYS_VM_MAP, self, theirs, 0, 1, 0, KAOS_PROT_READ | KAOS_PROT_WRITE));
	CHECK(at.status == KAOS_OK);
	CHECK(r.run(b, user_call(KAOS_SYS_DOMAIN_INFO, self, at.r1)).status == KAOS_OK);
	// Nobody else holds the maker now: its record goes with the memory.
	r.m.on_core(0, [&] {
		for (uint64_t& held : r.handles) {
			obj::ObjectHeader* const o = r.named(held);
			if (o == &maker.header || o == &a.t->header) {
				(void)r.k.kernel.cap_close(r.root, held, false);
				held = 0;
			}
		}
		r.k.reclaim_all();
	});
	r.parties.pop_front();
	const uint32_t domains = r.k.slots_out(obj::Kind::domain);
	CHECK(r.run(b, close(theirs)).status == KAOS_OK);
	CHECK(r.run(b, user_call(KAOS_SYS_VM_UNMAP, self, at.r1, 1)).status == KAOS_OK);
	r.m.on_core(0, [&] { r.k.reclaim_all(); });
	CHECK(r.k.slots_out(obj::Kind::domain) == domains - 1);
	CHECK(r.k.slots_out(obj::Kind::memory) == 0);
	CHECK(r.all_back());
}

// §4.5.2's cycle: a call on an endpoint's queue carries a handle to that endpoint. The last REPLY
// handle's close ends it all the same, and so does its server's domain.
KAOS_HOST_TEST(reap, endpoint_cycle, MachineBuilder::qemu_virt().cores(1))
{
	for (const bool killed : {false, true}) {
		ReapRig r(m);
		Party &s = r.party(), &c = r.party();
		const uint64_t e = r.endpoint(s);
		const uint64_t to =
		    r.give(c, r.slot(s, e).header,
			       uint32_t{KAOS_RIGHT_CALL} | KAOS_RIGHT_GRANT | KAOS_RIGHT_INSPECT);
		c.page[0] = to;
		CHECK(r.run(c, call(to, 1, kaos_meta(1, 1))).status == kWaiting);
		if (killed) {
			r.end(s, 0);
		} else {
			CHECK(r.run(s, close(e)).status == KAOS_OK);
			r.m.on_core(0, [&] { r.k.reclaim_all(); });
			r.settle();
		}
		CHECK(!c.busy && c.last.status == KAOS_REVOKED);
		CHECK(r.run(c, close(to)).status == KAOS_OK);
		r.m.on_core(0, [&] { r.k.reclaim_all(); });
		CHECK(r.k.slots_out(obj::Kind::endpoint) == 0);
		CHECK(r.all_back());
	}
}

// The server's domain killed: with a call taken, and with one on the queue.
KAOS_HOST_TEST(reap, server, MachineBuilder::qemu_virt().cores(1))
{
	ReapRig r(m);
	Party &s = r.party(), &c = r.party(), &d = r.party();
	const uint64_t e = r.endpoint(s);
	const uint64_t to = r.give(c, r.slot(s, e).header, KAOS_RIGHT_CALL);
	const uint64_t to_d = r.give(d, r.slot(s, e).header, KAOS_RIGHT_CALL);
	CHECK(r.run(c, call(to, 1)).status == kWaiting);
	CHECK(r.run(s, recv(e)).status == KAOS_OK);
	CHECK(r.run(d, call(to_d, 1)).status == kWaiting);
	r.end(s, 0);
	CHECK(!c.busy && c.last.status == KAOS_CANCELED);
	CHECK(!d.busy && d.last.status == KAOS_REVOKED);
	CHECK(r.run(c, call(to, 1)).status == KAOS_REVOKED);
	CHECK(r.all_back());
}
