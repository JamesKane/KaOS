// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Domains, threads and the upcall on Crucible-Host (M5.threads: LLD-02.5 §4.10, LLD-02.3 §4.5.1,
// §4.10, §7.1; LLD-01.8 §4.5, §4.9, §4.11). Controls: the ticket's carry, a thread that does not
// hold itself, and a thread that joins a dying domain.
#include "host_kernel.hpp"

#include <deque>
#include <memory>
#include <sched/context.hpp>

using namespace kaos;
using namespace kaos::hosttest;
using core::object::DomainSlot;
using core::sched::SchedContextSlot;
using core::sched::State;
using core::sched::ThreadSlot;
using crucible::Cause;
using crucible::Frame;
using host::LambdaThread;
using host::MachineBuilder;
using host::ScriptedThread;
using host::user_call;
using host::UserAction;
using host::UserStep;
using obj::Status;
using Threads = HostKernel::Threads;

namespace {

constexpr uint32_t kAll =
    obj::kRightGrant | obj::kRightDestroy | obj::kRightInspect | obj::kRightManage;
constexpr uint64_t kEntry = 0x10000;

kaos_sched_config config(uint8_t kind, uint8_t priority)
{
	kaos_sched_config c{};
	c.kind = kind;
	c.priority = priority;
	return c;
}

// A domain, a context and threads in it, round robin on each core until M5.sched's scheduler.
struct Rig {
	HostKernel k;
	obj::CapTable root{}; // the test's own handles
	uint64_t domain_h = 0, context_h = 0;
	DomainSlot* d = nullptr;
	SchedContextSlot* sc = nullptr;
	std::array<std::deque<ThreadSlot*>, 8> ready;

	explicit Rig(host::HostMachine& m, uint32_t cores = 1) : k(m, cores)
	{
		m.on_core(0, [&] {
			(void)obj::table_init<HostKernel::World>(root);
			(void)Threads::domain_create(0, 0, kAll, root, k.koids[0], domain_h);
			const kaos_sched_config c = config(KAOS_SCHED_TIMESHARE, 37);
			uint64_t quantum = 0;
			(void)core::sched::check_config(c, false, quantum);
			(void)k.kernel.create(
			    uint8_t(obj::Kind::sched_context), 0,
			    [&](obj::ObjectHeader& o) {
				    core::sched::context_init(core::sched::context_of(o), c, quantum, 0, 0);
			    },
			    kAll, root, k.koids[0], context_h);
		});
		d = &core::object::domain_of(*pin(domain_h));
		sc = &core::sched::context_of(*pin(context_h));
		k.schedule = [this](uint32_t c) {
			if (k.current[c] != nullptr) {
				ThreadSlot* t = k.current[c];
				k.current[c] = nullptr;
				ready[c].push_back(t);
			}
			if (ready[c].empty()) {
				k.m.idle();
				return;
			}
			ThreadSlot* t = ready[c].front();
			ready[c].pop_front();
			k.resume(c, *t);
		};
		k.on_call = [this](uint32_t c, ThreadSlot& t, Frame& f) {
			if (crucible::frame_call_number(f) == KAOS_SYS_THREAD_EXIT) {
				t.exit_code = int64_t(crucible::frame_arg(f, 0));
				k.current[c] = nullptr;
				Threads::thread_exited(t);
				return;
			}
			core::answer(f, KAOS_OK, crucible::frame_arg(f, 0) + 1);
		};
	}
	// The object a handle names; the test keeps the handle, so it stays.
	obj::ObjectHeader* pin(uint64_t h)
	{
		obj::Kernel<HostKernel::World, core::object::Kinds<HostKernel::World>>::Pinned p;
		return k.kernel.lookup(root, h, 0, 0, p) == Status::ok ? p.obj : nullptr;
	}
	Status create(uint64_t& h, uint64_t pc = kEntry, const char* name = nullptr)
	{
		Status s{};
		k.m.on_core(0, [&] {
			s = Threads::thread_create(*d, *sc, {.pc = pc, .sp = 0x20000, .name = name}, kAll, root,
			                           k.koids[0], h);
		});
		return s;
	}
	ThreadSlot& thread(uint64_t h) { return core::sched::thread_of(*pin(h)); }
	// Puts `t` on `core`, which leaves its idle loop for it.
	void start(uint32_t core, ThreadSlot& t)
	{
		ready[core].push_back(&t);
		if (k.current[core] == nullptr) {
			k.m.on_core(core, [&] { k.schedule(core); });
		}
	}
	void close(uint64_t h)
	{
		k.m.on_core(0, [&] { (void)k.kernel.cap_close(root, h, false); });
	}
	// Drops the test's handles: everything must come back.
	const char* leaks()
	{
		k.m.on_core(0, [&] {
			(void)k.kernel.cap_close(root, context_h, false);
			(void)k.kernel.cap_close(root, domain_h, false);
			k.reclaim_all();
			obj::table_release<HostKernel::World>(root);
		});
		if (k.slots_out(obj::Kind::thread) != 0) {
			return "a thread's slot was lost";
		}
		if (k.slots_out(obj::Kind::sched_context) != 0) {
			return "a context's slot was lost";
		}
		if (k.slots_out(obj::Kind::domain) != 0) {
			return "a domain's slot was lost";
		}
		return k.frames_out == k.frames_at_start ? nullptr : "a frame was lost";
	}
};

std::unique_ptr<host::UserThread> exits_after(int calls)
{
	return std::make_unique<LambdaThread>([n = calls](const Frame&) mutable {
		return n-- > 0 ? user_call(100, 7) : user_call(KAOS_SYS_THREAD_EXIT, 42);
	});
}

} // namespace

