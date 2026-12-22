// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The stuck report (LLD-02.7 §4.7): what every core runs and what every thread waits for, printed
// once, `kaos.watchdog` seconds after boot. It takes none of the locks it might be reporting on, so
// a line may be stale or half changed; a pin keeps what it reads from being freed under it.
#include "console.hpp"
#include "harts.hpp"
#include "kthreads.hpp"
#include "panic.hpp"

namespace kaos::crucible {
namespace {

using ull = unsigned long long;
using core::object::DomainSlot;
using core::sched::State;
using sync::Order;
using W = KernelPlatform::W;

constexpr u64 kSecond = 1'000'000'000;
constinit u64 g_waited = 0;

// Where a debugger on the machine itself finds what this report is made of (LLD-12.6 §4.11): the
// scripts have the layouts from the DWARF, and these addresses from here.
struct DebugView {
	const Core* core0;
	u64 core1; // of core 1's record; core i's is (i - 1) * core_stride further
	u64 core_stride;
	const ObjectKernel* objects;
	const kaos_log_header* const* log;
	const ThreadSlot* thread; // null: for the type
	u64 thread_kind;          // of objects->arenas
	u64 log_slots;            // from the log's header, in bytes
};
extern "C" [[gnu::used, gnu::retain]] constinit const DebugView g_debug_view{
    .core0 = &g_core0,
    .core1 = layout::percore(1) + layout::PERCORE_RECORD,
    .core_stride = layout::PERCORE_STRIDE,
    .objects = &g_objects,
    .log = &console::g_log_pages,
    .thread = nullptr,
    .thread_kind = u64(object::Kind::thread),
    .log_slots = mem::kPageSize,
};

// A thread's name as text: it is the program's, and may be anything.
struct Name {
	char s[core::sched::kThreadNameMax + 1]{};
	explicit Name(const ThreadSlot& t)
	{
		for (u32 i = 0; i < core::sched::kThreadNameMax && t.name[i] != 0; i++) {
			s[i] = t.name[i] >= ' ' && t.name[i] <= '~' ? t.name[i] : '?';
		}
	}
};

const char* state_name(State s)
{
	switch (s) {
	case State::Created:
		return "created";
	case State::Ready:
		return "ready";
	case State::Running:
		return "running";
	case State::Blocked:
		return "blocked";
	case State::Parked:
		return "parked";
	case State::Exited:
		return "exited";
	case State::Throttled:
		return "throttled";
	}
	return "?";
}
const char* wait_name(core::sched::WaitKind k)
{
	switch (k) {
	case core::sched::WaitKind::None:
		return "none";
	case core::sched::WaitKind::Restartable:
		return "restartable";
	case core::sched::WaitKind::Committed:
		return "committed";
	}
	return "?";
}
const char* queue_name(u8 kind)
{
	if (kind == core::sched::kQueueAddress) {
		return "address";
	}
	switch (object::Kind(kind)) {
	case object::Kind::none:
		return "nothing";
	case object::Kind::thread:
		return "thread";
	case object::Kind::endpoint:
		return "endpoint";
	case object::Kind::signal:
		return "signal";
	case object::Kind::wait_set:
		return "wait_set";
	case object::Kind::reply_token:
		return "reply_token";
	default:
		return "?";
	}
}

// Pinned, if the slot holds a live object now.
class Held
{
  public:
	explicit Held(object::ObjectHeader& o) : o_(o)
	{
		const u64 state = W::load(&o.state, Order::acquire);
		held_ = (state & object::kDead) == 0 &&
		        g_objects.try_pin(o, object::generation(state)) == object::PinResult::pinned;
	}
	Held(const Held&) = delete;
	Held& operator=(const Held&) = delete;
	~Held()
	{
		if (held_) {
			g_objects.unpin(o_);
		}
	}
	explicit operator bool() const { return held_; }

