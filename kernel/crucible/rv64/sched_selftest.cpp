// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The scheduler self-test (LLD-02.5 §8 on QEMU, D-63): usched.S's threads run under the real
// scheduler. A controlling thread steps through it, one call a step, and sleeps in between:
//   - a thread hops between two cores with FP state it changes on each (LLD-01.2 §8 "Lazy
//     restore"), which also times a wake to the run on another core;
//   - threads that spin on another core, wait, or never started are killed;
//   - their domain ends, and a reclaim thread takes it down (LLD-02.3 §4.7);
//   - with `kaos.test.sched=fair`, eight spinning threads at two weights for 5 s.
// Then it prints one line and ends, and so does its domain.
#include "kthreads.hpp"

#if KAOS_DEBUG

#include "boot.hpp"
#include "console.hpp"
#include "facts/facts.hpp"
#include "kspace.hpp"
#include "ktest_kernel.hpp"
#include "usched_layout.h"

#include <kaos/memory/frame.hpp>
#include <libc-min/string.h>

extern "C" {
extern const char usched_image[], us_hop[], us_spin[], us_wait[], us_control[], usched_end[];
#if KAOS_TRAP_FLAWS
extern kaos::crucible::u32 g_trap_flaw;
#endif
}

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using core::sched::State;
using core::sched::WaitKind;
using object::Status;

constexpr u32 kHops = 1000, kFairThreads = 8;
constexpr u64 kMs = 1'000'000;
constexpr u32 kRights = object::kRightDestroy | object::kRightManage;

object::CapTable g_table;
u64 g_domain_handle, g_child_handle;
core::object::DomainSlot *g_domain, *g_child; // the controller's, the tested threads'
bool g_fair;
const char* g_bad; // the first check that failed

// The hopper's, on whichever core it is.
u32 g_hops;
u64 g_hop_at, g_hop_total, g_hop_worst;
u32 g_hop_over; // atomic: 1 done, 2 stale

// The controller's.
u32 g_step;
u64 g_child_gen;
u64 g_ended_at;
u64 g_step_since;
u32 g_queue_lock;
struct Test {
	u64 handle;
	ThreadSlot* t;
};
Test g_threads[kFairThreads];
u32 g_count;

void check(bool ok, const char* what)
{
	if (!ok && g_bad == nullptr) {
		g_bad = what;
	}
}

// ---- A wait queue without a list: the wait record says who is on it ----------------------------

bool leave(ThreadSlot& t)
{
	if (core::sched::wait_record(t).blocked_ref == 0) {
		return false;
	}
	KernelSched::wait_leave(t);
	return true;
}
void expire(ThreadSlot& t, u64 /*ref*/, u64 serial)
{
	{
		const object::TicketGuard<KernelObjectWorld> g(&g_queue_lock, object::kRankObject);
		if (core::sched::wait_record(t).wait_serial != serial || !leave(t)) {
			return;
		}
	}
	KernelSched::wake(t);
}
bool unlink(ThreadSlot& t, u64 /*ref*/, core::sched::Ends /*ends*/)
{
	const object::TicketGuard<KernelObjectWorld> g(&g_queue_lock, object::kRankObject);
	return leave(t);
}
void sleep(u32 core, ThreadSlot& t, u64 until)
{
	{
		const object::TicketGuard<KernelObjectWorld> g(&g_queue_lock, object::kRankObject);
		KernelSched::wait_join(t, core::sched::queue_ref(core::sched::kQueueAddress, 0), 0,
		                       WaitKind::Restartable, until);
	}
	KernelSched::block(core, t);
}

// ---- Threads -----------------------------------------------------------------------------------

object::ObjectHeader& named(u64 h)
{
	ObjectKernel::Pinned p;
	if (g_objects.lookup(g_table, h, 0, 0, p) != Status::ok) {
		kpanic("sched self-test: a handle", h);
	}
	return *p.obj; // the handle keeps it
}

u64 uva(const char* label)
{
	return USCHED_CODE + u64(reinterpret_cast<uptr>(label) - reinterpret_cast<uptr>(usched_image));
}

// A domain with the program at USCHED_CODE.
core::object::DomainSlot& make_domain(u64& h)
{
	if (KernelThreads::domain_create(0, 0, kRights, g_table, core_koids(), h) != Status::ok) {
		kpanic("sched self-test: no domain", 0);
	}
	core::object::DomainSlot& d = core::object::domain_of(named(h));
	const u32 p = frame_alloc(true);
	void* page = phys_to_virt(mem::pa_of(p));
	memcpy(page, usched_image, uva(usched_end) - USCHED_CODE);
	KernelPhys ph;
	FrameTables al;
	if (sv::map(d.space, ph, al, USCHED_CODE, mem::pa_of(p), 4096, sv::ProtR | sv::ProtX,
	            sv::Attr::Cached, 0, false) != sv::Status::ok) {
		kpanic("sched self-test: no mapping", p);
	}
	return d;
}

