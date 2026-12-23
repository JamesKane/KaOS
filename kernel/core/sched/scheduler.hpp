// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// The scheduler (LLD-02.5 §4): run queues per core, `Fixed` and `Timeshare` contexts, budgets,
// timers, blocking and waking. Portable over a platform `P`.
//
// WHO OWNS A THREAD. Exactly one party may move a thread at a time: the core that has it
// (kOnCore), the run queue that holds it (kOnRq, under that core's lock), or the one waker that
// took it off a wait queue or a throttled list. Every wait ends once, so there is one waker, and
// each owes exactly one wake(). `core` says whose lock covers the thread's flags; a waker sets it
// to kNoCore under the lock it takes the thread from, and the queue's core sets it under its own.
//
// THE PICK IS ONE STEP. Taking a thread off the queue, marking it on the core, and publishing what
// the core runs (or that it idles) happen under one hold of the core lock. So a waker never
// compares with a thread that is gone, no wake falls between "the queue is empty" and "idle", and
// a killer finds the thread either queued or on a core it can kick.
//
// LEAVING A CORE (D-9). A thread that blocks or is throttled is reachable by its waker before its
// core has saved its registers. The waker finds kOnCore and leaves kWokenEarly; the core, done
// saving, sees it in settle() and queues the thread itself. No core waits for another.
//
// A KILL sets kDying, then looks at the thread under its core's lock. Whatever puts a thread to
// sleep reads kDying under the same lock afterwards. One of the two sees the other.
#pragma once

#include "../support_words.hpp"
#include "budget.hpp"
#include "core.hpp"
#include "rbtree.hpp"
#include "reap.hpp"
#include "threads.hpp"
#include "wait.hpp"

#include <kaos/abi/support.h>
#include <kaos/object/debug.hpp>
#include <time/clock.hpp>