// ---- The object lock (§7.1) --------------------------------------------------------------------

KTEST_CASE(ticket, exclusion)
{
	// Starts just before both halves wrap.
	uint32_t lock = 0xFFF0'FFF0;
	uint64_t count = 0;
	std::vector<std::thread> threads;
	threads.reserve(4);
	for (int i = 0; i < 4; i++) {
		threads.emplace_back([&] {
			for (int n = 0; n < 5000; n++) {
				const obj::TicketGuard<HostKernel::World> g(&lock, obj::kRankObject);
				count++;
			}
		});
	}
	for (std::thread& t : threads) {
		t.join();
	}
	CHECK(count == 20'000u);
	CHECK(lock >> 16 == (lock & 0xFFFF));
}

KTEST_CASE(ticket, wrap)
{
	uint32_t lock = 0xFFFF'FFFF; // free, about to wrap
	obj::ticket_lock<sync::NativeWorld>(&lock, obj::kRankObject);
	CHECK(lock == 0x0000'FFFFu);
	obj::ticket_unlock<sync::NativeWorld>(&lock);
	if (lock != 0) {
		kt_.fail(__FILE__, __LINE__, "the served half carried into the tickets");
	}
}

// ---- Contexts (LLD-02.5 §6) --------------------------------------------------------------------

KTEST_CASE(context, config)
{
	using core::sched::check_config;
	uint64_t q = 0;
	const auto st = [&](kaos_sched_config c, bool rt = false) { return check_config(c, rt, q); };
	CHECK(st(config(KAOS_SCHED_TIMESHARE, 79)) == KAOS_OK && q == 4'000'000);
	CHECK(st(config(KAOS_SCHED_TIMESHARE, 80)) == KAOS_INVALID);
	CHECK(st(config(KAOS_SCHED_FIXED, 79)) == KAOS_INVALID);
	CHECK(st(config(KAOS_SCHED_FIXED, 191)) == KAOS_OK);
	CHECK(st(config(KAOS_SCHED_FIXED, 192)) == KAOS_NO_RIGHTS);
	CHECK(st(config(KAOS_SCHED_FIXED, 192), true) == KAOS_OK);
	CHECK(st(config(KAOS_SCHED_DEADLINE, 100)) == KAOS_NO_RIGHTS);
	CHECK(st(config(KAOS_SCHED_DEADLINE, 100), true) == KAOS_UNSUPPORTED);
	kaos_sched_config b = config(KAOS_SCHED_FIXED, 100);
	b.budget_ns = 2'000'000;
	CHECK(st(b) == KAOS_INVALID); // no period
	b.period_ns = 1'000'000;
	CHECK(st(b) == KAOS_INVALID); // more than the period
	b.period_ns = 3'000'000;
	CHECK(st(b) == KAOS_OK && q == 3'000'000); // the quantum clamped
	b.quantum_ns = 99'999;
	CHECK(st(b) == KAOS_INVALID);
	b.quantum_ns = 0;
	b.budget_ns = 0;
	CHECK(st(b) == KAOS_INVALID); // a period and no budget
	b.period_ns = 0;
	b.isa_need = 1;
	CHECK(st(b) == KAOS_INVALID);
}

// ---- The life of a thread ----------------------------------------------------------------------

KAOS_HOST_TEST(threads, life, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t h = 0;
	char name[32] = "worker";
	CHECK(r.create(h, kEntry, name) == Status::ok);
	ThreadSlot& t = r.thread(h);
	CHECK(t.state == State::Created && std::strcmp(t.name, "worker") == 0);
	CHECK(t.header.refs == 2 && r.d->live_threads == 1 && r.sc->bound_threads == 1);
	CHECK(r.d->header.refs == 2 && r.d->charged == 1); // the handle, and its owner's
	CHECK(crucible::frame_pc(Threads::saved(t).frame) == kEntry);
	std::vector<std::string> wrong;
	m.script_for_entry(kEntry, std::make_unique<ScriptedThread>(
	                               std::vector<ScriptedThread::Step>{
	                                   {user_call(100, 7), KAOS_OK},
	                                   {user_call(100, 8), KAOS_OK},
	                                   {user_call(KAOS_SYS_THREAD_EXIT, 42)},
	                               },
	                               [&](size_t, uint64_t, uint64_t) { wrong.push_back("a0"); }));
	r.start(0, t);
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	CHECK(wrong.empty());
	CHECK(t.state == State::Exited && t.exit_code == 42 && t.header.refs == 1);
	CHECK(r.d->live_threads == 0 && r.sc->bound_threads == 0);
	r.close(h);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// §4.5.1: a thread holds itself until it exits, so closing every handle does not end it, with
// DESTROY or without.
KAOS_HOST_TEST(threads, runs_without_handles, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t h = 0;
	CHECK(r.create(h) == Status::ok);
	ThreadSlot& t = r.thread(h);
	m.on_core(0, [&] { (void)r.k.kernel.cap_close(r.root, h, true); });
	if (r.k.slots_out(obj::Kind::thread) != 1) {
		kt_.fail(__FILE__, __LINE__, "the thread died with its last handle");
		return;
	}
	m.script_for_entry(kEntry, exits_after(5));
	r.start(0, t);
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

KAOS_HOST_TEST(threads, dying_domain, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t a = 0, b = 0;
	CHECK(r.create(a) == Status::ok);
	CHECK(Threads::begin_end(*r.d, 0) == Status::ok);
	if (r.create(b) != Status::revoked) {
		kt_.fail(__FILE__, __LINE__, "a thread joined a dying domain");
		return;
	}
	CHECK(r.d->live_threads == 1 && r.sc->bound_threads == 1 && r.sc->header.refs == 2);
	CHECK(r.k.slots_out(obj::Kind::thread) == 1);
	m.on_core(0, [&] { Threads::thread_exited(r.thread(a)); });
	r.close(a);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// The domain tree: a child holds its parent, leaves its list from the middle and the ends, and
// is refused under a dying one, with nothing kept.
KAOS_HOST_TEST(threads, domain_tree, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	const uint32_t parent = Threads::index_of(r.d->header);
	const uint32_t refs = r.d->header.refs;
	uint64_t h[4], late = 0, koid = 0;
	const auto create = [&](uint64_t& x) {
		Status s{};
		m.on_core(0, [&] {
			s = Threads::domain_create(parent, 0, kAll, r.root, r.k.koids[0], x, &koid);
		});
		return s;
	};
	const auto listed = [&] {
		uint32_t n = 0;
		for (uint32_t i = r.d->first_child, prev = 0; i != 0 && n < 9; n++) {
			DomainSlot& c = Threads::domain_at(i);
			CHECK(c.prev_sibling == prev && c.parent == parent);
			prev = i;
			i = c.next_sibling;
		}
		return n;
	};
	for (uint64_t& x : h) {
		CHECK(create(x) == Status::ok);
		const DomainSlot& c = Threads::domain_at(r.d->first_child);
		CHECK(c.header.koid == koid);
		CHECK(c.frames_used == c.space.tables + 1); // and its table's directory
	}
	CHECK(listed() == 4u && r.d->header.refs == refs + 8); // the link's, and the owner's
	uint32_t left = 4;
	for (const uint32_t i : {2u, 0u, 3u}) {
		r.close(h[i]);
		m.on_core(0, [&] { r.k.reclaim_all(); });
		CHECK(listed() == --left);
	}
	CHECK(Threads::begin_end(*r.d, 0) == Status::ok);
	if (create(late) != Status::revoked) {
		kt_.fail(__FILE__, __LINE__, "a child of a dying domain");
		return;
	}
	m.on_core(0, [&] { r.k.reclaim_all(); });
	CHECK(listed() == 1u);
	r.close(h[1]);
	m.on_core(0, [&] { r.k.reclaim_all(); });
	CHECK(r.d->first_child == 0 && r.d->header.refs == refs);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// The list of a domain's threads, as threads leave from its middle and its ends.
KAOS_HOST_TEST(threads, domain_list, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint32_t empties = 0;
	r.k.on_domain_empty = [&](DomainSlot&) { empties++; };
	uint64_t h[5];
	for (uint64_t& x : h) {
		CHECK(r.create(x) == Status::ok);
	}
	const auto listed = [&] {
		uint32_t n = 0;
		for (uint32_t i = r.d->threads, prev = 0; i != 0 && n < 9; n++) {
			ThreadSlot& t = Threads::thread_at(i);
			CHECK(t.domain_prev == prev);
			prev = i;
			i = t.domain_next;
		}
		return n;
	};
	CHECK(listed() == 5u);
	uint32_t left = 5;
	for (uint32_t i : {2u, 0u, 4u, 1u, 3u}) {
		CHECK(empties == 0u);
		m.on_core(0, [&] { Threads::thread_exited(r.thread(h[i])); });
		CHECK(listed() == --left);
		CHECK(r.d->live_threads == left);
	}
	CHECK(empties == 1u);
	for (uint64_t x : h) {
		r.close(x);
	}
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// A frame refused at each allocation in turn, of a domain and of a thread with an external
// vector area: a status, and nothing kept. The area is contiguous (LLD-01.2 §3.4, VLEN 2048).
KAOS_HOST_TEST(threads, refusals, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	r.k.vlenb = 256;
	const uint64_t frames = r.k.frames_out;
	uint64_t made = 0; // kept to the end: the domain would end with it
	for (long n = 0;; n++) {
		uint64_t h = 0;
		r.k.refuse_after = n;
		const Status s = r.create(h);
		r.k.refuse_after = -1;
		if (s == Status::ok) {
			CHECK(n == 2); // the context frame, the vector area
			ThreadSlot& t = r.thread(h);
			CHECK(Threads::saved(t).vec_ext != 0);
			CHECK(r.k.frames_out - frames == 3u);
			made = h;
			break;
		}
		CHECK(s == Status::no_memory);
		CHECK(r.k.frames_out - frames == 0u);
		CHECK(r.sc->header.refs == 1 && r.d->live_threads == 0);
	}
	for (long n = 0;; n++) {
		uint64_t h = 0;
		Status s{};
		r.k.refuse_after = n;
		m.on_core(0, [&] { s = Threads::domain_create(0, 0, kAll, r.root, r.k.koids[0], h); });
		r.k.refuse_after = -1;
		if (s == Status::ok) {
			CHECK(n >= 2); // the directory and the root table
			r.close(h);
			m.on_core(0, [&] { r.k.reclaim_all(); });
			break;
		}
		CHECK(r.k.frames_out - frames == 3u);
	}
	CHECK(r.k.frames_out - frames == 3u);
	m.on_core(0, [&] { Threads::thread_exited(r.thread(made)); });
	r.close(made);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// ---- The upcall --------------------------------------------------------------------------------

// Each kind of trap a script can take, with the cause and address the core sees; an access is
// retried after its fault, as the instruction would be.
KAOS_HOST_TEST(upcall, faults, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t h = 0;
	CHECK(r.create(h) == Status::ok);
	struct Seen {
		crucible::Access access;
		uint64_t address;
	};
	std::vector<Seen> seen;
	r.k.on_fault = [&](uint32_t, ThreadSlot& t, const Cause& c) {
		seen.push_back({c.access, c.address});
		CHECK(c.translation && c.fault == crucible::FaultKind::Unmapped);
		if (c.access != crucible::Access::Execute) {
			(void)r.k.map_page(Threads::domain_at(t.domain), c.address & ~uint64_t{4095},
			                   sv::ProtR | sv::ProtW);
		}
	};
	uint64_t loaded = 0;
	int step = 0;
	m.script_for_entry(kEntry, std::make_unique<LambdaThread>([&](const Frame& f) -> UserStep {
		                   switch (step++) {
		                   case 0:
			                   return {UserAction::store, {0x40008, 0x1234'5678'9abc, 8}};
		                   case 1:
			                   return {UserAction::load, {0x40008, 4}};
		                   case 2:
			                   loaded = f.x[crucible::rv64::reg(10)];
			                   return {UserAction::load, {0x50000, 8}};
		                   case 3:
			                   return {UserAction::exec_fault, {0x60000}};
		                   default:
			                   return user_call(KAOS_SYS_THREAD_EXIT);
		                   }
	                   }));
	r.start(0, r.thread(h));
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	CHECK(loaded == 0x5678'9abcu);
	CHECK(seen.size() == 3u);
	CHECK(seen[0].access == crucible::Access::Write && seen[0].address == 0x40008);
	CHECK(seen[1].access == crucible::Access::Read && seen[1].address == 0x50000);
	CHECK(seen[2].access == crucible::Access::Execute && seen[2].address == 0x60000);
	r.close(h);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

KAOS_HOST_TEST(upcall, user_copy, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	const uint64_t p = r.k.map_page(*r.d, 0x40000, sv::ProtR | sv::ProtW);
	(void)r.k.map_page(*r.d, 0x41000, sv::ProtR);
	m.on_core(0, [&] {
		r.k.tlb.switch_to(r.d->space);
		const uint64_t words[2] = {1, 2};
		uint64_t got[2] = {};
		CHECK(!m.user_copy_to(0x40FF0, words, 16));
		CHECK(std::memcmp(m.phys((p << 12) + 0xFF0, 16), words, 16) == 0);
		CHECK(!m.user_copy_from(got, 0x40FF0, 16) && got[1] == 2);
		CHECK(!m.user_copy_from(got, 0x40FF8, 16) && got[0] == 2 && got[1] == 0); // two pages
		CHECK(m.user_copy_to(0x40FF8, words, 16) == 0x41000);                     // read-only
		CHECK(m.user_copy_from(got, 0x41FF8, 16) == 0x42000);                     // unmapped
		m.faults().user_copy_fault_at = 0x40010;
		CHECK(m.user_copy_from(got, 0x40008, 16) == 0x40010);
		CHECK(!m.user_copy_from(got, 0x40008, 16)); // once
	});
	CHECK(m.record().count(host::Kind::fault_injected) == 1);
}

// A timer interrupts a user thread with its frame, and an idle core through the idle loop.
KAOS_HOST_TEST(upcall, timer, MachineBuilder::qemu_virt().cores(1))
{
	Rig r(m);
	uint64_t h = 0;
	CHECK(r.create(h) == Status::ok);
	int user = 0, idle = 0;
	r.k.on_timer = [&](uint32_t c) {
		(r.k.current[c] != nullptr ? user : idle)++;
		if (idle == 0) {
			m.timer_arm(m.time_now() + 100);
		}
	};
	m.script_for_entry(kEntry, std::make_unique<LambdaThread>([&](const Frame&) {
		                   return user < 3 ? UserStep{UserAction::compute, {}}
						                   : user_call(KAOS_SYS_THREAD_EXIT);
	                   }));
	m.on_core(0, [&] { m.timer_arm(m.time_now() + 100); });
	r.start(0, r.thread(h));
	CHECK(m.run_until_quiescent() == host::RunResult::quiescent);
	CHECK(user == 3);
	CHECK(idle == 1);
}

// ---- Threaded mode (LLD-01.8 §4.1, §4.11, §8) --------------------------------------------------

KAOS_HOST_TEST(threaded, smoke, MachineBuilder::qemu_virt().cores(4).mode(host::Mode::threaded))
{
	Rig r(m, 4);
	constexpr int kCalls = 1000;
	std::atomic<int> exited = 0, wrong = 0;
	const auto call = r.k.on_call;
	r.k.on_call = [&](uint32_t c, ThreadSlot& t, Frame& f) {
		const bool exits = crucible::frame_call_number(f) == KAOS_SYS_THREAD_EXIT;
		call(c, t, f);
		exited += exits;
	};
	for (uint32_t c = 0; c < 4; c++) {
		uint64_t h = 0;
		const uint64_t pc = kEntry + uint64_t{c} * 0x10000;
		CHECK(r.create(h, pc) == Status::ok);
		m.script_for_entry(pc, std::make_unique<LambdaThread>([&, n = 0](const Frame& f) mutable {
			                   if (n > 0 && (f.x[9] != KAOS_OK || f.x[10] != uint64_t(n) + 1)) {
				                   wrong++;
			                   }
			                   return n++ < kCalls ? user_call(100, uint64_t(n))
							                       : user_call(KAOS_SYS_THREAD_EXIT);
		                   }));
		r.start(c, r.thread(h));
		r.close(h);
	}
	CHECK(r.k.run_threaded([&] { return exited == 4; }));
	CHECK(wrong.load() == 0);
	CHECK(r.d->live_threads == 0u);
	const char* lost = r.leaks();
	CHECK_MSG(lost == nullptr, lost);
}

// A host thread that is the user thread, as libsys-host would be.
KAOS_HOST_TEST(threaded, direct_syscall,
               MachineBuilder::qemu_virt().cores(1).mode(host::Mode::threaded))
{
	Rig r(m);
	uint64_t h = 0;
	CHECK(r.create(h) == Status::ok);
	auto script = std::make_unique<host::DirectThread>();
	host::DirectThread& user = *script;
	m.script_for_entry(kEntry, std::move(script));
	r.start(0, r.thread(h));
	std::atomic<bool> over = false;
	uint64_t sum = 0;
	std::thread program([&] {
		for (uint64_t i = 0; i < 200; i++) {
			const auto res = user.direct_syscall({100, i, 0, 0, 0, 0, 0});
			sum += res[0] == KAOS_OK ? res[1] : 1'000'000;
		}
		over = true;
	});
	CHECK(r.k.run_threaded([&] { return over.load(); }, 1'000'000'000));
	program.join();
	CHECK(sum == 200u * 201 / 2);
}