  private:
	object::ObjectHeader& o_;
	bool held_;
};

void report_core(u32 i)
{
	const auto& c = KernelPlatform::sched_core(i);
	const Core& rec = core_record(i);
	const u32 queued = W::load32(&c.nr_queued, Order::relaxed);
	const ull timers = W::load(&c.timer_count, Order::relaxed);
	const u64 next = W::load(&c.timer_min, Order::relaxed);
	const auto* t = reinterpret_cast<const ThreadSlot*>(W::load(&rec.current, Order::relaxed));
	if ((W::load32(&c.cflags, Order::relaxed) & core::sched::kCoreIdle) != 0 || t == nullptr) {
		console::printf("core %u hart %llu: idle", i, ull(rec.hartid));
	} else {
		console::printf("core %u hart %llu: running %llu \"%s\" prio %u band %u", i,
		                ull(rec.hartid), ull(W::load(&t->header.koid, Order::relaxed)), Name(*t).s,
		                u32(t->eff_prio), u32(t->band));
	}
	if (next == core::time::kNever) {
		console::printf("; queued %u; timers %llu\n", queued, timers);
	} else {
		console::printf("; queued %u; timers %llu, next %llu\n", queued, timers, ull(next));
	}
	const auto& lines = *reinterpret_cast<const core::intc::CoreIntc*>(rec.intc_);
	console::printf("INTC_STRAY core %u: claims %u stray %u\n", i,
	                W::load32(&lines.claims, Order::relaxed),
	                W::load32(&lines.stray, Order::relaxed));
}

void report_thread(const DomainSlot& d, ThreadSlot& t)
{
	const core::sched::WaitRecord& w = core::sched::wait_record(t);
	const u64 on = W::load(&w.blocked_ref, Order::relaxed);
	console::printf("thread %llu \"%s\" domain %llu state %s wait %s on %s:%llu serial %llu "
	                "pc 0x%llx stop %u\n",
	                ull(W::load(&t.header.koid, Order::relaxed)), Name(t).s,
	                ull(W::load(&d.header.koid, Order::relaxed)),
	                state_name(KernelThreads::state(t)), wait_name(w.wait_kind),
	                queue_name(u8(on >> 56)), ull(on & ((u64(1) << 56) - 1)),
	                ull(W::load(&w.wait_serial, Order::relaxed)),
	                ull(frame_pc(KernelThreads::saved(t).frame)), t.stop_count);
}

// The threads of `d`, which is pinned; how many.
u32 report_domain(DomainSlot& d, u32 index, u32 at_most)
{
	u32 n = 0;
	for (u32 i = W::load32(&d.threads, Order::acquire); i != 0 && n < at_most;) {
		ThreadSlot& t = KernelThreads::thread_at(i);
		const Held held(t.header);
		if (!held || W::load32(&t.domain, Order::relaxed) != index) {
			console::printf("thread <gone>\n"); // and the rest of the list with it
			break;
		}
		report_thread(d, t);
		n++;
		i = W::load32(&t.domain_next, Order::relaxed);
	}
	return n;
}

} // namespace

void stuck_report()
{
	console::printf("STUCK at %llu after %llu s; read without locks, a line may be stale\n",
	                ull(core_clock().now()), ull(g_waited));
	for (u64 m = started_cores(); m != 0; m &= m - 1) {
		report_core(u32(__builtin_ctzll(m)));
	}
	const auto& domains = *g_objects.arenas[u8(object::Kind::domain)];
	const u32 most = g_objects.arenas[u8(object::Kind::thread)]->capacity;
	u32 threads = 0, found = 0;
	for (u32 i = 1, end = W::load32(&domains.hwm, Order::relaxed); i < end; i++) {
		DomainSlot& d = KernelThreads::domain_at(i);
		if (const Held held(d.header); held) {
			found++;
			threads += report_domain(d, i, most);
		}
	}
	console::printf("STUCK end: %u threads, %u domains\n", threads, found);
}

void stuck_report_arm(u32 seconds)
{
	if (seconds != 0) {
		g_waited = seconds;
		KernelSched::report_arm(core_clock().now() + seconds * kSecond);
	}
}

void KernelPlatform::on_report()
{
	stuck_report();
}

} // namespace kaos::crucible