namespace kaos::core::sched {

using time::kNever;

template <class P>
concept SchedPlatform = ThreadPlatform<P> && sync::BitWorld<typename P::W> &&
                        requires(uint32_t core, ThreadSlot& t, uint64_t ns) {
	                        { P::sched_core(core) } -> std::same_as<SchedCore&>;
	                        {
		                        P::started()
	                        } -> std::same_as<uint64_t>; // the cores that run threads
	                        { P::now_ns() } -> std::same_as<uint64_t>;
	                        { P::timer_arm(ns) } -> std::same_as<void>; // this core's; kNever: none
	                        { P::kick(core) } -> std::same_as<void>; // an IPI that ends in on_kick
	                        { P::current(core) } -> std::same_as<ThreadSlot*>;
	                        { P::set_current(core, &t) } -> std::same_as<void>;
	                        {
		                        P::save(core, t)
	                        } -> std::same_as<void>; // its registers, to its context (ctx_leave)
	                        {
		                        P::resume(core, t)
	                        } -> std::same_as<void>; // to user mode; returns only on the host
	                        // Waits for an event and handles it, then true; or false: the machine
							// will call back.
	                        { P::idle(core) } -> std::same_as<bool>;
	                        {
		                        P::poll(core)
	                        } -> std::same_as<void>; // handles what is pending, and does not wait
	                        { P::load(core) } -> std::same_as<kaos_core_load&>;
	                        {
		                        P::write_exit_word(t)
	                        } -> std::same_as<void>; // §4.10, with no lock held
                        };

enum class WakeHint : uint8_t { None = 0, Sync = 1 }; // Sync: the waker is about to block
enum class EndWhy : uint8_t { Preempted, SliceEnd, Yield };
enum class TimerClass : uint8_t {
	Wait = 1,
	Refill = 2,
	Release = 3,
	Report = 4,
	Lease = 5,
	Supply = 6,
	Moderate = 7
};
// The classes from Lease on: whose KTimer it is, and what its expiry does, the owner pinned and no
// lock held.
struct TimerOps {
	uint8_t kind = 0;
	KTimer* (*node)(obj::ObjectHeader&) = nullptr;
	void (*expire)(obj::ObjectHeader&) = nullptr;
};

// What else a reclaim thread does (LLD-02.6 §4.3.1): any core's. A push is followed by the pushing
// core's way out of the kernel, which looks at pending().
struct WorkOps {
	bool (*pending)() = nullptr;
	bool (*run_one)() = nullptr; // a bounded step; false: there was none
};

// Deliberate flaws, compiled in through a model's world (LLD-02.8 §4.5).
struct SchedFlaws {
	bool ignore_on_core = false;   // wake places a thread its core has not saved yet
	bool cancel_unchecked = false; // timer_cancel looks at the armed mark before the lock only
	bool expire_dead = false;      // on_timer takes a dead owner's generation, which is the next's
	// Stops (LLD-02.7 §8).
	bool stop_unsettled = false;     // a stop that finds a thread on its way to sleep leaves it to
	bool resume_blind = false;       // a resume releases without a look at the count
	bool resume_alone = false;       // or at its domain's
	bool kill_leaves_parked = false; // a kill does not end a park
	bool stop_ends_calls = false;    // a stop ends a call that will be answered
	bool rewind_blind = false;       // a stop ends a park as it ends a wait, and rewinds it again
	bool throttle_blind = false;     // a thread is throttled without a second look at the budget
	bool reclaim_starves = false;    // a reclaim thread that got nothing in a period waits on
};
template <class W> consteval SchedFlaws sched_flaws_of()
{
	if constexpr (requires { W::sched_flaws; }) {
		return W::sched_flaws;
	} else {
		SchedFlaws f{};
#ifdef KAOS_SCHED_FLAW_RESUME_BLIND
		f.resume_blind = true;
#endif
#ifdef KAOS_SCHED_FLAW_RECLAIM_STARVES
		f.reclaim_starves = true;
#endif
		return f;
	}
}

template <SchedPlatform P> class Scheduler
{
  public:
	using W = typename P::W;
	using Threads = sched::Threads<P>;
	using Reap = sched::Reap<P>;
	using Order = sync::Order;
	using Status = obj::Status;

	// Boot, once, and then on each core before it runs or idles.
	static void init()
	{
		Threads::init();
		Threads::K::ops[uint8_t(obj::Kind::sched_context)] = {.teardown_step = context_teardown};
		register_queue(uint8_t(obj::Kind::thread),
		               {.unlink = unpark_dying, .lock = [](uint64_t ref) -> uint32_t& {
			                return Threads::thread_at(Idx(ref)).lock;
		                }});
	}
	static void core_init(uint32_t core)
	{
		SchedCore& c = P::sched_core(core);
		c = {};
		c.timer_min = kNever;
		c.cflags = kCoreIdle;
	}
	static void register_queue(uint8_t kind, QueueOps ops) { queue_ops(kind) = ops; }
	static void register_timer(TimerClass c, TimerOps ops) { timer_ops(uint32_t(c)) = ops; }

	static void register_work(WorkOps ops) { work = ops; }

	// An object's own timer, on this core. It is armed and cancelled under the object's lock, and
	// is not armed when it is armed again or its object's slot is given back.
	static void ktimer_arm(TimerClass c, ObjectHeader& o, uint64_t when)
	{
		const uint32_t core = W::core();
		timer_ops(uint32_t(c)).node(o)->core = uint16_t(core);
		timer_insert(core, timer_ref(c, Threads::index_of(o)), when);
	}
	// False: it has expired.
	static bool ktimer_cancel(TimerClass c, ObjectHeader& o)
	{
		return timer_cancel(timer_ref(c, Threads::index_of(o)));
	}

	// ---- The core's loop (§4.2) --------------------------------------------------------------

	// The way out of every kernel entry: back to the running thread, or on to the next.
	static void schedule(uint32_t core)
	{
		obj::step_end<W>();
		SchedCore& c = P::sched_core(core);
		wake_reclaim(core, c);
		if (ThreadSlot* t = P::current(core)) {
			if (dying(*t)) {
				exit_thread(core, *t);
			} else if (c.need_resched != 0 || stopping(*t)) {
				end_run(core, *t, EndWhy::Preempted);
			} else {
				reprogram(c, true);
				P::resume(core, *t);
				return;
			}
		}
		for (uint32_t throttled = 0;;) {
			wake_reclaim(core, c); // an exit, an expiry or an IPI may have left it work
			const uint64_t now = P::now_ns();
			ThreadSlot* t = pick(core, now);
			if (t == nullptr) {
				publish_load(core, now, false);
				reprogram(c, false);
				if (!P::idle(core)) {
					return;
				}
				throttled = 0;
				continue;
			}
			if (dying(*t)) {
				exit_thread(core, *t);
				continue;
			}
			const bool parked = stopping(*t) && park(*t);
			const uint64_t slice = parked ? 0 : begin_run(*t);
			if (slice == 0) {
				if (parked) {
					settle(core, *t, 0);
				} else {
					throttle(core, *t);
				}
				if (++throttled == kThrottleScan) { // many threads on a spent context, or stopped
					P::poll(core);
					throttled = 0;
				}
				continue;
			}
			c.slice_end = slice < kNever - 1 - now ? now + slice : kNever - 1;
			t->run_start = now;
			if ((t->tflags & kKernelThread) != 0) {
				reprogram(c, true);
				run_kernel(core, *t);
				throttled = 0;
				continue;
			}
			P::set_current(core, t);
			publish_load(core, now, true);
			reprogram(c, true);
			P::resume(core, *t);
			return;
		}
	}

	// The running thread leaves the core and stays runnable.
	static void end_run(uint32_t core, ThreadSlot& t, EndWhy why)
	{
		SchedCore& c = P::sched_core(core);
		const uint64_t now = P::now_ns();
		const uint64_t used = charge(t, now);
		const bool again = why == EndWhy::Preempted && t.band == Band::F && now < c.slice_end;
		t.quantum_left = again ? c.slice_end - now : 0;
		give_back(t, used);
		P::save(core, t);
		P::set_current(core, nullptr);
		apply_bind(t);
		lock_core(c);
		t.vtime += run_vtime(c, used);
		c.run_weight = 0;
		if (why == EndWhy::Yield && t.band == Band::T && c.ts_root != 0) {
			const uint64_t last = Threads::thread_at(Tree::max(c.ts_root)).vtime;
			t.vtime = before(t.vtime, last) ? last : t.vtime;
		}
		t.sflags2 &= uint8_t(~kOnCore);
		Threads::set_state(t, State::Ready);
		enqueue(core, c, t, again && !kFlawTail, false, now);
		unlock_core(c);
	}

	// ---- Blocking and waking (§4.2, §4.7) ----------------------------------------------------

	// The running thread, on a wait queue already and with no lock held, sleeps. The caller
	// returns to its kernel entry, whose schedule() goes on: to another thread, or to this one if
	// its wait has ended meanwhile.
	static void block(uint32_t core, ThreadSlot& t)
	{
		obj::step_end<W>(); // LLD-02.3 §4.16, rules 3 to 5
		SchedCore& c = P::sched_core(core);
		const uint64_t now = P::now_ns();
		lock_core(c);
		if ((t.sflags2 & kWokenEarly) != 0) {
			t.sflags2 &= uint8_t(~kWokenEarly);
			Threads::set_state(t, State::Running);
			if (W::load32(&c.nr_queued, Order::relaxed) != 0) {
				c.need_resched = 1; // one it woke with Sync may be better, and nobody looked
			}
			unlock_core(c);
			return;
		}
		Threads::set_state(t, State::Blocked);
		unlock_core(c);
		const uint64_t used = charge(t, now);
		t.quantum_left = 0;
		give_back(t, used);
		P::save(core, t);
		P::set_current(core, nullptr);
		settle(core, t, used);
	}

	// Makes a thread runnable whose wait the caller has ended. No lock held.
	static void wake(ThreadSlot& t, WakeHint hint = WakeHint::None)
	{
		const uint32_t last = core_of(t);
		SchedCore& c = P::sched_core(last);
		lock_core(c);
		Threads::set_state(t, State::Ready);
		if (!kFlawIgnoreOnCore && (t.sflags2 & kOnCore) != 0) {
			t.sflags2 |= kWokenEarly;
			unlock_core(c);
			return;
		}
		set_core(t, kNoCore);
		unlock_core(c);
		place(t, last, hint);
	}

	// Under the queue's lock: the running thread joins the queue `ref` names.
	static void wait_join(ThreadSlot& t, uint64_t ref, uint64_t generation, WaitKind kind,
	                      uint64_t deadline_ns = kNever)
	{
		WaitRecord& r = wait_record(t);
		W::store(&r.blocked_gen, generation, Order::release);
		W::store(&r.blocked_ref, ref, Order::release);
		W::store(&r.wait_serial, r.wait_serial + 1, Order::relaxed);
		r.wait_kind = kind;
		if (deadline_ns != kNever) {
			deadline_arm(t, deadline_ns, r.wait_serial);
		}
	}
	// Under the queue's lock: `t` is off it. The caller then owes the wake.
	static void wait_leave(ThreadSlot& t)
	{
		WaitRecord& r = wait_record(t);
		W::store(&r.blocked_ref, 0, Order::release);
		W::store(&r.blocked_gen, 0, Order::release);
		W::store(&r.wait_serial, r.wait_serial + 1, Order::relaxed);
		r.wait_kind = WaitKind::None;
	}

	// For whoever moves a sleeping thread from one queue to another, under the second's lock and
	// after wait_join: is it being killed? A killer that came between the two found it on none and
	// did nothing; one that comes later finds it here.
	static bool ending(const ThreadSlot& t)
	{
		W::fence(Order::seq_cst);
		return dying(t);
	}

	// ---- Threads (§4.10). The caller pins them. ----------------------------------------------

	static Status start(ThreadSlot& t)
	{
		const uint32_t last = core_of(t);
		{
			const Guard g(&t.lock, obj::kRankObject);
			if (Threads::state(t) != State::Created || dying(t)) {
				return Status::invalid;
			}
			Threads::set_state(t, State::Ready);
			set_core(t, kNoCore);
		}
		place(t, last, WakeHint::None);
		return Status::ok;
	}

	// The caller's own thread: it ends at its way out.
	static void exit_self(ThreadSlot& t, int64_t code)
	{
		const Guard g(&t.lock, obj::kRankObject);
		(void)order_death(t, code);
	}

	// Another thread, in whatever state: it ends on a core, at its way out.
	static void kill(ThreadSlot& t, int64_t code)
	{
		const uint32_t last = core_of(t);
		bool created;
		{
			const Guard g(&t.lock, obj::kRankObject);
			created = Threads::state(t) == State::Created;
			if (!order_death(t, code)) {
				return;
			}
			if (created) {
				Threads::set_state(t, State::Ready);
				set_core(t, kNoCore);
			}
		}
		if (created) {
			place(t, last, WakeHint::None);
			return;
		}
		reach(t, Ends::Any);
	}

	// ---- Stops (LLD-02.7 §4.2, §4.3). The caller pins the thread. -----------------------------

	// One more. The thread keeps out of user mode from its next way out on, until it has been
	// resumed as often; a wait whose call can be made again ends for it.
	static Status stop(ThreadSlot& t, uint32_t& count)
	{
		{
			const Guard g(&t.lock, obj::kRankObject);
			count = 0;
			if (Threads::state(t) == State::Exited) {
				return Status::ok;
			}
			if (t.stop_count == kStopMax) {
				return Status::limit;
			}
			count = ++t.stop_count;
			(void)W::fetch_or32(&t.orders, kStopPending, Order::release);
		}
		reach(t, Ends::Restartable);
		return Status::ok;
	}
	static Status resume(ThreadSlot& t, uint32_t& count)
	{
		bool parked = false;
		{
			const Guard g(&t.lock, obj::kRankObject);
			count = 0;
			if (t.stop_count == 0) {
				return Status::invalid;
			}
			count = --t.stop_count;
			if (kFlaws.resume_blind ||
			    (count == 0 && (kFlaws.resume_alone || !domain_stopped(t)))) {
				parked = let_run(t);
			}
		}
		if (parked) {
			wake(t);
		}
		return Status::ok;
	}
	// Its domain's count has changed (debug/stops.hpp). What holds the thread is read here and not
	// carried over from the change, so of two walks over a domain the later one is right.
	static void reconcile(ThreadSlot& t)
	{
		bool stops = false, parked = false;
		{
			const Guard g(&t.lock, obj::kRankObject);
			if (Threads::state(t) == State::Exited) {
				return;
			}
			stops = t.stop_count != 0 || domain_stopped(t);
			if (stops) {
				(void)W::fetch_or32(&t.orders, kStopPending, Order::release);
			} else {
				parked = let_run(t);
			}
		}
		if (stops) {
			reach(t, Ends::Restartable);
		} else if (parked) {
			wake(t);
		}
	}
	static uint64_t park_ref(ThreadSlot& t)
	{
		return queue_ref(uint8_t(obj::Kind::thread), Threads::index_of(t.header));
	}
	// The lock of the queue `ref` names, whose object may be another by now.
	static uint32_t& queue_lock(uint64_t ref) { return queue_ops(uint8_t(ref >> 56)).lock(ref); }

  private:
	// `t` has had an order: wherever it is, it goes to a way out, unless it is in a wait that
	// `ends` leaves alone, whose end is one.
	static void reach(ThreadSlot& t, Ends ends)
	{
		for (;;) {
			const uint32_t core = core_of(t);
			if (core == kNoCore) {
				relax();
				continue;
			}
			SchedCore& c = P::sched_core(core);
			lock_core(c);
			const bool moved = core_of(t) != core;
			const uint8_t flags = moved ? uint8_t(0) : t.sflags2;
			const State s = Threads::state(t);
			unlock_core(c);
			if (moved) {
				continue;
			}
			if ((flags & kOnCore) != 0) {
				kick(core);
				return;
			}
			if ((flags & kOnRq) != 0 || s == State::Exited) {
				return;
			}
			if (s == State::Created) {
				return; // only a stop comes here: it parks when it is started
			}
			if (s == State::Blocked || s == State::Throttled || s == State::Parked) {
				end_sleep(t, ends);
				return;
			}
			relax(); // at its end, between its core and Exited
		}
	}

  public:
	// ---- Kernel threads (§4.8) ---------------------------------------------------------------

	// `core`'s reclaim thread: once a core, at boot, by any core. It sleeps until its core's
	// reclaim queue has work.
	static Status reclaim_thread_create(uint32_t core, obj::KoidBlock& kb)
	{
		kaos_sched_config cfg{};
		cfg.kind = KAOS_SCHED_FIXED;
		cfg.priority = kReclaimPrio;
		cfg.budget_ns = kReclaimBudget;
		cfg.period_ns = kReclaimPeriod;
		obj::CapTable table; // for the time of the calls: nothing names it afterwards
		if (const Status s = obj::table_init<W>(table); s != Status::ok) {
			return s;
		}
		uint64_t x = 0, h = 0;
		Idx made = kNull;
		Status s = Status(create_context(cfg, false, core, 0, obj::kRightManage, table, kb, x));
		if (s == Status::ok) {
			typename Kernel::Pinned p;
			s = P::objects().lookup(table, x, 0, 0, p);
			if (s == Status::ok) {
				s = Threads::kernel_thread_create(context_of(*p.obj), core, table, kb, h, made);
			}
		}
		for (const uint64_t held : {h, x}) { // the thread holds itself and its context
			if (held != 0) {
				(void)P::objects().cap_close(table, held, false);
			}
		}
		obj::table_release<W>(table);
		if (made != kNull) {
			W::store32(&P::sched_core(core).reclaim_thread, made, Order::release);
			kick(core); // its context's timer, and work it may have already
		}
		return s;
	}

	// ---- Contexts (§4.13). The caller pins them. ---------------------------------------------

	// KAOS_OK and a handle, or the error (§6).
	static uint32_t context_create(const kaos_sched_config& cfg, bool realtime, uint32_t owner,
	                               uint32_t rights, obj::CapTable& into, obj::KoidBlock& kb,
	                               uint64_t& h)
	{
		return create_context(cfg, realtime, W::core(), owner, rights, into, kb, h);
	}

	// Kind, priority and quantum count from each thread's next enqueue; budget and period from the
	// next refill, and this never refills. A context without a budget starts its first period now.
	static uint32_t configure(SchedContextSlot& x, const kaos_sched_config& cfg, bool realtime)
	{
		uint64_t quantum = 0;
		if (const uint32_t bad = check_config(cfg, realtime, quantum); bad != KAOS_OK) {
			return bad;
		}
		bool arm = false;
		{
			const Guard g(&x.ctx_lock, obj::kRankContext);
			Params p = params(x);
			p.kind = Kind(cfg.kind);
			p.priority = cfg.priority;
			p.hint = cfg.hint;
			p.weight = p.kind == Kind::Timeshare ? kWeights.w[p.priority] : 0;
			x.budget_ns = cfg.budget_ns;
			x.period_ns = cfg.period_ns;
			x.class_mask = cfg.class_mask;
			arm = (p.cflags & kUnlimited) != 0 && cfg.budget_ns != 0;
			if (arm) {
				p.cflags &= uint8_t(~kUnlimited);
				x.next_refill = P::now_ns() + cfg.period_ns;
				x.home_core = uint16_t(W::core());
				budget_refill<W>(&x.budget, cfg.budget_ns);
			}
			W::store(&x.quantum_ns, quantum, Order::relaxed);
			set_params(x, p);
		}
		if (arm) {
			timer_insert(W::core(), timer_ref(TimerClass::Refill, Threads::index_of(x.header)),
			             x.next_refill);
		}
		return KAOS_OK;
	}

	// The configuration, and the ns left in this period.
	static uint64_t info(SchedContextSlot& x, kaos_sched_config& out)
	{
		const Guard g(&x.ctx_lock, obj::kRankContext);
		const Params p = params(x);
		out = {};
		out.kind = uint8_t(p.kind);
		out.priority = p.priority;
		out.hint = p.hint;
		out.class_mask = x.class_mask;
		out.quantum_ns = W::load(&x.quantum_ns, Order::relaxed);
		out.budget_ns = x.budget_ns;
		out.period_ns = x.period_ns;
		return W::load(&x.budget, Order::relaxed) & kBudgetLeft;
	}

	// `t` runs on `x` from its next enqueue on.
	static Status bind(ThreadSlot& t, SchedContextSlot& x)
	{
		if ((t.tflags & kKernelThread) != 0) {
			return Status::invalid;
		}
		if (const Status s = P::objects().add_ref(x.header); s != Status::ok) {
			return s;
		}
		W::fetch_add32(&x.bound_threads, 1, Order::relaxed);
		Idx drop = Threads::index_of(x.header);
		bool ok = false;
		{
			const Guard g(&t.lock, obj::kRankObject);
			if (!dying(t)) { // else nobody would release it
				drop = W::exchange32(&t.bind_next, drop, Order::acq_rel);
				ok = true;
			}
		}
		if (drop != kNull) {
			Threads::unbind(Threads::context_at(drop));
		}
		return ok ? Status::ok : Status::revoked;
	}

	// ---- Interrupts --------------------------------------------------------------------------

	static void on_kick(uint32_t core)
	{
		SchedCore& c = P::sched_core(core);
		(void)W::exchange(&c.kick_pending, 0, Order::acq_rel); // before the queue is read
		c.need_resched = 1;
	}

	static void on_timer(uint32_t core)
	{
		SchedCore& c = P::sched_core(core);
		const uint64_t now = P::now_ns();
		if (ThreadSlot* t = P::current(core); t != nullptr && now >= c.slice_end) {
			end_run(core, *t, EndWhy::SliceEnd);
		}
		struct Due {
			uint32_t ref;
			uint64_t gen, serial;
		} due[kTimerBatch];
		uint32_t n = 0;
		bool report = false;
		lock_timers(c);
		while (n < kTimerBatch && c.timer_root != 0) {
			const uint32_t ref = Timers::min(c.timer_root);
			if (timer_key(ref) > now) {
				break;
			}
			timer_unlink(c, ref);
			if (is_report(ref)) {
				report = true;
				continue;
			}
			ObjectHeader& o = timer_owner(ref);
			// Its teardown cancels before the slot is free, so the slot is still the owner's. A
			// dead one's word has the generation of the next, which must not get this expiry.
			const uint64_t state = W::load(&o.state, Order::relaxed);
			if ((state & obj::kDead) != 0 && !sched_flaws_of<W>().expire_dead) {
				continue;
			}
			due[n++] = {ref, obj::generation(state), is_wait(ref) ? thread_of(o).timer_serial : 0};
		}
		unlock_timers(c);
		for (uint32_t i = 0; i < n; i++) {
			ObjectHeader& o = timer_owner(due[i].ref);
			if (!pin(o, due[i].gen)) {
				continue; // it died since
			}
			if (is_object(due[i].ref)) {
				timer_ops(due[i].ref >> 24).expire(o);
			} else if (!is_wait(due[i].ref)) {
				refill(core, context_of(o));
			} else {
				ThreadSlot& t = thread_of(o);
				const uint64_t ref = W::load(&wait_record(t).blocked_ref, Order::acquire);
				if (ref != 0) { // else the wait has ended
					if (auto* expire = queue_ops(uint8_t(ref >> 56)).expire) {
						expire(t, ref, due[i].serial);
					}
				}
			}
			P::objects().unpin(o);
		}
		if constexpr (requires { P::on_report(); }) {
			if (report) {
				P::on_report();
			}
		}
	}

	// `P::on_report()` once at `when`, on this core: the stuck report (LLD-02.7 §4.7).
	static void report_arm(uint64_t when)
	{
		timer_insert(W::core(), timer_ref(TimerClass::Report, 0), when);
	}

	// ---- For the machine's checks and tests --------------------------------------------------
	static uint32_t queue_length(uint32_t core)
	{
		return W::load32(&P::sched_core(core).nr_queued, Order::relaxed);
	}
	static uint64_t cpu_time(const ThreadSlot& t)
	{
		return W::load(&t.cpu_time_ns, Order::relaxed);
	}
	// Where it is, or ran last; 0 for one that never did.
	static uint16_t last_core(const ThreadSlot& t)
	{
		const uint32_t c = core_of(t);
		return uint16_t(c == kNoCore ? 0 : c);
	}
	// Its context's: what the thread takes at its next enqueue.
	static uint8_t priority(ThreadSlot& t)
	{
		const Idx i = W::load32(&t.sched, Order::relaxed);
		return Threads::state(t) == State::Exited ? t.base_prio
		                                          : params(Threads::context_at(i)).priority;
	}

  private:
	using Kernel = std::remove_cvref_t<decltype(P::objects())>;
	using Guard = obj::TicketGuard<W>;

	// The host tests' and models' controls.
#ifdef KAOS_SCHED_FLAW_TAIL
	static constexpr bool kFlawTail = true;
#else
	static constexpr bool kFlawTail = false;
#endif
#ifdef KAOS_SCHED_FLAW_WEIGHT
	static constexpr bool kFlawWeight = true;
#else
	static constexpr bool kFlawWeight = false;
#endif
#ifdef KAOS_SCHED_FLAW_LAG
	static constexpr bool kFlawLag = true;
#else
	static constexpr bool kFlawLag = false;
#endif
#ifdef KAOS_SCHED_FLAW_OVERRUN
	static constexpr bool kFlawFreeOverrun = true;
#else
	static constexpr bool kFlawFreeOverrun = false;
#endif
#ifdef KAOS_SCHED_FLAW_IDLE
	static constexpr bool kFlawIdle = true;
#else
	static constexpr bool kFlawIdle = false;
#endif
	static constexpr SchedFlaws kFlaws = sched_flaws_of<W>();
#ifdef KAOS_SCHED_FLAW_ON_CORE
	static constexpr bool kFlawIgnoreOnCore = true;
#else
	static constexpr bool kFlawIgnoreOnCore = sched_flaws_of<W>().ignore_on_core;
#endif

	static void relax()
	{
		if constexpr (requires { W::spin(); }) {
			W::spin();
		}
	}
	static void lock_core(SchedCore& c) { obj::ticket_lock<W>(&c.core_lock, obj::kRankCore); }
	static void unlock_core(SchedCore& c) { obj::ticket_unlock<W>(&c.core_lock); }
	static void lock_timers(SchedCore& c)
	{
		obj::ticket_lock<W>(&c.deadline_lock, obj::kRankDeadline);
	}
	static void unlock_timers(SchedCore& c) { obj::ticket_unlock<W>(&c.deadline_lock); }

	static uint32_t core_of(const ThreadSlot& t)
	{
		return __atomic_load_n(&t.core, __ATOMIC_RELAXED);
	}
	static void set_core(ThreadSlot& t, uint32_t core)
	{
		__atomic_store_n(&t.core, uint16_t(core), __ATOMIC_RELAXED);
	}
	static bool dying(const ThreadSlot& t)
	{
		return (W::load32(&t.orders, Order::acquire) & kDying) != 0;
	}
	static bool stopping(const ThreadSlot& t)
	{
		return (W::load32(&t.orders, Order::acquire) & kStopPending) != 0;
	}
	// Under the thread lock. False: it was dying already, and keeps its first code.
	static bool order_death(ThreadSlot& t, int64_t code)
	{
		if (dying(t)) {
			return false;
		}
		t.exit_code = code;
		(void)W::fetch_or32(&t.orders, kDying, Order::release);
		return true;
	}
	static bool pin(ObjectHeader& o, uint64_t gen)
	{
		obj::PinResult r;
		while ((r = P::objects().try_pin(o, gen)) == obj::PinResult::limit) {
			relax(); // pins last one step
		}
		return r == obj::PinResult::pinned;
	}

	// ---- A context's first words, read and written as one (§4.13: no lock at an enqueue) -----
	struct Params {
		Kind kind;
		uint8_t priority, hint, cflags;
		uint32_t weight;
	};
	static_assert(sizeof(Params) == 8);
	static Params params(const SchedContextSlot& x)
	{
		return __builtin_bit_cast(Params, W::load(&x.kind, Order::relaxed));
	}
	static void set_params(SchedContextSlot& x, Params p)
	{
		W::store(&x.kind, __builtin_bit_cast(uint64_t, p), Order::relaxed);
	}

	// ---- Virtual time (§4.4). All comparisons are by signed difference. ----------------------
	static constexpr uint64_t kSleepMax = 10'000'000'000; // ns; only keeps the products in range
	static bool before(uint64_t a, uint64_t b) { return int64_t(a - b) < 0; }
	static uint64_t to_virtual(uint64_t ns, uint32_t weight)
	{
		return ns * kWeightRef / (kFlawWeight ? kWeightRef : weight);
	}
	// What the running thread's `used` ns add to its virtual time; 0 outside band T.
	static uint64_t run_vtime(const SchedCore& c, uint64_t used)
	{
		return c.run_weight == 0 ? 0 : to_virtual(used, c.run_weight);
	}
	// Under the core lock: the least virtual time in the band, which never falls. `leaving` counts
	// as in it still.
	static void advance_min(SchedCore& c, uint64_t now, const ThreadSlot* leaving = nullptr)
	{
		bool any = false;
		uint64_t least = 0;
		const auto see = [&](uint64_t v) {
			least = !any || before(v, least) ? v : least;
			any = true;
		};
		if (c.ts_root != 0) {
			see(Threads::thread_at(Tree::min(c.ts_root)).vtime);
		}
		if (c.run_weight != 0) {
			see(c.run_vtime + run_vtime(c, now - c.run_start));
		}
		if (leaving != nullptr) {
			see(leaving->vtime);
		}
		if (any && before(c.ts_min_vtime, least)) {
			c.ts_min_vtime = least;
		}
	}

	// ---- Run queues (§4.1), under the core lock ----------------------------------------------
	struct ByVtime {
		static RbLink& link(Idx i) { return Threads::thread_at(i).rq_link; }
		static bool less(Idx a, Idx b)
		{
			const ThreadSlot &x = Threads::thread_at(a), &y = Threads::thread_at(b);
			return x.vtime != y.vtime ? before(x.vtime, y.vtime) : x.header.koid < y.header.koid;
		}
	};
	using Tree = RbTree<ByVtime>;

	static void fifo_push(typename SchedCore::Fifo& q, ThreadSlot& t, bool at_head)
	{
		const Idx i = Threads::index_of(t.header);
		t.rq_next = at_head ? q.head : kNull;
		t.rq_prev = at_head ? kNull : q.tail;
		(t.rq_prev != kNull ? Threads::thread_at(t.rq_prev).rq_next : q.head) = i;
		(t.rq_next != kNull ? Threads::thread_at(t.rq_next).rq_prev : q.tail) = i;
	}
	static ThreadSlot& fifo_pop(typename SchedCore::Fifo& q)
	{
		ThreadSlot& t = Threads::thread_at(q.head);
		q.head = t.rq_next;
		(q.head != kNull ? Threads::thread_at(q.head).rq_prev : q.tail) = kNull;
		t.rq_next = t.rq_prev = kNull;
		return t;
	}

	// `join`: from a wait or its creation, so its virtual time is made from its lag.
	static void enqueue(uint32_t core, SchedCore& c, ThreadSlot& t, bool at_head, bool join,
	                    uint64_t now)
	{
		const Params p = params(Threads::context_at(t.sched));
		const Band band = band_of(p.kind, p.priority);
		const bool was_t = t.band == Band::T;
		t.band = band;
		t.base_prio = t.eff_prio = p.priority;
		set_core(t, core);
		t.sflags2 |= kOnRq;
		W::store32(&c.nr_queued, c.nr_queued + 1, Order::relaxed);
		if ((t.tflags & kKernelThread) != 0 && c.reclaim_ahead != Ahead::No) {
			t.eff_prio = 255;
			c.reclaim_ahead = Ahead::Queued;
		} else if (band == Band::F) {
			const uint32_t level = p.priority - kFixedPrioMin;
			fifo_push(c.fixed_q[level], t, at_head);
			c.fixed_map[level / 64] |= uint64_t{1} << (level % 64);
		} else if (band == Band::I) {
			fifo_push(c.idle_q, t, false);
		} else {
			if (join || !was_t) {
				advance_min(c, now);
				// Its lag, less what it would have run for alone while it slept: debt runs out, and
				// a long sleep earns the bonus and no more.
				const uint64_t slept = now - t.left_at < kSleepMax ? now - t.left_at : kSleepMax;
				int64_t lag = was_t ? t.lag - int64_t(to_virtual(slept, p.weight)) : 0;
				const auto ahead = -int64_t(to_virtual(kSleepBonus, p.weight));
				const auto behind = int64_t(to_virtual(kLagMax, p.weight));
				if (!kFlawLag) {
					lag = lag < ahead ? ahead : lag > behind ? behind : lag;
				}
				t.vtime = c.ts_min_vtime + uint64_t(lag);
			}
			Tree::insert(c.ts_root, Threads::index_of(t.header));
			c.ts_count++;
			advance_min(c, now);
		}
	}

	static ThreadSlot* dequeue_best(SchedCore& c)
	{
		ThreadSlot* t = nullptr;
		if (c.reclaim_ahead == Ahead::Queued) {
			c.reclaim_ahead = Ahead::Yes;
			t = &Threads::thread_at(c.reclaim_thread);
		}
		for (uint32_t w = 3; w-- > 0 && t == nullptr;) {
			if (c.fixed_map[w] != 0) {
				const uint32_t bit = 63 - uint32_t(__builtin_clzll(c.fixed_map[w]));
				auto& q = c.fixed_q[w * 64 + bit];
				t = &fifo_pop(q);
				if (q.head == kNull) {
					c.fixed_map[w] &= ~(uint64_t{1} << bit);
				}
			}
		}
		if (t == nullptr && c.ts_root != 0) {
			const Idx i = Tree::min(c.ts_root);
			Tree::erase(c.ts_root, i);
			c.ts_count--;
			t = &Threads::thread_at(i);
		}
		if (t == nullptr && c.idle_q.head != kNull) {
			t = &fifo_pop(c.idle_q);
		}
		if (t != nullptr) {
			t->sflags2 &= uint8_t(~kOnRq);
			W::store32(&c.nr_queued, c.nr_queued - 1, Order::relaxed);
		}
		return t;
	}

	static uint32_t key_of(const ThreadSlot& t)
	{
		// A kernel thread is above the others of its priority, so none at 255 is as good as it.
		return uint32_t(t.band) << 24 | uint32_t{t.eff_prio} << 8 |
		       ((t.tflags & kKernelThread) != 0 ? 1u : 0u);
	}

	static ThreadSlot* pick(uint32_t core, uint64_t now)
	{
		SchedCore& c = P::sched_core(core);
		lock_core(c);
		c.need_resched = 0;
		ThreadSlot* t = dequeue_best(c);
		if (t != nullptr) {
			t->sflags2 |= kOnCore;
			Threads::set_state(*t, State::Running);
			c.run_start = now;
			c.run_vtime = t->vtime;
			c.run_weight = t->band == Band::T ? kWeights.w[t->base_prio] : 0;
			advance_min(c, now);
		} else {
			c.run_weight = 0;
			c.idle_since = now;
		}
		if (kFlawIdle && t == nullptr) { // the control: a wake here finds a core that is not idle
			unlock_core(c);
			relax();
			lock_core(c);
		}
		W::store32(&c.running_key, t != nullptr ? key_of(*t) : 0, Order::relaxed);
		W::store32(&c.cflags, t != nullptr ? 0 : kCoreIdle, Order::relaxed);
		unlock_core(c);
		return t;
	}

	// ---- Slices and budgets (§4.3) -----------------------------------------------------------
	static uint64_t charge(ThreadSlot& t, uint64_t now)
	{
		const uint64_t used = now - t.run_start;
		W::store(&t.cpu_time_ns, t.cpu_time_ns + used, Order::relaxed);
		return used;
	}
	// The slice to run for, 0 if the budget is spent.
	static uint64_t begin_run(ThreadSlot& t)
	{
		SchedContextSlot& x = Threads::context_at(t.sched);
		uint64_t want = W::load(&x.quantum_ns, Order::relaxed);
		if (t.quantum_left != 0 && t.quantum_left < want) {
			want = t.quantum_left;
		}
		if ((params(x).cflags & kUnlimited) != 0) {
			t.slice_epoch_left = 0;
			return want;
		}
		t.slice_epoch_left = budget_take<W>(&x.budget, want);
		return t.slice_epoch_left & kBudgetLeft;
	}
	static void give_back(ThreadSlot& t, uint64_t used)
	{
		const uint64_t slice = t.slice_epoch_left & kBudgetLeft;
		if (used < slice) {
			budget_give_back<W>(&Threads::context_at(t.sched).budget, t.slice_epoch_left >> 48,
			                    slice - used);
		} else if (slice != 0 && !kFlawFreeOverrun) {
			budget_charge<W>(&Threads::context_at(t.sched).budget, t.slice_epoch_left >> 48,
			                 used - slice);
		}
		t.slice_epoch_left = 0;
	}

	// A picked thread whose context has no budget left waits for the refill.
	static void throttle(uint32_t core, ThreadSlot& t)
	{
		SchedContextSlot& x = Threads::context_at(t.sched);
		bool spent;
		{
			const Guard g(&x.ctx_lock, obj::kRankContext);
			// Under the refill's lock: one that came since the take is not missed.
			spent =
			    (params(x).cflags & kUnlimited) == 0 &&
			    (kFlaws.throttle_blind || (W::load(&x.budget, Order::acquire) & kBudgetLeft) == 0);
			if (spent) {
				const Idx i = Threads::index_of(t.header);
				t.rq_next = kNull;
				t.rq_prev = x.throttled_tail;
				(t.rq_prev != kNull ? Threads::thread_at(t.rq_prev).rq_next : x.throttled_head) = i;
				x.throttled_tail = i;
				x.throttled_count++;
				Threads::set_state(t, State::Throttled);
			}
		}
		if (spent) {
			settle(core, t, 0);
			return;
		}
		SchedCore& c = P::sched_core(core);
		lock_core(c);
		t.sflags2 &= uint8_t(~kOnCore);
		c.run_weight = 0;
		Threads::set_state(t, State::Ready);
		enqueue(core, c, t, true, false, P::now_ns());
		unlock_core(c);
	}
	// Under the context lock.
	static void throttle_remove(SchedContextSlot& x, ThreadSlot& t)
	{
		(t.rq_prev != kNull ? Threads::thread_at(t.rq_prev).rq_next : x.throttled_head) = t.rq_next;
		(t.rq_next != kNull ? Threads::thread_at(t.rq_next).rq_prev : x.throttled_tail) = t.rq_prev;
		t.rq_next = t.rq_prev = kNull;
		x.throttled_count--;
		if (x.release_left > x.throttled_count) {
			x.release_left = x.throttled_count;
		}
		Threads::set_state(t, State::Ready);
	}

	// §4.6, on the home core's timer. The timer comes at each period's start, and again at once
	// while threads that waited at that start are still to be released, kRefillBatch at a time.
	// Those that are throttled again meanwhile wait for the next period.
	static void refill(uint32_t core, SchedContextSlot& x)
	{
		ThreadSlot* released[kRefillBatch];
		uint32_t n = 0;
		uint64_t next = kNever;
		bool unspent = false;
		{
			const Guard g(&x.ctx_lock, obj::kRankContext);
			const uint64_t now = P::now_ns();
			Params p = params(x);
			if (now >= x.next_refill) {
				if (x.budget_ns == 0) { // CONFIGURE took the budget away
					p.cflags |= kUnlimited;
					set_params(x, p);
				} else {
					unspent = (W::load(&x.budget, Order::relaxed) & kBudgetLeft) != 0;
					budget_refill<W>(&x.budget, x.budget_ns);
					x.next_refill += ((now - x.next_refill) / x.period_ns + 1) * x.period_ns;
				}
				x.release_left = x.throttled_count;
			}
			while (n < kRefillBatch && x.release_left != 0) {
				ThreadSlot& t = Threads::thread_at(x.throttled_head);
				x.release_left--;
				const uint32_t left = x.release_left;
				throttle_remove(x, t);
				x.release_left = left;
				released[n++] = &t;
			}
			if (x.release_left != 0) {
				next = now;
			} else if ((p.cflags & kUnlimited) == 0) {
				next = x.next_refill;
			}
		}
		if (next != kNever) {
			timer_insert(core, timer_ref(TimerClass::Refill, Threads::index_of(x.header)), next);
		}
		for (uint32_t i = 0; i < n; i++) {
			wake(*released[i]);
		}
		if (unspent) {
			put_reclaim_ahead(core, x);
		}
	}

	// §4.8's guarantee. `x` began a period with time left of the last. If it is the reclaim
	// thread's and that is ready, real-time threads have kept it off the core: until it has no more
	// work it goes before them, which costs them its budget and one step a period.
	static void put_reclaim_ahead(uint32_t core, const SchedContextSlot& x)
	{
		SchedCore& c = P::sched_core(core);
		const Idx i = W::load32(&c.reclaim_thread, Order::acquire);
		if (kFlaws.reclaim_starves || i == kNull) {
			return;
		}
		if constexpr (requires { P::reclaim_starves(); }) {
			if (P::reclaim_starves()) {
				return;
			}
		}
		ThreadSlot& t = Threads::thread_at(i);
		if (&Threads::context_at(t.sched) != &x) {
			return;
		}
		lock_core(c);
		if ((t.sflags2 & kOnRq) != 0 && c.reclaim_ahead == Ahead::No) {
			const uint32_t level = t.base_prio - kFixedPrioMin;
			auto& q = c.fixed_q[level];
			(t.rq_prev != kNull ? Threads::thread_at(t.rq_prev).rq_next : q.head) = t.rq_next;
			(t.rq_next != kNull ? Threads::thread_at(t.rq_next).rq_prev : q.tail) = t.rq_prev;
			t.rq_next = t.rq_prev = kNull;
			if (q.head == kNull) {
				c.fixed_map[level / 64] &= ~(uint64_t{1} << (level % 64));
			}
			t.eff_prio = 255;
			c.reclaim_ahead = Ahead::Queued;
			c.need_resched = 1;
		}
		unlock_core(c);
	}

	// A context whose refill timer is `home`'s; another core's is told to look (kick) by the
	// caller.
	static uint32_t create_context(const kaos_sched_config& cfg, bool realtime, uint32_t home,
	                               uint32_t owner, uint32_t rights, obj::CapTable& into,
	                               obj::KoidBlock& kb, uint64_t& h)
	{
		uint64_t quantum = 0;
		if (const uint32_t bad = check_config(cfg, realtime, quantum); bad != KAOS_OK) {
			return bad;
		}
		return uint32_t(P::objects().create(
		    uint8_t(obj::Kind::sched_context), owner,
		    [&](ObjectHeader& o) {
			    SchedContextSlot& x = context_of(o);
			    context_init(x, cfg, quantum, P::now_ns(), uint16_t(home));
			    if (cfg.budget_ns != 0) {
				    timer_insert(home, timer_ref(TimerClass::Refill, Threads::index_of(o)),
					             x.next_refill);
			    }
		    },
		    rights, into, kb, h));
	}

	// ---- The reclaim thread (§4.8) -----------------------------------------------------------

	// Only its own core pushes to a reclaim queue or the reaps' and only that core puts its thread
	// to sleep, so looking here, before every pick, misses nothing, and a push takes no scheduler
	// lock.
	static void wake_reclaim(uint32_t core, SchedCore& c)
	{
		if (!P::objects().reclaim_pending(core) && !Reap::pending(core) &&
		    (work.pending == nullptr || !work.pending())) {
			return;
		}
		const Idx i = W::load32(&c.reclaim_thread, Order::acquire);
		if (i != kNull && Threads::state(Threads::thread_at(i)) == State::Blocked) {
			wake(Threads::thread_at(i));
		}
	}

	// The picked kernel thread runs on the core's own stack, a bounded step at a time, until its
	// slice ends, something better may run, or there is no work. It has no registers to save.
	static void run_kernel(uint32_t core, ThreadSlot& t)
	{
		SchedCore& c = P::sched_core(core);
		bool more;
		do {
			more = P::objects().reclaim_run_one(core);
			more = Reap::run_one(core, kill) || more;
			more = (work.run_one != nullptr && work.run_one()) || more;
			obj::step_end<W>();
			P::poll(core); // S-mode takes no interrupts
		} while (more && c.need_resched == 0 && P::now_ns() < c.slice_end);
		const uint64_t now = P::now_ns();
		give_back(t, charge(t, now));
		lock_core(c);
		t.sflags2 &= uint8_t(~kOnCore);
		if (more) {
			Threads::set_state(t, State::Ready);
			enqueue(core, c, t, false, false, now);
		} else {
			c.reclaim_ahead = Ahead::No;
			Threads::set_state(t, State::Blocked);
		}
		unlock_core(c);
	}

	// ---- Off the core (§4.2) -----------------------------------------------------------------

	// The last step of a block or a throttle, once the core has saved the thread: from here it is
	// its waker's. `used`: the ns it ran.
	static void settle(uint32_t core, ThreadSlot& t, uint64_t used)
	{
		SchedCore& c = P::sched_core(core);
		const uint64_t now = P::now_ns();
		bool doomed = false;
		Ends ends = Ends::Any;
		uint64_t gen = 0;
		lock_core(c);
		if (t.band == Band::T) {
			t.vtime += run_vtime(c, used);
			c.run_weight = 0;
			advance_min(c, now, &t);
			t.lag = int64_t(t.vtime - c.ts_min_vtime);
		}
		t.left_at = now;
		t.sflags2 &= uint8_t(~kOnCore);
		if ((t.sflags2 & kWokenEarly) != 0) {
			t.sflags2 &= uint8_t(~kWokenEarly);
			enqueue(core, c, t, false, true, now);
		} else if (dying(t) || (stopping(t) && !kFlaws.stop_unsettled)) {
			// Whoever ordered it found it on this core, so its sleep is ours to end.
			ends = dying(t) ? Ends::Any : Ends::Restartable;
			gen = obj::generation(W::load(&t.header.state, Order::relaxed));
			doomed = pin(t.header, gen); // a waker may run it to its end once the lock is dropped
		}
		unlock_core(c);
		if (doomed) {
			end_sleep(t, ends);
			P::objects().unpin(t.header);
		}
	}

	// A sleeping thread, by order: off what it sleeps on, if `ends` allows it, and on to a core. A
	// stopped one makes its call again when it is resumed.
	static void end_sleep(ThreadSlot& t, Ends ends)
	{
		const bool any = kFlaws.stop_ends_calls && Threads::state(t) != State::Parked;
		if (!end_wait(t, any ? Ends::Any : ends)) {
			return;
		}
		if (ends == Ends::Restartable) { // on no queue: nobody else looks at its frame
			crucible::frame_rewind_call(Threads::saved(t).frame);
			t.exit_kind = uint8_t(crucible::ExitKind::Full);
		}
		wake(t);
	}
	// Takes a sleeping thread off what it sleeps on. True: the caller owes the wake.
	static bool end_wait(ThreadSlot& t, Ends ends)
	{
		W::fence(Order::seq_cst); // the order is set, then blocked_ref is read: see ending()
		if (Threads::state(t) == State::Throttled) {
			if (ends != Ends::Any) {
				return false; // it parks when it is picked
			}
			SchedContextSlot& x = Threads::context_at(t.sched);
			const Guard g(&x.ctx_lock, obj::kRankContext);
			if (Threads::state(t) != State::Throttled) {
				return false; // the refill has it
			}
			throttle_remove(x, t);
			return true;
		}
		const uint64_t ref = W::load(&wait_record(t).blocked_ref, Order::acquire);
		if (ref == 0) {
			return false;
		}
		auto* unlink = queue_ops(uint8_t(ref >> 56)).unlink;
		return unlink != nullptr && unlink(t, ref, ends);
	}

	// A picked thread with a stop pending. False: it runs on, or to its end. On true the caller
	// settles it.
	static bool park(ThreadSlot& t)
	{
		const Guard g(&t.lock, obj::kRankObject);
		if (dying(t) || !stopping(t)) {
			return false;
		}
		Threads::set_state(t, State::Parked);
		wait_join(t, park_ref(t), obj::generation(W::load(&t.header.state, Order::relaxed)),
		          crucible::frame_rewound(Threads::saved(t).frame) ? WaitKind::Restartable
		                                                           : WaitKind::None);
		return true;
	}
	static bool domain_stopped(const ThreadSlot& t)
	{
		return t.domain != 0 &&
		       W::load32(&Threads::domain_at(t.domain).stop_count, Order::acquire) != 0;
	}
	// Under the thread lock: nothing holds it any more. True: the caller owes the wake.
	static bool let_run(ThreadSlot& t)
	{
		W::store32(&t.orders, W::load32(&t.orders, Order::relaxed) & ~kStopPending, Order::release);
		return unpark(t);
	}
	// Under the thread lock. True: it was parked, and the caller owes the wake.
	static bool unpark(ThreadSlot& t)
	{
		if (W::load(&wait_record(t).blocked_ref, Order::relaxed) != park_ref(t)) {
			return false;
		}
		wait_leave(t);
		return true;
	}
	// QueueOps, of the one place where a thread is parked.
	static bool unpark_dying(ThreadSlot& t, uint64_t /*ref*/, Ends ends)
	{
		const Guard g(&t.lock, obj::kRankObject);
		return (ends == Ends::Any ? !kFlaws.kill_leaves_parked
		                          : kFlaws.rewind_blind && t.stop_count > 1) &&
		       unpark(t);
	}

	// The end, on its core (§4.10). The slot may be gone when this returns.
	static void exit_thread(uint32_t core, ThreadSlot& t)
	{
		SchedCore& c = P::sched_core(core);
		if (P::current(core) == &t) {
			const uint64_t used = charge(t, P::now_ns());
			give_back(t, used);
			if (t.exit_word != 0) {
				P::write_exit_word(t);
			}
			P::save(core, t);
			P::set_current(core, nullptr);
		} else if (t.exit_word != 0) {
			P::write_exit_word(t);
		}
		(void)timer_cancel(timer_ref(TimerClass::Wait, Threads::index_of(t.header)));
		if (const Idx b = W::exchange32(&t.bind_next, kNull, Order::acq_rel); b != kNull) {
			Threads::unbind(Threads::context_at(b));
		}
		lock_core(c);
		c.run_weight = 0;
		t.sflags2 &= uint8_t(~kOnCore);
		unlock_core(c);
		Threads::thread_exited(t);
	}

	// ---- Placement (§4.7) --------------------------------------------------------------------

	// The caller alone has `t`, which is on no core and no queue.
	static void place(ThreadSlot& t, uint32_t last, WakeHint hint)
	{
		apply_bind(t);
		const uint32_t me = W::core();
		const uint32_t n = choose(t, last, me, hint);
		SchedCore& c = P::sched_core(n);
		const uint64_t now = P::now_ns();
		lock_core(c);
		enqueue(n, c, t, false, true, now);
		const bool idle = (c.cflags & kCoreIdle) != 0;
		const bool preempt = should_preempt(c, t, now);
		unlock_core(c);
		if (n == me) {
			if (preempt && hint != WakeHint::Sync) {
				c.need_resched = 1;
			}
		} else if (preempt || idle) {
			kick(n);
		}
	}

	static uint32_t choose(const ThreadSlot& t, uint32_t last, uint32_t me, WakeHint hint)
	{
		if ((t.tflags & kPinned) != 0) {
			return last;
		}
		const uint64_t started = P::started();
		const uint32_t mask = W::load32(&Threads::context_at(t.sched).class_mask, Order::relaxed);
		const auto eligible = [&](uint32_t i) {
			return (started >> i & 1) != 0 &&
			       (mask == 0 || (mask >> P::sched_core(i).class_id & 1) != 0);
		};
		const auto idle = [&](uint32_t i) {
			return (W::load32(&P::sched_core(i).cflags, Order::relaxed) & kCoreIdle) != 0;
		};
		if constexpr (requires { P::sync_ignored(); }) {
			hint = P::sync_ignored() ? WakeHint::None : hint;
		}
		if (hint == WakeHint::Sync && eligible(me)) {
			return me; // it runs next, with no IPI
		}
		if (eligible(last) && idle(last) && queue_length(last) == 0) {
			return last;
		}
		const auto load = [&](uint32_t i) { return queue_length(i) + (idle(i) ? 0 : 1); };
		uint32_t best = me, least = eligible(me) ? load(me) : ~0u;
		for (uint64_t m = started; m != 0; m &= m - 1) {
			const uint32_t i = uint32_t(__builtin_ctzll(m));
			if (eligible(i) && load(i) < least) {
				least = load(i);
				best = i;
			}
		}
		return best;
	}

	static bool should_preempt(const SchedCore& c, const ThreadSlot& t, uint64_t now)
	{
		const uint32_t key = key_of(t), runs = c.running_key;
		if (key >> 24 != runs >> 24) {
			return key > runs;
		}
		if (t.band != Band::T) {
			return t.band == Band::F && key > runs;
		}
		return c.run_weight != 0 && before(t.vtime + to_virtual(kWakeGran, kWeights.w[t.base_prio]),
		                                   c.run_vtime + run_vtime(c, now - c.run_start));
	}

	static void kick(uint32_t core)
	{
		SchedCore& c = P::sched_core(core);
		if (core == W::core()) {
			c.need_resched = 1;
		} else if (W::exchange(&c.kick_pending, 1, Order::acq_rel) == 0) {
			P::kick(core);
		}
	}

	// BIND, once the thread is off every list of its old context.
	static void apply_bind(ThreadSlot& t)
	{
		if (W::load32(&t.bind_next, Order::relaxed) == kNull) {
			return;
		}
		if (const Idx b = W::exchange32(&t.bind_next, kNull, Order::acq_rel); b != kNull) {
			const Idx old = t.sched;
			t.sched = b;
			t.quantum_left = 0;
			Threads::unbind(Threads::context_at(old));
		}
	}

	// ---- Timers (§4.5). A node's reference: the class, then the owner's index. ---------------
	static uint32_t timer_ref(TimerClass k, Idx i) { return uint32_t(k) << 24 | i; }
	static bool is_wait(uint32_t ref) { return ref >> 24 == uint32_t(TimerClass::Wait); }
	static bool is_report(uint32_t ref) { return ref >> 24 == uint32_t(TimerClass::Report); }
	static bool is_object(uint32_t ref) { return ref >> 24 >= uint32_t(TimerClass::Lease); }
	static inline constinit WorkOps work{};
	static TimerOps& timer_ops(uint32_t c)
	{
		static constinit TimerOps ops[4]{};
		return ops[(c - uint32_t(TimerClass::Lease)) % 4];
	}
	static KTimer& ktimer(uint32_t ref)
	{
		const TimerOps& ops = timer_ops(ref >> 24);
		KAOS_WORLD_ASSERT(W, ops.node != nullptr);
		return *ops.node(timer_owner(ref));
	}
	struct ReportNode { // the one timer that no object owns
		uint64_t expiry;
		RbLink link;
		uint8_t armed;
	};
	static inline constinit ReportNode report_node{};
	static ObjectHeader& timer_owner(uint32_t ref)
	{
		const Idx i = ref & 0xFF'FFFF;
		if (is_object(ref)) {
			return P::objects().header(timer_ops(ref >> 24).kind, i);
		}
		return is_wait(ref) ? Threads::thread_at(i).header : Threads::context_at(i).header;
	}
	static uint64_t& timer_key(uint32_t ref)
	{
		if (is_report(ref)) {
			return report_node.expiry;
		}
		if (is_object(ref)) {
			return ktimer(ref).expiry;
		}
		ObjectHeader& o = timer_owner(ref);
		return is_wait(ref) ? thread_of(o).timer_expiry : context_of(o).refill_expiry;
	}
	static uint8_t& timer_armed(uint32_t ref)
	{
		if (is_report(ref)) {
			return report_node.armed;
		}
		if (is_object(ref)) {
			return ktimer(ref).armed;
		}
		ObjectHeader& o = timer_owner(ref);
		return is_wait(ref) ? thread_of(o).timer_kind : context_of(o).refill_kind;
	}
	static uint32_t timer_core(uint32_t ref)
	{
		if (is_object(ref)) {
			return ktimer(ref).core;
		}
		ObjectHeader& o = timer_owner(ref);
		return is_wait(ref) ? thread_of(o).timer_core : context_of(o).home_core;
	}
	struct ByExpiry {
		static RbLink& link(uint32_t ref)
		{
			if (is_report(ref)) {
				return report_node.link;
			}
			if (is_object(ref)) {
				return ktimer(ref).link;
			}
			ObjectHeader& o = timer_owner(ref);
			return is_wait(ref) ? thread_of(o).timer_link : context_of(o).refill_link;
		}
		static bool less(uint32_t a, uint32_t b)
		{
			const uint64_t x = timer_key(a), y = timer_key(b);
			return x != y ? x < y : a < b;
		}
	};
	using Timers = RbTree<ByExpiry>;

	static void note_min(SchedCore& c)
	{
		const uint32_t m = Timers::min(c.timer_root);
		W::store(&c.timer_min, m != 0 ? timer_key(m) : kNever, Order::relaxed);
	}
	static void timer_unlink(SchedCore& c, uint32_t ref)
	{
		KAOS_WORLD_ASSERT(W, timer_armed(ref) != 0);
		Timers::erase(c.timer_root, ref);
		timer_armed(ref) = 0;
		c.timer_count--;
		note_min(c);
	}
	// Into this core's tree, always: its way out arms the compare.
	static void timer_insert(uint32_t core, uint32_t ref, uint64_t when)
	{
		SchedCore& c = P::sched_core(core);
		lock_timers(c);
		KAOS_WORLD_ASSERT(W, timer_armed(ref) == 0);
		timer_key(ref) = when;
		timer_armed(ref) = uint8_t(ref >> 24);
		Timers::insert(c.timer_root, ref);
		c.timer_count++;
		note_min(c);
		unlock_timers(c);
	}
	// False: it was not in a tree, or expiry has it.
	static bool timer_cancel(uint32_t ref)
	{
		SchedCore& c = P::sched_core(timer_core(ref));
		bool armed = false;
		if constexpr (sched_flaws_of<W>().cancel_unchecked) {
			armed = timer_armed(ref) != 0;
			W::observe(armed);
			lock_timers(c);
		} else {
			lock_timers(c);
			armed = timer_armed(ref) != 0;
		}
		if (armed) {
			timer_unlink(c, ref);
		}
		unlock_timers(c);
		return armed;
	}
	// Under the queue's lock, by the thread itself. A wait that ends early leaves its node: when it
	// fires, its serial has moved.
	static void deadline_arm(ThreadSlot& t, uint64_t when, uint64_t serial)
	{
		const uint32_t ref = timer_ref(TimerClass::Wait, Threads::index_of(t.header));
		(void)timer_cancel(ref);
		t.timer_serial = serial;
		t.timer_core = uint16_t(W::core());
		timer_insert(t.timer_core, ref, when);
	}
	static void reprogram(const SchedCore& c, bool running)
	{
		const uint64_t t = W::load(&c.timer_min, Order::relaxed);
		P::timer_arm(running && c.slice_end < t ? c.slice_end : t);
	}

	// A context's end: its refill timer. No thread is bound, so its throttled list is empty.
	static bool context_teardown(ObjectHeader& o)
	{
		(void)timer_cancel(timer_ref(TimerClass::Refill, Threads::index_of(o)));
		return true;
	}

	// ---- Load words (§4.9, K.60) -------------------------------------------------------------
	static void publish_load(uint32_t core, uint64_t now, bool running)
	{
		core::publish_load<W>(P::load(core), now, running);
	}

	static QueueOps& queue_ops(uint8_t kind)
	{
		static constinit QueueOps ops[32]{}; // object kinds are below 32; 0 is the address waits'
		return ops[kind == kQueueAddress ? 0 : kind % 32];
	}
};

} // namespace kaos::core::sched