// A thread of the test at `entry` on a context of its own.
Test make(core::object::DomainSlot& d, const char* entry, u8 kind, u8 priority)
{
	kaos_sched_config cfg{};
	cfg.kind = kind;
	cfg.priority = priority;
	u64 x = 0;
	Test made{};
	if (KernelSched::context_create(cfg, false, 0, kRights, g_table, core_koids(), x) != KAOS_OK ||
	    KernelThreads::thread_create(d, core::sched::context_of(named(x)), {.pc = uva(entry)},
	                                 kRights, g_table, made.handle) != Status::ok) {
		kpanic("sched self-test: no thread", priority);
	}
	(void)g_objects.cap_close(g_table, x, false); // the thread keeps it
	made.t = &core::sched::thread_of(named(made.handle));
	return made;
}
void pin_to(ThreadSlot& t, u32 core)
{
	t.tflags |= core::sched::kPinned;
	t.core = u16(core);
}
void start(ThreadSlot& t)
{
	check(KernelSched::start(t) == Status::ok, "thread_start");
}
void kill_all()
{
	for (u32 i = 0; i < g_count; i++) {
		KernelSched::kill(*g_threads[i].t, 7);
	}
}
// Every thread but the controller has ended.
void reap()
{
	for (u32 i = 0; i < g_count; i++) {
		check(KernelThreads::state(*g_threads[i].t) == State::Exited, "a killed thread lives");
		(void)g_objects.cap_close(g_table, g_threads[i].handle, false);
	}
	g_count = 0;
}

// ---- The steps ---------------------------------------------------------------------------------

u32 cores()
{
	return u32(__builtin_popcountll(started_cores()));
}

void hop(u32 core, ThreadSlot& t)
{
	if (g_hops != 0) {
		const u64 took = core_clock().now() - g_hop_at;
		g_hop_total += took;
		g_hop_worst = took > g_hop_worst ? took : g_hop_worst;
	}
	if (g_hops++ == kHops) {
		__atomic_store_n(&g_hop_over, 1, __ATOMIC_RELEASE);
		KernelSched::exit_self(t, 0);
		return;
	}
	KernelSched::block(core, t);
	t.core = core == 0 ? 1 : 0; // nobody else has it: it is on no queue, and we owe its wake
	g_hop_at = core_clock().now();
	KernelSched::wake(t);
}

void report()
{
	const u64 n = g_hops > 1 ? g_hops - 1 : 1;
	console::printf("KaOS sched: cores=%u hops=%u fp=%s wake_ns=%llu worst=%llu fair=%s%s%s "
	                "selftest=%s\n",
	                cores(), g_hops > 0 ? g_hops - 1 : 0, g_hop_over == 2 ? "STALE" : "ok",
	                ull(g_hop_total / n), ull(g_hop_worst), g_fair ? "ok" : "off",
	                g_bad ? " bad=" : "", g_bad ? g_bad : "", g_bad ? "FAIL" : "ok");
}

// Eight threads, four at twice the others' weight, one of each on a core of four.
void check_shares()
{
	u64 heavy = 0, all = 0;
	for (u32 i = 0; i < kFairThreads; i++) {
		all += KernelSched::cpu_time(*g_threads[i].t);
	}
	for (u32 i = 0; i < kFairThreads; i++) {
		const u64 got = KernelSched::cpu_time(*g_threads[i].t);
		const u64 want = all / (3 * kFairThreads / 2) * (i < kFairThreads / 2 ? 2 : 1);
		console::printf("KaOS sched: thread %u core %u ran %llu of %llu us\n", i,
		                g_threads[i].t->core, ull(got / 1000), ull(want / 1000));
		check(got * 100 >= want * 95 && got * 100 <= want * 105, "shares");
		heavy += i < kFairThreads / 2 ? got : 0;
	}
	check(heavy != 0, "nothing ran");
}

// When to come back, or 0: it is over.
u64 control(u64 now)
{
	switch (g_step) {
	case 0:
		if (cores() > 1) {
			g_threads[g_count++] = make(*g_child, us_hop, KAOS_SCHED_FIXED, 140);
			pin_to(*g_threads[0].t, 1);
			start(*g_threads[0].t);
		} else {
			g_hop_over = 1;
		}
		g_step_since = now;
		break;
	case 1:
		if (__atomic_load_n(&g_hop_over, __ATOMIC_ACQUIRE) == 0) {
			if (now - g_step_since < 10'000 * kMs) {
				return now + kMs; // the same step again
			}
			check(false, "the hopper stopped");
		}
		check(g_hop_over != 2, "stale FP state");
		kill_all(); // it has ended, or is stuck
		break;
	case 2:
		reap();
		g_threads[g_count++] = make(*g_child, us_spin, KAOS_SCHED_FIXED, 100);
		g_threads[g_count++] = make(*g_child, us_wait, KAOS_SCHED_FIXED, 101);
		g_threads[g_count++] = make(*g_child, us_spin, KAOS_SCHED_FIXED, 100);
		pin_to(*g_threads[0].t, cores() - 1);
		start(*g_threads[0].t);
		start(*g_threads[1].t);
		break;
	case 3:
		check(KernelThreads::state(*g_threads[0].t) != State::Created, "the spinner never ran");
		check(KernelThreads::state(*g_threads[1].t) == State::Blocked, "the waiter does not wait");
		kill_all();
		break;
	case 4:
		reap();
		if (!g_fair) {
			g_step = 6;
			return now + kMs;
		}
		for (u32 i = 0; i < kFairThreads; i++) {
			g_threads[g_count++] =
			    make(*g_child, us_spin, KAOS_SCHED_TIMESHARE, i < kFairThreads / 2 ? 45 : 37);
			pin_to(*g_threads[i].t, i % cores()); // placement has its own test
			start(*g_threads[i].t);
		}
		g_step++;
		return now + 5'000 * kMs;
	case 5:
		check_shares();
		kill_all();
		break;
	case 6: // killed, and its last handle closed: from here on it is the reclaim thread's
		reap();
		g_child_gen = object::generation(g_child->header.state);
		check(g_child->live_threads == 1, "a thread is left"); // but for the one that never ran
		(void)KernelSched::Reap::kill(*g_child, 0);
		g_ended_at = now;
		(void)g_objects.cap_close(g_table, g_child_handle, false);
		break;
	default:
		if (__atomic_load_n(&g_child->header.koid, __ATOMIC_ACQUIRE) == 0 &&
		    object::generation(g_child->header.state) == g_child_gen + 1) {
			return 0;
		}
		if (now < g_ended_at + 5'000 * kMs) {
			return now + kMs;
		}
		check(false, "the domain is not reclaimed");
		return 0;
	}
	g_step++;
	return now + 10 * kMs;
}

bool test_call(u32 core, ThreadSlot& t, Frame& f)
{
	switch (frame_call_number(f)) {
	case USCHED_HOP:
		hop(core, t);
		return true;
	case USCHED_STALE:
		__atomic_store_n(&g_hop_over, 2, __ATOMIC_RELEASE);
		KernelSched::exit_self(t, 0);
		return true;
	case USCHED_WAIT:
		sleep(core, t, core::sched::kNever);
		return true;
	case USCHED_CONTROL:
		if (const u64 until = control(core_clock().now()); until != 0) {
			sleep(core, t, until);
			return true;
		}
		check(g_domain->live_threads == 1, "the controller is not alone");
		report();
		set_test_call(nullptr);
		object::table_release<KernelObjectWorld>(g_table);
		calls_selftest_start();
		KernelSched::exit_self(t, 0);
		return true;
	default:
		return false;
	}
}

} // namespace

void sched_selftest(const boot::BootFacts& f)
{
	char v[8] = "";
	g_fair = test_option(f, "kaos.test.sched=", v, sizeof(v)) && v[0] == 'f';
#if KAOS_TRAP_FLAWS
	if (test_option(f, "kaos.test.stale=", v, sizeof(v))) {
		g_trap_flaw = 10; // the control: ctx_enter compares the owner's koid without its serial
	}
#endif
	if (object::table_init<KernelObjectWorld>(g_table) != Status::ok) {
		kpanic("sched self-test: no table", 0);
	}
	g_domain = &make_domain(g_domain_handle);
	g_child = &make_domain(g_child_handle);
	// It is to outlive the threads of each step: with one that never starts.
	(void)g_objects.cap_close(g_table, make(*g_child, us_wait, KAOS_SCHED_FIXED, 100).handle,
	                          false);
	(void)on_each_core([](u32) { sync_icache_local(); });
	KernelSched::register_queue(core::sched::kQueueAddress,
	                            {.expire = expire,
	                             .unlink = unlink,
	                             .lock = [](u64 /*ref*/) -> u32& { return g_queue_lock; }});
	set_test_call(test_call);
	const Test c = make(*g_domain, us_control, KAOS_SCHED_FIXED, 150);
	// Its own handles go at once: it holds itself, and its domain.
	(void)g_objects.cap_close(g_table, c.handle, false);
	(void)g_objects.cap_close(g_table, g_domain_handle, false);
	(void)KernelSched::start(*c.t);
}

} // namespace kaos::crucible

#endif
